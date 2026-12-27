// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fullhan FH8626V100 H.264 encoder (PAE)
 *
 * The register meanings and the values of the fixed ones come from Difan
 * Zhang's Linux 4.19 driver for the block.
 *
 * Copyright (C) 2026 Difan Zhang
 * Copyright (C) 2026 OpenIPC
 */

#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/ktime.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/unaligned.h>

#include "fh_media.h"

#define PAE_IRQ_STATUS		0x0008
#define PAE_IRQ_ENABLE		0x000c
#define PAE_IRQ_SLICE		BIT(0)
#define PAE_IRQ_SPACE		BIT(1)
#define PAE_IRQ_ALL		GENMASK(5, 0)
#define PAE_CTRL		0x0018
#define PAE_CTRL_RESET		BIT(16)
#define PAE_RESET_DONE		0x0020

#define PAE_DMU(n)		(0x1000 + (n) * 4)
#define PAE_DMU_WORDS		25

#define PAE_TAE(n)		(0x3000 + (n) * 4)
#define PAE_TAE_WORDS		41
#define PAE_TAE_PICTURE		0x3048
#define PAE_TAE_WINDOW		0x30a4
#define PAE_TAE_WINDOW_SIZE	0x30a8
#define PAE_TAE_CABAC		0x30ac
#define PAE_TAE_HEADER		0x30b0
#define PAE_TAE_CMD		0x30d0
#define PAE_TAE_CMD_HEADER(b)	(2 * (b) - 1)
#define PAE_TAE_CMD_WINDOW	BIT(20)
#define PAE_TAE_CMD_CLEAR	0x01011000
#define PAE_TAE_CMD_START	BIT(28)
#define PAE_TAE_MODE		0x30d4
#define PAE_TAE_MODE_CODE	0xc00a0023
#define PAE_TAE_MODE_INTER	BIT(4)
#define PAE_TAE_MODE_FINISH	0xf
#define PAE_TAE_BITS		0x3110

/* The context tables and the picture's parameters */
#define PAE_SRAM_CONTEXTS	0x7a00
#define PAE_SRAM_IDR_CONTEXTS	0x7a78
#define PAE_CONTEXTS_SIZE	120
#define PAE_SRAM_PARAMS		0x7e00
#define PAE_PARAMS_SIZE		0x1bc

/* Addresses count from the start of the DDR, in KiB */
#define PAE_DDR_BASE		0xa0000000
#define PAE_ADDR(dma)		(((u32)(dma) - PAE_DDR_BASE) >> 10)

#define PAE_MAX_WIDTH		1920
#define PAE_MAX_HEIGHT		1920
#define PAE_STREAM_START	16

/*
 * The reconstruction goes into the ring that the reference is read from,
 * this far ahead of it.
 */
#define PAE_RING_ROWS		32
#define PAE_RING_LEAD		8

struct fh_enc {
	struct device *dev;
	void __iomem *core;
	void __iomem *tables;
	void __iomem *sram;
	struct clk_bulk_data *clks;
	int num_clks;

	struct mutex lock;
	struct completion done;
	u32 bits;
	u32 window;
	ktime_t end;
	u32 dmu[PAE_DMU_WORDS];
	u32 tae[PAE_TAE_WORDS];
	u8 params[PAE_PARAMS_SIZE];
};

struct fh_enc_ctx {
	u32 width, height;
	unsigned int ring_blocks, ring_pos, parity;
	bool have_ref;
	u8 contexts[PAE_CONTEXTS_SIZE];
	u8 idr_contexts[PAE_CONTEXTS_SIZE];
	struct fh_media_mem *ref_y, *ref_c, *mv, *mb[2], *stream;
};

static irqreturn_t fh_enc_irq(int irq, void *data)
{
	struct fh_enc *enc = data;
	u32 status = readl(enc->core + PAE_IRQ_STATUS);

	if (!status)
		return IRQ_NONE;

	writel(status, enc->core + PAE_IRQ_STATUS);

	if (status & PAE_IRQ_SLICE) {
		enc->bits = readl(enc->core + PAE_TAE_BITS);
		enc->end = ktime_get();
		writel(PAE_TAE_MODE_FINISH, enc->core + PAE_TAE_MODE);
		writel(0, enc->core + PAE_IRQ_ENABLE);
		complete(&enc->done);
	} else if (status & PAE_IRQ_SPACE) {
		/* Too long: let it finish over what it wrote */
		writel(PAE_STREAM_START, enc->core + PAE_TAE_WINDOW);
		writel(enc->window, enc->core + PAE_TAE_WINDOW_SIZE);
		writel(PAE_TAE_CMD_WINDOW, enc->core + PAE_TAE_CMD);
	}

	return IRQ_HANDLED;
}

