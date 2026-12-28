// SPDX-License-Identifier: GPL-2.0
/*
 * tde, the graphics part of the picture scaler: copying, filling, scaling and
 * blending ARGB pictures. Calls add commands to a job, and ending the job runs
 * them.
 */

#include <linux/uaccess.h>

#include "vppu_mpp.h"

#define TDE_IOC_BEGIN_JOB		_IOR('t', 0x01, u32)
#define TDE_IOC_BITBLIT			_IOW('t', 0x02, struct tde_blit)
#define TDE_IOC_SOLID_DRAW		_IOW('t', 0x03, struct tde_draw)
#define TDE_IOC_QUICK_COPY		_IOW('t', 0x04, struct tde_copy)
#define TDE_IOC_QUICK_RESIZE		_IOW('t', 0x05, struct tde_copy)
#define TDE_IOC_QUICK_FILL		_IOW('t', 0x06, struct tde_fill)
#define TDE_IOC_QUICK_DEFLICKER		_IOW('t', 0x07, struct tde_copy)
#define TDE_IOC_END_JOB			_IOW('t', 0x09, struct tde_end)
#define TDE_IOC_WAIT_FOR_DONE		_IOW('t', 0x0a, u32)
#define TDE_IOC_CANCEL_JOB		_IOW('t', 0x0b, u32)
#define TDE_IOC_WAIT_ALL_DONE		_IO('t', 0x0e)
#define TDE_IOC_RESET			_IO('t', 0x0f)
#define TDE_IOC_SET_DEFLICKER		_IOW('t', 0x11, u32)
#define TDE_IOC_GET_DEFLICKER		_IOR('t', 0x12, u32)
#define TDE_IOC_SET_ALPHA_THR		_IOW('t', 0x13, u8)
#define TDE_IOC_GET_ALPHA_THR		_IOR('t', 0x14, u8)
#define TDE_IOC_SET_ALPHA_THR_STATE	_IOW('t', 0x15, u32)
#define TDE_IOC_GET_ALPHA_THR_STATE	_IOW('t', 0x16, u32)	/* it does write */
#define TDE_IOC_COMPRESS		_IOW('t', 0x19, struct tde_copy)
#define TDE_IOC_DECOMPRESS		_IOW('t', 0x1a, struct tde_copy)

/* struct tde_blit's missing: an SDK call without a second picture */
#define BLIT_ONLY_ONE			0x18
#define BLIT_NO_BACK			0x06
/* struct tde_draw's missing */
#define DRAW_NO_FILL			0x20
#define DRAW_ONLY_FILL			0x46

#define DEFLICKER_MAX			3
#define COMPRESS_HEADER			0x40
#define RESIZE_MAX_WIDTH		2048

/* What a resize returns if a side is shorter than the hardware can do */
#define TDE_TOO_SMALL			(-3)
#define MIN_SIDE			4

struct tde_copy {
	u32 job;
	struct tde_surface src;
	struct vppu_rect src_rect;
	struct tde_surface dst;
	struct vppu_rect dst_rect;
};

static_assert(sizeof(struct tde_copy) == 0x84);

struct tde_fill {
	u32 job;
	struct tde_surface dst;
	struct vppu_rect rect;
	u32 color;
};

static_assert(sizeof(struct tde_fill) == 0x48);

struct tde_draw {
	u32 job;
	struct tde_surface fore;
	struct vppu_rect fore_rect;
	struct tde_surface dst;
	struct vppu_rect dst_rect;
	u32 fill_format;
	u32 fill_color;
	struct tde_options opt;
	u32 missing;
};

static_assert(sizeof(struct tde_draw) == 0x12c);

struct tde_end {
	u32 job;
	u32 sync;
	u32 block;
	u32 timeout;
};

static u8 deflicker_level = 3;

static u32 bytes_per_pixel(u32 format)
{
	return format == TDE_ARGB4444 || format == TDE_ARGB1555 ? 2 : 4;
}

/* ---- one command each ---- */

