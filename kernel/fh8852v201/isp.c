// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fullhan FH8852V201 sensor receiver and image processor: clocks, a neutral
 * picture, start and stop, interrupts. The look is set from user space.
 *
 * The register meanings and the neutral values are those Peter Heinrich
 * found on an FH8626V200 camera, the same chip, for a Linux 6.18 driver.
 *
 * Copyright (C) 2026 Peter Heinrich
 * Copyright (C) 2026 OpenIPC
 */

#include <linux/delay.h>
#include <linux/gpio.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <mach/pmu.h>

#include "fh_media.h"

/* DesignWare CSI-2 host */
#define CSI_LANES		0x04
#define CSI_RESETN		0x08
#define CSI_PHY_SHUTDOWNZ	0x40
#define CSI_DPHY_RSTZ		0x44

#define DPHY_ENABLE		0x04
#define DPHY_RATE		0x28
#define DPHY_TIMEOUT(n)		(0x30 + (n) * 4)

#define CSI_WRAP_CTRL		0x00
#define CSI_WRAP_CTRL_RESET	0x06800004
#define CSI_WRAP_CTRL_RUN	0x04800004
#define CSI_WRAP_INT_EN		0x04
#define CSI_WRAP_INT_ALL	0x79
#define CSI_WRAP_ENABLE		0x08
#define CSI_WRAP_RESET		0x10

/* The D-PHY's codes, from 1300-1499 Mbit/s down to 80-99 */
#define CSI_RATE_MIN		0x07
#define CSI_RATE_MAX		0x14

#define PMU_RESET		0x004c
#define PMU_RESET_MIPI_WRAP	BIT(13)
#define PMU_RESET_CSI		BIT(14)
#define PMU_MIPI		0x2108
#define PMU_MIPI_ENABLE		BIT(4)

#define ISP_INT_STATUS		0x004
#define ISP_INT_ENABLE		0x008
#define ISP_INT_BACK_END	BIT(0)
#define ISP_INT_PICTURE_END	BIT(1)
#define ISP_INT_PICTURE_START	BIT(16)
#define ISP_INT_RUN		(ISP_INT_PICTURE_END | ISP_INT_PICTURE_START)
#define ISP_INPUT		0x028
#define ISP_INPUT_LINEAR	0x1200
#define ISP_BYPASS		0x02c
#define ISP_BYPASS_NR3D		BIT(10)
#define ISP_PIPE_CTRL		0x034
#define ISP_PIPE_STOP		4
#define ISP_RESET		0x040
#define ISP_RESET_DONE		0x044
#define ISP_DMU(n)		(0x080 + (n) * 4)
#define ISP_BUS0		0x0f0
#define ISP_BUS1		0x0f4
#define ISP_PKG			0x100
#define ISP_NR			0x250
#define ISP_NR_BYPASS		BIT(1)
#define ISP_NR3D_CTRL		0x2a8
#define ISP_NR3D_KEEP		BIT(0)
#define ISP_NR3D_MODE		2
#define ISP_NR3D_STAT		0x2cc
#define ISP_NR3D_STAT_USE	BIT(0)
#define ISP_TONE_STAT(n)	(0x644 + (n) * 0x10)
#define ISP_WB_BG		0x570
#define ISP_WB_GR		0x574
#define ISP_WB_ONE		0x0200
#define ISP_DRC_CTRL		0x590
#define ISP_DRC_KEEP		BIT(1)
#define ISP_DRC_ALONE		BIT(2)		/* no look at the last picture */
#define ISP_SATURATION		0x600
#define ISP_GAMMA		0x690
#define ISP_GAMMA_CTRL		0x890
#define ISP_CONTRAST		0xe00
#define ISP_YC_CTRL		0xe0c
#define ISP_YC_CHROMA_ON	BIT(16)
#define ISP_TONE(t)		(0x1a40 + (t) * 0x140)

#define FH_ISP_RATE		214285714
#define FH_SENSOR_RATE		24000000

