// SPDX-License-Identifier: GPL-2.0
/*
 * The commands of vgs, the video part of the picture scaler: scaling YUV
 * pictures, filling, copying into another picture, and converting to and from
 * ARGB.
 */

#include <linux/uaccess.h>

#include "vppu_mpp.h"

#define VGS_IOC_BEGIN_JOB	_IOWR('J', 0x00, u32)
#define VGS_IOC_CANCEL_JOB	_IOW('J', 0x01, u32)
#define VGS_IOC_END_JOB		_IOW('J', 0x02, u32)
#define VGS_IOC_ADD_SCALE	_IOW('J', 0x03, struct vgs_scale_arg)
#define VGS_IOC_DRAW_LINE	_IOW('J', 0x05, struct vgs_line_arg)
#define VGS_IOC_DECOMPRESS	_IOW('J', 0x08, struct vgs_scale_arg)
#define VGS_IOC_ADD_COMBINE	_IOW('J', 0x0a, struct vgs_combine_arg)
#define VGS_IOC_CONVERT		_IOWR('J', 0x12, struct vgs_convert_arg)
#define VGS_IOC_ADD_CHANGE	_IOWR('J', 0x15, struct vgs_change_arg)

/* COMPRESS_MODE_E: the video decoder's compressed frame */
#define COMPRESS_MODE_CF10	10

/* struct vgs_change_arg's type */
enum { CHANGE_YUV_YUV = 1, CHANGE_YUV_RGB, CHANGE_RGB_YUV, CHANGE_RGB_RGB };

static const struct video_frame_info *to_frame(const struct vgs_frame *f)
{
	return (const struct video_frame_info *)f;
}

static void no_borders(struct video_frame_info *f)
{
	f->offset_top = 0;
	f->offset_bottom = 0;
	f->offset_left = 0;
	f->offset_right = 0;
}

static int check_format(u32 format, u8 *hw_format)
{
	switch (format) {
	case PIXEL_FORMAT_YUV420:
		*hw_format = FORMAT_YUV420SP;
		return 0;
	case PIXEL_FORMAT_YUV422:
		*hw_format = FORMAT_YUV422SP;
		return 0;
	}
	vppu_err("pixel format %u is not supported\n", format);
	return VGS_ERR_ILLEGAL;
}

/* A command for the video channel; too big for the stack */
static vppu_cmdset_t *new_ch0(u32 job)
{
	vppu_cmdset_t *set = kzalloc_obj(*set);

	if (set) {
		set->job_id = job;
		set->project = PROJECT_TYPE_VGS;
	}
	return set;
}

static int add_ch0(const vppu_cmdset_t *set)
{
	return vppu_map_err(vppu_job_add_ch0(set), false);
}

/* Drop lines before the scaler, which can do 4 */
static int set_decimation(vppu_yuv_info_t *img)
{
	u32 sw = img->src_roi.w, sh = img->src_roi.h, dw = img->dst_roi.w, dh = img->dst_roi.h;
	int mode;

	if (sw <= dw * 4 && sh <= dh * 4)
		return 0;
	for (mode = 0; mode < 4; mode++) {
		if (sw <= dw * (8 << mode) && sh <= dh * (8 << mode)) {
			img->img0_deci_en = 1;
			img->img0_deci_mode = mode;
			return 0;
		}
	}
	vppu_err("scaling %ux%u to %ux%u is too much\n", sw, sh, dw, dh);
	return VGS_ERR_ILLEGAL;
}

/* The picture that is read, and how big it is to get; set is for its filter */
static int set_img(vppu_yuv_layer_t *layer, vppu_cmdset_t *set,
		   const struct video_frame_info *in, const struct video_frame_info *out)
{
	vppu_yuv_info_t *img = &layer->img_info;
	int ret = check_format(in->pixel_format, &img->format);

	if (ret)
		return ret;
	layer->y_img_addr = in->phys[0];
	layer->uv_img_addr = in->phys[1];
	layer->y_ot_img_addr = in->header_phys[0];
	layer->uv_ot_img_addr = in->header_phys[1];
	img->img_size = (img_size_t){ in->width, in->height };
	img->img0_fbc_en = in->compress_mode != COMPRESS_MODE_NONE;
	img->src_pitch = in->compress_mode == COMPRESS_MODE_CF10 ? ALIGN(in->width, 16) :
								   in->stride[0];
	img->src_roi = (img_roi_t){ in->offset_left, in->offset_top,
				    frame_net_w(in), frame_net_h(in) };
	img->dst_roi = (img_roi_t){ 0, 0, frame_net_w(out), frame_net_h(out) };
	img->img0_scalar_en = 1;
	img->scalar0_mode = SCALAR_MODE_LINEAR;
	img->glb_alpha = 0x80;
	if (set && img->dst_roi.w < img->src_roi.w && img->dst_roi.h < img->src_roi.h)
		set->vppucmd.sccoef0_valid = vppu_get_coef(&set->vppucmd.scalercoef0,
							   img->src_roi.w, img->src_roi.h,
							   img->dst_roi.w, img->dst_roi.h);
	img->img0_cm_info.valid = 1;
	img->img0_cm_info.huecosvalue = 0x20;
	img->img0_cm_info.contrastslope = 0x10;
	img->img0_cm_info.brightness = vppu_brightness;
	img->img0_cm_info.satvxcontrs = 0x200;
	return set_decimation(img);
}

