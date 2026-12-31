// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fullhan FH8852V201 H.264 and H.265 encoder (VEU)
 *
 * The ARC makes a picture's block table and hands the job over; the start
 * and the end go through the PMU.
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/ktime.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <mach/pmu.h>

#include "fh_media.h"
#include "veu_job.h"

#define VEU_RESET		0x30
#define VEU_RESET_STOP		0x2
#define VEU_RESET_RUN		0x10000
#define VEU_RESET_ACK		0x34

#define PMU_VEU_CTRL		0x01d8
#define PMU_VEU_START		BIT(16)
#define PMU_VEU_ABORT		BIT(17)
#define PMU_VEU_STATUS		0x01dc
#define PMU_VEU_DONE		BIT(0)
#define PMU_VEU_LINES		BIT(7)
#define PMU_VEU_FULL		BIT(30)
#define PMU_VEU_EVENTS		(PMU_VEU_DONE | PMU_VEU_LINES | PMU_VEU_FULL)

#define ARC_VEU_INTERRUPTS	0x00144307
#define ARC_VEU_MEMORY		0x00804306
#define ARC_VEU_TABLE		0x01804305

/* The driver's memory: what the ARC reads and writes, the coefficients */
#define ENC_MEM_JOB			0x000
#define ENC_MEM_STATS		0x400
#define ENC_MEM_STATS_SIZE		0x200
#define ENC_MEM_NALS		0x800
#define ENC_MEM_NALS_SIZE		0x100
#define ENC_MEM_MOTION		0xc00
#define ENC_MEM_MOTION_SIZE		0x200
#define ENC_MEM_COEFFICIENTS	0x1000
#define ENC_MEM_SIZE		(ENC_MEM_COEFFICIENTS + SZ_1M)

/* What a block's confidence and texture are when nothing measured them */
#define VEU_NO_CONFIDENCE	6
#define VEU_NO_TEXTURE		7

#define VEU_MAX_WIDTH		2304
#define VEU_MAX_HEIGHT		1296
#define VEU_MIN_SIZE		64
#define VEU_RATE		300000000

/* The slice's start code ends a block of 16 bytes with the NAL header */
#define VEU_NAL_OFFSET(h265)	((h265) ? 10 : 11)

struct fh_enc {
	struct device *dev;
	struct fh_media *media;
	struct fh_arc *arc;
	void __iomem *regs;
	void __iomem *lambdas;
	void __iomem *ctu;
	struct clk *clks[2];
	struct fh_media_mem *mem;

	/* One picture at a time */
	struct mutex lock;
	bool ready;
	struct completion done;
	bool armed;
	bool busy;
	u32 events;
	ktime_t start, end;
};

struct fh_enc_ctx {
	struct veu_layout layout;
	struct veu_picture pic;
	struct fh_media_mem *refs, *stream;
	bool have_ref;
};

static const char * const enc_clocks[] = { "veu_hclk_gate", "veu_clk" };

/* From the ARC's interrupt: the block table is there */
static void fh_enc_kick(void *data)
{
	struct fh_enc *enc = data;

	if (!enc->armed)
		return;
	enc->armed = false;
	enc->busy = true;
	enc->start = ktime_get();
	fh_pmu_set_reg(PMU_VEU_CTRL, 0);
	fh_pmu_set_reg(PMU_VEU_CTRL, PMU_VEU_START);
}

static irqreturn_t fh_enc_irq(int irq, void *data)
{
	u32 status = fh_pmu_get_reg(PMU_VEU_STATUS);
	struct fh_enc *enc = data;

	if (!(status & PMU_VEU_EVENTS))
		return IRQ_NONE;

	fh_pmu_set_reg(PMU_VEU_CTRL, status & ~PMU_VEU_EVENTS);
	if (!enc->busy)
		return IRQ_HANDLED;

	enc->events |= status;
	if (status & PMU_VEU_DONE) {
		enc->busy = false;
		enc->end = ktime_get();
		complete(&enc->done);
	}

	return IRQ_HANDLED;
}

