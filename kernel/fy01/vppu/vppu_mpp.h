/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The MPP's side of the picture scaler: the vgs (video) and tde (graphics)
 * modules. Molchip's published source has only the hardware layer below them;
 * this is new code with the interface of the vppu.ko in the SDK, for libmpi
 * and for the other MPP modules.
 */
#ifndef __VPPU_MPP_H__
#define __VPPU_MPP_H__

#include <linux/fs.h>
#include <linux/seq_file.h>

#include "fybase.h"
#include "sys.h"
#include "video_frame.h"
#include "vppu_interface.h"

/* fybase and the log know the driver itself as 66 */
#define FY_ID_VPPU		66
#define FY_ID_TDE		42
#define FY_ID_VGS		45
#define VB_UID_VGS		25

#define TDE_ERR(code)		FY_ERR(FY_ID_TDE, code)
#define TDE_ERR_NULL_PTR	TDE_ERR(2)
#define TDE_ERR_NO_MEM		TDE_ERR(3)
#define TDE_ERR_ILLEGAL		TDE_ERR(5)
#define TDE_ERR_CLIP_AREA	TDE_ERR(8)
#define TDE_ERR_TIMEOUT		TDE_ERR(9)
#define TDE_ERR_UNSUPPORTED	TDE_ERR(10)

#define VGS_ERR(code)		FY_ERR(FY_ID_VGS, code)
#define VGS_ERR_CHN_ID		VGS_ERR(2)
#define VGS_ERR_ILLEGAL		VGS_ERR(3)
#define VGS_ERR_NULL_PTR	VGS_ERR(6)
#define VGS_ERR_NO_VOU		VGS_ERR(8)
#define VGS_ERR_NOT_PERM	VGS_ERR(9)
#define VGS_ERR_NO_MEM		VGS_ERR(13)
#define VGS_ERR_EMPTY		VGS_ERR(14)
#define VGS_ERR_NO_BUF		VGS_ERR(15)
#define VGS_ERR_NOT_READY	VGS_ERR(16)

/* PIXEL_FORMAT_E, the ones that the scaler takes */
#define PIXEL_FORMAT_YUV420	PIXEL_FORMAT_YUV_SEMIPLANAR_420
#define PIXEL_FORMAT_YUV422	0x16

#define vppu_err(fmt, ...)	FY_LOG(FY_LOG_ERR, FY_ID_VPPU, fmt, ##__VA_ARGS__)
#define vppu_warn(fmt, ...)	FY_LOG(FY_LOG_WARN, FY_ID_VPPU, fmt, ##__VA_ARGS__)

struct vppu_rect {
	u32 x;
	u32 y;
	u32 w;
	u32 h;
};

/* The SDK's TDE2_COLOR_FMT_E, the ones that the scaler takes */
enum tde_format {
	TDE_ARGB4444 = 0x08,
	TDE_ARGB1555 = 0x0c,
	TDE_ARGB8888 = 0x14,
	TDE_RGBA8888 = 0x16,
	TDE_BGRA8888 = 0x17,
};

/* The SDK's TDE2_SURFACE_S */
struct tde_surface {
	u32 phys;
	u32 format;
	u32 height;
	u32 width;
	u32 stride;		/* in bytes */
	u32 reserved0[2];
	u32 alpha_max_is_255;
	u32 reserved1;
	u8 alpha0;
	u8 alpha1;
	u8 reserved2[2];
	u32 phys2;
	u32 reserved3;
};

static_assert(sizeof(struct tde_surface) == 0x30);

/* What of the SDK's TDE2_OPT_S is used */
struct tde_options {
	u32 reserved0[12];
	u32 clip_mode;		/* 0 none, 1 inside, 2 outside */
	struct vppu_rect clip;
	u32 deflicker;
	u32 reserved1;
	u32 resize;
	u32 reserved2;
	u32 mirror;
	u32 reserved3;
	u32 global_alpha;	/* 0 to 128, in the low byte */
	u32 reserved4[2];
	u32 global_alpha_en;
	u32 pixel_alpha_en;
	u32 back_premult;
	u32 fore_premult;
	u32 reserved5[9];
};

static_assert(sizeof(struct tde_options) == 0x9c);

struct tde_blit {
	u32 job;
	struct tde_surface back;
	struct vppu_rect back_rect;
	struct tde_surface fore;
	struct vppu_rect fore_rect;
	struct tde_surface dst;
	struct vppu_rect dst_rect;
	struct tde_options opt;
	u32 missing;		/* which of the pointers were NULL */
};