static int set_wout(vppu_wout_info_t *wout, const struct video_frame_info *out)
{
	int ret = check_format(out->pixel_format, &wout->format);

	if (ret)
		return ret;
	wout->wout_img_addr = out->phys[0];
	wout->wout_uv_img_addr = out->phys[1];
	wout->display_pitch = out->stride[0];
	wout->wout_roi = (img_roi_t){ out->offset_left, out->offset_top,
				      frame_net_w(out), frame_net_h(out) };
	return 0;
}

/* ---- scaling ---- */

/* In one step: up to 4 times bigger, or 64 times smaller */
static int scale_once(u32 job, const struct video_frame_info *in,
		      const struct video_frame_info *out)
{
	vppu_cmdset_t *set;
	int ret;

	vppu_count_op(job, OP_VPPU, false, in->width, in->height, out->width, out->height);
	set = new_ch0(job);
	if (!set)
		return VGS_ERR_NO_BUF;
	set->vppucmd.workmode.layer1_eb = 1;
	ret = set_img(&set->vppucmd.yuv_layer, set, in, out);
	if (!ret)
		ret = set_wout(&set->vppucmd.ch0_wout0_info, out);
	if (!ret)
		ret = add_ch0(set);
	kfree(set);
	return ret;
}

/* Through a picture of this size in the work buffer */
static int scale_twice(u32 job, const struct video_frame_info *in,
		       const struct video_frame_info *out, u32 w, u32 h, bool reuse)
{
	struct video_frame_info tmp = *out;
	u32 size;
	int ret;

	tmp.width = w;
	tmp.height = h;
	tmp.stride[0] = ALIGN(w, 8);
	tmp.compress_mode = COMPRESS_MODE_NONE;
	no_borders(&tmp);
	size = frame_size(out->pixel_format, tmp.stride[0] * h);
	tmp.phys[0] = vppu_buf_get(BUF_VGS, job, size, reuse);
	if (!tmp.phys[0]) {
		vppu_err("the work buffer has no room for %ux%u\n", w, h);
		return VGS_ERR_ILLEGAL;
	}
	tmp.phys[1] = tmp.phys[0] + tmp.stride[0] * h;
	ret = scale_once(job, in, &tmp);
	return ret ?: scale_once(job, &tmp, out);
}

static int scale_steps(u32 job, const struct video_frame_info *in,
		       const struct video_frame_info *out, u32 align_w, bool reuse)
{
	u32 sw = frame_net_w(in), sh = frame_net_h(in);
	u32 dw = frame_net_w(out), dh = frame_net_h(out);

	if (sw > U16_MAX || sh > U16_MAX || dw > U16_MAX || dh > U16_MAX)
		return VGS_ERR_ILLEGAL;
	if (dw <= sw * 4 && dh <= sh * 4)
		return scale_once(job, in, out);
	if (dw > sw * 16 || dh > sh * 16) {
		vppu_err("scaling %ux%u to %ux%u is too much\n", sw, sh, dw, dh);
		return TDE_ERR_ILLEGAL;
	}
	return scale_twice(job, in, out, min(ALIGN(dw, align_w) >> 2, dw),
			   min(ALIGN(dh, 8) >> 2, dh), reuse);
}

int vgs_add_scale(u32 job, const struct video_frame_info frames[2])
{
	return frames ? scale_steps(job, &frames[0], &frames[1], 32, true) : VGS_ERR_NULL_PTR;
}

int vgs_add_chn_scale(u32 job, const struct video_frame_info *in,
		      const struct video_frame_info *out)
{
	return scale_steps(job, in, out, 16, false);
}

