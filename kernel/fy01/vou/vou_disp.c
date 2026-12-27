// SPDX-License-Identifier: GPL-2.0
/*
 * Devices, layers and channels: from their settings and their queues of
 * pictures to the low-level driver.
 *
 * Device 0 is HDMI and VGA with the same picture, device 1 is CVBS. Layer 0
 * is the video of device 0. The hardware has 16 scalers for it, one for each
 * channel ("multi" mode). A layer in "single" mode has one picture for all its
 * channels, a canvas that the drawing engine fills. Layer 1 is the video of
 * device 1 and layer 2 the picture in picture of device 0; both have no scaler,
 * so in multi mode they have one channel as large as its pictures.
 *
 * Pictures change in one thread for each device, once per frame, after the
 * low-level driver has reported the last change done.
 */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/slab.h>
#include <linux/string.h>

#include "vou_mpp.h"

struct vo_dev vo_devs[VO_DEVS];
struct vo_layer vo_layers[VO_LAYERS];
struct vo_gfx vo_gfxs[VO_GFXS];
struct vo_wbc vo_wbc;

static struct platform_device *vo_pdev;
static bool vo_error[VO_DEVS];

/* The frame buffer driver, module 0x27, wants to know when a surface is free */
#define FY_ID_FB	0x27

struct fb_funcs {
	int (*buffer_done)(u32 dev, u32 gfx, u32 phys);
};

/*
 * Let a taken node of a graphics layer go. The frame buffer driver hears of
 * every surface that vo_gfx_update() has accepted, also of those that were never
 * seen. It must not call back: this is under vo_dev.lock.
 */
static void gfx_free(struct vo_dev *d, u32 gfx, struct vo_node *n)
{
	const struct fb_funcs *fb;
	struct umap_module *m;

	/* A module's memory stays until RCU's readers are done */
	rcu_read_lock();
	m = CMPI_GetModuleById(FY_ID_FB);
	if (m && (!m->export_funcs || !try_module_get(m->owner)))
		m = NULL;
	rcu_read_unlock();
	if (m) {
		fb = m->export_funcs;
		if (fb->buffer_done)
			fb->buffer_done(d->id, gfx, n->f.phys[0]);
		module_put(m->owner);
	}
	vo_queue_free(n);
}

static void gfx_flush(struct vo_dev *d, u32 gfx, enum vo_node_state from)
{
	struct vo_node *n;

	while ((n = vo_queue_take(&vo_gfxs[gfx].q, from)))
		gfx_free(d, gfx, n);
}

/* ---- the low-level driver ---- */

static s32 lld(vou_cmd_e cmd, void *arg)
{
	/* Molchip's own translation */
	static const u8 map[] = {
		[-VOU_ERR_PREV_BUFF_PENDING]	= VO_E_BUSY,
		[-VOU_ERR_LAYER_DISABLED]	= VO_E_NOT_ENABLE,
		[-VOU_ERR_INVALID_BUF_PTR]	= VO_E_FRAME,
		[-VOU_ERR_INVALID_BUF_FORMAT]	= VO_E_PARAM,
		[-VOU_ERR_INVALID_BUF_SIZE]	= VO_E_PARAM,
		[-VOU_ERR_INVALID_BUF_ALIGN]	= VO_E_PARAM,
		[-VOU_ERR_INVALID_BUF_COMPRESSION] = VO_E_PARAM,
		[-VOU_ERR_INVALID_BUF_ROI]	= VO_E_RECT,
		[-VOU_ERR_INVALID_ZOOM_SIZE]	= VO_E_PARAM,
		[-VOU_ERR_INVALID_WBC_SRC]	= VO_E_PARAM,
		[-VOU_ERR_INVALID_PARAM]	= VO_E_PARAM,
		[-VOU_ERR_INVALID_SYNC_INFO]	= VO_E_PARAM,
		[-VOU_ERR_INVALID_DEVICE_ID]	= VO_E_PARAM,
		[-VOU_ERR_INVALID_LAYER_ID]	= VO_E_PARAM,
		[-VOU_ERR_INVALID_LAYER_ALIGN]	= VO_E_OVERLAP,
		[-VOU_ERR_INVALID_LAYER_REGION]	= VO_E_PARAM,
		[-VOU_ERR_TIMEOUT]		= VO_E_TIMEOUT,
		[-VOU_ERR_INVALID_OPERATION]	= VO_E_NOT_PERM,
		[-VOU_ERR_INVALID_BUF_UUID]	= VO_E_FRAME,
		[-VOU_ERR_INVALID_BUF_ADDR]	= VO_E_FRAME,
		[-VOU_ERR_DEVICE_DISABLED]	= VO_E_DEV_NOT_ENABLE,
	};
	int ret = vou_cmd(vo_pdev, cmd, arg);

	if (!ret)
		return 0;
	if (ret > 0 || -ret >= ARRAY_SIZE(map))
		return VO_ERR(PARAM);
	return FY_ERR(FY_ID_VOU, map[-ret]);
}

bool vo_has_error(u32 dev)
{
	return dev < VO_DEVS && READ_ONCE(vo_error[dev]);
}

/* From the interrupt handler. true: let the low-level driver start again */
bool vo_hw_error(uint32_t dev, uint32_t bits)
{
	if (vo_restore)
		return true;
	WRITE_ONCE(vo_error[dev], true);
	return false;
}

/* Molchip's driver only forgot the error; the screen stayed dead */
s32 vo_clear_error(u32 dev)
{
	if (!vo_has_error(dev))
		return 0;
	WRITE_ONCE(vo_error[dev], false);
	vou_restart(vo_pdev, dev);
	return 0;
}

/* The hardware is done with a picture. In the low-level driver's tasklet. */
static int release_cb(vou_dev_idx_e dev, vou_layer_idx_e block, u32 uuid, void *priv)
{
	struct vo_node *n = vo_queue_by_uuid(uuid);

	if (!n)
		return 0;
	if (block >= VOU_LAYER_OSD) {
		if (vo_queue_move(n, VO_SHOWN, VO_DONE))
			wake_up_all(&vo_devs[dev].wait);
	} else if (vo_queue_move(n, VO_SHOWN, VO_TAKEN)) {
		vo_queue_free(n);
		spin_lock_bh(&n->q->lock);
		n->q->released++;
		spin_unlock_bh(&n->q->lock);
	}
	return 0;
}

static int vsync_cb(vou_dev_idx_e dev, u32 updated[VOU_LAYER_NUM], void *priv)
{
	struct vo_dev *d = &vo_devs[dev];

	d->vsync_time = SYS_GetTimeStamp();
	atomic_inc(&d->vsync);
	wake_up_all(&d->wait);
	return 0;
}

/* ---- a picture for the hardware ---- */

static image_yuv_t rgb_to_yuv(u8 r, u8 g, u8 b)
{
	return (image_yuv_t){
		.y = (77 * r + 150 * g + 29 * b) >> 8,
		.u = ((-44 * r - 87 * g + 131 * b) >> 8) + 128,
		.v = ((131 * r - 110 * g - 21 * b) >> 8) + 128,
	};
}

static int pixel_format(u32 mpp)
{
	switch (mpp) {
	case 5:				/* RGB_4444 */
		return PIXEL_FORMAT_ARGB4444;
	case 8:				/* RGB_1555 */
		return PIXEL_FORMAT_ARGB1555;
	case 9:				/* RGB_888, in 32 bits */
		return PIXEL_FORMAT_ABGR8888;
	case VO_PIXFMT_ARGB8888:
		return PIXEL_FORMAT_ARGB8888;
	case VO_PIXFMT_YUV_422SP:
		return PIXEL_FORMAT_YUV_422SP;
	case VO_PIXFMT_YUV_420SP:
		return PIXEL_FORMAT_YUV_420SP;
	}
	return -1;
}

static bool is_yuv(u32 mpp)
{
	return mpp == VO_PIXFMT_YUV_420SP || mpp == VO_PIXFMT_YUV_422SP;
}

/*
 * A picture of the camera or decoder in its own compressed layout has a table
 * in front that the display reads. Its last writer leaves two words where the
 * display does not look for them, and a second table to be copied.
 */
static s32 fix_tables(const struct video_frame_info *f, bool slices)
{
	u32 room = vo_media_room(f->phys[0]), w[4], at, i;
	void __iomem *p, *e;
	s32 ret = 0;

	if (room < 0x40)
		return VO_ERR(FRAME);
	p = ioremap(f->phys[0], 0x40);
	if (!p)
		return VO_ERR(NOMEM);
	w[0] = readl(p + 0x38);
	w[1] = readl(p + 0x3c);
	if (!w[0] || w[1]) {
		ret = VO_ERR(FRAME);
		goto out;
	}
	writel(w[0], p + 0x30);
	writel(w[1], p + 0x34);
	if (!slices)
		goto out;

	at = (w[0] & 0x3fffff) * 8;
	if (at + 0x40 > room) {
		ret = VO_ERR(FRAME);
		goto out;
	}
	e = ioremap(f->phys[0] + at, 0x40);
	if (!e) {
		ret = VO_ERR(NOMEM);
		goto out;
	}
	for (i = 0; i < 4; i++)
		w[i] = readl(e + 0x30 + 4 * i);
	iounmap(e);
	for (i = 0; i < 4; i++)
		writel(w[i], p + 0x20 + 4 * i);
out:
	iounmap(p);
	return ret;
}

/* Is all of the picture in media memory? Its addresses may be user space's. */
static bool frame_in_media(const struct video_frame_info *f)
{
	u32 stride = f->stride[0], luma, chroma;

	if (!f->width || !f->height || f->width > 8192 || f->height > 8192 ||
	    stride > 16384)
		return false;
	switch (f->compress_mode) {
	case 0:
		break;
	case 4:
	case 10:
		return vo_media_room(f->phys[0]) && (!is_yuv(f->pixel_format) ||
		       (vo_media_room(f->phys[1]) &&
			vo_media_room(f->header_phys[0]) &&
			vo_media_room(f->header_phys[1])));
	default:
		return vo_media_room(f->phys[0]) > 0x40;
	}

	/* RGB's strides are in pixels, and a window's last line may end early */
	switch (f->pixel_format) {
	case VO_PIXFMT_YUV_420SP:
		luma = stride * f->height;
		chroma = stride * DIV_ROUND_UP(f->height, 2);
		break;
	case VO_PIXFMT_YUV_422SP:
		luma = stride * f->height;
		chroma = luma;
		break;
	case 9:
	case VO_PIXFMT_ARGB8888:
		luma = (stride * (f->height - 1) + f->width) * 4;
		chroma = 0;
		break;
	default:
		luma = (stride * (f->height - 1) + f->width) * 2;
		chroma = 0;
	}
	return vo_media_room(f->phys[0]) >= luma &&
	       (!chroma || vo_media_room(f->phys[1]) >= chroma);
}

