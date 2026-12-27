// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fullhan FH8626V100 JPEG encoder: a picture to a whole file
 *
 * The registers are those of Difan Zhang's Linux 4.19 driver.
 *
 * Copyright (C) 2026 Difan Zhang
 * Copyright (C) 2026 OpenIPC
 */

#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/ktime.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/sizes.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/unaligned.h>

#include "fh_media.h"
#include "jpeg-tables.h"

#define JPEG_ID			0x00
#define JPEG_ID_VALUE		0x00038401
#define JPEG_STATUS		0x04
#define JPEG_STATUS_DONE	BIT(0)
#define JPEG_MODE		0x08
#define JPEG_MODE_VALUE		3
#define JPEG_BYTES		0x0c
#define JPEG_CTRL		0x10
#define JPEG_CTRL_START		0x80000001
#define JPEG_HEIGHT		0x14
#define JPEG_HEIGHT_FLAGS	0x0112
#define JPEG_WIDTH		0x1c
#define JPEG_STREAM_START	0x34
#define JPEG_STREAM_POS		0x38
#define JPEG_LUMA		0x3c
#define JPEG_CHROMA		0x40
#define JPEG_BLOCKS		0x44
#define JPEG_SLICE		0x4c
#define JPEG_STREAM_LIMIT	0x50
#define JPEG_STREAM_SIZE	0x54
#define JPEG_INPUT		0x58
#define JPEG_INPUT_STRIDE	GENMASK(31, 16)
#define JPEG_INPUT_ROTATE	GENMASK(9, 8)
#define JPEG_INPUT_MEMORY	(2 << 4 | 1)
#define JPEG_CHIP		0x5c
#define JPEG_CHIP_ON		BIT(31)
#define JPEG_BURST		0x64
#define JPEG_QUANT		0x80
#define JPEG_HUFF		0x100
#define JPEG_DHT		0x400

#define JPEG_MAX_STREAM		0x00fffff0
#define JPEG_MIN_SIZE		64

#define PMU_BUSY		0x2038
#define PMU_BUSY_JPEG		BIT(14)

struct fh_jpeg {
	struct device *dev;
	void __iomem *regs;
	struct regmap *pmu;
	struct clk_bulk_data clks[2];
	/* One picture at a time */
	struct mutex lock;
	struct completion done;
	u32 bytes;
	ktime_t end;
	bool dead;
};

static irqreturn_t fh_jpeg_irq(int irq, void *data)
{
	struct fh_jpeg *jpeg = data;
	u32 status = readl(jpeg->regs + JPEG_STATUS);

	if (!status)
		return IRQ_NONE;

	writel(status, jpeg->regs + JPEG_STATUS);
	if (status & JPEG_STATUS_DONE) {
		jpeg->bytes = readl(jpeg->regs + JPEG_BYTES);
		jpeg->end = ktime_get();
		complete(&jpeg->done);
	}

	return IRQ_HANDLED;
}

static int fh_jpeg_idle(struct fh_jpeg *jpeg)
{
	u32 val;

	return regmap_read_poll_timeout(jpeg->pmu, PMU_BUSY, val,
					!(val & PMU_BUSY_JPEG), 50, 100000);
}

static void fh_jpeg_tables(struct fh_jpeg *jpeg)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(jpeg_huff); i++)
		writel(jpeg_huff[i], jpeg->regs + JPEG_HUFF + i * 4);
	for (i = 0; i < sizeof(jpeg_dht); i += 4)
		writel(get_unaligned_le32(jpeg_dht + i),
		       jpeg->regs + JPEG_DHT + i);
}

/*
 * The chroma lines past the picture are in blocks that show: repeat the
 * last one in them. Those of the luma are in blocks of their own.
 */
static void fh_jpeg_pad(struct fh_media_mem *mem, const struct fh_jpeg_frame *f)
{
	unsigned int row, rows = f->height / 2;
	u8 *chroma = (u8 *)mem->cpu + (f->chroma - mem->dma);

	for (row = rows; row < ALIGN(f->height, 16) / 2; row++)
		memcpy(chroma + row * f->stride,
		       chroma + (rows - 1) * f->stride, f->stride);
}