/* A small picture that gets less than half as high looks better in two steps */
int vgs_add_improved_scale(u32 job, const struct video_frame_info *in,
			   const struct video_frame_info *out)
{
	u32 sw = frame_net_w(in), sh = frame_net_h(in);
	u32 dw = frame_net_w(out), dh = frame_net_h(out);

	if (sw >= 1280 || sh >= 720 || sw * 2 <= dw * 3 || sh <= dh * 2)
		return scale_once(job, in, out);
	return scale_twice(job, in, out, dw, max(ALIGN(sh, 4) >> 1, dh), false);
}

int vgs_add_multi_path(u32 job, const struct video_frame_info *in,
		       const struct video_frame_info out[3])
{
	vppu_cmdset_t *set;
	vppu_cmd_t *cmd;
	int ret;

	vppu_count_op(job, OP_VPPU, false, frame_net_w(in), frame_net_h(in),
		      frame_net_w(&out[0]), frame_net_h(&out[0]));
	set = new_ch0(job);
	if (!set)
		return VGS_ERR_NO_BUF;
	cmd = &set->vppucmd;
	cmd->workmode.layer1_eb = 1;
	ret = set_img(&cmd->yuv_layer, set, in, &out[0]);
	if (!ret)
		ret = set_wout(&cmd->ch0_wout0_info, &out[0]);
	cmd->ch0_wout0_info.wout_img0_bypass = 1;
	if (!ret && out[1].pool != VB_INVALID) {
		cmd->workmode.ch0_wout1_eb = 1;
		ret = set_wout(&cmd->ch0_wout1_info, &out[1]);
	}
	if (!ret && out[2].pool != VB_INVALID) {
		cmd->workmode.ch0_wout2_eb = 1;
		ret = set_wout(&cmd->ch0_wout2_info, &out[2]);
	}
	if (!ret)
		ret = add_ch0(set);
	kfree(set);
	return ret;
}

static int decompress(const struct vgs_scale_arg *a)
{
	const struct video_frame_info *in = &a->frames[0], *out = &a->frames[1];
	vppu_yuv_info_t *img;
	vppu_cmdset_t *set;
	int ret;

	vppu_count_op(a->job, OP_VPPU, false, in->width, in->height, out->width, out->height);
	set = new_ch0(a->job);
	if (!set)
		return VGS_ERR_NO_BUF;
	set->vppucmd.workmode.layer1_eb = 1;
	img = &set->vppucmd.yuv_layer.img_info;
	ret = set_img(&set->vppucmd.yuv_layer, set, in, out);
	if (!ret)
		ret = set_wout(&set->vppucmd.ch0_wout0_info, out);
	if (!ret) {
		img->src_roi = (img_roi_t){ 0, 0, in->width, in->height };
		img->dst_roi = (img_roi_t){ 0, 0, out->width, out->height };
		ret = add_ch0(set);
	}
	kfree(set);
	return ret;
}

/* ---- filling and lines ---- */

static int fill_rect(u32 job, const struct video_frame_info *frame, const img_roi_t *rect,
		     u32 color)
{
	vdma_cmdset_t set = { .job_id = job, .project = PROJECT_TYPE_VGS };
	vdma_cmd_t *cmd = &set.vdmacmd;
	int ret = check_format(frame->pixel_format, &cmd->format);

	if (ret)
		return ret;
	cmd->workmode = 1;
	cmd->dst_size = (img_size_t){ frame->width, frame->height };
	cmd->dst_roi = *rect;
	cmd->dst_pitch = frame->stride[0];
	cmd->dstaddr = frame->phys[0];
	cmd->uv_dstaddr = frame->phys[1] ?: frame->phys[0] + frame->height * frame->stride[0];
	cmd->fill_data = color;
	return vppu_map_err(vppu_job_add_vdma(&set), false);
}

int vgs_add_fill(u32 job, const struct video_frame_info *frame, const struct vgs_color_rect *fill)
{
	img_roi_t rect;

	if (!frame || !fill)
		return VGS_ERR_NULL_PTR;
	vppu_count_op(job, OP_VDMA, false, frame->width, frame->height,
		      frame->width, frame->height);
	rect = (img_roi_t){ fill->rect.x, fill->rect.y, fill->rect.w, fill->rect.h };
	return fill_rect(job, frame, &rect, fill->color);
}

