/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The H.264 and H.265 encoder of FY01, with the MPP interface that the SDK's
 * libmpi uses: /dev/hhe, module "VENC" of SYS_Bind.
 *
 * Molchip ships veu.ko, fh_rc.ko and media_process.ko without source. This one
 * module is new code in their place, written from a description of the
 * interface and the hardware. It has been run in qemu-bench only.
 */
#ifndef __VEU_H__
#define __VEU_H__

#include <linux/completion.h>
#include <linux/fs.h>
#include <linux/kref.h>
#include <linux/mutex.h>
#include <linux/poll.h>
#include <linux/spinlock.h>
#include <linux/wait.h>

#include "fybase.h"
#include "sys.h"
#include "media-mem.h"
#include "veu_bgm.h"
#include "veu_rc.h"

#define FY_ID_VENC		8
#define VB_UID_VENC		3	/* the user of the pools' blocks */

#define VEU_MAX_CHN		64
#define VEU_PICS		15	/* that wait in a channel */
#define VEU_FRAMES		128	/* one place always stays free */
#define VEU_PACKS		6
#define VEU_ROIS		8	/* seven of them at a time */
#define VEU_USER_DATA		4
#define VEU_USER_DATA_LEN	1024
#define VEU_RATE_PICS		149	/* for the mean rate in /proc */

#define VEU_MIN_W		176
#define VEU_MIN_H		144
#define VEU_MAX_W		2608
#define VEU_MAX_H		1952

#define VEU_MAX_BLOCKS		((VEU_MAX_W / 16) * (VEU_MAX_H / 16))
#define VEU_CLASS_MOVING	7	/* 0 is still */

#define VEU_CODEC_H264		96	/* PAYLOAD_TYPE_E */
#define VEU_CODEC_H265		265

#define VEU_FY_ERR(code)	((s32)(0x80088000u | (code)))
#define ERR_NOT_INIT		VEU_FY_ERR(1)
#define ERR_INVALID_CHN		VEU_FY_ERR(2)
#define ERR_ILLEGAL_PARAM	VEU_FY_ERR(3)
#define ERR_EXIST		VEU_FY_ERR(4)
#define ERR_NOT_CONFIG		VEU_FY_ERR(5)
#define ERR_NULL_PTR		VEU_FY_ERR(6)
#define ERR_NOT_STARTED		VEU_FY_ERR(7)
#define ERR_NOT_SUPPORT		VEU_FY_ERR(8)
#define ERR_NOT_PERM		VEU_FY_ERR(9)
#define ERR_NOMEM		VEU_FY_ERR(0xd)
#define ERR_FULL		VEU_FY_ERR(0xf)
#define ERR_UNEXIST		VEU_FY_ERR(0x10)
/* The same in the MPP's form */
#define ERR_MPP_NOT_SUPPORT	FY_ERR(FY_ID_VENC, 8)
/* Of the stream buffer */
#define ERR_STRM_NONE		((s32)0x80fe8008u)
#define ERR_STRM_NOMEM		((s32)0x80fe800du)
#define ERR_STRM_EMPTY		((s32)0x80fe800eu)

#define veu_err(fmt, ...)	FY_LOG(FY_LOG_ERR, FY_ID_VENC, fmt, ##__VA_ARGS__)

/*
 * A block of the media memory that libmpi allocated, mapped for the CPU. A
 * question to the background model holds it, too.
 */
struct veu_mem {
	struct kref ref;
	u32 phys;
	u32 user;		/* where libmpi has mapped it */
	u32 size;
	void __iomem *virt;
	fyl_mmb_t *mmb;
};

/* What the driver keeps of the arguments of the ioctls */
struct veu_attr {
	u32 chn;
	u32 codec;
	u32 max_w, max_h;
	u32 buf_size;
	u32 profile;
	u32 w, h;
	u32 rc_mode;
	u32 rc[19];		/* the SDK's structure of the mode */
};
static_assert(sizeof(struct veu_attr) == 0x70);

