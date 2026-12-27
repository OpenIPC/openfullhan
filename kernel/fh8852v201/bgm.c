// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fullhan FH8852V201 background model (BGM): what of the input is off its
 * background, by blocks of 8x8, and for the encoder how sure that is, by
 * blocks of 16x16
 *
 * Five stages run one after the other on a kick: the model itself, the runs
 * of its foreground, the confidence, its scaler and a filter. Each loads its
 * registers from memory.
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>

#include "fh_media.h"

#define BGM_CONTROL		0x000
#define BGM_CONTROL_KICK	BIT(0)
#define BGM_CONTROL_RESET	BIT(4)
#define BGM_VERSION		0x004
#define BGM_VERSION_KIND	GENMASK(1, 0)
#define BGM_IRQ_STATUS		0x00c
#define BGM_IRQ_ENABLE		0x010
#define BGM_IRQ_DONE		BIT(8)
#define BGM_BUS_ERROR0		0x018
#define BGM_BUS_ERROR1		0x040
#define BGM_STAGES_OFF		0x100
#define BGM_STAGES_ALL_ON	0x480
#define BGM_STAGES_NO_GAUSS	BIT(5)
#define BGM_PACKAGE_FLAG	0x104
#define BGM_DOWNSCALE		0x108
#define BGM_PACKAGE_ADDR	0x110
#define BGM_STAGE_SIZE		0x114
#define BGM_ORDER		0x118
#define BGM_ORDER_LAST		0x11c
#define BGM_AUTO_CLOCK		0x124
#define BGM_AUTO_CLOCK_ALL	0x7a
#define BGM_FOREGROUND_NUM	0x100c
#define BGM_OFF_NUM		0x202c
#define BGM_CHANGED_NUM		0x2030
#define BGM_NUM			GENMASK(17, 0)
#define BGM_FILTER(b)		(0x601c + (b) * 0x200)
#define BGM_FILTER_ONE		(0x100 << 10)

/* The registers each stage has from its package */
#define BGM_MODEL		0x1000
#define BGM_MODEL_SINGLE	BIT(16)
#define BGM_MODEL_ADDR		0x1008
#define BGM_MODEL_MULTI		0x1010
#define BGM_MODEL_MULTI_ON	BIT(31)
#define BGM_MODEL_FOREGROUND	BIT(3)
#define BGM_MULTI_ADDR		0x101c
#define BGM_FOREGROUND_ADDR	0x1020
#define BGM_DIFF		0x2000
#define BGM_DIFF_OFF		BIT(4)
#define BGM_RUN_NUM_ADDR	0x2014
#define BGM_RUN_POS_ADDR	0x2018
#define BGM_PREVIOUS_ADDR	0x201c
#define BGM_BACKGROUND_ADDR	0x2020
#define BGM_OFF_ADDR		0x2028
#define BGM_CURRENT_ADDR	0x2038
#define BGM_FILTER_CFG		0x3000
#define BGM_CONNECT		0x4000
#define BGM_CONFIDENCE		0x5000
#define BGM_SCALER		0x6000

#define BGM_ALIGN		128
#define BGM_PACKAGE_WORDS	(BGM_ALIGN * 2 / 4)
#define BGM_CELLS_MIN		SZ_1K
#define BGM_MAX_WIDTH		512
#define BGM_MAX_HEIGHT		270
#define BGM_TIMEOUT_MS		200
#define BGM_FRESH_MS		500
/* The variances creep up: start them over */
#define BGM_RESEED		1300

/* By the version register, as is the other value the multiple Gaussians */
enum { BGM_KIND_SINGLE = 1, BGM_KIND_PLAIN = 2 };

/* In the order they run */
enum bgm_stage { ST_MODEL, ST_CONNECT, ST_CONFIDENCE, ST_SCALER, ST_FILTER,
		 BGM_STAGES };

struct bgm_plane {
	void *cpu;
	u32 dma;
};

struct fh_bgm {
	struct fh_media *media;
	void __iomem *regs;
	int irq;

	/* Starts and stops */
	struct mutex lock;
	struct fh_media_file *owner;
	struct fh_media_mem *mem;
	struct clk *clks[2];
	unsigned int max_width, max_height;
	unsigned int kind;
	bool running;

