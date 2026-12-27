/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The MPP side of the video output: /dev/vo for libmpi, the receiver for bound
 * channels, and the functions other modules find under module ID 15.
 *
 * Molchip ships this part of vou.ko without source. This is new code with the
 * same interface on top of the published low-level driver (vou_interface.c).
 *
 * vou_ioctl.c   the ioctls, and what each open file has configured
 * vou_disp.c    devices, layers, channels: from their settings to the screen
 * vou_queue.c   the queues of pictures
 * vou_canvas.c  memory that others draw into, for each channel and layer
 * vou_umap.c    /proc/umap/vo
 *
 * Locks, in the order in which they are taken:
 *   vo_dev.lock    the settings and everything that calls the low-level driver.
 *                  That driver sleeps until the next frame, so this is a mutex.
 *   vo_queue.lock  the lists of pictures; taken from tasklets too
 * Nobody waits for a picture with vo_dev.lock held.
 */
#ifndef __VOU_MPP_H__
#define __VOU_MPP_H__

#include <linux/kthread.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include <linux/wait.h>

#include "sys.h"
#include "video_frame.h"
#include "vou_lld_interface.h"

/* Error codes, as in the SDK's fy_comm_vo.h */
#define VO_ERR(code)		FY_ERR(FY_ID_VOU, VO_E_##code)
enum {
	VO_E_DEVID		= 0x01,
	VO_E_CHNID		= 0x02,
	VO_E_PARAM		= 0x03,
	VO_E_NULL		= 0x06,
	VO_E_NOT_SUPPORT	= 0x08,
	VO_E_NOT_PERM		= 0x09,
	VO_E_NOMEM		= 0x0c,
	VO_E_NOTREADY		= 0x10,
	VO_E_BUSY		= 0x12,
	VO_E_DEV_NOT_CONFIG	= 0x40,
	VO_E_DEV_NOT_ENABLE	= 0x41,
	VO_E_DEV_ENABLED	= 0x42,
	VO_E_DEV_BOUND		= 0x43,
	VO_E_DEV_NOT_BOUND	= 0x44,
	VO_E_NOT_ENABLE		= 0x45,
	VO_E_NOT_DISABLE	= 0x46,
	VO_E_NOT_CONFIG		= 0x47,
	VO_E_CHN_NOT_DISABLE	= 0x48,
	VO_E_CHN_NOT_ENABLE	= 0x49,
	VO_E_CHN_NOT_CONFIG	= 0x4a,
	VO_E_CHN_NOT_ALLOC	= 0x4b,
	VO_E_TIMEOUT		= 0x4e,
	VO_E_FRAME		= 0x4f,
	VO_E_RECT		= 0x50,
	VO_E_NO_BEGIN		= 0x52,
	VO_E_GFX_NOT_BOUND	= 0x66,
	VO_E_WBC_NOT_CONFIG	= 0x6a,
	VO_E_OVERLAP		= 0x6b,
	VO_E_WBCID		= 0x6c,
	VO_E_LAYERID		= 0x6d,
	VO_E_LAYER_NOT_BOUND	= 0x6f,
};

/* The bits of VO_INTF_TYPE_E that this chip has */
#define VO_INTF_CVBS		BIT(0)
#define VO_INTF_VGA		BIT(2)
#define VO_INTF_HDMI		BIT(5)

/* VO_INTF_SYNC_E */
#define VO_SYNC_PAL		0
#define VO_SYNC_NTSC		1
#define VO_SYNC_USER		37

/* PIXEL_FORMAT_E, those that the MPP side treats specially */
#define VO_PIXFMT_ARGB8888	10
#define VO_PIXFMT_YUV_422SP	0x16
#define VO_PIXFMT_YUV_420SP	0x17

#define VO_DEVS			2
#define VO_LAYERS		3	/* HD video, SD video, picture in picture */
#define VO_CHNS			36
#define VO_HW_CHNS		16	/* that the HD layer scales by itself */
#define VO_GFXS			4	/* 0, 1: GUI of device 0, 1; 2, 3: cursor */
#define VO_NO_BLOCK		(~0u)

/* Users of a video buffer, as fybase counts them */
#define VO_VB_USER		1
#define VO_VB_CANVAS		VB_UID_MPI

