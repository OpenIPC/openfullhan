// SPDX-License-Identifier: GPL-2.0
/*
 * vgs channels: a picture goes in, and comes out scaled for up to three
 * modules that are bound to the channel's paths, or for user space.
 *
 * A path writes to a picture of its own size from the common VB pools (user
 * mode), or right into a picture of the display that it is bound to (auto
 * mode).
 */

#include <linux/delay.h>
#include <linux/kthread.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include "vppu_mpp.h"

#define VGS_CHN_CNT		64
#define VGS_PATH_CNT		3
#define VGS_MAX_DEPTH		9
#define BACKUP_PATH		2

#define STAT_PERIOD_US		4000000
#define NEVER_BACKUP		0xff	/* private_data of a backup frame */

/* What the display returns if it has no free picture: "no memory" */
#define VOU_ERR_NO_MEM		FY_ERR(FY_ID_VOU, 12)

/* What CMPI_GetModuleFuncById(FY_ID_VOU) points to, as far as it is used */
struct vou_frame_funcs {
	int (*get_frame)(u32 uid, u32 dev, u32 chn, struct video_frame_info *frame, u32 ms);
	void *reserved;
	int (*put_frame)(u32 uid, u32 dev, u32 chn, struct video_frame_info *frame);
};

enum vgs_mode { MODE_AUTO, MODE_USER };

struct vgs_path_cfg {
	u32 mode;
	u32 w;
	u32 h;
	u32 format;
};

struct vgs_crop {
	u32 en;
	u32 absolute;		/* pixels, not thousandths */
	struct vppu_rect rect;
};

struct vgs_cfg {
	struct vgs_path_cfg path[VGS_PATH_CNT];
	struct vgs_crop crop;
	bool backup;
};

/* A picture that waits for the thread */
struct vgs_node {
	struct list_head list;
	struct video_frame_info frame;
};

/* A picture that user space has */
struct vgs_held {
	struct list_head list;
	u32 path;
	u32 pool;
	u32 phys;
	bool counted;		/* it has a reference in its VB pool */
};

struct vgs_wanted {
	u32 waiters;
	bool got;
	struct video_frame_info frame;
	struct vgs_held *held;
};

struct vgs_path_stat {
	bool user;
	u32 real_w, real_h, need_w, need_h;
	u32 req_ok, free_ok, req_fail, free_fail;
	u32 sent, send_fail;
	u32 sent_now, sent_before;
};

struct vgs_stat {
	bool playback;
	u32 in_w, in_h, crop_w, crop_h;
	u32 in_now, in_before;
	u32 covered;
	u64 time_now, time_before;
	u64 since;
	struct vgs_path_stat path[VGS_PATH_CNT];
};

struct vgs_chn {
	/* Taken while a picture is processed; protects backup */
	struct mutex send_lock;
	struct video_frame_info backup;
	void *backup_virt;

	/* Taken inside send_lock, and only for a moment; protects the rest */
	struct mutex lock;
	bool created;
	bool backup_valid;
	struct vgs_cfg cfg;
	struct vgs_wanted wanted[VGS_PATH_CNT];
	struct list_head held;
	struct vgs_stat stat;

	bool async;
	bool async_playback;
	u32 async_ms;
	u32 depth;
	u32 queued;
	struct list_head queue;
	bool busy;		/* the thread has a picture of this channel */
};

/* One picture on its way through a channel */
struct vgs_send {
	struct vgs_chn *c;
	u32 chn;
	const struct video_frame_info *in;
	bool playback;
	u32 ms;
	struct vgs_cfg cfg;
	struct vgs_path_out {
		bool bound;
		bool want;
		bool from_vou;
		struct mpp_chn dest;
	} path[VGS_PATH_CNT];
	struct video_frame_info out[VGS_PATH_CNT];	/* unused: pool is VB_INVALID */
	struct video_frame_info src;			/* in, cropped */
	struct video_frame_info first[VGS_PATH_CNT];	/* what the first step writes */
};

static struct vgs_chn chns[VGS_CHN_CNT];
static struct task_struct *send_task;
static DECLARE_WAIT_QUEUE_HEAD(queue_wait);
static DECLARE_WAIT_QUEUE_HEAD(done_wait);
static DECLARE_WAIT_QUEUE_HEAD(got_wait);
static bool vgs_bypass;

static DEFINE_MUTEX(totals_lock);
static struct vppu_totals last_totals;
static u64 totals_since;

/* ---- pictures for a path ---- */

static bool is_used(const struct video_frame_info *f)
{
	return f->pool != VB_INVALID;
}

/* The common pools, waiting up to ms for a block */
static u32 get_block(u32 size, u32 ms)
{
	unsigned long end = jiffies + msecs_to_jiffies(min(ms, INT_MAX));
	u32 blk;

	for (;;) {
		blk = VB_GetBlkBySize(size, VB_UID_VGS, NULL);
		if (blk != VB_INVALID || !ms || time_after_eq(jiffies, end) ||
		    signal_pending(current))
			return blk;
		msleep_interruptible(5);
	}
}

/* A new picture: no borders, time of the one that came in */
static int new_frame(struct vgs_send *s, struct video_frame_info *f, u32 w, u32 h,
		     u32 stride, u32 rows, u32 format, u32 ms)
{
	u32 blk, size;

	if (w > U16_MAX || h > U16_MAX)
		return VGS_ERR_ILLEGAL;
	size = max(frame_size(s->in->pixel_format, stride * rows),
		   frame_size(format, stride * rows));
	if (!frame_size(s->in->pixel_format, 2) || !size)
		return VGS_ERR_ILLEGAL;
	blk = get_block(size, ms);
	if (blk == VB_INVALID)
		return s->playback ? VGS_ERR_NO_MEM : VGS_ERR_NO_BUF;
	memset(f, 0, sizeof(*f));
	f->width = w;
	f->height = h;
	f->pixel_format = format;
	f->phys[0] = VB_Handle2Phys(blk);
	f->phys[1] = f->phys[0] + stride * rows;
	f->stride[0] = stride;
	f->pts = s->in->pts;
	f->pool = VB_Handle2PoolId(blk);
	return 0;
}

/*
 * The display scales up by itself, so do not make a picture bigger than what
 * comes in, but not less than a quarter of what is shown.
 */
static u32 shrink(u32 need, u32 real, u32 align)
{
	if (real >= need)
		return need;
	return real * 4 < need ? ALIGN(need, align) >> 2 : real;
}

