// SPDX-License-Identifier: GPL-2.0
/*
 * The pictures' way: received from user space or the module before, set up for
 * the hardware, and sent on.
 *
 * Everything but vpu_job_receive() is done by one work item under vpu_mutex.
 * The interrupt only says that the picture is ready.
 */
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/string.h>
#include <linux/workqueue.h>

#include "vpu.h"

#define JOB_TIMEOUT	HZ	/* a picture takes some ten ms at most */

static struct workqueue_struct *vpu_wq;
static void job_work(struct work_struct *work);
static void job_timeout(struct work_struct *work);
static DECLARE_WORK(vpu_work, job_work);
static DECLARE_DELAYED_WORK(vpu_dog, job_timeout);

static struct vpu_grp *cur;	/* whose picture the hardware has */
static u64 arrivals;

void vpu_job_wake(void)
{
	queue_work(vpu_wq, &vpu_work);
}

/* For debugging: pictures wait until this is 0 again */
static bool stopped;

void vpu_job_stop(bool stop)
{
	WRITE_ONCE(stopped, stop);
	vpu_job_wake();
}

bool vpu_job_active(void)
{
	return READ_ONCE(cur);
}

u32 vpu_job_queued(void)
{
	struct vpu_grp *g;
	u32 i, n = 0;

	spin_lock_bh(&vpu_lock);
	for (i = 0; i < VPU_GRPS; i++) {
		g = vpu_grp_find(i);
		n += g && g->has_frame;
	}
	spin_unlock_bh(&vpu_lock);
	return n;
}

void vpu_rate_add(struct vpu_rate *r)
{
	u64 now = SYS_GetTimeStamp();

	if (r->cnt)
		r->mean = (r->mean * (r->cnt - 1) + (u32)(now - r->last)) / r->cnt;
	r->last = now;
	r->cnt = min(r->cnt + 1, 10u);
}

/* ---- pictures come in ---- */

/* Takes a reference to the picture. May be called where sleeping is not allowed. */
int vpu_job_receive(u32 id, const struct video_frame_info *f, u32 *seq)
{
	struct video_frame_info old;
	struct vpu_grp *g;
	bool had = false;
	int ret;

	g = vpu_grp_get(id);
	if (!g)
		return ERR_UNEXIST;
	ret = ERR_STOPPED;
	if (!READ_ONCE(g->started))
		goto out;
	ret = ERR_PARAM;
	if (f->width < 64 || f->width > 2592 || f->height < 64 || f->height > 2048 ||
	    f->width * f->height > g->attr.max_w * g->attr.max_h || !f->phys[0])
		goto out;
	ret = vpu_frame_ref(f, VPU_UID);
	if (ret)
		goto out;

	spin_lock_bh(&vpu_lock);
	if (g->started) {
		vpu_rate_add(&g->rate);
		g->st.received = g->rate.last;
		if (!g->st.first) {
			g->st.first = g->rate.last;
			g->st.last_mean = g->rate.last;
		}
		/* Only the newest one waits */
		had = g->has_frame;
		old = g->frame;
		g->frame = *f;
		g->has_frame = true;
		g->arrival = arrivals++;
		g->seq++;
		if (seq)
			*seq = g->seq;
		if (had)
			g->st.lost++;
	} else {
		ret = ERR_STOPPED;
		old = *f;
		had = true;
	}
	spin_unlock_bh(&vpu_lock);
	if (had)
		vpu_frame_unref(&old, VPU_UID);
	vpu_job_wake();
out:
	vpu_grp_put(g);
	return ret;
}

/* ---- the input ---- */

static int frame_fmt(const struct vpu_grp *g, const struct video_frame_info *f,
		     struct vpu_in_cfg *c)
{
	c->rate = VPU_RATE_NONE;
	if (f->pixel_format == PIXEL_FORMAT_YUV_SEMIPLANAR_420) {
		c->fmt = VPU_FMT_420;
		return 0;
	}
	if (f->pixel_format != PIXEL_FORMAT_YUV_SEMIPLANAR_422) {
		/* The decoder's own layouts are taken for what the group has */
		c->fmt = g->in.fmt;
		c->rate = g->in.rate;
		return 0;
	}
	switch (f->compress_mode) {
	case COMPRESS_MODE_NONE:
		c->fmt = f->field == VIDEO_FIELD_INTERLACED ? VPU_FMT_422_FIELD : VPU_FMT_422;
		return 0;
	case COMPRESS_MODE_SLICE:
		c->fmt = VPU_FMT_422_SLICE;
		c->rate = VPU_RATE_SLICE;
		return 0;
	case COMPRESS_MODE_1D_128:
		c->fmt = VPU_FMT_422_1D;
		c->rate = VPU_RATE_1D_128;
		return 0;
	case COMPRESS_MODE_1D_160:
		c->fmt = VPU_FMT_422_1D;
		c->rate = VPU_RATE_1D_160;
		return 0;
	case COMPRESS_MODE_1D_192:
		c->fmt = VPU_FMT_422_1D;
		c->rate = VPU_RATE_1D_192;
		return 0;
	default:
		return ERR_PARAM;
	}
}

