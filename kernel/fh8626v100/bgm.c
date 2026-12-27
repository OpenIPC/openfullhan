// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fullhan FH8626V100 background model (BGM): a Gaussian for each 8x8 block
 * of channel 0's picture, and which blocks are off it
 *
 * The register meanings, the parameters and the memory layout come from
 * Difan Zhang's Linux 4.19 driver for the block.
 *
 * Copyright (C) 2026 Difan Zhang
 * Copyright (C) 2026 OpenIPC
 */

#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/mfd/syscon.h>
#include <linux/regmap.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>

#include "fh_media.h"

#define BGM_CONTROL		0x00
#define BGM_CONTROL_STOP	BIT(0)
#define BGM_CONTROL_RUN		0x112		/* started by a kick */
#define BGM_STATUS		0x04
#define BGM_IRQ_ENABLE		0x08
#define BGM_IRQ_DONE		BIT(7)
#define BGM_DMU			0x0c
#define BGM_KICK		0x2c
#define BGM_PACKAGE_ADDR	0x38
#define BGM_HISTOGRAM		0x88
#define BGM_MULTI_GAUSS		0x8c
#define BGM_GAUSS_ADDR		0x90
#define BGM_BACKGROUND_ADDR	0x9c
#define BGM_STATE_ADDR		0xa0
#define BGM_FOREGROUND_NUM	0xbc
#define BGM_CHANGED_NUM		0xc4
#define BGM_NUM			GENMASK(17, 0)

/* The registers from 0x38 on as the engine loads them for a picture */
#define PKG_REGS		0xcc
#define PKG_SIZE		0x100
#define PKG_PREVIOUS		0x5c
#define PKG_CURRENT		0x60
#define PKG_DISTURB		0x6c
#define PKG_FOREGROUND		0x70
#define PKG_DIFF		0x74
#define PKG_RUN_NUM		0x78
#define PKG_RUN_POS0		0x7c
#define PKG_RUN_POS1		0x80

#define PMU_BGM			0x2038
#define PMU_BGM_BUSY		BIT(12)

#define BGM_ALIGN		128
#define BGM_MAX_WIDTH		240
#define BGM_MAX_HEIGHT		512
#define BGM_PERIOD_MS		100
#define BGM_TIMEOUT_MS		200
/* The variances creep up: start them over */
#define BGM_RESEED		1300

struct bgm_plane {
	void *cpu;
	u32 dma;
};

struct fh_bgm {
	struct fh_media *media;
	void __iomem *regs;
	struct regmap *pmu;
	struct clk_bulk_data clks[2];
	int irq;

	/* Starts and stops */
	struct mutex lock;
	struct fh_media_file *owner;
	struct fh_media_mem *mem;
	struct delayed_work work;
	struct completion done;
	/* It did not finish: its memory is its own from then on */
	bool dead;

	/* A picture's run against those who read the result */
	struct mutex run;
	unsigned int width, height;
	unsigned int slot;
	u32 pictures, foreground, changed;
	struct bgm_plane package, gauss, input[2], background, state;
	struct bgm_plane fg, disturb, diff, run_num, run_pos[2];
};