static int quick_copy(u32 job, const struct tde_surface *src, const struct vppu_rect *src_rect,
		      const struct tde_surface *dst, const struct vppu_rect *dst_rect)
{
	vdma_cmdset_t set = { .job_id = job, .project = PROJECT_TYPE_TDE };
	vdma_cmd_t *cmd = &set.vdmacmd;
	u32 bpp = bytes_per_pixel(src->format);
	int ret;

	vppu_count_op(job, OP_VDMA, true, src_rect->w, src_rect->h, dst_rect->w, dst_rect->h);
	if (src_rect->x > src->width || src_rect->y > src->height ||
	    dst_rect->x > dst->width || dst_rect->y > dst->height) {
		vppu_err("copy: a rectangle is outside of its picture\n");
		return TDE_ERR_ILLEGAL;
	}
	if (src->format != dst->format) {
		vppu_err("copy: formats %u and %u differ\n", src->format, dst->format);
		return TDE_ERR_UNSUPPORTED;
	}
	ret = tde_check_format(src->format, &cmd->format);
	if (ret)
		return ret;
	cmd->src_size = (img_size_t){ src->width, src->height };
	cmd->src_roi = (img_roi_t){ src_rect->x, src_rect->y, src_rect->w, src_rect->h };
	cmd->src_pitch = src->stride / bpp;
	cmd->srcaddr = src->phys;
	cmd->uv_srcaddr = src->phys2;
	cmd->dst_size = (img_size_t){ dst->width, dst->height };
	cmd->dst_roi = (img_roi_t){ dst_rect->x, dst_rect->y, dst_rect->w, dst_rect->h };
	cmd->dst_pitch = dst->stride / bpp;
	cmd->dstaddr = dst->phys;
	cmd->uv_dstaddr = dst->phys2;
	return vppu_map_err(vppu_job_add_vdma(&set), true);
}

static int quick_fill(u32 job, const struct tde_surface *dst, const struct vppu_rect *rect,
		      u32 color)
{
	vdma_cmdset_t set = { .job_id = job, .project = PROJECT_TYPE_TDE };
	vdma_cmd_t *cmd = &set.vdmacmd;
	int ret;

	vppu_count_op(job, OP_VDMA, true, rect->w, rect->h, rect->w, rect->h);
	ret = tde_check_format(dst->format, &cmd->format);
	if (ret)
		return ret;
	cmd->workmode = 1;
	cmd->dst_size = (img_size_t){ dst->width, dst->height };
	cmd->dst_roi = (img_roi_t){ rect->x, rect->y, rect->w, rect->h };
	cmd->dst_pitch = dst->stride / bytes_per_pixel(dst->format);
	cmd->dstaddr = dst->phys;
	cmd->uv_dstaddr = dst->phys2;
	cmd->fill_data = color;
	return vppu_map_err(vppu_job_add_vdma(&set), true);
}

/* A command for the graphics channel; too big for the stack */
static g2d_cmdset_t *new_ch1(u32 job)
{
	g2d_cmdset_t *set = kzalloc_obj(*set);

	if (set) {
		set->job_id = job;
		set->project = PROJECT_TYPE_TDE;
		set->g2dcmd.workmode.layer1_eb = 1;
	}
	return set;
}

static int add_ch1(const g2d_cmdset_t *set)
{
	return vppu_map_err(vppu_job_add_ch1(set), true);
}

static void set_rgbsc(vppu_rgbsc_info_t *sc, const struct vppu_rect *src,
		      const struct vppu_rect *dst, bool after_blending, bool deflicker)
{
	if (deflicker) {
		sc->rgbsc_en = 1;
		sc->scalar_mode = SCALAR_MODE_FILTER;
		sc->filter_level = deflicker_level;
		return;
	}
	if (src->w == dst->w && src->h == dst->h)
		return;
	sc->rgbsc_en = 1;
	sc->scalar_mode = SCALAR_MODE_LINEAR;
	/* The filter's tables are not for a picture of 4 pixels */
	sc->sccoef_valid = src->w != 4 &&
			   vppu_get_coef(&sc->scalercoef, src->w, src->h, dst->w, dst->h);
	sc->rgbsc_after_blending = after_blending;
	sc->rgb_in_w = src->w;
	sc->rgb_in_h = src->h;
}

/* Touching is overlapping: the hardware reads around a pixel */
static bool rects_overlap(const struct vppu_rect *a, const struct vppu_rect *b)
{
	return a->x <= (u64)b->x + b->w && b->x <= (u64)a->x + a->w &&
	       a->y <= (u64)b->y + b->h && b->y <= (u64)a->y + a->h;
}

/* By up to 4, in one step */
static int scale_once(u32 job, const struct tde_surface *src, const struct vppu_rect *src_rect,
		      const struct tde_surface *dst, const struct vppu_rect *dst_rect,
		      bool deflicker)
{
	g2d_cmdset_t *set;
	int ret;

	vppu_count_op(job, OP_VPPU, true, src_rect->w, src_rect->h, dst_rect->w, dst_rect->h);
	if (src->phys == dst->phys && rects_overlap(src_rect, dst_rect)) {
		vppu_err("resize: the areas overlap\n");
		return TDE_ERR_ILLEGAL;
	}
	set = new_ch1(job);
	if (!set)
		return TDE_ERR_NO_MEM;
	ret = vppu_set_osd(&set->g2dcmd.argb_layer_osd1, src, src_rect, dst_rect);
	if (!ret)
		ret = vppu_set_wout_rgb(&set->g2dcmd.ch1_wout0_info, dst, dst_rect, NULL);
	if (!ret) {
		set_rgbsc(&set->g2dcmd.ch1_rgbsc_info, src_rect, dst_rect, false, deflicker);
		ret = add_ch1(set);
	}
	kfree(set);
	return ret;
}