/* Paint the borders black: they still show an old picture */
static void clear_borders(const struct video_frame_info *f)
{
	struct vgs_color_rect fill[] = {
		{ { 0, 0, f->offset_left, f->height } },
		{ { 0, 0, f->width, f->offset_top } },
		{ { f->width - f->offset_right, 0, f->offset_right, f->height } },
		{ { 0, f->height - f->offset_bottom, f->width, f->offset_bottom } },
	};
	int i, ret = 0;
	u32 job;

	if (!f->offset_left && !f->offset_top && !f->offset_right && !f->offset_bottom)
		return;
	vppu_begin_job(&job);
	for (i = 0; i < ARRAY_SIZE(fill) && !ret; i++) {
		fill[i].color = 0x8080;
		if (fill[i].rect.w && fill[i].rect.h)
			ret = vgs_add_fill(job, f, &fill[i]);
	}
	if (ret)
		vppu_cancel_job(job);
	else
		vppu_end_job(job, false);
	if (ret)
		vppu_err("painting the borders failed, 0x%x\n", ret);
}

static const struct vou_frame_funcs *vou_funcs(void)
{
	return CMPI_GetModuleById(FY_ID_VOU) ? CMPI_GetModuleFuncById(FY_ID_VOU) : NULL;
}

/* A border shrinks with its picture, and stays even */
static s16 scale_border(s16 border, u32 now, u32 before)
{
	return ((border * (int)now / (int)before) + 1) & ~1;
}

static int get_vou_frame(struct vgs_send *s, int i, u32 real_w, u32 real_h)
{
	struct vgs_path_stat *st = &s->c->stat.path[i];
	const struct vou_frame_funcs *vou = vou_funcs();
	struct video_frame_info *f = &s->out[i];
	u32 w, h;
	int ret;

	if (!vou)
		return VGS_ERR_NO_VOU;
	if (!vou->get_frame)
		return VGS_ERR_NOT_READY;
	ret = vou->get_frame(VB_UID_VGS, s->path[i].dest.dev, s->path[i].dest.chn, f, s->ms);
	if (ret) {
		st->req_fail++;
		f->pool = VB_INVALID;
		if (ret == VOU_ERR_NO_MEM)
			return s->playback ? VGS_ERR_NO_MEM : VGS_ERR_NO_BUF;
		vppu_err("chn %u path %d: no picture from the display, 0x%x\n", s->chn, i, ret);
		return ret;
	}
	s->path[i].from_vou = true;
	st->need_w = f->width;
	st->need_h = f->height;
	if (s->path[i].dest.dev == 0) {
		w = shrink(f->width, real_w, 16);
		h = shrink(f->height, real_h, 8);
		if (w < f->width) {
			f->offset_left = scale_border(f->offset_left, w, f->width);
			f->offset_right = scale_border(f->offset_right, w, f->width);
			f->width = w;
		}
		if (h < f->height) {
			f->offset_top = scale_border(f->offset_top, h, f->height);
			f->offset_bottom = scale_border(f->offset_bottom, h, f->height);
			f->height = h;
		}
		f->stride[0] = ALIGN(f->width, 8);
	}
	f->phys[1] = f->phys[0] + f->stride[0] * f->height;
	f->pixel_format = PIXEL_FORMAT_YUV420;
	f->video_format = 0;
	f->compress_mode = COMPRESS_MODE_NONE;
	f->pts = s->in->pts;
	clear_borders(f);
	st->real_w = f->width;
	st->real_h = f->height;
	st->req_ok++;
	return 0;
}

static int get_user_frame(struct vgs_send *s, int i, u32 real_w, u32 real_h)
{
	struct vgs_path_stat *st = &s->c->stat.path[i];
	const struct vgs_path_cfg *cfg = &s->cfg.path[i];
	u32 w = cfg->w, h = cfg->h;
	int ret;

	if (s->path[i].dest.mod == FY_ID_VOU && s->path[i].dest.dev == 0) {
		st->need_w = w;
		st->need_h = h;
		w = shrink(w, real_w, 16);
		h = shrink(h, real_h, 8);
	}
	if (w > U16_MAX || h > U16_MAX)
		return VGS_ERR_ILLEGAL;
	ret = new_frame(s, &s->out[i], w, h, ALIGN(w, 16), ALIGN(h, 16), cfg->format, s->ms);
	if (ret) {
		if (ret != VGS_ERR_ILLEGAL)
			st->req_fail++;
		s->out[i].pool = VB_INVALID;
		return ret;
	}
	st->need_w = ALIGN(w, 16);
	st->need_h = h;
	st->real_w = w;
	st->real_h = h;
	st->req_ok++;
	return 0;
}

/* Nobody is bound, but user space waits for a picture */
static void get_wanted_frame(struct vgs_send *s, int i)
{
	const struct vgs_path_cfg *cfg = &s->cfg.path[i];
	u32 w = s->in->width, h = s->in->height;

	if (i != BACKUP_PATH && cfg->mode == MODE_USER) {
		w = cfg->w;
		h = cfg->h;
	}
	if (new_frame(s, &s->out[i], w, h, w, h, s->in->pixel_format, 0)) {
		vppu_err("chn %u path %d: no memory for a picture\n", s->chn, i);
		s->out[i].pool = VB_INVALID;
	}
}

/* The part of the picture that is used, for scaling to the display */
static void get_real_size(const struct vgs_send *s, u32 *w, u32 *h)
{
	const struct vgs_crop *crop = &s->cfg.crop;

	*w = s->in->width;
	*h = s->in->height;
	if (!crop->en)
		return;
	if (crop->absolute) {
		*w = crop->rect.w;
		*h = crop->rect.h;
	} else {
		*w = min(crop->rect.w * *w / 16000 << 4, *w);
		*h = min(crop->rect.h * *h / 8000 << 3, *h);
	}
}

static int get_frames(struct vgs_send *s)
{
	u32 real_w, real_h;
	int i, err, ret = 0;

	get_real_size(s, &real_w, &real_h);
	for (i = 0; i < VGS_PATH_CNT; i++) {
		if (i == BACKUP_PATH && s->cfg.backup && s->in->private_data != NEVER_BACKUP) {
			s->out[i] = s->c->backup;
			s->out[i].pool = 0;
			s->path[i].bound = false;
			s->path[i].want = false;
			break;
		}
		if (!s->path[i].bound) {
			if (s->path[i].want)
				get_wanted_frame(s, i);
			continue;
		}
		s->c->stat.crop_w = real_w;
		s->c->stat.crop_h = real_h;
		if (s->cfg.path[i].mode == MODE_USER) {
			s->c->stat.path[i].user = true;
			err = get_user_frame(s, i, real_w, real_h);
		} else if (s->cfg.path[i].mode == MODE_AUTO &&
			   s->path[i].dest.mod == FY_ID_VOU) {
			s->c->stat.path[i].user = false;
			err = get_vou_frame(s, i, real_w, real_h);
		} else {
			vppu_err("chn %u path %d: only a display can give its size\n", s->chn, i);
			err = VGS_ERR_ILLEGAL;
		}
		ret = err ?: ret;
	}
	return ret;
}

/*
 * Give the pictures back; who they were sent to has taken references. The
 * result is what vppu.ko returns: once a path had a picture, only the last
 * path's freeing counts, and errors before are in the log and the counters.
 */
