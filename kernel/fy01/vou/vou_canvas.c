// SPDX-License-Identifier: GPL-2.0
/*
 * Memory for pictures on their way to the screen.
 *
 * A layer has a pool of blocks, each as large as the layer. Every enabled
 * channel owns the same part of each block, its canvas. The scaler (module
 * vppu) asks for one with vo_canvas_get(), draws into it and sends it back
 * through the binding. fybase counts its users as those of any other buffer
 * and tells us when the last one has gone.
 *
 * A layer in single mode is drawn here: the drawing engine, module 0x2d,
 * copies the channels' pictures into a picture as large as the layer.
 */
#include <linux/slab.h>
#include <linux/string.h>

#include "media-mem.h"
#include "vou_mpp.h"

#define FY_ID_VGS	0x2d

u32 vo_media_room(u32 phys)
{
	unsigned long offset;
	fyl_mmb_t *mmb = fyl_mmb_getby_phys_2(phys, &offset);

	return mmb && offset < mmb->length ? mmb->length - offset : 0;
}

/* ---- a layer's pool ---- */

static u32 picture_size(u32 stride, u32 h, u32 pixfmt)
{
	switch (pixfmt) {
	case VO_PIXFMT_YUV_420SP:
		return stride * h * 3 / 2;
	case VO_PIXFMT_YUV_422SP:
		return stride * h * 2;
	}
	return 0;
}

int vo_pool_create(struct vo_pool *p, u32 dev, u32 idx, const char *name,
		   u32 w, u32 h, u32 pixfmt, u32 cnt, bool take)
{
	const struct mpp_chn chn = { FY_ID_VOU, dev, idx };
	char zone[SYS_MMZ_NAME_LEN] = "";
	u32 size, i;
	int ret;

	if (p->id != VB_INVALID)
		return 0;
	if (!w || !h || w > 4096 || h > 4096 || !cnt)
		return VO_ERR(PARAM);
	size = picture_size((w + 31) & ~7, (h + 7) & ~1, pixfmt);
	if (!size)
		return VO_ERR(PARAM);
	size += 0x4000;

	if (SYS_GetMmzName(&chn, zone))
		zone[0] = 0;
	ret = VB_CreatePool(&p->id, cnt, size, zone[0] ? zone : NULL, name,
			    VB_REMAP_NOCACHE);
	if (ret && zone[0])
		ret = VB_CreatePool(&p->id, cnt, size, NULL, name, VB_REMAP_NOCACHE);
	if (ret) {
		p->id = VB_INVALID;
		return VO_ERR(NOMEM);
	}
	p->w = w;
	p->h = h;
	p->stride = ALIGN(w, 8);
	p->pixfmt = pixfmt;
	p->blk_size = size;
	p->cnt = 0;
	if (!take)
		return 0;

	p->blk = kcalloc(cnt, sizeof(*p->blk), GFP_KERNEL);
	if (!p->blk) {
		vo_pool_destroy(p);
		return VO_ERR(NOMEM);
	}
	for (i = 0; i < cnt; i++) {
		p->blk[i] = VB_GetBlkByPoolId(p->id, VO_VB_CANVAS);
		if (p->blk[i] == VB_INVALID)
			break;
		p->cnt++;
	}
	return 0;
}

void vo_pool_destroy(struct vo_pool *p)
{
	if (p->id != VB_INVALID)
		VB_DestroyPool(p->id);
	p->id = VB_INVALID;
	kfree(p->blk);
	p->blk = NULL;
	p->cnt = 0;
}

static void frame_init(struct video_frame_info *f, u32 pool, u32 w, u32 h,
		       u32 pixfmt, u32 phys, void *virt)
{
	u32 stride = ALIGN(w, 8), luma = stride * ALIGN(h, 2);

	memset(f, 0, sizeof(*f));
	f->pool = pool;
	f->width = w;
	f->height = h;
	f->pixel_format = pixfmt;
	f->stride[0] = f->stride[1] = stride;
	f->phys[0] = phys;
	f->phys[1] = phys + luma;
	f->virt[0] = (uintptr_t)virt;
	f->virt[1] = virt ? (uintptr_t)virt + luma : 0;
}