/* The VPU reads the picture: all of it must be media memory */
static bool frame_in_memory(const struct video_frame_info *f, const struct vpu_in_cfg *c)
{
	u32 luma = f->width * f->height;

	switch (c->fmt) {
	case VPU_FMT_422_FIELD:
		return vpu_mem_room(f->phys[0]) >= luma / 2 &&
		       vpu_mem_room(f->phys[1]) >= luma / 2 &&
		       vpu_mem_room(f->phys[2]) >= luma;
	case VPU_FMT_422_SLICE:
		return vpu_mem_room(f->phys[0]) >= VPU_SLICE_HEAD + luma / 4;
	case VPU_FMT_422_1D:
		luma = DIV_ROUND_UP(f->width, 128) * (c->rate == VPU_RATE_1D_128 ? 128 :
			c->rate == VPU_RATE_1D_160 ? 160 : 192) * f->height;
		return vpu_mem_room(f->phys[0]) >= luma && vpu_mem_room(f->phys[1]) >= luma;
	default:
		return vpu_mem_room(f->phys[0]) >= luma &&
		       vpu_mem_room(f->phys[1]) >= (c->fmt == VPU_FMT_420 ? luma / 2 : luma);
	}
}

/* For a picture from user space, before it is taken */
int vpu_job_check(struct vpu_grp *g, const struct video_frame_info *f)
{
	struct vpu_in_cfg c;
	int ret;

	if (f->width > 2592 || f->height > 2048)
		return ERR_PARAM;
	mutex_lock(&vpu_mutex);
	c = g->in;
	ret = frame_fmt(g, f, &c);
	mutex_unlock(&vpu_mutex);
	if (!ret && f->phys[0] && !frame_in_memory(f, &c))
		ret = ERR_PARAM;
	return ret;
}

static int prepare_input(struct vpu_grp *g)
{
	struct video_frame_info *f = &g->cur;
	struct vpu_in_cfg c = g->in;
	int ret;

	ret = frame_fmt(g, f, &c);
	if (ret)
		return ret;
	if (!frame_in_memory(f, &c))
		return ERR_PARAM;

	c.w = f->width;
	c.h = f->height;
	g->in_w = c.w;
	/* The noise reduction leaves out the last columns of 1920 */
	if (g->attr.nr && c.w >= 0x770 && c.w <= 0x780)
		c.w = 0x770;
	if (c.fmt != g->in.fmt || c.rate != g->in.rate || c.w != g->in.w || c.h != g->in.h)
		g->in_dirty = true;
	if (g->in_dirty) {
		if (g->field_kept)
			vpu_frame_unref(&g->field, VPU_UID);
		g->field_kept = false;
		g->fields = 0;
		g->in = c;
		ret = vpu_grp_config_input(g);
		g->in_dirty = ret;
		if (ret)
			return ret;
	}
	return 0;
}

static void set_input(struct vpu_grp *g)
{
	const struct video_frame_info *f = &g->cur;
	u32 line[2];

	if (g->in.fmt == VPU_FMT_422_FIELD) {
		vpu_mem_lines(g->id, g->fields & 1, line);
		vpu_set_input_fields(&g->regs, g->field.phys[1], f->phys[0], f->phys[1],
				     f->phys[2], line);
	} else if (g->in.fmt == VPU_FMT_422_SLICE) {
		vpu_set_input_addr(&g->regs, f->phys[0] + VPU_SLICE_HEAD, f->phys[1]);
	} else {
		vpu_set_input_addr(&g->regs, f->phys[0], f->phys[1]);
	}
}

/* ---- the channels ---- */

static const struct vo_export_funcs {
	int (*get_frame_timeout)(u32 user, u32 layer, u32 chn,
				 struct video_frame_info *f, s32 ms);
	int (*get_frame)(u32 user, u32 layer, u32 chn, struct video_frame_info *f, s32 ms);
	int (*put_frame)(u32 user, u32 layer, u32 chn, const struct video_frame_info *f);
} *vou_get(struct module **owner)
{
	struct umap_module *m = CMPI_GetModuleById(FY_ID_VOU);

	if (!m || !m->export_funcs || !try_module_get(m->owner))
		return NULL;
	*owner = m->owner;
	return m->export_funcs;
}

/* The video output shows this channel and gives the memory for it */
static int vou_get_frame(struct vpu_grp *g, u32 c)
{
	struct vpu_chn *ch = &g->chn[c];
	const struct vo_export_funcs *vou;
	struct video_frame_info *f = &ch->frame;
	struct mpp_chn dest;
	struct module *owner;
	u32 cnt;
	int ret;

	spin_lock_bh(&vpu_lock);
	cnt = ch->bind.cnt;
	dest = ch->bind.chn[0];
	spin_unlock_bh(&vpu_lock);
	if (!cnt)
		return ERR_UNBOUND;
	if (dest.mod != FY_ID_VOU)
		return ERR_SUPPORT;
	vou = vou_get(&owner);
	if (!vou)
		return ERR_SUPPORT;
	memset(f, 0, sizeof(*f));
	ret = vou->get_frame(VPU_UID, dest.dev, dest.chn, f, 0);
	if (!ret && (!f->width || !f->height || !f->phys[0])) {
		if (f->phys[0])
			vou->put_frame(VPU_UID, dest.dev, dest.chn, f);
		ret = ERR_NOBUF;
	}
	module_put(owner);
	if (ret)
		return ret;
	ch->from_vou = true;
	ch->vou_dev = dest.dev;
	ch->vou_chn = dest.chn;

	/* A cropped channel fills only a part of the window */
	if (ch->attr.en) {
		f->width = min(f->width, max(ALIGN((f->width >> 2), 2), ch->attr.w));
		f->height = min(f->height, max(ALIGN((f->height >> 2), 2), ch->attr.h));
		f->stride[0] = ALIGN(f->width, 8);
	}
	if (f->video_format == 4)
		f->compress_mode = COMPRESS_MODE_SLICE;
	ch->got++;
	return 0;
}

