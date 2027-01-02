// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fullhan FH8852V201 scaler (VPU): two outputs of the image processor
 *
 * It is in the image processor's registers. Their meanings are those Peter
 * Heinrich found on an FH8626V200 camera, the same chip.
 *
 * Copyright (C) 2026 Peter Heinrich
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

#define ISP_PIPE_CTRL		0x034
#define ISP_PIPE_RUN		5
#define ISP_PKG			0x100
#define ISP_PKG_IDLE		4
#define ISP_PKG_RUN		5

#define VPU_CTRL		0x030
#define VPU_CTRL_IDLE		0x0086df83
#define VPU_CTRL_CHANNEL(c)	BIT(20 + (c))
#define VPU_OSD_PLACE		0x0e4
#define VPU_OSD_PLACE_SHIFT(g)	(12 + (g) * 2)
#define VPU_CH0_IN_LINES	0x0e8
#define VPU_IN_WIDTH(c)		(0xf04 + (c) * 0x38)
#define VPU_OUT_WIDTH(c)	(0xf08 + (c) * 0x38)
#define VPU_IN_HEIGHT(c)	(0xf0c + (c) * 0x38)
#define VPU_OUT_HEIGHT(c)	(0xf10 + (c) * 0x38)
#define VPU_PHASE(c, n)		(0xf14 + (c) * 0x38 + (n) * 4)
#define VPU_STEP_X(c)		(0xf2c + (c) * 0x38)
#define VPU_STEP_Y(c)		(0xf34 + (c) * 0x38)
#define VPU_OUT_OFFSET(c)	(0x1200 + (c) * 8)
#define VPU_OUT_SIZE(c)		(0x1204 + (c) * 8)
#define VPU_ADDR_Y(c)		(0x1350 + (c) * 0xc)
#define VPU_ADDR_C(c)		(0x1354 + (c) * 0xc)
#define VPU_STRIDE(c)		(0x1358 + (c) * 0xc)
#define VPU_MEAN_MODE		0x0ed0
#define VPU_MEAN_MODE_8		1
#define VPU_MEAN_Y_ADDR		0x0ed4
#define VPU_MEAN_Y_STRIDE	0x0ed8
#define VPU_MEAN_C_ADDR		0x0edc
#define VPU_MEAN_C_STRIDE	0x0ee0
/* An overlay's registers, and the RGB to YUV matrix of each two */
#define VPU_OSD_CTRL		0x00
#define VPU_OSD_CTRL_16BPP	(4 << 24)
#define VPU_OSD_CTRL_ENABLE	BIT(30)
#define VPU_OSD_FORMAT		0x04
#define VPU_OSD_FORMAT_ALPHA	GENMASK(23, 16)
#define VPU_OSD_FORMAT_1555	(2 << 24)
#define VPU_OSD_FORMAT_GLOBAL	BIT(28)		/* use the alpha above */
#define VPU_OSD_ADDR		0x08
#define VPU_OSD_SIZE		0x0c
#define VPU_OSD_POS		0x10
#define VPU_OSD_MATRIX(p)	(0x1028 + (p) * 0x38)
#define VPU_SAD_ADDR		0x12dc
#define VPU_SAD_STRIDE		0x12e0
/* Each channel has its own tables: the second one's are at 0x2740 */
#define VPU_FILTERS		4
#define VPU_FILTER(c, b)	(0x1f40 + ((c) * VPU_FILTERS + (b)) * 0x200)
#define VPU_FILTER_ONE		(0x100 << 10)

/* The third one makes RGB only, and is not used */
#define VPU_CHANNELS		2
#define VPU_HW_CHANNELS		3