static const struct {
	u8 reg;
	u32 mask, val;
} bgm_params[] = {
	/* Detect; no histogram, no warm-up */
	{ 0x04, BIT(0) | BIT(8) | BIT(16), BIT(0) },
	{ 0x0c, 0x00ff1f1f, 16 | 10 << 8 | 50 << 16 },
	{ 0x10, 0x000033ff, 16 },
	/*
	 * Foreground: the difference squared over 100/16 of the variance,
	 * which is held between 4 and 100
	 */
	{ 0x14, 0x00ffffff, 100 | 4 << 8 | 100 << 16 },
	{ 0x18, ~0, 15 | 15 << 8 | 10 << 16 | 200U << 24 },
	/* Several Gaussians a block, which are off */
	{ 0x1c, 0x3ff33ff6, 32 << 4 | 32 << 20 | BIT(2) },
	{ 0x20, ~0, 100 | 25 << 8 | 4 << 16 | 100 << 24 },
	{ 0x24, 0x63ffffff, 25 | 25 << 8 | 160 << 16 },
	{ 0x28, ~0, 100 | 4 << 8 | 2 << 16 | 25 << 24 },
	{ 0x2c, 0x1f01ffff, 4 | 10 << 8 | 20 << 24 },
	{ 0x30, 0xffff7df0, 20 << 4 | 20 << 10 | 15 << 16 | 15 << 24 },
	/* Neighbours that make a block foreground: mask, number, enable */
	{ 0x34, 0xfdffffff, 0x000739c0 | 3 << 26 },
	{ 0x38, 0xfdffffff, 0x000739c0 | 3 << 26 },
	{ 0x3c, 0xfdffffff, 0x01ffffff | 4 << 26 },
	{ 0x40, 0xfdffffff, 0x000739c0 | 6 << 26 | BIT(31) },
	{ 0x44, 0xfdffffff, 0x000739c0 | 4 << 26 },
	{ 0x48, 0xfdffffff, 0x000739c0 | 6 << 26 | BIT(31) },
	{ 0x4c, 0xfdffffff, 0x000739c0 | 4 << 26 },
};

static irqreturn_t bgm_irq(int irq, void *data)
{
	struct fh_bgm *bgm = data;
	u32 status = readl(bgm->regs + BGM_STATUS);

	if (!status)
		return IRQ_NONE;
	writel(status, bgm->regs + BGM_STATUS);
	if (status & BGM_IRQ_DONE)
		complete(&bgm->done);

	return IRQ_HANDLED;
}

static void bgm_pkg(struct fh_bgm *bgm, unsigned int reg, u32 val)
{
	((u32 *)bgm->package.cpu)[reg / 4] = val;
}

