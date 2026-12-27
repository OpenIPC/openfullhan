/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The background model of Molchip FY01 (MC6630, MC6830), /dev/bgm.
 *
 * The scaler makes a small luma picture, 1/8 in both directions, of each
 * picture that the encoder gets. A hardware block compares it with a
 * background picture that the driver keeps, and with the picture before. From
 * that come the amount of motion, scene changes, the time for a new
 * background and a map of what moves, for the encoder's "smart" mode and AVBR.
 *
 * Molchip ships bgm.ko without source. This is new code with the same
 * interface, written from a description of that interface and of what the
 * module does.
 */
#ifndef __BGM_H__
#define __BGM_H__

#include <linux/kref.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include <linux/wait.h>

#include "fybase.h"
#include "media-mem.h"
#include "sys.h"
#include "veu_bgm.h"
#include "video_frame.h"

#define FY_ID_BGM		60	/* takes the scaler's pictures; FY_ID_BGMSW questions */
#define BGM_DATA_PICTURE	5

#define BGM_CHNS		64
#define BGM_VB_USER		22

/* What the hardware can take */
#define BGM_MAX_W		324
#define BGM_MAX_H		512
/* For the memory's size only */
#define BGM_MAX_MEM_DIM		4096

#define BGM_QUEUE		3	/* pictures that wait */
#define BGM_SETS		3	/* the hardware's outputs, in turn */
#define BGM_RESULTS		4	/* results that are kept */
#define BGM_LEVELS		5	/* limits of the motion */

#define BGM_ERR(code)		((int)(0x803c8000 | (code)))
#define ERR_PARAM		BGM_ERR(0x03)
#define ERR_UNEXIST		BGM_ERR(0x05)
#define ERR_NULL		BGM_ERR(0x06)
#define ERR_SUPPORT		BGM_ERR(0x08)
#define ERR_NOMEM		BGM_ERR(0x0c)
#define ERR_FULL		BGM_ERR(0x0f)
#define ERR_VB			BGM_ERR(0x10)
#define ERR_MAP			BGM_ERR(0x11)
#define ERR_TIMEOUT		BGM_ERR(0x12)
#define ERR_PERM		BGM_ERR(0x100)
#define ERR_SMALL		BGM_ERR(0x101)
#define ERR_NOT_READY		BGM_ERR(0x102)

/* What the hardware counts, in the order of GetHwResult */
struct bgm_counts {
	u32 fg;			/* pixels that are not the background */
	u32 off_static;
	u32 diff;		/* pixels that are not as in the picture before */
	u32 runs[2];
	u32 same_prev, same_bkg;	/* blocks */
	u32 sum_prev, sum_bkg;	/* sums of the blocks' differences */
	u32 blocks;
	u32 bkg[2], dark[2], bright[2];
	u32 luma[2], luma_bkg[2];
};
static_assert(sizeof(struct bgm_counts) == 20 * 4);

struct bgm_buf {
	u32 phys;
	u32 user;
	u32 size;
};

/* GetHwResult */
struct bgm_hw_result {
	u32 chn;
	u32 wait_ms;
	u32 w, h;
	struct bgm_buf disturb, fg, cnt0, cnt1, pos0, pos1, diff;
	struct bgm_counts counts;
	u32 reserved;
	u64 pts;
};
static_assert(sizeof(struct bgm_hw_result) == 0xc0);

/* GetSwResult */
struct bgm_sw_result {
	u32 chn;
	u32 wait_ms;
	u32 w, h;		/* of the encoder's picture */
	struct bgm_buf map;
	u32 scene_change;
	u32 renewed;
	u32 renewals;
	u32 fg;
	u32 diff;
	u32 stat[8];		/* sum_prev, sum_bkg, blocks, the first of bkg.. */
	u32 pixels;
	u32 reserved;
	u64 pts;
};
static_assert(sizeof(struct bgm_sw_result) == 0x60);

/* Set/GetStillFrmGopTh */
struct bgm_table {
	u32 num;
	u32 limit[BGM_LEVELS];		/* of the motion, in percent */
	u32 period[BGM_LEVELS + 1];	/* pictures until a new background */
};

/* Offsets in a channel's memory */
struct bgm_layout {
	u32 pkg;
	u32 bkg;
	u32 gauss;
	u32 fixed;
	struct bgm_set {
		u32 disturb, fg, diff, cnt0, pos0, cnt1, pos1;
	} set[BGM_SETS];
	u32 map[BGM_RESULTS];
	u32 size;
	u32 pixels;		/* room for so many in each plane */
};

struct bgm_pic {
	u32 phys;
	u32 pool;		/* VB_INVALID: not from a pool */
	u32 w, h;
	u64 pts;
	fyl_mmb_t *mmb;		/* NULL until it is looked up */
	unsigned long room;
};