/* rect: the window, or NULL if the picture must fit by itself */
static s32 make_image(const struct vo_node *n, const struct vo_rect *rect,
		      const image_roi_t *zoom, image_buffer_t *b)
{
	const struct video_frame_info *f = &n->f;
	int format = pixel_format(f->pixel_format);
	bool larger = rect && (f->width > rect->w || f->height > rect->h);
	bool crop = false;
	u32 aw = 1, ah = 1;
	s32 ret;

	if (format < 0)
		return VO_ERR(CHNID);	/* what Molchip's driver answers */
	if (!frame_in_media(f))
		return VO_ERR(FRAME);

	memset(b, 0, sizeof(*b));
	b->width = f->width;
	b->height = f->height;
	b->pitch = f->stride[0];
	b->orig_height = f->height;
	b->format = format;
	b->uuid = vo_node_uuid(n);
	b->phyAddr[0] = f->phys[0];
	b->phyAddr[1] = f->phys[1];

	switch (f->compress_mode) {
	case 0:
		if (zoom && zoom->w && zoom->h)
			b->roi = *zoom;
		else
			crop = larger;
		break;
	case 4:
		b->compressed = 1;
		if (!is_yuv(f->pixel_format)) {
			b->phyAddr[0] += 0x40;
			b->phyAddr[1] = 0;
			break;
		}
		b->headerPhyAddr[0] = f->header_phys[0];
		b->headerPhyAddr[1] = f->header_phys[1];
		crop = larger && f->pixel_format == VO_PIXFMT_YUV_420SP;
		aw = 16;
		ah = 4;
		break;
	case 9:			/* the encoder's slices, 4:2:2 */
		if (f->pixel_format != VO_PIXFMT_YUV_422SP)
			return VO_ERR(PARAM);
		if (larger)
			return VO_ERR(FRAME);
		ret = fix_tables(f, true);
		if (ret)
			return ret;
		b->compressed = 1;
		b->phyAddr[0] += 0x40;
		b->phyAddr[1] = 0;
		break;
	case 10:		/* 4:2:0 with headers */
		if (f->pixel_format != VO_PIXFMT_YUV_420SP)
			return VO_ERR(PARAM);
		b->compressed = 1;
		b->headerPhyAddr[0] = f->header_phys[0];
		b->headerPhyAddr[1] = f->header_phys[1];
		crop = larger;
		aw = 16;
		ah = 4;
		break;
	case 11:
		ret = fix_tables(f, false);
		if (ret)
			return ret;
		b->compressed = 1;
		b->phyAddr[0] += 0x40;
		crop = larger;
		break;
	default:
		return VO_ERR(PARAM);
	}
	if (crop) {
		b->roi.w = round_down(min(f->width, rect->w), aw);
		b->roi.h = round_down(min(f->height, rect->h), ah);
	}
	return 0;
}

/* Give a taken node to the hardware; on an error it is gone */
static s32 show_node(struct vo_dev *d, u32 block, struct vo_node *n, image_buffer_t *b)
{
	vou_display_buffer_t arg = { d->id, block, b };
	struct vo_queue *q = n->q;
	s32 ret;

	/* First, as the answer can come before the call returns */
	vo_queue_put(n, VO_SHOWN);
	ret = lld(VOU_CMD_DISPLAY_IMAGE, &arg);
	if (ret) {
		if (vo_queue_move(n, VO_SHOWN, VO_TAKEN))
			vo_queue_free(n);
		return ret;
	}
	spin_lock_bh(&q->lock);
	q->sent++;
	spin_unlock_bh(&q->lock);
	return 0;
}

static s32 show_frame(struct vo_dev *d, u32 block, struct vo_node *n,
		      const struct vo_rect *rect, const image_roi_t *zoom)
{
	image_buffer_t b;
	s32 ret = make_image(n, rect, zoom, &b);

	if (ret) {
		vo_queue_free(n);
		return ret;
	}
	return show_node(d, block, n, &b);
}

/* ---- blocks: the hardware's windows ---- */

static bool rect_fits(const struct vo_rect *r)
{
	return r->x >= 0 && r->y >= 0 && r->x <= 4096 && r->y <= 4096 &&
	       r->w <= 4096 && r->h <= 4096;
}

static s32 block_set(struct vo_dev *d, u32 block, const struct vo_rect *r, bool border)
{
	vou_video_layer_cfg_t cfg = {
		.devId = d->id,
		.layerId = block,
		.eb = r != NULL,
		.rim_eb = border,
	};

	if (r) {
		if (!rect_fits(r))
			return VO_ERR(RECT);
		cfg.window = (image_roi_t){ r->x, r->y, r->w, r->h };
	}
	return lld(VOU_CMD_SET_VIDEO_LAYER_INFO, &cfg);
}

/*
 * The 16 scalers are blocks (i, j), i and j below 4, with this rule: of two
 * windows that share a line, the left one has the smaller j. i is free.
 * Find a j for each window, windows sorted by x; want[] >= 0 is given.
 */
struct place {
	const struct vo_rect *r;
	struct vo_chn *c;
	s8 want, j;
};

static bool place_ok(const struct place *p, u32 n, u32 at, int j)
{
	u32 i, column = 0;

	for (i = 0; i < n; i++) {
		const struct vo_rect *a = p[i].r, *b = p[at].r;

		if (i == at || p[i].j < 0)
			continue;
		if (p[i].j == j)
			column++;
		if (a->y >= b->y + (s32)b->h || b->y >= a->y + (s32)a->h)
			continue;
		if (a->x >= b->x + (s32)b->w ? p[i].j <= j :
		    b->x >= a->x + (s32)a->w ? p[i].j >= j : true)
			return false;
	}
	return column < 4;
}

static bool place_all(struct place *p, u32 n, u32 screen_w)
{
	u32 at = 0, steps = 0, i;
	s8 tried[VO_HW_CHNS] = {};	/* bits of j */

	for (i = 0; i < n; i++)
		p[i].j = p[i].want;
	while (at < n) {
		int first = min_t(int, p[at].r->x * 4 / max(screen_w, 1u), 3), k, j = -1;

		if (p[at].want >= 0) {
			at++;
			continue;
		}
		if (steps++ > 5000)
			return false;
		/* Near the window's place on the screen first: leaves room */
		for (k = 0; k < 8 && j < 0; k++) {
			int t = first + (k & 1 ? -(k + 1) / 2 : k / 2);

			if (t >= 0 && t < 4 && !(tried[at] & BIT(t)) &&
			    place_ok(p, n, at, t))
				j = t;
		}
		if (j >= 0) {
			tried[at] |= BIT(j);
			p[at++].j = j;
			continue;
		}
		tried[at] = 0;
		do {
			if (!at--)
				return false;
		} while (p[at].want >= 0);
		p[at].j = -1;
	}
	return true;
}

/* Leave out those that do not go with the ones shown now, and before them */
static u32 place_most(struct place *p, u32 n, u32 screen_w)
{
	struct place kept[VO_HW_CHNS], try[VO_HW_CHNS];
	u32 cnt = 0, pass, i, k;

	for (pass = 0; pass < 2; pass++) {
		for (i = 0; i < n; i++) {
			if ((p[i].c->block == VO_NO_BLOCK) != pass)
				continue;
			memcpy(try, kept, cnt * sizeof(*kept));
			for (k = cnt; k && try[k - 1].r->x > p[i].r->x; k--)
				try[k] = try[k - 1];
			try[k] = p[i];
			if (place_all(try, cnt + 1, screen_w))
				memcpy(kept, try, ++cnt * sizeof(*kept));
		}
	}
	memcpy(p, kept, cnt * sizeof(*kept));
	return cnt;
}

static bool chn_wants_block(const struct vo_layer *l, const struct vo_chn *c)
{
	return l->enabled && l->part && c->enabled && c->shown && !c->pending;
}

static void chn_block_off(struct vo_dev *d, struct vo_chn *c)
{
	if (c->block == VO_NO_BLOCK)
		return;
	block_set(d, c->block, NULL, false);
	c->block = VO_NO_BLOCK;
}

static void chn_apply_cm(struct vo_dev *d, struct vo_chn *c)
{
	vou_yuv_csc_cfg_t cfg = {
		.devId = d->id,
		.layerId = c->block,
		.eb = c->cm.enable == 1,
		.cm_param = {
			.brightness = c->cm.brightness,
			.uvSatvXContrs = c->cm.uv_satv,
			.hueSin = c->cm.hue_sin,
			.hueCos = c->cm.hue_cos,
			.sharpThr = { c->cm.sharp_thr[0], c->cm.sharp_thr[1] },
			.sharpK = { c->cm.sharp_k[0], c->cm.sharp_k[1] },
			.yContrastOffset = c->cm.y_offset,
			.yContrastSlope = c->cm.y_slope,
		},
	};

	lld(VOU_CMD_SET_VIDEO_LAYER_CSC, &cfg);
}

static s32 chn_block_on(struct vo_dev *d, struct vo_chn *c, u32 block)
{
	s32 ret = block_set(d, block, &c->rect, c->border.enable == 1);

	if (ret)
		return ret;
	c->block = block;
	if (c->cm.enable == 1)
		chn_apply_cm(d, c);
	return 0;
}

/*
 * Give every shown channel its block and take the others'. If the new windows
 * do not fit beside the old ones' blocks, all of them move; the old windows
 * then get their picture again. The first error is returned, the others go on.
 */