/* Not a sleep: that would be a tick a turn without high resolution timers */
static void fh_enc_wait_ack(struct fh_enc *enc)
{
	int i;

	for (i = 0; i < 100 && !readl(enc->regs + VEU_RESET_ACK); i++)
		udelay(10);
}

static void fh_enc_reset(struct fh_enc *enc)
{
	writel(VEU_RESET_STOP, enc->regs + VEU_RESET);
	fh_enc_wait_ack(enc);
	writel(VEU_RESET_RUN, enc->regs + VEU_RESET);
	fh_enc_wait_ack(enc);
}

static void fh_enc_abort(struct fh_enc *enc)
{
	int i;

	enc->armed = false;
	enc->busy = false;
	fh_pmu_set_reg(PMU_VEU_CTRL, PMU_VEU_ABORT);
	usleep_range(1000, 1200);
	for (i = 0; i < 40; i++) {
		if (!(fh_pmu_get_reg(PMU_VEU_STATUS) & PMU_VEU_ABORT))
			break;
		udelay(10);
	}
	fh_enc_reset(enc);
}

static void fh_enc_arc_mem(struct fh_enc *enc, u32 *m, u32 offset, u32 size)
{
	m[0] = enc->mem->dma + offset;
	m[1] = offset;
	m[2] = size;
	m[3] = (u32)(uintptr_t)enc->mem->cpu + offset;
}

static int fh_enc_prepare(struct fh_enc *enc, struct fh_enc_ctx *ctx)
{
	const struct veu_layout *l = &ctx->layout;
	const struct veu_picture *p = &ctx->pic;
	u32 cur = p->number & 1;
	u32 lambdas[VEU_LAMBDAS], memory[32] = { }, table[VEU_CTU_WORDS];
	int i, ret;

	veu_job(enc->mem->cpu + ENC_MEM_JOB, l, p);
	if (!p->smart || fh_bgm_confidence(enc->media->bgm,
					   ctx->refs->cpu + l->confidence[cur],
					   DIV_ROUND_UP(p->width, 32) * 2,
					   DIV_ROUND_UP(p->width, 32) * 2,
					   p->height / 16))
		memset(ctx->refs->cpu + l->confidence[cur], VEU_NO_CONFIDENCE,
		       l->confidence_size);
	memset(ctx->refs->cpu + l->texture[cur], VEU_NO_TEXTURE,
	       l->texture_size);
	wmb();

	veu_lambdas(lambdas, p);
	for (i = 0; i < VEU_LAMBDAS; i++)
		writel(lambdas[i], enc->lambdas + i * 4);

	fh_enc_arc_mem(enc, memory, ENC_MEM_JOB, VEU_JOB_SIZE);
	fh_enc_arc_mem(enc, memory + 4, ENC_MEM_STATS, ENC_MEM_STATS_SIZE);
	fh_enc_arc_mem(enc, memory + 8, ENC_MEM_NALS, ENC_MEM_NALS_SIZE);
	fh_enc_arc_mem(enc, memory + 12, ENC_MEM_MOTION, ENC_MEM_MOTION_SIZE);
	memory[16] = 0xe7000000;
	memory[19] = (u32)(uintptr_t)enc->regs;
	memory[20] = 0xe7045000;
	memory[24] = 0xe7047000;
	memory[27] = (u32)(uintptr_t)enc->ctu;
	memory[28] = 0xf0000000;
	ret = fh_arc_call(enc->arc, ARC_VEU_MEMORY, memory, sizeof(memory));
	if (ret)
		return ret;

	veu_ctu_message(table, l, p);

	reinit_completion(&enc->done);
	enc->events = 0;
	smp_wmb();
	enc->armed = true;

	return fh_arc_call(enc->arc, ARC_VEU_TABLE, table, sizeof(table));
}

/*
 * The engine leaves the first 16 bytes of a slice to the driver: the start
 * code and the NAL header end them. The job says what the slice is.
 */
static void fh_enc_nal(u8 *slice, u32 nal, bool h265)
{
	u8 *p = slice + VEU_NAL_OFFSET(h265);

	memset(slice, 0, 16);
	p[3] = 1;
	if (h265) {
		p[4] = (nal & 0x3f) << 1;
		p[5] = 1;
	} else {
		p[4] = (nal >> 8 & 0x3) << 5 | (nal & 0x1f);
	}
}