/* Where each plane is, from offset 0; what they take in all */
static size_t bgm_layout(struct fh_bgm *bgm, unsigned int width,
			 unsigned int height, struct fh_media_mem *mem)
{
	unsigned int blocks = width * height, i;
	const struct {
		struct bgm_plane *plane;
		unsigned int size;
	} planes[] = {
		{ &bgm->package, PKG_SIZE },
		{ &bgm->gauss, blocks * 8 },
		{ &bgm->input[0], blocks },
		{ &bgm->input[1], blocks },
		{ &bgm->background, blocks },
		{ &bgm->state, blocks },
		{ &bgm->fg, blocks / 4 },
		{ &bgm->disturb, blocks / 8 },
		{ &bgm->diff, blocks / 2 },
		{ &bgm->run_num, height * 4 },
		{ &bgm->run_pos[0], blocks * 2 },
		{ &bgm->run_pos[1], blocks * 2 },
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

static void bgm_program(struct fh_bgm *bgm)
{
	static const u32 dmu[] = {
		0x20181008, 0x40383028, 0x00005048, 0x20181008,
		0x00383028, 0x08080808, 0x08080808,
	};
	u32 *pkg = bgm->package.cpu;
	void __iomem *regs = bgm->regs;
	unsigned int i;

	writel(BGM_CONTROL_RUN | BGM_CONTROL_STOP, regs + BGM_CONTROL);
	writel(0, regs + BGM_IRQ_ENABLE);
	writel(0, regs + BGM_KICK);
	writel(0, regs + 0x30);
	writel(bgm->package.dma, regs + BGM_PACKAGE_ADDR);
	writel(0x10000, regs + 0x3c);
	writel(0, regs + BGM_HISTOGRAM);
	writel(0, regs + BGM_MULTI_GAUSS);
	writel(bgm->gauss.dma, regs + BGM_GAUSS_ADDR);
	writel(bgm->background.dma, regs + BGM_BACKGROUND_ADDR);
	writel(bgm->state.dma, regs + BGM_STATE_ADDR);
	for (i = 0; i < ARRAY_SIZE(dmu); i++)
		writel(dmu[i], regs + BGM_DMU + i * 4);

	for (i = 0; i < PKG_REGS; i += 4)
		bgm_pkg(bgm, i, readl(regs + BGM_PACKAGE_ADDR + i));
	for (i = 0; i < ARRAY_SIZE(bgm_params); i++) {
		u32 old = pkg[bgm_params[i].reg / 4];

		bgm_pkg(bgm, bgm_params[i].reg,
			(old & ~bgm_params[i].mask) | bgm_params[i].val);
	}
	bgm_pkg(bgm, 0x08, (pkg[0x08 / 4] & ~0x01ff01ff) |
		(bgm->width - 1) | (bgm->height - 1) << 16);
	bgm_pkg(bgm, PKG_DISTURB, bgm->disturb.dma);
	bgm_pkg(bgm, PKG_FOREGROUND, bgm->fg.dma);
	bgm_pkg(bgm, PKG_DIFF, bgm->diff.dma);
	bgm_pkg(bgm, PKG_RUN_NUM, bgm->run_num.dma);
	bgm_pkg(bgm, PKG_RUN_POS0, bgm->run_pos[0].dma);
	bgm_pkg(bgm, PKG_RUN_POS1, bgm->run_pos[1].dma);
	writel(readl(regs + BGM_STATUS), regs + BGM_STATUS);
	writel(BGM_IRQ_DONE | BIT(0), regs + BGM_IRQ_ENABLE);
}

static void bgm_seed(struct fh_bgm *bgm)
{
	const u8 *input = bgm->input[bgm->slot].cpu;
	u32 *gauss = bgm->gauss.cpu;
	unsigned int i;

	/* The mean, and the variance with it */
	for (i = 0; i < bgm->width * bgm->height; i++) {
		gauss[2 * i] = input[i] << 13;
		gauss[2 * i + 1] = 0x32000;
	}
}

static int bgm_picture(struct fh_bgm *bgm)
{
	unsigned int blocks = bgm->width * bgm->height;
	struct bgm_plane *in = &bgm->input[bgm->slot];
	struct bgm_plane *last = &bgm->input[!bgm->slot];
	u32 val;
	int ret;

	ret = fh_vpu_means(bgm->media->vpu, in->cpu, bgm->width, bgm->height);
	if (ret)
		return 0;

	if (!bgm->pictures)
		memcpy(last->cpu, in->cpu, blocks);
	/* Most of the picture off the background: another light or view */
	if (!(bgm->pictures % BGM_RESEED) || bgm->foreground > blocks / 2) {
		memcpy(bgm->background.cpu, in->cpu, blocks);
		bgm_seed(bgm);
	}
	bgm_pkg(bgm, PKG_CURRENT, in->dma);
	bgm_pkg(bgm, PKG_PREVIOUS, last->dma);

	reinit_completion(&bgm->done);
	writel(BGM_CONTROL_RUN, bgm->regs + BGM_CONTROL);
	writel(readl(bgm->regs + BGM_KICK) | 1, bgm->regs + BGM_KICK);
	if (!wait_for_completion_timeout(&bgm->done,
					 msecs_to_jiffies(BGM_TIMEOUT_MS)))
		return -ETIMEDOUT;
	bgm->foreground = readl(bgm->regs + BGM_FOREGROUND_NUM) & BGM_NUM;
	bgm->changed = readl(bgm->regs + BGM_CHANGED_NUM) & BGM_NUM;
	writel(BGM_CONTROL_RUN | BGM_CONTROL_STOP, bgm->regs + BGM_CONTROL);

	/* It is done with the memory when the PMU says it is idle */
	ret = regmap_read_poll_timeout(bgm->pmu, PMU_BGM, val,
				       !(val & PMU_BGM_BUSY), 100,
				       BGM_TIMEOUT_MS * 1000);
	if (ret)
		return ret;
	bgm->pictures++;
	bgm->slot = !bgm->slot;

	return 0;
}

static void bgm_work(struct work_struct *work)
{
	struct fh_bgm *bgm = container_of(to_delayed_work(work), struct fh_bgm,
					  work);
	int ret;

	mutex_lock(&bgm->run);
	ret = bgm_picture(bgm);
	if (ret) {
		writel(BGM_CONTROL_RUN | BGM_CONTROL_STOP,
		       bgm->regs + BGM_CONTROL);
		writel(0, bgm->regs + BGM_IRQ_ENABLE);
		bgm->dead = true;
		dev_err(bgm->media->dev, "background model stuck: %d\n", ret);
	} else {
		schedule_delayed_work(&bgm->work,
				      msecs_to_jiffies(BGM_PERIOD_MS));
	}
	mutex_unlock(&bgm->run);
}

static void bgm_stop(struct fh_bgm *bgm)
{
	if (!bgm->owner)
		return;

	cancel_delayed_work_sync(&bgm->work);
	writel(BGM_CONTROL_RUN | BGM_CONTROL_STOP, bgm->regs + BGM_CONTROL);
	writel(0, bgm->regs + BGM_IRQ_ENABLE);
	disable_irq(bgm->irq);
	clk_bulk_disable_unprepare(ARRAY_SIZE(bgm->clks), bgm->clks);

	bgm->mem->owner = NULL;
	if (!bgm->dead)
		fh_media_put(bgm->mem);
	bgm->mem = NULL;
	bgm->owner = NULL;
}

static int bgm_start(struct fh_media_file *file, void __user *arg)
{
	struct fh_bgm *bgm = file->media->bgm;
	struct fh_bgm_config cfg;
	struct fh_media_mem *mem;
	int ret;

	if (copy_from_user(&cfg, arg, sizeof(cfg)))
		return -EFAULT;
	if (bgm->owner && bgm->owner != file)
		return -EBUSY;
	if (cfg.width && (cfg.width > BGM_MAX_WIDTH || cfg.width % 8 ||
			  !cfg.height || cfg.height > BGM_MAX_HEIGHT))
		return -EINVAL;

	bgm_stop(bgm);
	if (!cfg.width)
		return 0;
	if (bgm->dead)
		return -EIO;

	cfg.height = ALIGN(cfg.height, 8);
	mem = fh_media_alloc(file, bgm_layout(bgm, cfg.width, cfg.height,
					      NULL));
	if (IS_ERR(mem))
		return PTR_ERR(mem);
	ret = clk_bulk_prepare_enable(ARRAY_SIZE(bgm->clks), bgm->clks);
	if (ret) {
		mem->owner = NULL;
		fh_media_put(mem);
		return ret;
	}

	bgm_layout(bgm, cfg.width, cfg.height, mem);
	bgm->mem = mem;
	bgm->owner = file;
	bgm->width = cfg.width;
	bgm->height = cfg.height;
	bgm->slot = 0;
	bgm->pictures = 0;
	bgm->foreground = 0;
	bgm->changed = 0;
	bgm_program(bgm);
	enable_irq(bgm->irq);
	schedule_delayed_work(&bgm->work, 0);

	return 0;
}

static int bgm_result(struct fh_bgm *bgm, void __user *arg)
{
	struct fh_bgm_result res;
	unsigned int i;
	const u8 *fg;
	u8 __user *data;

	if (copy_from_user(&res, arg, sizeof(res)))
		return -EFAULT;
	if (!bgm->owner)
		return -ENODATA;
	if (bgm->dead)
		return -EIO;
	if (res.size && res.size < bgm->width * bgm->height)
		return -ENOSPC;

	res.width = bgm->width;
	res.height = bgm->height;
	res.pictures = bgm->pictures;
	res.foreground = bgm->foreground;
	res.changed = bgm->changed;
	/* Two bits a block, the lower one the foreground */
	fg = bgm->fg.cpu;
	data = u64_to_user_ptr(res.data);
	for (i = 0; res.size && i < res.width * res.height; i++)
		if (put_user(fg[i / 4] >> i % 4 * 2 & 1, data + i))
			return -EFAULT;

	return copy_to_user(arg, &res, sizeof(res)) ? -EFAULT : 0;
}

long fh_bgm_ioctl(struct fh_media_file *file, unsigned int cmd,
		  void __user *arg)
{
	struct fh_bgm *bgm = file->media->bgm;
	int ret;

	if (cmd != FH_BGM_CONFIG && cmd != FH_BGM_RESULT)
		return -ENOTTY;
	if (!bgm)
		return -ENODEV;

	mutex_lock(&bgm->lock);
	if (cmd == FH_BGM_CONFIG) {
		ret = bgm_start(file, arg);
	} else {
		mutex_lock(&bgm->run);
		ret = bgm_result(bgm, arg);
		mutex_unlock(&bgm->run);
	}
	mutex_unlock(&bgm->lock);

	return ret;
}

void fh_bgm_release(struct fh_media_file *file)
{
	struct fh_bgm *bgm = file->media->bgm;

	if (!bgm)
		return;

	mutex_lock(&bgm->lock);
	if (bgm->owner == file)
		bgm_stop(bgm);
	mutex_unlock(&bgm->lock);
}

void fh_bgm_show(struct fh_bgm *bgm, struct seq_file *s)
{
	mutex_lock(&bgm->lock);
	if (bgm->dead)
		seq_puts(s, "stuck\n");
	else if (!bgm->owner)
		seq_puts(s, "stopped\n");
	else
		seq_printf(s, "%ux%u, %u pictures, %u foreground, %u changed\n",
			   bgm->width, bgm->height, bgm->pictures,
			   bgm->foreground, bgm->changed);
	mutex_unlock(&bgm->lock);
}

int fh_bgm_probe(struct fh_media *media, struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct fh_bgm *bgm;
	int ret;

	/* Older device trees are without it */
	if (!platform_get_resource_byname(pdev, IORESOURCE_MEM, "bgm"))
		return 0;

	bgm = devm_kzalloc(dev, sizeof(*bgm), GFP_KERNEL);
	if (!bgm)
		return -ENOMEM;

	bgm->media = media;
	mutex_init(&bgm->lock);
	mutex_init(&bgm->run);
	init_completion(&bgm->done);
	INIT_DELAYED_WORK(&bgm->work, bgm_work);

	bgm->regs = devm_platform_ioremap_resource_byname(pdev, "bgm");
	if (IS_ERR(bgm->regs))
		return PTR_ERR(bgm->regs);
	bgm->pmu = syscon_regmap_lookup_by_phandle(dev->of_node,
						   "fullhan,pmu");
	if (IS_ERR(bgm->pmu))
		return dev_err_probe(dev, PTR_ERR(bgm->pmu), "no PMU\n");
	bgm->clks[0].id = "bgm";
	bgm->clks[1].id = "bgm_hclk";
	ret = devm_clk_bulk_get(dev, ARRAY_SIZE(bgm->clks), bgm->clks);
	if (ret)
		return ret;
	bgm->irq = platform_get_irq_byname(pdev, "bgm");
	if (bgm->irq < 0)
		return bgm->irq;

	/* The registers are only there with the clocks on */
	ret = request_irq(bgm->irq, bgm_irq, IRQF_NO_AUTOEN, "fh_bgm", bgm);
	if (ret)
		return ret;
	media->bgm = bgm;

	return 0;
}

void fh_bgm_remove(struct fh_media *media)
{
	if (media->bgm)
		free_irq(media->bgm->irq, media->bgm);
}