static int fh_enc_reset(struct fh_enc *enc)
{
	u32 val;

	writel(0, enc->core + PAE_IRQ_ENABLE);
	writel(PAE_CTRL_RESET, enc->core + PAE_CTRL);

	return readl_poll_timeout(enc->core + PAE_RESET_DONE, val, val, 10,
				  10000);
}

/*
 * The QP for each step of a macroblock's texture, by picture QP, and the
 * steps. Flat, so that every macroblock is coded at the picture's.
 */
static void fh_enc_write_tables(struct fh_enc *enc, u32 width)
{
	static const u8 step[5] = { 25, 0, 36, 255, 3 };
	void __iomem *base = enc->tables + width / 16 * 0x150;
	unsigned int qp, i, n;

	for (qp = 0; qp < 52; qp++) {
		for (i = 0; i < 24; i++) {
			writeb(qp, base + qp * 24 + i);
			writeb(qp, base + 0x508 + qp * 24 + i);
		}
	}

	for (i = 0; i < ARRAY_SIZE(step); i++) {
		for (n = 0; n < 16; n++) {
			unsigned int val = step[i];

			if (i == 0 || i == 2)
				val *= min(n, 6U) + 1;
			writeb(val, base + (n < 8 ? 0x4e0 : 0x9e8) + i * 8 +
			       (n & 7));
		}
	}
}

static void fh_enc_fill_params(struct fh_enc *enc, struct fh_enc_ctx *ctx,
			       const struct fh_enc_frame *frame, u32 rec_pos)
{
	u32 ring = (ctx->ring_blocks - 1) | (ctx->ring_pos << 10);
	u8 *p = enc->params;

	memset(p, 0, PAE_PARAMS_SIZE);
	p[0x00] = 77;
	p[0x01] = frame->level;
	p[0x02] = 1;
	p[0x03] = 1;
	put_unaligned_le16(ctx->width, p + 0x04);
	put_unaligned_le16(ctx->height, p + 0x06);
	p[0x09] = 1;
	p[0x0a] = 1;
	p[0x0b] = 10;
	p[0x0c] = frame->qp;
	p[0x0d] = frame->qp;
	put_unaligned_le16(frame->idr ? frame->idr_pic_id : 0, p + 0x14);
	put_unaligned_le16(frame->idr ? 0 : frame->frame_num, p + 0x16);
	memset(p + 0x3c, 0x40, 3);
	p[0x41] = 4;
	p[0x43] = 0xc0;
	p[0x44] = 0x3f;
	p[0x48] = 0x22;
	memset(p + 0x49, 0x1b, 3);
	p[0x4c] = 0xb0;
	put_unaligned_le16(10, p + 0x74);
	put_unaligned_le16(500, p + 0x76);
	put_unaligned_le16(16, p + 0x78);
	put_unaligned_le16(300, p + 0x7a);
	put_unaligned_le32(0x19110601, p + 0x7c);
	put_unaligned_le32(0x001d1ddb, p + 0x80);
	put_unaligned_le16(0x4be, p + 0x84);
	put_unaligned_le16(0xecd, p + 0x86);
	p[0x88] = 1;
	put_unaligned_le16(0xffff, p + 0x8c);
	put_unaligned_le32(0x00121604, p + 0x94);
	put_unaligned_le16(0xc80, p + 0x9c);
	put_unaligned_le16(150, p + 0xa0);
	put_unaligned_le16(10, p + 0xa4);
	memset(p + 0xac, 0x40, 7);
	memset(p + 0xb4, 0x40, 7);
	memset(p + 0xbc, 0x40, 4);
	p[0xc3] = frame->idr ? 2 : 0;
	put_unaligned_le32(20, p + 0xc8);
	put_unaligned_le32(0xffff, p + 0xcc);
	memset(p + 0xd0, 1, 4);
	memset(p + 0xd4, 0x40, 24);
	p[0xec] = 0x11;
	p[0xed] = 0x11;
	put_unaligned_le16(5, p + 0x128);
	put_unaligned_le16((frame->qp << 4) | (frame->qp << 10), p + 0x130);
	put_unaligned_le32(PAE_ADDR(frame->luma), p + 0x134);
	put_unaligned_le32(PAE_ADDR(frame->chroma), p + 0x138);
	put_unaligned_le32(PAE_ADDR(ctx->ref_y->dma), p + 0x140);
	put_unaligned_le32(PAE_ADDR(ctx->ref_c->dma), p + 0x144);
	put_unaligned_le32(ring | (rec_pos << 20), p + 0x148);
	put_unaligned_le32(PAE_ADDR(ctx->stream->dma), p + 0x14c);
	p[0x150] = 10;
	put_unaligned_le16(ctx->stream->size >> 10, p + 0x15a);
	put_unaligned_le32(PAE_ADDR(ctx->mv->dma), p + 0x164);
	put_unaligned_le32(PAE_ADDR(ctx->mb[ctx->parity]->dma), p + 0x168);
	put_unaligned_le32(PAE_ADDR(ctx->mb[!ctx->parity]->dma), p + 0x16c);
	put_unaligned_le16(64, p + 0x194);
	put_unaligned_le16(16, p + 0x196);
	put_unaligned_le16(64, p + 0x198);
	put_unaligned_le32(PAE_ADDR(ctx->ref_y->dma), p + 0x1a4);
	put_unaligned_le32(PAE_ADDR(ctx->ref_c->dma), p + 0x1a8);
	put_unaligned_le32(ring | 0x80800000, p + 0x1ac);
}

