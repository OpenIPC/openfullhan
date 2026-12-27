// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fullhan FH8626V100 scaler (VPU): three outputs of the image processor
 *
 * The register meanings come from Difan Zhang's Linux 4.19 driver for the
 * block.
 *
 * Copyright (C) 2026 Difan Zhang
 * Copyright (C) 2026 OpenIPC
 */

#include <linux/bitfield.h>
#include <linux/io.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#include "fh_media.h"
#include "vpu-scaler.h"

#define VPU_ENABLE		0x2c
#define VPU_ENABLE_IDLE		0x1401d	/* linear, no overlays, closed */
#define VPU_IN_WIDTH(c)		(0x628 + (c) * 0x28)
#define VPU_IN_HEIGHT(c)	(0x630 + (c) * 0x28)
#define VPU_OUT_WIDTH(c)	(0x62c + (c) * 0x28)
#define VPU_OUT_HEIGHT(c)	(0x634 + (c) * 0x28)
#define VPU_STEP_X(c)		(0x678 + (c) * 0x10)
#define VPU_STEP_Y(c)		(0x680 + (c) * 0x10)
#define VPU_CH2_OUT_SIZE	0x958
#define VPU_CH2_RATIO_X		0x964
#define VPU_CH2_RATIO_Y		0x968
#define VPU_MEAN_CFG		0x96c
#define VPU_MEAN_CFG_BLOCK	GENMASK(2, 1)
#define VPU_MEAN_BLOCK_8	1
#define VPU_MEAN_ADDR		0x970
#define VPU_MEAN_STRIDE		0x974
#define VPU_CH0_LINE_CFG	0x99c
#define VPU_ADDR_Y(c)		(0x9ac + (c) * 0xc)
#define VPU_ADDR_C(c)		(0x9b0 + (c) * 0xc)
#define VPU_STRIDE(c)		(0x9b4 + (c) * 0xc)
#define VPU_SCALER(c, n)	(0x1600 + ((c) * 4 + (n)) * 0x200)

/* The overlay in front of the channels, group 0 of the logo windows */
#define VPU_ENABLE_OSD_OFF	BIT(0)
#define VPU_OSD_CTRL		0x610
#define VPU_OSD_CTRL_16BPP	(4 << 24)
#define VPU_OSD_CTRL_ENABLE	BIT(30)
#define VPU_OSD_FORMAT		0x614
#define VPU_OSD_FORMAT_ALPHA	GENMASK(23, 16)
#define VPU_OSD_FORMAT_1555	(2 << 24)
#define VPU_OSD_FORMAT_GLOBAL	BIT(28)		/* use the alpha above */
#define VPU_OSD_ADDR		0x618
#define VPU_OSD_SIZE		0x61c
#define VPU_OSD_POS		0x620

#define VPU_MAX_WIDTH		1920
#define VPU_MAX_HEIGHT		1088
#define VPU_CLOSE_MS		1000
#define VPU_OSD_MS		250

/* The bits a channel is opened and closed with */
static const struct {
	u32 mask, open, closed;
} vpu_enable[FH_VPU_CHANNELS] = {
	{ GENMASK(7, 5) | BIT(14) | BIT(15) | BIT(17),
	  GENMASK(7, 5) | BIT(15) | BIT(17), BIT(14) },
	{ GENMASK(10, 8) | BIT(18), GENMASK(10, 8) | BIT(18), 0 },
	/* Fed by channel 1's path, which so stays open */
	{ GENMASK(10, 8) | GENMASK(13, 11) | BIT(19),
	  GENMASK(10, 8) | GENMASK(13, 11) | BIT(19), 0 },
};

enum vpu_buf_state { BUF_FREE, BUF_HW, BUF_READY, BUF_USER };

struct vpu_buf {
	struct fh_media_mem *mem;
	enum vpu_buf_state state;
	u32 sequence;
	u64 time_us;
};

enum vpu_run { VPU_IDLE, VPU_RUN, VPU_CLOSE, VPU_CLOSING };