static s32 blocks_update(struct vo_dev *d, u32 layer)
{
	struct vo_layer *l = &vo_layers[layer];
	struct place p[VO_HW_CHNS];
	u32 n = 0, i, k, used = 0;
	s32 ret = 0, r;

	for (i = 0; i < VO_CHNS; i++)
		if (!chn_wants_block(l, &l->chn[i]))
			chn_block_off(d, &l->chn[i]);
	if (!d->enabled || !l->part)
		return 0;

	if (layer) {
		struct vo_chn *c = &l->chn[0];

		if (chn_wants_block(l, c) && c->block == VO_NO_BLOCK)
			ret = chn_block_on(d, c, layer == 1 ? VOU_LAYER_V0 : VOU_LAYER_V1);
		return ret;
	}

	for (i = 0; i < VO_HW_CHNS; i++) {
		struct vo_chn *c = &l->chn[i];

		if (!chn_wants_block(l, c))
			continue;
		if (!rect_fits(&c->rect) || !c->rect.w || !c->rect.h) {
			ret = ret ?: VO_ERR(RECT);
			continue;
		}
		for (k = n++; k && p[k - 1].r->x > c->rect.x; k--)
			p[k] = p[k - 1];
		p[k] = (struct place){ &c->rect, c,
			c->block == VO_NO_BLOCK ? -1 : c->block % 4 };
	}

	if (!place_all(p, n, d->out.width)) {
		for (i = 0; i < n; i++)
			p[i].want = -1;
		if (!place_all(p, n, d->out.width)) {
			/* Windows on top of each other, or too many in a row */
			ret = VO_ERR(PARAM);
			n = place_most(p, n, d->out.width);
		}
	}

	for (i = 0; i < n; i++) {
		if (p[i].c->block == VO_NO_BLOCK)
			continue;
		if (p[i].c->block % 4 != p[i].j) {
			vo_queue_again(&p[i].c->q);
			chn_block_off(d, p[i].c);
		} else {
			used |= BIT(p[i].c->block);
		}
	}
	for (i = 0; i < n; i++) {
		if (p[i].c->block != VO_NO_BLOCK)
			continue;
		for (k = p[i].j; k < 16 && used & BIT(k); k += 4)
			;
		if (k >= 16)
			continue;
		used |= BIT(k);
		r = chn_block_on(d, p[i].c, k);
		ret = ret ?: r;
	}
	return ret;
}

static u32 layer_block(u32 layer)
{
	return layer == 0 ? VOU_LAYER_V0B00 : layer == 1 ? VOU_LAYER_V0 : VOU_LAYER_V1;
}

/* Single mode: one block for the whole canvas */
static s32 layer_block_on(struct vo_dev *d, u32 layer)
{
	struct vo_layer *l = &vo_layers[layer];
	s32 ret;

	if (!d->enabled || !l->enabled || l->part || l->block_on)
		return 0;
	ret = block_set(d, layer_block(layer), &l->attr.disp, false);
	l->block_on = !ret;
	return ret;
}

/* ---- the frame's work ---- */

/* The part of a picture that goes to a window, for the drawing engine */
static struct vo_rect source_rect(const struct vo_chn *c, const struct video_frame_info *f)
{
	if (c->roi.w && c->roi.h && c->roi.x + c->roi.w <= f->width &&
	    c->roi.y + c->roi.h <= f->height)
		return (struct vo_rect){ c->roi.x, c->roi.y, c->roi.w, c->roi.h };
	return (struct vo_rect){ 0, 0, min(f->width, c->rect.w), min(f->height, c->rect.h) };
}

static bool chn_runs(struct vo_chn *c)
{
	return c->enabled && (!c->paused || c->step);
}

/* Single mode: the next picture of each channel; true if one has changed */
static bool single_collect(struct vo_layer *l)
{
	bool changed = false;
	u32 i;

	for (i = 0; i < VO_CHNS; i++) {
		struct vo_chn *c = &l->chn[i];
		struct vo_node *n, *old;

		changed |= c->redraw;
		if (!c->enabled)
			continue;
		vo_queue_tick(&c->q);
		if (!chn_runs(c))
			continue;
		n = vo_queue_next(&c->q);
		if (!n)
			continue;
		c->step = false;
		if (!frame_in_media(&n->f)) {
			vo_queue_free(n);
			continue;
		}
		old = vo_queue_take(&c->q, VO_SHOWN);
		if (old)
			vo_queue_free(old);
		vo_queue_put(n, VO_SHOWN);
		c->redraw = true;
		changed = true;
	}
	return changed;
}

static s32 single_fill(struct vo_dev *d, struct video_frame_info *f,
		       const struct vo_rect *r)
{
	u32 job;
	s32 ret = vo_draw_begin(&job);

	if (ret)
		return ret;
	ret = vo_draw_fill(job, f, r, &d->bg_yuv);
	return vo_draw_end(job, !ret) ?: ret;
}

static s32 single_draw(struct vo_dev *d, u32 layer, struct video_frame_info *canvas,
		       bool all)
{
	struct vo_layer *l = &vo_layers[layer];
	bool swap = layer == 1 && vo_ntsc(d);
	u32 i, job, cnt = 0;
	s32 ret;

	for (i = 0; i < VO_CHNS; i++) {
		struct vo_chn *c = &l->chn[i];

		if (!all && c->redraw && (!c->shown || !c->enabled || !c->q.cnt[VO_SHOWN]))
			single_fill(d, canvas, &c->rect);
	}
	for (i = 0; i < VO_CHNS; i++) {
		struct vo_chn *c = &l->chn[i];
		struct vo_node *n;
		struct vo_rect src;

		if (!c->enabled || !c->shown || !(all || c->redraw) || !c->q.cnt[VO_SHOWN])
			continue;
		/* In single mode only this thread moves nodes off this list */
		n = list_first_entry(&c->q.list[VO_SHOWN], struct vo_node, list);
		if (!cnt) {
			ret = vo_draw_begin(&job);
			if (ret)
				return ret;
		}
		cnt++;
		src = source_rect(c, &n->f);
		ret = vo_draw_picture(job, &n->f, &src, canvas, &c->rect, swap);
		if (ret) {
			vo_draw_end(job, false);
			return ret;
		}
	}
	return cnt ? vo_draw_end(job, true) : 0;
}

static void single_frame(struct vo_dev *d, u32 layer)
{
	struct vo_layer *l = &vo_layers[layer];
	bool fresh = !l->canvas_ok || vo_buf_len > 1;
	struct vo_rect whole = { 0, 0, l->screen.w, l->screen.h };
	struct video_frame_info f;
	struct vo_node *n;
	u64 now;
	u32 i;

	vo_queue_tick(&l->q);
	now = SYS_GetTimeStamp();
	if (now - l->sec_start >= 1000000) {
		l->drawn_last = l->drawn_sec;
		l->drawn_sec = 0;
		l->sec_start = now;
	}
	if (!single_collect(l) && l->canvas_ok)
		return;

	if (!fresh) {
		/* Draw into the picture on the screen, as Molchip's driver does */
		single_draw(d, layer, &l->canvas, false);
	} else {
		if (vo_pool_get(&l->screen, &f))
			return;		/* all are in use: at the next frame */
		if (single_fill(d, &f, &whole) || single_draw(d, layer, &f, true)) {
			VB_UserSub(f.pool, f.phys[0], VO_VB_USER);
			return;
		}
		n = vo_queue_new(&l->q, &f, false);
		if (!n) {
			VB_UserSub(f.pool, f.phys[0], VO_VB_USER);
			return;
		}
		if (show_frame(d, layer_block(layer), n, NULL, NULL))
			return;
		l->canvas = f;
		l->canvas_ok = true;
	}
	for (i = 0; i < VO_CHNS; i++)
		l->chn[i].redraw = false;
	l->drawn++;
	l->drawn_sec++;
	l->draw_start = now;
	l->draw_us = SYS_GetTimeStamp() - now;
	l->draw_us_max = max(l->draw_us_max, l->draw_us);
}

static void layer_frame(struct vo_dev *d, u32 layer)
{
	struct vo_layer *l = &vo_layers[layer];
	u32 i;

	if (!l->enabled)
		return;
	if (!l->part) {
		if (l->block_on)
			single_frame(d, layer);
		return;
	}
	for (i = 0; i < VO_CHNS; i++) {
		struct vo_chn *c = &l->chn[i];
		struct vo_node *n;

		if (!c->enabled)
			continue;
		vo_queue_tick(&c->q);
		if (!chn_runs(c) || c->pending)
			continue;
		n = vo_queue_next(&c->q);
		if (!n)
			continue;
		c->step = false;
		/* A hidden channel goes on, unseen */
		if (c->block == VO_NO_BLOCK)
			vo_queue_free(n);
		else
			show_frame(d, c->block, n, &c->rect, &c->roi);
	}
}

/* Start the next write-back when the frame rate says so */
static void wbc_frame(struct vo_dev *d)
{
	struct vo_wbc *w = &vo_wbc;
	struct video_frame_info f;
	struct vo_node *n, *old;
	u32 cycle;

	if (!w->on || !d->fps)
		return;
	vo_queue_tick(&w->q);
	cycle = div_u64((d->vsync_cnt - w->start_vsync) *
			min(w->attr.fps, d->fps), d->fps);
	if (cycle == w->cycle)
		return;
	w->cycle = cycle;
	w->request++;
	if (vo_pool_get(&w->pool, &f)) {
		/* None left: take back the one that nobody has fetched */
		old = vo_queue_take(&w->q, VO_BUSY);
		if (!old)
			return;
		vo_queue_free(old);
		if (vo_pool_get(&w->pool, &f))
			return;
	}
	f.private_data = 0x8000000;
	n = vo_queue_new(&w->q, &f, false);
	if (!n) {
		VB_UserSub(f.pool, f.phys[0], VO_VB_USER);
		return;
	}
	if (show_frame(d, VOU_LAYER_WBC, n, NULL, NULL))
		w->unfinished++;
}

/* Written pictures: to the bound channels, then for GetWbcFrame */
static void wbc_done(void)
{
	struct vo_wbc *w = &vo_wbc;
	struct vo_node *n;

	while ((n = vo_queue_take(&w->q, VO_DONE))) {
		w->receive++;
		n->f.pts = SYS_GetTimeStamp();
		SYS_BIND_SendData(FY_ID_VOU, 0, 0, 0, 4, &n->f);
		vo_queue_finish(n);
	}
}

