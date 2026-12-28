// SPDX-License-Identifier: GPL-2.0
/*
 * The groups and channels, and everything that changes them.
 */
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include "vpu.h"

DEFINE_MUTEX(vpu_mutex);	/* the hardware, the registers, the buffers */
DEFINE_SPINLOCK(vpu_lock);	/* the queue of pictures and who gets them */

static struct vpu_grp *vpu_grps[VPU_GRPS];
static DECLARE_BITMAP(nr_used, 16);	/* what the hardware remembers of 16 inputs */

#define WAIT_MS		200	/* for the picture in work */

struct vpu_grp *vpu_grp_find(u32 id)
{
	return id < VPU_GRPS ? vpu_grps[id] : NULL;
}

struct vpu_grp *vpu_grp_get(u32 id)
{
	struct vpu_grp *g;

	spin_lock_bh(&vpu_lock);
	g = vpu_grp_find(id);
	if (g)
		kref_get(&g->kref);
	spin_unlock_bh(&vpu_lock);
	return g;
}

static void grp_release(struct kref *ref)
{
	struct vpu_grp *g = container_of(ref, struct vpu_grp, kref);

	kfree(g);
}

void vpu_grp_put(struct vpu_grp *g)
{
	kref_put(&g->kref, grp_release);
}

/* No new picture is started until grp_resume(); wait for the one in work */
static int grp_pause(struct vpu_grp *g, u32 ms)
{
	spin_lock_bh(&vpu_lock);
	g->hold++;
	spin_unlock_bh(&vpu_lock);
	return wait_event_timeout(g->wait, !READ_ONCE(g->running), msecs_to_jiffies(ms)) ? 0 : -1;
}

static void grp_resume(struct vpu_grp *g)
{
	spin_lock_bh(&vpu_lock);
	g->hold--;
	spin_unlock_bh(&vpu_lock);
	vpu_job_wake();
}

/* Forget the picture that waits */
void vpu_grp_drop_frame(struct vpu_grp *g)
{
	struct video_frame_info f;
	bool had;

	spin_lock_bh(&vpu_lock);
	had = g->has_frame;
	f = g->frame;
	g->has_frame = false;
	if (had && !g->running)
		g->done_seq = g->seq;
	spin_unlock_bh(&vpu_lock);
	if (had)
		vpu_frame_unref(&f, VPU_UID);
	wake_up_all(&g->wait);
}

void vpu_list_clear(struct vpu_chn *ch)
{
	struct vpu_list l;
	u32 i;

	spin_lock_bh(&vpu_lock);
	l = ch->saved;
	ch->saved.cnt = 0;
	spin_unlock_bh(&vpu_lock);
	for (i = 0; i < l.cnt; i++)
		vpu_frame_unref(&l.frame[i], VPU_UID);
}

/* ---- groups ---- */

static int check_grp_attr(const struct vpu_grp_attr *a)
{
	if (a->max_w < 64 || a->max_w > 2592 || a->max_h < 64 || a->max_h > 2048)
		return ERR_PARAM;
	if (a->pixel_format != PIXEL_FORMAT_YUV_SEMIPLANAR_422 &&
	    a->pixel_format != PIXEL_FORMAT_YUV_SEMIPLANAR_420)
		return ERR_PARAM;
	if (a->die_mode > 2 || a->nr > 1 || a->apc > 1 || a->purple > 1 || a->gamma > 1 ||
	    a->chroma > 1 || a->lc > 1 || a->hist > 1 || a->ie > 1)
		return ERR_PARAM;
	return 0;
}

static void nr_idx_put(struct vpu_grp *g)
{
	u32 i;

	for (i = 0; i < VPU_BLKS; i++) {
		if (g->nr_idx[i] < 16)
			clear_bit(g->nr_idx[i], nr_used);
		g->nr_idx[i] = g->id + 64;
	}
}

/* The noise reduction has one of 16 states for each half of a picture */
static bool nr_idx_get(struct vpu_grp *g)
{
	u32 i;

	nr_idx_put(g);
	for (i = 0; i < g->regs.in.num; i++) {
		u32 idx = find_first_zero_bit(nr_used, 16);

		if (idx >= 16) {
			nr_idx_put(g);
			memset(g->nr_idx, 0xff, sizeof(g->nr_idx));
			return false;
		}
		set_bit(idx, nr_used);
		g->nr_idx[i] = idx;
	}
	return true;
}