struct vpu_channel {
	struct fh_media_file *owner;
	unsigned int width, height, stride, rows;
	unsigned int num;
	struct vpu_buf buf[FH_VPU_MAX_BUFFERS];
	struct fh_media_mem *mean;
	enum vpu_run run;
	/* The buffer being written and the one for the next picture */
	int cur, next;
	/* A picture was cut short and may go on when the input does */
	bool cut;
	u32 sequence;
};

struct vpu_osd {
	struct fh_media_file *owner;
	struct fh_vpu_osd cfg;
	/* One is shown, the other written */
	struct fh_media_mem *mem[2];
	unsigned int cur;
	/* The number of picture starts at the last change */
	u32 since;
};

struct fh_vpu {
	struct fh_media *media;
	/* Configuration, and what must not change under a start or stop */
	struct mutex lock;
	/* The channels against the interrupt */
	spinlock_t irqlock;
	wait_queue_head_t wait;
	unsigned int width, height;
	bool running;
	u32 starts;
	struct vpu_channel ch[FH_VPU_CHANNELS];
	struct vpu_osd osd;
};

static void __iomem *vpu_regs(struct fh_vpu *vpu)
{
	return fh_isp_regs(vpu->media->isp);
}

static void vpu_set_enable(struct fh_vpu *vpu, unsigned int c, bool open)
{
	void __iomem *reg = vpu_regs(vpu) + VPU_ENABLE;
	u32 val = readl(reg);

	if (open) {
		val &= ~vpu_enable[c].mask;
		val |= vpu_enable[c].open;
	} else {
		/* The path stays: channel 2 may use channel 1's */
		val &= ~(BIT(17 + c) | (c ? 0 : BIT(15)));
		val |= vpu_enable[c].closed;
	}
	writel(val, reg);
}

static void vpu_set_next(struct fh_vpu *vpu, unsigned int c, int next)
{
	struct vpu_channel *ch = &vpu->ch[c];
	dma_addr_t luma = ch->buf[next].mem->dma;

	ch->next = next;
	ch->buf[next].state = BUF_HW;
	writel(luma, vpu_regs(vpu) + VPU_ADDR_Y(c));
	writel(luma + ch->stride * ch->rows, vpu_regs(vpu) + VPU_ADDR_C(c));
}

/*
 * A free buffer, or else the oldest one nobody has taken. With neither the
 * current one is written again, and the picture in it lost.
 */
static int vpu_pick(struct vpu_channel *ch)
{
	int i, best = -1;

	for (i = 0; i < ch->num; i++) {
		if (ch->buf[i].state == BUF_FREE)
			return i;
		if (ch->buf[i].state == BUF_READY &&
		    (best < 0 || (s32)(ch->buf[i].sequence -
				       ch->buf[best].sequence) < 0))
			best = i;
	}

	return best < 0 ? ch->cur : best;
}

static void vpu_picture_end(struct vpu_channel *ch)
{
	struct vpu_buf *buf;

	if (ch->cur < 0)
		return;

	buf = &ch->buf[ch->cur];
	if (ch->cur != ch->next) {
		buf->state = BUF_READY;
		buf->sequence = ch->sequence;
		buf->time_us = ktime_to_us(ktime_get());
	}
	ch->sequence++;
	ch->cur = -1;
}

/* The addresses written now are those of the picture after this one */
static void vpu_picture_start(struct fh_vpu *vpu, unsigned int c)
{
	struct vpu_channel *ch = &vpu->ch[c];

	/* An end that was not reported */
	vpu_picture_end(ch);

	if (ch->run == VPU_CLOSING) {
		ch->run = VPU_IDLE;
		return;
	}

	ch->cur = ch->next;
	if (ch->run == VPU_CLOSE) {
		vpu_set_enable(vpu, c, false);
		ch->run = VPU_CLOSING;
		ch->next = -1;
		return;
	}
	vpu_set_next(vpu, c, vpu_pick(ch));
}

void fh_vpu_irq(struct fh_vpu *vpu, bool start, bool end)
{
	unsigned int c;

	if (!start && !end)
		return;

	spin_lock(&vpu->irqlock);
	if (start)
		WRITE_ONCE(vpu->starts, vpu->starts + 1);
	for (c = 0; c < FH_VPU_CHANNELS; c++) {
		if (vpu->ch[c].run == VPU_IDLE)
			continue;
		if (end)
			vpu_picture_end(&vpu->ch[c]);
		if (start)
			vpu_picture_start(vpu, c);
	}
	spin_unlock(&vpu->irqlock);
	wake_up_all(&vpu->wait);
}

