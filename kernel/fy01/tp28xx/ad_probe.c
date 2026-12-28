/*
 * Copyright (C) 2019 MOLCHIP(Shanghai) Co., Ltd.
 * Author: Jun Bao Zhang<junbao.zhang@molchip.com>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 */
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/kthread.h>
#include <linux/module.h>
#include <linux/clk.h>
#include <linux/regmap.h>
#include <linux/mfd/syscon.h>
#include <linux/list.h>
#include <linux/err.h>
#include <linux/interrupt.h>
#include <linux/iommu.h>
#include <linux/device.h>
#include <linux/miscdevice.h>
#include <linux/firmware.h>
#include <linux/kobject.h>
#include <linux/fs.h>
#include <linux/sysfs.h>
#include <linux/proc_fs.h>
#include <linux/debugfs.h>
#include <linux/seq_file.h>
#include <linux/cdev.h>
#include <linux/uaccess.h>
#include <linux/sched.h>
#include <linux/sizes.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#include <linux/of_platform.h>
#include <linux/of_reserved_mem.h>
#include <linux/types.h>
#include <linux/ktime.h>
#include <linux/time.h>
#include <linux/timekeeping.h>
#include <linux/delay.h>
#include <linux/notifier.h>
#include <linux/spinlock.h>
#include <linux/mm.h>
#include <linux/io.h>
#include <asm/mmu.h>
#include <linux/mmu_context.h>

#include <linux/platform_device.h>


#include "tp28xx.h"

#define AD_CLASS_NAME		"molchip_class_ad"
#define AD_NAME				"molchip_ad"


struct cdev ad_cdev;
static int minor;
static dev_t devno;
static struct class *cls;
static struct device *test_device;




static const struct file_operations tp28xx_fops = {
	.owner = THIS_MODULE,
	.open = tp28xx_open,
	.unlocked_ioctl = tp28xx_ioctl,
};


static int mc_ad_dev_init(void)
{
	int rtn = 0;

	rtn = alloc_chrdev_region(&devno, minor, 1, AD_NAME);
	if (rtn < 0) {
		pr_err("fail to alloc_chrdev_region, %s !\n", AD_NAME);
		return rtn;
	}
	minor = MINOR(devno);

	cdev_init(&ad_cdev, &tp28xx_fops);
	ad_cdev.owner = THIS_MODULE;
	rtn = cdev_add(&ad_cdev, devno, 1);
	if (rtn) {
		pr_err("fail to register %s dev !\n", AD_NAME);
		goto err_region;
	}

	cls = class_create(AD_CLASS_NAME);
	if (IS_ERR(cls)) {
		pr_err("fail to create %s !\n", AD_CLASS_NAME);
		rtn = PTR_ERR(cls);
		goto err_cdev;
	}

	test_device = device_create(cls, NULL, devno, NULL, AD_NAME);
	if (IS_ERR(test_device)) {
		pr_err("fail to create %s device !\n", AD_NAME);
		rtn = PTR_ERR(test_device);
		goto err_class;
	}

	return 0;

err_class:
	class_destroy(cls);
err_cdev:
	cdev_del(&ad_cdev);
err_region:
	unregister_chrdev_region(devno, 1);
	return rtn;
}

static void mc_ad_dev_deinit(void)
{
	device_destroy(cls, devno);
	class_destroy(cls);
	cdev_del(&ad_cdev);
	unregister_chrdev_region(devno, 1);
}




static int molchip_ad_probe(struct platform_device *pdev)
{
	int rtn = 0;
	struct device *dev = &pdev->dev;
	struct mc_ad_ctl* tp_ctl;

	tp_ctl = devm_kzalloc(dev, sizeof(*tp_ctl), GFP_KERNEL);
	if (!tp_ctl)
		return -ENOMEM;

	tp_ctl->dev = &pdev->dev;

	platform_set_drvdata(pdev, tp_ctl);

	rtn = mc_ad_dev_init();
	if (rtn) {
		dev_err(dev, "fail to init ad dev !\n");
		goto init_exit;
	}

	//pin max config





	dev_info(&pdev->dev, "ad probe done!\n");

init_exit:
	return rtn;
}


static void molchip_ad_remove(struct platform_device *pdev)
{
	mc_ad_dev_deinit();
}


static const struct of_device_id mc_tp2828_dt_ids[] = {
	{ .compatible = "molchip,tp2828" },
	{ /* sentinel */ }
};

MODULE_DEVICE_TABLE(of, mc_tp2828_dt_ids);

static struct platform_driver mc_ad_driver = {
	.probe  = molchip_ad_probe,
	.remove = molchip_ad_remove,
	.driver = {
		.name = "mc-tp28xx",
		.of_match_table = mc_tp2828_dt_ids,
	},
};

static int mc_ad_init(void)
{
	return platform_driver_register(&mc_ad_driver);
}
static void mc_ad_exit(void)
{
	platform_driver_unregister(&mc_ad_driver);
	tp28xx_i2c_exit();
}

module_init(mc_ad_init);
module_exit(mc_ad_exit);


MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Molchip tp driver");
MODULE_ALIAS("molchip tp module");