/* ---- resizing by any factor ---- */

/* A picture in the work buffer, like another one but of this size */
static bool tmp_surface(u32 job, struct tde_surface *tmp, const struct tde_surface *like,
			u32 w, u32 h)
{
	u32 bpp = bytes_per_pixel(like->format);
	u64 size = (u64)w * h * bpp;

	*tmp = *like;
	tmp->width = w;
	tmp->height = h;
	tmp->stride = w * bpp;
	tmp->phys = size > U32_MAX ? 0 : vppu_buf_get(BUF_TDE, job, size, false);
	if (!tmp->phys)
		vppu_err("the work buffer has no room for %ux%u\n", w, h);
	return tmp->phys;
}

/* The size between two steps that scale by up to 1 << shift */
static u32 step_size(u32 from, u32 to, u32 align, u32 shift)
{
	if (to > from)
		return max(ALIGN(to, align) >> shift, from);
	return max(ALIGN(from, align) >> shift, to);
}

static bool ratio_within(const struct vppu_rect *a, const struct vppu_rect *b, u32 max)
{
	return b->w <= (u64)a->w * max && a->w <= (u64)b->w * max &&
	       b->h <= (u64)a->h * max && a->h <= (u64)b->h * max;
}

static int quick_resize(u32 job, const struct tde_surface *src, const struct vppu_rect *src_rect,
			const struct tde_surface *dst, const struct vppu_rect *dst_rect)
{
	struct tde_surface tmp, tmp2;
	struct vppu_rect rect = {}, rect2 = {};
	int ret;

	if (src_rect->w < MIN_SIDE || src_rect->h < MIN_SIDE ||
	    dst_rect->w < MIN_SIDE || dst_rect->h < MIN_SIDE)
		return TDE_TOO_SMALL;
	if (ratio_within(src_rect, dst_rect, 4))
		return scale_once(job, src, src_rect, dst, dst_rect, false);

	if (ratio_within(src_rect, dst_rect, 16)) {
		rect.w = step_size(src_rect->w, dst_rect->w, 16, 2);
		rect.h = step_size(src_rect->h, dst_rect->h, 8, 2);
		if (!tmp_surface(job, &tmp, dst, rect.w, rect.h))
			return TDE_ERR_NO_MEM;
		ret = scale_once(job, src, src_rect, &tmp, &rect, false);
		return ret ?: scale_once(job, &tmp, &rect, dst, dst_rect, false);
	}

	/* Three steps, only to make a picture smaller */
	if (dst_rect->w >= (u64)src_rect->w * 4 || src_rect->w > (u64)dst_rect->w * 64 ||
	    dst_rect->h >= (u64)src_rect->h * 4 || src_rect->h > (u64)dst_rect->h * 64) {
		vppu_err("resize: %ux%u to %ux%u is too much\n", src_rect->w, src_rect->h,
			 dst_rect->w, dst_rect->h);
		return TDE_ERR_ILLEGAL;
	}
	rect.w = max(ALIGN(src_rect->w, 16) >> 2, dst_rect->w);
	rect.h = max(ALIGN(src_rect->h, 8) >> 2, dst_rect->h);
	rect2.w = max(ALIGN(rect.w, 16) >> 2, dst_rect->w);
	rect2.h = max(ALIGN(rect.h, 8) >> 2, dst_rect->h);
	if (!tmp_surface(job, &tmp, dst, rect.w, rect.h) ||
	    !tmp_surface(job, &tmp2, dst, rect2.w, rect2.h))
		return TDE_ERR_NO_MEM;
	ret = scale_once(job, src, src_rect, &tmp, &rect, false);
	ret = ret ?: scale_once(job, &tmp, &rect, &tmp2, &rect2, false);
	return ret ?: scale_once(job, &tmp2, &rect2, dst, dst_rect, false);
}

/*
 * The hardware wants a source whose width is a multiple of 4: copy the part
 * that is needed to one that is, with its last columns (and rows, if it is less
 * than 4 high) twice.
 */
