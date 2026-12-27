/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The MPP side of FY01's video input: /dev/vi for the SDK's libmpi, channels
 * and their picture buffers, and the pictures' way to the other MPP modules.
 *
 * Molchip's source has only the driver of the hardware ("LLD": viu_cmd() and
 * what is behind it). This is new code with the interface of viu.ko's rest.
 *
 * Every physical channel has two outputs, the master's (full size) and the
 * slave's ("minor", smaller): struct viu_chn is one output of one channel.
 *
 * Locks, in the order they are taken:
 *   viu_mutex	 configuration; held around every viu_cmd() except the enqueuing
 *   chn->lock	 what the LLD's callback, in its tasklets, shares with the rest
 *   the user queue's lock, the user pictures' lock
 */
#ifndef __VIU_MPP_H__
#define __VIU_MPP_H__

#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/wait.h>

#include "fybase.h"
#include "sys.h"
#include "video_frame.h"
#include "viu_lld_interface.h"

#define VIU_ERR(code)		FY_ERR(FY_ID_VIU, VIU_ERR_##code)
#define VIU_ERR_INVALID_DEVID	0x01
#define VIU_ERR_INVALID_CHNID	0x02
#define VIU_ERR_INVALID_PARA	0x03
#define VIU_ERR_NOTCONFIG	0x07
#define VIU_ERR_NOT_SUPPORT	0x08
#define VIU_ERR_NOT_PERM	0x09
#define VIU_ERR_NOMEM		0x0c
#define VIU_ERR_BUF_EMPTY	0x0e
#define VIU_ERR_SYS_NOTREADY	0x10
#define VIU_ERR_BUSY		0x12
#define VIU_ERR_NOTENABLE	0x40
#define VIU_ERR_NOTDISABLE	0x41
#define VIU_ERR_NOTBIND		0x47
#define VIU_ERR_BINDED		0x48