static void vpu_geometry(struct fh_vpu *vpu, unsigned int c)
{
	struct vpu_channel *ch = &vpu->ch[c], *src = &vpu->ch[1];
	void __iomem *regs = vpu_regs(vpu);
	u32 step, val;

	writel(ch->stride | ch->stride << 16, regs + VPU_STRIDE(c));

	if (c == 2) {
		writel((ch->width - 1) | (ch->height - 1) << 16,
		       regs + VPU_CH2_OUT_SIZE);
		writel(div_u64((u64)src->width << 23, ch->width),
		       regs + VPU_CH2_RATIO_X);
		writel(div_u64((u64)src->height << 23, ch->height),
		       regs + VPU_CH2_RATIO_Y);
		return;
	}

	writel(ch->width - 1, regs + VPU_OUT_WIDTH(c));
	writel(ch->height - 1, regs + VPU_OUT_HEIGHT(c));
	step = DIV_ROUND_CLOSEST_ULL((u64)vpu->width << 20, ch->width);
	writel(step, regs + VPU_STEP_X(c));
	writel(step, regs + VPU_STEP_X(c) + 4);
	step = DIV_ROUND_CLOSEST_ULL((u64)vpu->height << 20, ch->height);
	writel(step, regs + VPU_STEP_Y(c));
	writel(step, regs + VPU_STEP_Y(c) + 4);
	if (c)
		return;

	writel(((ch->stride >> 4) + 7) & 0xfff8, regs + VPU_CH0_LINE_CFG);
	/* Channel 0 writes the means of its 8x8 blocks whether read or not */
	val = readl(regs + VPU_MEAN_CFG) & ~VPU_MEAN_CFG_BLOCK;
	writel(val | FIELD_PREP(VPU_MEAN_CFG_BLOCK, VPU_MEAN_BLOCK_8),
	       regs + VPU_MEAN_CFG);
	writel(ch->width / 8, regs + VPU_MEAN_STRIDE);
	writel(ch->mean->dma, regs + VPU_MEAN_ADDR);
}

static void vpu_open(struct fh_vpu *vpu, unsigned int c)
{
	struct vpu_channel *ch = &vpu->ch[c];
	unsigned long flags;

	vpu_geometry(vpu, c);
	spin_lock_irqsave(&vpu->irqlock, flags);
	ch->cur = -1;
	vpu_set_next(vpu, c, vpu_pick(ch));
	ch->run = VPU_RUN;
	vpu_set_enable(vpu, c, true);
	spin_unlock_irqrestore(&vpu->irqlock, flags);
}

/* Ask for the end of the channels in the mask and wait until it is there */
static void vpu_close(struct fh_vpu *vpu, unsigned int mask)
{
	unsigned long flags;
	unsigned int c;
	int i;

	spin_lock_irqsave(&vpu->irqlock, flags);
	for (c = 0; c < FH_VPU_CHANNELS; c++)
		if (vpu->ch[c].run == VPU_RUN && (mask & BIT(c)))
			vpu->ch[c].run = VPU_CLOSE;
	spin_unlock_irqrestore(&vpu->irqlock, flags);

	for (c = 0; c < FH_VPU_CHANNELS; c++) {
		struct vpu_channel *ch = &vpu->ch[c];

		if (!(mask & BIT(c)) || READ_ONCE(ch->run) == VPU_IDLE)
			continue;
		if (!wait_event_timeout(vpu->wait,
					READ_ONCE(ch->run) == VPU_IDLE,
					msecs_to_jiffies(VPU_CLOSE_MS)))
			ch->cut = true;

		spin_lock_irqsave(&vpu->irqlock, flags);
		ch->run = VPU_IDLE;
		vpu_set_enable(vpu, c, false);
		for (i = 0; i < ch->num; i++)
			if (ch->buf[i].state == BUF_HW)
				ch->buf[i].state = BUF_FREE;
		spin_unlock_irqrestore(&vpu->irqlock, flags);
	}
}