static int align_source(u32 job, struct tde_surface *src, struct vppu_rect *rect)
{
	u32 w = rect->w, h = rect->h;
	u32 pad = ALIGN(w, 4) - w, pad_h = h < 4 ? 4 - h : 0;
	struct vppu_rect from, to = { 0, 0, w, h };
	struct tde_surface tmp;
	int ret;

	/* One pixel is less than the copy engine can do; the resize will fail */
	if (w < 2 || h < 2)
		return 0;
	if (!tmp_surface(job, &tmp, src, w + pad, h + pad_h))
		return TDE_ERR_ILLEGAL;
	ret = quick_copy(job, src, rect, &tmp, &to);
	if (!ret && pad >= 2) {
		from = (struct vppu_rect){ rect->x + w - pad, rect->y, pad, h };
		to = (struct vppu_rect){ w, 0, pad, h };
		ret = quick_copy(job, src, &from, &tmp, &to);
	}
	if (!ret && pad_h) {
		from = (struct vppu_rect){ 0, 0, w + pad, pad_h };
		to = (struct vppu_rect){ 0, h, w + pad, pad_h };
		ret = quick_copy(job, &tmp, &from, &tmp, &to);
	}
	if (ret)
		return TDE_ERR_ILLEGAL;
	*src = tmp;
	*rect = (struct vppu_rect){ 0, 0, w, h };
	return 0;
}

/* From here on the sides of both rectangles are 4 or more */
static int resize_256(u32 job, const struct tde_surface *src, const struct vppu_rect *src_rect,
		      const struct tde_surface *dst, const struct vppu_rect *dst_rect)
{
	struct vppu_rect rect = {};
	struct tde_surface tmp;
	int ret;

	if (ratio_within(src_rect, dst_rect, 16))
		return quick_resize(job, src, src_rect, dst, dst_rect);
	if (!ratio_within(src_rect, dst_rect, 256)) {
		vppu_err("resize: %ux%u to %ux%u is too much\n", src_rect->w, src_rect->h,
			 dst_rect->w, dst_rect->h);
		return TDE_ERR_ILLEGAL;
	}
	rect.w = step_size(src_rect->w, dst_rect->w, 64, 4);
	rect.h = step_size(src_rect->h, dst_rect->h, 32, 4);
	if (!tmp_surface(job, &tmp, dst, rect.w, rect.h))
		return TDE_ERR_NO_MEM;
	ret = quick_resize(job, src, src_rect, &tmp, &rect);
	return ret ?: quick_resize(job, &tmp, &rect, dst, dst_rect);
}

/*
 * Resize with the hardware's limits hidden: if the source has less than 4 rows
 * or columns, scale more of the picture to the work buffer, and copy the part
 * that was asked for.
 */
static int expand_resize(u32 job, const struct tde_surface *src, const struct vppu_rect *src_rect,
			 const struct tde_surface *dst, const struct vppu_rect *dst_rect)
{
	struct tde_surface from = *src, tmp;
	struct vppu_rect wide, big = {}, part;
	struct vppu_rect rect = *src_rect;
	bool at_right, at_bottom = false;
	u64 w, h;
	int ret;

	if (!rect.w || !rect.h)
		return TDE_TOO_SMALL;
	if (src->width & 3) {
		ret = align_source(job, &from, &rect);
		if (ret)
			return ret;
	}
	if (rect.w >= MIN_SIDE && rect.h >= MIN_SIDE &&
	    IS_ALIGNED(dst->width, 8 / bytes_per_pixel(dst->format))) {
		if (dst_rect->w < MIN_SIDE || dst_rect->h < MIN_SIDE)
			return TDE_TOO_SMALL;
		return resize_256(job, &from, &rect, dst, dst_rect);
	}

	wide = rect;
	wide.w = ALIGN(rect.w, 4);
	at_right = from.width < (u64)wide.x + wide.w;
	if (at_right)
		wide.x = from.width - wide.w;
	if (rect.h < MIN_SIDE) {
		wide.h = MIN_SIDE;
		at_bottom = from.height < (u64)wide.y + wide.h;
		if (at_bottom)
			wide.y = from.height - wide.h;
	}
	w = ALIGN(div_u64((u64)dst_rect->w * wide.w, rect.w), 4);
	h = div_u64((u64)dst_rect->h * wide.h, rect.h);
	if (w > U16_MAX || h > U16_MAX || !tmp_surface(job, &tmp, dst, w, h))
		return TDE_ERR_NO_MEM;
	big.w = w;
	big.h = h;
	ret = resize_256(job, &from, &wide, &tmp, &big);
	if (ret)
		return ret;
	part.x = at_right ? big.w - dst_rect->w : 0;
	part.y = at_bottom ? big.h - dst_rect->h : 0;
	part.w = dst_rect->w;
	part.h = dst_rect->h;
	return quick_copy(job, &tmp, &part, dst, dst_rect);
}

