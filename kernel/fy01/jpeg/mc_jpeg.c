/*
 * Copyright (C) 2019 MOLCHIP(Shanghai) Co., Ltd.
 * Author: Tiago Dong<tiago.dong@molchip.com>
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

#include "jpeg_common.h"
#include "jpeg_api.h"

#define JPEG_NAME			"molchip_jpeg"
#define JPEG_CLASS_NAME		"molchip_class_jpeg"

static int major;
static int minor;
static dev_t devno;
static struct class *cls;
static struct device *test_device;
struct cdev jpeg_cdev;

int jpeg_dbgfs_para = 3;//log level

static ssize_t debugfs_jpeg_write(struct file *file, const char __user *buf, size_t size, loff_t *ppos)
{
	int rtn = 0;
	char cmd[10];

	memset(cmd, 0x00, sizeof(cmd));
	if (size > sizeof(cmd)) {
		return 1;
	}

	rtn = copy_from_user(cmd, buf, size);
	if (0 > rtn)
		return 0;

	if (cmd[0] == 'z') {
		//jpeg_sample();
		printk("jpeg sample\n");
	}

	return 1;
}

static const struct file_operations jpeg_dbg_operations = {
	.write = debugfs_jpeg_write,
};

static int mcjpeg_open(struct inode *node, struct file *file)
{
	int rtn = 0;
	printk("%s, %d\n", __func__, __LINE__);
	return rtn;
}

static int mcjpeg_release(struct inode *node, struct file *file)
{
	int rtn = 0;
	printk("%s, %d\n", __func__, __LINE__);
	return rtn;
}

static long mcjpeg_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	int rtn = 0;
	printk("%s, %d\n", __func__, __LINE__);
	return rtn;
}

static ssize_t mcjpeg_read(struct file *file, char __user *buffer, size_t size, loff_t *loff)
{
	int rtn = 0;
	printk("%s, %d\n", __func__, __LINE__);
	return rtn;
}

static ssize_t mcjpeg_write(struct file *file, const char __user *buffer, size_t size, loff_t *loff)
{
	int rtn = 0;
	printk("%s, %d\n", __func__, __LINE__);
	return rtn;
}

static const struct file_operations mcjpeg_fops = {
	.owner = THIS_MODULE,
	.open = mcjpeg_open,
	.release = mcjpeg_release,
	.unlocked_ioctl = mcjpeg_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = mcjpeg_ioctl,
#endif
	.read = mcjpeg_read,
	.write = mcjpeg_write,
	.llseek = default_llseek,
};

static int mcjpeg_init(void)
{
	int rtn = 0;

	rtn = alloc_chrdev_region(&devno, minor, 1, JPEG_NAME);
	if (rtn < 0) {
		pr_err("fail to alloc_chrdev_region, %s !\n", JPEG_NAME);
		return rtn;
	}
	major = MAJOR(devno);
	minor = MINOR(devno);

	cdev_init(&jpeg_cdev, &mcjpeg_fops);
	jpeg_cdev.owner = THIS_MODULE;
	rtn = cdev_add(&jpeg_cdev, devno, 1);
	if (rtn) {
		pr_err("fail to register %s dev !\n", JPEG_NAME);
		return rtn;
	}

	cls = class_create(THIS_MODULE, JPEG_CLASS_NAME);
	if (IS_ERR(cls)) {
		pr_err("fail to create %s !\n", JPEG_CLASS_NAME);
		return -EBUSY;
	}

	test_device = device_create(cls, NULL, devno, NULL, JPEG_NAME);
	if (IS_ERR(test_device)) {
		pr_err("fail to create %s device !\n", JPEG_NAME);
		return -EBUSY;
	}

	return rtn;
}

static void mcjpeg_exit(void)
{
	if (!IS_ERR(cls)) {
		device_destroy(cls, devno);
		class_destroy(cls);
	}
	unregister_chrdev(major, JPEG_NAME);
}

static int mc_jpeg_probe(struct platform_device *pdev)
{
	int rtn = 0;
	struct mc_jpeg *jpeg;
	struct device *dev = &pdev->dev;
	struct resource *res;
	jpeg_context_t *jpeg_handle = NULL;

	jpeg = devm_kzalloc(dev, sizeof(*jpeg), GFP_KERNEL);
	if (!jpeg) {
		dev_err(dev, "fail to devm_kzalloc mc_jpeg !\n");
		return -ENOMEM;
	}
	jpeg->dev = &pdev->dev;

	jpeg->reg.vdu_jpeg_clk = devm_clk_get(&pdev->dev, "vdu_jpeg_clk");
	if (IS_ERR(jpeg->reg.vdu_jpeg_clk)) {
		dev_err(&pdev->dev, "fail to found vdu_jpeg_clk !\n");
		rtn = PTR_ERR(jpeg->reg.vdu_jpeg_clk);
		goto alloc_exit;
	}

	jpeg->reg.vdu_ahb_reg = syscon_regmap_lookup_by_phandle(dev->of_node, "mochip,syscon-ap-vdu");
	if (IS_ERR(jpeg->reg.vdu_ahb_reg)) {
		dev_err(dev, "fail to map vdu_ahb_reg !\n");
		rtn = PTR_ERR(jpeg->reg.vdu_ahb_reg);
		goto alloc_exit;
	}

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	jpeg->reg.jpeg_cfg_base = devm_ioremap_resource(dev, res);
	if (IS_ERR((__force void *)jpeg->reg.jpeg_cfg_base)) {
		rtn = PTR_ERR((__force void *)jpeg->reg.jpeg_cfg_base);
		goto alloc_exit;
	}

	jpeg_handle = JPEG_Create_Handle();
	if (!jpeg_handle) {
		dev_err(dev, "fail to create handle !\n");
		rtn = -ENOMEM;
		goto handle_exit;
	}
	JPEG_Set_Context(jpeg_handle);
	jpeg_handle->vdu_ahb_reg = jpeg->reg.vdu_ahb_reg;
	jpeg_handle->jpeg_cfg_base = (uint32_t)jpeg->reg.jpeg_cfg_base;
	jpeg_handle->vdu_jpeg_clk = jpeg->reg.vdu_jpeg_clk;

	res = platform_get_resource(pdev, IORESOURCE_IRQ, 0);
	if (!res) {
		dev_err(dev, "fail to get IRQ resource !\n");
		rtn = -ENXIO;
		goto handle_exit;
	}
	jpeg->reg.jpeg_irq = platform_get_irq(pdev, 0);
	rtn = devm_request_irq(dev, jpeg->reg.jpeg_irq, JPEG_Irq_Handler, 0, pdev->name, jpeg);
	if (rtn) {
		dev_err(dev, "fail to request irq !\n");
		goto handle_exit;
	}

	platform_set_drvdata(pdev, jpeg);
	mutex_init(&jpeg_handle->jpeg_mutex);
	rtn = mcjpeg_init();
	if (rtn) {
		dev_err(dev, "fail to init mcjpeg !\n");
		goto init_exit;
	}

	jpeg->jpeg_debugfs_dir= debugfs_create_dir("jpeg", 0);
	if (!jpeg->jpeg_debugfs_dir) {
		dev_err(dev, "fail to create /sys/kernel/debug/jpeg !\n");
	}
	debugfs_create_x32("jpegpara", 0777, jpeg->jpeg_debugfs_dir, &jpeg_dbgfs_para);
	debugfs_create_file("jpegctrl", S_IFREG | S_IRUGO, jpeg->jpeg_debugfs_dir, NULL, &jpeg_dbg_operations);

	return rtn;

init_exit:
	mcjpeg_exit();
	mutex_destroy(&jpeg_handle->jpeg_mutex);
handle_exit:
	JPEG_Destroy_Handle();
alloc_exit:
	devm_kfree(&pdev->dev, jpeg);

	return rtn;
}

static const struct of_device_id mc_jpeg_match[] = {
	{
		.compatible = "molchip,mc-jpeg",
	},
	{},
};

MODULE_DEVICE_TABLE(of, mc_jpeg_match);

static int mc_jpeg_remove(struct platform_device *pdev)
{
	int rtn = 0;
	struct mc_jpeg *jpeg = platform_get_drvdata(pdev);
	jpeg_context_t *jpeg_handle = JPEG_Get_Context();

	mcjpeg_exit();
	mutex_destroy(&jpeg_handle->jpeg_mutex);
	JPEG_Destroy_Handle();
	devm_kfree(&pdev->dev, jpeg);

	return rtn;
}

static struct platform_driver mc_jpeg_driver = {
	.probe = mc_jpeg_probe,
	.remove = mc_jpeg_remove,
	.driver = {
		.name = "mc_jpeg",
		.of_match_table = mc_jpeg_match,
	},
};

static int mc_jpeg_init(void)
{
	return platform_driver_register(&mc_jpeg_driver);
}

static void mc_jpeg_exit(void)
{
	platform_driver_unregister(&mc_jpeg_driver);
}

module_init(mc_jpeg_init);
module_exit(mc_jpeg_exit);
MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Molchip JPEG driver");
MODULE_ALIAS("jpeg module");