struct vo_rect { s32 x, y; u32 w, h; };
struct vo_size { u32 w, h; };
struct vo_point { s32 x, y; };

/* ---- the SDK's structs ---- */

struct vo_sync_info {
	u32 synm, iop;
	u8 intfb;
	u16 vact, vbb, vfb;
	u16 hact, hbb, hfb, hmid;
	u16 bvact, bvbb, bvfb;
	u16 hpw, vpw;
	u32 idv, ihs, ivs;
	u32 clk;
};

struct vo_pub_attr {
	u32 bg_color;
	u32 intf_type;
	u32 intf_sync;
	struct vo_sync_info sync;
};
static_assert(sizeof(struct vo_pub_attr) == 0x40);

struct vo_layer_attr {
	struct vo_rect disp;
	struct vo_size image;
	u32 fps;
	u32 pixfmt;
	u32 double_frame;
	u32 cluster;
};
static_assert(sizeof(struct vo_layer_attr) == 0x28);

struct vo_chn_attr {
	u32 priority;
	struct vo_rect rect;
	u32 deflicker;
};

struct vo_chn_param {		/* ASPECT_RATIO_S */
	u32 mode;
	u32 bg_color;
	struct vo_rect rect;
};
#define VO_ASPECT_MANUAL	2

struct vo_border {
	u32 enable;
	u32 top, bottom, left, right;
	u32 color;
};

struct vo_zoom {
	u32 type;		/* VOU_ZOOM_IN_E */
	struct vo_rect rect;	/* or ratios, in 1/1000 of the window */
};

struct vo_cm {
	u32 enable;
	s8 brightness;
	u16 uv_satv;
	s8 hue_sin, hue_cos;
	u8 sharp_thr[2], sharp_k[2];
	s8 y_offset;
	u8 y_slope;
};
static_assert(sizeof(struct vo_cm) == 0x10);

struct vo_csc { u32 matrix, luma, contrast, hue, saturation; };
struct vo_vga { struct vo_csc csc; u32 gain; s32 sharpen; };

struct vo_status { u32 used, recv, disp, drop; };

struct vo_gfx_alpha {
	u32 enable;		/* the layer's own alpha */
	u32 map_enable;		/* alpha of the ARGB1555 bit's two values */
	u8 alpha0, alpha1;
	u8 global;
	u8 reserved;
};
static_assert(sizeof(struct vo_gfx_alpha) == 0xc);

struct vo_wbc_attr { struct vo_size size; u32 pixfmt; u32 fps; };
struct vo_wbc_src { u32 type, id; };

struct vo_matrix {
	u32 enable;
	s16 coef[3][3];
	s16 offset[3];
};
static_assert(sizeof(struct vo_matrix) == 0x1c);

struct vo_edid { u32 valid, len; u8 data[512]; };
struct vo_pol { u32 de, hsync, vsync; };
struct vo_test { u32 enable, sync, mode; u16 blk_w, blk_h; };

struct vo_frame_arg {
	struct video_frame_info f;
	s32 ms;
	u32 pad;
};
static_assert(sizeof(struct vo_frame_arg) == 0x98);

/* ---- queues ---- */

enum vo_node_state {
	VO_FREE,
	VO_USER,	/* from an application, waiting for the next frame */
	VO_BUSY,	/* from a bound channel, waiting for its time */
	VO_TAKEN,	/* off the lists, on its way from one to another */
	VO_SHOWN,	/* the hardware's (or, in a canvas, the picture seen) */
	VO_DONE,	/* the hardware has finished; for the thread */
	VO_HELD,	/* lent to an application */
	VO_STATES
};

struct vo_queue;

struct vo_node {
	struct list_head list;
	struct vo_queue *q;
	enum vo_node_state state;
	struct video_frame_info f;
};

#define VO_DEPTH_LIMIT	16	/* waiting, from bound channels */
#define VO_USER_LIMIT	8	/* waiting, from applications */
#define VO_HELD_LIMIT	8
#define VO_NODES	(VO_DEPTH_LIMIT + VO_USER_LIMIT + VO_HELD_LIMIT + 8)