/* More than 2048 columns are made in two halves */
static int resize(u32 job, const struct tde_surface *src, const struct vppu_rect *src_rect,
		  const struct tde_surface *dst, const struct vppu_rect *dst_rect)
{
	struct vppu_rect s = *src_rect, d = *dst_rect;
	u32 src_half, dst_half;
	int ret;

	if (dst_rect->w <= RESIZE_MAX_WIDTH)
		return expand_resize(job, src, src_rect, dst, dst_rect);
	if (dst_rect->w > 2 * RESIZE_MAX_WIDTH) {
		vppu_err("a resize to %u pixels is too wide\n", dst_rect->w);
		return TDE_ERR_ILLEGAL;
	}
	dst_half = ALIGN(dst_rect->w / 2, 4);
	src_half = ALIGN(src_rect->w / 2, 4);
	if (src_half > src_rect->w)
		return TDE_ERR_ILLEGAL;
	s.x += src_half;
	s.w -= src_half;
	d.x += dst_half;
	d.w -= dst_half;
	ret = quick_resize(job, src, &s, dst, &d);
	if (ret)
		return ret;
	s.x = src_rect->x;
	s.w = src_half;
	d.x = dst_rect->x;
	d.w = dst_half;
	return quick_resize(job, src, &s, dst, &d);
}

/* ---- blending ---- */

/* Like align_source(), but with transparent columns */
static int align_foreground(u32 job, struct tde_surface *fore, struct vppu_rect *rect)
{
	u32 w = rect->w, h = rect->h, pad = ALIGN(w, 4) - w;
	struct vppu_rect to = { 0, 0, w, h };
	struct tde_surface tmp;
	int ret;

	if (w < 2 || h < 2)
		return 0;
	if (!tmp_surface(job, &tmp, fore, w + pad, h))
		return TDE_ERR_ILLEGAL;
	ret = quick_copy(job, fore, rect, &tmp, &to);
	if (!ret && pad >= 2) {
		struct vppu_rect right = { w, 0, pad, h };

		ret = quick_fill(job, &tmp, &right, 0);
	}
	if (ret)
		return TDE_ERR_ILLEGAL;
	*fore = tmp;
	*rect = to;
	return 0;
}

/*
 * Scale the foreground to the destination's size. The hardware does not blend
 * less than 4 rows or columns: instead of 2, blend 4 with 2 transparent ones.
 */
static int resize_foreground(struct tde_blit *b)
{
	struct vppu_rect to = {}, clear;
	bool thin = b->dst_rect.w == 2, flat = b->dst_rect.h == 2;
	struct tde_surface tmp;
	int ret;

	if (thin)
		b->dst_rect.w = 4;
	if (flat)
		b->dst_rect.h = 4;
	to.w = b->dst_rect.w;
	to.h = b->dst_rect.h;
	if (to.w > U16_MAX || !tmp_surface(b->job, &tmp, &b->fore, ALIGN(to.w, 4), to.h))
		return TDE_ERR_ILLEGAL;
	ret = resize(b->job, &b->fore, &b->fore_rect, &tmp, &to);
	if (ret)
		return ret;
	if (thin || flat) {
		clear = to;
		if (flat) {
			clear.h = 2;
			if (b->dst.height < (u64)b->dst_rect.y + 4)
				b->dst_rect.y -= 2;
			else
				clear.y = 2;
		}
		if (thin) {
			clear.w = 2;
			if (b->dst.width < (u64)b->dst_rect.x + 4)
				b->dst_rect.x -= 2;
			else
				clear.x = 2;
		}
		ret = quick_fill(b->job, &tmp, &clear, 0);
		if (ret)
			return ret;
	}
	b->fore = tmp;
	b->fore_rect = to;
	return 0;
}

/* Changes the rectangles, and the foreground, to what is really blended */
static int bit_blit(struct tde_blit *b)
{
	vppu_argb_info_t *back, *fore;
	g2d_cmdset_t *set;
	int ret;

	if (b->fore.width & 3) {
		ret = align_foreground(b->job, &b->fore, &b->fore_rect);
		if (ret)
			return ret;
	}
	if (!b->opt.resize) {
		b->back_rect.w = min(b->back_rect.w, b->fore_rect.w);
		b->back_rect.h = min(b->back_rect.h, b->fore_rect.h);
		b->fore_rect.w = b->back_rect.w;
		b->fore_rect.h = b->back_rect.h;
	} else {
		if (b->fore_rect.w != b->dst_rect.w || b->fore_rect.h != b->dst_rect.h) {
			ret = resize_foreground(b);
			if (ret)
				return ret;
		}
		b->back_rect = b->dst_rect;
	}

	vppu_count_op(b->job, OP_VPPU, true, b->fore_rect.w, b->fore_rect.h,
		      b->dst_rect.w, b->dst_rect.h);
	set = new_ch1(b->job);
	if (!set)
		return TDE_ERR_NO_MEM;
	set->g2dcmd.workmode.layer2_eb = 1;
	ret = vppu_set_osd(&set->g2dcmd.argb_layer_osd1, &b->back, &b->back_rect, &b->dst_rect);
	if (!ret)
		ret = vppu_set_osd(&set->g2dcmd.argb_layer_osd2, &b->fore, &b->fore_rect,
				   &b->dst_rect);
	if (ret)
		goto out;

	back = &set->g2dcmd.argb_layer_osd1.img_info;
	fore = &set->g2dcmd.argb_layer_osd2.img_info;
	if (!b->opt.pixel_alpha_en) {
		back->pixel_alpha_en = 0;
		fore->pixel_alpha_en = 0;
	}
	if (b->opt.global_alpha_en) {
		back->glb_alpha = min(b->opt.global_alpha & 0xff, 0x80);
		fore->glb_alpha = back->glb_alpha;
	}
	back->premultiplied = b->opt.back_premult;
	fore->premultiplied = b->opt.fore_premult;
	set_rgbsc(&set->g2dcmd.ch1_rgbsc_info, &b->back_rect, &b->dst_rect, true,
		  b->opt.deflicker == 1);
	ret = vppu_set_wout_rgb(&set->g2dcmd.ch1_wout0_info, &b->dst, &b->dst_rect, &b->opt);
	if (!ret)
		ret = add_ch1(set);
out:
	kfree(set);
	return ret;
}