static void set_switches(struct vpu_grp *g)
{
	const struct vpu_grp_attr *a = &g->attr;
	struct vpu_in_cfg *c = &g->in;
	u32 i;

	c->apc = a->apc;
	c->purple = a->purple;
	c->gamma = a->gamma;
	c->chroma = a->chroma;
	c->lc = a->lc;
	c->hist = a->hist;
	for (i = 0; i < VPU_BLKS; i++)
		c->nr_idx[i] = g->nr_idx[i];
}

/* The buffers that the switches need, then the switches */
static int apply_effects(struct vpu_grp *g)
{
	nr_idx_put(g);
	g->nr_on = g->attr.nr && nr_idx_get(g);
	if (g->attr.nr && !g->nr_on)
		FY_LOG(FY_LOG_ERR, FY_ID_VPSS, "group %u: no more noise reduction\n", g->id);
	if (g->nr_on && vpu_nr_get(g)) {
		g->nr_on = false;
		return ERR_PERM;
	}
	if (!g->nr_on)
		vpu_nr_put(g);

	if (g->attr.hist && vpu_mem_alloc(&g->hist_mem, g->id, "vpu_hist", sizeof(g->hist.bin)))
		return ERR_PERM;
	if (g->attr.hist)
		vpu_set_hist_addr(&g->regs, g->hist_mem.phys);
	else
		vpu_mem_free(&g->hist_mem);
	if (g->nr_on)
		vpu_set_nr_addr(&g->regs, g->diff_mem.phys);
	g->in.nr = g->nr_on;
	set_switches(g);
	vpu_set_effects(&g->regs, &g->in);
	return 0;
}

static int pkg_alloc(struct vpu_grp *g, u32 blk)
{
	struct vpu_mem m = { };

	if (g->regs.pkg[blk].virt)
		return 0;
	if (vpu_mem_alloc(&m, g->id, "vpu_pkg", VPU_PKG_ROOM))
		return ERR_NOMEM;
	g->regs.pkg[blk].phys = m.phys;
	g->regs.pkg[blk].virt = m.virt;
	if (blk)
		memcpy(m.virt, g->regs.pkg[0].virt, VPU_PKG_SIZE);
	else
		vpu_pkg_setup(&g->regs, vpu_mem_noise());
	return 0;
}

/* The input's size or format is new */
int vpu_grp_config_input(struct vpu_grp *g)
{
	u32 i;
	int ret;

	/* A picture may be wider than the group's, if it is lower */
	if (g->in.w > VPU_MAX_BLK_W && pkg_alloc(g, 1))
		return ERR_NOMEM;
	set_switches(g);
	ret = vpu_set_input(&g->regs, &g->in);
	if (ret)
		return ret;
	ret = apply_effects(g);
	for (i = 0; i < VPU_CHNS; i++)
		g->chn[i].dirty = true;
	vpu_enable_module(&g->regs, VPU_M0_GROUP, true);
	return ret;
}

static enum vpu_fmt input_fmt(u32 pixel_format)
{
	return pixel_format == PIXEL_FORMAT_YUV_SEMIPLANAR_420 ? VPU_FMT_420 : VPU_FMT_422;
}

/* Everything but the struct, which others may still look at */
static void grp_free(struct vpu_grp *g)
{
	u32 i;

	for (i = 0; i < VPU_CHNS; i++)
		vpu_list_clear(&g->chn[i]);
	for (i = 0; i < VPU_PIC_CNT; i++)
		if (g->kept[i].phys) {
			vpu_pic_unref(&g->kept[i], VPU_UID);
			g->kept[i].phys = 0;
		}
	if (g->kept_in.phys[0])
		vpu_frame_unref(&g->kept_in, VPU_UID);
	g->kept_in.phys[0] = 0;
	if (g->field_kept)
		vpu_frame_unref(&g->field, VPU_UID);
	g->field_kept = false;
	nr_idx_put(g);
	vpu_nr_put(g);
	vpu_mem_free(&g->hist_mem);
	for (i = 0; i < VPU_BLKS; i++) {
		struct vpu_mem m = { g->regs.pkg[i].phys, g->regs.pkg[i].virt, VPU_PKG_ROOM };

		vpu_mem_free(&m);
		memset(&g->regs.pkg[i], 0, sizeof(g->regs.pkg[i]));
	}
}