/* A whole block, with one VO_VB_USER reference for the caller */
int vo_pool_get(struct vo_pool *p, struct video_frame_info *f)
{
	u32 blk;

	if (p->id == VB_INVALID)
		return VO_ERR(NOTREADY);
	blk = VB_GetBlkByPoolId(p->id, VO_VB_USER);
	if (blk == VB_INVALID)
		return VO_ERR(NOMEM);
	frame_init(f, p->id, p->w, p->h, p->pixfmt, VB_Handle2Phys(blk),
		   VB_Handle2Kern(blk));
	return 0;
}

/* ---- a channel's canvases ---- */

void vo_canvas_init(struct vo_canvas *c)
{
	spin_lock_init(&c->lock);
	init_waitqueue_head(&c->wait);
	INIT_LIST_HEAD(&c->free);
	c->pool = VB_INVALID;
}

/* The last user of a canvas has gone; may be a tasklet */
static void canvas_released(u32 mod, u32 layer, u32 chn, u32 phys)
{
	struct vo_canvas *c;
	u32 i;

	if (layer >= VO_LAYERS || chn >= VO_CHNS)
		return;
	c = &vo_layers[layer].chn[chn].canvas;

	spin_lock_bh(&c->lock);
	for (i = 0; i < c->cnt; i++) {
		struct vo_region *r = &c->region[i];

		if (r->phys != phys || !r->busy)
			continue;
		if (c->open)
			VB_AddBlkToPool(c->pool, phys, c->size, VO_VB_CANVAS);
		r->busy = false;
		list_add_tail(&r->list, &c->free);
		c->put++;
		break;
	}
	spin_unlock_bh(&c->lock);
	wake_up_all(&c->wait);
}

/* First fit among the other channels' parts; the caller has the device's lock */
static bool canvas_place(struct vo_layer *l, u32 chn, u32 size, u32 *offset)
{
	u32 at = 0, i;
	bool moved;

	do {
		moved = false;
		for (i = 0; i < VO_CHNS; i++) {
			struct vo_canvas *o = &l->chn[i].canvas;

			if (i == chn || !o->cnt)
				continue;
			if (at < o->offset + o->size && o->offset < at + size) {
				at = o->offset + o->size;
				moved = true;
			}
		}
	} while (moved);

	*offset = at;
	return at + size <= l->pool.blk_size;
}

s32 vo_canvas_open(u32 layer, u32 chn)
{
	struct vb_reg_info reg = { FY_ID_VOU, layer, chn, canvas_released };
	struct vo_layer *l = &vo_layers[layer];
	struct vo_canvas *c = &l->chn[chn].canvas;
	const struct vo_rect *rect = &l->chn[chn].rect;
	struct vo_region *region;
	u32 size, offset, i;

	if (!l->pool.cnt)
		return VO_ERR(NOTREADY);
	size = ALIGN(picture_size(ALIGN(rect->w, 8), ALIGN(rect->h, 2), l->pool.pixfmt), 64);
	if (!size)
		return VO_ERR(PARAM);
	if (!canvas_place(l, chn, size, &offset))
		return VO_ERR(NOMEM);

	region = kcalloc(l->pool.cnt, sizeof(*region), GFP_KERNEL);
	if (!region)
		return VO_ERR(NOMEM);
	if (VB_CreatePoolExt(&c->pool, l->pool.cnt, 0, VO_VB_CANVAS, &reg)) {
		c->pool = VB_INVALID;
		kfree(region);
		return VO_ERR(NOMEM);
	}

	for (i = 0; i < l->pool.cnt; i++) {
		void *virt = VB_Handle2Kern(l->pool.blk[i]);

		region[i].phys = VB_Handle2Phys(l->pool.blk[i]) + offset;
		region[i].virt = virt ? virt + offset : NULL;
		VB_AddBlkToPool(c->pool, region[i].phys, size, VO_VB_CANVAS);
	}

	spin_lock_bh(&c->lock);
	INIT_LIST_HEAD(&c->free);
	for (i = 0; i < l->pool.cnt; i++)
		list_add_tail(&region[i].list, &c->free);
	c->region = region;
	c->cnt = l->pool.cnt;
	c->offset = offset;
	c->size = size;
	c->w = rect->w;
	c->h = rect->h;
	c->pixfmt = l->pool.pixfmt;
	c->get = c->put = 0;
	c->open = true;
	spin_unlock_bh(&c->lock);
	return 0;
}