static int put_frames(struct vgs_send *s, int ret)
{
	int i;

	for (i = 0; i < VGS_PATH_CNT; i++) {
		struct vgs_path_stat *st = &s->c->stat.path[i];
		struct video_frame_info *f = &s->out[i];

		if (!s->path[i].bound)
			continue;
		if (s->cfg.path[i].mode != MODE_USER && s->path[i].dest.mod != FY_ID_VOU) {
			ret = VGS_ERR_ILLEGAL;
			continue;
		}
		if (!is_used(f))
			continue;
		if (s->path[i].from_vou) {
			const struct vou_frame_funcs *vou = vou_funcs();

			if (!vou)
				ret = VGS_ERR_NO_VOU;
			else if (!vou->put_frame ||
				 vou->put_frame(VB_UID_VGS, s->path[i].dest.dev,
						s->path[i].dest.chn, f))
				ret = VGS_ERR_NOT_READY;
			else
				ret = 0;
		} else {
			ret = VB_UserSub(f->pool, f->phys[0], VB_UID_VGS);
		}
		if (ret) {
			st->free_fail++;
			vppu_err("chn %u path %d: the picture was not freed, 0x%x\n",
				 s->chn, i, ret);
		} else {
			st->free_ok++;
		}
	}
	return ret;
}

/* ---- pictures for user space ---- */

static void drop_held(struct vgs_held *held)
{
	if (held && held->counted)
		VB_UserSub(held->pool, held->phys, VB_UID_VGS);
	kfree(held);
}

/*
 * A bound path's picture goes to user space with a reference of its own, any
 * other with the one that it has.
 */
static void give_wanted(struct vgs_send *s, int i, bool ok)
{
	struct video_frame_info *f = &s->out[i];
	struct vgs_wanted *w = &s->c->wanted[i];
	struct vgs_held *held = NULL, *old = NULL;

	if (!s->path[i].want || !is_used(f))
		return;
	if (ok)
		held = kzalloc_obj(*held);
	if (!held) {
		if (!s->path[i].bound)
			VB_UserSub(f->pool, f->phys[0], VB_UID_VGS);
		return;
	}
	held->path = i;
	held->pool = f->pool;
	held->phys = f->phys[0];
	held->counted = !s->path[i].bound || !VB_UserAdd(f->pool, f->phys[0], VB_UID_VGS);

	mutex_lock(&s->c->lock);
	if (!w->waiters) {
		/* They have given up */
		old = held;
	} else {
		if (w->got)
			old = w->held;
		w->frame = *f;
		w->held = held;
		w->got = true;
	}
	mutex_unlock(&s->c->lock);
	drop_held(old);
	wake_up_all(&got_wait);
}

/* ---- the work ---- */

static void crop_input(struct vgs_send *s)
{
	const struct vgs_crop *crop = &s->cfg.crop;
	struct video_frame_info *f = &s->src;
	u32 x = crop->rect.x, y = crop->rect.y, w = crop->rect.w, h = crop->rect.h;

	*f = *s->in;
	f->offset_top = (f->offset_top + 1) & ~1;
	f->offset_bottom = (f->offset_bottom + 1) & ~1;
	f->offset_left = (f->offset_left + 1) & ~1;
	f->offset_right = (f->offset_right + 1) & ~1;
	if (!crop->en || (x >= f->width && y >= f->height))
		return;
	if (!crop->absolute) {
		x = f->width * x / 2000 << 1;
		y = f->height * y / 2000 << 1;
		w = w * f->width / 16000 << 4;
		h = h * f->height / 8000 << 3;
	}
	if (x + w > f->width)
		w = f->width - x;
	if (y + h > f->height)
		h = f->height - y;
	f->offset_top += y;
	f->offset_left += x;
	f->offset_right += f->width - x - w;
	f->offset_bottom += f->height - y - h;
}

/* Make f a picture of this size in a work buffer */
static int to_work_buffer(struct video_frame_info *f, enum vppu_buf_id buf, u32 job, u32 w, u32 h)
{
	u32 stride = ALIGN(w, 8), phys;

	phys = vppu_buf_get(buf, job, frame_size(f->pixel_format, stride * h), false);
	if (!phys) {
		vppu_err("the work buffer has no room for %ux%u\n", w, h);
		return VGS_ERR_ILLEGAL;
	}
	f->width = w;
	f->height = h;
	f->stride[0] = stride;
	f->phys[0] = phys;
	f->phys[1] = phys + stride * h;
	f->header_phys[0] = f->phys[0];
	f->header_phys[1] = f->phys[1];
	f->offset_top = 0;
	f->offset_bottom = 0;
	f->offset_left = 0;
	f->offset_right = 0;
	return 0;
}

/*
 * Does path 0 need a second step? All paths come out of one run of the
 * hardware, which can do 4 times bigger, and with two paths 2048 wide.
 */
static int first_step_main(struct vgs_send *s, u32 job, bool two_paths, bool *twice)
{
	struct video_frame_info *f = &s->first[0];
	u32 sw = frame_net_w(&s->src), sh = frame_net_h(&s->src);
	u32 dw = frame_net_w(f), dh = frame_net_h(f), w, h;

	*twice = true;
	if (dw > sw * 16 || dh > sh * 16) {
		w = max(ALIGN(dw, 128) >> 4, sw);
		h = max(ALIGN(dh, 32) >> 4, sh);
	} else if (dw > sw * 4 || dh > sh * 4) {
		w = max(ALIGN(dw, 32) >> 2, sw);
		h = max(ALIGN(dh, 8) >> 2, sh);
	} else if (sw > dw * 4 || sh > dh * 4) {
		w = ALIGN(sw, 32) >> 2;
		h = ALIGN(sh, 8) >> 2;
		w = w > dw ? w : f->width;
		h = h > dh ? h : f->height;
	} else if (f->width > 2048 && two_paths) {
		w = f->width;
		h = f->height;
	} else {
		*twice = false;
		return 0;
	}
	return to_work_buffer(f, BUF_VGS, job, w, h);
}

static int first_step_second(struct vgs_send *s, u32 job, bool *twice)
{
	struct video_frame_info *f = &s->first[1];
	u32 sw = frame_net_w(&s->src), sh = frame_net_h(&s->src), dh = frame_net_h(f);

	*twice = f->width > sw * 4 || f->height > sh * 4 || sw > f->width * 4 ||
		 sh > f->height * 4 || f->width > 2048;
	if (!*twice)
		return 0;
	/* As wide as the input; the hardware makes it as low as is needed */
	return to_work_buffer(f, BUF_TDE, job, max(ALIGN(frame_net_w(f), 16) >> 2, sw),
			      dh > sh * 4 ? ALIGN(dh, 8) >> 2 : dh);
}

