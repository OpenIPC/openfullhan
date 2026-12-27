// SPDX-License-Identifier: GPL-2.0-only
/*
 * Sound on Molchip FY01: the module and its devices.
 *
 * Based on molchip_i2s.c of Molchip's kernel for the MC6630,
 * Copyright (C) 2019 MOLCHIP(Shanghai) Co., Ltd., Junbao Zhang.
 */
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/slab.h>

#include "i2s.h"
#include "regs_i2s.h"

static char *p1 = "";
module_param(p1, charp, 0444);
MODULE_PARM_DESC(p1, "5wire: i2s-0 and i2s-1 share the clocks' pins");

static struct class *i2s_class;
static dev_t i2s_devt;

/* i2s-0's pins to their first function */
static int share_pins(void)
{
	static const u16 pins[] = { 0x138, 0x164, 0x168, 0x16c, 0x170 };
	void __iomem *mux = ioremap(0x28200000, 0x200);
	int i;

	if (!mux)
		return -ENOMEM;
	for (i = 0; i < ARRAY_SIZE(pins); i++)
		writel(readl(mux + pins[i]) & ~3, mux + pins[i]);
	iounmap(mux);
	return 0;
}

static struct clk *get_clk(struct i2s_dev *i2s, const char *name)
{
	char id[24];

	snprintf(id, sizeof(id), "%s%d", name, i2s->id);
	return devm_clk_get(i2s->dev, id);
}

static int get_clks(struct i2s_dev *i2s)
{
	struct device *dev = i2s->dev;
	int ret;

	i2s->clk = get_clk(i2s, "ckg_i2s");
	i2s->apb_clk = get_clk(i2s, "ckg_apb_i2s");
	i2s->top_clk = get_clk(i2s, "ckg_topclk_i2s");
	if (IS_ERR(i2s->clk))
		return dev_err_probe(dev, PTR_ERR(i2s->clk), "no ckg_i2s\n");
	if (IS_ERR(i2s->apb_clk))
		return dev_err_probe(dev, PTR_ERR(i2s->apb_clk), "no ckg_apb_i2s\n");
	if (IS_ERR(i2s->top_clk))
		return dev_err_probe(dev, PTR_ERR(i2s->top_clk), "no ckg_topclk_i2s\n");

	i2s->mclk = i2s->id == 3 ? 100000000 : 24000000;
	ret = clk_set_rate(i2s->top_clk, i2s->mclk);
	if (ret)
		return dev_err_probe(dev, ret, "no clock of %u Hz\n", i2s->mclk);
	ret = clk_prepare_enable(i2s->clk);
	if (ret)
		return ret;
	ret = clk_prepare_enable(i2s->apb_clk);
	if (ret)
		clk_disable_unprepare(i2s->clk);
	return ret;
}

static void put_clks(struct i2s_dev *i2s)
{
	clk_disable_unprepare(i2s->apb_clk);
	clk_disable_unprepare(i2s->clk);
}

static int ring_alloc(struct i2s_dev *i2s)
{
	size_t size = I2S_NODES * I2S_MAX_PERIOD;

	i2s->ring = kzalloc(size, GFP_KERNEL);
	if (!i2s->ring)
		return -ENOMEM;
	i2s->ring_dma = dma_map_single(i2s->dev, i2s->ring, size, DMA_BIDIRECTIONAL);
	if (dma_mapping_error(i2s->dev, i2s->ring_dma)) {
		kfree(i2s->ring);
		return -ENOMEM;
	}
	return 0;
}

static void ring_free(struct i2s_dev *i2s)
{
	dma_unmap_single(i2s->dev, i2s->ring_dma, I2S_NODES * I2S_MAX_PERIOD, DMA_BIDIRECTIONAL);
	kfree(i2s->ring);
}