/* The memory unit: addresses, and the ring in rows of 16 */
static void fh_enc_fill_dmu(struct fh_enc *enc, struct fh_enc_ctx *ctx,
			    const struct fh_enc_frame *frame, u32 rec_pos)
{
	u32 ring = (2 * ctx->ring_blocks - 1) | (2 * ctx->ring_pos) << 10;
	u32 *d = enc->dmu;

	memset(d, 0, sizeof(enc->dmu));
	d[0] = (ctx->width / 16 - 1) | (ctx->height / 16 - 1) << 12;
	d[1] = PAE_ADDR(frame->luma);
	d[2] = PAE_ADDR(frame->chroma);
	d[3] = ctx->width / 16;
	d[4] = PAE_ADDR(ctx->ref_y->dma);
	d[5] = PAE_ADDR(ctx->ref_c->dma);
	d[7] = PAE_ADDR(ctx->mv->dma);
	d[8] = PAE_ADDR(ctx->mb[ctx->parity]->dma);
	d[9] = PAE_ADDR(ctx->mb[!ctx->parity]->dma);
	d[10] = PAE_ADDR(ctx->stream->dma);
	d[11] = 0x280000;
	d[12] = ring | (2 * rec_pos) << 20;
	d[15] = PAE_ADDR(ctx->ref_y->dma);
	d[16] = PAE_ADDR(ctx->ref_c->dma);
	d[17] = ring;
	d[19] = 0xffff;
	d[21] = 1;
	d[24] = 1;
}

/* The coding unit: only the picture size varies here */
static void fh_enc_fill_tae(struct fh_enc *enc, struct fh_enc_ctx *ctx)
{
	static const u32 fixed[PAE_TAE_WORDS] = {
		[0x08 / 4] = 0x80000400,
		[0x0c / 4] = 0x0000003f,
		[0x10 / 4] = 0x1b1b1b00,
		[0x14 / 4] = 0x00000b00,
		[0x18 / 4] = 0x00121604,
		[0x1c / 4] = 0xcc000c00,
		[0x20 / 4] = 0x00000c80,
		[0x24 / 4] = 150,
		[0x28 / 4] = 10,
		[0x30 / 4] = 0x40404040,
		[0x34 / 4] = 0x00404040,
		[0x38 / 4] = 0x40404040,
		[0x3c / 4] = 0x00404040,
		[0x40 / 4] = 0x40404040,
		[0x44 / 4] = 0x00404040,
		[0x4c / 4] = 0x40404040,
		[0x50 / 4] = 0x40404040,
		[0x54 / 4] = 0x40404040,
		[0x58 / 4] = 0x40404040,
		[0x5c / 4] = 0x40404040,
		[0x60 / 4] = 0x40404040,
		[0x64 / 4] = 0x00001111,
		[0x8c / 4] = 0x01f4000a,
		[0x90 / 4] = 0x012c0010,
		[0x94 / 4] = 0x19110601,
		[0x98 / 4] = 0x001d1ddb,
		[0x9c / 4] = 0x0ecd04be,
		[0xa0 / 4] = 0x10404000,
	};

	memcpy(enc->tae, fixed, sizeof(enc->tae));
	enc->tae[1] = (ctx->width - 1) | (ctx->height - 1) << 16;
}

