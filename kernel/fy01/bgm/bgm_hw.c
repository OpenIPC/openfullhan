// SPDX-License-Identifier: GPL-2.0
/*
 * The hardware: starting it with a list of register writes ("package") in
 * memory, its interrupt and its counters.
 *
 * The device tree's node, with the clock of drivers/clk/molchip:
 *
 *	bgm: bgm@11806000 {
 *		compatible = "molchip,fy01-bgm";
 *		reg = <0x11806000 0x200>;
 *		interrupts = <GIC_SPI 83 IRQ_TYPE_EDGE_RISING>;
 *		clocks = <&ap_ahb FY01_AHB_BGM>;
 *		clock-names = "clk_ahb_bgm_en";
 *	};
 *
 * The values of the package are those that Molchip's module writes. What most
 * of them do in the block is only known by name.
 */
#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>

#include "bgm.h"

#define BGM_EN			0x00
#define  BGM_EN_ON		0x112
#define  BGM_EN_OFF		0x113
#define BGM_STATUS		0x04	/* write back to clear */
#define  BGM_ST_DONE		BIT(7)
#define BGM_IRQ_EN		0x08
#define BGM_START		0x2c
#define BGM_PKG			0x38	/* the package's address; ends the list in it */
#define BGM_COUNTS		0xbc

/* A picture takes some milliseconds at most */
#define BGM_TIMEOUT_MS		200

/* A header: values, registers counted from 0x11800000, more headers follow */
#define PKG_HEAD(cnt, reg, more)	((u32)(more) << 31 | (cnt) << 24 | (0x6000 + (reg)) / 4)

static struct {
	struct device *dev;	/* set once it is ready */
	void __iomem *regs;
	struct completion done;
} hw;

/* 0x44 to 0x84 */
static const u32 bgm_params[] = {
	0x00320a10,		/* first background from many pictures, not used */
	0x00000010, 0x00640464,	/* the single gaussian of each pixel */
	0xc80a0f0f,		/* difference to the picture before: bits 7:0 limit */
	0x02000204, 0x64041964,	/* several gaussians, not used */
	0x00a01919,		/* also disturb: camera shake and the like */
	0x19020464,
	0x14000a04,		/* bits 28:24 limit of a block's difference */
	0x0f0f5140,		/* the darkest and brightest luma that counts */
	/* Which of 5x5 neighbours count, and from bit 26 on how many it takes */
	0x0c0739c0, 0x0c0739c0, 0x11ffffff, 0x980739c0, 0x100739c0, 0x980739c0,
	0x100739c0,
};

void bgm_hw_package(u32 pkg[BGM_PKG_WORDS], const struct bgm_hw_job *j)
{
	u32 *p = pkg;

	*p++ = PKG_HEAD(1, BGM_IRQ_EN, 1);
	*p++ = BGM_ST_DONE;
	*p++ = PKG_HEAD(1, 0x30, 1);
	*p++ = 0x10000;
	*p++ = PKG_HEAD(33, BGM_PKG, 0);
	*p++ = 0;		/* no other package */
	*p++ = 1;		/* compare; one gaussian */
	*p++ = (j->h - 1) << 16 | (j->w - 1);
	memcpy(p, bgm_params, sizeof(bgm_params));
	p += ARRAY_SIZE(bgm_params);
	*p++ = j->out.cnt1;
	*p++ = 0;		/* several gaussians */
	*p++ = j->gauss;
	*p++ = j->prev;
	*p++ = j->cur;
	*p++ = j->bkg;
	*p++ = j->fixed;
	*p++ = j->out.disturb;
	*p++ = j->out.fg;
	*p++ = j->out.diff;
	*p++ = j->out.cnt0;
	*p++ = j->out.pos0;
	*p++ = j->out.pos1;
}

/* One picture. The package is in memory, and so is all that it points to. */
void bgm_hw_start(u32 pkg)
{
	writel(readl(hw.regs + BGM_STATUS), hw.regs + BGM_STATUS);
	reinit_completion(&hw.done);
	bgm_stat.busy = true;
	bgm_stat.kicks++;
	/* writel() orders this behind the writes to memory */
	writel(pkg, hw.regs + BGM_PKG);
	writel(BGM_EN_ON, hw.regs + BGM_EN);
	writel(1, hw.regs + BGM_START);
}