static void vpu_channel_free(struct fh_vpu *vpu, struct vpu_channel *ch)
{
	unsigned long flags;
	unsigned int i, num;

	spin_lock_irqsave(&vpu->irqlock, flags);
	num = ch->num;
	ch->num = 0;
	ch->owner = NULL;
	spin_unlock_irqrestore(&vpu->irqlock, flags);
	wake_up_all(&vpu->wait);

	/*
	 * A picture the sensor stopped in the middle of goes on to the same
	 * address when the input is next opened: keep that memory for good.
	 */
	if (ch->cut)
		dev_warn(vpu->media->dev, "scaler stopped inside a picture\n");
	for (i = 0; i < num; i++) {
		if (!ch->buf[i].mem)
			continue;
		ch->buf[i].mem->owner = NULL;
		if (!ch->cut)
			fh_media_put(ch->buf[i].mem);
		ch->buf[i].mem = NULL;
	}
	if (ch->mean) {
		ch->mean->owner = NULL;
		if (!ch->cut)
			fh_media_put(ch->mean);
		ch->mean = NULL;
	}
	ch->cut = false;
}

static void vpu_osd_enable(struct fh_vpu *vpu, bool on)
{
	void __iomem *reg = vpu_regs(vpu) + VPU_ENABLE;
	unsigned long flags;
	u32 val;

	spin_lock_irqsave(&vpu->irqlock, flags);
	val = readl(reg) & ~VPU_ENABLE_OSD_OFF;
	writel(on ? val : val | VPU_ENABLE_OSD_OFF, reg);
	spin_unlock_irqrestore(&vpu->irqlock, flags);
}

static unsigned int vpu_osd_stride(const struct fh_vpu_osd *cfg)
{
	return ALIGN(cfg->width * 2, 8);
}

static void vpu_osd_program(struct fh_vpu *vpu)
{
	const struct fh_vpu_osd *cfg = &vpu->osd.cfg;
	void __iomem *regs = vpu_regs(vpu);
	unsigned int x, y, w, h;

	x = cfg->x * vpu->width / cfg->pic_width & ~1;
	y = cfg->y * vpu->height / cfg->pic_height & ~1;
	if (x >= vpu->width || y >= vpu->height)
		return;
	w = min(cfg->width, vpu->width - x);
	h = min(cfg->height, vpu->height - y);

	writel(vpu->osd.mem[vpu->osd.cur]->dma, regs + VPU_OSD_ADDR);
	writel((w - 1) | (h - 1) << 16, regs + VPU_OSD_SIZE);
	writel(x / 2 | (y / 2) << 16, regs + VPU_OSD_POS);
	writel(FIELD_PREP(VPU_OSD_FORMAT_ALPHA, cfg->alpha) |
	       VPU_OSD_FORMAT_1555 | VPU_OSD_FORMAT_GLOBAL,
	       regs + VPU_OSD_FORMAT);
	writel(vpu_osd_stride(cfg) | VPU_OSD_CTRL_16BPP | VPU_OSD_CTRL_ENABLE,
	       regs + VPU_OSD_CTRL);
	vpu_osd_enable(vpu, true);
}

/*
 * What was shown before the last change is read until the second picture
 * start after it. It is only read: without pictures there is no harm in
 * going on.
 */
static void vpu_osd_wait(struct fh_vpu *vpu)
{
	if (vpu->running)
		wait_event_timeout(vpu->wait, READ_ONCE(vpu->starts) -
				   vpu->osd.since >= 2,
				   msecs_to_jiffies(VPU_OSD_MS));
}

static void vpu_osd_off(struct fh_vpu *vpu)
{
	struct vpu_osd *osd = &vpu->osd;
	int i;

	if (!osd->owner)
		return;

	if (vpu->running) {
		vpu_osd_enable(vpu, false);
		writel(0, vpu_regs(vpu) + VPU_OSD_CTRL);
		osd->since = READ_ONCE(vpu->starts);
		vpu_osd_wait(vpu);
	}
	for (i = 0; i < ARRAY_SIZE(osd->mem); i++) {
		if (!osd->mem[i])
			continue;
		osd->mem[i]->owner = NULL;
		fh_media_put(osd->mem[i]);
	}
	memset(osd, 0, sizeof(*osd));
}