	/* A picture's run, in the work */
	struct work_struct work;
	struct completion done;
	unsigned int width, height;
	bool dead;
	struct bgm_plane package[BGM_STAGES];
	struct bgm_plane background, gauss, plane, run_num, run_pos;
	struct bgm_plane confidence, middle, cells;
	unsigned int age;		/* pictures since the variances' start */
	unsigned int level, base_level;
	int left;			/* of the background's time */

	/* What came of the last one */
	struct mutex result_lock;
	struct fh_bgm_state state;
	unsigned long when;
	unsigned int map_width, map_height;
	u8 *map;
};

static const char * const bgm_clocks[] = { "bgm_hclk_gate", "bgm_clk" };

/* Percent of the picture that is off it, and how long a background is kept */
static const u8 bgm_level_from[] = { 8, 15, 25, 35 };
static const u16 bgm_level_pictures[] = { 380, 330, 270, 220, 160 };

static irqreturn_t bgm_irq(int irq, void *data)
{
	struct fh_bgm *bgm = data;
	u32 status = readl(bgm->regs + BGM_IRQ_STATUS);

	if (!status)
		return IRQ_NONE;
	writel(status, bgm->regs + BGM_IRQ_STATUS);
	if (status & BGM_IRQ_DONE)
		complete(&bgm->done);

	return IRQ_HANDLED;
}

/* A command: how many words go to which register; whole pairs of words */
static u32 *bgm_command(u32 *p, unsigned int reg, const u32 *words,
			unsigned int num, bool last)
{
	*p++ = (last ? 0 : BIT(31)) | num << 24 | reg / 4;
	memcpy(p, words, num * 4);
	p += num;
	if (!(num & 1))
		*p++ = 0;

	return p;
}

static u32 *bgm_package_head(struct fh_bgm *bgm, enum bgm_stage stage)
{
	u32 next = stage + 1 < BGM_STAGES ? bgm->package[stage + 1].dma : 0;

	memset(bgm->package[stage].cpu, 0, BGM_PACKAGE_WORDS * 4);

	return bgm_command(bgm->package[stage].cpu, BGM_PACKAGE_ADDR, &next, 1,
			   false);
}

static u32 bgm_size(unsigned int width, unsigned int height)
{
	return (width - 1) | (height - 1) << 16;
}

#define REG(base, reg)	[((reg) - (base)) / 4]