static int sensor_reset = 13;
module_param(sensor_reset, int, 0444);
MODULE_PARM_DESC(sensor_reset, "GPIO of the sensor's reset, active low; -1 for none");

static const char *const isp_clocks[] = {
	"isp_aclk", "pix_clk", "adapt_hclk_gate", "veu_adapt_clk",
	"veu_adapt_hclk", "veu_hclk_gate",
};

static const char *const csi_clocks[] = {
	"mipi_dphy_clk", "mipi_cfg_clk", "mipic_pclk_gate", "mipi_wrap_gate",
};

static unsigned int noise_filter;
module_param(noise_filter, uint, 0644);
MODULE_PARM_DESC(noise_filter, "Noise filters from the next start on: 0 none, 1 spatial, 2 temporal as well");

static bool tone_mapping;
module_param(tone_mapping, bool, 0644);
MODULE_PARM_DESC(tone_mapping, "Local tone mapping from the next start on");

static bool sharpening;
module_param(sharpening, bool, 0644);
MODULE_PARM_DESC(sharpening, "Sharpening from the next start on");

static bool dead_pixels;
module_param(dead_pixels, bool, 0644);
MODULE_PARM_DESC(dead_pixels, "Correction of single wrong pixels from the next start on");

/* What the temporal filter keeps between two pictures, and where it is told */
enum { NR_PICTURE, NR_COEFF, NR_COEFF_2D, NR_STAT, NR_PLANES };

static const struct {
	u8 plane;
	u16 reg;
} nr_addresses[] = {
	{ NR_PICTURE, 0x2e4 }, { NR_PICTURE, 0x2ec },
	{ NR_COEFF, 0x304 }, { NR_COEFF, 0x30c },
	{ NR_COEFF_2D, 0x314 }, { NR_COEFF_2D, 0x31c },
	{ NR_COEFF_2D, 0x418 }, { NR_COEFF_2D, 0xaa4 },
	{ NR_STAT, 0x2f4 }, { NR_STAT, 0x2fc },
};

#define NR_STAT_SIZE		0x5000
#define NR_ALIGN		128
#define TONE_STAT_SIZE		0x41a0
/* A smaller picture has more cells than that is for */
#define TONE_MIN_WIDTH		384
#define TONE_MIN_HEIGHT		200

struct fh_isp {
	struct fh_media *media;
	void __iomem *regs;
	void __iomem *csi;
	void __iomem *wrap;
	void __iomem *dphy;
	struct clk *isp_clks[ARRAY_SIZE(isp_clocks)];
	struct clk *csi_clks[ARRAY_SIZE(csi_clocks)];
	struct clk *cis;
	int irq;

	/* Starts and stops */
	struct mutex lock;
	struct fh_media_file *csi_owner;
	struct fh_media_file *owner;
	bool cis_on;

	/* The temporal filter's memory, for a picture of this size */
	struct fh_media_mem *nr_mem;
	unsigned int nr_width, nr_height;
	/* The tone mapping's, of what the last picture had where */
	struct fh_media_mem *tone_mem;
	u32 filters;
	/* Pictures since the start, until what looks at the last one is on */
	unsigned int nr_step;

	wait_queue_head_t wait;
	u32 starts;
	u32 ends;
};

void __iomem *fh_isp_regs(struct fh_isp *isp)
{
	return isp->regs;
}

static void fh_isp_update(struct fh_isp *isp, unsigned int reg, u32 clear,
			  u32 set)
{
	writel((readl(isp->regs + reg) & ~clear) | set, isp->regs + reg);
}

static void fh_isp_tone_step(struct fh_isp *isp)
{
	static const u32 states[] = {
		ISP_DRC_ALONE, ISP_DRC_ALONE | ISP_DRC_KEEP, ISP_DRC_KEEP,
	};

	fh_isp_update(isp, ISP_DRC_CTRL, ISP_DRC_ALONE | ISP_DRC_KEEP,
		      states[isp->nr_step - 1]);
}

