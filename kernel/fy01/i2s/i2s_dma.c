// SPDX-License-Identifier: GPL-2.0-only
/*
 * Molchip's dma64 controller, for sound only.
 *
 * It has 32 channels for the whole chip. In Molchip's kernel a dmaengine
 * driver has them; Linux 7.3 has none, and a kernel without CONFIG_DMADEVICES
 * could not load one. Sound is all that needs it for now, so this module
 * programs the four channels it uses itself. A dmaengine driver for the same
 * device tree node would have to replace this file.
 *
 * A device has a ring of three periods. The channel goes round a list of three
 * descriptors and interrupts after each. The I2S asks for a fragment when its
 * FIFO crosses the threshold.
 */
#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>

#include "i2s.h"
#include "regs_i2s.h"

/* Registers of the controller */
#define DMA_PAUSE		0x00
#define   DMA_AUTOGATE		0x3f0000
#define DMA_FRAG_WAIT		0x04
#define DMA_INT_STATUS		0x14
/* of a channel */
#define DMA_CH(n)		(0x40 * (n))
#define CH_PAUSE		0x00
#define   PAUSE_EN		BIT(0)
#define   PAUSE_STATE		BIT(2)
#define CH_CFG			0x08
#define   CFG_EN		BIT(0)
#define   CFG_LLIST		BIT(4)
#define   CFG_PRIORITY_3	(3 << 12)
#define CH_INT			0x0c
#define   INT_TRSC		BIT(2)
#define   INT_ALL		0x1f
#define   INT_STATUS_SHIFT	16
#define   INT_CLEAR_SHIFT	24
#define CH_FRAG_LEN		0x18
#define CH_BLK_LEN		0x1c
#define CH_TRSC_LEN		0x20
#define   DUMMY_LEN		10
#define CH_LLIST_PTR		0x30

/* A descriptor: a channel's registers from CH_SRC to the block steps */
struct dma64_lli {
	__le32 src;
	__le32 dst;
	__le32 frag;
#define   FRAG_WORDS		(2 << 30 | 2 << 28)
#define   FRAG_FIX_DST		BIT(21)
#define   FRAG_FIX		BIT(20)
	__le32 blk;
	__le32 trsc;
	__le32 step;
#define   STEP_WORDS		(4 << 16 | 4)
	__le32 wrap[2];
	__le32 next;
	__le32 rsv[7];
};

/* A fragment is what the FIFO's threshold leaves room for */
#define FRAG_BYTES		0x80
#define FRAG_BYTES_20CHN	0x78

/* An I2S's request lines */
#define REQ_RX(id)		(10 + 2 * (id))
#define REQ_TX(id)		(11 + 2 * (id))

struct dma64 {
	void __iomem *regs, *ch, *req;
	struct clk_bulk_data *clks;
	int num_clks;
	int irq;
	struct dma64_lli *lli;		/* I2S_NODES for each device */
	dma_addr_t lli_dma;
	struct i2s_dev *user[I2S_DEVS];	/* the device is the channel, too */
};

static struct dma64 *dma64;

static irqreturn_t dma64_irq(int irq, void *data)
{
	struct dma64 *d = data;
	u32 chans = readl(d->regs + DMA_INT_STATUS) & GENMASK(I2S_DEVS - 1, 0);
	irqreturn_t ret = IRQ_NONE;
	int i;

	for (i = 0; i < I2S_DEVS; i++) {
		void __iomem *reg = d->ch + DMA_CH(i) + CH_INT;
		u32 val, status;

		if (!(chans & BIT(i)))
			continue;
		val = readl(reg);
		status = val >> INT_STATUS_SHIFT & INT_ALL;
		writel((val & INT_ALL) | INT_ALL << INT_CLEAR_SHIFT, reg);
		if ((status & INT_TRSC) && d->user[i]) {
			atomic_inc(&d->user[i]->periods);
			tasklet_hi_schedule(&d->user[i]->tasklet);
		}
		ret = IRQ_HANDLED;
	}
	return ret;
}

void i2s_dma_add(struct i2s_dev *i2s)
{
	dma64->user[i2s->id] = i2s;
}

/* The channel is stopped */
void i2s_dma_del(struct i2s_dev *i2s)
{
	dma64->user[i2s->id] = NULL;
}