static int vpu_osd_alloc(struct fh_media_file *file, struct fh_vpu *vpu,
			 const struct fh_vpu_osd *cfg)
{
	struct vpu_osd *osd = &vpu->osd;
	struct fh_media_mem *mem;
	int i;

	osd->owner = file;
	osd->since = READ_ONCE(vpu->starts) - 2;
	for (i = 0; i < ARRAY_SIZE(osd->mem); i++) {
		mem = fh_media_alloc(file, vpu_osd_stride(cfg) * cfg->height);
		if (IS_ERR(mem))
			return PTR_ERR(mem);
		osd->mem[i] = mem;
	}

	return 0;
}

static int fh_vpu_osd(struct fh_media_file *file, void __user *arg)
{
	struct fh_vpu *vpu = file->media->vpu;
	struct vpu_osd *osd = &vpu->osd;
	const u8 __user *data;
	struct fh_vpu_osd cfg;
	unsigned int line;
	bool same;
	int ret;
	u8 *dst;

	if (copy_from_user(&cfg, arg, sizeof(cfg)))
		return -EFAULT;
	if (osd->owner && osd->owner != file)
		return -EBUSY;
	if (!cfg.width) {
		vpu_osd_off(vpu);
		return 0;
	}
	if (cfg.width > VPU_MAX_WIDTH || cfg.width % 2 || !cfg.height ||
	    cfg.height > VPU_MAX_HEIGHT || cfg.x % 2 || cfg.y % 2 ||
	    cfg.x >= cfg.pic_width || cfg.pic_width > SZ_8K ||
	    cfg.y >= cfg.pic_height || cfg.pic_height > SZ_8K ||
	    cfg.alpha > 255 || cfg.reserved)
		return -EINVAL;

	data = u64_to_user_ptr(cfg.data);
	cfg.data = 0;
	same = osd->owner && !memcmp(&cfg, &osd->cfg, sizeof(cfg));
	if (!same) {
		vpu_osd_off(vpu);
		ret = vpu_osd_alloc(file, vpu, &cfg);
		if (ret)
			goto off;
	}

	vpu_osd_wait(vpu);
	dst = osd->mem[!osd->cur]->cpu;
	for (line = 0; line < cfg.height; line++) {
		if (copy_from_user(dst + line * vpu_osd_stride(&cfg),
				   data + line * cfg.width * 2,
				   cfg.width * 2)) {
			ret = -EFAULT;
			goto off;
		}
	}

	osd->cur = !osd->cur;
	osd->cfg = cfg;
	if (!vpu->running)
		return 0;
	if (same)
		writel(osd->mem[osd->cur]->dma, vpu_regs(vpu) + VPU_OSD_ADDR);
	else
		vpu_osd_program(vpu);
	osd->since = READ_ONCE(vpu->starts);

	return 0;

off:
	vpu_osd_off(vpu);
	return ret;
}

/* A plane of channel 0's block means; what the picture lacks is black */
int fh_vpu_means(struct fh_vpu *vpu, u8 *dst, unsigned int width,
		 unsigned int height)
{
	struct vpu_channel *ch = &vpu->ch[0];
	unsigned int cols, rows, y;
	int ret = -ENODATA;

	mutex_lock(&vpu->lock);
	if (vpu->running && ch->num && READ_ONCE(ch->sequence)) {
		cols = min(width, ch->width / 8);
		rows = min(height, ch->height / 8);
		memset(dst, 0, width * height);
		for (y = 0; y < rows; y++)
			memcpy(dst + y * width,
			       ch->mean->cpu + y * (ch->width / 8), cols);
		ret = 0;
	}
	mutex_unlock(&vpu->lock);

	return ret;
}

static int fh_vpu_mean(struct fh_vpu *vpu, void __user *arg)
{
	struct vpu_channel *ch = &vpu->ch[0];
	struct fh_vpu_mean mean;

	if (copy_from_user(&mean, arg, sizeof(mean)))
		return -EFAULT;
	if (!vpu->running || !ch->num || !READ_ONCE(ch->sequence))
		return -ENODATA;

	mean.width = ch->width / 8;
	mean.height = ch->height / 8;
	mean.sequence = READ_ONCE(ch->sequence);
	if (mean.size < mean.width * mean.height)
		return -ENOSPC;
	if (copy_to_user(u64_to_user_ptr(mean.data), ch->mean->cpu,
			 mean.width * mean.height))
		return -EFAULT;

	return copy_to_user(arg, &mean, sizeof(mean)) ? -EFAULT : 0;
}