static int add_commands(struct vgs_send *s, u32 job, const struct video_frame_info *out)
{
	bool twice0, twice1 = false;
	int ret;

	memcpy(s->first, out, sizeof(s->first));
	ret = first_step_main(s, job, is_used(&out[1]), &twice0);
	if (!ret && is_used(&out[1]))
		ret = first_step_second(s, job, &twice1);
	if (ret)
		return ret;
	if (!twice0 && !is_used(&out[1]) && !is_used(&out[2]))
		return vgs_add_improved_scale(job, &s->src, &out[0]);

	ret = vgs_add_multi_path(job, &s->src, s->first);
	if (!ret && twice0)
		ret = vgs_add_chn_scale(job, &s->first[0], &out[0]);
	if (!ret && twice1)
		ret = vgs_add_chn_scale(job, &s->first[1], &out[1]);
	return ret;
}

static int scale_frame(struct vgs_send *s)
{
	struct video_frame_info *out;
	u32 job;
	int ret;

	out = kmemdup(s->out, sizeof(s->out), GFP_KERNEL);
	if (!out)
		return VGS_ERR_NO_MEM;
	/* The hardware's first output is always on */
	if (!is_used(&out[0])) {
		swap(out[0], out[1]);
		if (!is_used(&out[0]))
			swap(out[0], out[2]);
	}
	crop_input(s);
	vppu_begin_job(&job);
	ret = add_commands(s, job, out);
	if (ret) {
		vppu_err("chn %u: a picture cannot be scaled, 0x%x\n", s->chn, ret);
		vppu_cancel_job(job);
		vppu_buf_free(job);
	} else {
		ret = vppu_end_job(job, false);
	}
	kfree(out);
	return ret;
}

/* The binding may have changed since the picture was made for it */
static bool still_bound(const struct vgs_send *s, int i)
{
	struct mpp_chn src = { FY_ID_VGS, i, s->chn };
	struct mpp_bind_dest dest;

	return !SYS_GetBindbySrc(&src, &dest) && dest.cnt &&
	       !memcmp(&dest.chn[0], &s->path[i].dest, sizeof(dest.chn[0]));
}

static int send_frames(struct vgs_send *s)
{
	bool any = false;
	int i, ret;

	for (i = 0; i < VGS_PATH_CNT; i++) {
		struct vgs_path_stat *st = &s->c->stat.path[i];

		if (!s->path[i].bound || !is_used(&s->out[i]) || !still_bound(s, i))
			continue;
		ret = SYS_BIND_SendData(FY_ID_VGS, i, s->chn, s->playback, MPP_DATA_VDEC_FRAME,
					&s->out[i]);
		if (ret) {
			st->send_fail++;
			vppu_warn("chn %u path %d: the next module returned 0x%x\n",
				  s->chn, i, ret);
		} else {
			st->sent++;
			st->sent_now++;
			any = true;
		}
	}
	return any ? 0 : VGS_ERR_NOT_READY;
}

static bool within(u32 in, u32 out)
{
	return out <= in * 4 && in <= out * 6 / 5;
}

/* The display takes the video decoder's compressed frames as they are */
static bool can_bypass(const struct vgs_send *s)
{
	return vgs_bypass && !s->path[1].want && !s->path[2].want &&
	       s->path[0].bound && s->path[0].dest.mod == FY_ID_VOU &&
	       s->in->compress_mode == 10 &&
	       within(s->in->width, s->out[0].width) && within(s->in->height, s->out[0].height);
}

static int bypass_frame(struct vgs_send *s)
{
	struct vgs_path_stat *st = &s->c->stat.path[0];
	int ret;

	s->src = *s->in;
	s->src.stride[0] = ALIGN(s->src.width, 16);
	ret = SYS_BIND_SendData(FY_ID_VGS, 0, s->chn, s->playback, MPP_DATA_VDEC_FRAME, &s->src);
	if (ret) {
		st->send_fail++;
	} else {
		st->sent++;
		st->sent_now++;
	}
	return ret;
}

/* ---- the frame before, to be shown again ---- */

static int free_backup(struct vgs_chn *c)
{
	int ret = 0;

	if (c->backup.phys[0])
		ret = CMPI_MmzFree(c->backup.phys[0], c->backup_virt);
	memset(&c->backup, 0, sizeof(c->backup));
	c->backup_virt = NULL;
	return ret;
}

static int alloc_backup(struct vgs_chn *c, const struct video_frame_info *in)
{
	struct video_frame_info *b = &c->backup;
	u32 stride = ALIGN(in->width, 8);
	int ret;

	if (b->phys[0] && (b->width != in->width || b->height != in->height))
		free_backup(c);
	if (b->phys[0])
		return 0;
	if (in->width > U16_MAX || in->height > U16_MAX)
		return VGS_ERR_ILLEGAL;
	ret = CMPI_MmzMallocNocache(NULL, "vgs_backup", &b->phys[0], &c->backup_virt,
				    frame_size(PIXEL_FORMAT_YUV420, stride * in->height));
	if (ret) {
		b->phys[0] = 0;
		return ret;
	}
	b->phys[1] = b->phys[0] + stride * in->height;
	b->width = in->width;
	b->height = in->height;
	b->stride[0] = stride;
	b->pixel_format = PIXEL_FORMAT_YUV420;
	b->private_data = NEVER_BACKUP;
	b->offset_top = in->offset_top;
	b->offset_bottom = in->offset_bottom;
	b->offset_left = in->offset_left;
	b->offset_right = in->offset_right;
	return 0;
}

/* ---- one picture through a channel ---- */

static void release_queue(struct vgs_chn *c)
{
	struct vgs_node *n, *tmp;
	LIST_HEAD(list);

	mutex_lock(&c->lock);
	list_splice_init(&c->queue, &list);
	c->queued = 0;
	mutex_unlock(&c->lock);
	list_for_each_entry_safe(n, tmp, &list, list) {
		VB_UserSub(n->frame.pool, n->frame.phys[0], VB_UID_VGS);
		kfree(n);
	}
}

/* Who is bound to the paths; false if nobody */
static bool get_binding(struct vgs_send *s, bool *has_vou)
{
	struct mpp_bind_dest dest;
	bool any = false;
	int i, k;

	*has_vou = false;
	for (i = 0; i < VGS_PATH_CNT; i++) {
		struct mpp_chn src = { FY_ID_VGS, i, s->chn };

		if (SYS_GetBindbySrc(&src, &dest) || !dest.cnt)
			continue;
		s->path[i].bound = true;
		s->path[i].dest = dest.chn[0];
		any = true;
		for (k = 0; k < min(dest.cnt, BIND_MAX_DEST); k++)
			*has_vou |= dest.chn[k].mod == FY_ID_VOU;
	}
	return any;
}