static int vou_put_frame(struct vpu_chn *ch)
{
	const struct vo_export_funcs *vou;
	struct module *owner;
	int ret = 0;

	vou = vou_get(&owner);
	if (vou) {
		ret = vou->put_frame(VPU_UID, ch->vou_dev, ch->vou_chn, &ch->frame);
		module_put(owner);
	}
	ch->from_vou = false;
	ch->put++;
	return ret;
}

static u32 tile_rate(u32 compress)
{
	switch (compress) {
	case COMPRESS_MODE_TILE_192:
		return VPU_RATE_TILE_192;
	case COMPRESS_MODE_TILE_224:
		return VPU_RATE_TILE_224;
	case COMPRESS_MODE_TILE_256:
		return VPU_RATE_TILE_256;
	default:
		return 0;
	}
}

/* The format of a channel's picture; the modes were checked before */
static void output_fmt(struct vpu_out_cfg *o, u32 c, u32 pixel_format, u32 compress, u32 rate)
{
	o->rate = VPU_RATE_NONE;
	if (pixel_format == PIXEL_FORMAT_RGB) {
		o->fmt = VPU_FMT_RGB;
	} else if (pixel_format == PIXEL_FORMAT_YUV_420_BLOCK) {
		o->fmt = VPU_FMT_420_MB;
	} else if (pixel_format == PIXEL_FORMAT_YUV_SEMIPLANAR_420) {
		o->fmt = VPU_FMT_420;
		if (c < 2 && tile_rate(compress)) {
			o->fmt = VPU_FMT_420_TILE;
			o->rate = tile_rate(compress);
		}
	} else {
		o->fmt = VPU_FMT_422;
		if (compress == COMPRESS_MODE_SLICE && (c == 0 || c == 3)) {
			o->fmt = VPU_FMT_422_SLICE;
			o->rate = rate && rate != VPU_RATE_NONE ? rate : VPU_RATE_SLICE;
		}
	}
}

/* The part of the input, if it fits in the input as it is now */
static void output_crop(const struct vpu_grp *g, const struct vpu_crop *a, struct vpu_crop *c)
{
	c->en = 0;
	if (!a->en || !a->w || !a->h || a->w > g->in_w || a->x > g->in_w - a->w ||
	    a->h > g->in.h || a->y > g->in.h - a->h || a->x >= g->in.w)
		return;
	*c = *a;
	c->w = min(c->w, g->in.w - c->x);
}

static int config_chn(struct vpu_grp *g, u32 c, u32 stride)
{
	struct vpu_chn *ch = &g->chn[c];
	const struct vpu_chn_mode *m = &ch->mode;
	bool split = g->in.w > VPU_MAX_BLK_W, user = m->mode == VPU_MODE_USER;
	struct vpu_out_cfg o = { };
	int ret;

	if (user)
		output_fmt(&o, c, m->pixel_format, m->compress, m->rate);
	else
		output_fmt(&o, c, ch->frame.pixel_format, ch->frame.compress_mode, 0);
	if (c == 2 && user)
		o.rgb_mode = m->rgb_mode;
	if (o.rgb_mode == VPU_RGB_AI) {
		if (o.fmt != VPU_FMT_RGB || ch->w != g->ai.w || ch->h != g->ai.h ||
		    !g->ai.real_h || g->ai.real_h >= g->ai.h)
			return ERR_PARAM;
		ch->h = g->ai.real_h;
	}

	o.w = ALIGN(ch->w, 2);
	o.h = ALIGN(ch->h, 2);
	o.stride = user ? o.w : stride;
	if (!split && (o.w > VPU_MAX_BLK_W || (c == 1 && o.w > 960)))
		return ERR_PARAM;
	if (user && (o.fmt == VPU_FMT_420 || o.fmt == VPU_FMT_422))
		o.stride = ALIGN(o.w, o.fmt == VPU_FMT_420 ? 16 : 8);
	if (o.fmt == VPU_FMT_RGB)	/* what the hardware does, too */
		o.stride = ALIGN(o.w, 8);
	if (o.fmt == VPU_FMT_420_TILE) {
		o.w = ALIGN(o.w, split ? 64 : 16);
		o.h = ALIGN(o.h, 16);
	} else if (split) {
		o.w = user ? ALIGN(o.w, 16) : ALIGN_DOWN(o.w, 16);
		o.stride = o.w;
	}
	if (user && m->use_global) {
		const struct vpu_global *gl = &vpu_global[m->global];

		if (!gl->on || m->pixel_format != gl->pixel_format || o.w > gl->w ||
		    m->x > gl->w - o.w || o.h > gl->h || m->y > gl->h - o.h)
			return ERR_PARAM;
		o.global = true;
		o.global_w = gl->w;
	}
	if (c == 0 && user) {
		o.mean_ratio = m->mean && m->mean_ratio > 1 ? m->mean_ratio : 0;
		o.bgm = m->bgm;
	}
	output_crop(g, &ch->attr, &o.crop);

	ret = vpu_set_output(&g->regs, c, &o);
	if (ret)
		return ret;
	ch->out = o;
	if (c < 4 && ch->level[0] == VPU_SCALER_AUTO)
		vpu_set_filter(&g->regs, c, 0, vpu_auto_filter(g->in.w, o.w, 0));
	if (c < 4 && ch->level[1] == VPU_SCALER_AUTO)
		vpu_set_filter(&g->regs, c, 1, vpu_auto_filter(g->in.h, o.h, 1));
	ch->overlay_dirty = true;
	return 0;
}

