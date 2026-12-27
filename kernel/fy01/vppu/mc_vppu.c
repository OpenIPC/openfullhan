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

#include "vppu_common.h"

#define VPPU_NAME			"molchip_vppu"
#define VPPU_CLASS_NAME		"molchip_class_vppu"

static int major;
static int minor;
static dev_t devno;
static struct class *cls;
static struct device *test_device;
struct cdev vppu_cdev;

int vppu_dbgfs_para = 3;//log level

static ssize_t debugfs_vppu_write(struct file *file, const char __user *buf, size_t size, loff_t *ppos)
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
		//vppu_sample();
		printk("vppu sample\n");
	}

	return 1;
}

static const struct file_operations vppu_dbg_operations = {
	.write = debugfs_vppu_write,
};

static void mcvppu_free_mem(struct mc_vppu *vppu)
{
	struct device *dev = vppu->dev;
	size_t buf_size = 0;

	/*cmd_num 4, 22.25kb*/
	buf_size = 0x700 * CMD_NUM * 2 + 0x400 * CMD_NUM * 2 + 0x40 * 4;

	if (vppu->mem.vir_addr) {
		dma_free_coherent(dev, buf_size, vppu->mem.vir_addr, vppu->mem.phy_addr);
	}
}

static int mcvppu_alloc_mem(struct mc_vppu *vppu)
{
	int rtn = 0;
	struct device *dev = vppu->dev;
	size_t buf_size = 0;
	vppu->mem.vir_addr = NULL;

	/*cmd_num 4, 22.25kb*/
	buf_size = 0x700 * CMD_NUM * 2 + 0x400 * CMD_NUM * 2 + 0x40 * 4;

	vppu->mem.vir_addr = dma_alloc_coherent(dev, buf_size, &vppu->mem.phy_addr, GFP_KERNEL);
	if (!vppu->mem.vir_addr) {
		dev_err(dev, "alloc mem fail !\n");
		return PTR_ERR(vppu->mem.vir_addr);
	}

	return rtn;
}

static int mcvppu_open(struct inode *node, struct file *file)
{
	int rtn = 0;
	printk("%s, %d\n", __func__, __LINE__);
	return rtn;
}

static int mcvppu_release(struct inode *node, struct file *file)
{
	int rtn = 0;
	printk("%s, %d\n", __func__, __LINE__);
	return rtn;
}

static long mcvppu_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	int rtn = 0;
	printk("%s, %d\n", __func__, __LINE__);
	return rtn;
}

static ssize_t mcvppu_read(struct file *file, char __user *buffer, size_t size, loff_t *loff)
{
	int rtn = 0;
	printk("%s, %d\n", __func__, __LINE__);
	return rtn;
}

static ssize_t mcvppu_write(struct file *file, const char __user *buffer, size_t size, loff_t *loff)
{
	int rtn = 0;
	printk("%s, %d\n", __func__, __LINE__);
	return rtn;
}

static const struct file_operations mcvppu_fops = {
	.owner = THIS_MODULE,
	.open = mcvppu_open,
	.release = mcvppu_release,
	.unlocked_ioctl = mcvppu_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = mcvppu_ioctl,
#endif
	.read = mcvppu_read,
	.write = mcvppu_write,
	.llseek = default_llseek,
};

static int mcvppu_init(void)
{
	int rtn = 0;

	rtn = alloc_chrdev_region(&devno, minor, 1, VPPU_NAME);
	if (rtn < 0) {
		pr_err("fail to alloc_chrdev_region, %s !\n", VPPU_NAME);
		return rtn;
	}
	major = MAJOR(devno);
	minor = MINOR(devno);

	cdev_init(&vppu_cdev, &mcvppu_fops);
	vppu_cdev.owner = THIS_MODULE;
	rtn = cdev_add(&vppu_cdev, devno, 1);
	if (rtn) {
		pr_err("fail to register %s dev !\n", VPPU_NAME);
		return rtn;
	}

	cls = class_create(THIS_MODULE, VPPU_CLASS_NAME);
	if (IS_ERR(cls)) {
		pr_err("fail to create %s !\n", VPPU_CLASS_NAME);
		return -EBUSY;
	}

	test_device = device_create(cls, NULL, devno, NULL, VPPU_NAME);
	if (IS_ERR(test_device)) {
		pr_err("fail to create %s device !\n", VPPU_NAME);
		return -EBUSY;
	}

	return rtn;
}

static void mcvppu_exit(void)
{
	if (!IS_ERR(cls)) {
		device_destroy(cls, devno);
		class_destroy(cls);
	}
	unregister_chrdev(major, VPPU_NAME);
}