struct veu_roi {
	u32 enable;
	u32 abs_qp;
	s32 qp;
	s32 x, y;
	u32 w, h;
};

struct veu_dblk {
	u32 disable;
	s32 alpha;		/* or tc, H.265 */
	s32 beta;
};

struct veu_ref {
	u32 mode;		/* 0 to 2: levels that can be skipped */
	u32 m, n;
};

struct veu_super {
	u32 mode;
	u32 i_bits, p_bits, b_bits;
	u32 priority;
};

struct veu_refresh {
	u32 enable;
	u32 i_slice;
	u32 lines;
	u32 step;
	u32 i_qp;
};

/* VENC_PARAM_H264_VUI_S and VENC_PARAM_H265_VUI_S have these parts */
struct veu_vui_aspect {
	u8 present;
	u8 idc;
	u8 overscan_present;
	u8 overscan_appropriate;
	u16 sar_w;
	u16 sar_h;
};

struct veu_vui_signal {
	u8 present;
	u8 format;
	u8 full_range;
	u8 colour_present;
	u8 primaries;
	u8 transfer;
	u8 matrix;
};

struct veu_vui_h264 {
	struct veu_vui_aspect aspect;
	struct {
		u8 present;
		u8 fixed_rate;
		u32 units_in_tick;
		u32 time_scale;
	} time;
	struct veu_vui_signal signal;
	u8 restriction;
};
static_assert(sizeof(struct veu_vui_h264) == 0x1c);

struct veu_vui_h265 {
	struct veu_vui_aspect aspect;
	struct veu_vui_signal signal;
	struct {
		u32 present;
		u32 units_in_tick;
		u32 time_scale;
		u32 ticks_poc_minus1;
	} time;
	u32 restriction;	/* a byte, and what pads the structure */
};
static_assert(sizeof(struct veu_vui_h265) == 0x24);

/* ---- pictures and streams ---- */

struct veu_pic {
	u32 w, h;
	u32 luma, chroma;
	u32 pool;		/* VB_INVALID: from the user, without a reference */
	u32 format;		/* as the hardware has it */
	u64 pts;
};

struct veu_pack {
	u32 type;		/* of the NAL unit */
	u32 off;		/* in the stream buffer */
	u32 len;
	u32 zeros;		/* before the start code */
};

#define VEU_BLOCK_KINDS		9

struct veu_stats {
	u32 residual_bits, head_bits;
	u32 madi, madp;
	u64 distortion;
	u16 blocks[VEU_BLOCK_KINDS];	/* in the order of VENC_STREAM_INFO_H26x_S */
};

struct veu_frame {
	u32 off, len;
	bool intra;
	u32 ref_type;
	u32 qp;
	u64 pts;
	u32 ctus;
	u32 packs;
	struct veu_pack pack[VEU_PACKS];
	struct veu_stats stats;
};

/* One frame is always in one piece; the oldest one is where the room ends */
struct veu_strm {
	u32 off;		/* in the memory block */
	u32 size;
	u32 wr;
	u32 head, cnt;		/* frames */
	u32 max_used;
	struct veu_frame *frames;	/* VEU_FRAMES */
};

/* ---- the pictures that others refer to ---- */

/* Where a picture is: a plane, its first row of 16 lines there, a bitmap */
struct veu_place {
	u32 luma, chroma;	/* bytes from the start of the channel's memory */
	u32 y;
	bool ring;		/* the plane goes on at its start after 8 more rows */
	u32 bitmap;		/* 0 to 2 */
};

struct veu_layout {
	u32 luma[2], chroma[2];
	u32 bitmaps, bitmap_size;
	u32 ctu_table;
	u32 maps;		/* of the background, and one more */
	u32 stream;
	u32 size;
};

/* What a picture is in its GOP */
struct veu_order {
	bool intra;
	bool refresh;		/* smart: starts a GOP from the last I picture */
	bool base;		/* also the ones of the first level */
	bool is_ref;
	u32 n;			/* since the I picture */
	u32 ref_type;		/* H264E_REF_TYPE_E */
	u32 skipped;		/* references between it and its own */
	struct veu_place ref, self;
	bool two;		/* a second reference, the last I picture */
	struct veu_place ref2;
};