/*
 * A picture is kept from the second one on, and the third is the first with
 * statistics of the one before.
 */
static void fh_isp_nr_step(struct fh_isp *isp)
{
	bool temporal = isp->filters & FH_ISP_NR_TEMPORAL;

	if (isp->filters & FH_ISP_TONE_MAPPING)
		fh_isp_tone_step(isp);

	switch (isp->nr_step++) {
	case 1:
		if (!temporal)
			break;
		fh_isp_update(isp, ISP_NR, 0, ISP_NR_BYPASS);
		fh_isp_update(isp, ISP_NR3D_CTRL, ISP_NR3D_KEEP, 0);
		fh_isp_update(isp, ISP_NR3D_STAT, ISP_NR3D_STAT_USE, 0);
		break;
	case 2:
		if (!temporal)
			break;
		fh_isp_update(isp, ISP_NR, ISP_NR_BYPASS, 0);
		fh_isp_update(isp, ISP_NR3D_CTRL, 0, ISP_NR3D_KEEP);
		break;
	case 3:
		if (temporal)
			fh_isp_update(isp, ISP_NR3D_STAT, 0,
				      ISP_NR3D_STAT_USE);
		isp->nr_step = 0;
		writel(ISP_INT_RUN, isp->regs + ISP_INT_ENABLE);
		break;
	}
}

static irqreturn_t fh_isp_irq(int irq, void *data)
{
	struct fh_isp *isp = data;
	u32 status = readl(isp->regs + ISP_INT_STATUS);

	if (!status)
		return IRQ_NONE;

	writel(status, isp->regs + ISP_INT_STATUS);
	if (status & ISP_INT_BACK_END && isp->nr_step)
		fh_isp_nr_step(isp);
	if (status & ISP_INT_PICTURE_END) {
		fh_vpu_picture_end(isp->media->vpu);
		WRITE_ONCE(isp->ends, isp->ends + 1);
	}
	if (status & ISP_INT_PICTURE_START)
		WRITE_ONCE(isp->starts, isp->starts + 1);
	if (status & (ISP_INT_PICTURE_END | ISP_INT_PICTURE_START))
		wake_up_all(&isp->wait);

	return IRQ_HANDLED;
}

static void fh_csi_stop(struct fh_isp *isp)
{
	writel(0, isp->csi + CSI_PHY_SHUTDOWNZ);
	writel(0, isp->csi + CSI_DPHY_RSTZ);
	writel(0, isp->csi + CSI_RESETN);
	writel(0, isp->wrap + CSI_WRAP_ENABLE);
	writel(0, isp->wrap + CSI_WRAP_INT_EN);
	fh_pmu_set_reg_m(PMU_MIPI, 0, PMU_MIPI_ENABLE);
	fh_media_clocks_off(isp->csi_clks, ARRAY_SIZE(csi_clocks));
	isp->csi_owner = NULL;
}

