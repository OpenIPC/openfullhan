// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fullhan FH8626V100 sensor receiver and image processor: clocks, start and
 * stop, interrupts. What the picture looks like is set from user space.
 *
 * The register meanings and sequences come from Difan Zhang's Linux 4.19
 * drivers for the blocks.
 *
 * Copyright (C) 2026 Difan Zhang
 * Copyright (C) 2026 OpenIPC
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/mfd/syscon.h>
#include <linux/regmap.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#include "fh_media.h"

/* DesignWare CSI-2 host */
#define CSI_LANES		0x04
#define CSI_RESETN		0x08
#define CSI_PHY_SHUTDOWNZ	0x40
#define CSI_DPHY_RSTZ		0x44
#define CSI_PHY_TEST_CTRL0	0x50
#define CSI_PHY_TESTCLR		BIT(0)
#define CSI_PHY_TESTCLK		BIT(1)
#define CSI_PHY_TEST_CTRL1	0x54
#define CSI_PHY_TESTEN		BIT(16)

#define CSI_WRAP_CTRL		0x00
#define CSI_WRAP_CTRL_FORMAT	GENMASK(2, 0)	/* 0: linear RAW10 */
#define CSI_WRAP_INT_EN		0x04

#define PMU_SYS_CTRL		0x000c
#define PMU_SYS_CTRL_MIPI	BIT(16)
#define PMU_CLK_GATE		0x0024
#define PMU_CLK_GATE_PIX	BIT(17)
#define PMU_CLK_SEL		0x0028
#define PMU_CLK_SEL_PIX		GENMASK(6, 5)
#define PMU_MIPI		0x2040
#define PMU_MIPI_ENABLE		BIT(0)

#define ISP_INT_STATUS		0x04
#define ISP_INT_ENABLE		0x08
#define ISP_INT_FRAME_END	BIT(0)
#define ISP_INT_VPU_END		BIT(2)
#define ISP_INT_OVERFLOW	BIT(3)
#define ISP_INT_PICTURE_START	BIT(13)
#define ISP_INT_VPU_START	BIT(15)
#define ISP_CTRL		0x18
#define ISP_BAYER_FMT		0x24
#define ISP_BAYER_STATS_EN	BIT(13)
#define ISP_BAYER_NR3D_BYPASS	BIT(23)
#define ISP_INPUT_CTRL		0x68

enum { CLK_DPHY, CLK_WRAP, CLK_CSI, NUM_CSI_CLKS };

#define FH_SENSOR_RATE		24000000

struct fh_isp {
	struct fh_media *media;
	void __iomem *regs;
	void __iomem *csi;
	void __iomem *wrap;
	struct regmap *pmu;
	struct clk_bulk_data isp_clks[2];
	struct clk_bulk_data csi_clks[NUM_CSI_CLKS];
	struct clk *cis;
	struct gpio_desc *sensor_reset;
	int irq;

	/* Starts and stops */
	struct mutex lock;
	struct fh_media_file *csi_owner;
	struct fh_media_file *owner;
	bool cis_on;

	wait_queue_head_t wait;
	u32 starts;
	u32 ends;
	u32 overflows;
};

void __iomem *fh_isp_regs(struct fh_isp *isp)
{
	return isp->regs;
}

static irqreturn_t fh_isp_irq(int irq, void *data)
{
	struct fh_isp *isp = data;
	u32 status = readl(isp->regs + ISP_INT_STATUS);

	if (!status)
		return IRQ_NONE;

	writel(status, isp->regs + ISP_INT_STATUS);
	fh_vpu_irq(isp->media->vpu, status & ISP_INT_VPU_START,
		   status & ISP_INT_VPU_END);

	if (status & ISP_INT_OVERFLOW)
		WRITE_ONCE(isp->overflows, isp->overflows + 1);
	if (status & ISP_INT_FRAME_END)
		WRITE_ONCE(isp->ends, isp->ends + 1);
	if (status & ISP_INT_PICTURE_START)
		WRITE_ONCE(isp->starts, isp->starts + 1);
	if (status & (ISP_INT_FRAME_END | ISP_INT_PICTURE_START))
		wake_up_all(&isp->wait);

	return IRQ_HANDLED;
}