int vpu_grp_create(u32 id, const struct vpu_grp_attr *attr)
{
	struct vpu_grp *g;
	u32 i;
	int ret;

	g = kzalloc_obj(*g);
	if (!g)
		return ERR_NOBUF;
	kref_init(&g->kref);
	mutex_init(&g->lock);
	init_waitqueue_head(&g->wait);
	g->id = id;
	g->attr = *attr;
	g->regs.slice_chn = -1;
	g->rate_src = -1;
	g->rate_dst = -1;
	for (i = 0; i < VPU_CHNS; i++) {
		struct vpu_chn *ch = &g->chn[i];

		ch->mode.rate = VPU_RATE_NONE;
		ch->mode.src_rate = -1;
		ch->mode.dst_rate = -1;
		ch->level[0] = VPU_SCALER_AUTO;
		ch->level[1] = VPU_SCALER_AUTO;
	}
	for (i = 0; i < VPU_BLKS; i++)
		g->nr_idx[i] = id + 64;

	mutex_lock(&vpu_mutex);
	if (vpu_grp_find(id)) {
		ret = ERR_EXIST;
		goto fail;
	}
	ret = check_grp_attr(attr);
	if (ret)
		goto fail;
	ret = pkg_alloc(g, 0);
	if (ret)
		goto fail;
	g->in.fmt = input_fmt(attr->pixel_format);
	g->in.rate = VPU_RATE_NONE;
	g->in.w = attr->max_w;
	g->in.h = attr->max_h;
	g->in_w = attr->max_w;
	ret = vpu_grp_config_input(g);
	if (ret)
		goto fail;

	spin_lock_bh(&vpu_lock);
	vpu_grps[id] = g;
	spin_unlock_bh(&vpu_lock);
	mutex_unlock(&vpu_mutex);
	return 0;

fail:
	grp_free(g);
	mutex_unlock(&vpu_mutex);
	vpu_grp_put(g);
	return ret;
}

/* The caller holds g->lock and a reference */
static int grp_destroy(struct vpu_grp *g)
{
	spin_lock_bh(&vpu_lock);
	if (g->dying) {
		spin_unlock_bh(&vpu_lock);
		return ERR_UNEXIST;
	}
	g->dying = true;
	g->started = false;
	vpu_grps[g->id] = NULL;
	spin_unlock_bh(&vpu_lock);

	vpu_grp_drop_frame(g);
	/* The hardware is reset if a picture takes too long, so this ends */
	wait_event(g->wait, !READ_ONCE(g->running));
	mutex_lock(&vpu_mutex);
	grp_free(g);
	mutex_unlock(&vpu_mutex);
	wake_up_all(&g->wait);
	vpu_grp_put(g);
	return 0;
}

int vpu_grp_destroy(u32 id)
{
	struct vpu_grp *g = vpu_grp_get(id);
	int ret;

	if (!g)
		return ERR_UNEXIST;
	ret = mutex_lock_interruptible(&g->lock) ? -ERESTARTSYS : 0;
	if (!ret) {
		ret = grp_destroy(g);
		mutex_unlock(&g->lock);
	}
	vpu_grp_put(g);
	return ret;
}

void vpu_grp_destroy_all(void)
{
	struct vpu_grp *g;
	u32 i;

	for (i = 0; i < VPU_GRPS; i++) {
		g = vpu_grp_get(i);
		if (!g)
			continue;
		mutex_lock(&g->lock);
		grp_destroy(g);
		mutex_unlock(&g->lock);
		vpu_grp_put(g);
	}
	for (i = 0; i < VPU_GLOBALS; i++) {
		struct vpu_global_cfg off = {
			.idx = i, .pixel_format = PIXEL_FORMAT_YUV_SEMIPLANAR_422,
		};

		vpu_global_set(&off);
		mutex_lock(&vpu_mutex);
		memset(&vpu_global[i], 0, sizeof(vpu_global[i]));
		mutex_unlock(&vpu_mutex);
	}
}