static void fh_enc_start(struct fh_enc *enc, struct fh_enc_ctx *ctx,
			 const struct fh_enc_frame *frame, u32 rec_pos)
{
	u8 *stream = ctx->stream->cpu;
	unsigned int i, len;

	fh_enc_fill_params(enc, ctx, frame, rec_pos);
	fh_enc_fill_dmu(enc, ctx, frame, rec_pos);
	fh_enc_fill_tae(enc, ctx);
	enc->window = (ctx->stream->size - PAE_STREAM_START) / 16;

	memcpy_toio(enc->sram + PAE_SRAM_PARAMS, enc->params, PAE_PARAMS_SIZE);
	if (frame->idr) {
		memset_io(enc->sram + PAE_SRAM_CONTEXTS, 0,
			  2 * PAE_CONTEXTS_SIZE);
	} else {
		memcpy_toio(enc->sram + PAE_SRAM_CONTEXTS, ctx->contexts,
			    PAE_CONTEXTS_SIZE);
		memcpy_toio(enc->sram + PAE_SRAM_IDR_CONTEXTS,
			    ctx->idr_contexts, PAE_CONTEXTS_SIZE);
	}
	fh_enc_write_tables(enc, ctx->width);

	memset(stream, 0, PAE_STREAM_START);
	stream[14] = 1;
	stream[15] = frame->idr ? 0x65 : 0x41;

	writel(0x4000, enc->core + PAE_CTRL);
	writel(0x08010801, enc->core + 0x14);
	writel(PAE_IRQ_SLICE | PAE_IRQ_SPACE, enc->core + PAE_IRQ_STATUS);
	writel(0, enc->core + 0x10);
	writel(PAE_IRQ_ALL, enc->core + PAE_IRQ_ENABLE);

	for (i = 1; i < PAE_TAE_WORDS; i++)
		if (PAE_TAE(i) != PAE_TAE_PICTURE)
			writel(enc->tae[i], enc->core + PAE_TAE(i));
	for (i = 0; i < PAE_DMU_WORDS; i++)
		if (i != 20 && i != 23)
			writel(enc->dmu[i], enc->core + PAE_DMU(i));

	writel(frame->qp | (ctx->height / 16 - 1) << 16 |
	       (ctx->height / 48) << 24, enc->core + PAE_TAE_PICTURE);
	writel(BIT(10) | frame->qp << 4 | BIT(0), enc->core + PAE_TAE_CABAC);
	writel(PAE_STREAM_START, enc->core + PAE_TAE_WINDOW);
	writel(enc->window, enc->core + PAE_TAE_WINDOW_SIZE);
	writel(PAE_TAE_CMD_WINDOW, enc->core + PAE_TAE_CMD);
	writel(PAE_TAE_MODE_CODE | (frame->idr ? 0 : PAE_TAE_MODE_INTER),
	       enc->core + PAE_TAE_MODE);

	writel(PAE_TAE_CMD_CLEAR, enc->core + PAE_TAE_CMD);
	for (i = 0; i < frame->header_len; i += len) {
		u32 val = 0;

		for (len = 0; len < 4 && i + len < frame->header_len; len++)
			val = val << 8 | frame->header[i + len];
		writel(val, enc->core + PAE_TAE_HEADER);
		writel(PAE_TAE_CMD_HEADER(8 * len), enc->core + PAE_TAE_CMD);
	}

	reinit_completion(&enc->done);
	writel(PAE_TAE_CMD_START, enc->core + PAE_TAE_CMD);
}

static int fh_enc_run(struct fh_enc *enc, struct fh_enc_ctx *ctx,
		      struct fh_enc_frame *frame)
{
	u32 rec_pos, bytes;
	ktime_t start;
	int ret = 0;