struct vo_queue {
	spinlock_t lock;
	wait_queue_head_t wait;		/* any change */
	struct list_head list[VO_STATES];
	u32 cnt[VO_STATES];
	struct vo_node *nodes;		/* VO_NODES of them, from first use on */
	u32 id;				/* in vo_queues[] */

	bool open;			/* pictures are taken */
	bool drop_all;			/* a preview: only the newest counts */
	bool by_pts;			/* show each at its time */
	u32 depth;
	u32 chn_fps;

	/* the timing of a playback */
	bool started;
	u64 first_pts, base_time;	/* the first picture and when it was shown */
	u64 last_pts;
	u64 made_pts;			/* the last of those made up here */
	s64 interval;			/* of the last two pictures */
	u64 recv_pts;

	/* counters */
	u32 recv, disp, dropped, jumped, made, sent, released;
	u32 sec_disp, sec_drop, sec_empty;
	u32 last_disp, last_drop, last_empty;	/* of the last full second */
	u64 sec_start;
};

void vo_queue_init(struct vo_queue *q, u32 id);
void vo_queue_destroy(struct vo_queue *q);
int vo_queue_open(struct vo_queue *q, u32 depth, u32 chn_fps);
void vo_queue_close(struct vo_queue *q);
void vo_queue_flush(struct vo_queue *q, enum vo_node_state from);
bool vo_queue_wait_off(struct vo_queue *q);
void vo_queue_reset_pts(struct vo_queue *q);

struct vo_node *vo_queue_take(struct vo_queue *q, enum vo_node_state from);
void vo_queue_put(struct vo_node *n, enum vo_node_state to);
void vo_queue_free(struct vo_node *n);
struct vo_node *vo_queue_by_uuid(u32 uuid);
u32 vo_node_uuid(const struct vo_node *n);

struct vo_node *vo_queue_new(struct vo_queue *q, const struct video_frame_info *f,
			     bool take_ref);
void vo_queue_again(struct vo_queue *q);
bool vo_queue_move(struct vo_node *n, enum vo_node_state from, enum vo_node_state to);
void vo_queue_finish(struct vo_node *n);
s32 vo_queue_send(struct vo_queue *q, const struct video_frame_info *f, s32 ms);
s32 vo_queue_play(struct vo_queue *q, const struct video_frame_info *f,
		  bool by_pts, bool block);
s32 vo_queue_preview(struct vo_queue *q, const struct video_frame_info *f);
struct vo_node *vo_queue_next(struct vo_queue *q);
void vo_queue_tick(struct vo_queue *q);
s32 vo_queue_hold(struct vo_queue *q, enum vo_node_state from,
		  struct video_frame_info *f, u32 private, s32 ms);
s32 vo_queue_unhold(struct vo_queue *q, const struct video_frame_info *f);

/* ---- canvases ---- */

struct vo_region {		/* one channel's part of a layer's block */
	struct list_head list;
	u32 phys;
	void *virt;
	u8 busy;
};

struct vo_canvas {		/* a channel's memory for others to draw into */
	spinlock_t lock;
	wait_queue_head_t wait;
	u32 pool;		/* fybase's pool of the regions, or VB_INVALID */
	bool open;		/* regions are handed out */
	u32 offset, size;	/* in each of the layer's blocks */
	u32 w, h, pixfmt;
	struct vo_rect clip;
	u32 cnt;
	struct vo_region *region;
	struct list_head free;
	u32 get, put;
};

struct vo_pool {		/* a layer's memory */
	u32 id;
	u32 w, h, stride, pixfmt;
	u32 blk_size;
	u32 cnt;		/* blocks taken for channels */
	u32 *blk;
};

/* ---- devices, layers, channels ---- */

struct vo_chn {
	struct vo_chn_attr attr;
	struct vo_chn_param param;
	struct vo_border border;
	struct vo_zoom zoom;
	struct vo_cm cm;
	struct vo_point pos;		/* -1: never set */
	u32 field, threshold, fps;

	bool enabled;
	const void *owner;		/* the file that enabled it */
	bool pending;			/* enabled between SetAttrBegin and End */
	bool shown, paused, step;

