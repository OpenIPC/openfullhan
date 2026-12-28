// SPDX-License-Identifier: GPL-2.0
/*
 * The VPU's buffers besides the channels' pictures, which come from the common
 * pools: pools for the small pictures, the noise reduction's references.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>

#include "media-mem.h"
#include "vpu.h"

/* Bytes for one group's lines, a bit each */
#define DEINT_LINES	(2048 / 8)

struct vpu_global vpu_global[VPU_GLOBALS];

static struct {
	bool ready;
	struct vpu_mod_param param;
	struct {
		u32 id, size;
	} pool[VPU_PIC_CNT];
	struct vpu_mem cmean;	/* the chroma means, which nobody reads */
	struct vpu_mem noise;	/* what the noise reduction measures */
	struct vpu_mem line[2];	/* what the deinterlacer finds about each line */
} mem;

int vpu_mem_alloc(struct vpu_mem *m, u32 grp, const char *name, u32 size)
{
	struct mpp_chn chn = { .mod = FY_ID_VPSS, .dev = grp };
	char zone[SYS_MMZ_NAME_LEN], full[32];

	if (m->phys)
		return 0;
	if (SYS_GetMmzName(&chn, zone))
		return ERR_NOMEM;
	snprintf(full, sizeof(full), "G:%d-%s", grp, name);
	if (CMPI_MmzMallocNocache(zone[0] ? zone : NULL, full, &m->phys, &m->virt, size)) {
		m->phys = 0;
		return ERR_NOMEM;
	}
	m->size = size;
	return 0;
}

void vpu_mem_free(struct vpu_mem *m)
{
	if (m->phys)
		CMPI_MmzFree(m->phys, m->virt);
	memset(m, 0, sizeof(*m));
}

/* How much media memory follows this address in its allocation */
u32 vpu_mem_room(u32 phys)
{
	unsigned long offset = 0;
	fyl_mmb_t *mmb = fyl_mmb_getby_phys_2(phys, &offset);

	return mmb && offset < mmb->length ? mmb->length - offset : 0;
}

/* ---- the pools of the small pictures ---- */

static u32 pic_size(enum vpu_pic_type t, u32 w, u32 h)
{
	switch (t) {
	case VPU_PIC_BGM:
		return ALIGN(w >> 3, 8) * (ALIGN(h, 16) >> 3);
	case VPU_PIC_CPY:
		return ALIGN(w >> 4, 8) * (h >> 4);
	default:
		return ALIGN(w / 4, 8) * (h / 4);
	}
}

static void pool_destroy(enum vpu_pic_type t)
{
	if (mem.pool[t].id != VB_INVALID && VB_DestroyPool(mem.pool[t].id))
		FY_LOG(FY_LOG_ERR, FY_ID_VPSS, "pool %u is not destroyed\n", mem.pool[t].id);
	mem.pool[t].id = VB_INVALID;
	mem.pool[t].size = 0;
}

static int pool_create(enum vpu_pic_type t, u32 cnt, u32 w, u32 h)
{
	static const char * const name[] = { "vpu-bgm", "vpu-cpy", "vpu-ymean" };
	u32 size = ALIGN(pic_size(t, w, h), 0x100);
	char zone[SYS_MMZ_NAME_LEN];
	struct mpp_chn chn = { .mod = FY_ID_VPSS };
	int ret;

	if (!cnt || !size)
		return 0;
	ret = SYS_GetMmzName(&chn, zone);
	if (!ret)
		ret = VB_CreatePool(&mem.pool[t].id, cnt, size, zone[0] ? zone : NULL,
				    name[t], VB_REMAP_NOCACHE);
	if (ret) {
		mem.pool[t].id = VB_INVALID;
		return ret;
	}
	mem.pool[t].size = size;
	return 0;
}