static void bgm_packages(struct fh_bgm *bgm, const struct fh_vpu_means *means)
{
	unsigned int width = bgm->width, height = bgm->height;
	const u32 flag = BIT(16);
	bool single = bgm->kind == BGM_KIND_SINGLE;
	bool plain = bgm->kind == BGM_KIND_PLAIN;
	u32 size = bgm_size(width, height);
	u32 half = bgm_size(width / 2, height / 2);
	const u32 model[12] = {
		REG(BGM_MODEL, BGM_MODEL) = 0x10 |
			(single ? BGM_MODEL_SINGLE : 0),
		REG(BGM_MODEL, 0x1004) = 0x00640464,
		REG(BGM_MODEL, BGM_MODEL_ADDR) = single ? bgm->gauss.dma : 0,
		REG(BGM_MODEL, BGM_MODEL_MULTI) = 0x02000204 |
			(plain ? 0 : BGM_MODEL_FOREGROUND) |
			(plain || single ? 0 : BGM_MODEL_MULTI_ON),
		REG(BGM_MODEL, 0x1014) = 0x64041964,
		REG(BGM_MODEL, 0x1018) = 0x1919,
		REG(BGM_MODEL, BGM_MULTI_ADDR) =
			plain || single ? 0 : bgm->gauss.dma,
		REG(BGM_MODEL, BGM_FOREGROUND_ADDR) = plain ? 0 :
						      bgm->plane.dma,
		/* Neighbours that make a block foreground: mask, number */
		REG(BGM_MODEL, 0x1024) = 0x000739c0 | 3 << 26,
		REG(BGM_MODEL, 0x1028) = 0x01ffffff | 4 << 26,
	};
	const u32 diff[15] = {
		REG(BGM_DIFF, BGM_DIFF) = 0x0f0f0006 | (plain ? BGM_DIFF_OFF :
							0),
		REG(BGM_DIFF, 0x2004) = 0x000739c0 | 3 << 26,
		REG(BGM_DIFF, 0x2008) = 0x000739c0 | 6 << 26 | BIT(31),
		REG(BGM_DIFF, 0x200c) = 0x000739c0 | 4 << 26,
		REG(BGM_DIFF, 0x2010) = 0x0f0f,
		REG(BGM_DIFF, BGM_RUN_NUM_ADDR) = bgm->run_num.dma,
		REG(BGM_DIFF, BGM_RUN_POS_ADDR) = bgm->run_pos.dma,
		REG(BGM_DIFF, BGM_PREVIOUS_ADDR) = means->dma[1],
		REG(BGM_DIFF, BGM_BACKGROUND_ADDR) = bgm->background.dma,
		REG(BGM_DIFF, BGM_OFF_ADDR) = plain ? bgm->plane.dma : 0,
		REG(BGM_DIFF, BGM_CURRENT_ADDR) = means->dma[0],
	};
	const u32 connect[4] = {
		(height - 1) << 4 | 127 << 16, bgm->run_num.dma,
		bgm->run_pos.dma, bgm->cells.dma,
	};
	const u32 confidence[11] = {
		0x004a0001, 0x00740080, ~0, ~0, ~0, ~0, bgm->plane.dma,
		bgm->cells.dma, bgm->middle.dma, bgm->middle.dma,
	};
	const u32 scaler[7] = {
		width | (width / 2) << 16, height | (height / 2) << 16, 0xff,
		0, 0, bgm->middle.dma, bgm->cells.dma,
	};
	const u32 filter[4] = {
		0x01020100, 0x00ff0000, bgm->cells.dma,
		bgm->confidence.dma,
	};
	u32 *p;

	p = bgm_package_head(bgm, ST_MODEL);
	p = bgm_command(p, BGM_PACKAGE_FLAG, &flag, 1, false);
	p = bgm_command(p, BGM_STAGE_SIZE, &size, 1, false);
	p = bgm_command(p, BGM_MODEL, model, ARRAY_SIZE(model), false);
	bgm_command(p, BGM_DIFF, diff, ARRAY_SIZE(diff), true);

	p = bgm_package_head(bgm, ST_CONNECT);
	bgm_command(p, BGM_CONNECT, connect, ARRAY_SIZE(connect), true);

	p = bgm_package_head(bgm, ST_CONFIDENCE);
	bgm_command(p, BGM_CONFIDENCE, confidence, ARRAY_SIZE(confidence),
		    true);

	p = bgm_package_head(bgm, ST_SCALER);
	p = bgm_command(p, BGM_PACKAGE_FLAG, &flag, 1, false);
	bgm_command(p, BGM_SCALER, scaler, ARRAY_SIZE(scaler), true);

	p = bgm_package_head(bgm, ST_FILTER);
	p = bgm_command(p, BGM_PACKAGE_FLAG, &flag, 1, false);
	p = bgm_command(p, BGM_STAGE_SIZE, &half, 1, false);
	bgm_command(p, BGM_FILTER_CFG, filter, ARRAY_SIZE(filter), true);
}

/* Bytes of the Gaussians a block */
static unsigned int bgm_gauss_size(const struct fh_bgm *bgm)
{
	switch (bgm->kind) {
	case BGM_KIND_SINGLE:
		return 8;
	case BGM_KIND_PLAIN:
		return 0;
	default:
		return 24;
	}
}