static void update_stat(struct vgs_stat *st, u64 start)
{
	u64 now = SYS_GetTimeStamp();
	int i;

	st->time_now += now - start;
	if (now - st->since > STAT_PERIOD_US) {
		st->since = now;
		st->in_before = st->in_now;
		st->in_now = 0;
		st->time_before = st->time_now >> 2;
		st->time_now = 0;
		for (i = 0; i < VGS_PATH_CNT; i++) {
			st->path[i].sent_before = st->path[i].sent_now;
			st->path[i].sent_now = 0;
		}
	}

	mutex_lock(&totals_lock);
	if (now - totals_since > STAT_PERIOD_US) {
		totals_since = now;
		vppu_take_totals(&last_totals);
		last_totals.vgs >>= 2;
		last_totals.tde >>= 2;
		last_totals.hw_vgs >>= 2;
		last_totals.hw_tde >>= 2;
	}
	mutex_unlock(&totals_lock);
}

static int process_frame(struct vgs_send *s)
{
	u64 start = SYS_GetTimeStamp();
	int i, ret;

	if (s->cfg.backup) {
		ret = alloc_backup(s->c, s->in);
		if (ret) {
			vppu_err("chn %u: no memory for the backup frame\n", s->chn);
			return ret;
		}
	}
	ret = get_frames(s);
	if (!ret && can_bypass(s)) {
		ret = bypass_frame(s);
	} else {
		if (!ret)
			ret = scale_frame(s);
		if (!ret && s->cfg.backup) {
			mutex_lock(&s->c->lock);
			s->c->backup_valid = true;
			mutex_unlock(&s->c->lock);
		}
		for (i = 0; i < VGS_PATH_CNT; i++)
			give_wanted(s, i, !ret);
		if (!ret)
			ret = send_frames(s);
	}
	update_stat(&s->c->stat, start);
	return put_frames(s, ret);
}

static int send_locked(struct vgs_send *s)
{
	struct vgs_chn *c = s->c;
	bool has_vou, async;
	int i;

	mutex_lock(&c->lock);
	if (!c->created) {
		mutex_unlock(&c->lock);
		return VGS_ERR_NOT_READY;
	}
	c->stat.playback = s->playback;
	c->stat.in_w = s->in->width;
	c->stat.in_h = s->in->height;
	async = c->async;
	s->cfg = c->cfg;
	for (i = 0; i < VGS_PATH_CNT; i++) {
		s->path[i].want = c->wanted[i].waiters;
		s->out[i].pool = VB_INVALID;
	}
	mutex_unlock(&c->lock);

	if (!get_binding(s, &has_vou))
		has_vou = false;
	if (!has_vou && async)
		release_queue(c);
	for (i = 0; i < VGS_PATH_CNT; i++) {
		if (s->path[i].bound)
			return process_frame(s);
	}
	return 0;
}

static int send_frame(u32 chn, const struct video_frame_info *in, bool playback, u32 ms)
{
	struct vgs_send *s = kzalloc_obj(*s);
	int ret;

	if (!s)
		return VGS_ERR_NO_MEM;
	s->c = &chns[chn];
	s->chn = chn;
	s->in = in;
	s->playback = playback;
	s->ms = ms;
	mutex_lock(&s->c->send_lock);
	ret = send_locked(s);
	mutex_unlock(&s->c->send_lock);
	kfree(s);
	return ret;
}

/* ---- sending in the background ---- */

static int queue_frame(u32 chn, const struct video_frame_info *in)
{
	struct vgs_chn *c = &chns[chn];
	struct vgs_node *n, *old = NULL;
	int ret;

	n = kmalloc_obj(*n);
	if (!n)
		return VGS_ERR_NO_MEM;
	n->frame = *in;
	ret = VB_UserAdd(in->pool, in->phys[0], VB_UID_VGS);
	if (ret) {
		vppu_err("chn %u: pool %u has no block 0x%x\n", chn, in->pool, in->phys[0]);
		kfree(n);
		return ret;
	}
	mutex_lock(&c->lock);
	if (c->queued >= c->depth) {
		old = list_first_entry_or_null(&c->queue, struct vgs_node, list);
		if (old) {
			list_del(&old->list);
			c->queued--;
			c->stat.covered++;
		}
	}
	list_add_tail(&n->list, &c->queue);
	c->queued++;
	mutex_unlock(&c->lock);
	if (old) {
		VB_UserSub(old->frame.pool, old->frame.phys[0], VB_UID_VGS);
		kfree(old);
	}
	wake_up(&queue_wait);
	return 0;
}

static bool queues_empty(void)
{
	int i;

	for (i = 0; i < VGS_CHN_CNT; i++) {
		if (!list_empty_careful(&chns[i].queue))
			return false;
	}
	return true;
}

static void send_queued(u32 chn)
{
	struct vgs_chn *c = &chns[chn];
	struct vgs_node *n;
	bool playback;
	u32 ms;
	int ret;

	mutex_lock(&c->lock);
	n = list_first_entry_or_null(&c->queue, struct vgs_node, list);
	if (n) {
		list_del(&n->list);
		c->queued--;
		c->busy = true;
	}
	playback = c->async_playback;
	ms = c->async_ms;
	mutex_unlock(&c->lock);
	if (!n)
		return;

	ret = send_frame(chn, &n->frame, playback, ms);
	if (ret)
		vppu_err("chn %u: a queued picture was not sent, 0x%x\n", chn, ret);
	VB_UserSub(n->frame.pool, n->frame.phys[0], VB_UID_VGS);
	kfree(n);
	mutex_lock(&c->lock);
	c->busy = false;
	mutex_unlock(&c->lock);
	wake_up_all(&done_wait);
}

static int send_thread(void *data)
{
	int i;

	while (!kthread_should_stop()) {
		wait_event_interruptible(queue_wait, kthread_should_stop() || !queues_empty());
		for (i = 0; i < VGS_CHN_CNT && !kthread_should_stop(); i++)
			send_queued(i);
	}
	return 0;
}

/* Forget what waits; what the thread is sending gets a moment to end */
int vgs_release_buf_list(u32 chn)
{
	u32 i, first = chn, last = chn;

	if (chn >= VGS_CHN_CNT) {
		first = 0;
		last = VGS_CHN_CNT - 1;
	}
	for (i = first; i <= last; i++)
		release_queue(&chns[i]);
	for (i = first; i <= last; i++)
		wait_event_timeout(done_wait, !READ_ONCE(chns[i].busy), 2);
	return 0;
}

/* ---- calls ---- */

struct vgs_chn_mode {
	u32 chn;
	struct vgs_path_cfg cfg;
};

struct vgs_path_mode {
	u32 chn;
	u32 path;
	struct vgs_path_cfg cfg;
};

struct vgs_crop_arg {
	u32 chn;
	struct vgs_crop crop;
};

struct vgs_async_arg {
	u32 async;
	u32 chn;
	u32 depth;
};

struct vgs_query_arg {
	u32 chn;
	u32 total;
	u32 left;
	u32 sent;
	u32 fail;
};

struct vgs_send_arg {
	u32 chn;
	u32 playback;
	struct video_frame_info frame;
	u32 ms;
	u32 reserved;
};

