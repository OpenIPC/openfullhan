/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Sound on Molchip FY01: /dev/i2s-0 to -3 and what /proc/umap shows of it.
 *
 * libmpi does the work of AI, AO, AENC and ADEC. It hands this driver buffers
 * in media memory, to fill (AI) or to play (AO).
 */
#ifndef __I2S_H__
#define __I2S_H__

#include <linux/cdev.h>
#include <linux/clk.h>
#include <linux/interrupt.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/regmap.h>
#include <linux/seq_file.h>
#include <linux/wait.h>
#include <linux/workqueue.h>

#include "media-mem.h"

#define I2S_DEVS	4
#define I2S_MAX_CHN	20
#define I2S_MAX_BUFS	64	/* a queue's, with the one in use */
#define I2S_NODES	3
#define I2S_MAX_PERIOD	0x6400u

enum { I2S_CMD_WIDTH, I2S_CMD_CLK };
enum { I2S_MODE_IDLE, I2S_MODE_RX, I2S_MODE_TX };
enum { I2S_FMT_MIX, I2S_FMT_CHN };

/* ---- the ioctls, as in the SDK's fy_comm_aio.h ---- */

struct i2s_param {
	u32 size;		/* never read */
	union {
		u32 val;	/* rate, period, volume steps */
		u8 val8;	/* the others */
	};
};

struct i2s_user_mix_buf {
	u32 size;
	u32 phys;
};

struct i2s_user_chn_buf {
	u8 chn;
	u32 size;
	u32 phys;
};

struct i2s_time_stamp {
	u32 chn;
	u32 pad;
	u32 state;		/* 1: a buffer is full */
	u32 phys;
	u64 pts;
};

struct i2s_info {
	s32 id;
	u32 mclk;
	u32 fs;
	u8 chn_num;
	u8 chn_width;
	u8 slave;
	u8 started;
	u32 bus_width;
	u8 clk_div;
	u8 mode;
	u8 format;
	u32 node;
	u32 cur_size;
	u32 buf_size;
	u32 need_buf;
	/* i2s.ko gives the kernel's addresses; these are physical */
	u32 chn_ptr[I2S_MAX_CHN];
	u32 chn_buf[I2S_MAX_CHN];
	u32 mix_ptr;
	u32 mix_buf;
	u32 chn_bytes;
	u32 bus_bytes;
};

#define I2S_IOC_SET_FS		_IOW('A', 0, struct i2s_param)
#define I2S_IOC_SET_CHN_NUM	_IOW('A', 1, struct i2s_param)
#define I2S_IOC_SET_CHN_WIDTH	_IOW('A', 2, struct i2s_param)
#define I2S_IOC_SET_CMD		_IOW('A', 3, struct i2s_param)
#define I2S_IOC_SET_SLAVE	_IOW('A', 4, struct i2s_param)
#define I2S_IOC_SET_MODE	_IOW('A', 5, struct i2s_param)
#define I2S_IOC_START		_IOW('A', 6, struct i2s_param)
#define I2S_IOC_SET_FORMAT	_IOW('A', 7, struct i2s_param)
#define I2S_IOC_SOFT_RESET	_IOW('A', 8, struct i2s_param)
#define I2S_IOC_ENQUEUE		_IOW('A', 9, struct i2s_param)
#define I2S_IOC_GET_INFO	_IOR('A', 10, struct i2s_info)
#define I2S_IOC_FLUSH		_IOW('A', 11, struct i2s_param)
#define I2S_IOC_SET_PERIOD	_IOW('A', 12, struct i2s_param)
#define I2S_IOC_GET_TIME_STAMP	_IOW('A', 13, struct i2s_time_stamp)
#define I2S_IOC_SET_VOLUME	_IOW('A', 14, struct i2s_param)
#define I2S_IOC_AENC_ADEC_INFO	_IOW('A', 16, u32)
#define I2S_IOC_CHN_INFO	_IOR('x', 40, u32)

/* ---- what /proc/umap shows; libmpi fills most of it in ---- */

#define I2S_INFO_CHNS		16
#define AENC_MAX_CHN		32
#define ADEC_MAX_CHN		32

struct umap_chn {
	u32 enabled;
	u32 need_buf;
	u32 rsv0;
	u32 phys;
	u32 frm_num;
	u32 frm_size;
	u32 rsv1[8];
	u32 resample;
	u32 rsv2[2];
	u32 rate;
	u32 flags;		/* [7:0] resampling, then VQE's switches */
#define UMAP_VQE		BIT(8)
#define UMAP_ANR		BIT(9)
#define UMAP_AGC		BIT(10)
#define UMAP_AEC		BIT(11)
	u32 vqe_rate;
	u32 anr[2];
	u32 agc[3];
	u32 aec[2];
	u32 rsv3[6];
};