void fh_vpu_show(struct fh_vpu *vpu, struct seq_file *s)
{
	const struct fh_vpu_osd *osd = &vpu->osd.cfg;
	int c;

	mutex_lock(&vpu->lock);
	seq_printf(s, "input: %ux%u, %s, %u pictures\n", vpu->width,
		   vpu->height, vpu->running ? "running" : "stopped",
		   READ_ONCE(vpu->starts));
	for (c = 0; c < FH_VPU_CHANNELS; c++)
		if (vpu->ch[c].num)
			seq_printf(s, "channel %d: %ux%u, %u buffers, %u pictures\n",
				   c, vpu->ch[c].width, vpu->ch[c].height,
				   vpu->ch[c].num,
				   READ_ONCE(vpu->ch[c].sequence));
	if (vpu->osd.owner)
		seq_printf(s, "overlay: %ux%u at %u,%u of %ux%u\n",
			   osd->width, osd->height, osd->x, osd->y,
			   osd->pic_width, osd->pic_height);
	mutex_unlock(&vpu->lock);
}

/* The registers all channels share, then the channels there are */
int fh_vpu_resume(struct fh_vpu *vpu)
{
	static const u16 zero[] = {
		0x600, 0x608, 0x610, 0x618, 0x638, 0x63c, 0x640, 0x644,
		0x648, 0x64c, 0x6b8, 0x6c0, 0x70c, 0x714, 0x760, 0x768,
		0x7b4, 0x7bc, 0x808, 0x810, 0x85c, 0x864, 0x8b0, 0x8b8,
		0x904, 0x90c, 0x95c, 0x960, 0x998, 0x9ac, 0x9b0, 0x9b8,
		0x9bc, 0x9c4, 0x9c8, 0x9e0, 0x9e4, 0x9fc, 0xa00,
	};
	void __iomem *regs = vpu_regs(vpu);
	unsigned int c, i, n;

	mutex_lock(&vpu->lock);
	if (!vpu->width) {
		mutex_unlock(&vpu->lock);
		return -EINVAL;
	}

	writel(VPU_ENABLE_IDLE, regs + VPU_ENABLE);
	for (i = 0; i < ARRAY_SIZE(zero); i++)
		writel(0, regs + zero[i]);
	writel(0x88, regs + 0x624);
	for (c = 0; c < 2; c++) {
		writel((vpu->width / 2 - 1) << 16 | (vpu->width - 1),
		       regs + VPU_IN_WIDTH(c));
		writel((vpu->height - 1) * 0x10001, regs + VPU_IN_HEIGHT(c));
		for (n = 0; n < 4; n++)
			for (i = 0; i < ARRAY_SIZE(vpu_scaler); i++)
				writel(vpu_scaler[i],
				       regs + VPU_SCALER(c, n) + i * 4);
	}
	writel(readl(regs + 0x698) & ~BIT(0), regs + 0x698);
	writel(100, regs + 0x9ec);
	if (vpu->osd.owner)
		vpu_osd_program(vpu);

	for (c = 0; c < FH_VPU_CHANNELS; c++)
		if (vpu->ch[c].num)
			vpu_open(vpu, c);
	vpu->running = true;
	mutex_unlock(&vpu->lock);

	return 0;
}

void fh_vpu_suspend(struct fh_vpu *vpu)
{
	mutex_lock(&vpu->lock);
	vpu_close(vpu, GENMASK(FH_VPU_CHANNELS - 1, 0));
	vpu->running = false;
	mutex_unlock(&vpu->lock);
}

static int fh_vpu_input(struct fh_vpu *vpu, void __user *arg)
{
	struct fh_vpu_input in;

	if (copy_from_user(&in, arg, sizeof(in)))
		return -EFAULT;
	if (in.width < 64 || in.width > VPU_MAX_WIDTH || in.width % 2 ||
	    in.height < 64 || in.height > VPU_MAX_HEIGHT || in.height % 2)
		return -EINVAL;
	if (in.width == vpu->width && in.height == vpu->height)
		return 0;
	if (vpu->running)
		return -EBUSY;

	vpu->width = in.width;
	vpu->height = in.height;

	return 0;
}