	struct vo_rect rect;		/* in the layer */
	image_roi_t roi;		/* the zoom, from the picture */
	u32 block;			/* the hardware's, or VO_NO_BLOCK */
	bool redraw;			/* single: draw its part again */

	struct vo_queue q;
	struct vo_canvas canvas;
};

struct vo_layer {
	struct vo_layer_attr attr, user_attr;
	struct vo_csc csc;
	u32 compress, priority, toleration;
	u32 part;			/* 0: single, drawn into a canvas */
	u32 depth;

	bool configured, enabled, begun;
	const void *owner;
	bool block_on;			/* single: the canvas has its block */
	u32 chn_cnt;

	struct vo_pool pool;		/* for the channels' canvases */
	struct vo_pool screen;		/* for the layer's own, if single */
	struct vo_queue q;		/* the layer's own canvases */
	struct video_frame_info canvas;	/* the one being drawn into */
	bool canvas_ok;
	/* how often a canvas is drawn, and how long it takes */
	u32 drawn, drawn_sec, drawn_last;
	u64 sec_start, draw_start, draw_us, draw_us_max;
	struct vo_chn chn[VO_CHNS];
};

struct vo_gfx {
	struct vo_point pos;
	struct vo_size size;
	struct vo_gfx_alpha alpha;
	struct vo_csc csc;
	bool enabled, shown, on;
	const void *owner;
	struct vo_queue q;
};

struct vo_wbc {
	struct vo_wbc_attr attr;
	struct vo_wbc_src src;
	u32 mode, depth;
	bool configured, enabled, on;
	const void *owner;
	struct vo_pool pool;
	struct vo_queue q;
	u32 cycle;			/* pictures due since the start */
	u64 start_vsync;
	u32 request, receive, unfinished;
};

struct vo_dev {
	u32 id;
	struct mutex lock;
	struct vo_pub_attr attr;
	struct vo_pub_attr user_attr;	/* as last set, perhaps too late to act */
	u32 fps_set, vtth;
	struct vo_vga vga;
	struct vo_csc hdmi;
	u32 audio_rate;
	struct vo_pol pol;

	bool configured, enabled;
	const void *owner;
	bool hdmi_on;
	vou_output_info_t out;		/* the timing */
	u32 fps;			/* that the screen shows */
	image_yuv_t bg_yuv;

	/* the thread that puts pictures on the screen */
	struct task_struct *task;
	wait_queue_head_t wait;
	atomic_t vsync;
	u64 vsync_cnt, vsync_time;
};

extern struct vo_dev vo_devs[VO_DEVS];
extern struct vo_layer vo_layers[VO_LAYERS];
extern struct vo_gfx vo_gfxs[VO_GFXS];
extern struct vo_wbc vo_wbc;
extern int vo_depth_max, vo_buf_len, vo_map_alpha0, vo_restore;

static inline struct vo_dev *vo_layer_dev(u32 layer)
{
	return &vo_devs[layer == 1];
}

static inline struct vo_dev *vo_gfx_dev(u32 gfx)
{
	return &vo_devs[gfx & 1];
}

static inline bool vo_ntsc(const struct vo_dev *d)
{
	return d->attr.intf_sync == VO_SYNC_NTSC;
}

/* Bytes of media memory from phys to the end of its allocation */
u32 vo_media_room(u32 phys);

/* vou_disp.c; those without "_locked" take the device's lock */
int vo_disp_init(struct platform_device *pdev);
void vo_disp_exit(void);
bool vo_has_error(u32 dev);
s32 vo_dev_config(u32 dev, const struct vo_pub_attr *a);
s32 vo_dev_on(u32 dev, const void *owner);
s32 vo_dev_off(u32 dev);
s32 vo_dev_test(u32 dev, const struct vo_test *t);
s32 vo_dev_set_fps(u32 dev, u32 fps);
s32 vo_hdmi_onoff(bool on);
s32 vo_hdmi_audio(u32 rate);
s32 vo_hdmi_pol(const struct vo_pol *p);
s32 vo_hdmi_edid(struct vo_edid *e);
s32 vo_y2r_set(const struct vo_matrix *m);
s32 vo_y2r_get(struct vo_matrix *m);