static bool dev_has_done(struct vo_dev *d)
{
	return READ_ONCE(vo_gfxs[d->id].q.cnt[VO_DONE]) ||
	       READ_ONCE(vo_gfxs[d->id + 2].q.cnt[VO_DONE]) ||
	       (!d->id && READ_ONCE(vo_wbc.q.cnt[VO_DONE]));
}

static int dev_thread(void *arg)
{
	struct vo_dev *d = arg;
	int frames;

	while (!kthread_should_stop()) {
		wait_event_interruptible(d->wait, kthread_should_stop() ||
					 atomic_read(&d->vsync) || dev_has_done(d));
		mutex_lock(&d->lock);
		frames = atomic_xchg(&d->vsync, 0);
		d->vsync_cnt += frames;
		if (frames && d->enabled && !vo_has_error(d->id)) {
			if (d->id) {
				layer_frame(d, 1);
			} else {
				layer_frame(d, 0);
				layer_frame(d, 2);
				wbc_frame(d);
			}
		}
		/* Surfaces that have left the screen */
		gfx_flush(d, d->id, VO_DONE);
		gfx_flush(d, d->id + 2, VO_DONE);
		mutex_unlock(&d->lock);
		if (!d->id)
			wbc_done();
	}
	return 0;
}

/* ---- devices ---- */

static const struct vo_mode {
	u8 sync;
	u16 w, h;
	u8 fps, progressive;
} vo_modes[] = {
	{ 0, 720, 576, 50, 0 },		{ 1, 720, 480, 60, 0 },
	{ 3, 480, 960, 60, 1 },		{ 4, 1920, 1080, 24, 1 },
	{ 5, 1920, 1080, 25, 1 },	{ 6, 1920, 1080, 30, 1 },
	{ 7, 1280, 720, 50, 1 },	{ 8, 1280, 720, 60, 1 },
	{ 9, 1920, 1080, 50, 0 },	{ 10, 1920, 1080, 60, 0 },
	{ 11, 1920, 1080, 50, 1 },	{ 12, 1920, 1080, 60, 1 },
	{ 13, 720, 576, 50, 1 },	{ 14, 720, 480, 60, 1 },
	{ 15, 640, 480, 60, 1 },	{ 16, 800, 480, 60, 1 },
	{ 18, 1024, 768, 60, 1 },	{ 19, 1024, 600, 60, 1 },
	{ 20, 1280, 1024, 60, 1 },	{ 21, 1366, 768, 60, 1 },
	{ 22, 1440, 900, 60, 1 },	{ 23, 1280, 800, 60, 1 },
	{ 26, 1600, 1200, 60, 1 },	{ 29, 2560, 1440, 60, 1 },
	{ 32, 3840, 2160, 30, 1 },	{ 35, 4096, 2160, 30, 1 },
	{ 36, 800, 1280, 60, 1 },	{ 38, 480, 854, 60, 1 },
	{ 39, 240, 320, 60, 1 },
};

static s32 user_timing(const struct vo_sync_info *s, vou_custom_sync_t *arg)
{
	vou_sync_info_t *t = &arg->sync;
	u32 total;

	memset(arg, 0, sizeof(*arg));
	t->Name = "user";
	t->Hactvie = s->hact;
	t->Vactive = s->vact;
	t->Hfront = s->hfb;
	t->Hsync = s->hpw;
	t->Hback = s->hbb;
	t->Vfront = s->vfb;
	t->Vsync = s->vpw;
	t->Vback = s->vbb;
	t->Hblank = t->Hfront + t->Hsync + t->Hback;
	t->Vblank = t->Vfront + t->Vsync + t->Vback;
	t->Htotal = t->Hactvie + t->Hblank;
	t->Vtotal = t->Vactive + t->Vblank;
	total = t->Htotal * t->Vtotal;
	if (!s->hact || !s->vact || s->hact > 4096 || s->vact > 4096 ||
	    !s->hpw || !s->vpw || t->Htotal > 8192 || t->Vtotal > 8192 || !s->clk)
		return VO_ERR(PARAM);
	t->PixelRate = s->clk;
	t->FrameMode = 1;
	t->FrameRate = s->clk / total;
	if (!t->FrameRate)
		return VO_ERR(PARAM);
	t->Alen = t->Hactvie;
	t->Aline = t->Vactive;
	t->Hlen = t->Htotal - 1;
	t->StartBlen = t->Hsync + t->Hback - 1;
	t->EndBlen = t->Hfront;
	t->TVLine = t->Vtotal - 1;
	t->TBLineOfs = t->Vsync + t->Vback - 1;
	t->TEndBLine = t->Vfront;
	t->HSyncLength = t->Hsync - 1;
	t->VSyncLength0 = t->Vsync - 1;
	t->Hpol = !!s->ihs;
	t->Vpol = !!s->ivs;
	return 0;
}

static s32 mode_find(u32 sync, vou_output_info_t *out)
{
	u32 i;

	for (i = 0; i < ARRAY_SIZE(vo_modes); i++) {
		if (vo_modes[i].sync != sync)
			continue;
		out->width = vo_modes[i].w;
		out->height = vo_modes[i].h;
		out->frame_rate = vo_modes[i].fps;
		out->progressive = vo_modes[i].progressive;
		return 0;
	}
	return VO_ERR(NOT_SUPPORT);
}

/*
 * Take the hardware with the first use. Until then the low-level driver's test
 * pictures can have it.
 */
static DEFINE_MUTEX(vo_start_lock);
static bool vo_started;

static s32 hw_start(void)
{
	vou_register_cb_t cb = { release_cb, vsync_cb, NULL };
	s32 ret = 0;

	mutex_lock(&vo_start_lock);
	if (!vo_started) {
		/* A test picture can still be there */
		if (vou_cmd(vo_pdev, VOU_CMD_ENABLE, NULL)) {
			vou_cmd(vo_pdev, VOU_CMD_DISABLE, NULL);
			ret = lld(VOU_CMD_ENABLE, NULL);
		}
		if (!ret)
			ret = lld(VOU_CMD_REGISTER_CALLBACKS, &cb);
		vo_started = !ret;
	}
	mutex_unlock(&vo_start_lock);
	return ret;
}

/* The low-level driver's test pictures: one after loading, before the MPP */
bool vo_test_begin(void)
{
	static bool tested;

	mutex_lock(&vo_start_lock);
	if (!vo_started && !tested) {
		tested = true;
		return true;
	}
	mutex_unlock(&vo_start_lock);
	return false;
}

void vo_test_end(void)
{
	mutex_unlock(&vo_start_lock);
}

s32 vo_dev_config(u32 dev, const struct vo_pub_attr *a)
{
	struct vo_dev *d = &vo_devs[dev];
	u8 r = a->bg_color >> 16, g = a->bg_color >> 8, b = a->bg_color;
	vou_bg_color_cfg_t bg = { dev, rgb_to_yuv(r, g, b), { r, g, b } };
	vou_intf_eb_t intf;
	vou_output_info_t out = {};
	vou_custom_sync_t user;
	s32 ret;

	if (vo_has_error(dev))
		return 0;
	if (a->intf_sync == VO_SYNC_USER) {
		ret = user_timing(&a->sync, &user);
		if (!ret) {
			out.width = user.sync.Hactvie;
			out.height = user.sync.Vactive;
			out.frame_rate = user.sync.FrameRate;
			out.progressive = 1;
		}
	} else {
		ret = mode_find(a->intf_sync, &out);
	}
	ret = ret ?: hw_start();
	if (ret)
		return ret;

	mutex_lock(&d->lock);
	if (d->enabled) {
		mutex_unlock(&d->lock);
		return VO_ERR(DEV_ENABLED);
	}
	d->attr = *a;
	d->out = out;
	d->fps = out.progressive ? out.frame_rate : out.frame_rate / 2;
	d->bg_yuv = bg.video_yuv;
	intf.vga_if_eb = !!(a->intf_type & VO_INTF_VGA);
	intf.hdmi_if_eb = !!(a->intf_type & VO_INTF_HDMI);
	intf.cvbs_if_eb = !!(a->intf_type & VO_INTF_CVBS);
	ret = lld(VOU_CMD_SET_BG_COLOR, &bg);
	if (!ret)
		ret = lld(VOU_CMD_TOGGLE_VO_INTF, &intf);
	d->configured = !ret;
	mutex_unlock(&d->lock);
	return ret;
}

static void gfx_apply_alpha(struct vo_dev *d);

static s32 dev_start_locked(struct vo_dev *d)
{
	vou_dev_output_info_t info = { d->id, d->out };
	vou_dev_toggle_t on = { d->id, 1 };
	vou_custom_sync_t user;
	s32 ret;

	if (d->attr.intf_sync == VO_SYNC_USER) {
		ret = user_timing(&d->attr.sync, &user);
		user.devId = d->id;
		if (!ret)
			ret = lld(VOU_CMD_SET_CUSTOM_SYNC_INFO, &user);
	} else {
		ret = lld(VOU_CMD_SET_DEV_OUTPUT_INFO, &info);
	}
	return ret ?: lld(VOU_CMD_TOGGLE_DEV, &on);
}

/* Molchip's driver knows three rates; the others it takes and ignores */
static void audio_apply(struct vo_dev *d)
{
	vou_hdmi_audio_info_t a;

	switch (d->audio_rate) {
	case 32000:
		a.rate = HDMI_AUDIO_SAMPLE_RATE_32K;
		break;
	case 44100:
		a.rate = HDMI_AUDIO_SAMPLE_RATE_44K1;
		break;
	case 48000:
		a.rate = HDMI_AUDIO_SAMPLE_RATE_48K;
		break;
	default:
		return;
	}
	lld(VOU_CMD_SET_HDMI_AUTO_SAMPLE_RATE, &a);
}