static void apply_overlays(struct vpu_grp *g, u32 c)
{
	struct vpu_chn *ch = &g->chn[c];
	struct vpu_logo l;
	u32 i;

	ch->overlay_dirty = false;
	if (c == 2 || c == 4)
		return;
	vpu_set_mask(&g->regs, c, &ch->mask);
	for (i = 0; i < VPU_RECTS; i++) {
		l = ch->logo[i];
		l.idx = i;
		vpu_set_logo(&g->regs, c, &l);
	}
}

/* Where a picture's parts are in its buffer, and how much memory it needs */
struct layout {
	u32 align;
	u32 off[3];
	u32 size;
};

static void output_layout(const struct vpu_out_cfg *o, bool roomy, const struct vpu_ai_mode *ai,
			  struct layout *l)
{
	u32 stride = ALIGN(o->stride, 8), luma = stride * o->h;

	memset(l, 0, sizeof(*l));
	l->align = 64;
	switch (o->fmt) {
	case VPU_FMT_420:
		/* The chroma starts at a multiple of 16 lines if there is room */
		l->off[1] = stride * (roomy ? ALIGN(o->h, 16) : o->h);
		l->size = l->off[1] + luma / 2;
		break;
	case VPU_FMT_420_MB:
		l->align = 0x400;
		luma = stride * ALIGN(o->h, 16);
		l->off[1] = ALIGN(luma, 0x400);
		l->size = l->off[1] + luma / 2;
		break;
	case VPU_FMT_420_TILE:
		l->align = 0x400;
		l->size = ALIGN(o->w, 64) * o->h * 3 / 2 * o->rate / 100;
		break;
	case VPU_FMT_422_SLICE:
		l->size = VPU_SLICE_HEAD + ALIGN(o->w * o->h * 2 / 100 * o->rate, 32);
		break;
	case VPU_FMT_RGB:
		l->align = 0x400;
		if (o->rgb_mode == VPU_RGB_PACKED) {
			l->size = luma * 3;
			break;
		}
		/* The small pictures are below the large one */
		if (o->rgb_mode == VPU_RGB_AI)
			luma = stride * ai->h;
		l->off[1] = luma;
		l->off[2] = luma * 2;
		l->size = luma * 3;
		break;
	default:
		l->off[1] = luma;
		l->size = luma * 2;
	}
}

static void describe_frame(struct vpu_grp *g, u32 c)
{
	struct vpu_chn *ch = &g->chn[c];
	const struct vpu_out_cfg *o = &ch->out;
	struct video_frame_info *f = &ch->frame;

	f->field = VIDEO_FIELD_FRAME;
	f->video_format = 0;
	f->compress_mode = COMPRESS_MODE_NONE;
	switch (o->fmt) {
	case VPU_FMT_RGB:
		f->pixel_format = PIXEL_FORMAT_RGB;
		break;
	case VPU_FMT_420:
		f->pixel_format = PIXEL_FORMAT_YUV_SEMIPLANAR_420;
		break;
	case VPU_FMT_420_MB:
		f->pixel_format = PIXEL_FORMAT_YUV_420_BLOCK;
		break;
	case VPU_FMT_420_TILE:
		f->pixel_format = PIXEL_FORMAT_YUV_SEMIPLANAR_420;
		f->compress_mode = o->rate == VPU_RATE_TILE_192 ? COMPRESS_MODE_TILE_192 :
			o->rate == VPU_RATE_TILE_224 ? COMPRESS_MODE_TILE_224 :
			COMPRESS_MODE_TILE_256;
		break;
	case VPU_FMT_422_SLICE:
		f->pixel_format = PIXEL_FORMAT_YUV_SEMIPLANAR_422;
		f->compress_mode = COMPRESS_MODE_SLICE;
		break;
	default:
		f->pixel_format = PIXEL_FORMAT_YUV_SEMIPLANAR_422;
	}
	f->pts = g->cur.pts;
	f->time_ref = g->cur.time_ref;
}