/* False if the result is empty */
static bool intersect(struct vppu_rect *out, const struct vppu_rect *a, const struct vppu_rect *b)
{
	u64 right = min((u64)a->x + a->w, (u64)b->x + b->w);
	u64 bottom = min((u64)a->y + a->h, (u64)b->y + b->h);

	out->x = max(a->x, b->x);
	out->y = max(a->y, b->y);
	if (right <= out->x || bottom <= out->y)
		return false;
	out->w = right - out->x;
	out->h = bottom - out->y;
	return true;
}

static int blit_inside(struct tde_blit *b)
{
	struct tde_surface dst = b->dst, tmp;
	struct vppu_rect rect;
	int ret;

	/* Blend to the work buffer, and copy from there what is to be seen */
	if (!tmp_surface(b->job, &tmp, &dst, ALIGN(dst.width, 8), dst.height))
		return TDE_ERR_NO_MEM;
	b->dst = tmp;
	ret = bit_blit(b);
	if (ret)
		return ret;
	if (!intersect(&rect, &b->opt.clip, &b->dst_rect))
		return TDE_ERR_CLIP_AREA;
	return quick_copy(b->job, &tmp, &rect, &dst, &rect);
}

static int blit_outside(struct tde_blit *b)
{
	const struct vppu_rect *clip = &b->opt.clip, *dst = &b->dst_rect;
	struct vppu_rect rect;
	int ret = bit_blit(b);

	if (ret)
		return ret;
	if (clip->x <= dst->x && clip->y <= dst->y &&
	    (u64)dst->x + dst->w <= (u64)clip->x + clip->w &&
	    (u64)dst->y + dst->h <= (u64)clip->y + clip->h)
		return TDE_ERR_CLIP_AREA;
	if (!intersect(&rect, clip, dst))
		return 0;
	/* As vppu.ko does it: inside, the foreground without blending */
	return quick_copy(b->job, &b->fore, &rect, &b->dst, &rect);
}

static int tde_bitblit(struct tde_blit *b)
{
	if (b->missing & BLIT_ONLY_ONE)
		return quick_resize(b->job, &b->back, &b->back_rect, &b->dst, &b->dst_rect);
	/* vppu.ko took what libmpi had not filled in */
	if (b->missing & BLIT_NO_BACK) {
		vppu_err("blit without a background\n");
		return TDE_ERR_NULL_PTR;
	}
	switch (b->opt.clip_mode) {
	case 0:
		return bit_blit(b);
	case 1:
		return blit_inside(b);
	case 2:
		return blit_outside(b);
	}
	vppu_err("clip mode %u is not supported\n", b->opt.clip_mode);
	return TDE_ERR_ILLEGAL;
}

static int solid_draw(const struct tde_draw *d)
{
	struct tde_blit *b;
	int ret;

	if (d->missing & DRAW_NO_FILL) {
		vppu_err("solid draw without a colour\n");
		return TDE_ERR_NULL_PTR;
	}
	ret = quick_fill(d->job, &d->dst, &d->dst_rect, d->fill_color);
	if (ret || (d->missing & DRAW_ONLY_FILL) == DRAW_ONLY_FILL)
		return ret;

	b = kzalloc_obj(*b);
	if (!b)
		return TDE_ERR_NO_MEM;
	b->job = d->job;
	b->back = d->dst;
	b->back_rect = d->dst_rect;
	b->fore = d->fore;
	b->fore_rect = d->fore_rect;
	b->dst = d->dst;
	b->dst_rect = d->dst_rect;
	b->opt = d->opt;
	ret = bit_blit(b);
	kfree(b);
	return ret;
}

/* ---- swapping the rows' order, compression ---- */