static bool canvas_idle(struct vo_canvas *c)
{
	bool idle = true;
	u32 i;

	spin_lock_bh(&c->lock);
	for (i = 0; i < c->cnt; i++)
		idle &= !c->region[i].busy;
	spin_unlock_bh(&c->lock);
	return idle;
}

/* After this nothing draws into the channel's memory any more */
void vo_canvas_close(u32 layer, u32 chn)
{
	struct vo_canvas *c = &vo_layers[layer].chn[chn].canvas;
	struct vo_region *region;

	spin_lock_bh(&c->lock);
	c->open = false;
	spin_unlock_bh(&c->lock);
	wake_up_all(&c->wait);
	if (!c->region)
		return;

	if (!wait_event_timeout(c->wait, canvas_idle(c), HZ))
		FY_LOG(FY_LOG_ERR, FY_ID_VOU,
		       "layer %u channel %u: a canvas was not given back\n", layer, chn);
	spin_lock_bh(&c->lock);
	region = c->region;
	c->region = NULL;
	c->cnt = 0;
	INIT_LIST_HEAD(&c->free);
	spin_unlock_bh(&c->lock);
	kfree(region);
	VB_DestroyPool(c->pool);
	c->pool = VB_INVALID;
}

static struct vo_region *canvas_take(struct vo_canvas *c, struct video_frame_info *f)
{
	struct vo_region *r = NULL;

	spin_lock_bh(&c->lock);
	if (c->open)
		r = list_first_entry_or_null(&c->free, struct vo_region, list);
	if (r) {
		list_del(&r->list);
		r->busy = true;
		c->get++;
		frame_init(f, c->pool, c->w, c->h, c->pixfmt, r->phys, r->virt);
		if (c->clip.w && c->clip.h && c->clip.x >= 0 && c->clip.y >= 0 &&
		    c->clip.x < c->w && c->clip.w < c->w - c->clip.x &&
		    c->clip.y < c->h && c->clip.h < c->h - c->clip.y) {
			f->offset_left = c->clip.x;
			f->offset_right = c->w - c->clip.x - c->clip.w;
			f->offset_top = c->clip.y;
			f->offset_bottom = c->h - c->clip.y - c->clip.h;
		}
	}
	spin_unlock_bh(&c->lock);
	return r;
}

/* For other modules: a canvas of the channel, with a reference for user */
s32 vo_canvas_get(u32 user, u32 layer, u32 chn, struct video_frame_info *f, s32 ms)
{
	struct vo_canvas *c;
	struct vo_region *r;

	if (!f)
		return VO_ERR(NULL);
	if (chn >= VO_CHNS)
		return VO_ERR(CHNID);
	if (layer >= VO_LAYERS)
		return VO_ERR(LAYERID);
	if (user >= VB_MAX_USER)
		return VO_ERR(PARAM);
	if (vo_has_error(layer == 1))
		return VO_ERR(BUSY);

	c = &vo_layers[layer].chn[chn].canvas;
	if (!READ_ONCE(c->open))
		return VO_ERR(CHN_NOT_ENABLE);
	r = canvas_take(c, f);
	if (!r && ms) {
		wait_event_interruptible_timeout(c->wait,
			(r = canvas_take(c, f)) || !READ_ONCE(c->open),
			ms < 0 ? MAX_SCHEDULE_TIMEOUT : msecs_to_jiffies(ms));
		if (!r && !READ_ONCE(c->open))
			return VO_ERR(CHN_NOT_ENABLE);
	}
	if (!r)
		return VO_ERR(NOMEM);

	/* Molchip's modules look for this mark to see if a canvas was drawn */
	if (r->virt)
		memset(r->virt, 0xdd, 0x80);
	/* Not busy with us any more; the last user's leaving frees it */
	VB_UserAdd(f->pool, f->phys[0], user);
	VB_UserSub(f->pool, f->phys[0], VO_VB_CANVAS);
	return 0;
}