static u32 high(u32 v)
{
	return v >> 16;
}

static u32 low(u32 v)
{
	return v & 0xffff;
}

static void read_counts(struct bgm_counts *n)
{
	u32 v[18], i;

	for (i = 0; i < ARRAY_SIZE(v); i++)
		v[i] = readl(hw.regs + BGM_COUNTS + i * 4);
	n->fg = v[0] & 0x3ffff;
	n->off_static = v[1] & 0x3ffff;
	n->diff = v[2] & 0x3ffff;
	n->runs[0] = high(v[3]);
	n->runs[1] = high(v[4]);
	n->same_prev = low(v[3]);
	n->same_bkg = low(v[4]);
	n->sum_prev = v[5] & 0x3ffffff;
	n->sum_bkg = v[6] & 0x3ffffff;
	n->blocks = low(v[7]);
	for (i = 0; i < 2; i++) {
		const u32 *r = &v[8 + i * 5];

		n->bkg[i] = r[0] & 0x3ffff;
		n->dark[i] = r[1] & 0x3ffff;
		n->bright[i] = r[2] & 0x3ffff;
		n->luma[i] = r[3] & 0x3ffffff;
		n->luma_bkg[i] = r[4] & 0x3ffffff;
	}
}

/* The end of the picture that was started */
int bgm_hw_wait(struct bgm_counts *n)
{
	bool ok = wait_for_completion_timeout(&hw.done, msecs_to_jiffies(BGM_TIMEOUT_MS));

	if (!ok && (readl(hw.regs + BGM_STATUS) & BGM_ST_DONE)) {
		/* It is done, but its interrupt got lost */
		bgm_stat.late_irqs++;
		ok = true;
	}
	bgm_stat.busy = false;
	if (!ok) {
		bgm_stat.timeouts++;
		writel(BGM_EN_OFF, hw.regs + BGM_EN);
		dev_warn_ratelimited(hw.dev, "the hardware does not finish a picture\n");
		return -ETIMEDOUT;
	}
	bgm_stat.done++;
	read_counts(n);
	return 0;
}

static irqreturn_t bgm_irq(int irq, void *data)
{
	u32 st = readl(hw.regs + BGM_STATUS);

	if (!st)
		return IRQ_NONE;
	writel(st, hw.regs + BGM_STATUS);
	if (st & BGM_ST_DONE) {
		bgm_stat.irqs++;
		complete(&hw.done);
	}
	return IRQ_HANDLED;
}

static int bgm_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct clk *clk;
	int irq, ret;

	hw.regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(hw.regs))
		return PTR_ERR(hw.regs);
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	clk = devm_clk_get_optional_enabled(dev, "clk_ahb_bgm_en");
	if (IS_ERR(clk))
		return dev_err_probe(dev, PTR_ERR(clk), "no clock\n");

	init_completion(&hw.done);
	writel(readl(hw.regs + BGM_STATUS), hw.regs + BGM_STATUS);
	ret = devm_request_irq(dev, irq, bgm_irq, IRQF_SHARED, "bgm", &hw);
	if (ret)
		return ret;
	hw.dev = dev;
	return 0;
}

static void bgm_remove(struct platform_device *pdev)
{
	writel(0, hw.regs + BGM_IRQ_EN);
	writel(BGM_EN_OFF, hw.regs + BGM_EN);
	hw.dev = NULL;
}

static const struct of_device_id bgm_of_match[] = {
	{ .compatible = "molchip,fy01-bgm" },
	{ }
};
MODULE_DEVICE_TABLE(of, bgm_of_match);

static struct platform_driver bgm_driver = {
	.probe = bgm_probe,
	.remove = bgm_remove,
	.driver = {
		.name = "bgm",
		.of_match_table = bgm_of_match,
		.suppress_bind_attrs = true,
	},
};

int bgm_hw_init(void)
{
	int ret = platform_driver_register(&bgm_driver);

	if (!ret && !hw.dev) {
		platform_driver_unregister(&bgm_driver);
		ret = -ENODEV;
	}
	return ret;
}

void bgm_hw_exit(void)
{
	platform_driver_unregister(&bgm_driver);
}