s32 vo_dev_on(u32 dev, const void *owner)
{
	struct vo_dev *d = &vo_devs[dev];
	s32 ret = 0;
	u32 i;

	mutex_lock(&d->lock);
	if (!d->configured)
		ret = VO_ERR(DEV_NOT_CONFIG);
	else if (d->enabled)
		ret = VO_ERR(DEV_ENABLED);
	else if (!vo_has_error(dev))
		ret = dev_start_locked(d);
	if (ret)
		goto out;

	d->enabled = true;
	d->owner = owner;
	d->hdmi_on = !dev;
	d->fps_set = d->fps;
	if (!dev && d->audio_rate)
		audio_apply(d);
	gfx_apply_alpha(d);
	/* What was set up before, or in an earlier life of the device */
	for (i = 0; i < VO_LAYERS; i++) {
		if (vo_layer_dev(i) != d || !vo_layers[i].enabled)
			continue;
		layer_block_on(d, i);
		blocks_update(d, i);
	}
out:
	mutex_unlock(&d->lock);
	return ret;
}

static void wbc_stop_locked(void);
static void gfx_block_off(u32 gfx);

/* The device has stopped, so what the hardware still seems to have is free */
static void dev_reclaim(struct vo_dev *d)
{
	u32 i, k;

	for (i = 0; i < VO_LAYERS; i++) {
		struct vo_layer *l = &vo_layers[i];

		if (vo_layer_dev(i) != d)
			continue;
		l->block_on = l->canvas_ok = false;
		vo_queue_wait_off(&l->q);
		vo_queue_flush(&l->q, VO_SHOWN);
		for (k = 0; k < VO_CHNS; k++) {
			l->chn[k].block = VO_NO_BLOCK;
			if (l->part)
				vo_queue_flush(&l->chn[k].q, VO_SHOWN);
			else
				l->chn[k].redraw = l->chn[k].enabled;
		}
	}
	for (i = d->id; i < VO_GFXS; i += 2)
		gfx_flush(d, i, VO_SHOWN);
	if (!d->id)
		vo_queue_flush(&vo_wbc.q, VO_SHOWN);
}

s32 vo_dev_off(u32 dev)
{
	struct vo_dev *d = &vo_devs[dev];
	vou_dev_toggle_t off = { dev, 0 };
	s32 ret = 0;
	u32 i;

	mutex_lock(&d->lock);
	if (d->enabled) {
		if (!dev)
			wbc_stop_locked();
		for (i = dev; i < VO_GFXS; i += 2)
			gfx_block_off(i);
		ret = lld(VOU_CMD_TOGGLE_DEV, &off);
		d->enabled = false;
		d->hdmi_on = false;
		d->owner = NULL;
		dev_reclaim(d);
		/* Switching off resets the hardware */
		WRITE_ONCE(vo_error[dev], false);
	}
	d->configured = false;
	mutex_unlock(&d->lock);
	return ret;
}

s32 vo_dev_test(u32 dev, const struct vo_test *t)
{
	struct vo_dev *d = &vo_devs[dev];
	vou_testmode_info_t mode = {
		.devId = dev,
		.test_mode_eb = t->enable == 1,
		.test_mode = t->mode,
		.blk_w = t->blk_w,
		.blk_h = t->blk_h,
	};
	vou_dev_toggle_t off = { dev, 0 };
	vou_output_info_t out;
	s32 ret;
	u32 i;

	ret = mode_find(t->sync, &out);
	if (ret)
		return ret;
	if (t->enable == 1 && (t->mode > TEST_MODE_CHESS_BOARD || !t->blk_w || !t->blk_h))
		return VO_ERR(PARAM);
	ret = hw_start();
	if (ret)
		return ret;

	mutex_lock(&d->lock);
	if (d->enabled) {
		if (!dev)
			wbc_stop_locked();
		for (i = dev; i < VO_GFXS; i += 2)
			gfx_block_off(i);
		lld(VOU_CMD_TOGGLE_DEV, &off);
		dev_reclaim(d);
	}
	ret = lld(VOU_CMD_SET_TESTMODE_INFO, &mode);
	if (!ret) {
		d->out = out;
		d->fps = out.progressive ? out.frame_rate : out.frame_rate / 2;
		d->attr.intf_sync = t->sync;
		ret = dev_start_locked(d);
	}
	/* Its pattern stays until the device is disabled */
	d->enabled = !ret;
	mutex_unlock(&d->lock);
	return ret;
}

s32 vo_dev_set_fps(u32 dev, u32 fps)
{
	if (!fps || fps > 240)
		return VO_ERR(PARAM);
	vo_devs[dev].fps_set = fps;
	return 0;
}

s32 vo_hdmi_onoff(bool on)
{
	struct vo_dev *d = &vo_devs[0];
	vou_hdmi_ctrl_t ctrl = { 0, on };
	s32 ret = 0;

	mutex_lock(&d->lock);
	if (d->enabled) {
		ret = lld(VOU_CMD_HDMI_VO_CONTROL, &ctrl);
		if (!ret)
			d->hdmi_on = on;
	}
	mutex_unlock(&d->lock);
	return ret;
}

s32 vo_hdmi_audio(u32 rate)
{
	struct vo_dev *d = &vo_devs[0];

	mutex_lock(&d->lock);
	d->audio_rate = rate;
	if (d->enabled)
		audio_apply(d);
	mutex_unlock(&d->lock);
	return 0;
}

s32 vo_hdmi_pol(const struct vo_pol *p)
{
	vou_hdmi_pol_t arg = { 0, !!p->hsync, !!p->vsync, !!p->de };

	return lld(VOU_CMD_SET_HDMI_POL, &arg);
}

s32 vo_hdmi_edid(struct vo_edid *e)
{
	vou_hdmi_edid_t *arg = kzalloc(sizeof(*arg), GFP_KERNEL);
	s32 ret;

	if (!arg)
		return VO_ERR(NOMEM);
	ret = lld(VOU_CMD_GET_HDMI_EDID, arg);
	memset(e, 0, sizeof(*e));
	if (!ret) {
		e->valid = 1;
		e->len = sizeof(arg->data);
		memcpy(e->data, arg->data, sizeof(arg->data));
	}
	kfree(arg);
	return ret;
}

s32 vo_y2r_set(const struct vo_matrix *m)
{
	vou_y2r_cfg_t arg = { .devId = 0, .eb = m->enable == 1 };

	memcpy(arg.matrix.coef, m->coef, sizeof(m->coef));
	memcpy(arg.matrix.offset, m->offset, sizeof(m->offset));
	return lld(VOU_CMD_SET_Y2R_MATRIX, &arg);
}

s32 vo_y2r_get(struct vo_matrix *m)
{
	vou_y2r_cfg_t arg = { .devId = 0 };
	s32 ret = lld(VOU_CMD_GET_Y2R_MATRIX, &arg);

	m->enable = arg.eb;
	memcpy(m->coef, arg.matrix.coef, sizeof(m->coef));
	memcpy(m->offset, arg.matrix.offset, sizeof(m->offset));
	return ret;
}

/* ---- layers ---- */

s32 vo_layer_config(u32 layer, const struct vo_layer_attr *a)
{
	struct vo_dev *d = vo_layer_dev(layer);
	struct vo_layer *l = &vo_layers[layer];
	s32 ret = 0;

	mutex_lock(&d->lock);
	if (l->enabled) {
		ret = VO_ERR(NOT_DISABLE);
	} else {
		l->attr = *a;
		l->part = layer != 1;
		l->configured = true;
	}
	mutex_unlock(&d->lock);
	return ret;
}

s32 vo_layer_part(u32 layer, u32 part)
{
	struct vo_dev *d = vo_layer_dev(layer);
	struct vo_layer *l = &vo_layers[layer];
	s32 ret = 0;

	mutex_lock(&d->lock);
	if (l->enabled)
		ret = VO_ERR(NOT_DISABLE);
	else
		/* An interlaced NTSC picture only comes out of a canvas */
		l->part = layer == 1 && vo_ntsc(d) ? 0 : part;
	mutex_unlock(&d->lock);
	return ret;
}

s32 vo_layer_depth(u32 layer, u32 depth)
{
	struct vo_dev *d = vo_layer_dev(layer);
	s32 ret = 0;

	mutex_lock(&d->lock);
	if (vo_layers[layer].enabled)
		ret = VO_ERR(NOT_PERM);
	else if (!depth || depth > min_t(u32, vo_depth_max, VO_DEPTH_LIMIT))
		ret = VO_ERR(PARAM);
	else
		vo_layers[layer].depth = depth;
	mutex_unlock(&d->lock);
	return ret;
}

static s32 chn_on_locked(struct vo_dev *d, u32 layer, u32 chn);
static void chn_off_locked(struct vo_dev *d, u32 layer, u32 chn);

s32 vo_layer_on(u32 layer, const void *owner)
{
	static const char * const name[VO_LAYERS][2] = {
		{ "vou-vhd0-a", "vou-vhd0-b" },
		{ "vou-vsd0-a", "vou-vsd0-b" },
		{ "vou-vpip-a", "vou-vpip-b" },
	};
	struct vo_dev *d = vo_layer_dev(layer);
	struct vo_layer *l = &vo_layers[layer];
	s32 ret = 0;
	u32 i;

	mutex_lock(&d->lock);
	if (!l->configured) {
		ret = VO_ERR(NOT_CONFIG);
		goto out;
	}
	if (l->enabled) {
		ret = l->owner == owner ? 0 : VO_ERR(NOT_DISABLE);
		goto out;
	}
	if (vo_has_error(d->id))
		goto out;
	if (layer == 1 && vo_ntsc(d))
		l->part = 0;

	/* Without it a channel can still show pictures from elsewhere */
	if (vo_pool_create(&l->pool, d->id, layer, name[layer][0], l->attr.image.w,
			   l->attr.image.h, l->attr.pixfmt, l->depth, true))
		FY_LOG(FY_LOG_ERR, FY_ID_VOU, "layer %u: no memory for canvases\n", layer);

	if (!l->part) {
		ret = vo_pool_create(&l->screen, d->id, layer + 4, name[layer][1],
				     l->attr.image.w, l->attr.image.h, l->attr.pixfmt,
				     clamp(vo_buf_len, 1, 8) + 1, false);
		if (!ret)
			ret = vo_queue_open(&l->q, 3, d->fps);
	}
	l->enabled = !ret;
	l->chn_cnt = 0;
	l->drawn = l->drawn_sec = l->drawn_last = 0;
	l->draw_start = l->draw_us = l->draw_us_max = 0;
	l->begun = false;
	l->canvas_ok = false;
	if (!ret && !l->part) {
		ret = layer_block_on(d, layer);
		l->enabled = !ret;
	}
	if (ret) {
		vo_queue_close(&l->q);
		vo_pool_destroy(&l->screen);
		vo_pool_destroy(&l->pool);
		goto out;
	}
	l->owner = owner;
	for (i = 0; i < VO_CHNS; i++) {
		if (!l->chn[i].owner)
			continue;
		if (chn_on_locked(d, layer, i)) {
			l->chn[i].owner = NULL;
			FY_LOG(FY_LOG_ERR, FY_ID_VOU,
			       "layer %u channel %u: cannot come on\n", layer, i);
		}
	}
out:
	mutex_unlock(&d->lock);
	return ret;
}