static int fh_vpu_channel(struct fh_media_file *file, void __user *arg)
{
	struct fh_vpu *vpu = file->media->vpu;
	struct fh_vpu_channel cfg;
	struct vpu_channel *ch;
	unsigned int i, max_w, max_h, luma;
	struct fh_media_mem *mem;

	if (copy_from_user(&cfg, arg, sizeof(cfg)))
		return -EFAULT;
	if (cfg.channel >= FH_VPU_CHANNELS)
		return -EINVAL;

	ch = &vpu->ch[cfg.channel];
	if (ch->owner && ch->owner != file)
		return -EBUSY;
	/* Channel 2 is made from channel 1 */
	if (cfg.channel == 1 && vpu->ch[2].num)
		return -EBUSY;

	max_w = cfg.channel == 2 ? vpu->ch[1].width : vpu->width;
	max_h = cfg.channel == 2 ? vpu->ch[1].height : vpu->height;
	if (cfg.buffers && (cfg.buffers < FH_VPU_MIN_BUFFERS ||
			    cfg.buffers > FH_VPU_MAX_BUFFERS ||
			    !cfg.width || cfg.width > max_w ||
			    cfg.width % 16 || !cfg.height ||
			    cfg.height > max_h || cfg.height % 2 ||
			    (cfg.channel == 2 && !vpu->ch[1].num)))
		return -EINVAL;

	if (ch->num) {
		vpu_close(vpu, BIT(cfg.channel));
		vpu_channel_free(vpu, ch);
	}
	if (!cfg.buffers)
		return 0;

	ch->owner = file;
	ch->width = cfg.width;
	ch->height = cfg.height;
	ch->stride = ALIGN(cfg.width, 32);
	ch->rows = ALIGN(cfg.height, 16);
	ch->sequence = 0;
	luma = ch->stride * ch->rows;

	memset(ch->buf, 0, sizeof(ch->buf));
	for (i = 0; i < cfg.buffers; i++) {
		mem = fh_media_alloc(file, luma * 3 / 2);
		if (IS_ERR(mem))
			goto free;
		/* Rows below the picture that the encoder reads: grey */
		memset(mem->cpu, 0x80, mem->size);
		ch->buf[i].mem = mem;
	}
	if (!cfg.channel) {
		/* Room for 4x4 blocks */
		mem = fh_media_alloc(file, luma / 16);
		if (IS_ERR(mem))
			goto free;
		ch->mean = mem;
	}

	cfg.stride = ch->stride;
	cfg.size = ch->buf[0].mem->size;
	ch->num = cfg.buffers;
	if (vpu->running)
		vpu_open(vpu, cfg.channel);

	return copy_to_user(arg, &cfg, sizeof(cfg)) ? -EFAULT : 0;

free:
	ch->num = i;
	vpu_channel_free(vpu, ch);
	return PTR_ERR(mem);
}

/* The oldest picture; true too when there will be none */
static bool vpu_take(struct fh_vpu *vpu, struct vpu_channel *ch,
		     struct fh_media_file *file, int *index)
{
	unsigned int held = 0;
	int i, best = -1;
	bool gone;

	spin_lock_irq(&vpu->irqlock);
	gone = ch->owner != file;
	for (i = 0; !gone && i < ch->num; i++) {
		held += ch->buf[i].state == BUF_USER;
		if (ch->buf[i].state == BUF_READY &&
		    (best < 0 || (s32)(ch->buf[i].sequence -
				       ch->buf[best].sequence) < 0))
			best = i;
	}
	/* One is always the scaler's */
	if (held >= ch->num - 1)
		best = -1;
	if (best >= 0)
		ch->buf[best].state = BUF_USER;
	spin_unlock_irq(&vpu->irqlock);
	*index = best;

	return gone || best >= 0;
}