static int mc_vppu_probe(struct platform_device *pdev)
{
	int rtn = 0;
	struct mc_vppu *vppu;
	struct device *dev = &pdev->dev;
	struct resource *res;
	vppu_context_t *vppu_handle = NULL;

	vppu = devm_kzalloc(dev, sizeof(*vppu), GFP_KERNEL);
	if (!vppu) {
		dev_err(dev, "fail to devm_kzalloc mc_vppu !\n");
		return -ENOMEM;
	}
	vppu->dev = &pdev->dev;

	vppu->reg.vpu_vppu_clk = devm_clk_get(&pdev->dev, "vpu_vppu_clk");
	if (IS_ERR(vppu->reg.vpu_vppu_clk)) {
		dev_err(&pdev->dev, "fail to found vpu_vppu_clk !\n");
		rtn = PTR_ERR(vppu->reg.vpu_vppu_clk);
		goto alloc_exit;
	}
	vppu->reg.vpu_mux_vppu = devm_clk_get(&pdev->dev, "vpu_mux_vppu");
	if (IS_ERR(vppu->reg.vpu_mux_vppu)) {
		dev_err(&pdev->dev, "fail to found vpu_mux_vppu !\n");
		rtn = PTR_ERR(vppu->reg.vpu_mux_vppu);
		goto alloc_exit;
	}
	vppu->reg.vpu_apb_vdma = devm_clk_get(&pdev->dev, "vpu_apb_vdma");
	if (IS_ERR(vppu->reg.vpu_apb_vdma)) {
		dev_err(&pdev->dev, "fail to found vpu_apb_vdma !\n");
		rtn = PTR_ERR(vppu->reg.vpu_apb_vdma);
		goto alloc_exit;
	}
	vppu->reg.vpu_axi_vdma = devm_clk_get(&pdev->dev, "vpu_axi_vdma");
	if (IS_ERR(vppu->reg.vpu_axi_vdma)) {
		dev_err(&pdev->dev, "fail to found vpu_axi_vdma !\n");
		rtn = PTR_ERR(vppu->reg.vpu_axi_vdma);
		goto alloc_exit;
	}
	vppu->reg.vpu_apb_reg = syscon_regmap_lookup_by_phandle(dev->of_node, "mochip,syscon-ap-vpu");
	if (IS_ERR(vppu->reg.vpu_apb_reg)) {
		dev_err(dev, "fail to map vpu_apb_reg !\n");
		rtn = PTR_ERR(vppu->reg.vpu_apb_reg);
		goto alloc_exit;
	}

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	vppu->reg.vppu_cfg_base = devm_ioremap_resource(dev, res);
	if (IS_ERR((__force void *)vppu->reg.vppu_cfg_base)) {
		rtn = PTR_ERR((__force void *)vppu->reg.vppu_cfg_base);
		goto alloc_exit;
	}
	res = platform_get_resource(pdev, IORESOURCE_MEM, 1);
	vppu->reg.vdma_apb_cfg_base = devm_ioremap_resource(dev, res);
	if (IS_ERR((__force void *)vppu->reg.vdma_apb_cfg_base)) {
		rtn = PTR_ERR((__force void *)vppu->reg.vdma_apb_cfg_base);
		goto alloc_exit;
	}
	res = platform_get_resource(pdev, IORESOURCE_MEM, 2);
	vppu->reg.vdma_axi_cfg_base = devm_ioremap_resource(dev, res);
	if (IS_ERR((__force void *)vppu->reg.vdma_axi_cfg_base)) {
		rtn = PTR_ERR((__force void *)vppu->reg.vdma_axi_cfg_base);
		goto alloc_exit;
	}

	vppu_handle = vppu_create_handle();
	if (!vppu_handle) {
		dev_err(dev, "fail to create handle !\n");
		rtn = -ENOMEM;
		goto handle_exit;
	}
	vppu_set_context(vppu_handle);
	vppu_handle->vpu_apb_reg = vppu->reg.vpu_apb_reg;
	vppu_handle->vppu_cfg_base = (uint32_t)vppu->reg.vppu_cfg_base;
	vppu_handle->vdma_apb_cfg_base = (uint32_t)vppu->reg.vdma_apb_cfg_base;
	vppu_handle->vdma_axi_cfg_base = (uint32_t)vppu->reg.vdma_axi_cfg_base;
	vppu_handle->vpu_vppu_clk = vppu->reg.vpu_vppu_clk;
	vppu_handle->vpu_mux_vppu = vppu->reg.vpu_mux_vppu;
	vppu_handle->vpu_apb_vdma = vppu->reg.vpu_apb_vdma;
	vppu_handle->vpu_axi_vdma = vppu->reg.vpu_axi_vdma;
	vppu_handle->dev = dev;

	res = platform_get_resource(pdev, IORESOURCE_IRQ, 0);
	if (!res) {
		dev_err(dev, "fail to get IRQ0 resource !\n");
		rtn = -ENXIO;
		goto handle_exit;
	}
	vppu->reg.vppu_ch0_irq = platform_get_irq(pdev, 0);
	rtn = devm_request_irq(dev, vppu->reg.vppu_ch0_irq, vppu_ch0_irq_handler, 0, pdev->name, vppu);
	if (rtn) {
		dev_err(dev, "fail to request vppu ch0 irq !\n");
		goto handle_exit;
	}
	res = platform_get_resource(pdev, IORESOURCE_IRQ, 1);
	if (!res) {
		dev_err(dev, "fail to get IRQ1 resource !\n");
		rtn = -ENXIO;
		goto handle_exit;
	}
	vppu->reg.vppu_ch1_irq = platform_get_irq(pdev, 1);
	rtn = devm_request_irq(dev, vppu->reg.vppu_ch1_irq, vppu_ch1_irq_handler, 0, pdev->name, vppu);
	if (rtn) {
		dev_err(dev, "fail to request vppu ch1 irq !\n");
		goto handle_exit;
	}
	res = platform_get_resource(pdev, IORESOURCE_IRQ, 2);
	if (!res) {
		dev_err(dev, "fail to get IRQ2 resource !\n");
		rtn = -ENXIO;
		goto handle_exit;
	}
	vppu->reg.vdma_irq = platform_get_irq(pdev, 2);
	rtn = devm_request_irq(dev, vppu->reg.vdma_irq, vdma_irq_handler, 0, pdev->name, vppu);
	if (rtn) {
		dev_err(dev, "fail to request vdma irq !\n");
		goto handle_exit;
	}

	platform_set_drvdata(pdev, vppu);
	mutex_init(&vppu_handle->vppu_mutex);
	rtn = mcvppu_init();
	if (rtn) {
		dev_err(dev, "fail to init mcvppu !\n");
		goto init_exit;
	}
	rtn = mcvppu_alloc_mem(vppu);
	if (rtn) {
		dev_err(dev, "fail to alloc vppu mem !\n");
		goto init_exit;
	}
	vppu_handle->phyaddr = (uint32_t)(vppu->mem.phy_addr);
	vppu_handle->viraddr = (uint32_t)(vppu->mem.vir_addr);

	vppu->vppu_debugfs_dir= debugfs_create_dir("vppu", 0);
	if (!vppu->vppu_debugfs_dir) {
		dev_err(dev, "fail to create /sys/kernel/debug/vppu !\n");
	}
	debugfs_create_x32("vppupara", 0777, vppu->vppu_debugfs_dir, &vppu_dbgfs_para);
	debugfs_create_file("vppuctrl", S_IFREG | S_IRUGO, vppu->vppu_debugfs_dir, NULL, &vppu_dbg_operations);

	return rtn;

init_exit:
	mcvppu_free_mem(vppu);
	mcvppu_exit();
	mutex_destroy(&vppu_handle->vppu_mutex);
handle_exit:
	vppu_destroy_handle();
alloc_exit:
	devm_kfree(&pdev->dev, vppu);

	return rtn;
}

static const struct of_device_id mc_vppu_match[] = {
	{
		.compatible = "molchip,mc-vppu",
	},
	{},
};

MODULE_DEVICE_TABLE(of, mc_vppu_match);

static int mc_vppu_remove(struct platform_device *pdev)
{
	int rtn = 0;
	struct mc_vppu *vppu = platform_get_drvdata(pdev);
	vppu_context_t *vppu_handle = vppu_get_context();

	mcvppu_free_mem(vppu);
	mcvppu_exit();
	mutex_destroy(&vppu_handle->vppu_mutex);
	vppu_destroy_handle();
	devm_kfree(&pdev->dev, vppu);

	return rtn;
}

static struct platform_driver mc_vppu_driver = {
	.probe = mc_vppu_probe,
	.remove = mc_vppu_remove,
	.driver = {
		.name = "mc_vppu",
		.of_match_table = mc_vppu_match,
	},
};

static int mc_vppu_init(void)
{
	return platform_driver_register(&mc_vppu_driver);
}

static void mc_vppu_exit(void)
{
	platform_driver_unregister(&mc_vppu_driver);
}

module_init(mc_vppu_init);
module_exit(mc_vppu_exit);
MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Molchip VPPU driver");
MODULE_ALIAS("vppu module");

