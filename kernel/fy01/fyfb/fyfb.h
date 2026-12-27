/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Frame buffer devices for the graphics layers of the display. Molchip ships
 * fyfb.ko without source; this is new code with the same interface.
 *
 *   fb0, fb1	the GUI on device 0 (HDMI, VGA) and device 1 (CVBS)
 *   fb2, fb3	the cursor on device 0 and device 1
 *
 * main.c	the frame buffer core's side: modes, memory, mmap
 * surface.c	from the memory to the screen, through vou and tde
 * ioctl.c	the SDK's own ioctls
 * umap.c	/proc/umap/fyfb0 to fyfb3
 *
 * Everything is under the frame buffer core's fb_info.lock. mmap() has only
 * mm_lock, which is taken inside of it.
 */
#ifndef __FYFB_H__
#define __FYFB_H__

#include <linux/atomic.h>
#include <linux/build_bug.h>
#include <linux/fb.h>
#include <linux/module.h>
#include <linux/seq_file.h>

#include "fybase.h"
#include "video_frame.h"

#define FY_ID_FB		39
#define FY_ID_VOU		15
#define FY_ID_TDE		42

#define FYFB_CNT		4
#define FYFB_GUI0		0	/* the only one that can be compressed */

/* PIXEL_FORMAT_E, those that the graphics layers show */
#define PIXEL_FORMAT_ARGB4444	5
#define PIXEL_FORMAT_ARGB1555	8
#define PIXEL_FORMAT_ARGB8888	10

/* What the layers can do, as vou checks it */
#define FYFB_MAX_SIDE		8192

/* FYFB_LAYER_BUF_E */
enum fyfb_buf_mode { FYFB_BUF_DOUBLE, FYFB_BUF_ONE, FYFB_BUF_NONE, FYFB_BUF_DOUBLE_IMMEDIATE };

struct fyfb_size { u32 w, h; };
struct fyfb_point { s32 x, y; };

struct fyfb_alpha {
	u32 enable;		/* global counts */
	u32 map_enable;		/* alpha0 and alpha1 count, for ARGB1555 */
	u8 alpha0, alpha1;
	u8 global;
	u8 reserved;
};

static_assert(sizeof(struct fyfb_alpha) == 12);

#define FYFB_ALPHA_MAX		0x80	/* opaque, to the hardware */

/* What vou has under module ID 15, from the fourth function on for us */
struct fyfb_vo_funcs {
	void *canvas[3];
	int (*enable)(u32 dev, u32 gfx, u32 on);
	int (*show)(u32 dev, u32 gfx, u32 on);
	int (*set_pos)(u32 dev, u32 gfx, const struct fyfb_point *p);
	int (*set_alpha)(u32 dev, u32 gfx, const struct fyfb_alpha *a);
	int (*update)(u32 dev, u32 gfx, const struct video_frame_info *f, s32 ms);
	int (*set_size)(u32 dev, u32 gfx, const struct fyfb_size *s);
	int (*needs_reverse)(u32 dev, u32 gfx, u32 *yes);
};

struct fyfb_mem {
	u32 phys;
	void __iomem *virt;	/* write-combined, as user space maps it */
	u32 size;
};

struct fyfb {
	u32 id;
	u32 dev, gfx;		/* vou's numbers */
	u32 unit;		/* bytes of one full picture of 16 bits a pixel */
	struct fb_info *info;

	struct fyfb_mem mem;
	u32 min_size;		/* of mem, from the module's parameter */
	atomic_t maps;		/* of mem, in user space */
	enum fyfb_buf_mode buf_mode;

	u32 opened;
	const struct fyfb_vo_funcs *vo;	/* while opened */
	struct module *vo_owner;

	bool shown;
	bool compress;
	bool key_enable;
	u32 key;
	struct fyfb_alpha alpha;
	struct fyfb_point pos;
	struct fyfb_size screen;	/* only kept for the application */

	u32 reverse_phys, reverse_size;
	bool reversed;		/* the picture on the screen is in reverse_phys */
};

#define fyfb_err(fb, fmt, ...) \
	FY_LOG(FY_LOG_ERR, FY_ID_FB, "[fb-%u] " fmt, (fb)->id, ##__VA_ARGS__)
#define fyfb_dbg(fb, fmt, ...) \
	FY_LOG(FY_LOG_DEBUG, FY_ID_FB, "[fb-%u] " fmt, (fb)->id, ##__VA_ARGS__)

/* main.c */
extern struct fyfb fyfbs[FYFB_CNT];
int fyfb_resize(struct fyfb *fb, u32 size);
u32 fyfb_pixel_format(const struct fb_var_screeninfo *var);

/* surface.c */
int fyfb_surface_init(u32 fbc_kb);
void fyfb_surface_exit(void);
bool fyfb_fbc_info(u32 i, u32 *phys, bool *busy);
void fyfb_buffer_done(u32 dev, u32 gfx, u32 phys);
int fyfb_layer_on(struct fyfb *fb);
void fyfb_layer_off(struct fyfb *fb);
void fyfb_apply_size(struct fyfb *fb);
int fyfb_apply_pos(struct fyfb *fb, const struct fyfb_point *pos);
int fyfb_apply_alpha(struct fyfb *fb, const struct fyfb_alpha *alpha);
int fyfb_show(struct fyfb *fb, bool on);
int fyfb_update(struct fyfb *fb, u32 xoffset, u32 yoffset);

/* ioctl.c */
int fyfb_ioctl(struct fb_info *info, unsigned int cmd, unsigned long arg);

/* umap.c */
int fyfb_umap_init(void);
void fyfb_umap_exit(void);

#endif