static int fh_csi_start(struct fh_media_file *file, void __user *arg)
{
	static const u32 masks[] = { 0xe4, 0xf4, 0x104, 0x114, 0x124, 0x134 };
	struct fh_isp *isp = file->media->isp;
	struct fh_csi_config cfg;
	unsigned int i;
	int ret;

	if (copy_from_user(&cfg, arg, sizeof(cfg)))
		return -EFAULT;
	if (!cfg.lanes || cfg.lanes > 2 || cfg.rate_range < CSI_RATE_MIN ||
	    cfg.rate_range > CSI_RATE_MAX)
		return -EINVAL;
	if (isp->csi_owner && isp->csi_owner != file)
		return -EBUSY;
	if (isp->csi_owner)
		fh_csi_stop(isp);

	ret = fh_media_clocks_on(isp->media->dev, isp->csi_clks, csi_clocks,
				 ARRAY_SIZE(csi_clocks));
	if (ret)
		return ret;

	fh_pmu_set_reg_m(PMU_RESET, 0, PMU_RESET_MIPI_WRAP);
	writel(CSI_WRAP_CTRL_RESET, isp->wrap + CSI_WRAP_CTRL);
	writel(1, isp->wrap + CSI_WRAP_RESET);
	udelay(10);
	writel(0, isp->wrap + CSI_WRAP_RESET);
	writel(CSI_WRAP_CTRL_RUN, isp->wrap + CSI_WRAP_CTRL);
	writel(CSI_WRAP_INT_ALL, isp->wrap + CSI_WRAP_INT_EN);
	writel(1, isp->wrap + CSI_WRAP_ENABLE);

	fh_pmu_set_reg_m(PMU_MIPI, PMU_MIPI_ENABLE, PMU_MIPI_ENABLE);
	fh_pmu_set_reg_m(PMU_RESET, 0, PMU_RESET_CSI);
	writel(1, isp->csi + CSI_PHY_SHUTDOWNZ);
	writel(1, isp->csi + CSI_DPHY_RSTZ);
	writel(~0, isp->csi + CSI_RESETN);

	writel(1, isp->dphy + DPHY_ENABLE);
	for (i = 0; i < 5; i++)
		writel(10000, isp->dphy + DPHY_TIMEOUT(i));
	writel(cfg.rate_range * 0x01010101, isp->dphy + DPHY_RATE);

	writel(cfg.lanes - 1, isp->csi + CSI_LANES);
	for (i = 0; i < ARRAY_SIZE(masks); i++)
		writel(~0, isp->csi + masks[i]);
	isp->csi_owner = file;

	return 0;
}

static int fh_sensor_clock(struct fh_isp *isp, u32 rate)
{
	int ret;

	ret = clk_set_rate(isp->cis, rate);
	if (ret)
		return ret;
	if (!isp->cis_on) {
		ret = clk_prepare_enable(isp->cis);
		if (ret)
			return ret;
		isp->cis_on = true;
	}
	if (gpio_is_valid(sensor_reset)) {
		gpio_set_value_cansleep(sensor_reset, 0);
		usleep_range(1000, 2000);
		gpio_set_value_cansleep(sensor_reset, 1);
		usleep_range(5000, 10000);
	}

	return 0;
}

static int fh_csi_clock(struct fh_media_file *file, void __user *arg)
{
	struct fh_isp *isp = file->media->isp;
	u32 rate;

	if (get_user(rate, (u32 __user *)arg))
		return -EFAULT;
	if (isp->csi_owner && isp->csi_owner != file)
		return -EBUSY;

	/* It keeps running: a program looks for the sensor before it starts */
	if (!rate)
		return 0;

	return fh_sensor_clock(isp, rate);
}

static void fh_isp_size(struct fh_isp *isp, unsigned int width,
			unsigned int height)
{
	void __iomem *regs = isp->regs;
	u32 size = (height - 1) << 16 | (width - 1);
	u32 raw = ALIGN(width * 10, 64) / 8;
	u32 quarter = ALIGN(width / 4 * 10, 64) / 8;
	u32 cols = width / 32 - 1, rows = height / 32 - 1;

	writel(size, regs + 0x130);
	writel(size, regs + 0x144);
	writel(size, regs + 0x138);
	writel(size, regs + 0x14c);
	writel(size, regs + 0x0d0);
	writel(0, regs + 0x134);
	writel(0, regs + 0x148);
	writel(rows << 24 | (width / 48 - 1) << 16, regs + 0x490);
	writel(0, regs + 0x500);
	writel(0, regs + 0x504);
	writel(0x78007800 | rows << 16 | cols, regs + 0x508);
	writel(0x0f0f0000 | rows << 8 | cols, regs + 0x4e0);
	writel(0, regs + 0x4e4);
	writel(0x0001fff1, regs + 0x4e8);
	writel(raw, regs + 0x2e8);
	writel(BIT(31) | raw, regs + 0x2f0);
	writel(0x280, regs + 0x2f8);
	writel(BIT(31) | 0x280, regs + 0x300);
	writel(quarter, regs + 0x308);
	writel(BIT(31) | quarter, regs + 0x310);
	writel(quarter, regs + 0x318);
	writel(BIT(31) | quarter, regs + 0x320);
	writel(quarter, regs + 0x41c);
	writel(quarter, regs + 0xaa8);
	writel(0x80000348, regs + 0x648);
	writel(0x80000348, regs + 0x658);
}