/* Reverse: take every second row with a doubled stride, in two passes */
static int tde_reverse(u32 job, const struct tde_surface *src, const struct tde_surface *dst)
{
	struct tde_surface s, d;
	struct vppu_rect from = {}, to = {};
	int pass, ret = 0;

	if (!src || !dst)
		return TDE_ERR_NULL_PTR;
	vppu_count_op(job, OP_VPPU, true, src->width, src->height, dst->width, dst->height);
	s = *src;
	d = *dst;
	s.width *= 2;
	s.stride *= 2;
	s.height /= 2;
	d.width *= 2;
	d.stride *= 2;
	d.height /= 2;
	from.w = src->stride;
	from.h = s.height;
	to.w = dst->stride;
	to.h = d.height;
	for (pass = 0; pass < 2 && !ret; pass++) {
		g2d_cmdset_t *set = new_ch1(job);

		if (!set)
			return TDE_ERR_NO_MEM;
		from.x = pass ? src->stride : 0;
		to.x = pass ? 0 : dst->stride;
		ret = vppu_set_osd(&set->g2dcmd.argb_layer_osd1, &s, &from, &to);
		if (!ret)
			ret = vppu_set_wout_rgb(&set->g2dcmd.ch1_wout0_info, &d, &to, NULL);
		if (!ret) {
			set_rgbsc(&set->g2dcmd.ch1_rgbsc_info, &from, &to, false, false);
			ret = add_ch1(set);
		}
		kfree(set);
	}
	return ret;
}

static void use_pixel_alpha(vppu_argb_info_t *img)
{
	img->premultiplied = 1;
	img->pixel_alpha_en = 1;
	img->pixel_alpha_range = 1;
}

static int tde_compress(u32 job, const struct tde_surface *src, const struct tde_surface *dst)
{
	struct vppu_rect rect = {};
	vppu_background_t *bg;
	g2d_cmdset_t *set;
	int ret;

	if (!src || !dst)
		return TDE_ERR_NULL_PTR;
	vppu_count_op(job, OP_VPPU, true, src->width, src->height, dst->width, dst->height);
	set = new_ch1(job);
	if (!set)
		return TDE_ERR_NO_MEM;
	bg = &set->g2dcmd.ch1_bk_info;
	bg->valid = 1;
	bg->bg_info.r = vppu_fbc_background[0];
	bg->bg_info.g = vppu_fbc_background[1];
	bg->bg_info.b = vppu_fbc_background[2];
	rect.w = src->width;
	rect.h = src->height;
	ret = vppu_set_osd(&set->g2dcmd.argb_layer_osd1, src, &rect, &rect);
	if (!ret)
		ret = vppu_set_wout_rgb(&set->g2dcmd.ch1_wout0_info, dst, &rect, NULL);
	if (!ret) {
		set->g2dcmd.argb_layer_osd1.img_info.glb_alpha = vppu_glb_alpha;
		use_pixel_alpha(&set->g2dcmd.argb_layer_osd1.img_info);
		set->g2dcmd.ch1_wout0_info.wout_img_addr = dst->phys + COMPRESS_HEADER;
		set->g2dcmd.ch1_wout0_info.wout_fbc_en = 1;
		ret = add_ch1(set);
	}
	kfree(set);
	return ret;
}

static int tde_decompress(const struct tde_copy *c)
{
	g2d_cmdset_t *set;
	int ret;

	vppu_count_op(c->job, OP_VPPU, true, c->src_rect.w, c->src_rect.h,
		      c->dst_rect.w, c->dst_rect.h);
	set = new_ch1(c->job);
	if (!set)
		return TDE_ERR_NO_MEM;
	ret = vppu_set_osd(&set->g2dcmd.argb_layer_osd1, &c->src, &c->src_rect, &c->dst_rect);
	if (!ret)
		ret = vppu_set_wout_rgb(&set->g2dcmd.ch1_wout0_info, &c->dst, &c->dst_rect, NULL);
	if (!ret) {
		set->g2dcmd.argb_layer_osd1.argb_img_addr = c->src.phys + COMPRESS_HEADER;
		set->g2dcmd.argb_layer_osd1.img_info.osd_fbc_en = 1;
		use_pixel_alpha(&set->g2dcmd.argb_layer_osd1.img_info);
		ret = add_ch1(set);
	}
	kfree(set);
	return ret;
}

/* ---- calls ---- */

static int tde_end_job(const u32 *arg)
{
	/* The job is always waited for, whatever the caller asks */
	return arg ? vppu_end_job(arg[0], true) : TDE_ERR_NULL_PTR;
}

const struct tde_export_funcs tde_funcs = {
	.begin_job = vppu_begin_job,
	.compress = tde_compress,
	.end_job = tde_end_job,
	.cancel_job = vppu_cancel_job,
	.reverse = tde_reverse,
};

union tde_arg {
	u32 val;
	u8 byte;
	struct tde_blit blit;
	struct tde_draw draw;
	struct tde_copy copy;
	struct tde_fill fill;
	struct tde_end end;
};