static_assert(sizeof(struct vgs_send_arg) == 0xa0);

struct vgs_path_frame {
	u32 ms;
	u32 chn;
	u32 path;
	u32 reserved;
	struct video_frame_info frame;
};

static_assert(sizeof(struct vgs_path_frame) == 0xa0);

struct vgs_chn_frame {
	u32 chn;
	u32 reserved;
	struct video_frame_info frame;
};

static_assert(sizeof(struct vgs_chn_frame) == 0x98);

/* The size in the command is the SDK's, which copies 0x14 bytes of it */
struct vgs_query_cmd {
	struct vgs_query_arg q;
	u32 reserved[35];
};

static_assert(sizeof(struct vgs_query_cmd) == 0xa0);

#define VGS_IOC_SEND_FRAME	_IOW('J', 0x09, struct vgs_send_arg)
#define VGS_IOC_SET_CHN_MODE	_IOW('J', 0x0b, struct vgs_chn_mode)
#define VGS_IOC_GET_CHN_MODE	_IOWR('J', 0x0c, struct vgs_chn_mode)
#define VGS_IOC_CREATE_CHN	_IOWR('J', 0x0d, u32)
#define VGS_IOC_DESTROY_CHN	_IOWR('J', 0x0e, u32)
#define VGS_IOC_SET_CROP	_IOWR('J', 0x0f, struct vgs_crop_arg)
#define VGS_IOC_GET_CROP	_IOWR('J', 0x10, struct vgs_crop_arg)
#define VGS_IOC_QUERY		_IOWR('J', 0x11, struct vgs_query_cmd)
#define VGS_IOC_SET_PATH_MODE	_IOW('J', 0x13, struct vgs_path_mode)
#define VGS_IOC_GET_PATH_MODE	_IOWR('J', 0x14, struct vgs_path_mode)
#define VGS_IOC_GET_PATH_FRAME	_IOWR('J', 0x19, struct vgs_path_frame)
#define VGS_IOC_PUT_PATH_FRAME	_IOWR('J', 0x1a, struct vgs_path_frame)
#define VGS_IOC_SET_ASYNC	_IOWR('J', 0x1b, struct vgs_async_arg)
#define VGS_IOC_RELEASE_ASYNC	_IOWR('J', 0x1f, u32)
#define VGS_IOC_ENABLE_BACKUP	_IOWR('J', 0x21, u32)
#define VGS_IOC_DISABLE_BACKUP	_IOWR('J', 0x22, u32)
#define VGS_IOC_REFRESH		_IOWR('J', 0x23, u32)
#define VGS_IOC_GET_CHN_FRAME	_IOWR('J', 0x24, struct vgs_chn_frame)

union vgs_arg {
	u32 chn;
	struct vgs_chn_mode chn_mode;
	struct vgs_path_mode path_mode;
	struct vgs_crop_arg crop;
	struct vgs_async_arg async;
	struct vgs_query_arg query;
	struct vgs_send_arg send;
	struct vgs_path_frame path_frame;
	struct vgs_chn_frame chn_frame;
};

static void create_chn(struct vgs_chn *c)
{
	mutex_lock(&c->lock);
	memset(&c->stat, 0, sizeof(c->stat));
	c->depth = VGS_MAX_DEPTH;
	c->async = false;
	c->backup_valid = false;
	c->created = true;
	mutex_unlock(&c->lock);
}

static int destroy_chn(struct vgs_chn *c)
{
	struct vgs_held *held, *tmp;
	int i;

	mutex_lock(&c->lock);
	if (!c->created) {
		mutex_unlock(&c->lock);
		return VGS_ERR_NOT_READY;
	}
	c->created = false;
	mutex_unlock(&c->lock);
	release_queue(c);

	/* Wait for a picture in work */
	mutex_lock(&c->send_lock);
	mutex_lock(&c->lock);
	c->async = false;
	c->cfg.crop.en = 0;
	c->cfg.backup = false;
	free_backup(c);
	for (i = 0; i < VGS_PATH_CNT; i++) {
		if (c->wanted[i].got)
			drop_held(c->wanted[i].held);
		c->wanted[i].got = false;
	}
	list_for_each_entry_safe(held, tmp, &c->held, list) {
		list_del(&held->list);
		drop_held(held);
	}
	mutex_unlock(&c->lock);
	mutex_unlock(&c->send_lock);
	return 0;
}

static int set_crop(struct vgs_chn *c, const struct vgs_crop *crop)
{
	if (crop->en && (crop->rect.w < 4 || crop->rect.h < 4))
		return VGS_ERR_ILLEGAL;
	c->cfg.crop = *crop;
	c->cfg.crop.rect.x = ALIGN(crop->rect.x, 2);
	c->cfg.crop.rect.y = ALIGN(crop->rect.y, 2);
	c->cfg.crop.rect.w &= ~1;
	c->cfg.crop.rect.h &= ~1;
	return 0;
}

static int set_async(struct vgs_chn *c, const struct vgs_async_arg *a)
{
	if (a->async == 1 && (a->depth < 1 || a->depth > VGS_MAX_DEPTH)) {
		vppu_err("depth %u is not 1 to %u\n", a->depth, VGS_MAX_DEPTH);
		return VGS_ERR_ILLEGAL;
	}
	mutex_lock(&c->lock);
	c->async = a->async;
	c->depth = a->depth;
	mutex_unlock(&c->lock);
	return 0;
}

static void query_chn(struct vgs_chn *c, struct vgs_query_arg *q)
{
	const struct vgs_path_stat *st = &c->stat.path[0];

	q->total = st->req_ok + st->req_fail;
	q->sent = st->sent;
	q->fail = st->send_fail;
	q->left = q->total - q->sent - q->fail;
}

static int chn_send_frame(struct vgs_send_arg *a)
{
	struct vgs_chn *c = &chns[a->chn];
	bool async;

	mutex_lock(&c->lock);
	if (!c->created) {
		mutex_unlock(&c->lock);
		return VGS_ERR_NOT_READY;
	}
	c->stat.in_now++;
	async = c->async;
	if (async) {
		c->async_playback = a->playback;
		c->async_ms = a->ms;
	}
	mutex_unlock(&c->lock);
	return async ? queue_frame(a->chn, &a->frame) :
		       send_frame(a->chn, &a->frame, a->playback, a->ms);
}

static int get_path_frame(struct vgs_path_frame *a)
{
	struct vgs_chn *c = &chns[a->chn];
	struct vgs_wanted *w = &c->wanted[a->path];
	long left = msecs_to_jiffies(a->ms);
	int ret = VGS_ERR_NOT_READY;

	mutex_lock(&c->lock);
	if (!c->created) {
		mutex_unlock(&c->lock);
		return ret;
	}
	w->waiters++;
	while (!w->got && left > 0) {
		mutex_unlock(&c->lock);
		left = wait_event_interruptible_timeout(got_wait, READ_ONCE(w->got), left);
		mutex_lock(&c->lock);
	}
	w->waiters--;
	if (w->got) {
		a->frame = w->frame;
		list_add_tail(&w->held->list, &c->held);
		w->held = NULL;
		w->got = false;
		ret = 0;
	}
	mutex_unlock(&c->lock);
	return ret;
}