struct veu_counters {
	u32 bound;
	u32 coded;
	u32 lost;
	u32 mem_full, size_flow, addr_flow, yuv_full, timeout;
	u32 rate_drop;
	u32 no_data;		/* of the background model */
	u32 hw_us, hw_max, sw_us, sw_max;
};

/* Times of the last pictures, for the frame rates in /proc */
struct veu_times {
	u64 t[25];
	u32 pos, cnt;
};

/* The question to the background model; mem is there while it has no answer */
struct veu_ask {
	struct completion done;
	struct veu_mem *mem;
	u32 value;
	u32 seq;
	u32 slot;		/* of the map */
	bool data;
	u32 permille;		/* of the picture that moves */
	u32 renewals;		/* of the background */
};

/* What only a created channel needs */
struct veu_buffers {
	struct veu_pic pics[VEU_PICS];
	struct veu_frame frames[VEU_FRAMES];
	struct {
		u32 len;
		u8 data[VEU_USER_DATA_LEN];
	} user_data[VEU_USER_DATA];
	u8 header[4096];
	u32 job[0x3ac / 4];
	u8 roi_map[VEU_MAX_BLOCKS];
	u8 classes[2][VEU_MAX_BLOCKS];	/* of this picture and the last one */
	u32 sizes[VEU_RATE_PICS];
};

struct veu_chn {
	u32 id;
	/*
	 * Held while a picture is coded, and by all calls that change the
	 * channel. The spin lock is inside it.
	 */
	struct mutex mutex;
	wait_queue_head_t wait;
	u32 files;		/* bound to this channel, under veu_mutex */

	/* Memory from libmpi */
	struct veu_mem *mem;
	u32 mem_w, mem_h;
	u32 mem_mode;
	bool mem_smart;

	struct veu_attr attr;
	struct veu_layout layout;
	struct veu_buffers *buf;
	u32 static_off;		/* of the stream buffer in the common memory */

	/* Settings; coding reads them with the mutex held */
	struct vrc rc;
	struct veu_roi roi[VEU_ROIS];
	struct veu_dblk dblk;
	struct veu_ref ref;
	struct veu_super super;
	struct veu_refresh refresh;
	struct veu_vui_h264 vui_h264;
	struct veu_vui_h265 vui_h265;
	u32 max_frames;
	u32 priority;
	bool force_intra;
	bool smart;

	/* Coding */
	u32 cur_w, cur_h;	/* of the last picture, in whole blocks */
	u32 n;			/* of the next picture in the GOP */
	u32 frame_num;		/* H.264 */
	u32 inner;		/* references of the second level in this group */
	u32 m;			/* smart: since the last I or refresh picture */
	struct veu_place base, last;
	u32 last_len[3];	/* by enum vrc_type */
	/* The background */
	struct veu_ask ask;
	bool bg_data;		/* for this picture */
	bool renewals_known;
	u32 renewals;		/* when the last I picture was coded */
	u32 map_now;		/* which one of buf->classes */
	u32 ctu_key;		/* what the CTU table says, 0: unknown */
	u32 last_qp;
	u32 last_format;
	struct veu_counters count;
	struct veu_times in, out;
	u32 size_pos, size_cnt;
	u64 size_sum;

	/* The queues, and who may use them */
	spinlock_t lock;
	bool created;
	bool started;
	u32 pic_head, pic_cnt;
	u32 user_head, user_cnt;
	struct veu_mem *strm_mem;	/* where the stream buffer is */
	struct veu_strm strm;
};

/* Memory that all channels share */
struct veu_common {
	struct veu_mem *mem;
	bool known;		/* the size was asked for, for these codecs: */
	bool asked_h265;
	bool only_h265;
	bool in_common;		/* the stream buffers, too */
};

#define VEU_ENTROPY_SIZE	0x80000