int vpu_mem_set_param(const struct vpu_mod_param *p)
{
	bool resize = !mem.ready || p->max_w != mem.param.max_w || p->max_h != mem.param.max_h;
	u32 w = ALIGN(p->max_w, 64), h = ALIGN(p->max_h, 16), t;
	int ret = 0, err;

	if (p->max_w > 8192 || p->max_h > 8192)
		return ERR_PARAM;
	for (t = 0; t < VPU_PIC_CNT; t++) {
		if (!resize && p->cnt[t] == mem.param.cnt[t])
			continue;
		pool_destroy(t);
		err = pool_create(t, p->cnt[t], w, h);
		if (err)
			ret = err;
	}
	if (resize) {
		vpu_mem_free(&mem.cmean);
		if (w && h && vpu_mem_alloc(&mem.cmean, 0, "VPU-CMean",
					    ALIGN(ALIGN(w / 4 * 2, 8) * (h / 4), 0x100)))
			ret = ERR_NOMEM;
	}
	mem.param = *p;
	for (t = 0; t < VPU_PIC_CNT; t++)
		if (mem.pool[t].id == VB_INVALID)
			mem.param.cnt[t] = 0;
	mem.ready = true;
	return ret;
}

void vpu_mem_get_param(struct vpu_mod_param *p)
{
	*p = mem.param;
}

/* The pools are made when somebody first opens /dev/vpu */
int vpu_mem_open(void)
{
	static const struct vpu_mod_param def = {
		.max_w = 2592, .max_h = 1952, .cnt = { 17, 0, 18 },
	};

	if (mem.ready)
		return 0;
	if (vpu_mem_alloc(&mem.noise, 0, "vpu_nrNoise", 0x80) ||
	    vpu_mem_alloc(&mem.line[0], 0, "vpu_deint", VPU_GRPS * DEINT_LINES) ||
	    vpu_mem_alloc(&mem.line[1], 0, "vpu_deint", VPU_GRPS * DEINT_LINES))
		return ERR_NOMEM;
	memset(mem.line[0].virt, 0xff, mem.line[0].size);
	memset(mem.line[1].virt, 0xff, mem.line[1].size);
	if (vpu_mem_set_param(&def)) {
		/* Before SYS_Init: the next open tries again */
		vpu_mem_exit();
		return ERR_NOMEM;
	}
	return 0;
}

u32 vpu_mem_noise(void)
{
	return mem.noise.phys;
}

/* The deinterlacer's buffers for a group: read and written in turn */
void vpu_mem_lines(u32 grp, bool odd, u32 line[2])
{
	line[odd] = mem.line[0].phys + grp * DEINT_LINES;
	line[!odd] = mem.line[1].phys + grp * DEINT_LINES;
}

int vpu_pic_get(enum vpu_pic_type t, struct vpu_pic *p, u32 size)
{
	u32 blk;

	if (mem.pool[t].id == VB_INVALID || size > mem.pool[t].size)
		return ERR_NOBUF;
	blk = VB_GetBlkByPoolId(mem.pool[t].id, VPU_UID);
	if (blk == VB_INVALID)
		return ERR_NOBUF;
	p->pool = mem.pool[t].id;
	p->phys = VB_Handle2Phys(blk);
	p->virt = 0;
	return 0;
}

u32 vpu_mem_cmean(u32 size)
{
	return size <= mem.cmean.size ? mem.cmean.phys : 0;
}

/* ---- the noise reduction's references ---- */

/*
 * A picture is compared with the last one after noise reduction, and becomes
 * the reference itself. Only one group works at a time, so all groups with the
 * same size share the buffers for the new reference.
 */
struct nr_spare {
	struct list_head list;
	u32 size, users;
	struct vpu_mem m[VPU_BLKS];
};

static LIST_HEAD(nr_spares);

static struct nr_spare *spare_find(u32 size)
{
	struct nr_spare *s;

	list_for_each_entry(s, &nr_spares, list)
		if (s->size == size)
			return s;
	return NULL;
}

static void spare_put(u32 size)
{
	struct nr_spare *s = spare_find(size);
	u32 i;

	if (!s || --s->users)
		return;
	for (i = 0; i < VPU_BLKS; i++)
		vpu_mem_free(&s->m[i]);
	list_del(&s->list);
	kfree(s);
}

static int spare_get(u32 grp, u32 size, u32 blks)
{
	struct nr_spare *s = spare_find(size);
	u32 i;

	if (!s) {
		s = kzalloc_obj(*s);
		if (!s)
			return ERR_NOMEM;
		s->size = size;
		list_add(&s->list, &nr_spares);
	}
	s->users++;
	for (i = 0; i < blks; i++)
		if (vpu_mem_alloc(&s->m[i], grp, "vpu_nrRef", size)) {
			spare_put(size);
			return ERR_NOMEM;
		}
	return 0;
}