/* Where each plane is, from offset 0; what they take in all */
static size_t bgm_layout(struct fh_bgm *bgm, struct fh_media_mem *mem)
{
	unsigned int width = bgm->max_width, height = bgm->max_height, i;
	unsigned int blocks = width * height;
	const struct {
		struct bgm_plane *plane;
		unsigned int size;
	} planes[] = {
		{ &bgm->package[0], BGM_PACKAGE_WORDS * 4 },
		{ &bgm->package[1], BGM_PACKAGE_WORDS * 4 },
		{ &bgm->package[2], BGM_PACKAGE_WORDS * 4 },
		{ &bgm->package[3], BGM_PACKAGE_WORDS * 4 },
		{ &bgm->package[4], BGM_PACKAGE_WORDS * 4 },
		{ &bgm->background, blocks },
		{ &bgm->gauss, blocks * bgm_gauss_size(bgm) },
		{ &bgm->plane, DIV_ROUND_UP(width, 32) * 4 * height },
		{ &bgm->run_num, height * 2 },
		{ &bgm->run_pos, DIV_ROUND_UP(blocks, 2) * 4 },
		{ &bgm->confidence, blocks / 4 },
		{ &bgm->middle, blocks },
		{ &bgm->cells, max_t(u32, blocks / 4, BGM_CELLS_MIN) },
	};
	size_t offset = 0;

	for (i = 0; i < ARRAY_SIZE(planes); i++) {
		if (mem) {
			planes[i].plane->cpu = mem->cpu + offset;
			planes[i].plane->dma = mem->dma + offset;
		}
		offset += ALIGN(planes[i].size, BGM_ALIGN);
	}

	return offset;
}

/* Each block's mean, and the variance with it */
static void bgm_seed(struct fh_bgm *bgm, const u8 *luma)
{
	unsigned int i, blocks = bgm->width * bgm->height;
	u32 *g = bgm->gauss.cpu;

	for (i = 0; i < blocks; i++) {
		if (bgm->kind == BGM_KIND_SINGLE) {
			*g++ = luma[i] << 13;
			*g++ = 0x32000;
		} else if (bgm->kind != BGM_KIND_PLAIN) {
			*g++ = 0x400 << 20 | luma[i] << 12;
			*g++ = 0xc8ffff06;
			*g++ = 0x400 << 20 | luma[i] << 12;
			*g++ = 0xc8000006;
			*g++ = 0x400 << 20 | luma[i] << 12;
			*g++ = 0xc8000006;
		}
	}
	bgm->age = 0;
}

/* A new view: all of it background */
static void bgm_begin(struct fh_bgm *bgm, const struct fh_vpu_means *means)
{
	bgm->width = means->width;
	bgm->height = means->height;
	memcpy(bgm->background.cpu, means->cpu, bgm->width * bgm->height);
	bgm_seed(bgm, means->cpu);
	mutex_lock(&bgm->result_lock);
	bgm->state.background++;
	mutex_unlock(&bgm->result_lock);
	bgm->level = 0;
	bgm->base_level = 0;
	bgm->left = bgm_level_pictures[0];
}

/*
 * The background is a picture, and the encoder codes it whole. It is kept
 * for long while little moves, and taken anew when its time is over; if more
 * moves than then, that waits some 8 % longer for each level.
 */
static bool bgm_new_background(struct fh_bgm *bgm, unsigned int percent)
{
	unsigned int levels = ARRAY_SIZE(bgm_level_from), allowed;
	int left;

	for (bgm->level = 0; bgm->level < levels; bgm->level++)
		if (percent < bgm_level_from[bgm->level])
			break;
	left = --bgm->left;
	if (left > 0)
		return false;
	for (allowed = bgm->base_level; allowed < levels; allowed++) {
		left += bgm_level_pictures[allowed] * 8 / 100;
		if (left > 0)
			break;
	}
	if (bgm->level > allowed && allowed + 1 < levels)
		return false;
	bgm->base_level = bgm->level;
	bgm->left = bgm_level_pictures[bgm->level];

	return true;
}

static int bgm_run(struct fh_bgm *bgm)
{
	void __iomem *regs = bgm->regs;
	bool plain = bgm->kind == BGM_KIND_PLAIN;

	/* Runs that nobody writes */
	memset(bgm->cells.cpu, 0xff, BGM_CELLS_MIN);
	writel(BGM_IRQ_DONE, regs + BGM_IRQ_ENABLE);
	writel(BGM_STAGES_ALL_ON | (plain ? BGM_STAGES_NO_GAUSS : 0),
	       regs + BGM_STAGES_OFF);
	writel(bgm->package[0].dma, regs + BGM_PACKAGE_ADDR);
	/* The stages' numbers, the first one's lowest */
	writel((plain ? 1 : 0) | 3 << 3 | 4 << 6 | 5 << 9 | 2 << 12,
	       regs + BGM_ORDER);
	writel(BGM_STAGES - 1, regs + BGM_ORDER_LAST);
	writel(readl(regs + BGM_BUS_ERROR0), regs + BGM_BUS_ERROR0);
	writel(readl(regs + BGM_BUS_ERROR1), regs + BGM_BUS_ERROR1);

	reinit_completion(&bgm->done);
	wmb();
	writel(BGM_CONTROL_KICK, regs + BGM_CONTROL);
	if (!wait_for_completion_timeout(&bgm->done,
					 msecs_to_jiffies(BGM_TIMEOUT_MS)))
		return -ETIMEDOUT;
	rmb();

	return 0;
}