extern struct veu_chn veu_chns[VEU_MAX_CHN];
extern u32 veu_max_chn;
extern struct veu_common veu_common;
/* Of the common memory, opening and closing; taken before a channel's mutex */
extern struct mutex veu_mutex;

static inline u32 veu_ctu_cols(u32 w)
{
	return DIV_ROUND_UP(w, 64);
}

/* veu_chn.c */
void veu_chn_setup(void);
void veu_chn_destroy(u32 chn);
void veu_chn_drop_all(void);
long veu_chn_ioctl(struct file *file, u32 chn, unsigned int cmd, unsigned long arg);
long veu_mem_ioctl(unsigned int cmd, unsigned long arg);
struct veu_mem *veu_mem_get(struct veu_mem *m);
void veu_mem_put(struct veu_mem *m);	/* may sleep */
/* From another module; does not sleep */
int veu_receive(u32 dev, u32 chn, u32 block, u32 type, void *data);
void veu_layout(struct veu_layout *l, u32 w, u32 h, bool two_planes, u32 buf_size);

/* veu_strm.c: with the channel's spin lock held */
void veu_strm_reset(struct veu_strm *s);
/* The largest free piece that is long enough: 0 if there is none */
u32 veu_strm_room(struct veu_strm *s, u32 least, u32 good, u32 *off);
void veu_strm_add(struct veu_strm *s, const struct veu_frame *f);
struct veu_frame *veu_strm_oldest(struct veu_strm *s);
bool veu_strm_release(struct veu_strm *s);
u32 veu_strm_used(const struct veu_strm *s);

/* veu_ps.c: parameter sets and SEI, with start codes. The length, or 0. */
u32 veu_put_headers(struct veu_chn *c, const struct veu_pic *pic, u8 *buf,
		    u32 size, struct veu_frame *f);
u32 veu_put_sei(bool h265, const u8 *data, u32 len, u8 *buf, u32 size);

/* veu_job.c */
void veu_order(struct veu_chn *c, enum vrc_type type, struct veu_order *o);
void veu_order_done(struct veu_chn *c, const struct veu_order *o);
int veu_job(struct veu_chn *c, const struct veu_pic *pic, const struct veu_order *o,
	    u32 qp, u32 strm_off, u32 header, u32 room);

/* veu_enc.c */
int veu_enc_start(void);
void veu_enc_stop(void);
void veu_enc_wake(void);
/* Give a picture back to whom it came from */
void veu_pic_put(const struct veu_pic *pic);

/* veu_hw.c */
struct veu_result {
	u32 units;		/* of 16 bytes, after the headers */
	u32 padding;
	bool overflow;
	u32 doubt;
	struct veu_stats stats;
};

enum veu_tables { VEU_TABLES_NONE, VEU_TABLES_H264, VEU_TABLES_H265_I, VEU_TABLES_H265_P };

struct platform_device;
int veu_hw_probe(struct platform_device *pdev);
int veu_hw_start(void);
void veu_hw_stop(void);
bool veu_hw_busy(u32 *chn, u32 *us);
void veu_hw_tables(enum veu_tables lambda, u32 cols, u32 qp_min, u32 qp_max);
/* Code a picture: 0, or -ETIMEDOUT after which the block has been reset */
int veu_hw_run(u32 chn, const u32 *job, bool h265, const struct veu_mem *mem,
	       const struct veu_strm *strm, struct veu_result *res);

/* veu_smart.c: the background model, and what comes from it */
void veu_smart_ask(struct veu_chn *c, u64 pts, u32 *moving, u32 *still);
enum vrc_type veu_smart_type(struct veu_chn *c);
void veu_smart_done(struct veu_chn *c, bool intra);
void veu_smart_classes(const struct veu_chn *c, const u8 *map, u32 col, u32 row, u8 cls[21]);
u32 veu_smart_qp(s32 qp, u32 cls);

/* veu_proc.c */
int veu_proc_show(struct seq_file *m, void *v);

#endif