s32 vo_layer_config(u32 layer, const struct vo_layer_attr *a);
s32 vo_layer_on(u32 layer, const void *owner);
s32 vo_layer_off(u32 layer);
s32 vo_layer_part(u32 layer, u32 part);
s32 vo_layer_depth(u32 layer, u32 depth);
s32 vo_layer_begin(u32 layer);
s32 vo_layer_end(u32 layer);

s32 vo_chn_config(u32 layer, u32 chn, const struct vo_chn_attr *a);
s32 vo_chn_on(u32 layer, u32 chn, const void *owner);
s32 vo_chn_off(u32 layer, u32 chn);
s32 vo_chn_show(u32 layer, u32 chn, bool show);
s32 vo_chn_pause(u32 layer, u32 chn, u32 what);
enum { VO_PAUSE, VO_RESUME, VO_STEP };
s32 vo_chn_set_zoom(u32 layer, u32 chn, const struct vo_zoom *z);
s32 vo_chn_set_border(u32 layer, u32 chn, const struct vo_border *b);
s32 vo_chn_set_cm(u32 layer, u32 chn, const struct vo_cm *cm);
s32 vo_chn_set_param(u32 layer, u32 chn, const struct vo_chn_param *p);
s32 vo_chn_set_pos(u32 layer, u32 chn, const struct vo_point *p);
s32 vo_chn_set_fps(u32 layer, u32 chn, s32 fps);
s32 vo_chn_refresh(u32 layer, u32 chn);
s32 vo_chn_clear(u32 layer, u32 chn);
s32 vo_chn_fill(u32 layer, u32 chn, u32 rgb);
s32 vo_chn_send(u32 layer, u32 chn, const struct video_frame_info *f, s32 ms);
s32 vo_chn_query(u32 layer, u32 chn, struct vo_status *st);
int vo_receive(u32 layer, u32 chn, u32 block, u32 type, void *data);

s32 vo_gfx_onoff(u32 gfx, bool on, const void *owner);
s32 vo_gfx_show(u32 gfx, bool show);
s32 vo_gfx_set_pos(u32 gfx, const struct vo_point *p);
s32 vo_gfx_set_size(u32 gfx, const struct vo_size *s);
s32 vo_gfx_set_alpha(u32 gfx, const struct vo_gfx_alpha *a);
s32 vo_gfx_update(u32 gfx, const struct video_frame_info *f, s32 ms);

s32 vo_wbc_config(const struct vo_wbc_attr *a);
s32 vo_wbc_source(const struct vo_wbc_src *s);
s32 vo_wbc_onoff(bool on, const void *owner);

/* vo_hw_error() is declared in vou_interface.h */
s32 vo_clear_error(u32 dev);

/* For the low-level driver's own test pictures, which need the devices alone */
bool vo_test_begin(void);
void vo_test_end(void);

/* vou_canvas.c */
void vo_canvas_init(struct vo_canvas *c);
int vo_pool_create(struct vo_pool *p, u32 dev, u32 idx, const char *name,
		   u32 w, u32 h, u32 pixfmt, u32 cnt, bool take);
void vo_pool_destroy(struct vo_pool *p);
int vo_pool_get(struct vo_pool *p, struct video_frame_info *f);
s32 vo_canvas_open(u32 layer, u32 chn);
void vo_canvas_close(u32 layer, u32 chn);
s32 vo_canvas_get(u32 user, u32 layer, u32 chn, struct video_frame_info *f, s32 ms);
s32 vo_canvas_put(u32 user, u32 layer, u32 chn, const struct video_frame_info *f);

/* The drawing engine, module 0x2d; all of them fail without it */
s32 vo_draw_begin(u32 *job);
s32 vo_draw_fill(u32 job, struct video_frame_info *f, const struct vo_rect *r,
		 const image_yuv_t *yuv);
s32 vo_draw_picture(u32 job, struct video_frame_info *src, const struct vo_rect *sr,
		    struct video_frame_info *dst, const struct vo_rect *dr, bool swap);
s32 vo_draw_end(u32 job, bool ok);

/* vou_umap.c */
int vo_umap_init(void);
void vo_umap_exit(void);

/* vou_ioctl.c */
int vo_mpp_init(struct platform_device *pdev);
void vo_mpp_exit(void);

#endif