static int fh_enc_run(struct fh_enc *enc, struct fh_enc_ctx *ctx,
		      struct fh_veu_frame *frame)
{
	struct veu_picture *p = &ctx->pic;
	u32 units, room, header = p->header_units * 16;
	const u32 *job;
	int ret;

	mutex_lock(&enc->lock);
	ctx->have_ref = false;
	p->coefficients = enc->mem->dma + ENC_MEM_COEFFICIENTS;
	p->sram_cpu = (u32)(uintptr_t)enc->ctu + 0xbc;

	ret = fh_enc_prepare(enc, ctx);
	if (!ret && !wait_for_completion_timeout(&enc->done, HZ))
		ret = -ETIMEDOUT;
	if (ret) {
		dev_err_ratelimited(enc->dev, "picture not coded: %d, %s, status %#x\n",
				    ret, enc->armed ? "no block table" :
				    enc->busy ? "still running" : "ARC",
				    fh_pmu_get_reg(PMU_VEU_STATUS));
		fh_enc_abort(enc);
		if (ret == -ETIMEDOUT) {
			fh_arc_stop(enc->arc);
			enc->ready = false;
		}
		goto unlock;
	}

	rmb();
	job = enc->mem->cpu + ENC_MEM_JOB;
	units = READ_ONCE(job[VEU_JOB_UNITS / 4]);
	room = p->stream_size / 16 - p->header_units;
	if ((enc->events & PMU_VEU_FULL) ||
	    READ_ONCE(job[VEU_JOB_OVERFLOW / 4]) || !units || units > room) {
		ret = -ENOSPC;
	} else {
		fh_enc_nal(ctx->stream->cpu + header,
			   READ_ONCE(job[VEU_JOB_NAL / 4]), p->h265);
		wmb();
		frame->offset = header + VEU_NAL_OFFSET(p->h265);
		frame->bytes = units * 16 - VEU_NAL_OFFSET(p->h265) -
			       (READ_ONCE(job[VEU_JOB_PADDING / 4]) & 0xf);
		frame->busy_us = ktime_us_delta(enc->end, enc->start);
		p->ring = veu_ring_next(p);
		p->first = false;
		ctx->have_ref = true;
	}
	fh_enc_reset(enc);

unlock:
	mutex_unlock(&enc->lock);

	return ret;
}

static void fh_enc_ctx_free(struct fh_enc_ctx *ctx)
{
	struct fh_media_mem *mem[] = { ctx->refs, ctx->stream };
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(mem); i++) {
		if (!IS_ERR_OR_NULL(mem[i])) {
			mem[i]->owner = NULL;
			fh_media_put(mem[i]);
		}
	}
	kfree(ctx);
}

/* The ARC's interrupts of the engine, as offsets into the media ones */
static int fh_enc_start(struct fh_enc *enc)
{
	static const u32 interrupts[] = { 0x24, 0x25, 0x26, 0x29, 0x20 };
	int ret = 0;

	mutex_lock(&enc->lock);
	if (!enc->ready) {
		ret = fh_arc_start(enc->arc);
		if (!ret)
			ret = fh_arc_call(enc->arc, ARC_VEU_INTERRUPTS,
					  interrupts, sizeof(interrupts));
		enc->ready = !ret;
	}
	mutex_unlock(&enc->lock);

	return ret;
}