static void bgm_reset(struct fh_bgm *bgm)
{
	writel(0, bgm->regs + BGM_IRQ_ENABLE);
	writel(BGM_CONTROL_RESET, bgm->regs + BGM_CONTROL);
	udelay(50);
	writel(readl(bgm->regs + BGM_IRQ_STATUS), bgm->regs + BGM_IRQ_STATUS);
}

static void bgm_work(struct work_struct *work)
{
	struct fh_bgm *bgm = container_of(work, struct fh_bgm, work);
	u32 foreground, off, changed, blocks;
	struct fh_media_mem *input;
	struct fh_vpu_means means;

	if (bgm->dead || fh_vpu_means(bgm->media->vpu, &means) ||
	    means.width > bgm->max_width || means.height > bgm->max_height)
		return;
	input = fh_media_get(bgm->media, means.dma[0], means.size);
	if (!input)
		return;

	if (bgm->width != means.width || bgm->height != means.height)
		bgm_begin(bgm, &means);
	bgm_packages(bgm, &means);
	if (bgm_run(bgm)) {
		bgm_reset(bgm);
		bgm->dead = true;
		dev_err(bgm->media->dev, "background model stuck\n");
		goto put;
	}
	foreground = readl(bgm->regs + BGM_FOREGROUND_NUM) & BGM_NUM;
	off = readl(bgm->regs + BGM_OFF_NUM) & BGM_NUM;
	changed = readl(bgm->regs + BGM_CHANGED_NUM) & BGM_NUM;
	blocks = bgm->width * bgm->height;

	mutex_lock(&bgm->result_lock);
	bgm->map_width = bgm->width / 2;
	bgm->map_height = bgm->height / 2;
	memcpy(bgm->map, bgm->confidence.cpu, blocks / 4);
	bgm->state.pictures++;
	bgm->state.foreground = max(foreground, off);
	bgm->state.changed = changed;
	bgm->when = jiffies;
	if (bgm_new_background(bgm, min(max(foreground, off) * 100 / blocks,
					100u))) {
		memcpy(bgm->background.cpu, means.cpu, blocks);
		bgm->state.background++;
	}
	mutex_unlock(&bgm->result_lock);

	if (++bgm->age >= BGM_RESEED && bgm->kind == BGM_KIND_SINGLE)
		bgm_seed(bgm, means.cpu);
put:
	fh_media_put(input);
}

/* From the interrupt. One that comes while the last still runs is left out. */
void fh_bgm_picture_end(struct fh_bgm *bgm)
{
	if (bgm && READ_ONCE(bgm->running))
		schedule_work(&bgm->work);
}

static bool bgm_fresh(struct fh_bgm *bgm)
{
	return bgm->state.pictures &&
	       time_before(jiffies, bgm->when + msecs_to_jiffies(BGM_FRESH_MS));
}

/*
 * How sure it is that something moves in each block of 16x16 of a picture of
 * cols x rows, 0 to 7: where that is not the input's size, the most of what a
 * block covers.
 */
int fh_bgm_confidence(struct fh_bgm *bgm, u8 *map, unsigned int stride,
		      unsigned int cols, unsigned int rows)
{
	unsigned int x, y, i, k, x0, x1, y0, y1, w, h;
	int ret = -ENODATA;
	u8 most;

	mutex_lock(&bgm->result_lock);
	if (!bgm_fresh(bgm))
		goto unlock;
	w = bgm->map_width;
	h = bgm->map_height;
	for (y = 0; y < rows; y++) {
		y0 = y * h / rows;
		y1 = clamp(DIV_ROUND_UP((y + 1) * h, rows), y0 + 1, h);
		for (x = 0; x < cols; x++) {
			x0 = x * w / cols;
			x1 = clamp(DIV_ROUND_UP((x + 1) * w, cols), x0 + 1, w);
			most = 0;
			for (i = y0; i < y1; i++)
				for (k = x0; k < x1; k++)
					most = max(most, bgm->map[i * w + k]);
			map[y * stride + x] = most;
		}
	}
	ret = 0;
unlock:
	mutex_unlock(&bgm->result_lock);

	return ret;
}