/* libmpi names no picture: then it is the one that the path gave first */
static struct vgs_held *find_held(struct vgs_chn *c, u32 path, u32 phys)
{
	struct vgs_held *held, *first = NULL;

	list_for_each_entry(held, &c->held, list) {
		if (held->path != path)
			continue;
		if (held->phys == phys)
			return held;
		first = first ?: held;
	}
	return first;
}

static int put_path_frame(const struct vgs_path_frame *a)
{
	struct vgs_chn *c = &chns[a->chn];
	struct vgs_held *held = NULL;
	int ret = VGS_ERR_NOT_READY;

	mutex_lock(&c->lock);
	if (c->created) {
		/* What VB says about a picture that it does not know */
		ret = FY_ERR(FY_ID_VB, 3);
		held = find_held(c, a->path, a->frame.phys[0]);
	}
	if (held)
		list_del(&held->list);
	mutex_unlock(&c->lock);
	if (!held)
		return ret;
	drop_held(held);
	return 0;
}

static int disable_backup(struct vgs_chn *c)
{
	int ret;

	mutex_lock(&c->send_lock);
	/* Without a frame yet, the error that vppu.ko returns */
	ret = c->backup.phys[0] ? free_backup(c) : CMPI_MmzFree(0, NULL);
	mutex_lock(&c->lock);
	c->cfg.backup = false;
	mutex_unlock(&c->lock);
	mutex_unlock(&c->send_lock);
	return ret;
}

static int get_backup(struct vgs_chn *c, struct video_frame_info *frame)
{
	int ret = 0;

	mutex_lock(&c->send_lock);
	mutex_lock(&c->lock);
	if (!c->backup_valid)
		ret = VGS_ERR_EMPTY;
	else if (!c->cfg.backup)
		ret = VGS_ERR_NOT_PERM;
	else if (!c->backup.phys[0])
		ret = VGS_ERR_EMPTY;
	else
		*frame = c->backup;
	mutex_unlock(&c->lock);
	mutex_unlock(&c->send_lock);
	return ret;
}

/* Show the last picture again */
static int refresh_chn(u32 chn)
{
	struct vgs_chn *c = &chns[chn];
	struct vgs_send *s;
	int ret;

	s = kzalloc_obj(*s);
	if (!s)
		return VGS_ERR_NO_MEM;
	s->c = c;
	s->chn = chn;
	s->in = &c->backup;
	s->playback = true;
	s->ms = 200;
	mutex_lock(&c->send_lock);
	mutex_lock(&c->lock);
	if (!c->backup_valid)
		ret = VGS_ERR_EMPTY;
	else if (!c->cfg.backup)
		ret = VGS_ERR_NOT_PERM;
	else
		ret = c->backup.phys[0] ? 0 : VGS_ERR_EMPTY;
	mutex_unlock(&c->lock);
	if (!ret)
		ret = send_locked(s);
	mutex_unlock(&c->send_lock);
	kfree(s);
	return ret;
}

/* The calls that need the channel, but nothing else */
static int chn_config(unsigned int cmd, union vgs_arg *a, struct vgs_chn *c)
{
	int ret = 0;

	mutex_lock(&c->lock);
	if (!c->created) {
		mutex_unlock(&c->lock);
		return VGS_ERR_NOT_READY;
	}
	switch (cmd) {
	case VGS_IOC_SET_CHN_MODE:
		c->cfg.path[0] = a->chn_mode.cfg;
		break;
	case VGS_IOC_GET_CHN_MODE:
		a->chn_mode.cfg = c->cfg.path[0];
		break;
	case VGS_IOC_SET_PATH_MODE:
		c->cfg.path[a->path_mode.path] = a->path_mode.cfg;
		break;
	case VGS_IOC_GET_PATH_MODE:
		a->path_mode.cfg = c->cfg.path[a->path_mode.path];
		break;
	case VGS_IOC_SET_CROP:
		ret = set_crop(c, &a->crop.crop);
		break;
	case VGS_IOC_GET_CROP:
		a->crop.crop = c->cfg.crop;
		break;
	}
	mutex_unlock(&c->lock);
	return ret;
}

static int vgs_call(unsigned int cmd, union vgs_arg *a)
{
	struct vgs_chn *c;
	u32 chn = a->chn;

	if (cmd == VGS_IOC_SET_ASYNC || cmd == VGS_IOC_GET_PATH_FRAME ||
	    cmd == VGS_IOC_PUT_PATH_FRAME)
		chn = a->async.chn;
	if (chn >= VGS_CHN_CNT) {
		vppu_err("there is no vgs channel %u\n", chn);
		return VGS_ERR_CHN_ID;
	}
	if (((cmd == VGS_IOC_SET_PATH_MODE || cmd == VGS_IOC_GET_PATH_MODE) &&
	     a->path_mode.path >= VGS_PATH_CNT) ||
	    ((cmd == VGS_IOC_GET_PATH_FRAME || cmd == VGS_IOC_PUT_PATH_FRAME) &&
	     a->path_frame.path >= VGS_PATH_CNT)) {
		vppu_err("a vgs channel has only %u paths\n", VGS_PATH_CNT);
		return VGS_ERR_CHN_ID;
	}
	c = &chns[chn];

	switch (cmd) {
	case VGS_IOC_CREATE_CHN:
		create_chn(c);
		return 0;
	case VGS_IOC_DESTROY_CHN:
		return destroy_chn(c);
	case VGS_IOC_SEND_FRAME:
		return chn_send_frame(&a->send);
	case VGS_IOC_GET_PATH_FRAME:
		return get_path_frame(&a->path_frame);
	case VGS_IOC_PUT_PATH_FRAME:
		return put_path_frame(&a->path_frame);
	case VGS_IOC_SET_ASYNC:
		return set_async(c, &a->async);
	case VGS_IOC_RELEASE_ASYNC:
		return vgs_release_buf_list(chn);
	case VGS_IOC_ENABLE_BACKUP:
		mutex_lock(&c->lock);
		c->cfg.backup = true;
		mutex_unlock(&c->lock);
		return 0;
	case VGS_IOC_DISABLE_BACKUP:
		return disable_backup(c);
	case VGS_IOC_REFRESH:
		return refresh_chn(chn);
	case VGS_IOC_GET_CHN_FRAME:
		return get_backup(c, &a->chn_frame.frame);
	case VGS_IOC_QUERY:
		query_chn(c, &a->query);
		return 0;
	}
	return chn_config(cmd, a, c);
}