static int draw_lines(const struct vgs_line_arg *a)
{
	const struct video_frame_info *f = &a->frame;
	int ret = 0;
	u32 i;

	if (a->cnt > VGS_MAX_LINES)
		return VGS_ERR_ILLEGAL;
	vppu_count_op(a->job, OP_VDMA, false, f->width, f->height, f->width, f->height);
	for (i = 0; i < a->cnt && !ret; i++) {
		const struct vgs_line *l = &a->lines[i];
		img_roi_t rect = { l->x0, l->y0 };

		if (l->x0 == l->x1) {
			rect.w = l->thick;
			rect.h = l->y1 - l->y0;
		} else if (l->y0 == l->y1) {
			rect.w = l->x1 - l->x0;
			rect.h = l->thick;
		} else {
			vppu_err("only lines along the sides are possible\n");
			return VGS_ERR_ILLEGAL;
		}
		ret = fill_rect(a->job, f, &rect, l->color);
	}
	return ret;
}

/* ---- one picture into another ---- */

int vgs_add_combine(u32 job, const struct video_frame_info *src, const struct vppu_rect *src_rect,
		    const struct video_frame_info *dst, const struct vppu_rect *dst_rect)
{
	struct video_frame_info in, out;
	vppu_wout_info_t *wout;
	vppu_cmdset_t *set;
	int ret;

	if (!src || !src_rect || !dst || !dst_rect)
		return VGS_ERR_NULL_PTR;
	vppu_count_op(job, OP_VPPU, false, src_rect->w, src_rect->h, dst_rect->w, dst_rect->h);
	memcpy(&in, src, offsetof(struct video_frame_info, pool));
	memcpy(&out, dst, offsetof(struct video_frame_info, pool));
	in.offset_top = src_rect->y;
	in.offset_left = src_rect->x;
	in.offset_bottom = in.height - src_rect->y - src_rect->h;
	in.offset_right = in.width - src_rect->x - src_rect->w;
	no_borders(&out);
	out.offset_bottom = out.height - dst_rect->h;
	out.offset_right = out.width - dst_rect->w;

	set = new_ch0(job);
	if (!set)
		return VGS_ERR_NO_BUF;
	set->vppucmd.workmode.layer1_eb = 1;
	ret = set_img(&set->vppucmd.yuv_layer, set, &in, &out);
	wout = &set->vppucmd.ch0_wout0_info;
	if (!ret)
		ret = set_wout(wout, &out);
	if (!ret) {
		wout->wout_roi = (img_roi_t){ dst_rect->x, dst_rect->y, dst_rect->w, dst_rect->h };
		wout->wout_img0_bypass = 1;
		ret = add_ch0(set);
	}
	kfree(set);
	return ret;
}

/*
 * Swap the rows of each pair: with a doubled stride a picture is two pictures
 * side by side, one with the even and one with the odd rows.
 */
static int swap_rows(u32 job, const struct video_frame_info *src,
		     const struct video_frame_info *dst)
{
	struct video_frame_info in, out;
	int pass, ret = 0;

	memcpy(&in, src, offsetof(struct video_frame_info, pool));
	memcpy(&out, dst, offsetof(struct video_frame_info, pool));
	no_borders(&in);
	no_borders(&out);
	in.width *= 2;
	in.stride[0] *= 2;
	in.height /= 2;
	out.width *= 2;
	out.stride[0] *= 2;
	out.height /= 2;
	out.offset_right = dst->stride[0];
	for (pass = 0; pass < 2 && !ret; pass++) {
		vppu_cmdset_t *set = new_ch0(job);
		vppu_wout_info_t *wout;

		if (!set)
			return VGS_ERR_NO_BUF;
		in.offset_left = pass ? src->stride[0] : 0;
		in.offset_right = pass ? 0 : src->stride[0];
		set->vppucmd.workmode.layer1_eb = 1;
		wout = &set->vppucmd.ch0_wout0_info;
		ret = set_img(&set->vppucmd.yuv_layer, set, &in, &out);
		if (!ret)
			ret = set_wout(wout, &out);
		if (!ret) {
			wout->wout_roi.x = pass ? 0 : dst->stride[0];
			wout->wout_roi.w = dst->stride[0];
			wout->wout_img0_bypass = 1;
			ret = add_ch0(set);
		}
		kfree(set);
	}
	return ret;
}