/* A buffer from the common pools */
static int user_buffer(struct vpu_grp *g, u32 c)
{
	struct vpu_chn *ch = &g->chn[c];
	const struct vpu_out_cfg *o = &ch->out;
	struct video_frame_info *f = &ch->frame;
	u32 blk, phys, room, base, i;
	struct layout l;
	bool halves;

	output_layout(o, false, &g->ai, &l);
	blk = VB_GetBlkBySize(ALIGN(l.size, 0x400) + 0x800, VPU_UID, NULL);
	if (blk == VB_INVALID)
		return ERR_NOBUF;
	phys = VB_Handle2Phys(blk);
	base = ALIGN(phys, l.align);
	room = VB_Handle2BlkSize(blk) - (base - phys);
	output_layout(o, true, &g->ai, &l);
	if (l.size > room)
		output_layout(o, false, &g->ai, &l);

	memset(f, 0, sizeof(*f));
	f->pool = VB_Handle2PoolId(blk);
	/* A picture made of two halves is as large as they are together */
	halves = g->regs.in.num > 1 && o->fmt != VPU_FMT_420_TILE;
	f->width = halves ? o->w : ch->mode.w;
	f->height = halves ? ALIGN(ch->mode.h, 2) : ch->mode.h;
	f->stride[0] = o->stride;
	f->stride[1] = o->stride;
	if (l.size > room) {
		VB_UserSub(f->pool, phys, VPU_UID);
		return ERR_NOBUF;
	}

	for (i = 0; i < 3; i++)
		ch->addr[i] = base + l.off[i];
	f->phys[0] = base;
	f->phys[1] = l.off[1] ? ch->addr[1] : 0;
	f->phys[2] = l.off[2] ? ch->addr[2] : 0;
	if (o->fmt == VPU_FMT_422_SLICE) {
		f->header_phys[0] = base;
		ch->addr[0] = base + VPU_SLICE_HEAD;
	} else if (o->rgb_mode == VPU_RGB_PACKED) {
		ch->addr[2] = base;
	} else if (o->rgb_mode == VPU_RGB_AI || ch->mode.rgb == 2) {
		if (c == 2)	/* the other order of the colours */
			swap(ch->addr[0], ch->addr[2]);
	}
	return 0;
}

/* The channel's part of a global picture */
static int global_buffer(struct vpu_grp *g, u32 c)
{
	struct vpu_chn *ch = &g->chn[c];
	const struct vpu_global *gl = &vpu_global[ch->mode.global];
	struct video_frame_info *f = &ch->frame;
	u32 x = ch->mode.x, luma, chroma;

	if (!gl->on || gl->w != ch->out.global_w || VB_UserAdd(gl->pool, gl->phys, VPU_UID))
		return ERR_NOBUF;
	luma = ch->mode.y * gl->w + x;
	chroma = luma;
	if (ch->out.fmt == VPU_FMT_420) {
		chroma = ch->mode.y / 2 * gl->w + x;
	} else if (ch->out.fmt == VPU_FMT_420_MB) {
		luma = ch->mode.y * gl->w + x * 16;
		chroma = luma / 2;
	}
	memset(f, 0, sizeof(*f));
	f->pool = gl->pool;
	f->width = gl->w;
	f->height = gl->h;
	f->stride[0] = ch->out.stride;
	f->stride[1] = ch->out.stride;
	f->phys[0] = gl->phys;
	f->phys[1] = gl->chroma;
	ch->addr[0] = gl->phys + luma;
	ch->addr[1] = gl->chroma + chroma;
	ch->addr[2] = 0;
	return 0;
}

/* The video output's buffer is already in ch->frame */
static int vou_buffer(struct vpu_grp *g, u32 c)
{
	struct vpu_chn *ch = &g->chn[c];
	const struct vpu_out_cfg *o = &ch->out;
	struct video_frame_info *f = &ch->frame;
	u32 base, room;
	struct layout l;

	output_layout(o, false, &g->ai, &l);
	base = ALIGN(f->phys[0], l.align);
	room = vpu_mem_room(base);
	if (o->fmt == VPU_FMT_420 || o->fmt == VPU_FMT_422) {
		l.off[1] = ALIGN(o->w, 8) * o->h;
		l.size = l.off[1] + ALIGN(o->stride, 8) * o->h / (o->fmt == VPU_FMT_420 ? 2 : 1);
	}
	if (l.size > room)
		return ERR_NOBUF;
	f->width = o->w;
	f->height = o->h;
	f->stride[0] = o->stride;
	f->stride[1] = o->stride;
	ch->addr[0] = base;
	ch->addr[1] = l.off[1] ? base + l.off[1] : 0;
	ch->addr[2] = 0;
	f->phys[1] = ch->addr[1];
	f->header_phys[0] = 0;
	if (o->fmt == VPU_FMT_422_SLICE) {
		f->header_phys[0] = base;
		ch->addr[0] = base + VPU_SLICE_HEAD;
	}
	return 0;
}

/* Is this one of the pictures that the channel leaves out? */
static bool rate_skips(struct vpu_chn *ch)
{
	u32 src = ch->mode.src_rate, dst = ch->mode.dst_rate;

	if (ch->mode.src_rate < 0 || ch->mode.dst_rate < 0 || src == dst)
		return false;
	ch->frame_acc += dst;
	if (ch->frame_acc < src)
		return true;
	ch->frame_acc -= src;
	return false;
}