static int fh_enc_config(struct fh_media_file *file, void __user *arg)
{
	struct fh_enc *enc = file->media->enc;
	struct fh_veu_config cfg;
	struct fh_enc_ctx *ctx;
	struct veu_picture *p;
	int ret;

	if (file->enc)
		return -EBUSY;
	if (copy_from_user(&cfg, arg, sizeof(cfg)))
		return -EFAULT;
	if (cfg.width < VEU_MIN_SIZE || cfg.width > VEU_MAX_WIDTH ||
	    cfg.height < VEU_MIN_SIZE || cfg.height > VEU_MAX_HEIGHT ||
	    cfg.stream_size < SZ_4K || cfg.stream_size > SZ_4M)
		return -EINVAL;
	switch (cfg.flags & ~FH_VEU_SMART) {
	case FH_VEU_H265:
	case FH_VEU_CABAC:
	case FH_VEU_CABAC | FH_VEU_8X8:
	case 0:
		break;
	default:
		return -EINVAL;
	}

	ret = fh_enc_start(enc);
	if (ret)
		return ret;

	ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	p = &ctx->pic;
	p->width = ALIGN(cfg.width, 16);
	p->height = ALIGN(cfg.height, 16);
	p->h265 = cfg.flags & FH_VEU_H265;
	p->cabac = cfg.flags & FH_VEU_CABAC;
	p->transform_8x8 = cfg.flags & FH_VEU_8X8;
	p->smart = cfg.flags & FH_VEU_SMART;
	p->first = true;
	veu_layout(&ctx->layout, p->width, p->height, p->smart);

	ctx->refs = fh_media_alloc(file, ctx->layout.size);
	ctx->stream = fh_media_alloc(file, cfg.stream_size);
	if (IS_ERR(ctx->refs) || IS_ERR(ctx->stream)) {
		fh_enc_ctx_free(ctx);
		return -ENOMEM;
	}
	memset(ctx->refs->cpu + ctx->layout.ctu, 0,
	       ctx->layout.kept - ctx->layout.ctu);
	p->refs = ctx->refs->dma;
	p->refs_cpu = (u32)(uintptr_t)ctx->refs->cpu;
	p->stream = ctx->stream->dma;
	p->stream_size = ctx->stream->size;

	cfg.width = p->width;
	cfg.height = p->height;
	cfg.stream_size = ctx->stream->size;
	cfg.stream_addr = ctx->stream->dma;
	if (copy_to_user(arg, &cfg, sizeof(cfg))) {
		fh_enc_ctx_free(ctx);
		return -EFAULT;
	}
	file->enc = ctx;

	return 0;
}

static int fh_enc_picture(struct fh_media_file *file, void __user *arg)
{
	struct fh_enc *enc = file->media->enc;
	struct fh_enc_ctx *ctx = file->enc;
	struct fh_media_mem *luma, *chroma;
	struct fh_veu_frame frame;
	struct veu_picture *p;
	u32 size;
	int ret;

	if (!ctx)
		return -EINVAL;
	if (copy_from_user(&frame, arg, sizeof(frame)))
		return -EFAULT;

	p = &ctx->pic;
	if (frame.qp > 51 || frame.header_len > sizeof(frame.header) ||
	    !frame.header_len == (frame.idr == FH_VEU_IDR) ||
	    frame.idr > (p->smart ? FH_VEU_KEY : FH_VEU_IDR) ||
	    !IS_ALIGNED(frame.luma | frame.chroma, SZ_1K) ||
	    !IS_ALIGNED(frame.stride, 16) || frame.stride < p->width ||
	    frame.stride > 2 * VEU_MAX_WIDTH)
		return -EINVAL;
	if (!frame.idr && !ctx->have_ref)
		return -ENODATA;

	ret = fh_enc_start(enc);
	if (ret)
		return ret;

	p->idr = frame.idr == FH_VEU_IDR;
	p->key = frame.idr == FH_VEU_KEY;
	p->qp = frame.qp;
	p->luma = frame.luma;
	p->chroma = frame.chroma;
	p->stride = frame.stride;
	p->header_units = DIV_ROUND_UP(frame.header_len, 16);
	if (p->idr) {
		p->number = 0;
		p->idr_id = (p->idr_id + 1) & 0xffff;
		memset(ctx->stream->cpu, 0, p->header_units * 16);
		memcpy(ctx->stream->cpu, frame.header, frame.header_len);
	} else {
		p->number++;
	}

	size = p->stride * p->height;
	luma = fh_media_get(file->media, frame.luma, size);
	chroma = fh_media_get(file->media, frame.chroma, size / 2);
	ret = -EINVAL;
	if (luma && chroma)
		ret = fh_enc_run(enc, ctx, &frame);
	if (luma)
		fh_media_put(luma);
	if (chroma)
		fh_media_put(chroma);
	if (ret) {
		ctx->have_ref = false;
		return ret;
	}

	return copy_to_user(arg, &frame, sizeof(frame)) ? -EFAULT : 0;
}