static void fh_isp_nr_free(struct fh_isp *isp)
{
	if (isp->nr_mem)
		fh_media_put(isp->nr_mem);
	isp->nr_mem = NULL;
}

static void fh_isp_tone_free(struct fh_isp *isp)
{
	if (isp->tone_mem)
		fh_media_put(isp->tone_mem);
	isp->tone_mem = NULL;
}

/* How the lines' memory is shared out, and the way to the bus */
static void fh_isp_dma_prepare(struct fh_isp *isp)
{
	static const u32 dmu[] = {
		0x50402010, 0x90807060, 0xd0c0b0a0, 0x00fff0e0,
		0x10101010, 0x10101010, 0x10101010, 0x000f1010,
		0x30281810, 0x50484038, 0x80706058, 0xc8c0a090,
		0x00e0d8d0, 0, 0,
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(dmu); i++)
		writel(dmu[i], isp->regs + ISP_DMU(i));
	fh_isp_update(isp, ISP_BUS0, 0x30, 0x10);
	fh_isp_update(isp, ISP_BUS1, 0x3, 0x2);
}

/* The sizes that go with the strides of fh_isp_size() */
static int fh_isp_nr_memory(struct fh_isp *isp, unsigned int width,
			    unsigned int height)
{
	u32 quarter = height / 4 * (ALIGN(width / 4 * 10, 64) / 8);
	const u32 sizes[NR_PLANES] = {
		[NR_PICTURE] = height * (ALIGN(width * 10, 64) / 8),
		[NR_COEFF] = quarter,
		[NR_COEFF_2D] = quarter,
		[NR_STAT] = NR_STAT_SIZE,
	};
	u32 offset[NR_PLANES], total = 0;
	struct fh_media_mem *mem;
	unsigned int i;

	for (i = 0; i < NR_PLANES; i++) {
		offset[i] = total;
		total += ALIGN(sizes[i], NR_ALIGN);
	}
	if (!isp->nr_mem || isp->nr_width != width ||
	    isp->nr_height != height) {
		fh_isp_nr_free(isp);
		mem = fh_media_alloc_driver(isp->media, total);
		if (IS_ERR(mem))
			return PTR_ERR(mem);
		isp->nr_mem = mem;
		isp->nr_width = width;
		isp->nr_height = height;
	}
	memset(isp->nr_mem->cpu, 0, total);
	wmb();
	for (i = 0; i < ARRAY_SIZE(nr_addresses); i++)
		writel(isp->nr_mem->dma + offset[nr_addresses[i].plane],
		       isp->regs + nr_addresses[i].reg);

	return 0;
}

/* Behind a reset: without a filter nothing of it is written */
static void fh_isp_nr_prepare(struct fh_isp *isp, unsigned int width,
			      unsigned int height)
{
	unsigned int mode = READ_ONCE(noise_filter);
	int ret;

	if (mode < 2)
		fh_isp_nr_free(isp);
	if (!mode)
		return;

	isp->filters |= FH_ISP_NR_SPATIAL;
	if (mode > 1) {
		ret = fh_isp_nr_memory(isp, width, height);
		if (!ret)
			isp->filters |= FH_ISP_NR_TEMPORAL;
		else
			dev_warn(isp->media->dev,
				 "no memory for the temporal noise filter: %d\n",
				 ret);
	}
	if (!(isp->filters & FH_ISP_NR_TEMPORAL)) {
		fh_isp_update(isp, ISP_BYPASS, 0, ISP_BYPASS_NR3D);
		writel(ISP_NR_BYPASS, isp->regs + ISP_NR);
		return;
	}
	fh_isp_dma_prepare(isp);
	writel(ISP_NR_BYPASS, isp->regs + ISP_NR);
	writel(ISP_NR3D_MODE, isp->regs + ISP_NR3D_CTRL);
}