/* True if the channel makes a picture of this frame */
static bool prepare_chn(struct vpu_grp *g, u32 c)
{
	struct vpu_chn *ch = &g->chn[c];
	bool user = ch->mode.mode == VPU_MODE_USER;
	u32 w, h, stride = 0;
	struct vpu_out_cfg o;
	int ret;

	if (!ch->enabled)
		return false;
	if (user) {
		if (rate_skips(ch))
			return false;
		w = ch->mode.w;
		h = ch->mode.h;
	} else {
		if (vou_get_frame(g, c))
			return false;
		w = ch->frame.width;
		h = ch->frame.height;
		stride = ch->frame.stride[0];
		output_fmt(&o, c, ch->frame.pixel_format, ch->frame.compress_mode, 0);
		if (ch->out.stride != stride || ch->out.fmt != o.fmt || ch->out.rate != o.rate)
			ch->dirty = true;
	}
	if (ch->dirty || ch->w != w || ch->h != h) {
		ch->w = w;
		ch->h = h;
		ret = config_chn(g, c, stride);
		ch->w = w;
		ch->h = h;
		ch->valid = !ret;
		ch->dirty = false;
		if (ret)
			FY_LOG(FY_LOG_ERR, FY_ID_VPSS,
			       "group %u channel %u: cannot make %ux%u: %#x\n",
			       g->id, c, w, h, ret);
	}
	if (ch->overlay_dirty && ch->valid)
		apply_overlays(g, c);

	ret = ERR_PARAM;
	if (ch->valid) {
		if (!user)
			ret = vou_buffer(g, c);
		else if (ch->out.global)
			ret = global_buffer(g, c);
		else
			ret = user_buffer(g, c);
	}
	if (ret) {
		if (ch->from_vou)
			vou_put_frame(ch);
		return false;
	}
	describe_frame(g, c);
	vpu_set_output_addr(&g->regs, c, &ch->out, ch->addr);
	return true;
}

/* The small pictures that come with channel 0 */
static void prepare_pics(struct vpu_grp *g, bool chn0)
{
	const struct vpu_out_cfg *o = &g->chn[0].out;
	const struct vpu_chn_mode *m = &g->chn[0].mode;
	struct vpu_pic *p = g->pic;
	u32 r = o->mean_ratio, cmean;

	memset(g->pic, 0, sizeof(g->pic));
	if (chn0 && m->mode == VPU_MODE_USER) {
		if (m->bgm) {
			p[VPU_PIC_BGM].w = ALIGN(o->w >> 3, 8);
			p[VPU_PIC_BGM].h = ALIGN(o->h, 16) >> 3;
			vpu_pic_get(VPU_PIC_BGM, &p[VPU_PIC_BGM],
				    p[VPU_PIC_BGM].w * p[VPU_PIC_BGM].h);
		}
		if (m->cpy) {
			p[VPU_PIC_CPY].w = ALIGN(o->w >> 4, 8);
			p[VPU_PIC_CPY].h = o->h >> 4;
			vpu_pic_get(VPU_PIC_CPY, &p[VPU_PIC_CPY],
				    p[VPU_PIC_CPY].w * p[VPU_PIC_CPY].h);
		}
		if (r) {
			p[VPU_PIC_MEAN].w = ALIGN_DOWN(o->w / r, 8);
			p[VPU_PIC_MEAN].h = o->h / r;
			cmean = vpu_mem_cmean(ALIGN(o->w / r * 2, 8) * (o->h / r));
			if (cmean && !vpu_pic_get(VPU_PIC_MEAN, &p[VPU_PIC_MEAN],
						  ALIGN(o->w / r, 8) * (o->h / r)))
				vpu_set_mean_addr(&g->regs, p[VPU_PIC_MEAN].phys, cmean, r);
		}
	}
	if (p[VPU_PIC_BGM].phys)
		vpu_set_bgm_addr(&g->regs, p[VPU_PIC_BGM].phys);
	if (p[VPU_PIC_CPY].phys)
		vpu_set_cpy_addr(&g->regs, p[VPU_PIC_CPY].phys);
	vpu_enable_module(&g->regs, VPU_M0_BGM, p[VPU_PIC_BGM].phys);
	vpu_enable_module(&g->regs, VPU_M0_CPY, p[VPU_PIC_CPY].phys);
	vpu_enable_module(&g->regs, VPU_M0_MEAN, p[VPU_PIC_MEAN].phys);
}

static void set_nr_refs(struct vpu_grp *g)
{
	u32 old[VPU_BLKS], new[VPU_BLKS], i;

	for (i = 0; i < VPU_BLKS; i++)
		old[i] = g->nr_ref[i].phys;
	vpu_nr_new(g, new);
	/* The first picture has nothing to be compared with */
	vpu_set_nr_ref(&g->regs, g->regs.nr_frames ? old : new, new);
}

/* ---- one picture ---- */

/* The group's picture is finished or not wanted */
static void release_input(struct vpu_grp *g, bool keep)
{
	if (!keep)
		vpu_frame_unref(&g->cur, VPU_UID);
	spin_lock_bh(&vpu_lock);
	g->running = false;
	g->done_seq = g->cur_seq;
	spin_unlock_bh(&vpu_lock);
	wake_up_all(&g->wait);
}

/* A deinterlaced picture needs the one before it: true if there is none */
static bool first_field(struct vpu_grp *g)
{
	if (g->in.fmt != VPU_FMT_422_FIELD)
		return false;
	g->fields++;
	if (g->field_kept)
		return false;
	g->field = g->cur;
	g->field_kept = true;
	return true;
}

static void keep_input(struct vpu_grp *g)
{
	if (!g->wanted_in || vpu_frame_ref(&g->cur, VPU_UID))
		return;
	if (g->kept_in.phys[0])
		vpu_frame_unref(&g->kept_in, VPU_UID);
	g->kept_in = g->cur;
	wake_up_all(&g->wait);
}

static void start_hw(struct vpu_grp *g)
{
	g->st.submits++;
	g->st.kicks++;
	WRITE_ONCE(cur, g);
	mod_delayed_work(system_percpu_wq, &vpu_dog, JOB_TIMEOUT);
	vpu_hw_kick(&g->regs);
}