void vpu_nr_put(struct vpu_grp *g)
{
	u32 i, size = g->nr_ref[0].size;

	if (size)
		spare_put(size);
	for (i = 0; i < VPU_BLKS; i++)
		vpu_mem_free(&g->nr_ref[i]);
	vpu_mem_free(&g->diff_mem);
}

/* Buffers for the group's input as it is now */
int vpu_nr_get(struct vpu_grp *g)
{
	const struct vpu_split *in = &g->regs.in;
	u32 w = in->b[0].rw, size, diff, i;

	for (i = 1; i < in->num; i++)
		w = max(w, in->b[i].rw);
	size = ALIGN(w * in->h * 2 / 100 * VPU_RATE_SLICE, 0x1000);
	diff = ALIGN(w * in->h * 2 / 16 * in->num, 0x1000);
	if (g->nr_ref[0].size == size && g->diff_mem.size == diff &&
	    (in->num == 1 || g->nr_ref[1].phys))
		return 0;

	vpu_nr_put(g);
	if (spare_get(g->id, size, in->num))
		return ERR_NOMEM;
	for (i = 0; i < in->num; i++)
		if (vpu_mem_alloc(&g->nr_ref[i], g->id, "vpu_nrRef", size))
			break;
	if (i == in->num && !vpu_mem_alloc(&g->diff_mem, g->id, "vpu_nrDif", diff))
		return 0;
	if (!i)
		spare_put(size);
	vpu_nr_put(g);
	return ERR_NOMEM;
}

/* Where the picture in work puts its reference */
void vpu_nr_new(const struct vpu_grp *g, u32 phys[VPU_BLKS])
{
	const struct nr_spare *s = spare_find(g->nr_ref[0].size);
	u32 i;

	for (i = 0; i < VPU_BLKS; i++)
		phys[i] = s ? s->m[i].phys : 0;
}

void vpu_nr_swap(struct vpu_grp *g)
{
	struct nr_spare *s = spare_find(g->nr_ref[0].size);
	u32 i;

	for (i = 0; s && i < g->regs.in.num; i++)
		swap(s->m[i], g->nr_ref[i]);
}

/* ---- references to buffers. Pictures without a pool have none. ---- */

static int buf_ref(u32 pool, u32 phys, u32 uid)
{
	if (pool == VB_INVALID)
		return 0;
	if (!VB_IsBlkValid(pool, phys))
		return FY_ERR(FY_ID_VB, FY_ERR_ILLEGAL_PARAM);
	return VB_UserAdd(pool, phys, uid);
}

static int buf_unref(u32 pool, u32 phys, u32 uid)
{
	if (pool == VB_INVALID)
		return 0;
	if (!VB_IsBlkValid(pool, phys))
		return FY_ERR(FY_ID_VB, FY_ERR_ILLEGAL_PARAM);
	return VB_UserSub(pool, phys, uid);
}

int vpu_frame_ref(const struct video_frame_info *f, u32 uid)
{
	return buf_ref(f->pool, f->phys[0], uid);
}

int vpu_frame_unref(const struct video_frame_info *f, u32 uid)
{
	return buf_unref(f->pool, f->phys[0], uid);
}

int vpu_pic_ref(const struct vpu_pic *p, u32 uid)
{
	return buf_ref(p->pool, p->phys, uid);
}

int vpu_pic_unref(const struct vpu_pic *p, u32 uid)
{
	return buf_unref(p->pool, p->phys, uid);
}

void vpu_mem_init(void)
{
	u32 t;

	for (t = 0; t < VPU_PIC_CNT; t++)
		mem.pool[t].id = VB_INVALID;
}

void vpu_mem_exit(void)
{
	u32 t;

	for (t = 0; t < VPU_PIC_CNT; t++)
		pool_destroy(t);
	vpu_mem_free(&mem.cmean);
	vpu_mem_free(&mem.noise);
	vpu_mem_free(&mem.line[0]);
	vpu_mem_free(&mem.line[1]);
	mem.ready = false;
}