static int fh_vpu_get(struct fh_media_file *file, void __user *arg)
{
	struct fh_vpu *vpu = file->media->vpu;
	struct fh_vpu_frame frame;
	struct vpu_channel *ch;
	int i = -1;
	long ret;

	if (copy_from_user(&frame, arg, sizeof(frame)))
		return -EFAULT;
	if (frame.channel >= FH_VPU_CHANNELS)
		return -EINVAL;

	ch = &vpu->ch[frame.channel];
	ret = wait_event_interruptible_timeout(vpu->wait,
					       vpu_take(vpu, ch, file, &i),
					       msecs_to_jiffies(frame.timeout_ms));
	if (ret < 0)
		return ret;
	if (!ret)
		return -ETIMEDOUT;

	spin_lock_irq(&vpu->irqlock);
	if (i < 0 || i >= ch->num) {
		spin_unlock_irq(&vpu->irqlock);
		return -EPIPE;
	}
	frame.luma = ch->buf[i].mem->dma;
	frame.chroma = frame.luma + ch->stride * ch->rows;
	frame.time_us = ch->buf[i].time_us;
	frame.sequence = ch->buf[i].sequence;
	spin_unlock_irq(&vpu->irqlock);

	return copy_to_user(arg, &frame, sizeof(frame)) ? -EFAULT : 0;
}

static int fh_vpu_put(struct fh_media_file *file, void __user *arg)
{
	struct fh_vpu *vpu = file->media->vpu;
	struct fh_vpu_frame frame;
	struct vpu_channel *ch;
	int i, ret = -EINVAL;

	if (copy_from_user(&frame, arg, sizeof(frame)))
		return -EFAULT;
	if (frame.channel >= FH_VPU_CHANNELS)
		return -EINVAL;

	ch = &vpu->ch[frame.channel];
	spin_lock_irq(&vpu->irqlock);
	for (i = 0; ch->owner == file && i < ch->num; i++) {
		if (ch->buf[i].state == BUF_USER &&
		    ch->buf[i].mem->dma == frame.luma) {
			ch->buf[i].state = BUF_FREE;
			ret = 0;
			break;
		}
	}
	spin_unlock_irq(&vpu->irqlock);

	return ret;
}

long fh_vpu_ioctl(struct fh_media_file *file, unsigned int cmd,
		  void __user *arg)
{
	struct fh_vpu *vpu = file->media->vpu;
	long ret;

	switch (cmd) {
	case FH_VPU_GET:
		return fh_vpu_get(file, arg);
	case FH_VPU_PUT:
		return fh_vpu_put(file, arg);
	}

	mutex_lock(&vpu->lock);
	switch (cmd) {
	case FH_VPU_INPUT:
		ret = fh_vpu_input(vpu, arg);
		break;
	case FH_VPU_CHANNEL:
		ret = fh_vpu_channel(file, arg);
		break;
	case FH_VPU_OSD:
		ret = fh_vpu_osd(file, arg);
		break;
	case FH_VPU_MEAN:
		ret = fh_vpu_mean(vpu, arg);
		break;
	default:
		ret = -ENOTTY;
	}
	mutex_unlock(&vpu->lock);

	return ret;
}

void fh_vpu_release(struct fh_media_file *file)
{
	struct fh_vpu *vpu = file->media->vpu;
	unsigned int mask = 0;
	int c;

	mutex_lock(&vpu->lock);
	if (vpu->osd.owner == file)
		vpu_osd_off(vpu);
	for (c = 0; c < FH_VPU_CHANNELS; c++)
		if (vpu->ch[c].owner == file)
			mask |= BIT(c);
	vpu_close(vpu, mask);
	for (c = 0; c < FH_VPU_CHANNELS; c++)
		if (mask & BIT(c))
			vpu_channel_free(vpu, &vpu->ch[c]);
	mutex_unlock(&vpu->lock);
}

int fh_vpu_probe(struct fh_media *media)
{
	struct fh_vpu *vpu;

	vpu = devm_kzalloc(media->dev, sizeof(*vpu), GFP_KERNEL);
	if (!vpu)
		return -ENOMEM;

	vpu->media = media;
	mutex_init(&vpu->lock);
	spin_lock_init(&vpu->irqlock);
	init_waitqueue_head(&vpu->wait);
	media->vpu = vpu;

	return 0;
}

void fh_vpu_remove(struct fh_media *media)
{
}