static void bgm_stop(struct fh_bgm *bgm)
{
	if (!bgm->owner)
		return;

	WRITE_ONCE(bgm->running, false);
	cancel_work_sync(&bgm->work);
	bgm_reset(bgm);
	free_irq(bgm->irq, bgm);
	fh_media_clocks_off(bgm->clks, ARRAY_SIZE(bgm->clks));

	mutex_lock(&bgm->result_lock);
	memset(&bgm->state, 0, sizeof(bgm->state));
	kfree(bgm->map);
	bgm->map = NULL;
	mutex_unlock(&bgm->result_lock);
	bgm->mem->owner = NULL;
	fh_media_put(bgm->mem);
	bgm->mem = NULL;
	bgm->owner = NULL;
}

static int bgm_start(struct fh_media_file *file, void __user *arg)
{
	struct fh_bgm *bgm = file->media->bgm;
	struct device *dev = file->media->dev;
	struct fh_bgm_config cfg;
	struct fh_media_mem *mem;
	unsigned int i;
	int ret;

	if (copy_from_user(&cfg, arg, sizeof(cfg)))
		return -EFAULT;
	if (bgm->owner && bgm->owner != file)
		return -EBUSY;
	if (cfg.width && (cfg.width > BGM_MAX_WIDTH || !cfg.height ||
			  cfg.height > BGM_MAX_HEIGHT))
		return -EINVAL;

	bgm_stop(bgm);
	if (!cfg.width)
		return 0;

	/* The input's width in blocks may have been rounded down to 8 */
	bgm->max_width = min(ALIGN(cfg.width + 1, 8), (u32)BGM_MAX_WIDTH);
	bgm->max_height = ALIGN(cfg.height, 2);
	ret = fh_media_clocks_on(dev, bgm->clks, bgm_clocks,
				 ARRAY_SIZE(bgm_clocks));
	if (ret)
		return ret;
	bgm->kind = readl(bgm->regs + BGM_VERSION) & BGM_VERSION_KIND;
	bgm->map = kmalloc(bgm->max_width * bgm->max_height / 4, GFP_KERNEL);
	mem = fh_media_alloc(file, bgm_layout(bgm, NULL));
	if (IS_ERR(mem) || !bgm->map) {
		ret = IS_ERR(mem) ? PTR_ERR(mem) : -ENOMEM;
		goto free;
	}
	bgm_layout(bgm, mem);

	bgm_reset(bgm);
	ret = request_irq(bgm->irq, bgm_irq, 0, "fh_bgm", bgm);
	if (ret)
		goto free;
	writel(BGM_AUTO_CLOCK_ALL, bgm->regs + BGM_AUTO_CLOCK);
	writel(1, bgm->regs + BGM_DOWNSCALE);
	for (i = 0; i < 64; i++) {
		writel(BGM_FILTER_ONE, bgm->regs + BGM_FILTER(0) + i * 8);
		writel(0, bgm->regs + BGM_FILTER(0) + i * 8 + 4);
		writel(BGM_FILTER_ONE, bgm->regs + BGM_FILTER(1) + i * 8);
		writel(0, bgm->regs + BGM_FILTER(1) + i * 8 + 4);
	}

	bgm->mem = mem;
	bgm->owner = file;
	bgm->width = 0;
	bgm->dead = false;
	WRITE_ONCE(bgm->running, true);

	return 0;

free:
	if (!IS_ERR(mem)) {
		mem->owner = NULL;
		fh_media_put(mem);
	}
	kfree(bgm->map);
	bgm->map = NULL;
	fh_media_clocks_off(bgm->clks, ARRAY_SIZE(bgm->clks));

	return ret;
}