static void fh_csi_phy_test(struct fh_isp *isp, u32 val)
{
	writel(val, isp->csi + CSI_PHY_TEST_CTRL1);
	writel(CSI_PHY_TESTCLK, isp->csi + CSI_PHY_TEST_CTRL0);
	writel(0, isp->csi + CSI_PHY_TEST_CTRL0);
}

static void fh_csi_stop(struct fh_isp *isp)
{
	writel(0, isp->csi + CSI_PHY_SHUTDOWNZ);
	writel(0, isp->csi + CSI_DPHY_RSTZ);
	writel(0, isp->csi + CSI_RESETN);
	writel(0, isp->wrap + CSI_WRAP_INT_EN);
	regmap_clear_bits(isp->pmu, PMU_MIPI, PMU_MIPI_ENABLE);
	regmap_set_bits(isp->pmu, PMU_CLK_GATE, PMU_CLK_GATE_PIX);
	clk_bulk_disable_unprepare(NUM_CSI_CLKS, isp->csi_clks);
	regmap_clear_bits(isp->pmu, PMU_SYS_CTRL, PMU_SYS_CTRL_MIPI);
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
	if (!cfg.lanes || cfg.lanes > 2 || cfg.rate_range > 0x3f)
		return -EINVAL;
	if (isp->csi_owner && isp->csi_owner != file)
		return -EBUSY;
	if (isp->csi_owner)
		fh_csi_stop(isp);

	regmap_set_bits(isp->pmu, PMU_SYS_CTRL, PMU_SYS_CTRL_MIPI);
	ret = clk_bulk_prepare_enable(NUM_CSI_CLKS, isp->csi_clks);
	if (ret) {
		regmap_clear_bits(isp->pmu, PMU_SYS_CTRL, PMU_SYS_CTRL_MIPI);
		return ret;
	}
	regmap_set_bits(isp->pmu, PMU_CLK_SEL, PMU_CLK_SEL_PIX);
	regmap_clear_bits(isp->pmu, PMU_CLK_GATE, PMU_CLK_GATE_PIX);
	regmap_set_bits(isp->pmu, PMU_MIPI, PMU_MIPI_ENABLE);

	writel(0, isp->csi + CSI_PHY_TEST_CTRL1);
	writel(CSI_PHY_TESTCLR, isp->csi + CSI_PHY_TEST_CTRL0);
	writel(1, isp->csi + CSI_PHY_SHUTDOWNZ);
	writel(1, isp->csi + CSI_DPHY_RSTZ);
	writel(~0, isp->csi + CSI_RESETN);
	writel(0, isp->csi + CSI_PHY_TEST_CTRL0);

	fh_csi_phy_test(isp, CSI_PHY_TESTEN | 0x34);
	fh_csi_phy_test(isp, 0x14);
	fh_csi_phy_test(isp, CSI_PHY_TESTEN | 0x44);
	fh_csi_phy_test(isp, cfg.rate_range << 1);
	usleep_range(100, 200);

	writel(1, isp->csi + CSI_LANES);
	writel(cfg.lanes - 1, isp->csi + CSI_LANES);
	for (i = 0; i < ARRAY_SIZE(masks); i++)
		writel(~0, isp->csi + masks[i]);

	writel(readl(isp->wrap + CSI_WRAP_CTRL) & ~CSI_WRAP_CTRL_FORMAT,
	       isp->wrap + CSI_WRAP_CTRL);
	writel(1, isp->wrap + CSI_WRAP_INT_EN);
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
	if (isp->sensor_reset) {
		gpiod_set_value_cansleep(isp->sensor_reset, 1);
		usleep_range(1000, 2000);
		gpiod_set_value_cansleep(isp->sensor_reset, 0);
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

	/*
	 * The overflow of the first picture stays asserted and would hold
	 * back the others.
	 */
	writel(~ISP_INT_OVERFLOW, isp->regs + ISP_INT_ENABLE);
	writel(1, isp->regs + ISP_CTRL);
	writel(readl(isp->regs + ISP_INPUT_CTRL) | 1,
	       isp->regs + ISP_INPUT_CTRL);
	isp->owner = file;

	return 0;
}

static void fh_isp_stop(struct fh_isp *isp)
{
	u32 starts, fmt;

	fh_vpu_suspend(isp->media->vpu);
	fmt = readl(isp->regs + ISP_BAYER_FMT) & ~ISP_BAYER_STATS_EN;
	writel(fmt | ISP_BAYER_NR3D_BYPASS, isp->regs + ISP_BAYER_FMT);
	/*
	 * That and the memory's addresses hold from the next picture start
	 * on. The input closes behind a whole picture without them, where
	 * there are any.
	 */
	starts = READ_ONCE(isp->starts);
	wait_event_timeout(isp->wait, READ_ONCE(isp->starts) - starts >= 2,
			   msecs_to_jiffies(500));
	writel(readl(isp->regs + ISP_INPUT_CTRL) & ~1,
	       isp->regs + ISP_INPUT_CTRL);
	msleep(41);
	writel(0, isp->regs + ISP_CTRL);
	writel(0, isp->regs + ISP_INT_ENABLE);
	synchronize_irq(isp->irq);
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
	event.overflows = READ_ONCE(isp->overflows);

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

int fh_isp_probe(struct fh_media *media, struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct fh_isp *isp;
	int ret;

	isp = devm_kzalloc(dev, sizeof(*isp), GFP_KERNEL);
	if (!isp)
		return -ENOMEM;

	isp->media = media;
	mutex_init(&isp->lock);
	init_waitqueue_head(&isp->wait);

	isp->regs = devm_platform_ioremap_resource_byname(pdev, "isp");
	if (IS_ERR(isp->regs))
		return PTR_ERR(isp->regs);
	isp->csi = devm_platform_ioremap_resource_byname(pdev, "csi");
	if (IS_ERR(isp->csi))
		return PTR_ERR(isp->csi);
	isp->wrap = devm_platform_ioremap_resource_byname(pdev, "csi-wrap");
	if (IS_ERR(isp->wrap))
		return PTR_ERR(isp->wrap);

	isp->pmu = syscon_regmap_lookup_by_phandle(dev->of_node,
						   "fullhan,pmu");
	if (IS_ERR(isp->pmu))
		return dev_err_probe(dev, PTR_ERR(isp->pmu), "no PMU\n");

	isp->isp_clks[0].id = "isp";
	isp->isp_clks[1].id = "isp_hclk";
	ret = devm_clk_bulk_get(dev, ARRAY_SIZE(isp->isp_clks), isp->isp_clks);
	if (ret)
		return ret;

	isp->csi_clks[CLK_DPHY].id = "mipi_dphy";
	isp->csi_clks[CLK_WRAP].id = "mipi_wrap";
	isp->csi_clks[CLK_CSI].id = "mipi_pclk";
	ret = devm_clk_bulk_get(dev, NUM_CSI_CLKS, isp->csi_clks);
	if (ret)
		return ret;

	isp->cis = devm_clk_get(dev, "cis");
	if (IS_ERR(isp->cis))
		return PTR_ERR(isp->cis);
	isp->sensor_reset = devm_gpiod_get_optional(dev, "sensor-reset",
						    GPIOD_OUT_LOW);
	if (IS_ERR(isp->sensor_reset))
		return dev_err_probe(dev, PTR_ERR(isp->sensor_reset),
				     "no sensor reset line\n");

	isp->irq = platform_get_irq_byname(pdev, "isp");
	if (isp->irq < 0)
		return isp->irq;

	/* User space reaches the registers at any time */
	ret = clk_bulk_prepare_enable(ARRAY_SIZE(isp->isp_clks), isp->isp_clks);
	if (ret)
		return ret;

	ret = fh_sensor_clock(isp, FH_SENSOR_RATE);
	if (ret)
		dev_warn(dev, "no sensor clock: %d\n", ret);

	media->isp = isp;
	writel(0, isp->regs + ISP_CTRL);
	writel(0, isp->regs + ISP_INT_ENABLE);

	ret = request_irq(isp->irq, fh_isp_irq, 0, "fh_isp", isp);
	if (ret)
		clk_bulk_disable_unprepare(ARRAY_SIZE(isp->isp_clks),
					   isp->isp_clks);

	return ret;
}

void fh_isp_remove(struct fh_media *media)
{
	struct fh_isp *isp = media->isp;

	free_irq(isp->irq, isp);
	if (isp->cis_on)
		clk_disable_unprepare(isp->cis);
	clk_bulk_disable_unprepare(ARRAY_SIZE(isp->isp_clks), isp->isp_clks);
}