s32 vo_layer_off(u32 layer)
{
	struct vo_dev *d = vo_layer_dev(layer);
	struct vo_layer *l = &vo_layers[layer];
	u32 i;

	mutex_lock(&d->lock);
	if (l->enabled) {
		/* Their memory goes with the layer; they come back with it */
		for (i = 0; i < VO_CHNS; i++)
			chn_off_locked(d, layer, i);
		if (l->block_on)
			block_set(d, layer_block(layer), NULL, false);
		l->block_on = l->canvas_ok = false;
		vo_queue_close(&l->q);
		vo_queue_wait_off(&l->q);
		vo_queue_flush(&l->q, VO_SHOWN);
		vo_pool_destroy(&l->screen);
		vo_pool_destroy(&l->pool);
		l->enabled = false;
		l->begun = false;
		l->owner = NULL;
		l->depth = 3;
	}
	l->configured = false;
	mutex_unlock(&d->lock);
	return 0;
}

/* Between Begin and End the channels keep still, so that they change at once */
s32 vo_layer_begin(u32 layer)
{
	struct vo_dev *d = vo_layer_dev(layer);

	mutex_lock(&d->lock);
	vo_layers[layer].begun = true;
	mutex_unlock(&d->lock);
	return 0;
}

s32 vo_layer_end(u32 layer)
{
	struct vo_dev *d = vo_layer_dev(layer);
	struct vo_layer *l = &vo_layers[layer];
	s32 ret;
	u32 i;

	mutex_lock(&d->lock);
	l->begun = false;
	for (i = 0; i < VO_CHNS; i++)
		l->chn[i].pending = false;
	ret = blocks_update(d, layer);
	mutex_unlock(&d->lock);
	if (ret)
		FY_LOG(FY_LOG_ERR, FY_ID_VOU,
		       "layer %u: not all channels fit on the screen (%x)\n", layer, ret);
	return 0;
}

/* ---- channels ---- */

s32 vo_chn_config(u32 layer, u32 chn, const struct vo_chn_attr *a)
{
	struct vo_dev *d = vo_layer_dev(layer);
	struct vo_chn *c = &vo_layers[layer].chn[chn];
	s32 ret = 0;

	mutex_lock(&d->lock);
	if (c->enabled) {
		ret = VO_ERR(CHN_NOT_DISABLE);
	} else {
		c->attr = *a;
		c->rect = a->rect;
		memset(&c->roi, 0, sizeof(c->roi));
	}
	mutex_unlock(&d->lock);
	return ret;
}

static s32 chn_on_locked(struct vo_dev *d, u32 layer, u32 chn)
{
	struct vo_layer *l = &vo_layers[layer];
	struct vo_chn *c = &l->chn[chn];
	s32 ret;

	if (l->part && chn >= (layer ? 1 : VO_HW_CHNS))
		return VO_ERR(CHNID);
	if (!rect_fits(&c->rect) || !c->rect.w || !c->rect.h ||
	    (!l->part && (c->rect.x + c->rect.w > l->attr.image.w ||
			  c->rect.y + c->rect.h > l->attr.image.h)))
		return VO_ERR(RECT);
	ret = vo_queue_open(&c->q, l->depth, c->fps);
	if (ret)
		return ret;
	/* It then has no canvases, but SendFrame does not need them */
	if (vo_canvas_open(layer, chn))
		FY_LOG(FY_LOG_ERR, FY_ID_VOU, "layer %u channel %u: no canvas\n", layer, chn);

	c->enabled = c->shown = true;
	c->paused = c->step = false;
	c->pending = l->begun && l->part;
	c->redraw = !l->part;
	l->chn_cnt++;
	if (c->pending)
		return 0;
	/* Like Molchip's, no error: it shows when there is room for it */
	ret = blocks_update(d, layer);
	if (l->part && d->enabled && c->block == VO_NO_BLOCK)
		FY_LOG(FY_LOG_ERR, FY_ID_VOU,
		       "layer %u channel %u: no place on the screen (%x)\n",
		       layer, chn, ret);
	return 0;
}

/* Before its layer is on, a channel is only noted; it comes on with the layer */
s32 vo_chn_on(u32 layer, u32 chn, const void *owner)
{
	struct vo_dev *d = vo_layer_dev(layer);
	struct vo_chn *c = &vo_layers[layer].chn[chn];
	s32 ret = 0;

	if (vo_has_error(d->id))
		return 0;
	mutex_lock(&d->lock);
	if (c->owner && c->owner != owner)
		ret = VO_ERR(CHN_NOT_DISABLE);
	else if (!c->enabled && vo_layers[layer].enabled)
		ret = chn_on_locked(d, layer, chn);
	if (!ret)
		c->owner = owner;
	mutex_unlock(&d->lock);
	return ret;
}

static void chn_off_locked(struct vo_dev *d, u32 layer, u32 chn)
{
	struct vo_layer *l = &vo_layers[layer];
	struct vo_chn *c = &l->chn[chn];

	if (!c->enabled)
		return;
	c->enabled = c->shown = c->paused = c->step = c->pending = false;
	chn_block_off(d, c);
	vo_queue_close(&c->q);
	if (l->part && !vo_queue_wait_off(&c->q))
		FY_LOG(FY_LOG_ERR, FY_ID_VOU,
		       "layer %u channel %u: a picture did not come back\n", layer, chn);
	vo_queue_flush(&c->q, VO_SHOWN);
	vo_canvas_close(layer, chn);
	memset(&c->roi, 0, sizeof(c->roi));
	memset(&c->canvas.clip, 0, sizeof(c->canvas.clip));
	c->redraw = !l->part;
	l->chn_cnt--;
}

s32 vo_chn_off(u32 layer, u32 chn)
{
	struct vo_dev *d = vo_layer_dev(layer);

	mutex_lock(&d->lock);
	chn_off_locked(d, layer, chn);
	vo_layers[layer].chn[chn].owner = NULL;
	mutex_unlock(&d->lock);
	return 0;
}

s32 vo_chn_show(u32 layer, u32 chn, bool show)
{
	struct vo_dev *d = vo_layer_dev(layer);
	struct vo_chn *c = &vo_layers[layer].chn[chn];
	s32 ret = 0;

	mutex_lock(&d->lock);
	if (c->enabled && c->shown != show) {
		c->shown = show;
		c->redraw = !vo_layers[layer].part;
		ret = blocks_update(d, layer);
	}
	mutex_unlock(&d->lock);
	return ret;
}

s32 vo_chn_pause(u32 layer, u32 chn, u32 what)
{
	struct vo_dev *d = vo_layer_dev(layer);
	struct vo_chn *c = &vo_layers[layer].chn[chn];
	s32 ret = 0;

	mutex_lock(&d->lock);
	if (!c->enabled) {
		ret = VO_ERR(CHN_NOT_ENABLE);
	} else if (what == VO_PAUSE) {
		c->paused = true;
	} else if (what == VO_STEP) {
		c->step = c->paused;
	} else if (c->paused) {
		c->paused = c->step = false;
		vo_queue_reset_pts(&c->q);
	}
	mutex_unlock(&d->lock);
	return ret;
}

/* A part of size w of a window's axis, or a ratio in 1/1000 of it */
static void zoom_axis(u32 type, s32 at, u32 len, u32 window, u32 *pos, u32 *size)
{
	if (type == 0) {
		*pos = at & ~1;
		*size = len & ~3;
	} else {
		*pos = min(at, 1000) * window / 2000 * 2;
		*size = min(len, 1000u) * window / 4000 * 4;
	}
}

s32 vo_chn_set_zoom(u32 layer, u32 chn, const struct vo_zoom *z)
{
	struct vo_dev *d = vo_layer_dev(layer);
	struct vo_chn *c = &vo_layers[layer].chn[chn];
	vou_zoom_info_t arg = {};
	u32 x = 0, y = 0, w = 0, h = 0;
	s32 ret = 0;

	mutex_lock(&d->lock);
	if (z->type <= 1) {
		if (z->rect.x < 0 || z->rect.y < 0 || z->rect.x > 8192 ||
		    z->rect.y > 8192 || z->rect.w > 8192 || z->rect.h > 8192) {
			ret = VO_ERR(PARAM);
			goto out;
		}
		zoom_axis(z->type, z->rect.x, z->rect.w, c->rect.w, &x, &w);
		zoom_axis(z->type, z->rect.y, z->rect.h, c->rect.h, &y, &h);
		/* The scaler enlarges to four times at most */
		if (x || y || w || h) {
			w = max(w, c->rect.w / 16 * 4);
			h = max(h, c->rect.h / 16 * 4);
		}
	}
	arg.devId = d->id;
	arg.layerId = c->block;
	arg.roi = (image_roi_t){ x, y, w, h };
	if (c->block != VO_NO_BLOCK && d->enabled) {
		vou_dev_layer_t which = { d->id, c->block };

		ret = lld(VOU_CMD_EXTRA_SET_ZOOM_INFO, &arg);
		if (ret)
			goto out;
		if (READ_ONCE(c->q.cnt[VO_SHOWN]))
			ret = lld(VOU_CMD_REFRESH_LAYER, &which);
	}
	c->roi = arg.roi;
	c->redraw |= !vo_layers[layer].part;
out:
	mutex_unlock(&d->lock);
	return ret;
}