static_assert(sizeof(struct tde_blit) == 0x164);

struct vgs_color_rect {
	struct vppu_rect rect;
	u32 color;
};

/* tables that CMPI_GetModuleFuncById() gives to other modules */
struct tde_export_funcs {
	int (*begin_job)(u32 *job);
	int (*compress)(u32 job, const struct tde_surface *src, const struct tde_surface *dst);
	int (*end_job)(const u32 *arg);	/* { job, sync, block, timeout } */
	int (*cancel_job)(u32 job);
	int (*reverse)(u32 job, const struct tde_surface *src, const struct tde_surface *dst);
};

struct vgs_export_funcs {
	int (*begin_job)(u32 *job);
	int (*add_scale)(u32 job, const struct video_frame_info frames[2]);
	int (*add_fill)(u32 job, const struct video_frame_info *frame,
			const struct vgs_color_rect *fill);
	int (*add_combine)(u32 job, const struct video_frame_info *src,
			   const struct vppu_rect *src_rect,
			   const struct video_frame_info *dst,
			   const struct vppu_rect *dst_rect);
	int (*end_job)(u32 job);
	int (*add_combine_reverse)(u32 job, const struct video_frame_info *src,
				   const struct vppu_rect *src_rect,
				   const struct video_frame_info *dst,
				   const struct vppu_rect *dst_rect);
	int (*cancel_job)(u32 job);
	int (*release_buf_list)(u32 chn);
};

/* vppu_buf.c: the memory for pictures between two steps of a job */
enum vppu_buf_id { BUF_TDE, BUF_VGS, BUF_CNT };

int vppu_buf_init(u32 tde_size, u32 vgs_size);
void vppu_buf_exit(void);
void vppu_buf_info(enum vppu_buf_id id, u32 *phys, u32 *size);
/*
 * Room for a job until it ends, or 0. With reuse the job gets the same place
 * again, for pictures that only the next command reads.
 */
u32 vppu_buf_get(enum vppu_buf_id id, u32 job, u32 size, bool reuse);
void vppu_buf_free(u32 job);

/* vppu_hal.c: jobs, and what the vgs and the tde commands have in common */
struct vppu_job_info {
	u32 current_job;
	u32 type;		/* 0 tde, 1 vgs */
	u32 id;
	u16 vdma_cnt;
	u16 vppu_cnt;
	u16 op_cnt;
	struct {
		u16 src_w, src_h, dst_w, dst_h;
	} op[2];
	u64 time;		/* us */
	u64 hw_time;
};

struct vppu_totals {
	u64 vgs, tde, hw_vgs, hw_tde;
};

struct vppu_job_state_cnt {
	u32 success, fail, cancel;
};

#define JOB_INFO_CNT		32

int vppu_begin_job(u32 *job);
int vppu_end_job(u32 job, bool is_tde);
int vppu_cancel_job(u32 job);
/* Free what a call left behind that did not get as far as adding a command */
void vppu_end_call(u32 job, const void *owner);

enum vppu_op { OP_VPPU, OP_VDMA };
void vppu_count_op(u32 job, enum vppu_op op, bool is_tde, u32 src_w, u32 src_h,
		   u32 dst_w, u32 dst_h);
int vppu_map_err(int err, bool is_tde);

/* The filter for a resize; false if the driver's table is to be used */
bool vppu_get_coef(vppu_scaling_coef_t *coef, u32 src_w, u32 src_h, u32 dst_w, u32 dst_h);

int tde_check_format(u32 format, u8 *hw_format);
int vppu_set_osd(vppu_argb_layer_t *layer, const struct tde_surface *s,
		 const struct vppu_rect *src, const struct vppu_rect *dst);
int vppu_set_wout_rgb(vppu_wout_info_t *out, const struct tde_surface *s,
		      const struct vppu_rect *rect, const struct tde_options *opt);

void vppu_get_job_info(struct vppu_job_info info[JOB_INFO_CNT], struct vppu_job_info *slowest,
		       struct vppu_job_state_cnt *cnt);
/* Read the totals and set them to 0 */
void vppu_take_totals(struct vppu_totals *t);

void vppu_hal_init(void);

extern u8 vppu_alpha_threshold;
extern u32 vppu_alpha_threshold_state;
extern s8 vppu_brightness;
extern u16 vppu_glb_alpha;
extern u8 vppu_fbc_background[3];

/* scaler_coef.c */
void scaler_coef_init(void);
int scaler_coef(vppu_scaling_coef_t *coef, u32 in_w, u32 in_h, u32 out_w,
		u32 out_h, u32 level);