int vgs_add_combine_reverse(u32 job, const struct video_frame_info *src,
			    const struct vppu_rect *src_rect,
			    const struct video_frame_info *dst,
			    const struct vppu_rect *dst_rect)
{
	struct video_frame_info tmp;
	int ret;

	if (!src || !src_rect || !dst || !dst_rect)
		return VGS_ERR_NULL_PTR;
	vppu_count_op(job, OP_VPPU, false, src_rect->w, src_rect->h, dst_rect->w, dst_rect->h);
	memcpy(&tmp, src, offsetof(struct video_frame_info, pool));
	tmp.stride[0] = tmp.width;
	no_borders(&tmp);
	if (tmp.width > U16_MAX || tmp.height > U16_MAX)
		return TDE_ERR_ILLEGAL;
	tmp.phys[0] = vppu_buf_get(BUF_VGS, job,
				   frame_size(tmp.pixel_format, tmp.width * tmp.height), true);
	if (!tmp.phys[0]) {
		vppu_err("the work buffer has no room for %ux%u\n", tmp.width, tmp.height);
		return TDE_ERR_ILLEGAL;
	}
	tmp.phys[1] = tmp.phys[0] + tmp.width * tmp.height;
	ret = swap_rows(job, src, &tmp);
	return ret ?: vgs_add_combine(job, &tmp, src_rect, dst, dst_rect);
}

/* ---- to and from ARGB, at the same size ---- */

static int yuv_to_rgb(vppu_cmdset_t *set, const struct vgs_convert_arg *a)
{
	const struct video_frame_info *f = to_frame(&a->frame);
	const struct tde_surface *s = &a->surface;
	vppu_yuv_layer_t *layer = &set->vppucmd.yuv1_layer;
	vppu_yuv_info_t *img = &layer->img_info;
	int ret = check_format(f->pixel_format, &img->format);

	if (ret)
		return ret;
	set->vppucmd.workmode.layer2_is_img1 = 1;
	img->img_size = (img_size_t){ f->width, f->height };
	img->src_roi = (img_roi_t){ 0, 0, f->width, f->height };
	img->src_pitch = f->stride[0];
	img->dst_roi = (img_roi_t){ 0, 0, s->width, s->height };
	img->glb_alpha = 0x80;
	layer->y_img_addr = f->phys[0];
	layer->uv_img_addr = f->phys[1];
	return vppu_set_wout_rgb(&set->vppucmd.ch0_wout0_info, s, NULL, NULL);
}

static int rgb_to_yuv(vppu_cmdset_t *set, const struct vgs_convert_arg *a)
{
	const struct video_frame_info *f = to_frame(&a->frame);
	const struct tde_surface *s = &a->surface;
	vppu_argb_info_t *img = &set->vppucmd.argb_layer_osd0.img_info;
	int ret = vppu_set_osd(&set->vppucmd.argb_layer_osd0, s, NULL, NULL);

	if (ret)
		return ret;
	img->dst_roi = (img_roi_t){ 0, 0, f->width, f->height };
	img->extend_mode = 1;
	img->alpha0 = s->alpha0;
	img->alpha1 = s->alpha1;
	ret = set_wout(&set->vppucmd.ch0_wout0_info, f);
	set->vppucmd.ch0_wout0_info.wout_roi = (img_roi_t){ 0, 0, f->width, f->height };
	return ret;
}

static int convert(const struct vgs_convert_arg *a)
{
	const struct video_frame_info *f = to_frame(&a->frame);
	const struct tde_surface *s = &a->surface;
	vppu_cmdset_t *set;
	int ret;

	if (a->to_rgb == 1) {
		vppu_count_op(a->job, OP_VPPU, false, f->width, f->height, s->width, s->height);
		if (f->compress_mode) {
			vppu_err("a compressed picture cannot be converted\n");
			return 0;	/* what vppu.ko returns */
		}
	} else {
		vppu_count_op(a->job, OP_VPPU, false, s->width, s->height, f->width, f->height);
	}
	set = new_ch0(a->job);
	if (!set)
		return VGS_ERR_NO_BUF;
	set->vppucmd.workmode.layer2_eb = 1;
	ret = a->to_rgb == 1 ? yuv_to_rgb(set, a) : rgb_to_yuv(set, a);
	if (!ret)
		ret = add_ch0(set);
	kfree(set);
	return ret;
}