struct bgm_result {
	struct bgm_counts counts;
	u64 pts;
	u32 set;
	bool scene_change, renewed, has_map;
	u32 renewals;
	u8 *map;		/* for the encoder; user space has its own copy */
};

/*
 * bgm_mutex: channels come, go and change; held in ioctls.
 * bgm_lock: what the worker, the bound modules and the ioctls share.
 * "busy" belongs to both: while it is set, the worker uses the channel's
 * memory, size and statistics without a lock.
 */
struct bgm_chn {
	struct kref ref;
	u32 id;
	u32 max_w, max_h;
	struct bgm_layout at;
	u32 phys, user;
	fyl_mmb_t *mmb;
	void __iomem *mem;
	bool want_map;
	wait_queue_head_t wait;		/* for a result */

	/* bgm_lock */
	bool busy, hold;
	bool ready;			/* has attributes */
	bool running;
	bool fresh;			/* begin with the next picture */
	bool dead;
	struct bgm_pic queue[BGM_QUEUE];
	u32 queued;
	u32 asks;
	struct bgm_table table;
	struct bgm_result res[BGM_RESULTS];
	u32 nres, last;			/* the newest of them */
	u32 seq;

	/* Changed when not busy */
	u32 w, h;
	u32 interval;			/* pictures between new gaussians */
	struct bgm_pic prev;
	u32 set;
	u32 since, since_gauss;
	int from;			/* level at the last renewal, -1 at the start */
	u32 level;
	u32 renewals;
	u32 lost, no_answer;
	u32 cost_us;
	u8 *maps;
};

struct bgm_stat {
	u32 kicks, done, irqs, woken, analysed, timeouts, late_irqs;
	bool busy;
};

extern struct mutex bgm_mutex;
extern spinlock_t bgm_lock;
extern struct bgm_chn *bgm_chns[BGM_CHNS];
extern struct bgm_stat bgm_stat;

/* bgm_chn.c: under bgm_mutex, but for bgm_chn_get(), put and send */
void bgm_layout(struct bgm_layout *at, u32 w, u32 h);
int bgm_chn_create(u32 id, u32 w, u32 h, u32 phys, u32 user, u32 size, bool map);
void bgm_chn_destroy(u32 id);
int bgm_chn_set_attr(struct bgm_chn *c, u32 w, u32 h, u32 interval);
struct bgm_chn *bgm_chn_get(u32 id);
void bgm_chn_put(struct bgm_chn *c);
int bgm_chn_send(struct bgm_chn *c, struct bgm_pic *p);
int bgm_picture(u32 dev, u32 chn, u32 block, u32 type, void *data);
int bgm_pic_hold(struct bgm_pic *p);
void bgm_pic_drop(struct bgm_pic *p);

/* bgm_run.c */
int bgm_run_init(void);
void bgm_run_exit(void);
void bgm_run_kick(void);
/* With bgm_mutex: until bgm_run_release() the worker leaves the channel alone */
void bgm_run_hold(struct bgm_chn *c);
void bgm_run_release(struct bgm_chn *c);

/* bgm_ask.c */
int bgm_ask(u32 dev, u32 chn, u32 block, u32 type, void *data);
void bgm_ask_check(void);
void bgm_ask_forget(struct bgm_chn *c);
void bgm_ask_exit(void);

/* bgm_map.c: no other part of the kernel in it, so that it can run elsewhere */
#define BGM_MAP_ROW		(BGM_MAX_W / 8 + 4)	/* words, with a border */
#define BGM_MAP_ROWS		(BGM_MAX_H / 2 + 4)

struct bgm_map_line {
	u32 px[BGM_MAX_W / 16 + 3], one[BGM_MAX_W / 16 + 3], two[BGM_MAX_W / 16 + 3];
};

struct bgm_map_work {
	struct bgm_map_line line[4];
	u32 cls[BGM_MAP_ROWS][BGM_MAP_ROW], weak[BGM_MAP_ROWS][BGM_MAP_ROW];
	u32 near[3][BGM_MAP_ROWS][BGM_MAP_ROW];
	bool moves[BGM_MAP_ROWS], has[BGM_MAP_ROWS];
};

void bgm_map_make(struct bgm_map_work *t, const u8 *fg, u32 pitch, u32 w, u32 h,
		  const u8 *before, u8 *map);

/* bgm_hw.c */
struct bgm_hw_job {
	u32 w, h;
	u32 prev, cur;
	u32 bkg, gauss, fixed;
	struct bgm_set out;
};

#define BGM_PKG_WORDS		38

int bgm_hw_init(void);
void bgm_hw_exit(void);
void bgm_hw_package(u32 pkg[BGM_PKG_WORDS], const struct bgm_hw_job *j);
void bgm_hw_start(u32 pkg);
int bgm_hw_wait(struct bgm_counts *n);

/* bgm_proc.c */
int bgm_proc_init(void);
void bgm_proc_exit(void);

#endif
