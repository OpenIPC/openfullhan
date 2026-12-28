/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The MPP side of the VPU: the SDK's VPSS groups and channels. A group gets
 * pictures from user space or from the module that is bound to it, and each of
 * its enabled channels makes a copy of its own size and format.
 */
#ifndef __VPU_H__
#define __VPU_H__

#include <linux/kref.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/wait.h>

#include "fybase.h"
#include "sys.h"
#include "video_frame.h"
#include "vpu_err.h"
#include "vpu_hw.h"

#define VPU_GRPS		256
#define VPU_GLOBALS		5
#define VPU_MAX_DEPTH		3
#define VPU_UID			12	/* this module's references to buffers */

/* PIXEL_FORMAT_E and COMPRESS_MODE_E, those that video_frame.h does not have */
#define PIXEL_FORMAT_RGB	0x09
#define PIXEL_FORMAT_YUV_SEMIPLANAR_422	0x16
#define COMPRESS_MODE_1D_128	5
#define COMPRESS_MODE_1D_160	6
#define COMPRESS_MODE_1D_192	7
#define COMPRESS_MODE_SLICE	9
#define VIDEO_FIELD_INTERLACED	3
#define VIDEO_FIELD_FRAME	4

/* ---- what the ioctls carry, as libmpi packs it ---- */

struct vpu_grp_attr {
	u32 max_w, max_h;
	u32 pixel_format;
	u32 die_mode;
	u32 nr, apc, purple, gamma, chroma, lc, hist, ie;
};

enum { VPU_MODE_AUTO, VPU_MODE_USER };

struct vpu_chn_mode {
	u32 mode;
	u32 w, h;
	u32 pixel_format, compress, rate;
	u32 use_global, global;
	u32 x, y;
	s32 src_rate, dst_rate;
	union {
		struct {		/* channel 0 */
			u32 mean, mean_ratio, bgm, cpy;
		};
		struct {		/* channel 2 */
			u32 rgb, rgb_mode;
			u32 rgb_cfg[15];
		};
	};
};

static_assert(sizeof(struct vpu_chn_mode) == 0x74);

struct vpu_ai_mode {
	u32 w, h, real_h;
	u32 cnt;
	struct vpu_rect rect[12];
};

static_assert(sizeof(struct vpu_ai_mode) == 0xd0);

struct vpu_pic {
	s32 ms;
	u32 pool;
	u32 w, h;
	u32 phys, virt;
	u64 pts;
	u32 time_ref;
};

static_assert(sizeof(struct vpu_pic) == 0x28);

struct vpu_frame_wait {
	struct video_frame_info frame;
	s32 ms;
	u32 pad;
};

static_assert(sizeof(struct vpu_frame_wait) == 0x98);

struct vpu_palette {
	u32 idx, half;
	u32 color[128];
};

struct vpu_filter {
	u32 vertical, level;
};

struct vpu_hist {
	s32 ms;
	u32 bin[66];
};

struct vpu_global_cfg {
	u32 idx, en;
	u32 pixel_format;
	u32 rate;
	u32 w, h;
};

struct vpu_mod_param {
	u32 vb_source;
	u32 max_w, max_h;
	u32 cnt[3];		/* blocks for the pictures of enum vpu_pic_type */
};

/* ---- buffers ---- */

enum vpu_pic_type { VPU_PIC_BGM, VPU_PIC_CPY, VPU_PIC_MEAN, VPU_PIC_CNT };

struct vpu_mem {
	u32 phys;
	void *virt;
	u32 size;
};

struct vpu_global {
	struct vpu_global_cfg cfg;	/* as last given */
	bool on;
	u32 pixel_format, w, h;		/* of the buffer */
	u32 pool, phys, chroma;
};

/* ---- groups ---- */

/* The time between events: about the mean of the last ten */
struct vpu_rate {
	u64 last;
	u32 mean, cnt;
};

struct vpu_list {
	struct video_frame_info frame[VPU_MAX_DEPTH];
	u32 cnt;
};

struct vpu_chn {
	struct vpu_crop attr;
	struct vpu_chn_mode mode;
	bool enabled;
	u32 depth;
	struct mpp_bind_dest bind;	/* under vpu_lock */
	struct vpu_list saved;		/* for user space; under vpu_lock */
	u32 frame_acc;

	/* What the registers are set to */
	struct vpu_out_cfg out;
	u32 w, h;
	bool dirty;
	bool valid;
	bool overlay_dirty;
	u8 level[2];
	struct vpu_mask mask;
	struct vpu_logo logo[VPU_RECTS];

	/* The picture in work */
	bool busy;
	bool from_vou;
	u32 vou_dev, vou_chn;
	struct video_frame_info frame;
	u32 addr[3];

	struct vpu_rate rate;
	u32 got, put, sub_err;
};

struct vpu_grp_stat {
	u64 first, received, last_mean;
	u32 lost, not_needed;
	u32 wait_us, config_us;
	u32 hw_us, hw_sum, hw_avg;
	u32 send_us, all_max, all_sum, all_avg;
	u32 frames, mean_cnt;
	u32 submits, kicks, starts, ends, bad_status;
	u32 got, put;
};

struct vpu_grp {
	struct kref kref;
	u32 id;

	/*
	 * Taken by the ioctls that change the group, before vpu_mutex, and held
	 * while they wait for the picture in work.
	 */
	struct mutex lock;
	wait_queue_head_t wait;