static int tde_call(unsigned int cmd, union tde_arg *a)
{
	const struct tde_copy *c = &a->copy;

	switch (cmd) {
	case TDE_IOC_BITBLIT:
		return tde_bitblit(&a->blit);
	case TDE_IOC_SOLID_DRAW:
		return solid_draw(&a->draw);
	case TDE_IOC_QUICK_COPY:
		return quick_copy(c->job, &c->src, &c->src_rect, &c->dst, &c->dst_rect);
	case TDE_IOC_QUICK_RESIZE:
		return resize(c->job, &c->src, &c->src_rect, &c->dst, &c->dst_rect);
	case TDE_IOC_QUICK_FILL:
		return quick_fill(a->fill.job, &a->fill.dst, &a->fill.rect, a->fill.color);
	case TDE_IOC_QUICK_DEFLICKER:
		return scale_once(c->job, &c->src, &c->src_rect, &c->dst, &c->dst_rect, true);
	case TDE_IOC_COMPRESS:
		return tde_compress(c->job, &c->src, &c->dst);
	case TDE_IOC_DECOMPRESS:
		return tde_decompress(c);
	case TDE_IOC_END_JOB:
		return vppu_end_job(a->end.job, true);
	case TDE_IOC_CANCEL_JOB:
		return vppu_cancel_job(a->val);
	case TDE_IOC_WAIT_FOR_DONE:
		/* Ending a job waits for it, so by now nobody knows it */
		return vppu_map_err(ERR_INVALID_PARA, true);
	case TDE_IOC_SET_DEFLICKER:
		if (a->byte > DEFLICKER_MAX)
			return TDE_ERR_ILLEGAL;
		deflicker_level = a->byte;
		return 0;
	case TDE_IOC_SET_ALPHA_THR:
		vppu_alpha_threshold = a->byte;
		return 0;
	case TDE_IOC_SET_ALPHA_THR_STATE:
		vppu_alpha_threshold_state = a->val;
		return 0;
	}
	return 0;
}

long tde_ioctl(struct file *file, unsigned int cmd, void __user *arg)
{
	union tde_arg *a;
	size_t size = _IOC_SIZE(cmd);
	u32 val;
	int ret;

	switch (cmd) {
	case TDE_IOC_WAIT_ALL_DONE:
		return vppu_map_err(vppu_job_wait_all(PROJECT_TYPE_TDE), true);
	case TDE_IOC_RESET:
		/* Never worked in vppu.ko, and nobody should reset others' jobs */
		return TDE_ERR_NULL_PTR;
	}
	if (_IOC_TYPE(cmd) != 't')
		return -ENOIOCTLCMD;
	if (!arg)
		return TDE_ERR_NULL_PTR;

	switch (cmd) {
	case TDE_IOC_BEGIN_JOB:
		vppu_begin_job(&val);
		return copy_to_user(arg, &val, 4) ? TDE_ERR_ILLEGAL : 0;
	case TDE_IOC_GET_DEFLICKER:
		return copy_to_user(arg, &deflicker_level, 1) ? TDE_ERR_ILLEGAL : 0;
	case TDE_IOC_GET_ALPHA_THR:
		return copy_to_user(arg, &vppu_alpha_threshold, 1) ? TDE_ERR_ILLEGAL : 0;
	case TDE_IOC_GET_ALPHA_THR_STATE:
		val = vppu_alpha_threshold_state;
		return copy_to_user(arg, &val, 4) ? TDE_ERR_ILLEGAL : 0;
	case TDE_IOC_SET_DEFLICKER:
		size = 1;
		break;
	case TDE_IOC_BITBLIT:
	case TDE_IOC_SOLID_DRAW:
	case TDE_IOC_QUICK_COPY:
	case TDE_IOC_QUICK_RESIZE:
	case TDE_IOC_QUICK_FILL:
	case TDE_IOC_QUICK_DEFLICKER:
	case TDE_IOC_END_JOB:
	case TDE_IOC_WAIT_FOR_DONE:
	case TDE_IOC_CANCEL_JOB:
	case TDE_IOC_SET_ALPHA_THR:
	case TDE_IOC_SET_ALPHA_THR_STATE:
	case TDE_IOC_COMPRESS:
	case TDE_IOC_DECOMPRESS:
		break;
	default:
		return -ENOIOCTLCMD;
	}

	a = kzalloc_obj(*a);
	if (!a)
		return TDE_ERR_NO_MEM;
	if (copy_from_user(a, arg, size)) {
		ret = TDE_ERR_ILLEGAL;
	} else {
		ret = tde_call(cmd, a);
		/* All that make a picture start with the job */
		if (size >= sizeof(struct tde_fill))
			vppu_end_call(a->val, file);
	}
	kfree(a);
	return ret;
}