#define viu_log(level, fmt, ...) \
	FY_LOG(FY_LOG_##level, FY_ID_VIU, "[%s:%d]: " fmt "\n", __func__, __LINE__, ##__VA_ARGS__)

#define VIU_MAX_DEV		MAX_PORT_NUM
#define VIU_MAX_WAY		PORT_MAX_MUX_NUM
#define VIU_MAX_CHN		VIU_CHN_MAX
#define VIU_SLAVE_CHN		16	/* the slaves' channel numbers in the MPP */
#define VIU_SLOTS		3
#define VIU_MAX_DEPTH		8
#define VIU_VB_UID		0	/* viu's user ID of a buffer */

/* PIXEL_FORMAT_E; the other formats are in video_frame.h */
#define PIXEL_FORMAT_YUV_SEMIPLANAR_422	0x16

/* ---- the SDK's structures (fy_comm_vi.h) ---- */

enum viu_intf { VIU_BT656, VIU_BT601, VIU_DC, VIU_BT1120_STANDARD, VIU_BT1120_INTERLEAVED };

struct viu_dev_attr {
	u32 intf;		/* enum viu_intf */
	u32 mux;		/* 0: one channel, 1: two, 2: four */
	u32 comp_mask[2];
	u32 clk_edge;		/* 0: up, 1: down, 2: both */
	s32 ad_chn[4];
	u32 data_seq;
	u32 sync[15];
	u32 data_path;
	u32 data_type;
	u32 reverse;		/* data lines 7 to 0 */
};
static_assert(sizeof(struct viu_dev_attr) == 0x70);

struct viu_chn_attr {
	u32 x, y, w, h;		/* what is captured */
	u32 dst_w, dst_h;
	u32 cap_sel;
	u32 progressive;
	u32 pixel_format;
	u32 mirror;
	u32 flip;
	s32 src_rate;
	s32 dst_rate;
	u32 sensor_w, sensor_h;
	u32 data_seq;		/* 0: UYVY, 2: YUYV, 4: Y */
};
static_assert(sizeof(struct viu_chn_attr) == 0x40);

struct viu_bind {
	u32 dev;
	u32 way;
};

struct viu_chn_stat {
	u32 enable;
	u32 int_cnt;
	u32 frame_rate;
	u32 lost_int;
	u32 vb_fail;
	u32 width;
	u32 height;
	u32 reserved[4];
};
static_assert(sizeof(struct viu_chn_stat) == 0x2c);

struct viu_luma {
	u32 luma;
	u64 pts;
};
static_assert(sizeof(struct viu_luma) == 16);

struct viu_mode_param {
	u32 detect_err_frame;
	u32 vb_source;
	u32 buff_size;
	u32 userpic_mode;
};

struct viu_block {
	u32 num;
	u32 on[MAX_BLOCK_NUM];
	struct {
		s32 x, y;
		u32 w, h;
	} rect[MAX_BLOCK_NUM];
	struct {
		u32 y, cb, cr;
	} colour[MAX_BLOCK_NUM];
};
static_assert(sizeof(struct viu_block) == 0x84);

struct viu_user_pic {
	u32 pub;
	u32 mode;		/* 0: a picture, 1: a colour */
	union {
		struct video_frame_info frame;
		u32 colour;
	};
};
static_assert(sizeof(struct viu_user_pic) == 0x98);

/* ---- channels ---- */

/* A picture buffer that the LLD has */
struct viu_slot {
	u32 phys;		/* 0: empty */
	u32 pool;
	u32 held;		/* the parts, BIT(0) and BIT(1), that did not come back */
};

/* Frames that wait for FY_MPI_VI_GetFrame() */
struct viu_queue {
	spinlock_t lock;	/* the list and the depth */
	wait_queue_head_t wait;
	u32 depth;
	u32 head;
	u32 cnt;
	struct video_frame_info frame[VIU_MAX_DEPTH];
};

/* Times are in microseconds */
struct viu_stats {
	u32 int_cnt;
	u32 vb_fail;
	u32 lost_int;
	u32 valid_int;
	u32 send_fail;
	u32 over_cnt;		/* gaps over 1.2 frames */
	u32 long_cnt;		/* callbacks over 100 us */
	s32 last_id;		/* of the last valid picture; -1: none */

	u64 first;
	u64 last;
	u64 second;		/* when cnt was last 0 */
	u32 cnt;
	u32 fps;		/* cnt over the last second */

	u32 int_gap;
	u32 max_int_gap;
	u32 int_time;
	u32 send_time;
	u32 vb_time;
	u32 max_int_time;
	u32 send_time_at_max;
	u32 vb_time_at_max;
};

/* Buffers for interlaced pictures, cut out of the common pool's */
struct viu_cvbs {
	struct list_head list;
	u32 pool;
	u32 blk[2];
};

struct viu_chn {
	u8 opt;			/* VIU_LLD_OPT_MASTER or _SLAVE */
	u8 phys;

	spinlock_t lock;	/* all below; also taken in the tasklets */
	bool enabled;
	bool configured;
	bool userpic;
	bool irq_off;
	struct viu_chn_attr attr;
	u32 skip_mode;
	u32 vb_cnt;		/* fill so many of the slots */
	u32 pool[2];		/* attached, the one with the smaller buffers first */
	struct viu_slot slot[VIU_SLOTS];
	int top;		/* the slot whose top field waits for its bottom; or -1 */
	u32 top_y;
	struct viu_stats stats;

	struct viu_cvbs *cvbs;	/* under viu_mutex */
	struct viu_queue queue;
};

struct viu_dev {
	bool enabled;
	bool configured;
	bool port_open;
	struct viu_dev_attr attr;
};

extern struct mutex viu_mutex;
extern struct viu_dev viu_devs[VIU_MAX_DEV];
extern struct viu_chn viu_chns[VIU_DEV_CNT][VIU_MAX_CHN];

/* Module parameters */
extern uint vi_vb_source, userpic_mode, buff_size, admode;

/* viu_chn.c; all but the first group with viu_mutex held */
static inline char viu_chn_char(const struct viu_chn *c)
{
	return c->opt == VIU_LLD_OPT_MASTER ? 'M' : 'S';
}

int viu_chn2phys(u32 chn);
int viu_phys2chn(u32 phys);
u32 viu_out_width(const struct viu_chn_attr *a);
void viu_align_size(const struct viu_chn_attr *a, u32 *w, u32 *h);
u32 viu_vb_size(const struct viu_chn_attr *a, u32 w, u32 h);
u32 viu_ec_mode(void);	/* 0: none, or COMPRESS_MODE_E */

bool viu_ready(void);
int viu_enable_dev(u32 dev);
int viu_disable_dev(u32 dev);
int viu_set_dev_attr(u32 dev, const struct viu_dev_attr *a);
int viu_get_dev_attr(u32 dev, struct viu_dev_attr *a);
int viu_bind_chn(u32 chn, const struct viu_bind *b);
int viu_unbind_chn(u32 chn);
int viu_get_chn_bind(u32 chn, struct viu_bind *b);
int viu_set_chn_attr(u32 chn, u32 opt, struct viu_chn_attr *a);
int viu_get_chn_attr(u32 chn, u32 opt, struct viu_chn_attr *a);
int viu_clear_minor(u32 chn);
int viu_enable_chn(u32 chn);
int viu_disable_chn(u32 chn);
int viu_set_chn_irq(u32 chn, bool on);
int viu_enable_userpic(u32 chn, bool on);
int viu_set_skip_mode(u32 chn, u32 mode);
int viu_get_skip_mode(u32 chn, u32 *mode);
int viu_set_vb_cnt(u32 chn, u32 cnt);
int viu_attach_pool(u32 chn, u32 pool);
int viu_detach_pool(u32 chn, u32 pool, bool all);
int viu_set_mode_param(const struct viu_mode_param *p);
void viu_get_mode_param(struct viu_mode_param *p);
int viu_set_ec(u32 level);
u32 viu_get_ec(void);
int viu_set_block(u32 chn, const struct viu_block *b);
int viu_get_block(u32 chn, struct viu_block *b);
int viu_set_delay(u32 dev, u32 delay);
int viu_get_delay(u32 dev, u32 *delay);
int viu_get_luma(u32 chn, struct viu_luma *l);
int viu_get_chn_status(u32 chn, u32 *status);
int viu_query(u32 chn, u32 opt, struct viu_chn_stat *st);
void viu_drv_setup(void);
int viu_drv_init(void);
void viu_drv_exit(void);

/* viu_frame.c */
void viu_fill_slots(struct viu_chn *c, bool all);	/* with c->lock held */
void viu_empty_slots(struct viu_chn *c);		/* with c->lock held */
void viu_reset_stats(struct viu_chn *c);		/* with c->lock held */
int viu_callback(viu_lld_buf_info *buf, viu_lld_cb_info info, void *priv);
u32 viu_stats_ms(const struct viu_stats *s);
void viu_queue_init(struct viu_queue *q);
void viu_queue_drain(struct viu_queue *q);
int viu_set_depth(u32 chn, u32 depth);
int viu_get_depth(u32 chn, u32 *depth);
int viu_get_frame(u32 chn, struct video_frame_info *f, s32 ms, bool master);
int viu_release_frame(u32 chn, const struct video_frame_info *f);

/* viu_userpic.c */
int viu_userpic_set(const struct viu_user_pic *p);
int viu_userpic_make(u32 w, u32 h);
/* A copy with a reference to the buffer, for VIU_VB_UID */
int viu_userpic_get(u32 w, u32 h, struct video_frame_info *f);
void viu_userpic_drop(void);

/* viu_debug.c */
int viu_proc_show(struct seq_file *m, void *v);
ssize_t viu_proc_write(struct file *file, const char __user *buf,
		       size_t count, loff_t *ppos);

/* viu_probe.c */
int mc_viu_init(void);
void mc_viu_exit(void);

#endif
