// SPDX-License-Identifier: GPL-2.0
/*
 * Starting the VPU, its interrupt, and the few registers that the CPU writes.
 */
#include <linux/bits.h>
#include <linux/clk.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>

#include "vpu_hw.h"

/* Outside of the VPU, without names that we know */
#define VPU_RESET		0x30000010
#define  VPU_RESET_BIT		BIT(2)
#define VPU_AXI			0x2c100304
#define  VPU_AXI_IDLE		BIT(24)
#define VPU_CLK_SEL		0x28100228

#define IDLE_POLLS		90000

struct vpu_hw_stat vpu_hw_stat;

static struct {
	struct device *dev;	/* set once it is ready */
	void __iomem *regs, *axi, *reset;
	bool wide_logo;
	void (*done)(void);

	/* Written with the interrupt off or before a start */
	u32 next;		/* the second half's package, or 0 */
	bool finished;
	ktime_t started;
} hw;

static void hw_start(u32 pkg)
{
	writel(pkg, hw.regs + VPU_NEXT_PKG);
	writel((readl(hw.regs + VPU_CTRL) & 0xffc0) | BIT(24) | BIT(16) | 0x15,
	       hw.regs + VPU_CTRL);
}

/* The VPU says "done" before its last writes are in memory */
static void wait_idle(void)
{
	u32 busy = 0, axi = 0, i;

	for (i = 0; i < IDLE_POLLS; i++) {
		busy = readl(hw.regs + VPU_BUSY) | VPU_BUSY_ANY;
		if (readl(hw.axi) & VPU_AXI_IDLE)
			axi++;
		if (busy == VPU_BUSY_IDLE && axi >= 2)
			break;
	}
	vpu_hw_stat.busy = busy;
}

static irqreturn_t vpu_irq(int irq, void *data)
{
	u32 st = readl(hw.regs + VPU_STATUS);

	if (!st)
		return IRQ_NONE;
	writel(st, hw.regs + VPU_STATUS);

	if (st & VPU_ST_SLICE_ERR)
		vpu_hw_stat.slice_err++;
	if (st & VPU_ST_START && !hw.next)
		vpu_hw_stat.starts++;
	if (st & VPU_ST_DONE && !hw.finished) {
		wait_idle();
		if (hw.next) {
			u32 next = hw.next;

			hw.next = 0;
			hw_start(next);
		} else {
			vpu_hw_stat.ends++;
			vpu_hw_stat.run_us = ktime_us_delta(ktime_get(), hw.started);
			WRITE_ONCE(hw.finished, true);
			hw.done();
		}
	}
	return IRQ_HANDLED;
}

/* One picture. done() is called from the interrupt after the last half. */
void vpu_hw_kick(const struct vpu_regs *r)
{
	hw.next = r->in.num > 1 ? r->pkg[1].phys : 0;
	hw.started = ktime_get();
	WRITE_ONCE(hw.finished, false);
	vpu_hw_stat.kicks++;
	wmb();		/* the package is in memory */
	hw_start(r->pkg[0].phys);
}

bool vpu_hw_done(void)
{
	return READ_ONCE(hw.finished);
}

/* How many bytes the slice compressor made */
u32 vpu_hw_slice_len(void)
{
	return readl(hw.regs + VPU_SLICE_LEN) & 0x3fffff;
}

u32 vpu_hw_cpy_sum(u32 blks)
{
	u32 sum = readl(hw.regs + VPU_CPY_SUM0);

	return blks > 1 ? sum + readl(hw.regs + VPU_CPY_SUM1) : sum;
}