	/* Under vpu_lock */
	bool started, dying;
	u32 hold;			/* do not start a picture */
	bool running;
	bool has_frame;
	struct video_frame_info frame;	/* the next one */
	u64 arrival;			/* its number, over all groups */
	u32 seq, done_seq;		/* received and finished */
	struct vpu_rate rate;

	/* Under vpu_mutex */
	struct vpu_grp_attr attr;
	s32 rate_src, rate_dst;		/* kept for user space only */
	struct vpu_regs regs;
	struct vpu_in_cfg in;
	bool in_dirty;
	u32 in_w;			/* before the noise reduction's cut */
	struct vpu_chn chn[VPU_CHNS];
	struct vpu_ai_mode ai;
	u32 ai_next;			/* which of its rectangles */

	bool ai_pass;			/* the second run, for the small pictures */
	struct video_frame_info cur;
	u32 cur_seq;
	struct vpu_pic pic[VPU_PIC_CNT];	/* being made; phys 0 if not */
	struct vpu_pic kept[VPU_PIC_CNT];	/* for user space */
	u32 wanted[VPU_PIC_CNT];
	struct video_frame_info kept_in;
	u32 wanted_in;
	bool field_kept;		/* the last picture's second field */
	struct video_frame_info field;
	u32 fields;

	struct vpu_mem hist_mem, diff_mem;
	struct vpu_mem nr_ref[VPU_BLKS];
	u32 nr_idx[VPU_BLKS];
	bool nr_on;
	struct vpu_hist hist;

	struct vpu_grp_stat st;
};

extern struct mutex vpu_mutex;
extern spinlock_t vpu_lock;

/* vpu_grp.c */
struct vpu_grp *vpu_grp_get(u32 id);
struct vpu_grp *vpu_grp_find(u32 id);	/* under vpu_lock */
void vpu_grp_put(struct vpu_grp *g);
int vpu_grp_create(u32 id, const struct vpu_grp_attr *attr);
int vpu_grp_destroy(u32 id);
void vpu_grp_destroy_all(void);
int vpu_grp_config_input(struct vpu_grp *g);
int vpu_grp_set_attr(struct vpu_grp *g, const struct vpu_grp_attr *attr);
int vpu_grp_start(struct vpu_grp *g);
int vpu_grp_stop(struct vpu_grp *g);
int vpu_chn_set_attr(struct vpu_grp *g, u32 c, const struct vpu_crop *attr);
int vpu_chn_check_mode(u32 c, const struct vpu_chn_mode *m);
int vpu_chn_set_mode(struct vpu_grp *g, u32 c, struct vpu_chn_mode *m);
int vpu_chn_enable(struct vpu_grp *g, u32 c);
int vpu_chn_disable(struct vpu_grp *g, u32 c);
int vpu_chn_set_depth(struct vpu_grp *g, u32 c, u32 depth);
int vpu_chn_set_mask(struct vpu_grp *g, u32 c, const struct vpu_mask *m);
int vpu_chn_set_logo(struct vpu_grp *g, u32 c, const struct vpu_logo *l);
int vpu_grp_set_palette(struct vpu_grp *g, u32 c, const struct vpu_palette *p);
int vpu_chn_set_filter(struct vpu_grp *g, u32 c, const struct vpu_filter *f);
int vpu_global_set(const struct vpu_global_cfg *c);
void vpu_global_get(struct vpu_global_cfg *c);
void vpu_list_clear(struct vpu_chn *ch);
void vpu_grp_drop_frame(struct vpu_grp *g);

/* vpu_job.c */
int vpu_job_init(void);
void vpu_job_exit(void);
void vpu_job_wake(void);
int vpu_job_receive(u32 id, const struct video_frame_info *f, u32 *seq);
int vpu_job_check(struct vpu_grp *g, const struct video_frame_info *f);
void vpu_rate_add(struct vpu_rate *r);
u32 vpu_job_queued(void);
bool vpu_job_active(void);
void vpu_job_stop(bool stop);

/* vpu_mem.c */
extern struct vpu_global vpu_global[VPU_GLOBALS];
void vpu_mem_init(void);
void vpu_mem_exit(void);
int vpu_mem_open(void);
int vpu_mem_set_param(const struct vpu_mod_param *p);
void vpu_mem_get_param(struct vpu_mod_param *p);
int vpu_mem_alloc(struct vpu_mem *m, u32 grp, const char *name, u32 size);
void vpu_mem_free(struct vpu_mem *m);
u32 vpu_mem_room(u32 phys);
int vpu_pic_get(enum vpu_pic_type t, struct vpu_pic *p, u32 size);
u32 vpu_mem_cmean(u32 size);
u32 vpu_mem_noise(void);
void vpu_mem_lines(u32 grp, bool odd, u32 line[2]);
int vpu_nr_get(struct vpu_grp *g);
void vpu_nr_put(struct vpu_grp *g);
void vpu_nr_new(const struct vpu_grp *g, u32 phys[VPU_BLKS]);
void vpu_nr_swap(struct vpu_grp *g);

int vpu_frame_ref(const struct video_frame_info *f, u32 uid);
int vpu_frame_unref(const struct video_frame_info *f, u32 uid);
int vpu_pic_ref(const struct vpu_pic *p, u32 uid);
int vpu_pic_unref(const struct vpu_pic *p, u32 uid);

/* vpu_debug.c */
int vpu_debug_init(void);
void vpu_debug_exit(void);

#endif