s32 vo_chn_set_border(u32 layer, u32 chn, const struct vo_border *b)
{
	struct vo_dev *d = vo_layer_dev(layer);
	struct vo_chn *c = &vo_layers[layer].chn[chn];
	s32 ret = 0;

	mutex_lock(&d->lock);
	c->border = *b;
	if (c->block != VO_NO_BLOCK && d->enabled)
		ret = block_set(d, c->block, &c->rect, b->enable == 1);
	mutex_unlock(&d->lock);
	return ret;
}

s32 vo_chn_set_cm(u32 layer, u32 chn, const struct vo_cm *cm)
{
	struct vo_dev *d = vo_layer_dev(layer);
	struct vo_chn *c = &vo_layers[layer].chn[chn];

	mutex_lock(&d->lock);
	c->cm = *cm;
	if (c->block != VO_NO_BLOCK && d->enabled)
		chn_apply_cm(d, c);	/* seen from the next picture on */
	mutex_unlock(&d->lock);
	return 0;
}

s32 vo_chn_set_param(u32 layer, u32 chn, const struct vo_chn_param *p)
{
	struct vo_dev *d = vo_layer_dev(layer);
	struct vo_chn *c = &vo_layers[layer].chn[chn];

	mutex_lock(&d->lock);
	c->param = *p;
	spin_lock_bh(&c->canvas.lock);
	if (p->mode == VO_ASPECT_MANUAL)
		c->canvas.clip = p->rect;
	else
		memset(&c->canvas.clip, 0, sizeof(c->canvas.clip));
	spin_unlock_bh(&c->canvas.lock);
	mutex_unlock(&d->lock);
	return 0;
}

/* Only the picture in picture can be moved */
s32 vo_chn_set_pos(u32 layer, u32 chn, const struct vo_point *p)
{
	struct vo_dev *d = vo_layer_dev(layer);
	struct vo_chn *c = &vo_layers[layer].chn[chn];
	struct vo_rect r;
	s32 ret = 0;

	if (layer != 2)
		return 0;
	mutex_lock(&d->lock);
	if (!vo_layers[layer].part) {
		/* The rectangle is in the canvas then, not on the screen */
		c->pos = *p;
		mutex_unlock(&d->lock);
		return 0;
	}
	r = c->rect;
	r.x = p->x & ~1;
	r.y = p->y & ~1;
	if (c->block != VO_NO_BLOCK && d->enabled) {
		vou_dev_layer_t which = { d->id, c->block };

		ret = block_set(d, c->block, &r, c->border.enable == 1);
		if (!ret && READ_ONCE(c->q.cnt[VO_SHOWN]))
			ret = lld(VOU_CMD_REFRESH_LAYER, &which);
	}
	if (!ret) {
		c->pos = *p;
		c->rect = r;
	}
	mutex_unlock(&d->lock);
	return ret;
}

s32 vo_chn_set_fps(u32 layer, u32 chn, s32 fps)
{
	struct vo_chn *c = &vo_layers[layer].chn[chn];

	if (fps < 0 || fps > 1000)
		return VO_ERR(PARAM);
	vo_queue_reset_pts(&c->q);
	WRITE_ONCE(c->fps, fps);
	WRITE_ONCE(c->q.chn_fps, fps);
	return 0;
}

s32 vo_chn_refresh(u32 layer, u32 chn)
{
	struct vo_dev *d = vo_layer_dev(layer);
	struct vo_chn *c = &vo_layers[layer].chn[chn];
	s32 ret = VO_ERR(NOT_ENABLE);

	if (chn >= (layer ? 1 : VO_HW_CHNS) && vo_layers[layer].part)
		return VO_ERR(CHNID);
	mutex_lock(&d->lock);
	if (c->enabled && !vo_layers[layer].part) {
		c->redraw = true;
		ret = 0;
	} else if (c->block != VO_NO_BLOCK && d->enabled) {
		vou_dev_layer_t which = { d->id, c->block };

		ret = lld(VOU_CMD_REFRESH_LAYER, &which);
	}
	mutex_unlock(&d->lock);
	return ret;
}

s32 vo_chn_clear(u32 layer, u32 chn)
{
	struct vo_queue *q = &vo_layers[layer].chn[chn].q;

	if (!READ_ONCE(q->open))
		return 0;
	vo_queue_flush(q, VO_BUSY);
	vo_queue_reset_pts(q);
	return 0;
}

/* Red is in the low byte here, unlike in the background's colour */
s32 vo_chn_fill(u32 layer, u32 chn, u32 rgb)
{
	u8 r = rgb, g = rgb >> 8, b = rgb >> 16;
	const image_yuv_t yuv = {
		.y = ((66 * r + 129 * g + 25 * b) >> 8) + 16,
		.u = ((-38 * r - 74 * g + 112 * b) >> 8) + 128,
		.v = ((112 * r - 94 * g - 18 * b) >> 8) + 128,
	};
	struct video_frame_info f;
	struct vo_rect whole;
	u32 job;
	s32 ret;

	ret = vo_canvas_get(VO_VB_USER, layer, chn, &f, 1000);
	if (ret)
		return ret;
	whole = (struct vo_rect){ 0, 0, f.width, f.height };
	ret = vo_draw_begin(&job);
	if (!ret) {
		ret = vo_draw_fill(job, &f, &whole, &yuv);
		ret = vo_draw_end(job, !ret) ?: ret;
	}
	if (!ret)
		ret = vo_queue_send(&vo_layers[layer].chn[chn].q, &f, 0);
	vo_canvas_put(VO_VB_USER, layer, chn, &f);
	return ret;
}

s32 vo_chn_send(u32 layer, u32 chn, const struct video_frame_info *f, s32 ms)
{
	if (vo_has_error(layer == 1))
		return VO_ERR(BUSY);
	if (!frame_in_media(f))
		return VO_ERR(FRAME);
	return vo_queue_send(&vo_layers[layer].chn[chn].q, f, ms);
}

s32 vo_chn_query(u32 layer, u32 chn, struct vo_status *st)
{
	struct vo_queue *q = &vo_layers[layer].chn[chn].q;

	memset(st, 0, sizeof(*st));
	spin_lock_bh(&q->lock);
	if (q->open) {
		st->used = q->cnt[VO_BUSY] + q->cnt[VO_SHOWN];
		st->recv = q->recv;
		st->disp = q->disp;
		st->drop = q->dropped;
	}
	spin_unlock_bh(&q->lock);
	return 0;
}

/* A picture from a bound channel */
int vo_receive(u32 layer, u32 chn, u32 block, u32 type, void *data)
{
	const struct video_frame_info *f = data;
	struct vo_chn *c;

	if (layer >= VO_LAYERS || chn >= VO_CHNS || !f)
		return VO_ERR(PARAM);
	if (vo_has_error(layer == 1))
		return VO_ERR(BUSY);
	c = &vo_layers[layer].chn[chn];

	switch (type) {
	case 0:
	case MPP_DATA_VPSS_FRAME:
		if (f->compress_mode == 9 && READ_ONCE(c->enabled) &&
		    (f->width > c->rect.w || f->height > c->rect.h))
			return VO_ERR(FRAME);
		return vo_queue_preview(&c->q, f);
	case MPP_DATA_VDEC_FRAME:
		return vo_queue_play(&c->q, f, block, block);
	case 4:
		return vo_queue_play(&c->q, f, false, block);
	}
	return 0;
}

/* ---- the GUI and the cursor ---- */

static u32 gfx_block(u32 gfx)
{
	return gfx < 2 ? VOU_LAYER_OSD : VOU_LAYER_HC;
}

static void gfx_apply_alpha(struct vo_dev *d)
{
	const struct vo_gfx_alpha *osd = &vo_gfxs[d->id].alpha;
	const struct vo_gfx_alpha *hc = &vo_gfxs[d->id + 2].alpha;
	vou_galpha_info_t a = {
		.devId = d->id,
		.img0_g_alpha = 0x80,
		.img1_g_alpha = 0x80,
		.osd_g_alpha = osd->enable == 1 ? min_t(u8, osd->global, 0x80) : 0x80,
		.hc_g_alpha = hc->enable == 1 ? min_t(u8, hc->global, 0x80) : 0x80,
	};

	lld(VOU_CMD_SET_GALPHA_INFO, &a);
}

static void gfx_block_off(u32 gfx)
{
	vou_gui_layer_cfg_t cfg = { gfx & 1, gfx_block(gfx) };

	if (vo_gfxs[gfx].on)
		lld(VOU_CMD_SET_GUI_LAYER_INFO, &cfg);
	vo_gfxs[gfx].on = false;
}

/* Put the window where it belongs, if it is to be seen */
static s32 gfx_apply(struct vo_dev *d, u32 gfx)
{
	struct vo_gfx *g = &vo_gfxs[gfx];
	vou_gui_layer_cfg_t cfg = { d->id, gfx_block(gfx), 1 };
	s32 ret;

	if (!d->enabled || !g->enabled || !g->shown || !g->size.w || !g->size.h) {
		gfx_block_off(gfx);
		return 0;
	}
	/* A part may be off the screen to the right and to the bottom */
	cfg.window = (image_roi_t){
		clamp_t(s32, g->pos.x & ~1, 0, d->out.width - 2),
		clamp_t(s32, g->pos.y & ~1, 0, d->out.height - 2),
		g->size.w, g->size.h,
	};
	ret = lld(VOU_CMD_SET_GUI_LAYER_INFO, &cfg);
	g->on = !ret;
	return ret;
}

static void gfx_refresh(struct vo_dev *d, u32 gfx)
{
	vou_dev_layer_t which = { d->id, gfx_block(gfx) };

	if (vo_gfxs[gfx].on && READ_ONCE(vo_gfxs[gfx].q.cnt[VO_SHOWN]))
		lld(VOU_CMD_REFRESH_LAYER, &which);
}

s32 vo_gfx_onoff(u32 gfx, bool on, const void *owner)
{
	struct vo_dev *d = vo_gfx_dev(gfx);
	struct vo_gfx *g = &vo_gfxs[gfx];
	s32 ret = 0;

	mutex_lock(&d->lock);
	if (on && !g->enabled) {
		ret = vo_queue_open(&g->q, 5, d->fps);
		if (!ret) {
			g->enabled = g->shown = true;
			g->owner = owner;
			ret = gfx_apply(d, gfx);
		}
	} else if (!on && g->enabled) {
		g->enabled = g->shown = false;
		g->owner = NULL;
		gfx_block_off(gfx);
		vo_queue_wait_off(&g->q);
		gfx_flush(d, gfx, VO_DONE);
		gfx_flush(d, gfx, VO_SHOWN);
		vo_queue_close(&g->q);
		/* Whoever is next sets its own */
		g->size = (struct vo_size){};
		g->pos = (struct vo_point){};
	}
	mutex_unlock(&d->lock);
	return ret;
}