int vpu_grp_set_attr(struct vpu_grp *g, const struct vpu_grp_attr *attr)
{
	int ret;

	if (!memcmp(&g->attr, attr, sizeof(*attr)))
		return 0;
	if (grp_pause(g, WAIT_MS)) {
		grp_resume(g);
		return 0x48;
	}
	ret = check_grp_attr(attr);
	if (!ret && (attr->max_w != g->attr.max_w || attr->max_h != g->attr.max_h ||
		     attr->pixel_format != g->attr.pixel_format))
		ret = ERR_PARAM;
	if (!ret) {
		mutex_lock(&vpu_mutex);
		g->attr = *attr;
		ret = apply_effects(g);
		mutex_unlock(&vpu_mutex);
	}
	spin_lock_bh(&vpu_lock);
	g->started = true;		/* the vendor's module does this too */
	spin_unlock_bh(&vpu_lock);
	grp_resume(g);
	return ret;
}

int vpu_grp_start(struct vpu_grp *g)
{
	spin_lock_bh(&vpu_lock);
	g->started = true;
	spin_unlock_bh(&vpu_lock);
	return 0;
}

int vpu_grp_stop(struct vpu_grp *g)
{
	bool was;
	int ret;

	spin_lock_bh(&vpu_lock);
	was = g->started;
	g->started = false;
	spin_unlock_bh(&vpu_lock);
	if (was)
		vpu_grp_drop_frame(g);
	ret = grp_pause(g, WAIT_MS) ? ERR_STOP : 0;
	grp_resume(g);
	return ret;
}

int vpu_grp_set_palette(struct vpu_grp *g, u32 c, const struct vpu_palette *p)
{
	u32 slot = min(c, 2u);

	vpu_set_palette(&g->regs, slot, p->idx, p->half, p->color);
	return 0;
}

/* ---- channels ---- */

int vpu_chn_set_attr(struct vpu_grp *g, u32 c, const struct vpu_crop *a)
{
	struct vpu_chn *ch = &g->chn[c];
	u32 w = g->in_w, h = g->in.h;
	int ret = 0;

	mutex_lock(&vpu_mutex);
	/* The vendor's module keeps what it was given even if it is wrong */
	if (ch->mode.w > VPU_MAX_BLK_W) {
		ret = ERR_PARAM;
	} else if (a->en) {
		if (a->w > w || a->h > h || a->x > w - a->w || a->y > h - a->h)
			ret = ERR_PARAM;
	}
	if (!ret) {
		ch->attr = *a;
		ch->dirty = true;
	}
	mutex_unlock(&vpu_mutex);
	return ret;
}

static bool within(u32 v, u32 lo, u32 hi)
{
	return v >= lo && v <= hi;
}

static bool fmt_is(u32 v, bool f422, bool f420, bool mb)
{
	return (f422 && v == PIXEL_FORMAT_YUV_SEMIPLANAR_422) ||
	       (f420 && v == PIXEL_FORMAT_YUV_SEMIPLANAR_420) ||
	       (mb && v == PIXEL_FORMAT_YUV_420_BLOCK);
}

static bool is_tile(u32 compress)
{
	return compress == COMPRESS_MODE_TILE_192 || compress == COMPRESS_MODE_TILE_224 ||
	       compress == COMPRESS_MODE_TILE_256;
}