int i2s_dma_start(struct i2s_dev *i2s)
{
	void __iomem *ch = dma64->ch + DMA_CH(i2s->id);
	u32 at = i2s->id * I2S_NODES, period = i2s->period;
	u32 frag = i2s->chn_num == 20 ? FRAG_BYTES_20CHN : FRAG_BYTES;
	bool tx = i2s->mode == I2S_MODE_TX;
	dma_addr_t lli = dma64->lli_dma + at * sizeof(*dma64->lli);
	int i;

	if (!period || period % 4)
		return -EINVAL;

	for (i = 0; i < I2S_NODES; i++) {
		struct dma64_lli *l = &dma64->lli[at + i];
		u32 mem = i2s->ring_dma + i * period, fifo = i2s->phys + I2S_FIFO;

		memset(l, 0, sizeof(*l));
		l->src = cpu_to_le32(tx ? mem : fifo);
		l->dst = cpu_to_le32(tx ? fifo : mem);
		l->frag = cpu_to_le32(FRAG_WORDS | FRAG_FIX | (tx ? FRAG_FIX_DST : 0) | frag);
		l->blk = cpu_to_le32(frag);
		l->trsc = cpu_to_le32(period);
		l->step = cpu_to_le32(STEP_WORDS);
		l->next = cpu_to_le32(lli + (i + 1) % I2S_NODES * sizeof(*l));
	}

	atomic_set(&i2s->periods, 0);
	i2s->node = 0;
	i2s->run_period = period;

	/* The order of Molchip's driver; the request line comes last */
	writel(0, ch + CH_PAUSE);
	writel(INT_ALL << INT_CLEAR_SHIFT | INT_TRSC, ch + CH_INT);
	writel(CFG_EN | CFG_PRIORITY_3, ch + CH_CFG);
	writel(DUMMY_LEN, ch + CH_BLK_LEN);
	writel(DUMMY_LEN, ch + CH_TRSC_LEN);
	writel(DUMMY_LEN, ch + CH_FRAG_LEN);
	writel(CFG_EN | CFG_PRIORITY_3 | CFG_LLIST, ch + CH_CFG);
	writel(lli, ch + CH_LLIST_PTR);
	writel(i2s->id + 1, dma64->req + 4 * (tx ? REQ_TX(i2s->id) : REQ_RX(i2s->id)));
	return 0;
}

void i2s_dma_stop(struct i2s_dev *i2s)
{
	void __iomem *ch = dma64->ch + DMA_CH(i2s->id);
	int i;

	/* Let a fragment on its way end */
	writel(PAUSE_EN, ch + CH_PAUSE);
	for (i = 0; i < 20 && !(readl(ch + CH_PAUSE) & PAUSE_STATE); i++)
		udelay(2);
	writel(0, dma64->req + 4 * REQ_RX(i2s->id));
	writel(0, dma64->req + 4 * REQ_TX(i2s->id));
	writel(0, ch + CH_CFG);
	writel(INT_ALL << INT_CLEAR_SHIFT, ch + CH_INT);
	synchronize_irq(dma64->irq);
}

static int dma64_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct dma64 *d;
	int i, ret;

	d = devm_kzalloc(dev, sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;
	d->regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(d->regs))
		return PTR_ERR(d->regs);
	d->ch = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(d->ch))
		return PTR_ERR(d->ch);
	d->req = devm_platform_ioremap_resource(pdev, 2);
	if (IS_ERR(d->req))
		return PTR_ERR(d->req);
	d->irq = platform_get_irq(pdev, 0);
	if (d->irq < 0)
		return d->irq;
	d->lli = dmam_alloc_coherent(dev, I2S_DEVS * I2S_NODES * sizeof(*d->lli),
				     &d->lli_dma, GFP_KERNEL);
	if (!d->lli)
		return -ENOMEM;
	d->num_clks = devm_clk_bulk_get_all_enabled(dev, &d->clks);
	if (d->num_clks < 0)
		return dev_err_probe(dev, d->num_clks, "no clocks\n");

	for (i = 0; i < I2S_DEVS; i++) {
		writel(0, d->ch + DMA_CH(i) + CH_CFG);
		writel(INT_ALL << INT_CLEAR_SHIFT, d->ch + DMA_CH(i) + CH_INT);
	}
	writel(readl(d->regs + DMA_PAUSE) | DMA_AUTOGATE, d->regs + DMA_PAUSE);
	writel(readl(d->regs + DMA_FRAG_WAIT) & ~0xffff, d->regs + DMA_FRAG_WAIT);

	ret = devm_request_irq(dev, d->irq, dma64_irq, 0, "i2s-dma64", d);
	if (ret)
		return ret;
	dma64 = d;
	return 0;
}

static const struct of_device_id dma64_match[] = {
	{ .compatible = "molchip,dma64" },
	{ }
};

static struct platform_driver dma64_driver = {
	.probe = dma64_probe,
	.driver = {
		.name = "i2s-dma64",
		.of_match_table = dma64_match,
		.suppress_bind_attrs = true,
	},
};

/* Before the devices' driver: they look for the controller once */
int i2s_dma_init(void)
{
	int ret = platform_driver_register(&dma64_driver);

	if (!ret && !dma64) {
		pr_err("i2s: no DMA controller: is molchip,dma64 in the device tree?\n");
		platform_driver_unregister(&dma64_driver);
		ret = -ENODEV;
	}
	return ret;
}

void i2s_dma_exit(void)
{
	platform_driver_unregister(&dma64_driver);
	dma64 = NULL;
}