#define VPU_MAX_WIDTH		2304
#define VPU_MAX_HEIGHT		1296
#define VPU_MIN_SIZE		64
#define VPU_BLOCK		8
/* Of luma means: one written, the others the last pictures' */
#define VPU_MEAN_PLANES		4
/* Over the input, and over each channel */
#define VPU_OSDS		(1 + VPU_CHANNELS)
#define VPU_OSD_PICTURES	2
#define VPU_OSD_MS		250
#define VPU_CLOSE_PICTURES	3
#define VPU_CLOSE_MS		500

enum vpu_buf_state { BUF_FREE, BUF_HW, BUF_READY, BUF_USER };

struct vpu_buf {
	struct fh_media_mem *mem;
	enum vpu_buf_state state;
	u32 sequence;
	u64 time_us;
};

struct vpu_channel {
	struct fh_media_file *owner;
	unsigned int width, height, stride, rows;
	unsigned int luma_size;
	unsigned int num;
	struct vpu_buf buf[FH_VPU_MAX_BUFFERS];
	bool run;
	/* The buffer of the picture under way */
	int cur;
	u32 sequence;
};

struct vpu_osd {
	struct fh_media_file *owner;
	struct fh_vpu_osd cfg;
	/* One is shown, the other written */
	struct fh_media_mem *mem[2];
	unsigned int cur;
	/* The number of pictures at the last change */
	u32 since;
};

static const u16 vpu_osd_regs[VPU_OSDS] = { 0x1000, 0x1014, 0x1038 };

struct fh_vpu {
	struct fh_media *media;
	/* Configuration, and what must not change under a start or stop */
	struct mutex lock;
	/* The channels against the interrupt */
	spinlock_t irqlock;
	wait_queue_head_t wait;
	struct fh_media_file *owner;
	unsigned int width, height;
	bool prepared, running;
	u32 ends;
	/* The number of pictures at the last start */
	u32 begin;
	struct vpu_channel ch[VPU_CHANNELS];
	struct vpu_osd osd[VPU_OSDS];
	/* Block means and differences, written whether read or not */
	struct fh_media_mem *stats;
	unsigned int stats_stride, stats_rows, stats_plane;
	/* The one being written */
	unsigned int mean;
};

static void vpu_write(struct fh_vpu *vpu, u32 val, unsigned int reg)
{
	writel(val, fh_isp_regs(vpu->media->isp) + reg);
}

static void vpu_enable(struct fh_vpu *vpu, unsigned int c, bool on)
{
	u32 val = readl(fh_isp_regs(vpu->media->isp) + VPU_CTRL);

	val &= ~VPU_CTRL_CHANNEL(c);
	vpu_write(vpu, on ? val | VPU_CTRL_CHANNEL(c) : val, VPU_CTRL);
}