static void hw_regs_init(void)
{
	static const u32 yuv2rgb[] = {	/* studio range BT.601 */
		0x400, 0x0400048f, 0x1dad1e6c, 0x08240402, 0x0fb70000,
		0x0f7e003e, 0x000a0a0a,
	};
	static const u32 dmu[2][6] = {	/* more room for the logos' reads */
		{ 0xb8b2aca6, 0xd0cac4be, 0xd0d0d0d0, 0xd0d0d0d0, 0xe8e2dcd6, 0xfffaf4ee },
		{ 0x06060606, 0x06060606, 0, 0, 0x06060606, 0x05060606 },
	};
	u32 i;

	for (i = 0; i < ARRAY_SIZE(yuv2rgb); i++)
		writel(yuv2rgb[i], hw.regs + VPU_YUV2RGB + i * 4);
	writel(0x101, hw.regs + VPU_IRQ_EN);
	writel(0xfffffefe, hw.regs + VPU_IRQ_MASK);
	writel(8, hw.regs + VPU_CLK_GATE + 8);
	writel(0xdc1, hw.regs + VPU_CLK_GATE + 4);
	writel(3, hw.regs + VPU_CLK_GATE);
	for (i = 0; hw.wide_logo && i < 6; i++) {
		writel(dmu[0][i], hw.regs + VPU_LOGO_DMU0 + i * 4);
		writel(dmu[1][i], hw.regs + VPU_LOGO_DMU1 + i * 4);
	}
	for (i = 0; i < 3; i++) {
		writel(0, hw.regs + VPU_SLICE_LEN + i * 4);
		writel(0, hw.regs + VPU_NR_REF_LEN + i * 4);
	}
	writel(readl(hw.regs + VPU_STATUS), hw.regs + VPU_STATUS);
}

/* For a picture that never ends */
void vpu_hw_reset(void)
{
	unsigned long flags;
	u32 val;

	local_irq_save(flags);
	val = readl(hw.reset);
	writel(val | VPU_RESET_BIT, hw.reset);
	writel(val & ~VPU_RESET_BIT, hw.reset);
	hw.next = 0;
	WRITE_ONCE(hw.finished, true);
	hw_regs_init();
	local_irq_restore(flags);
}

static int vpu_probe(struct platform_device *pdev)
{
	static const char * const clks[] = {
		"clk_vpu_en", "clk_ahb_vpu_en", "clk_vdu_en",
	};
	struct device *dev = &pdev->dev;
	void __iomem *sel;
	struct clk *clk;
	int irq, ret;
	u32 i;

	hw.regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(hw.regs))
		return PTR_ERR(hw.regs);
	hw.reset = devm_ioremap(dev, VPU_RESET, 4);
	hw.axi = devm_ioremap(dev, VPU_AXI, 4);
	sel = devm_ioremap(dev, VPU_CLK_SEL, 4);
	if (!hw.reset || !hw.axi || !sel)
		return -ENOMEM;
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	for (i = 0; i < ARRAY_SIZE(clks); i++) {
		clk = devm_clk_get_optional_enabled(dev, clks[i]);
		if (IS_ERR(clk))
			return dev_err_probe(dev, PTR_ERR(clk), "clock %s\n", clks[i]);
	}

	writel(3, sel);
	writel((readl(hw.axi) & 0xff0400ff) | 0x40001, hw.axi);
	hw.finished = true;
	hw_regs_init();
	ret = devm_request_irq(dev, irq, vpu_irq, IRQF_SHARED, "vpu", &hw);
	if (ret)
		return ret;
	hw.dev = dev;
	return 0;
}

static void vpu_remove(struct platform_device *pdev)
{
	writel(0, hw.regs + VPU_IRQ_EN);
	hw.dev = NULL;
}

static const struct of_device_id vpu_of_match[] = {
	{ .compatible = "molchip,fy01-vpu" },
	{ }
};
MODULE_DEVICE_TABLE(of, vpu_of_match);

static struct platform_driver vpu_driver = {
	.probe = vpu_probe,
	.remove = vpu_remove,
	.driver = {
		.name = "vpu",
		.of_match_table = vpu_of_match,
		.suppress_bind_attrs = true,
	},
};

int vpu_hw_init(bool wide_logo, void (*done)(void))
{
	int ret;

	hw.wide_logo = wide_logo;
	hw.done = done;
	ret = platform_driver_register(&vpu_driver);
	if (!ret && !hw.dev) {
		platform_driver_unregister(&vpu_driver);
		ret = -ENODEV;
	}
	return ret;
}

void vpu_hw_exit(void)
{
	platform_driver_unregister(&vpu_driver);
}