/*
 * Behind a reset, and the registers of the block that work without it:
 * libisp has the others
 */
static void fh_isp_tone_prepare(struct fh_isp *isp, unsigned int width,
				unsigned int height)
{
	struct fh_media_mem *mem;
	unsigned int i;

	if (!READ_ONCE(tone_mapping) || width < TONE_MIN_WIDTH ||
	    height < TONE_MIN_HEIGHT) {
		fh_isp_tone_free(isp);
		return;
	}
	if (!isp->tone_mem) {
		mem = fh_media_alloc_driver(isp->media, TONE_STAT_SIZE);
		if (IS_ERR(mem)) {
			dev_warn(isp->media->dev,
				 "no memory for the tone mapping: %ld\n",
				 PTR_ERR(mem));
			return;
		}
		isp->tone_mem = mem;
	}
	memset(isp->tone_mem->cpu, 0, TONE_STAT_SIZE);
	wmb();
	for (i = 0; i < 2; i++)
		writel(isp->tone_mem->dma, isp->regs + ISP_TONE_STAT(i));
	fh_isp_dma_prepare(isp);
	isp->filters |= FH_ISP_TONE_MAPPING;
}

static void fh_isp_blocks_prepare(struct fh_isp *isp, unsigned int width,
				  unsigned int height)
{
	isp->filters = 0;
	isp->nr_step = 0;
	fh_isp_nr_prepare(isp, width, height);
	fh_isp_tone_prepare(isp, width, height);
	if (READ_ONCE(sharpening))
		isp->filters |= FH_ISP_SHARPENING;
	if (READ_ONCE(dead_pixels))
		isp->filters |= FH_ISP_DEAD_PIXELS;
}

/* The memory, once the image processor has stopped */
void fh_isp_unprepare(struct fh_isp *isp)
{
	isp->filters = 0;
	fh_isp_nr_free(isp);
	fh_isp_tone_free(isp);
}

/* From a reset to a picture with nothing done to it: linear, no filters */
int fh_isp_prepare(struct fh_isp *isp, unsigned int width, unsigned int height)
{
	void __iomem *regs = isp->regs;
	unsigned int i, t;
	int ret;
	u32 val;

	for (i = 0; i < 2; i++) {
		writel(readl(regs + ISP_RESET) | BIT(i), regs + ISP_RESET);
		ret = readl_poll_timeout(regs + ISP_RESET_DONE, val,
					 val & BIT(i), 10, 10000);
		if (ret) {
			dev_err(isp->media->dev, "no image processor reset\n");
			return ret;
		}
	}

	ret = fh_vpu_prepare(isp->media->vpu);
	if (ret)
		return ret;

	writel(0, regs + ISP_INT_ENABLE);
	fh_isp_size(isp, width, height);
	writel(ISP_INPUT_LINEAR, regs + ISP_INPUT);

	for (t = 0; t < 4; t++) {
		u32 max = t < 3 ? 4095 : 1023;

		for (i = 0; i < 80; i++)
			writel(DIV_ROUND_CLOSEST((2 * i + 1) * max, 159) << 16 |
			       DIV_ROUND_CLOSEST(2 * i * max, 159),
			       regs + ISP_TONE(t) + i * 4);
	}

	writel(ISP_WB_ONE * 0x10001, regs + ISP_WB_BG);
	writel(ISP_WB_ONE * 0x10001, regs + ISP_WB_GR);
	writel(0x0d, regs + ISP_DRC_CTRL);
	writel(0x100, regs + ISP_SATURATION);
	for (i = 0; i < 128; i++)
		writel(((2 * i + 1) * 0x101) << 16 | 2 * i * 0x101,
		       regs + ISP_GAMMA + i * 4);
	writel(0x00010007, regs + ISP_GAMMA_CTRL);
	writel(0x40, regs + ISP_CONTRAST);
	writel(ISP_YC_CHROMA_ON, regs + ISP_YC_CTRL);
	fh_isp_blocks_prepare(isp, width, height);

	return 0;
}

