// SPDX-License-Identifier: GPL-2.0
/* What the vgs and the tde commands of the picture scaler have in common */

#include "vppu_mpp.h"

#define FIRST_JOB		0x10000000
#define JOB_CNT_MAX		0xefffffef

u8 vppu_alpha_threshold = 0x32;
u32 vppu_alpha_threshold_state = 1;
s8 vppu_brightness;
u16 vppu_glb_alpha = 0x80;
u8 vppu_fbc_background[3];

int vppu_map_err(int err, bool is_tde)
{
	switch (err) {
	case ERR_NULL_PTR:
		return is_tde ? TDE_ERR_NULL_PTR : VGS_ERR_NULL_PTR;
	case ERR_INVALID_PARA:
		return is_tde ? TDE_ERR_ILLEGAL : VGS_ERR_ILLEGAL;
	case ERR_JOB_TIMEOUT:
		return TDE_ERR_TIMEOUT;
	case ERR_UNSUPPORTED:
		return TDE_ERR_UNSUPPORTED;
	case ERR_NO_MEM:
		return is_tde ? TDE_ERR_NO_MEM : VGS_ERR_NO_BUF;
	}
	return err;
}

/* ---- jobs, and what /proc/umap/vppu tells about them ---- */

static DEFINE_MUTEX(info_lock);
static struct vppu_job_info job_info[JOB_INFO_CNT];
static struct vppu_job_info slowest_job;
static struct vppu_job_state_cnt job_cnt;
static struct vppu_totals totals;
static u32 next_job;

int vppu_begin_job(u32 *job)
{
	struct vppu_job_info *info;
	u64 time, hw_time;

	if (!job)
		return TDE_ERR_NULL_PTR;

	mutex_lock(&info_lock);
	/* A slot keeps the times of the job before until this one has ended */
	info = &job_info[next_job % JOB_INFO_CNT];
	time = info->time;
	hw_time = info->hw_time;
	memset(info, 0, sizeof(*info));
	info->time = time;
	info->hw_time = hw_time;
	info->id = FIRST_JOB + next_job;
	info->current_job = 1;
	if (next_job)
		job_info[(next_job - 1) % JOB_INFO_CNT].current_job = 0;
	*job = info->id;
	if (++next_job > JOB_CNT_MAX)
		next_job = 0;
	mutex_unlock(&info_lock);
	return 0;
}

void vppu_count_op(u32 job, enum vppu_op op, bool is_tde, u32 src_w, u32 src_h,
		   u32 dst_w, u32 dst_h)
{
	int i;

	mutex_lock(&info_lock);
	for (i = 0; i < JOB_INFO_CNT; i++) {
		struct vppu_job_info *info = &job_info[i];

		if (info->id != job)
			continue;
		if (op == OP_VDMA)
			info->vdma_cnt++;
		else
			info->vppu_cnt++;
		info->type = !is_tde;
		if (info->op_cnt < ARRAY_SIZE(info->op)) {
			info->op[info->op_cnt].src_w = src_w;
			info->op[info->op_cnt].src_h = src_h;
			info->op[info->op_cnt].dst_w = dst_w;
			info->op[info->op_cnt].dst_h = dst_h;
		}
		info->op_cnt++;
	}
	mutex_unlock(&info_lock);
}

int vppu_end_job(u32 job, bool is_tde)
{
	u64 start = SYS_GetTimeStamp(), time, hw_time = 0;
	int i, ret;

	ret = vppu_job_run(job, &hw_time);
	time = SYS_GetTimeStamp() - start;

	mutex_lock(&info_lock);
	if (ret) {
		job_cnt.fail++;
		mutex_unlock(&info_lock);
		ret = vppu_map_err(ret, is_tde);
		vppu_err("job 0x%x failed, 0x%x\n", job, ret);
		return ret;
	}
	job_cnt.success++;
	if (is_tde) {
		totals.tde += time;
		totals.hw_tde += hw_time;
	} else {
		totals.vgs += time;
		totals.hw_vgs += hw_time;
	}
	for (i = 0; i < JOB_INFO_CNT; i++) {
		if (job_info[i].id != job)
			continue;
		job_info[i].time = time;
		job_info[i].hw_time = hw_time;
		if (time > slowest_job.time)
			slowest_job = job_info[i];
	}
	mutex_unlock(&info_lock);
	return 0;
}

int vppu_cancel_job(u32 job)
{
	int ret = vppu_job_cancel(job);

	/* A job without commands is not known below, and that is fine */
	if (ret == ERR_INVALID_PARA)
		ret = 0;
	if (ret) {
		vppu_err("job 0x%x cannot be cancelled, %d\n", job, ret);
		return ret;
	}
	mutex_lock(&info_lock);
	job_cnt.cancel++;
	mutex_unlock(&info_lock);
	return 0;
}

void vppu_end_call(u32 job, const void *owner)
{
	if (vppu_job_exists(job))
		vppu_job_set_owner(job, owner);
	else
		vppu_buf_free(job);
}

void vppu_get_job_info(struct vppu_job_info info[JOB_INFO_CNT], struct vppu_job_info *slowest,
		       struct vppu_job_state_cnt *cnt)
{
	mutex_lock(&info_lock);
	memcpy(info, job_info, sizeof(job_info));
	*slowest = slowest_job;
	*cnt = job_cnt;
	mutex_unlock(&info_lock);
}

void vppu_take_totals(struct vppu_totals *t)
{
	mutex_lock(&info_lock);
	*t = totals;
	memset(&totals, 0, sizeof(totals));
	mutex_unlock(&info_lock);
}

/* ---- the filter's coefficients ---- */

#define COEF_CACHE_CNT		64