static void fh_jpeg_start(struct fh_jpeg *jpeg, struct fh_media_mem *stream,
			  const struct fh_jpeg_frame *f)
{
	void __iomem *regs = jpeg->regs;
	u32 width = ALIGN(f->width, 16), height = ALIGN(f->height, 16);
	u32 size = min_t(u32, stream->size, JPEG_MAX_STREAM);
	unsigned int i;

	if (f->rotate & 1)
		swap(width, height);

	writel(readl(regs + JPEG_CHIP) | JPEG_CHIP_ON, regs + JPEG_CHIP);
	writel(height << 16 | JPEG_HEIGHT_FLAGS, regs + JPEG_HEIGHT);
	writel(width << 16, regs + JPEG_WIDTH);
	writel(f->luma, regs + JPEG_LUMA);
	writel(f->chroma, regs + JPEG_CHROMA);
	writel((height / 16 - 1) << 16 | (width / 16 - 1), regs + JPEG_BLOCKS);
	writel(FIELD_PREP(JPEG_INPUT_STRIDE, f->stride) |
	       FIELD_PREP(JPEG_INPUT_ROTATE, f->rotate) | JPEG_INPUT_MEMORY,
	       regs + JPEG_INPUT);
	writel(IS_ALIGNED(f->stride, 64) ? 7 : IS_ALIGNED(f->stride, 32) ? 3 : 1,
	       regs + JPEG_BURST);
	writel(JPEG_MODE_VALUE, regs + JPEG_MODE);
	writel(stream->dma, regs + JPEG_STREAM_START);
	writel(stream->dma, regs + JPEG_STREAM_POS);
	writel(size, regs + JPEG_STREAM_LIMIT);
	writel(size, regs + JPEG_STREAM_SIZE);
	writel(0, regs + JPEG_SLICE);
	for (i = 0; i < sizeof(f->quant); i += 4)
		writel(get_unaligned_le32(f->quant + i), regs + JPEG_QUANT + i);

	writel(readl(regs + JPEG_STATUS), regs + JPEG_STATUS);
	reinit_completion(&jpeg->done);
	writel(JPEG_CTRL_START, regs + JPEG_CTRL);
}

/* The count can miss the end of the EOI marker, or some padding before it */
static u32 fh_jpeg_length(const struct fh_media_mem *stream, u32 bytes)
{
	u32 size = min_t(u32, stream->size, JPEG_MAX_STREAM), end;
	const u8 *p = stream->cpu;

	if (bytes < 4 || bytes > size)
		return 0;
	for (end = bytes; end <= min(size, bytes + 17); end++)
		if (p[end - 2] == 0xff && p[end - 1] == 0xd9)
			return end;

	return 0;
}

static int fh_jpeg_run(struct fh_jpeg *jpeg, struct fh_media_mem *stream,
		       struct fh_jpeg_frame *f)
{
	unsigned long left;
	ktime_t start;
	int ret = 0;

	mutex_lock(&jpeg->lock);
	if (jpeg->dead) {
		ret = -ENODEV;
		goto unlock;
	}

	start = ktime_get();
	fh_jpeg_start(jpeg, stream, f);
	left = wait_for_completion_timeout(&jpeg->done, HZ);
	if (fh_jpeg_idle(jpeg) ||
	    readl(jpeg->regs + JPEG_ID) != JPEG_ID_VALUE) {
		/* No reset is known, and it may write yet: keep its memory */
		dev_err(jpeg->dev, "the JPEG encoder hangs\n");
		jpeg->dead = true;
		__module_get(THIS_MODULE);
		ret = -EIO;
		goto unlock;
	}
	if (!left) {
		dev_warn_ratelimited(jpeg->dev, "JPEG picture not finished\n");
		fh_jpeg_tables(jpeg);
		ret = -ETIMEDOUT;
		goto unlock;
	}

	f->bytes = fh_jpeg_length(stream, jpeg->bytes);
	f->busy_us = ktime_us_delta(jpeg->end, start);
	if (!f->bytes)
		ret = -ENOSPC;

unlock:
	mutex_unlock(&jpeg->lock);

	return ret;
}

static int fh_jpeg_config(struct fh_media_file *file, void __user *arg)
{
	struct fh_jpeg_config cfg;
	struct fh_media_mem *mem;

	if (file->jpeg)
		return -EBUSY;
	if (copy_from_user(&cfg, arg, sizeof(cfg)))
		return -EFAULT;
	if (cfg.stream_size < SZ_4K || cfg.stream_size > SZ_16M)
		return -EINVAL;

	mem = fh_media_alloc(file, cfg.stream_size);
	if (IS_ERR(mem))
		return PTR_ERR(mem);

	cfg.stream_size = mem->size;
	cfg.stream_addr = mem->dma;
	file->jpeg = mem;
	if (copy_to_user(arg, &cfg, sizeof(cfg))) {
		fh_jpeg_release(file);
		return -EFAULT;
	}

	return 0;
}