static int check_chn(u32 c, const struct vpu_chn_mode *m)
{
	bool user = m->mode == VPU_MODE_USER;

	switch (c) {
	case 0:
		if (m->mean > 1 || m->bgm > 1 || m->cpy > 1)
			return ERR_PARAM;
		if (m->mean && m->mean_ratio != 1 && m->mean_ratio != 4 &&
		    m->mean_ratio != 8 && m->mean_ratio != 16)
			return ERR_PARAM;
		if (user && (!within(m->w, 16, 2592) ||
			     !fmt_is(m->pixel_format, true, true, true) ||
			     (m->compress && m->compress != COMPRESS_MODE_SLICE &&
			      !is_tile(m->compress))))
			return ERR_PARAM;
		break;
	case 1:
		if (user && (!within(m->w, 16, 1920) ||
			     !fmt_is(m->pixel_format, true, true, true) ||
			     (m->compress && !is_tile(m->compress))))
			return ERR_PARAM;
		break;
	case 2:
		if (m->rgb > 2 || m->rgb_mode > 2)
			return ERR_PARAM;
		if (user && (!within(m->w, 16, 2592) || m->compress ||
			     (m->pixel_format != PIXEL_FORMAT_RGB &&
			      !fmt_is(m->pixel_format, true, true, false))))
			return ERR_PARAM;
		break;
	case 3:
		if (user && (!within(m->w, 16, 2592) ||
			     !fmt_is(m->pixel_format, true, false, false) ||
			     (m->compress && m->compress != COMPRESS_MODE_SLICE)))
			return ERR_PARAM;
		break;
	case 4:
		if (user && (!within(m->w, 16, 1920) || m->compress ||
			     !fmt_is(m->pixel_format, true, false, false)))
			return ERR_PARAM;
		break;
	}
	return 0;
}

static int check_global(u32 c, const struct vpu_chn_mode *m)
{
	const struct vpu_global *gl;

	if (m->global >= VPU_GLOBALS)
		return ERR_PARAM;
	gl = &vpu_global[m->global];
	if (!gl->cfg.pixel_format)	/* never set up */
		return 0;
	if (m->mode != VPU_MODE_USER || m->pixel_format != gl->cfg.pixel_format)
		return ERR_PARAM;
	if (c < 2 && m->pixel_format == PIXEL_FORMAT_YUV_420_BLOCK &&
	    (m->x | m->y | m->w | m->h) & 15)
		return ERR_PARAM;
	/* The vendor's module writes outside of the picture then */
	if (m->w > gl->cfg.w || m->x > gl->cfg.w - m->w ||
	    m->h > gl->cfg.h || m->y > gl->cfg.h - m->h)
		return ERR_PARAM;
	return 0;
}

static int check_rates(const struct vpu_chn_mode *m)
{
	if (m->src_rate < -1 || m->dst_rate < -1 || (m->src_rate == -1) != (m->dst_rate == -1) ||
	    m->src_rate > 50 || m->dst_rate > m->src_rate)
		return ERR_PARAM;
	if (m->compress == COMPRESS_MODE_SLICE)
		return m->rate % 5 || !within(m->rate, 40, 70) ? ERR_PARAM : 0;
	if (!m->compress)
		return m->rate && m->rate != VPU_RATE_NONE ? ERR_PARAM : 0;
	return 0;
}

int vpu_chn_check_mode(u32 c, const struct vpu_chn_mode *m)
{
	int ret;

	if (m->mode > VPU_MODE_USER)
		return ERR_PARAM;
	if (m->mode == VPU_MODE_USER && !within(m->h, 16, 2048))
		return ERR_PARAM;
	ret = check_chn(c, m);
	if (!ret && m->use_global > 1)
		ret = ERR_PARAM;
	if (!ret && m->use_global)
		ret = check_global(c, m);
	if (!ret && is_tile(m->compress) &&
	    (m->w < 176 || m->pixel_format != PIXEL_FORMAT_YUV_SEMIPLANAR_420))
		ret = ERR_PARAM;
	if (!ret && m->compress == COMPRESS_MODE_SLICE &&
	    m->pixel_format != PIXEL_FORMAT_YUV_SEMIPLANAR_422)
		ret = ERR_PARAM;
	return ret ? ret : check_rates(m);
}

/* What the hardware can do depends on the group's input */
static int check_mode_hw(struct vpu_grp *g, u32 c, const struct vpu_chn_mode *m)
{
	if (g->in.w <= VPU_MAX_BLK_W)
		return m->w > VPU_MAX_BLK_W || (c == 1 && m->w > 960) ? ERR_PARAM : 0;
	/* The vendor's module takes it, and then makes only the left half */
	if (m->compress == COMPRESS_MODE_SLICE)
		return ERR_SUPPORT;
	return is_tile(m->compress) && m->w < 352 ? ERR_PARAM : 0;
}