static int fh_isp_start(struct fh_media_file *file)
{
	struct fh_isp *isp = file->media->isp;
	int ret;

	if (isp->owner)
		return -EBUSY;

	writel(readl(isp->regs + ISP_INT_STATUS), isp->regs + ISP_INT_STATUS);
	ret = fh_vpu_resume(isp->media->vpu);
	if (ret)
		return ret;

	isp->nr_step = !!(isp->filters &
			  (FH_ISP_NR_TEMPORAL | FH_ISP_TONE_MAPPING));
	writel(ISP_INT_RUN | (isp->nr_step ? ISP_INT_BACK_END : 0),
	       isp->regs + ISP_INT_ENABLE);
	isp->owner = file;

	return 0;
}

static void fh_isp_stop(struct fh_isp *isp)
{
	void __iomem *regs = isp->regs;

	fh_vpu_suspend(isp->media->vpu);
	writel(0, regs + ISP_INT_ENABLE);
	writel(0, regs + ISP_PKG);
	writel(ISP_PIPE_STOP, regs + ISP_PIPE_CTRL);
	/* What is on its way goes to memory within three pictures */
	msleep(100);
	writel(~0, regs + ISP_INT_STATUS);
	synchronize_irq(isp->irq);
	isp->nr_step = 0;
	isp->owner = NULL;
	wake_up_all(&isp->wait);
}

/* The image processor needs pictures to stop, whoever has started it */
static void fh_input_stop(struct fh_isp *isp)
{
	if (isp->owner)
		fh_isp_stop(isp);
	fh_csi_stop(isp);
}

static int fh_isp_wait(struct fh_isp *isp, void __user *arg)
{
	struct fh_isp_event event;
	const u32 *count;
	long ret;

	if (copy_from_user(&event, arg, sizeof(event)))
		return -EFAULT;
	if (event.what > FH_ISP_WAIT_END)
		return -EINVAL;
	count = event.what == FH_ISP_WAIT_END ? &isp->ends : &isp->starts;

	ret = wait_event_interruptible_timeout(isp->wait,
			READ_ONCE(*count) != event.since,
			msecs_to_jiffies(event.timeout_ms));
	if (ret < 0)
		return ret;
	if (!ret)
		return -ETIMEDOUT;

	event.starts = READ_ONCE(isp->starts);
	event.ends = READ_ONCE(isp->ends);
	event.overflows = 0;

	return copy_to_user(arg, &event, sizeof(event)) ? -EFAULT : 0;
}

long fh_isp_ioctl(struct fh_media_file *file, unsigned int cmd,
		  void __user *arg)
{
	struct fh_isp *isp = file->media->isp;
	long ret = 0;

	if (cmd == FH_ISP_WAIT)
		return fh_isp_wait(isp, arg);

	mutex_lock(&isp->lock);
	switch (cmd) {
	case FH_CSI_CLOCK:
		ret = fh_csi_clock(file, arg);
		break;
	case FH_CSI_START:
		ret = fh_csi_start(file, arg);
		break;
	case FH_CSI_STOP:
		if (isp->csi_owner == file)
			fh_input_stop(isp);
		break;
	case FH_ISP_PREPARE:
		ret = isp->owner ? -EBUSY :
		      fh_vpu_reset_input(isp->media->vpu);
		break;
	case FH_ISP_FILTERS:
		ret = put_user(isp->filters, (u32 __user *)arg);
		break;
	case FH_ISP_START:
		ret = fh_isp_start(file);
		break;
	case FH_ISP_STOP:
		if (isp->owner == file)
			fh_isp_stop(isp);
		break;
	default:
		ret = -ENOTTY;
	}
	mutex_unlock(&isp->lock);

	return ret;
}