long fh_enc_ioctl(struct fh_media_file *file, unsigned int cmd,
		  void __user *arg)
{
	switch (cmd) {
	case FH_VEU_CONFIG:
		return fh_enc_config(file, arg);
	case FH_VEU_PICTURE:
		return fh_enc_picture(file, arg);
	default:
		return -ENOTTY;
	}
}

void fh_enc_release(struct fh_media_file *file)
{
	if (file->enc)
		fh_enc_ctx_free(file->enc);
	file->enc = NULL;
}

static void __iomem *fh_enc_map(struct platform_device *pdev, const char *name)
{
	return devm_ioremap_resource(&pdev->dev,
				     platform_get_resource_byname(pdev,
								  IORESOURCE_MEM,
								  name));
}

static int fh_enc_write_tables(struct platform_device *pdev)
{
	void __iomem *regs = fh_enc_map(pdev, "veu-tables");
	u32 *table;
	int i;

	if (IS_ERR(regs))
		return PTR_ERR(regs);
	table = kzalloc(VEU_TABLES_SIZE, GFP_KERNEL);
	if (!table)
		return -ENOMEM;

	veu_tables((u8 *)table);
	for (i = 0; i < VEU_TABLES_SIZE / 4; i++)
		writel(table[i], regs + i * 4);
	kfree(table);

	return 0;
}

int fh_enc_probe(struct fh_media *media, struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct fh_enc *enc;
	int irq, ret;

	enc = devm_kzalloc(dev, sizeof(*enc), GFP_KERNEL);
	if (!enc)
		return -ENOMEM;

	enc->dev = dev;
	enc->media = media;
	enc->arc = media->arc;
	mutex_init(&enc->lock);
	init_completion(&enc->done);

	enc->regs = fh_enc_map(pdev, "veu");
	if (IS_ERR(enc->regs))
		return PTR_ERR(enc->regs);
	enc->lambdas = fh_enc_map(pdev, "veu-lambda");
	if (IS_ERR(enc->lambdas))
		return PTR_ERR(enc->lambdas);
	enc->ctu = fh_enc_map(pdev, "veu-ctu");
	if (IS_ERR(enc->ctu))
		return PTR_ERR(enc->ctu);
	irq = platform_get_irq_byname(pdev, "veu");
	if (irq < 0)
		return irq;

	ret = fh_media_clocks_on(dev, enc->clks, enc_clocks,
				 ARRAY_SIZE(enc_clocks));
	if (ret)
		return ret;
	ret = clk_set_rate(enc->clks[1], VEU_RATE);
	if (ret)
		dev_warn(dev, "encoder clock: %d\n", ret);

	enc->mem = fh_media_alloc_driver(media, ENC_MEM_SIZE);
	if (IS_ERR(enc->mem)) {
		ret = PTR_ERR(enc->mem);
		goto clocks;
	}

	fh_enc_reset(enc);
	ret = fh_enc_write_tables(pdev);
	if (ret)
		goto free;
	ret = devm_request_irq(dev, irq, fh_enc_irq, 0, "fh_enc", enc);
	if (ret)
		goto free;

	fh_arc_on_ready(enc->arc, fh_enc_kick, enc);
	media->enc = enc;

	return 0;

free:
	fh_media_put(enc->mem);
clocks:
	fh_media_clocks_off(enc->clks, ARRAY_SIZE(enc_clocks));
	return ret;
}

void fh_enc_remove(struct fh_media *media)
{
	struct fh_enc *enc = media->enc;

	fh_arc_on_ready(enc->arc, NULL, NULL);
	fh_enc_reset(enc);
	fh_media_put(enc->mem);
	fh_media_clocks_off(enc->clks, ARRAY_SIZE(enc_clocks));
}