static struct coef_entry {
	u32 src_w, src_h, dst_w, dst_h;
	u64 used;
	vppu_scaling_coef_t coef;
} coef_cache[COEF_CACHE_CNT];
static u64 coef_clock;
static DEFINE_MUTEX(coef_lock);

/* How soft the filter is; a small picture made a little smaller needs it */
static u32 coef_level(u32 src_w, u32 src_h, u32 dst_h)
{
	if (src_w >= 1280 || src_h >= 720)
		return 16;
	if (dst_h * 7 < src_h * 4)
		return 4;
	if (dst_h * 6 < src_h * 5)
		return 12;
	return 16;
}

bool vppu_get_coef(vppu_scaling_coef_t *coef, u32 src_w, u32 src_h, u32 dst_w, u32 dst_h)
{
	struct coef_entry *e, *oldest = coef_cache;
	bool ok = true;
	int i;

	mutex_lock(&coef_lock);
	for (i = 0; i < COEF_CACHE_CNT; i++) {
		e = &coef_cache[i];
		if (e->used && e->src_w == src_w && e->src_h == src_h &&
		    e->dst_w == dst_w && e->dst_h == dst_h)
			goto found;
		if (e->used < oldest->used)
			oldest = e;
	}
	e = oldest;
	e->used = 0;
	if (scaler_coef(&e->coef, src_w, src_h, dst_w, dst_h, coef_level(src_w, src_h, dst_h))) {
		ok = false;
		goto out;
	}
	e->src_w = src_w;
	e->src_h = src_h;
	e->dst_w = dst_w;
	e->dst_h = dst_h;
found:
	e->used = ++coef_clock;
	*coef = e->coef;
out:
	mutex_unlock(&coef_lock);
	return ok;
}

/* ---- graphics surfaces ---- */

int tde_check_format(u32 format, u8 *hw_format)
{
	switch (format) {
	case TDE_ARGB4444:
		*hw_format = FORMAT_ARGB4444;
		return 0;
	case TDE_ARGB1555:
		*hw_format = FORMAT_ARGB1555;
		return 0;
	case TDE_ARGB8888:
		*hw_format = FORMAT_ARGB8888;
		return 0;
	case TDE_RGBA8888:
		*hw_format = FORMAT_RGBA8888;
		return 0;
	case TDE_BGRA8888:
		*hw_format = FORMAT_BGRA8888;
		return 0;
	}
	vppu_err("colour format %u is not supported\n", format);
	return TDE_ERR_ILLEGAL;
}

/* The hardware wants even positions: up, or down if there is no room */
static u32 even_pos(u32 pos, u32 size, u32 max)
{
	u32 up = ALIGN(pos, 2);

	return up + size > max ? pos & ~1 : up;
}

int vppu_set_osd(vppu_argb_layer_t *layer, const struct tde_surface *s,
		 const struct vppu_rect *src, const struct vppu_rect *dst)
{
	vppu_argb_info_t *img = &layer->img_info;
	int ret = tde_check_format(s->format, &img->format);

	if (ret)
		return ret;
	layer->argb_img_addr = s->phys;
	img->img_size.w = s->width;
	img->img_size.h = s->height;
	img->src_pitch = s->width;
	img->glb_alpha = 0x80;
	img->extend_mode = 3;
	img->premultiplied = 1;
	img->pixel_alpha_en = 1;
	img->pixel_alpha_range = s->alpha_max_is_255;
	img->alpha0 = s->alpha0 ?: 1;
	img->alpha1 = s->alpha1 ?: 1;

	if (src) {
		if (src->x > s->width || src->w > s->width - src->x ||
		    src->y > s->height || src->h > s->height - src->y) {
			vppu_err("(%u,%u) %ux%u is not inside %ux%u\n", src->x, src->y,
				 src->w, src->h, s->width, s->height);
			return FY_FAILURE;
		}
		img->src_roi.x = even_pos(src->x, src->w, s->width);
		img->src_roi.y = even_pos(src->y, src->h, s->height);
		img->src_roi.w = src->w;
		img->src_roi.h = src->h;
	} else {
		img->src_roi = (img_roi_t){ 0, 0, s->width, s->height };
	}
	if (dst)
		img->dst_roi = (img_roi_t){ 0, 0, dst->w, dst->h };
	else
		img->dst_roi = (img_roi_t){ 0, 0, s->width, s->height };
	return 0;
}

int vppu_set_wout_rgb(vppu_wout_info_t *out, const struct tde_surface *s,
		      const struct vppu_rect *rect, const struct tde_options *opt)
{
	int ret = tde_check_format(s->format, &out->format);
	u32 page_px = 0;

	if (ret)
		return ret;
	if (opt) {
		out->mirror_mode.valid = 1;
		out->mirror_mode.mode = opt->mirror;
	}
	out->argb1555_compare_mode = 0;
	out->argb1555_threshold = vppu_alpha_threshold;
	out->argb1555_thr_state = vppu_alpha_threshold_state;
	out->wout_img_addr = s->phys;
	out->display_pitch = s->width;
	if (!rect) {
		out->wout_roi = (img_roi_t){ 0, 0, s->width, s->height };
		return 0;
	}
	out->wout_roi.x = ALIGN(rect->x, 2);
	out->wout_roi.y = ALIGN(rect->y, 2);
	out->wout_roi.w = rect->w;
	out->wout_roi.h = rect->h;

	/* Far to the right: move the address by a page, as vppu.ko does */
	if (out->format == FORMAT_ARGB1555)
		page_px = 0x1000 / 2;
	else if (out->format == FORMAT_ARGB8888)
		page_px = 0x1000 / 4;
	if (page_px && out->wout_roi.x >= page_px) {
		out->wout_img_addr += 0x1000;
		out->wout_roi.x -= page_px;
	}
	return 0;
}

void vppu_hal_init(void)
{
	scaler_coef_init();
}