	if (frame->idr)
		ctx->ring_pos = 0;
	rec_pos = (ctx->ring_pos + ctx->ring_blocks - PAE_RING_LEAD) %
		  ctx->ring_blocks;
	if (frame->idr)
		rec_pos = 0;

	mutex_lock(&enc->lock);
	ctx->have_ref = false;
	memset(ctx->mv->cpu, 0, ctx->mv->size);
	start = ktime_get();
	fh_enc_start(enc, ctx, frame, rec_pos);
	if (!wait_for_completion_timeout(&enc->done, HZ)) {
		dev_err_ratelimited(enc->dev, "encoder timeout, status %#x\n",
				    readl(enc->core + PAE_IRQ_STATUS));
		if (fh_enc_reset(enc))
			dev_err(enc->dev, "encoder does not reset\n");
		ret = -ETIMEDOUT;
		goto unlock;
	}

	bytes = DIV_ROUND_UP(enc->bits, 8);
	if (!bytes || bytes > ctx->stream->size - PAE_STREAM_START) {
		ret = -ENOSPC;
		goto unlock;
	}

	memcpy_fromio(ctx->contexts, enc->sram + PAE_SRAM_CONTEXTS,
		      PAE_CONTEXTS_SIZE);
	if (frame->idr)
		memcpy(ctx->idr_contexts, ctx->contexts, PAE_CONTEXTS_SIZE);
	ctx->ring_pos = rec_pos;
	ctx->parity = !ctx->parity;
	ctx->have_ref = true;
	frame->bytes = bytes + PAE_STREAM_START - FH_ENC_NAL_OFFSET;
	frame->busy_us = ktime_us_delta(enc->end, start);

unlock:
	mutex_unlock(&enc->lock);

	return ret;
}

static void fh_enc_ctx_free(struct fh_enc_ctx *ctx)
{
	struct fh_media_mem *mem[] = { ctx->ref_y, ctx->ref_c, ctx->mv,
				       ctx->mb[0], ctx->mb[1], ctx->stream };
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(mem); i++) {
		if (!IS_ERR_OR_NULL(mem[i])) {
			mem[i]->owner = NULL;
			fh_media_put(mem[i]);
		}
	}
	kfree(ctx);
}

static int fh_enc_config(struct fh_media_file *file, void __user *arg)
{
	struct fh_enc_config cfg;
	struct fh_enc_ctx *ctx;
	u32 mbw, mbh, luma;

	if (file->enc)
		return -EBUSY;
	if (copy_from_user(&cfg, arg, sizeof(cfg)))
		return -EFAULT;
	if (!cfg.width || cfg.width > PAE_MAX_WIDTH || !cfg.height ||
	    cfg.height > PAE_MAX_HEIGHT || cfg.stream_size < SZ_4K ||
	    cfg.stream_size > SZ_4M)
		return -EINVAL;

	ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	ctx->width = ALIGN(cfg.width, 32);
	ctx->height = ALIGN(cfg.height, 16);
	mbw = ctx->width / 16;
	mbh = ctx->height / 16;
	ctx->ring_blocks = DIV_ROUND_UP(ctx->height, PAE_RING_ROWS) +
			   PAE_RING_LEAD;
	luma = ctx->ring_blocks * PAE_RING_ROWS * ctx->width;

	ctx->ref_y = fh_media_alloc(file, luma);
	ctx->ref_c = fh_media_alloc(file, luma / 2);
	ctx->mv = fh_media_alloc(file, max(mbw * ALIGN(mbh * 2, 64),
					   mbh * ALIGN(mbw * 2, 64)) / 8);
	ctx->mb[0] = fh_media_alloc(file, mbw * mbh * 16);
	ctx->mb[1] = fh_media_alloc(file, mbw * mbh * 16);
	ctx->stream = fh_media_alloc(file, cfg.stream_size);
	if (IS_ERR(ctx->ref_y) || IS_ERR(ctx->ref_c) || IS_ERR(ctx->mv) ||
	    IS_ERR(ctx->mb[0]) || IS_ERR(ctx->mb[1]) || IS_ERR(ctx->stream)) {
		fh_enc_ctx_free(ctx);
		return -ENOMEM;
	}

	cfg.width = ctx->width;
	cfg.height = ctx->height;
	cfg.stream_size = ctx->stream->size;
	cfg.stream_addr = ctx->stream->dma;
	if (copy_to_user(arg, &cfg, sizeof(cfg))) {
		fh_enc_ctx_free(ctx);
		return -EFAULT;
	}
	file->enc = ctx;

	return 0;
}