static int change(struct vgs_change_arg *a)
{
	struct video_frame_info *src = (struct video_frame_info *)&a->src;
	struct video_frame_info *dst = (struct video_frame_info *)&a->dst;
	const struct tde_surface *src_rgb = &a->src_rgb, *dst_rgb = &a->dst_rgb;
	bool from_yuv = a->type == CHANGE_YUV_YUV || a->type == CHANGE_YUV_RGB;
	bool to_yuv = a->type == CHANGE_YUV_YUV || a->type == CHANGE_RGB_YUV;
	vppu_cmdset_t *set;
	vppu_cmd_t *cmd;
	int ret;

	if (a->type < CHANGE_YUV_YUV || a->type > CHANGE_RGB_RGB) {
		vppu_err("there is no change of type %u\n", a->type);
		return VGS_ERR_ILLEGAL;
	}
	vppu_count_op(a->job, OP_VPPU, false, from_yuv ? src->width : src_rgb->width,
		      from_yuv ? src->height : src_rgb->height,
		      to_yuv ? dst->width : dst_rgb->width,
		      to_yuv ? dst->height : dst_rgb->height);
	set = new_ch0(a->job);
	if (!set)
		return VGS_ERR_NO_BUF;
	cmd = &set->vppucmd;
	cmd->workmode.layer2_eb = 1;
	no_borders(src);
	no_borders(dst);
	if (from_yuv) {
		cmd->workmode.layer2_is_img1 = 1;
		ret = set_img(&cmd->yuv1_layer, NULL, src, to_yuv ? dst : src);
	} else {
		ret = vppu_set_osd(&cmd->argb_layer_osd0, src_rgb, NULL, NULL);
	}
	if (!ret)
		ret = to_yuv ? set_wout(&cmd->ch0_wout0_info, dst) :
			       vppu_set_wout_rgb(&cmd->ch0_wout0_info, dst_rgb, NULL, NULL);
	if (!ret)
		ret = add_ch0(set);
	kfree(set);
	return ret;
}

/* ---- calls ---- */

int vgs_end_job(u32 job)
{
	return vppu_end_job(job, false);
}

union vgs_task_arg {
	u32 job;
	struct vgs_scale_arg scale;
	struct vgs_line_arg line;
	struct vgs_combine_arg combine;
	struct vgs_convert_arg convert;
	struct vgs_change_arg change;
};

static int vgs_task_call(unsigned int cmd, union vgs_task_arg *a)
{
	const struct vgs_combine_arg *c = &a->combine;

	switch (cmd) {
	case VGS_IOC_CANCEL_JOB:
		return vppu_cancel_job(a->job);
	case VGS_IOC_END_JOB:
		return vgs_end_job(a->job);
	case VGS_IOC_ADD_SCALE:
		return vgs_add_scale(a->job, a->scale.frames);
	case VGS_IOC_DRAW_LINE:
		return draw_lines(&a->line);
	case VGS_IOC_DECOMPRESS:
		return decompress(&a->scale);
	case VGS_IOC_ADD_COMBINE:
		return vgs_add_combine(a->job, to_frame(&c->src), &c->src_rect,
				       to_frame(&c->dst), &c->dst_rect);
	case VGS_IOC_CONVERT:
		return convert(&a->convert);
	case VGS_IOC_ADD_CHANGE:
		return change(&a->change);
	}
	return 0;
}

long vgs_task_ioctl(struct file *file, unsigned int cmd, void __user *arg)
{
	union vgs_task_arg *a;
	u32 job;
	int ret;

	switch (cmd) {
	case VGS_IOC_BEGIN_JOB:
		if (!arg)
			return VGS_ERR_NULL_PTR;
		vppu_begin_job(&job);
		return copy_to_user(arg, &job, sizeof(job)) ? VGS_ERR_ILLEGAL : 0;
	case VGS_IOC_CANCEL_JOB:
	case VGS_IOC_END_JOB:
	case VGS_IOC_ADD_SCALE:
	case VGS_IOC_DRAW_LINE:
	case VGS_IOC_DECOMPRESS:
	case VGS_IOC_ADD_COMBINE:
	case VGS_IOC_CONVERT:
	case VGS_IOC_ADD_CHANGE:
		break;
	default:
		return -ENOIOCTLCMD;
	}
	if (!arg)
		return VGS_ERR_NULL_PTR;
	a = kzalloc_obj(*a);
	if (!a)
		return VGS_ERR_NO_MEM;
	if (copy_from_user(a, arg, _IOC_SIZE(cmd))) {
		ret = VGS_ERR_ILLEGAL;
	} else {
		ret = vgs_task_call(cmd, a);
		if (_IOC_SIZE(cmd) > sizeof(u32))
			vppu_end_call(a->job, file);
	}
	kfree(a);
	return ret;
}