struct umap_dev {
	u32 dma_phys;
	u32 mclk;
	u32 clk_div;
	u32 fs;
	u32 chn_num;
	u32 chn_width;
	u32 slave;
	u32 mode;
	u32 format;
	u32 period;
	struct umap_chn chn[I2S_INFO_CHNS];
};

struct umap_aenc {
	u32 enabled;
	u32 type;
	u32 frm_cnt;
	u32 frm_size;
	u32 enc_size;
	u32 fs;
	u32 chn_width;
	u32 track;
	u32 data;
};

struct umap_adec {
	u32 enabled;		/* and bound, in the high half */
	u32 type;
	u32 frm_cnt;
	u32 frm_size;
	u32 fs;
	u32 chn_width;
	u32 mode;
	u32 aac_size;
	u32 pool_size;
	u32 cached;
	u32 rd;
	u32 wt;
	u32 last_wt;
	u32 get;
	u32 last_get;
};

int i2s_umap_init(void);
void i2s_umap_exit(void);
/* Lock what a device shows, to change it */
struct umap_dev *i2s_umap_get(int id);
void i2s_umap_put(void);
/* libmpi's tables, from user space */
int i2s_umap_set_chns(int id, const void __user *arg);
int i2s_umap_set_codec(int id, const void __user *arg);

/* ---- devices ---- */

struct i2s_buf {
	struct list_head list;
	u32 phys;
	u32 size;
	fyl_mmb_t *mmb;		/* held until the buffer is done */
	u8 *virt;
	u32 pos;		/* bytes filled or played */
	u64 pts;
};

struct i2s_stamp {
	u32 phys;
	u64 pts;
};

struct i2s_queue {
	struct list_head idle;
	u32 count;
	struct i2s_buf *cur;
	/* full buffers' time stamps; the oldest is lost when nobody reads */
	struct i2s_stamp stamp[I2S_MAX_BUFS];
	u32 first, stamps;
};

struct i2s_dev {
	struct device *dev;
	void __iomem *base;
	u32 phys;
	int id;
	struct clk *clk, *apb_clk, *top_clk;
	struct regmap *apb;
	struct cdev cdev;
	dev_t devt;

	struct mutex mutex;	/* the ioctls */
	int users;
	bool running;
	bool shared;		/* the clocks' pins, with another I2S */
	u32 mclk;
	u32 fs;
	u32 period;
	u8 slave;

	spinlock_t lock;	/* what the tasklet uses, from here on */
	u8 chn_num;
	u8 chn_width;
	u8 mode;
	u8 format;
	u32 run_period;		/* the period the DMA runs with */
	struct i2s_queue mix;
	struct i2s_queue chn[I2S_MAX_CHN];
	struct list_head done;	/* buffers to unmap */
	u32 vol_steps, vol_step;

	/* the ring that the hardware reads or writes */
	u8 *ring;
	dma_addr_t ring_dma;
	bool dirty[I2S_NODES];
	u32 node;		/* the next to come from the hardware */
	atomic_t periods;	/* gone by, and not looked at yet */

	struct tasklet_struct tasklet;
	struct work_struct unmap_work;
	wait_queue_head_t wait;
	atomic_t events;
};

static inline u32 i2s_chn_bytes(const struct i2s_dev *i2s)
{
	return i2s->chn_width / 8;
}

static inline u32 i2s_bus_width(const struct i2s_dev *i2s)
{
	return i2s->chn_num * i2s->chn_width;
}

/* Bytes that a buffer gets from one period */
static inline u32 i2s_step(const struct i2s_dev *i2s, u32 period)
{
	return i2s->format == I2S_FMT_CHN ? period / i2s->chn_num : period;
}

/* i2s_buf.c */
void i2s_buf_init(struct i2s_dev *i2s);
int i2s_buf_enqueue(struct i2s_dev *i2s, u32 chn, u32 phys, u32 size);
void i2s_buf_flush(struct i2s_dev *i2s);
int i2s_buf_time_stamp(struct i2s_dev *i2s, struct i2s_time_stamp *ts);
void i2s_buf_info(struct i2s_dev *i2s, struct i2s_info *info);

/* i2s_dma.c */
int i2s_dma_init(void);
void i2s_dma_exit(void);
void i2s_dma_add(struct i2s_dev *i2s);
void i2s_dma_del(struct i2s_dev *i2s);
int i2s_dma_start(struct i2s_dev *i2s);
void i2s_dma_stop(struct i2s_dev *i2s);

/* i2s_ioctl.c */
extern const struct file_operations i2s_fops;
int i2s_hw_reset(struct i2s_dev *i2s);
void i2s_hw_init(struct i2s_dev *i2s);
void i2s_stop(struct i2s_dev *i2s);

#endif