static int fh_enc_frame(struct fh_media_file *file, void __user *arg)
{
	struct fh_enc_ctx *ctx = file->enc;
	struct fh_media_mem *luma, *chroma;
	struct fh_enc_frame frame;
	u32 size;
	int ret;

	if (!ctx)
		return -EINVAL;
	if (copy_from_user(&frame, arg, sizeof(frame)))
		return -EFAULT;

	if (frame.qp > 51 || !frame.header_len ||
	    frame.header_len > sizeof(frame.header) ||
	    !IS_ALIGNED(frame.luma | frame.chroma, SZ_1K))
		return -EINVAL;
	if (!frame.idr && !ctx->have_ref)
		return -ENODATA;

	size = ctx->width * ctx->height;
	luma = fh_media_get(file->media, frame.luma, size);
	chroma = fh_media_get(file->media, frame.chroma, size / 2);
	ret = -EINVAL;
	if (luma && chroma)
		ret = fh_enc_run(file->media->enc, ctx, &frame);
	if (luma)
		fh_media_put(luma);
	if (chroma)
		fh_media_put(chroma);
	if (ret)
		return ret;

	return copy_to_user(arg, &frame, sizeof(frame)) ? -EFAULT : 0;
}

long fh_enc_ioctl(struct fh_media_file *file, unsigned int cmd,
		  void __user *arg)
{
	switch (cmd) {
	case FH_ENC_CONFIG:
		return fh_enc_config(file, arg);
	case FH_ENC_PICTURE:
		return fh_enc_frame(file, arg);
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

int fh_enc_probe(struct fh_media *media, struct platform_device *pdev)
{
	static const char * const clks[] = {
		"pae", "pae_hclk", "multi_pae", "pae_adpt",
	};
	struct device *dev = &pdev->dev;
	struct resource *res;
	struct fh_enc *enc;
	unsigned int i;
	int irq, ret;

	enc = devm_kzalloc(dev, sizeof(*enc), GFP_KERNEL);
	if (!enc)
		return -ENOMEM;

	enc->dev = dev;
	mutex_init(&enc->lock);
	init_completion(&enc->done);

	enc->core = devm_platform_ioremap_resource_byname(pdev, "pae");
	if (IS_ERR(enc->core))
		return PTR_ERR(enc->core);
	enc->tables = devm_platform_ioremap_resource_byname(pdev,
							    "pae-tables");
	if (IS_ERR(enc->tables))
		return PTR_ERR(enc->tables);
	res = platform_get_resource_byname(pdev, IORESOURCE_MEM, "sram");
	enc->sram = devm_ioremap_resource(dev, res);
	if (IS_ERR(enc->sram))
		return PTR_ERR(enc->sram);

	irq = platform_get_irq_byname(pdev, "pae");
	if (irq < 0)
		return irq;

	enc->num_clks = ARRAY_SIZE(clks);
	enc->clks = devm_kcalloc(dev, enc->num_clks, sizeof(*enc->clks),
				 GFP_KERNEL);
	if (!enc->clks)
		return -ENOMEM;
	for (i = 0; i < enc->num_clks; i++)
		enc->clks[i].id = clks[i];
	ret = devm_clk_bulk_get(dev, enc->num_clks, enc->clks);
	if (ret)
		return dev_err_probe(dev, ret, "no encoder clocks\n");

	ret = clk_bulk_prepare_enable(enc->num_clks, enc->clks);
	if (ret)
		return ret;

	ret = fh_enc_reset(enc);
	if (ret) {
		dev_err(dev, "the encoder does not reset\n");
		goto disable;
	}

	ret = devm_request_irq(dev, irq, fh_enc_irq, 0, "fh_enc", enc);
	if (ret)
		goto disable;

	media->enc = enc;

	return 0;

disable:
	clk_bulk_disable_unprepare(enc->num_clks, enc->clks);
	return ret;
}

void fh_enc_remove(struct fh_media *media)
{
	struct fh_enc *enc = media->enc;

	fh_enc_reset(enc);
	clk_bulk_disable_unprepare(enc->num_clks, enc->clks);
}