/* False if there is nothing to do for the hardware */
static bool start_picture(struct vpu_grp *g)
{
	u64 t0 = SYS_GetTimeStamp();
	bool busy[VPU_CHNS];
	u32 c, n = 0;
	int ret;

	ret = prepare_input(g);
	if (ret) {
		FY_LOG(FY_LOG_ERR, FY_ID_VPSS, "group %u: cannot take %ux%u: %#x\n",
		       g->id, g->cur.width, g->cur.height, ret);
		g->st.not_needed++;
		release_input(g, false);
		return false;
	}
	if (first_field(g)) {
		release_input(g, true);
		return false;
	}
	for (c = 0; c < VPU_CHNS; c++) {
		busy[c] = prepare_chn(g, c);
		g->chn[c].busy = busy[c];
		vpu_enable_output(&g->regs, c, busy[c]);
		n += busy[c];
	}
	if (!n) {
		g->st.not_needed++;
		if (g->in.fmt == VPU_FMT_422_FIELD)
			swap(g->field, g->cur);
		release_input(g, false);
		return false;
	}
	keep_input(g);
	prepare_pics(g, busy[0]);
	set_input(g);
	if (g->nr_on)
		set_nr_refs(g);
	g->ai_pass = false;
	g->st.config_us = SYS_GetTimeStamp() - t0;
	g->st.wait_us = t0 - g->st.received;
	start_hw(g);
	return true;
}

/*
 * The other half of channel 2's "AI" pictures: one of the given parts of the
 * input in turn, scaled to the free lines under the whole picture.
 */
static bool start_ai_pass(struct vpu_grp *g)
{
	struct vpu_chn *ch = &g->chn[2];
	const struct vpu_ai_mode *ai = &g->ai;
	struct vpu_out_cfg o = ch->out;
	const struct vpu_rect *r;
	u32 c, below;

	if (g->ai_pass || !ch->busy || o.rgb_mode != VPU_RGB_AI || !ai->cnt ||
	    ai->cnt > ARRAY_SIZE(ai->rect))
		return false;
	r = &ai->rect[g->ai_next++ % ai->cnt];
	o.h = ai->h - ai->real_h;
	output_crop(g, &(struct vpu_crop){ 1, r->x, r->y, r->w, r->h }, &o.crop);
	ch->dirty = true;
	if (!o.crop.en || vpu_set_output(&g->regs, 2, &o))
		return false;
	if (ch->level[0] == VPU_SCALER_AUTO)
		vpu_set_filter(&g->regs, 2, 0, vpu_auto_filter(o.crop.w, o.w, 0));
	if (ch->level[1] == VPU_SCALER_AUTO)
		vpu_set_filter(&g->regs, 2, 1, vpu_auto_filter(o.crop.h, o.h, 1));
	below = ALIGN(o.stride, 8) * ai->real_h;
	vpu_set_output_addr(&g->regs, 2, &o, (u32 []){ ch->addr[0] + below,
			    ch->addr[1] + below, ch->addr[2] + below });
	for (c = 0; c < VPU_CHNS; c++)
		vpu_enable_output(&g->regs, c, c == 2);
	vpu_enable_module(&g->regs, VPU_M0_BGM | VPU_M0_CPY | VPU_M0_MEAN | VPU_M0_HIST |
			  VPU_M0_NR, false);
	g->ai_pass = true;
	start_hw(g);
	return true;
}

/* ---- pictures go out ---- */

static void keep_pic(struct vpu_grp *g, enum vpu_pic_type t)
{
	struct vpu_pic *p = &g->pic[t];

	/* The means are always kept, the others when somebody waits */
	if (t != VPU_PIC_MEAN && !g->wanted[t]) {
		vpu_pic_unref(p, VPU_UID);
	} else {
		if (g->kept[t].phys)
			vpu_pic_unref(&g->kept[t], VPU_UID);
		g->kept[t] = *p;
	}
	p->phys = 0;
}

static void send_pics(struct vpu_grp *g)
{
	const struct vpu_chn *ch = &g->chn[0];
	struct vpu_pic *p = &g->pic[VPU_PIC_BGM];
	struct video_frame_info f;
	u32 t;

	for (t = 0; t < VPU_PIC_CNT; t++) {
		g->pic[t].pts = g->cur.pts;
		g->pic[t].time_ref = g->cur.time_ref;
	}
	if (p->phys) {
		memset(&f, 0, sizeof(f));
		f.width = ALIGN(ch->w, 16) >> 3;
		f.height = p->h;
		f.pixel_format = ch->frame.pixel_format;
		f.compress_mode = ch->frame.compress_mode;
		f.phys[0] = p->phys;
		f.pool = p->pool;
		f.pts = p->pts;
		f.time_ref = p->time_ref;
		SYS_BIND_SendData(FY_ID_VPSS, g->id, 0, 0, MPP_DATA_BUTT, &f);
	}
	for (t = 0; t < VPU_PIC_CNT; t++)
		if (g->pic[t].phys)
			keep_pic(g, t);
}