int vpu_chn_set_mode(struct vpu_grp *g, u32 c, struct vpu_chn_mode *m)
{
	struct vpu_chn *ch = &g->chn[c];
	int ret;

	if (!memcmp(&ch->mode, m, sizeof(*m)))
		return 0;
	mutex_lock(&vpu_mutex);
	ret = vpu_chn_check_mode(c, m);
	mutex_unlock(&vpu_mutex);
	if (ret)
		return ret;
	if (ch->depth && m->use_global)
		return ERR_PERM;

	grp_pause(g, 2000);
	mutex_lock(&vpu_mutex);
	if (m->mode == VPU_MODE_AUTO) {
		memset(m, 0, sizeof(*m));
		m->rate = VPU_RATE_NONE;
		m->src_rate = -1;
		m->dst_rate = -1;
	} else {
		ret = check_mode_hw(g, c, m);
	}
	if (ret)
		memset(m, 0, sizeof(*m));
	ch->mode = *m;
	ch->dirty = true;
	mutex_unlock(&vpu_mutex);
	grp_resume(g);
	return ret;
}

int vpu_chn_enable(struct vpu_grp *g, u32 c)
{
	struct mpp_chn src = { FY_ID_VPSS, g->id, c };
	struct mpp_bind_dest dest = { };
	struct vpu_chn *ch = &g->chn[c];
	bool bound;

	bound = !SYS_GetBindbySrc(&src, &dest);
	spin_lock_bh(&vpu_lock);
	if (!ch->enabled && bound)
		ch->bind = dest;
	spin_unlock_bh(&vpu_lock);
	mutex_lock(&vpu_mutex);
	if (!ch->enabled) {
		ch->enabled = true;
		ch->dirty = true;
	}
	mutex_unlock(&vpu_mutex);
	return 0;
}

int vpu_chn_disable(struct vpu_grp *g, u32 c)
{
	struct vpu_chn *ch = &g->chn[c];

	if (grp_pause(g, WAIT_MS)) {
		grp_resume(g);
		return 0x48;
	}
	mutex_lock(&vpu_mutex);
	ch->enabled = false;
	ch->got = 0;
	ch->put = 0;
	ch->sub_err = 0;
	ch->frame_acc = 0;
	vpu_list_clear(ch);
	mutex_unlock(&vpu_mutex);
	wake_up_all(&g->wait);
	grp_resume(g);
	return 0;
}

int vpu_chn_set_depth(struct vpu_grp *g, u32 c, u32 depth)
{
	struct vpu_chn *ch = &g->chn[c];
	int ret = 0;

	if (depth > VPU_MAX_DEPTH)
		return ERR_PARAM;
	mutex_lock(&vpu_mutex);
	if (ch->mode.use_global)
		ret = ERR_PERM;
	else
		ch->depth = depth;
	if (!ret && !depth)
		vpu_list_clear(ch);
	mutex_unlock(&vpu_mutex);
	wake_up_all(&g->wait);
	return ret;
}

/* The size that masks and logos must fit in: the channel's, once it has one */
static void overlay_size(const struct vpu_chn *ch, u32 *w, u32 *h)
{
	*w = ch->mode.mode == VPU_MODE_USER ? ch->mode.w : ch->w;
	*h = ch->mode.mode == VPU_MODE_USER ? ch->mode.h : ch->h;
}

int vpu_chn_set_mask(struct vpu_grp *g, u32 c, const struct vpu_mask *m)
{
	struct vpu_chn *ch = &g->chn[c];
	u32 w, h, i;

	overlay_size(ch, &w, &h);
	for (i = 0; i < VPU_RECTS; i++) {
		const struct vpu_rect *r = &m->rect[i];

		if (m->en[i] > 1)
			return ERR_PARAM;
		if (m->en[i] && (m->mode > 1 || m->size > 1 || r->w > w || r->x > w - r->w ||
				 r->h > h || r->y > h - r->h))
			return ERR_PARAM;
	}
	mutex_lock(&vpu_mutex);
	ch->mask = *m;
	ch->overlay_dirty = true;
	mutex_unlock(&vpu_mutex);
	return 0;
}