static void vpu_set_buffer(struct fh_vpu *vpu, unsigned int c, int index)
{
	struct vpu_channel *ch = &vpu->ch[c];
	dma_addr_t luma = ch->buf[index].mem->dma;

	ch->cur = index;
	ch->buf[index].state = BUF_HW;
	vpu_write(vpu, luma, VPU_ADDR_Y(c));
	vpu_write(vpu, luma + ch->luma_size, VPU_ADDR_C(c));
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

/* Of the picture before so many */
static u32 vpu_mean_addr(struct fh_vpu *vpu, unsigned int before)
{
	return vpu->stats->dma + vpu->stats_plane *
	       ((vpu->mean + VPU_MEAN_PLANES - before) % VPU_MEAN_PLANES);
}

/* The addresses written now are those of the next picture */
void fh_vpu_picture_end(struct fh_vpu *vpu)
{
	unsigned int c;

	spin_lock(&vpu->irqlock);
	WRITE_ONCE(vpu->ends, vpu->ends + 1);
	if (vpu->running) {
		vpu->mean = (vpu->mean + 1) % VPU_MEAN_PLANES;
		vpu_write(vpu, vpu_mean_addr(vpu, 0), VPU_MEAN_Y_ADDR);
	}
	for (c = 0; c < VPU_CHANNELS; c++) {
		struct vpu_channel *ch = &vpu->ch[c];
		int done = ch->cur, next;

		if (!ch->run)
			continue;
		next = vpu_pick(ch);
		if (next != done) {
			vpu_set_buffer(vpu, c, next);
			ch->buf[done].state = BUF_READY;
			ch->buf[done].sequence = ch->sequence;
			ch->buf[done].time_us = ktime_to_us(ktime_get());
		}
		ch->sequence++;
	}
	spin_unlock(&vpu->irqlock);
	wake_up_all(&vpu->wait);
	fh_bgm_picture_end(vpu->media->bgm);
}

/* The means of the last pictures; the older one's are the last's own at first */
int fh_vpu_means(struct fh_vpu *vpu, struct fh_vpu_means *means)
{
	unsigned int pictures, i;
	unsigned long flags;
	int ret = -ENODATA;

	spin_lock_irqsave(&vpu->irqlock, flags);
	pictures = vpu->ends - vpu->begin;
	if (vpu->running && pictures) {
		means->width = vpu->stats_stride;
		means->height = vpu->stats_rows;
		means->size = vpu->stats_plane;
		for (i = 0; i < ARRAY_SIZE(means->dma); i++)
			means->dma[i] = vpu_mean_addr(vpu, min(i + 1, pictures));
		means->cpu = vpu->stats->cpu + (means->dma[0] - vpu->stats->dma);
		ret = 0;
	}
	spin_unlock_irqrestore(&vpu->irqlock, flags);

	return ret;
}

static void vpu_geometry(struct fh_vpu *vpu, unsigned int c,
			 unsigned int width, unsigned int height)
{
	unsigned int i;
	u32 step;

	vpu_write(vpu, width - 1, VPU_OUT_WIDTH(c));
	vpu_write(vpu, height - 1, VPU_OUT_HEIGHT(c));
	vpu_write(vpu, 0, VPU_OUT_OFFSET(c));
	vpu_write(vpu, (height - 1) << 16 | (width - 1), VPU_OUT_SIZE(c));
	step = DIV_ROUND_CLOSEST_ULL((u64)vpu->width << 20, width);
	vpu_write(vpu, step, VPU_STEP_X(c));
	vpu_write(vpu, step, VPU_STEP_X(c) + 4);
	step = DIV_ROUND_CLOSEST_ULL((u64)vpu->height << 20, height);
	vpu_write(vpu, step, VPU_STEP_Y(c));
	vpu_write(vpu, step, VPU_STEP_Y(c) + 4);
	for (i = 0; i < 3; i++)
		vpu_write(vpu, 0, VPU_PHASE(c, i));
}

static unsigned int vpu_osd_stride(const struct fh_vpu_osd *cfg)
{
	return ALIGN(cfg->width * 2, 8);
}

static void vpu_osd_program(struct fh_vpu *vpu, unsigned int g)
{
	static const u32 matrix[] = {
		0x001d964d, 0x8083572c, 0x00156e83, 0xf010eb10,
	};
	const struct vpu_osd *osd = &vpu->osd[g];
	const struct fh_vpu_osd *cfg = &osd->cfg;
	unsigned int width, height, x, y, w, h, i;
	unsigned int reg = vpu_osd_regs[g];
	u32 place;

	if (!osd->owner || (g && !vpu->ch[g - 1].num)) {
		vpu_write(vpu, 0, reg + VPU_OSD_CTRL);
		return;
	}
	width = g ? vpu->ch[g - 1].width : vpu->width;
	height = g ? vpu->ch[g - 1].height : vpu->height;
	x = cfg->x * width / cfg->pic_width & ~1;
	y = cfg->y * height / cfg->pic_height & ~1;
	w = min(cfg->width, width - x);
	h = min(cfg->height, height - y);

	place = readl(fh_isp_regs(vpu->media->isp) + VPU_OSD_PLACE);
	place &= ~(3 << VPU_OSD_PLACE_SHIFT(g));
	vpu_write(vpu, place | g << VPU_OSD_PLACE_SHIFT(g), VPU_OSD_PLACE);
	for (i = 0; i < ARRAY_SIZE(matrix); i++)
		vpu_write(vpu, matrix[i], VPU_OSD_MATRIX(g / 2) + i * 4);
	vpu_write(vpu, osd->mem[osd->cur]->dma, reg + VPU_OSD_ADDR);
	vpu_write(vpu, (w - 1) | (h - 1) << 16, reg + VPU_OSD_SIZE);
	vpu_write(vpu, x / 2 | (y / 2) << 16, reg + VPU_OSD_POS);
	vpu_write(vpu, FIELD_PREP(VPU_OSD_FORMAT_ALPHA, cfg->alpha) |
		  VPU_OSD_FORMAT_1555 | VPU_OSD_FORMAT_GLOBAL,
		  reg + VPU_OSD_FORMAT);
	vpu_write(vpu, vpu_osd_stride(cfg) | VPU_OSD_CTRL_16BPP |
		  VPU_OSD_CTRL_ENABLE, reg + VPU_OSD_CTRL);
}

/*
 * What was shown before the last change is read until the picture under way
 * is over. It is only read: without pictures there is no harm in going on.
 */
static void vpu_osd_wait(struct fh_vpu *vpu, const struct vpu_osd *osd)
{
	if (vpu->running)
		wait_event_timeout(vpu->wait, READ_ONCE(vpu->ends) -
				   osd->since >= VPU_OSD_PICTURES,
				   msecs_to_jiffies(VPU_OSD_MS));
}

static void vpu_osd_off(struct fh_vpu *vpu, unsigned int g)
{
	struct vpu_osd *osd = &vpu->osd[g];
	int i;

	if (!osd->owner)
		return;

	if (vpu->running) {
		vpu_write(vpu, 0, vpu_osd_regs[g] + VPU_OSD_CTRL);
		osd->since = READ_ONCE(vpu->ends);
		vpu_osd_wait(vpu, osd);
	}
	for (i = 0; i < ARRAY_SIZE(osd->mem); i++) {
		if (!osd->mem[i])
			continue;
		osd->mem[i]->owner = NULL;
		fh_media_put(osd->mem[i]);
	}
	memset(osd, 0, sizeof(*osd));
}

static int vpu_osd_alloc(struct fh_media_file *file, struct vpu_osd *osd,
			 const struct fh_vpu_osd *cfg)
{
	struct fh_media_mem *mem;
	int i;

	osd->owner = file;
	osd->cfg = *cfg;
	osd->since = READ_ONCE(file->media->vpu->ends) - VPU_OSD_PICTURES;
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
	struct fh_vpu_osd cfg;
	const u8 __user *data;
	struct vpu_osd *osd;
	unsigned int line, g;
	bool same;
	int ret;
	u8 *dst;

	if (copy_from_user(&cfg, arg, sizeof(cfg)))
		return -EFAULT;
	g = cfg.channel;
	if (g >= VPU_OSDS)
		return -EINVAL;
	osd = &vpu->osd[g];
	if (osd->owner && osd->owner != file)
		return -EBUSY;
	if (!cfg.width) {
		vpu_osd_off(vpu, g);
		return 0;
	}
	if (cfg.width > VPU_MAX_WIDTH || cfg.width % 2 || !cfg.height ||
	    cfg.height > VPU_MAX_HEIGHT || cfg.x % 2 || cfg.y % 2 ||
	    cfg.x >= cfg.pic_width || cfg.pic_width > SZ_8K ||
	    cfg.y >= cfg.pic_height || cfg.pic_height > SZ_8K ||
	    cfg.alpha > 255)
		return -EINVAL;

	data = u64_to_user_ptr(cfg.data);
	cfg.data = 0;
	same = osd->owner && !memcmp(&cfg, &osd->cfg, sizeof(cfg));
	if (!same) {
		vpu_osd_off(vpu, g);
		ret = vpu_osd_alloc(file, osd, &cfg);
		if (ret)
			goto off;
	}

	vpu_osd_wait(vpu, osd);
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
	if (!vpu->running)
		return 0;
	if (same)
		vpu_write(vpu, osd->mem[osd->cur]->dma,
			  vpu_osd_regs[g] + VPU_OSD_ADDR);
	else
		vpu_osd_program(vpu, g);
	osd->since = READ_ONCE(vpu->ends);

	return 0;

off:
	vpu_osd_off(vpu, g);
	return ret;
}

static int fh_vpu_mean(struct fh_vpu *vpu, void __user *arg)
{
	struct fh_vpu_means means;
	struct fh_vpu_mean mean;
	u8 __user *data;
	unsigned int y;
	int ret;

	if (copy_from_user(&mean, arg, sizeof(mean)))
		return -EFAULT;
	mean.sequence = READ_ONCE(vpu->ends) - vpu->begin;
	ret = fh_vpu_means(vpu, &means);
	if (ret)
		return ret;

	mean.width = vpu->width / VPU_BLOCK;
	mean.height = vpu->height / VPU_BLOCK;
	if (mean.size < mean.width * mean.height)
		return -ENOSPC;
	data = u64_to_user_ptr(mean.data);
	for (y = 0; y < mean.height; y++)
		if (copy_to_user(data + y * mean.width,
				 means.cpu + y * means.width,
				 mean.width))
			return -EFAULT;

	return copy_to_user(arg, &mean, sizeof(mean)) ? -EFAULT : 0;
}

static void vpu_open(struct fh_vpu *vpu, unsigned int c)
{
	struct vpu_channel *ch = &vpu->ch[c];
	unsigned long flags;

	vpu_geometry(vpu, c, ch->width, ch->height);
	vpu_write(vpu, ch->stride << 16 | ch->stride, VPU_STRIDE(c));
	vpu_osd_program(vpu, c + 1);
	spin_lock_irqsave(&vpu->irqlock, flags);
	ch->cur = -1;
	vpu_set_buffer(vpu, c, vpu_pick(ch));
	ch->run = true;
	vpu_enable(vpu, c, true);
	spin_unlock_irqrestore(&vpu->irqlock, flags);
}

static void vpu_close(struct fh_vpu *vpu, unsigned int mask)
{
	unsigned long flags;
	bool any = false;
	unsigned int c;
	u32 ends;
	int i;

	spin_lock_irqsave(&vpu->irqlock, flags);
	for (c = 0; c < VPU_CHANNELS; c++) {
		if (!vpu->ch[c].run || !(mask & BIT(c)))
			continue;
		vpu->ch[c].run = false;
		vpu_enable(vpu, c, false);
		any = true;
	}
	ends = vpu->ends;
	spin_unlock_irqrestore(&vpu->irqlock, flags);
	if (!any)
		return;

	wait_event_timeout(vpu->wait, READ_ONCE(vpu->ends) - ends >=
			   VPU_CLOSE_PICTURES, msecs_to_jiffies(VPU_CLOSE_MS));

	spin_lock_irqsave(&vpu->irqlock, flags);
	for (c = 0; c < VPU_CHANNELS; c++)
		for (i = 0; (mask & BIT(c)) && i < vpu->ch[c].num; i++)
			if (vpu->ch[c].buf[i].state == BUF_HW)
				vpu->ch[c].buf[i].state = BUF_FREE;
	spin_unlock_irqrestore(&vpu->irqlock, flags);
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

	for (i = 0; i < num; i++) {
		if (!ch->buf[i].mem)
			continue;
		ch->buf[i].mem->owner = NULL;
		fh_media_put(ch->buf[i].mem);
		ch->buf[i].mem = NULL;
	}
}

/*
 * Before the image processor starts every channel wants a size, written
 * while it is switched on.
 */
int fh_vpu_prepare(struct fh_vpu *vpu)
{
	unsigned int b, c, i;
	u32 on;

	on = VPU_CTRL_CHANNEL(1) | VPU_CTRL_CHANNEL(2);
	for (c = 1; c < VPU_HW_CHANNELS; c++) {
		vpu_write(vpu, VPU_CTRL_IDLE | on, VPU_CTRL);
		if (c < VPU_CHANNELS && vpu->ch[c].num)
			vpu_geometry(vpu, c, vpu->ch[c].width,
				     vpu->ch[c].height);
		else
			vpu_geometry(vpu, c, 640, 360);
		on &= ~VPU_CTRL_CHANNEL(c);
	}
	vpu_write(vpu, VPU_CTRL_IDLE, VPU_CTRL);

	for (c = 0; c < VPU_CHANNELS; c++) {
		for (b = 0; b < VPU_FILTERS; b++) {
			for (i = 0; i < 64; i++) {
				vpu_write(vpu, VPU_FILTER_ONE,
					  VPU_FILTER(c, b) + i * 8);
				vpu_write(vpu, 0, VPU_FILTER(c, b) + i * 8 + 4);
			}
		}
	}

	return 0;
}

static int fh_vpu_reset(struct fh_vpu *vpu)
{
	int ret;

	if (!vpu->width)
		return -EINVAL;
	/* A second start has the settings of the first one lost */
	if (vpu->prepared)
		return 0;
	ret = fh_isp_prepare(vpu->media->isp, vpu->width, vpu->height);
	vpu->prepared = !ret;

	return ret;
}

/* The next start is to have other blocks, or nobody is to have any */
void fh_vpu_forget(struct fh_vpu *vpu, bool all)
{
	mutex_lock(&vpu->lock);
	if (!vpu->running) {
		vpu->prepared = false;
		if (all)
			fh_isp_unprepare(vpu->media->isp);
	}
	mutex_unlock(&vpu->lock);
}

int fh_vpu_reset_input(struct fh_vpu *vpu)
{
	int ret;

	mutex_lock(&vpu->lock);
	ret = vpu->running ? -EBUSY : fh_vpu_reset(vpu);
	mutex_unlock(&vpu->lock);

	return ret;
}

int fh_vpu_resume(struct fh_vpu *vpu)
{
	unsigned int c, plane;
	dma_addr_t stats;
	int ret;

	mutex_lock(&vpu->lock);
	ret = fh_vpu_reset(vpu);
	if (ret)
		goto unlock;

	vpu_write(vpu, ISP_PKG_IDLE, ISP_PKG);
	vpu_write(vpu, ISP_PIPE_RUN, ISP_PIPE_CTRL);
	vpu_write(vpu, ISP_PKG_RUN, ISP_PKG);

	for (c = 0; c < VPU_HW_CHANNELS; c++) {
		vpu_write(vpu, (vpu->width - 1) * 0x10001, VPU_IN_WIDTH(c));
		vpu_write(vpu, (vpu->height / 2 - 1) << 16 | (vpu->height - 1),
			  VPU_IN_HEIGHT(c));
	}
	vpu_write(vpu, VPU_CTRL_IDLE, VPU_CTRL);
	vpu_write(vpu, (vpu->height - 1) << 12 | (vpu->height - 1),
		  VPU_CH0_IN_LINES);
	for (c = 0; c < VPU_CHANNELS; c++)
		if (vpu->ch[c].num)
			vpu_open(vpu, c);

	vpu_osd_program(vpu, 0);

	plane = vpu->stats_plane;
	stats = vpu->stats->dma + plane * VPU_MEAN_PLANES;
	vpu_write(vpu, VPU_MEAN_MODE_8, VPU_MEAN_MODE);
	vpu->mean = 0;
	vpu_write(vpu, vpu_mean_addr(vpu, 0), VPU_MEAN_Y_ADDR);
	vpu_write(vpu, vpu->stats_stride << 16, VPU_MEAN_Y_STRIDE);
	vpu_write(vpu, stats, VPU_MEAN_C_ADDR);
	vpu_write(vpu, vpu->stats_stride * 2 << 16, VPU_MEAN_C_STRIDE);
	vpu_write(vpu, stats + plane * 2, VPU_SAD_ADDR);
	vpu_write(vpu, vpu->stats_stride, VPU_SAD_STRIDE);
	vpu->begin = READ_ONCE(vpu->ends);
	vpu->prepared = false;
	vpu->running = true;
	ret = 0;
unlock:
	mutex_unlock(&vpu->lock);

	return ret;
}

void fh_vpu_suspend(struct fh_vpu *vpu)
{
	mutex_lock(&vpu->lock);
	vpu_close(vpu, GENMASK(VPU_CHANNELS - 1, 0));
	vpu->running = false;
	mutex_unlock(&vpu->lock);
}

static void vpu_stats_free(struct fh_vpu *vpu)
{
	if (!vpu->stats)
		return;

	vpu->stats->owner = NULL;
	fh_media_put(vpu->stats);
	vpu->stats = NULL;
	vpu->stats_stride = 0;
}

static int fh_vpu_input(struct fh_media_file *file, void __user *arg)
{
	struct fh_vpu *vpu = file->media->vpu;
	struct fh_vpu_input in;
	struct fh_media_mem *mem;
	unsigned int stride, rows, plane;
	int ret;

	if (copy_from_user(&in, arg, sizeof(in)))
		return -EFAULT;
	if (in.width < VPU_MIN_SIZE || in.width > VPU_MAX_WIDTH ||
	    in.width % 8 || in.height < VPU_MIN_SIZE ||
	    in.height > VPU_MAX_HEIGHT || in.height % 2)
		return -EINVAL;
	if (vpu->running)
		return in.width == vpu->width && in.height == vpu->height ?
		       0 : -EBUSY;
	if (vpu->owner && vpu->owner != file)
		return -EBUSY;

	stride = ALIGN(in.width / VPU_BLOCK, 8);
	/* The background model takes an even number */
	rows = DIV_ROUND_UP(in.height, 2 * VPU_BLOCK) * 2;
	plane = ALIGN(stride * rows, SZ_1K);
	if (stride != vpu->stats_stride || rows != vpu->stats_rows) {
		/* Luma, chroma twice that, and the differences */
		mem = fh_media_alloc(file, plane * (VPU_MEAN_PLANES + 3));
		if (IS_ERR(mem))
			return PTR_ERR(mem);
		vpu_stats_free(vpu);
		vpu->stats = mem;
		vpu->stats_stride = stride;
		vpu->stats_rows = rows;
		vpu->stats_plane = plane;
		memset(mem->cpu, 0, mem->size);
		vpu->owner = file;
	}
	vpu->width = in.width;
	vpu->height = in.height;
	ret = fh_isp_prepare(vpu->media->isp, in.width, in.height);
	vpu->prepared = !ret;

	return ret;
}

static int fh_vpu_channel(struct fh_media_file *file, void __user *arg)
{
	struct fh_vpu *vpu = file->media->vpu;
	struct fh_vpu_channel cfg;
	struct fh_media_mem *mem;
	struct vpu_channel *ch;
	unsigned int i, size;

	if (copy_from_user(&cfg, arg, sizeof(cfg)))
		return -EFAULT;
	if (cfg.channel >= VPU_CHANNELS)
		return -EINVAL;

	ch = &vpu->ch[cfg.channel];
	if (ch->owner && ch->owner != file)
		return -EBUSY;
	if (cfg.buffers && (cfg.buffers < FH_VPU_MIN_BUFFERS ||
			    cfg.buffers > FH_VPU_MAX_BUFFERS ||
			    cfg.width < VPU_MIN_SIZE ||
			    cfg.width > vpu->width || cfg.width % 16 ||
			    cfg.height < VPU_MIN_SIZE ||
			    cfg.height > ALIGN(vpu->height, 16) ||
			    cfg.height % 2))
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
	/* The encoder takes chroma at whole KiB */
	ch->luma_size = ALIGN(ch->stride * ch->rows, SZ_1K);
	size = ch->luma_size + ch->stride * ch->rows / 2;

	memset(ch->buf, 0, sizeof(ch->buf));
	for (i = 0; i < cfg.buffers; i++) {
		mem = fh_media_alloc(file, size);
		if (IS_ERR(mem)) {
			ch->num = i;
			vpu_channel_free(vpu, ch);
			return PTR_ERR(mem);
		}
		/* Rows below the picture that the encoder reads: grey */
		memset(mem->cpu, 0x80, mem->size);
		ch->buf[i].mem = mem;
	}

	cfg.stride = ch->stride;
	cfg.size = ch->buf[0].mem->size;
	ch->num = cfg.buffers;
	if (vpu->running)
		vpu_open(vpu, cfg.channel);

	return copy_to_user(arg, &cfg, sizeof(cfg)) ? -EFAULT : 0;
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
	if (held + 1 >= ch->num)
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
	if (frame.channel >= VPU_CHANNELS)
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
	frame.chroma = frame.luma + ch->luma_size;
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
	if (frame.channel >= VPU_CHANNELS)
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
		ret = fh_vpu_input(file, arg);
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
	bool owner;
	int c;

	/* Another file may have started what this one has set up */
	mutex_lock(&vpu->lock);
	owner = vpu->owner == file;
	mutex_unlock(&vpu->lock);
	if (owner)
		fh_isp_halt(vpu->media->isp);

	mutex_lock(&vpu->lock);
	for (c = 0; c < VPU_OSDS; c++)
		if (vpu->osd[c].owner == file)
			vpu_osd_off(vpu, c);
	for (c = 0; c < VPU_CHANNELS; c++)
		if (vpu->ch[c].owner == file)
			mask |= BIT(c);
	vpu_close(vpu, mask);
	for (c = 0; c < VPU_CHANNELS; c++)
		if (mask & BIT(c))
			vpu_channel_free(vpu, &vpu->ch[c]);
	if (owner) {
		vpu_stats_free(vpu);
		fh_isp_unprepare(vpu->media->isp);
		vpu->owner = NULL;
		vpu->width = 0;
		vpu->prepared = false;
	}
	mutex_unlock(&vpu->lock);
}

void fh_vpu_show(struct fh_vpu *vpu, struct seq_file *s)
{
	unsigned int c;

	mutex_lock(&vpu->lock);
	seq_printf(s, "input: %ux%u, %s, %u pictures\n", vpu->width,
		   vpu->height, vpu->running ? "running" : "stopped",
		   vpu->running ? READ_ONCE(vpu->ends) - vpu->begin : 0);
	for (c = 0; c < VPU_CHANNELS; c++)
		if (vpu->ch[c].num)
			seq_printf(s, "channel %u: %ux%u, %u buffers, %u pictures\n",
				   c, vpu->ch[c].width, vpu->ch[c].height,
				   vpu->ch[c].num, vpu->ch[c].sequence);
	for (c = 0; c < VPU_OSDS; c++)
		if (vpu->osd[c].owner)
			seq_printf(s, "overlay %u: %ux%u at %u,%u of %ux%u\n", c,
				   vpu->osd[c].cfg.width,
				   vpu->osd[c].cfg.height, vpu->osd[c].cfg.x,
				   vpu->osd[c].cfg.y,
				   vpu->osd[c].cfg.pic_width,
				   vpu->osd[c].cfg.pic_height);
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