long vgs_ioctl(struct file *file, unsigned int cmd, void __user *arg)
{
	size_t size = cmd == VGS_IOC_QUERY ? sizeof(struct vgs_query_arg) : _IOC_SIZE(cmd);
	union vgs_arg *a;
	bool copy_back = false;
	int ret;

	switch (cmd) {
	case VGS_IOC_GET_CHN_MODE:
	case VGS_IOC_GET_CROP:
	case VGS_IOC_QUERY:
	case VGS_IOC_GET_PATH_MODE:
	case VGS_IOC_GET_PATH_FRAME:
	case VGS_IOC_GET_CHN_FRAME:
		copy_back = true;
		break;
	case VGS_IOC_SEND_FRAME:
	case VGS_IOC_SET_CHN_MODE:
	case VGS_IOC_CREATE_CHN:
	case VGS_IOC_DESTROY_CHN:
	case VGS_IOC_SET_CROP:
	case VGS_IOC_SET_PATH_MODE:
	case VGS_IOC_PUT_PATH_FRAME:
	case VGS_IOC_SET_ASYNC:
	case VGS_IOC_RELEASE_ASYNC:
	case VGS_IOC_ENABLE_BACKUP:
	case VGS_IOC_DISABLE_BACKUP:
	case VGS_IOC_REFRESH:
		break;
	default:
		return -ENOIOCTLCMD;
	}
	if (!arg)
		return VGS_ERR_NULL_PTR;
	a = kzalloc_obj(*a);
	if (!a)
		return VGS_ERR_NO_MEM;
	if (copy_from_user(a, arg, size))
		ret = VGS_ERR_ILLEGAL;
	else
		ret = vgs_call(cmd, a);
	if (!ret && copy_back && copy_to_user(arg, a, size))
		ret = VGS_ERR_ILLEGAL;
	kfree(a);
	return ret;
}

/* ---- /proc/umap/vppu ---- */

static u32 tenths(u32 per_4s)
{
	return (per_4s * 10 - (per_4s >> 2) * 40) >> 2;
}

static void show_path(struct seq_file *m, u32 chn, int i)
{
	const struct vgs_chn *c = &chns[chn];
	const struct vgs_stat *s = &c->stat;
	const struct vgs_path_stat *p = &s->path[i];

	seq_printf(m, "%8u%8u%8u%9u%8u%8u %04ux%04u  %04ux%04u  %04ux%04u  %04ux%04u",
		   chn, i, p->req_ok, p->free_ok, p->req_fail, p->free_fail, s->in_w, s->in_h,
		   s->crop_w, s->crop_h, p->real_w, p->real_h, p->need_w, p->need_h);
	seq_printf(m, "%11s%10s%8d%6d.%d%7d.%d%11lld%5d[%d]%8d%10d\n",
		   s->playback ? "playback" : "preview", p->user ? "user" : "auto", p->sent,
		   s->in_before >> 2, tenths(s->in_before),
		   p->sent_before >> 2, tenths(p->sent_before), s->time_before,
		   c->async, c->queued, s->covered, 0);
}

void vgs_show(struct seq_file *m)
{
	struct mpp_bind_dest dest;
	int i, k;

	seq_puts(m, "-----VGS CHN STATUS----------------------------------------------------------------------\n");
	seq_puts(m, "   ChnNo   PthNo   ReqOK   FreeOK   FailR   FailF    InSize   CropSize   RealSize   NeedSize");
	seq_puts(m, "   PlayMode   BufMode   SendN   InFps   OutFps   SendCost   Async   Cover   RunLine\n");
	for (i = 0; i < VGS_CHN_CNT; i++) {
		if (!READ_ONCE(chns[i].created))
			continue;
		for (k = 0; k < VGS_PATH_CNT; k++) {
			struct mpp_chn src = { FY_ID_VGS, k, i };

			if (!k || (!SYS_GetBindbySrc(&src, &dest) && dest.cnt))
				show_path(m, i, k);
		}
	}
	seq_puts(m, "\n-----VPPU COST TIME----------------------------------------------------------------------\n");
	seq_puts(m, "   VgsCostTime   TdeCostTime   HwVgsCostTime   HwTdeCostTime\n");
	mutex_lock(&totals_lock);
	seq_printf(m, "%14lld%14lld%16lld%16lld\n\n", last_totals.vgs, last_totals.tde,
		   last_totals.hw_vgs, last_totals.hw_tde);
	mutex_unlock(&totals_lock);
}

/* ---- start and stop ---- */

const struct vgs_export_funcs vgs_funcs = {
	.begin_job = vppu_begin_job,
	.add_scale = vgs_add_scale,
	.add_fill = vgs_add_fill,
	.add_combine = vgs_add_combine,
	.end_job = vgs_end_job,
	.add_combine_reverse = vgs_add_combine_reverse,
	.cancel_job = vppu_cancel_job,
	.release_buf_list = vgs_release_buf_list,
};

/* What the picture sent by a path is, for sys to tell the next module */
static void vgs_get_format(u32 dev, u32 chn, u32 *type, void *format)
{
	u32 *f = format;

	if (dev >= VGS_PATH_CNT || chn >= VGS_CHN_CNT)
		return;
	*type = MPP_DATA_VPSS_FRAME;
	f[0] = chns[chn].cfg.path[dev].w;
	f[1] = chns[chn].cfg.path[dev].h;
	f[3] = PIXEL_FORMAT_YUV420;
	f[4] = 0;
	f[5] = 0;
}

static const struct bind_sender_info vgs_sender = {
	.mod = FY_ID_VGS,
	.max_dev = VGS_PATH_CNT,
	.max_chn = VGS_CHN_CNT,
	.get_format = vgs_get_format,
};

int vgs_init(bool bypass)
{
	int i, ret;

	vgs_bypass = bypass;
	for (i = 0; i < VGS_CHN_CNT; i++) {
		struct vgs_chn *c = &chns[i];

		mutex_init(&c->send_lock);
		mutex_init(&c->lock);
		INIT_LIST_HEAD(&c->held);
		INIT_LIST_HEAD(&c->queue);
	}
	ret = SYS_BIND_RegisterSender(&vgs_sender);
	if (ret) {
		pr_err("vppu: sys does not take vgs as a sender, 0x%x\n", ret);
		return -EBUSY;
	}
	send_task = kthread_run(send_thread, NULL, "vppu_send");
	if (IS_ERR(send_task)) {
		SYS_BIND_UnRegisterSender(FY_ID_VGS);
		return PTR_ERR(send_task);
	}
	sched_set_fifo(send_task);
	return 0;
}

void vgs_exit(void)
{
	int i;

	kthread_stop(send_task);
	for (i = 0; i < VGS_CHN_CNT; i++) {
		destroy_chn(&chns[i]);
		/* Both work without a channel */
		release_queue(&chns[i]);
		free_backup(&chns[i]);
	}
	SYS_BIND_UnRegisterSender(FY_ID_VGS);
}