static int fh_jpeg_picture(struct fh_media_file *file, void __user *arg)
{
	struct fh_media_mem *luma, *chroma;
	struct fh_jpeg_frame f;
	u32 size;
	int ret;

	if (!file->jpeg)
		return -EINVAL;
	if (copy_from_user(&f, arg, sizeof(f)))
		return -EFAULT;
	if (f.width < JPEG_MIN_SIZE || f.width > FH_JPEG_MAX_SIZE ||
	    f.height < JPEG_MIN_SIZE || f.height > FH_JPEG_MAX_SIZE ||
	    f.width & 1 || f.height & 1 || f.rotate > 3 ||
	    !IS_ALIGNED(f.stride, 16) || f.stride > FH_JPEG_MAX_SIZE ||
	    f.stride < ALIGN(f.width, 16) ||
	    !IS_ALIGNED(f.luma | f.chroma, 64) ||
	    memchr(f.quant, 0, sizeof(f.quant)))
		return -EINVAL;

	size = f.stride * ALIGN(f.height, 16);
	luma = fh_media_get(file->media, f.luma, size);
	chroma = fh_media_get(file->media, f.chroma, size / 2);
	ret = -EINVAL;
	if (luma && chroma) {
		fh_jpeg_pad(chroma, &f);
		ret = fh_jpeg_run(file->media->jpeg, file->jpeg, &f);
		if (ret == -EIO) {
			kref_get(&file->jpeg->ref);
			return ret;
		}
	}
	if (luma)
		fh_media_put(luma);
	if (chroma)
		fh_media_put(chroma);
	if (ret)
		return ret;

	return copy_to_user(arg, &f, sizeof(f)) ? -EFAULT : 0;
}

long fh_jpeg_ioctl(struct fh_media_file *file, unsigned int cmd,
		   void __user *arg)
{
	switch (cmd) {
	case FH_JPEG_CONFIG:
		return fh_jpeg_config(file, arg);
	case FH_JPEG_PICTURE:
		return fh_jpeg_picture(file, arg);
	default:
		return -ENOTTY;
	}
}

void fh_jpeg_release(struct fh_media_file *file)
{
	if (file->jpeg) {
		file->jpeg->owner = NULL;
		fh_media_put(file->jpeg);
	}
	file->jpeg = NULL;
}

int fh_jpeg_probe(struct fh_media *media, struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct fh_jpeg *jpeg;
	int irq, ret;
	u32 id;

	jpeg = devm_kzalloc(dev, sizeof(*jpeg), GFP_KERNEL);
	if (!jpeg)
		return -ENOMEM;

	jpeg->dev = dev;
	mutex_init(&jpeg->lock);
	init_completion(&jpeg->done);

	jpeg->regs = devm_platform_ioremap_resource_byname(pdev, "jpeg");
	if (IS_ERR(jpeg->regs))
		return PTR_ERR(jpeg->regs);
	jpeg->pmu = syscon_regmap_lookup_by_phandle(dev->of_node,
						    "fullhan,pmu");
	if (IS_ERR(jpeg->pmu))
		return PTR_ERR(jpeg->pmu);
	irq = platform_get_irq_byname(pdev, "jpeg");
	if (irq < 0)
		return irq;

	jpeg->clks[0].id = "jpeg";
	jpeg->clks[1].id = "jpeg_hclk";
	ret = devm_clk_bulk_get(dev, ARRAY_SIZE(jpeg->clks), jpeg->clks);
	if (ret)
		return dev_err_probe(dev, ret, "no JPEG clocks\n");
	ret = clk_bulk_prepare_enable(ARRAY_SIZE(jpeg->clks), jpeg->clks);
	if (ret)
		return ret;

	id = readl(jpeg->regs + JPEG_ID);
	if (id != JPEG_ID_VALUE) {
		dev_err(dev, "unknown JPEG encoder %#x\n", id);
		ret = -ENODEV;
		goto disable;
	}
	fh_jpeg_tables(jpeg);
	writel(readl(jpeg->regs + JPEG_STATUS), jpeg->regs + JPEG_STATUS);
	ret = devm_request_irq(dev, irq, fh_jpeg_irq, 0, "fh_jpeg", jpeg);
	if (ret)
		goto disable;

	media->jpeg = jpeg;

	return 0;

disable:
	clk_bulk_disable_unprepare(ARRAY_SIZE(jpeg->clks), jpeg->clks);
	return ret;
}

void fh_jpeg_remove(struct fh_media *media)
{
	struct fh_jpeg *jpeg = media->jpeg;

	clk_bulk_disable_unprepare(ARRAY_SIZE(jpeg->clks), jpeg->clks);
}