static int bgm_result(struct fh_bgm *bgm, void __user *arg)
{
	struct fh_bgm_result res;
	unsigned int x, y, stride;
	const u32 *plane;
	u8 __user *data;

	if (copy_from_user(&res, arg, sizeof(res)))
		return -EFAULT;
	if (!bgm->owner || !bgm->state.pictures)
		return -ENODATA;
	if (bgm->dead)
		return -EIO;
	res.width = bgm->map_width * 2;
	res.height = bgm->map_height * 2;
	if (res.size && res.size < res.width * res.height)
		return -ENOSPC;

	res.pictures = bgm->state.pictures;
	res.foreground = bgm->state.foreground;
	res.changed = bgm->state.changed;
	plane = bgm->plane.cpu;
	stride = DIV_ROUND_UP(res.width, 32);
	data = u64_to_user_ptr(res.data);
	for (y = 0; res.size && y < res.height; y++)
		for (x = 0; x < res.width; x++)
			if (put_user(plane[y * stride + x / 32] >> x % 32 & 1,
				     data++))
				return -EFAULT;

	return copy_to_user(arg, &res, sizeof(res)) ? -EFAULT : 0;
}

static int bgm_state(struct fh_bgm *bgm, void __user *arg)
{
	struct fh_bgm_state state;
	bool fresh;

	mutex_lock(&bgm->result_lock);
	state = bgm->state;
	fresh = bgm_fresh(bgm);
	mutex_unlock(&bgm->result_lock);
	if (!fresh)
		return -ENODATA;

	return copy_to_user(arg, &state, sizeof(state)) ? -EFAULT : 0;
}

long fh_bgm_ioctl(struct fh_media_file *file, unsigned int cmd,
		  void __user *arg)
{
	struct fh_bgm *bgm = file->media->bgm;
	long ret;

	switch (cmd) {
	case FH_BGM_STATE:
		return bgm_state(bgm, arg);
	case FH_BGM_CONFIG:
	case FH_BGM_RESULT:
		break;
	default:
		return -ENOTTY;
	}

	mutex_lock(&bgm->lock);
	if (cmd == FH_BGM_CONFIG) {
		ret = bgm_start(file, arg);
	} else {
		mutex_lock(&bgm->result_lock);
		ret = bgm_result(bgm, arg);
		mutex_unlock(&bgm->result_lock);
	}
	mutex_unlock(&bgm->lock);

	return ret;
}

void fh_bgm_release(struct fh_media_file *file)
{
	struct fh_bgm *bgm = file->media->bgm;

	mutex_lock(&bgm->lock);
	if (bgm->owner == file)
		bgm_stop(bgm);
	mutex_unlock(&bgm->lock);
}

void fh_bgm_show(struct fh_bgm *bgm, struct seq_file *s)
{
	mutex_lock(&bgm->lock);
	if (!bgm->owner)
		seq_puts(s, "stopped\n");
	else if (bgm->dead)
		seq_puts(s, "stuck\n");
	else
		seq_printf(s, "%ux%u, %u pictures, %u foreground, %u changed, %u backgrounds\n",
			   bgm->width, bgm->height, bgm->state.pictures,
			   bgm->state.foreground, bgm->state.changed,
			   bgm->state.background);
	mutex_unlock(&bgm->lock);
}

int fh_bgm_probe(struct fh_media *media, struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct fh_bgm *bgm;

	bgm = devm_kzalloc(dev, sizeof(*bgm), GFP_KERNEL);
	if (!bgm)
		return -ENOMEM;

	bgm->media = media;
	mutex_init(&bgm->lock);
	mutex_init(&bgm->result_lock);
	init_completion(&bgm->done);
	INIT_WORK(&bgm->work, bgm_work);
	bgm->regs = devm_ioremap_resource(dev,
					  platform_get_resource_byname(pdev,
								       IORESOURCE_MEM,
								       "bgm"));
	if (IS_ERR(bgm->regs))
		return PTR_ERR(bgm->regs);
	bgm->irq = platform_get_irq_byname(pdev, "bgm");
	if (bgm->irq < 0)
		return bgm->irq;
	media->bgm = bgm;

	return 0;
}

/* Every file is closed, and the model stopped with its own */
void fh_bgm_remove(struct fh_media *media)
{
	cancel_work_sync(&media->bgm->work);
}