void fh_isp_release(struct fh_media_file *file)
{
	struct fh_isp *isp = file->media->isp;

	mutex_lock(&isp->lock);
	if (isp->owner == file)
		fh_isp_stop(isp);
	if (isp->csi_owner == file)
		fh_input_stop(isp);
	mutex_unlock(&isp->lock);
}

static void __iomem *fh_isp_map(struct platform_device *pdev, const char *name)
{
	struct resource *res;

	res = platform_get_resource_byname(pdev, IORESOURCE_MEM, name);

	return devm_ioremap_resource(&pdev->dev, res);
}

void fh_isp_halt(struct fh_isp *isp)
{
	mutex_lock(&isp->lock);
	if (isp->owner)
		fh_isp_stop(isp);
	mutex_unlock(&isp->lock);
}

int fh_isp_probe(struct fh_media *media, struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct fh_isp *isp;
	unsigned int i;
	int ret;

	isp = devm_kzalloc(dev, sizeof(*isp), GFP_KERNEL);
	if (!isp)
		return -ENOMEM;

	isp->media = media;
	mutex_init(&isp->lock);
	init_waitqueue_head(&isp->wait);

	isp->regs = fh_isp_map(pdev, "isp");
	if (IS_ERR(isp->regs))
		return PTR_ERR(isp->regs);
	isp->csi = fh_isp_map(pdev, "csi");
	if (IS_ERR(isp->csi))
		return PTR_ERR(isp->csi);
	isp->wrap = fh_isp_map(pdev, "csi-wrap");
	if (IS_ERR(isp->wrap))
		return PTR_ERR(isp->wrap);
	isp->dphy = fh_isp_map(pdev, "dphy");
	if (IS_ERR(isp->dphy))
		return PTR_ERR(isp->dphy);

	isp->irq = platform_get_irq_byname(pdev, "isp");
	if (isp->irq < 0)
		return isp->irq;

	if (gpio_is_valid(sensor_reset)) {
		ret = devm_gpio_request_one(dev, sensor_reset,
					    GPIOF_OUT_INIT_HIGH,
					    "sensor reset");
		if (ret)
			return ret;
	}

	/* User space reaches the registers at any time */
	ret = fh_media_clocks_on(dev, isp->isp_clks, isp_clocks,
				 ARRAY_SIZE(isp_clocks));
	if (ret)
		return ret;
	for (i = 0; i < 2; i++) {
		ret = clk_set_rate(isp->isp_clks[i], FH_ISP_RATE);
		if (ret)
			dev_warn(dev, "%s stays at %lu Hz\n", isp_clocks[i],
				 clk_get_rate(isp->isp_clks[i]));
	}

	isp->cis = clk_get(NULL, "cis_clk_out");
	if (IS_ERR(isp->cis)) {
		ret = PTR_ERR(isp->cis);
		goto clocks_off;
	}
	ret = fh_sensor_clock(isp, FH_SENSOR_RATE);
	if (ret)
		dev_warn(dev, "no sensor clock: %d\n", ret);

	media->isp = isp;
	writel(0, isp->regs + ISP_INT_ENABLE);
	writel(0, isp->regs + ISP_PKG);
	writel(ISP_PIPE_STOP, isp->regs + ISP_PIPE_CTRL);
	writel(~0, isp->regs + ISP_INT_STATUS);

	ret = request_irq(isp->irq, fh_isp_irq, 0, "fh_isp", isp);
	if (!ret)
		return 0;

	if (isp->cis_on)
		clk_disable_unprepare(isp->cis);
	clk_put(isp->cis);
clocks_off:
	fh_media_clocks_off(isp->isp_clks, ARRAY_SIZE(isp_clocks));
	return ret;
}

void fh_isp_remove(struct fh_media *media)
{
	struct fh_isp *isp = media->isp;

	free_irq(isp->irq, isp);
	if (isp->cis_on)
		clk_disable_unprepare(isp->cis);
	clk_put(isp->cis);
	fh_media_clocks_off(isp->isp_clks, ARRAY_SIZE(isp_clocks));
}