static int i2s_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev, *node;
	struct resource *res;
	struct i2s_dev *i2s;
	int ret;

	i2s = devm_kzalloc(dev, sizeof(*i2s), GFP_KERNEL);
	if (!i2s)
		return -ENOMEM;
	i2s->dev = dev;
	i2s->base = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
	if (IS_ERR(i2s->base))
		return PTR_ERR(i2s->base);
	i2s->phys = res->start;
	i2s->id = of_alias_get_id(dev->of_node, "i2s");
	if (i2s->id < 0 || i2s->id >= I2S_DEVS)
		return dev_err_probe(dev, -EINVAL, "no alias i2s0 to i2s3\n");
	i2s->apb = syscon_regmap_lookup_by_phandle(dev->of_node, "mochip,syscon-ap-apb");
	if (IS_ERR(i2s->apb))
		return dev_err_probe(dev, PTR_ERR(i2s->apb), "no mochip,syscon-ap-apb\n");
	mutex_init(&i2s->mutex);
	i2s_buf_init(i2s);
	ret = get_clks(i2s);
	if (ret)
		return ret;
	ret = ring_alloc(i2s);
	if (ret)
		goto err_clks;

	i2s->shared = i2s->id == 1;
	if (!i2s->id && !strcmp(p1, "5wire")) {
		i2s->shared = true;
		ret = share_pins();
		if (ret)
			goto err_ring;
	}
	i2s_hw_init(i2s);
	i2s_dma_add(i2s);

	i2s->devt = i2s_devt + i2s->id;
	cdev_init(&i2s->cdev, &i2s_fops);
	i2s->cdev.owner = THIS_MODULE;
	ret = cdev_add(&i2s->cdev, i2s->devt, 1);
	if (ret)
		goto err_dma;
	node = device_create(i2s_class, dev, i2s->devt, NULL, "i2s-%d", i2s->id);
	if (IS_ERR(node)) {
		ret = PTR_ERR(node);
		goto err_cdev;
	}
	platform_set_drvdata(pdev, i2s);
	return 0;

err_cdev:
	cdev_del(&i2s->cdev);
err_dma:
	i2s_dma_del(i2s);
err_ring:
	ring_free(i2s);
err_clks:
	put_clks(i2s);
	return ret;
}

/* No file is open: they hold the module, and the driver cannot be unbound */
static void i2s_remove(struct platform_device *pdev)
{
	struct i2s_dev *i2s = platform_get_drvdata(pdev);

	device_destroy(i2s_class, i2s->devt);
	cdev_del(&i2s->cdev);
	i2s_dma_del(i2s);
	cancel_work_sync(&i2s->unmap_work);
	ring_free(i2s);
	put_clks(i2s);
}

static const struct of_device_id i2s_match[] = {
	{ .compatible = "molchip,i2s0" },
	{ .compatible = "molchip,i2s1" },
	{ .compatible = "molchip,i2s2" },
	{ .compatible = "molchip,i2s3" },
	{ }
};
MODULE_DEVICE_TABLE(of, i2s_match);

static struct platform_driver i2s_driver = {
	.probe = i2s_probe,
	.remove = i2s_remove,
	.driver = {
		.name = "molchip-i2s",
		.of_match_table = i2s_match,
		.suppress_bind_attrs = true,
	},
};

static int __init i2s_init(void)
{
	int ret;

	if (*p1 && strcmp(p1, "5wire"))
		pr_warn("i2s: p1 knows only 5wire\n");
	i2s_class = class_create("i2s-dev");
	if (IS_ERR(i2s_class))
		return PTR_ERR(i2s_class);
	ret = alloc_chrdev_region(&i2s_devt, 0, I2S_DEVS, "i2s");
	if (ret)
		goto err_class;
	ret = i2s_dma_init();
	if (ret)
		goto err_region;
	ret = i2s_umap_init();
	if (ret)
		goto err_dma;
	ret = platform_driver_register(&i2s_driver);
	if (ret)
		goto err_umap;
	return 0;

err_umap:
	i2s_umap_exit();
err_dma:
	i2s_dma_exit();
err_region:
	unregister_chrdev_region(i2s_devt, I2S_DEVS);
err_class:
	class_destroy(i2s_class);
	return ret;
}
module_init(i2s_init);

static void __exit i2s_exit(void)
{
	platform_driver_unregister(&i2s_driver);
	i2s_umap_exit();
	i2s_dma_exit();
	unregister_chrdev_region(i2s_devt, I2S_DEVS);
	class_destroy(i2s_class);
}
module_exit(i2s_exit);

MODULE_DESCRIPTION("Molchip FY01 I2S");
MODULE_LICENSE("GPL");