/* Shown again, the layer stays empty until the next update */
s32 vo_gfx_show(u32 gfx, bool show)
{
	struct vo_dev *d = vo_gfx_dev(gfx);
	struct vo_gfx *g = &vo_gfxs[gfx];
	s32 ret = 0;

	mutex_lock(&d->lock);
	if (g->shown != show || (show && !g->on)) {
		g->shown = show;
		ret = gfx_apply(d, gfx);
	}
	mutex_unlock(&d->lock);
	return ret;
}

s32 vo_gfx_set_pos(u32 gfx, const struct vo_point *p)
{
	struct vo_dev *d = vo_gfx_dev(gfx);
	s32 ret = 0;

	mutex_lock(&d->lock);
	vo_gfxs[gfx].pos = *p;
	if (vo_gfxs[gfx].on) {
		ret = gfx_apply(d, gfx);
		gfx_refresh(d, gfx);
	}
	mutex_unlock(&d->lock);
	return ret;
}

s32 vo_gfx_set_size(u32 gfx, const struct vo_size *s)
{
	struct vo_dev *d = vo_gfx_dev(gfx);
	s32 ret = 0;

	if (s->w > 8192 || s->h > 8192)
		return VO_ERR(PARAM);
	mutex_lock(&d->lock);
	vo_gfxs[gfx].size = *s;
	if (vo_gfxs[gfx].enabled && vo_gfxs[gfx].shown)
		ret = gfx_apply(d, gfx);
	mutex_unlock(&d->lock);
	return ret;
}

s32 vo_gfx_set_alpha(u32 gfx, const struct vo_gfx_alpha *a)
{
	struct vo_dev *d = vo_gfx_dev(gfx);

	mutex_lock(&d->lock);
	vo_gfxs[gfx].alpha = *a;
	gfx_apply_alpha(d);
	gfx_refresh(d, gfx);
	mutex_unlock(&d->lock);
	return 0;
}

s32 vo_gfx_update(u32 gfx, const struct video_frame_info *f, s32 ms)
{
	struct vo_dev *d = vo_gfx_dev(gfx);
	struct vo_gfx *g = &vo_gfxs[gfx];
	image_buffer_t b;
	struct vo_node *n;
	s32 ret;

	if (vo_has_error(d->id))
		return 0;
	mutex_lock(&d->lock);
	if (!g->enabled) {
		ret = VO_ERR(GFX_NOT_BOUND);
		goto out;
	}
	if (!d->enabled) {
		ret = VO_ERR(DEV_NOT_ENABLE);
		goto out;
	}
	n = vo_queue_new(&g->q, f, true);
	if (!n) {
		ret = VO_ERR(FRAME);
		goto out;
	}
	n->f.private_data = 0x80000000 | d->id << 16 | gfx << 28;
	ret = make_image(n, NULL, NULL, &b);
	if (ret) {
		vo_queue_free(n);
		goto out;
	}
	b.argb_extend_mode = ARGB_EXTEND_MODE_0;
	b.argb_pixel_alpha_eb = 1;
	b.argb_pixel_alpha_range_255 = f->pixel_format == VO_PIXFMT_ARGB8888;
	if (g->alpha.map_enable == 1) {
		b.argb_alpha0_mapping = g->alpha.alpha0;
		b.argb_alpha1_mapping = g->alpha.alpha1;
	} else {
		b.argb_alpha0_mapping = vo_map_alpha0 ? 0x80 : 0;
		b.argb_alpha1_mapping = vo_map_alpha0 ? 0 : 0x80;
	}
	/* Hidden: gone at once, as if it had been seen */
	if (g->on)
		ret = show_node(d, gfx_block(gfx), n, &b);
	else
		gfx_free(d, gfx, n);
out:
	mutex_unlock(&d->lock);
	return ret;
}

/* ---- write-back of device 0 ---- */

s32 vo_wbc_config(const struct vo_wbc_attr *a)
{
	struct vo_dev *d = &vo_devs[0];
	s32 ret = 0;

	if (!is_yuv(a->pixfmt) || !a->size.w || !a->size.h || a->size.w > 4096 ||
	    a->size.h > 4096 || !a->fps)
		return VO_ERR(PARAM);
	mutex_lock(&d->lock);
	if (vo_wbc.enabled) {
		ret = VO_ERR(NOT_DISABLE);
	} else {
		vo_wbc.attr = *a;
		vo_wbc.configured = true;
	}
	mutex_unlock(&d->lock);
	return ret;
}

s32 vo_wbc_source(const struct vo_wbc_src *s)
{
	struct vo_dev *d = &vo_devs[0];

	if (s->type > 2)
		return VO_ERR(PARAM);
	mutex_lock(&d->lock);
	vo_wbc.src = *s;
	mutex_unlock(&d->lock);
	return 0;
}

static void wbc_stop_locked(void)
{
	struct vo_wbc *w = &vo_wbc;

	if (!w->on)
		return;
	w->on = false;
	/* The hardware stops by itself after the picture */
	vo_queue_wait_off(&w->q);
}

s32 vo_wbc_onoff(bool on, const void *owner)
{
	static const u8 source[] = {
		VOU_WBC_SRC_BLENDED_YUV, VOU_WBC_SRC_V0, VOU_WBC_SRC_BLENDED_RGB,
	};
	struct vo_dev *d = &vo_devs[0];
	struct vo_wbc *w = &vo_wbc;
	s32 ret = 0;

	mutex_lock(&d->lock);
	if (on && !w->enabled) {
		vou_wbc_cfg_t cfg = {
			.devId = 0,
			.src = source[w->src.type],
			.window = { 0, 0, d->out.width, d->out.height },
		};

		if (!w->configured) {
			ret = VO_ERR(WBC_NOT_CONFIG);
			goto out;
		}
		if (!d->enabled) {
			ret = VO_ERR(DEV_NOT_ENABLE);
			goto out;
		}
		ret = lld(VOU_CMD_SET_WBC_INFO, &cfg);
		if (!ret)
			ret = vo_pool_create(&w->pool, 0, 3, "vou-wbc", w->attr.size.w,
					     w->attr.size.h, w->attr.pixfmt, w->depth, false);
		if (!ret)
			ret = vo_queue_open(&w->q, 5, w->attr.fps);
		if (ret) {
			vo_pool_destroy(&w->pool);
			goto out;
		}
		w->request = w->receive = w->unfinished = 0;
		w->cycle = 0;
		w->start_vsync = d->vsync_cnt;
		w->enabled = w->on = true;
		w->owner = owner;
	} else if (!on && w->enabled) {
		wbc_stop_locked();
		vo_queue_close(&w->q);
		vo_queue_flush(&w->q, VO_SHOWN);
		vo_pool_destroy(&w->pool);
		w->enabled = w->configured = false;
		w->owner = NULL;
	}
out:
	mutex_unlock(&d->lock);
	return ret;
}

/* ---- start and end ---- */

int vo_disp_init(struct platform_device *pdev)
{
	u32 i, k, id = 0;
	int ret;

	vo_pdev = pdev;
	for (i = 0; i < VO_LAYERS; i++) {
		struct vo_layer *l = &vo_layers[i];

		l->pool.id = l->screen.id = VB_INVALID;
		l->depth = 3;
		vo_queue_init(&l->q, id++);
		for (k = 0; k < VO_CHNS; k++) {
			l->chn[k].block = VO_NO_BLOCK;
			l->chn[k].fps = 30;
			l->chn[k].pos = (struct vo_point){ -1, -1 };
			vo_queue_init(&l->chn[k].q, id++);
			vo_canvas_init(&l->chn[k].canvas);
		}
	}
	for (i = 0; i < VO_GFXS; i++)
		vo_queue_init(&vo_gfxs[i].q, id++);
	vo_queue_init(&vo_wbc.q, id++);
	vo_wbc.pool.id = VB_INVALID;
	vo_wbc.depth = 5;
	for (i = 0; i < VO_DEVS; i++) {
		vo_devs[i].id = i;
		mutex_init(&vo_devs[i].lock);
		init_waitqueue_head(&vo_devs[i].wait);
	}

	ret = vou_init(pdev);
	if (ret)
		return -EIO;
	for (i = 0; i < VO_DEVS; i++) {
		struct task_struct *t = kthread_run(dev_thread, &vo_devs[i], "voud-%u", i);

		if (IS_ERR(t)) {
			ret = PTR_ERR(t);
			vo_disp_exit();
			return ret;
		}
		/* It has the vertical blanking to get its work done */
		sched_set_fifo(t);
		vo_devs[i].task = t;
	}
	return 0;
}

/* All files are closed, but a bound channel or fybase can still hold things */
void vo_disp_exit(void)
{
	u32 i, k;

	vo_wbc_onoff(false, NULL);
	for (i = 0; i < VO_GFXS; i++)
		vo_gfx_onoff(i, false, NULL);
	for (i = 0; i < VO_LAYERS; i++)
		vo_layer_off(i);
	for (i = 0; i < VO_DEVS; i++) {
		vo_dev_off(i);
		if (vo_devs[i].task)
			kthread_stop(vo_devs[i].task);
		vo_devs[i].task = NULL;
	}
	if (vo_started)
		vou_cmd(vo_pdev, VOU_CMD_DISABLE, NULL);
	vo_started = false;
	vou_deinit(vo_pdev);

	for (i = 0; i < VO_LAYERS; i++) {
		vo_queue_destroy(&vo_layers[i].q);
		for (k = 0; k < VO_CHNS; k++)
			vo_queue_destroy(&vo_layers[i].chn[k].q);
	}
	for (i = 0; i < VO_GFXS; i++)
		vo_queue_destroy(&vo_gfxs[i].q);
	vo_queue_destroy(&vo_wbc.q);
}