s32 vo_canvas_put(u32 user, u32 layer, u32 chn, const struct video_frame_info *f)
{
	struct vo_canvas *c;

	if (!f)
		return VO_ERR(NULL);
	if (chn >= VO_CHNS)
		return VO_ERR(CHNID);
	if (layer >= VO_LAYERS)
		return VO_ERR(LAYERID);
	c = &vo_layers[layer].chn[chn].canvas;
	if (!READ_ONCE(c->cnt))
		return VO_ERR(NOT_ENABLE);
	if (f->pool != c->pool || !VB_IsBlkValid(f->pool, f->phys[0]))
		return VO_ERR(FRAME);
	return VB_UserSub(f->pool, f->phys[0], user);
}

/* ---- the drawing engine ---- */

struct vgs_funcs {
	int (*begin)(u32 *job);
	int (*scale)(u32 job, void *arg);
	int (*fill)(u32 job, struct video_frame_info *f, void *cover);
	int (*combine)(u32 job, struct video_frame_info *src, const struct vo_rect *sr,
		       struct video_frame_info *dst, const struct vo_rect *dr);
	int (*end)(u32 job);
	int (*combine_swap)(u32 job, struct video_frame_info *src, const struct vo_rect *sr,
			    struct video_frame_info *dst, const struct vo_rect *dr);
	int (*cancel)(u32 job);
};

struct vgs_cover {
	struct vo_rect rect;
	u32 yuv;
};

#define VGS_ERR_NOTREADY	FY_ERR(FY_ID_VGS, FY_ERR_NOTREADY)

/* Keeps the engine's module loaded until the job ends */
static const struct vgs_funcs *vgs;
static struct module *vgs_owner;
static DEFINE_MUTEX(vgs_lock);

s32 vo_draw_begin(u32 *job)
{
	struct umap_module *m;
	s32 ret = VGS_ERR_NOTREADY;

	mutex_lock(&vgs_lock);
	m = CMPI_GetModuleById(FY_ID_VGS);
	if (m && m->export_funcs && try_module_get(m->owner)) {
		vgs = m->export_funcs;
		vgs_owner = m->owner;
		ret = vgs->begin(job);
		if (!ret)
			return 0;
		module_put(vgs_owner);
	}
	mutex_unlock(&vgs_lock);
	return ret;
}

s32 vo_draw_fill(u32 job, struct video_frame_info *f, const struct vo_rect *r,
		 const image_yuv_t *yuv)
{
	struct vgs_cover cover = { *r, yuv->y << 16 | yuv->u << 8 | yuv->v };

	return vgs->fill(job, f, &cover);
}

s32 vo_draw_picture(u32 job, struct video_frame_info *src, const struct vo_rect *sr,
		    struct video_frame_info *dst, const struct vo_rect *dr, bool swap)
{
	return (swap ? vgs->combine_swap : vgs->combine)(job, src, sr, dst, dr);
}

/* Do what the job has collected, or forget it */
s32 vo_draw_end(u32 job, bool ok)
{
	s32 ret = ok ? vgs->end(job) : 0;

	if (ret || !ok)
		vgs->cancel(job);
	module_put(vgs_owner);
	mutex_unlock(&vgs_lock);
	return ret;
}