int vpu_chn_set_logo(struct vpu_grp *g, u32 c, const struct vpu_logo *l)
{
	struct vpu_chn *ch = &g->chn[c];
	u32 w, h, row;
	int fmt;

	if (l->idx >= VPU_RECTS)
		return ERR_PARAM;
	if (l->en) {
		overlay_size(ch, &w, &h);
		if (l->w > w || l->x > w - l->w || l->h > h || l->y > h - l->h)
			return ERR_PARAM;
		fmt = vpu_logo_fmt(l->fmt);
		if (fmt < 0 || l->rgb_mode > 1 || l->cut_x > 4096 || l->cut_y > 4096 ||
		    l->stride > 0xffff)
			return ERR_PARAM;
		/* The vendor's module lets the VPU read from any address */
		row = DIV_ROUND_UP((l->cut_x + l->w) * vpu_logo_bits(fmt), 8);
		if (l->w && l->h &&
		    l->stride * (l->cut_y + l->h - 1) + row > vpu_mem_room(l->phys))
			return ERR_PARAM;
	}
	mutex_lock(&vpu_mutex);
	ch->logo[l->idx] = *l;
	ch->overlay_dirty = true;
	mutex_unlock(&vpu_mutex);
	return 0;
}

int vpu_chn_set_filter(struct vpu_grp *g, u32 c, const struct vpu_filter *f)
{
	u32 level;

	if (f->level > VPU_SCALER_AUTO || f->vertical > 1)
		return ERR_PARAM;
	if (c == 4)
		return ERR_SCALER;
	mutex_lock(&vpu_mutex);
	g->chn[c].level[f->vertical] = f->level;
	if (f->level != VPU_SCALER_AUTO)
		level = f->level;
	else if (f->vertical)
		level = vpu_auto_filter(g->in.h, g->chn[c].out.h, 1);
	else
		level = vpu_auto_filter(g->in.w, g->chn[c].out.w, 0);
	vpu_set_filter(&g->regs, c, f->vertical, level);
	mutex_unlock(&vpu_mutex);
	return 0;
}

/* ---- global pictures: channels of several groups write parts of one ---- */

int vpu_global_set(const struct vpu_global_cfg *c)
{
	struct vpu_global *gl;
	u32 luma, chroma, blk;
	int ret = 0;

	if (c->idx >= VPU_GLOBALS || c->en > 1 ||
	    !fmt_is(c->pixel_format, true, true, true))
		return ERR_PARAM;
	if (c->pixel_format == PIXEL_FORMAT_YUV_420_BLOCK && (c->w | c->h) & 15)
		return ERR_PARAM;
	if (c->en && (!within(c->w, 16, 8192) || !within(c->h, 16, 8192)))
		return ERR_PARAM;

	mutex_lock(&vpu_mutex);
	gl = &vpu_global[c->idx];
	if (c->en && !gl->on) {
		luma = c->w * c->h;
		chroma = c->pixel_format == PIXEL_FORMAT_YUV_SEMIPLANAR_422 ? luma : luma / 2;
		blk = VB_GetBlkBySize(ALIGN(luma, 32) + ALIGN(chroma, 32), VPU_UID, NULL);
		if (blk == VB_INVALID) {
			/* As the vendor's: no error, and no picture */
			FY_LOG(FY_LOG_ERR, FY_ID_VPSS, "no buffer for global picture %u\n",
			       c->idx);
		} else {
			gl->on = true;
			gl->pixel_format = c->pixel_format;
			gl->w = c->w;
			gl->h = c->h;
			gl->phys = VB_Handle2Phys(blk);
			gl->pool = VB_Handle2PoolId(blk);
			gl->chroma = gl->phys + luma;
		}
	} else if (!c->en && gl->on) {
		/* A picture in work has a reference of its own */
		VB_UserSub(gl->pool, gl->phys, VPU_UID);
		gl->on = false;
	}
	gl->cfg = *c;
	mutex_unlock(&vpu_mutex);
	return ret;
}

void vpu_global_get(struct vpu_global_cfg *c)
{
	mutex_lock(&vpu_mutex);
	*c = vpu_global[c->idx].cfg;
	mutex_unlock(&vpu_mutex);
}