/* tde.c */
extern const struct tde_export_funcs tde_funcs;
long tde_ioctl(struct file *file, unsigned int cmd, void __user *arg);

/* vgs_task.c: the commands of a vgs job */
#define VGS_MAX_LINES		10

struct vgs_scale_arg {
	u32 job;
	u32 reserved;
	struct video_frame_info frames[2];	/* in, out; a u64 inside: at 8 */
	u64 reserved2[3];
};

static_assert(sizeof(struct vgs_scale_arg) == 0x140);

struct vgs_line {
	u32 x0, y0, x1, y1;
	u32 thick;
	u32 color;
};

struct vgs_line_arg {
	u32 job;
	u32 reserved[37];
	struct video_frame_info frame;
	u32 reserved2[6];
	struct vgs_line lines[VGS_MAX_LINES];
	u32 cnt;
	u32 reserved3;
};

static_assert(sizeof(struct vgs_line_arg) == 0x238);

/* The SDK's VIDEO_FRAME_S: the picture without its pool */
struct vgs_frame {
	u8 data[offsetof(struct video_frame_info, pool)];
} __aligned(8);

struct vgs_combine_arg {
	u32 job;
	u32 reserved;
	struct vgs_frame src;
	struct vppu_rect src_rect;
	struct vgs_frame dst;
	struct vppu_rect dst_rect;
};

static_assert(sizeof(struct vgs_combine_arg) == 0x138);

struct vgs_convert_arg {
	u32 job;
	u32 to_rgb;
	struct vgs_frame frame;
	struct tde_surface surface;
};

static_assert(sizeof(struct vgs_convert_arg) == 0xc0);

struct vgs_change_arg {
	u32 job;
	u32 reserved;
	struct vgs_frame src;
	struct vgs_frame dst;
	struct tde_surface src_rgb;
	struct tde_surface dst_rgb;
	u32 type;
	u32 reserved2;
};

static_assert(sizeof(struct vgs_change_arg) == 0x180);

static inline u32 frame_net_w(const struct video_frame_info *f)
{
	return f->width - f->offset_left - f->offset_right;
}

static inline u32 frame_net_h(const struct video_frame_info *f)
{
	return f->height - f->offset_top - f->offset_bottom;
}

/* Bytes of a 4:2:0 or 4:2:2 picture, or 0 */
static inline u32 frame_size(u32 format, u32 luma)
{
	switch (format) {
	case PIXEL_FORMAT_YUV420:
		return luma * 3 / 2;
	case PIXEL_FORMAT_YUV422:
		return luma * 2;
	}
	return 0;
}

int vgs_end_job(u32 job);
int vgs_add_scale(u32 job, const struct video_frame_info frames[2]);
int vgs_add_chn_scale(u32 job, const struct video_frame_info *in,
		      const struct video_frame_info *out);
int vgs_add_improved_scale(u32 job, const struct video_frame_info *in,
			   const struct video_frame_info *out);
/* out[1] and out[2] are left out if their pool is VB_INVALID */
int vgs_add_multi_path(u32 job, const struct video_frame_info *in,
		       const struct video_frame_info out[3]);
int vgs_add_fill(u32 job, const struct video_frame_info *frame,
		 const struct vgs_color_rect *fill);
int vgs_add_combine(u32 job, const struct video_frame_info *src, const struct vppu_rect *src_rect,
		    const struct video_frame_info *dst, const struct vppu_rect *dst_rect);
int vgs_add_combine_reverse(u32 job, const struct video_frame_info *src,
			    const struct vppu_rect *src_rect,
			    const struct video_frame_info *dst,
			    const struct vppu_rect *dst_rect);
long vgs_task_ioctl(struct file *file, unsigned int cmd, void __user *arg);

/* vgs.c: the channels */
extern const struct vgs_export_funcs vgs_funcs;
int vgs_init(bool bypass);
void vgs_exit(void);
long vgs_ioctl(struct file *file, unsigned int cmd, void __user *arg);
int vgs_release_buf_list(u32 chn);
void vgs_show(struct seq_file *m);

/* vppu_job.c: commands that wait or run, and jobs */
struct vppu_job_load {
	u32 vppu, g2d, vdma, jobs;
};

void vppu_job_get_load(struct vppu_job_load *load);

/* vppu_check.c: is all that a command reads and writes in media memory */
bool vppu_ch0_room_ok(const vppu_cmd_t *cmd);
bool vppu_ch1_room_ok(const g2d_cmd_t *cmd);
bool vppu_vdma_room_ok(const vdma_cmd_t *cmd);

#endif