/* For user space: the last few */
static void save_frame(struct vpu_grp *g, struct vpu_chn *ch)
{
	struct vpu_list *l = &ch->saved;
	struct video_frame_info old;
	bool drop;

	if (!ch->depth || vpu_frame_ref(&ch->frame, VPU_UID))
		return;
	spin_lock_bh(&vpu_lock);
	drop = l->cnt >= ch->depth;
	if (drop) {
		old = l->frame[0];
		l->cnt--;
		memmove(&l->frame[0], &l->frame[1], l->cnt * sizeof(old));
	}
	l->frame[l->cnt++] = ch->frame;
	spin_unlock_bh(&vpu_lock);
	if (drop)
		vpu_frame_unref(&old, VPU_UID);
}

static void send_frame(struct vpu_grp *g, u32 c)
{
	struct vpu_chn *ch = &g->chn[c];

	vpu_rate_add(&ch->rate);
	SYS_BIND_SendData(FY_ID_VPSS, g->id, c, 0, MPP_DATA_VPSS_FRAME, &ch->frame);
	if (ch->from_vou) {
		if (vou_put_frame(ch))
			ch->sub_err++;
	} else {
		save_frame(g, ch);
		if (vpu_frame_unref(&ch->frame, VPU_UID))
			ch->sub_err++;
	}
	ch->busy = false;
}

static void count_picture(struct vpu_grp *g, u64 t0)
{
	struct vpu_grp_stat *st = &g->st;
	u64 now = SYS_GetTimeStamp();
	u32 all = now - st->received;

	st->ends++;
	st->starts++;
	st->frames++;
	st->mean_cnt++;
	st->hw_us = vpu_hw_stat.run_us;
	st->hw_sum += st->hw_us;
	st->all_sum += all;
	st->all_max = max(st->all_max, all);
	if (now - st->last_mean > USEC_PER_SEC) {
		st->hw_avg = st->hw_sum / st->mean_cnt;
		st->all_avg = st->all_sum / st->mean_cnt;
		st->hw_sum = 0;
		st->all_sum = 0;
		st->mean_cnt = 0;
		st->last_mean = now;
	}
	if (vpu_hw_stat.busy != VPU_BUSY_IDLE)
		st->bad_status++;
	st->send_us = now - t0;
}

static void finish_picture(struct vpu_grp *g)
{
	const struct vpu_out_cfg *o = &g->chn[0].out;
	u64 t0 = SYS_GetTimeStamp();
	u32 c;

	WRITE_ONCE(cur, NULL);
	cancel_delayed_work(&vpu_dog);
	if (g->ai_pass)
		vpu_enable_module(&g->regs, (g->nr_on ? VPU_M0_NR : 0) |
				  (g->attr.hist ? VPU_M0_HIST : 0), true);
	if (g->nr_on)
		vpu_nr_swap(g);
	if (g->hist_mem.virt) {
		memcpy(g->hist.bin, g->hist_mem.virt, sizeof(g->hist.bin));
		memset(g->hist_mem.virt, 0, sizeof(g->hist.bin));
	}
	if (g->pic[VPU_PIC_CPY].phys && o->w * o->h >= 256)
		vpu_set_cpy_level(&g->regs, vpu_hw_cpy_sum(g->regs.in.num) /
				  (o->w * o->h >> 8));

	send_pics(g);
	for (c = 0; c < VPU_CHNS; c++)
		if (g->chn[c].busy)
			send_frame(g, c);
	count_picture(g, t0);

	/* The deinterlacer needs this picture once more */
	if (g->in.fmt == VPU_FMT_422_FIELD)
		swap(g->field, g->cur);
	release_input(g, false);
	vpu_grp_put(g);
}

/* The group whose picture came first, with a reference */
static struct vpu_grp *next_group(void)
{
	struct vpu_grp *g, *best = NULL;
	u32 i;

	spin_lock_bh(&vpu_lock);
	for (i = 0; i < VPU_GRPS; i++) {
		g = vpu_grp_find(i);
		if (g && g->has_frame && !g->hold && !g->running &&
		    (!best || g->arrival < best->arrival))
			best = g;
	}
	if (best) {
		kref_get(&best->kref);
		best->running = true;
		best->has_frame = false;
		best->cur = best->frame;
		best->cur_seq = best->seq;
	}
	spin_unlock_bh(&vpu_lock);
	return best;
}

static void job_work(struct work_struct *work)
{
	struct vpu_grp *g;

	mutex_lock(&vpu_mutex);
	if (cur && vpu_hw_done() && !start_ai_pass(cur))
		finish_picture(cur);
	while (!cur && !READ_ONCE(stopped)) {
		g = next_group();
		if (!g)
			break;
		if (!start_picture(g))
			vpu_grp_put(g);
	}
	mutex_unlock(&vpu_mutex);
}

static void job_timeout(struct work_struct *work)
{
	mutex_lock(&vpu_mutex);
	if (cur && !vpu_hw_done() && !delayed_work_pending(&vpu_dog)) {
		FY_LOG(FY_LOG_ERR, FY_ID_VPSS, "group %u: the VPU hangs, reset\n", cur->id);
		vpu_hw_reset();
		vpu_job_wake();
	}
	mutex_unlock(&vpu_mutex);
}

int vpu_job_init(void)
{
	vpu_wq = alloc_ordered_workqueue("vpu", WQ_HIGHPRI);
	return vpu_wq ? 0 : -ENOMEM;
}

/* All groups are gone */
void vpu_job_exit(void)
{
	cancel_delayed_work_sync(&vpu_dog);
	destroy_workqueue(vpu_wq);
}
