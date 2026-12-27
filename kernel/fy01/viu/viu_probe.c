/*
 *  Copyright (C) 2019 MOLCHIP(Shanghai) Co., Ltd.
 *  Author: Jiaxi Mei<rudy.mei@molchip.com>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 */
#include "viu_lld_interface.h"
#include "viu_proc.h"
#include "viu_util.h"

#define VIU_CLASS_NAME		"molchip_class_viu"
#define VIU_NAME		"molchip_viu"
#define VIU_PROC_NAME "viuctl"
static volatile int count = 0;
struct cdev viu_cdev;
static int major;
static int minor;
static dev_t devno;
static struct class *cls;
static struct device *test_device;
struct mc_viu_info *viu_info;
ssize_t procfs_viu_read(struct file *filp, char __user *buf, size_t len, loff_t *ops)
{
	viu_lld_dump_mgr();
	//note:must return 0.I donot want to send any data to userspace
	return 0;
}
static ssize_t procfs_viu_write(struct file *file, const char __user *buf, size_t size, loff_t *ppos)
{
	char cmd[10];
	int ret;
	memset(cmd, 0, sizeof(cmd));
	if(size > sizeof(cmd)){
		return 1;
	}
	ret = copy_from_user(cmd, buf, size);
	if(0 > ret)
		return 0;
	if(cmd[0] == 'c'){
		viu_sample(VIU_TEST_CASE_FIELD);
	}
	if(cmd[0] == 'z'){
		viu_sample(VIU_TEST_CASE_FRAME);
	}
	if((cmd[0] >= '0') && (cmd[0] <= '7')){
		//int chn = cmd[0] - '0';
	}
	return 1;
}

static const struct file_operations viu_procfs_operations = {
	.owner = THIS_MODULE,
	.read =  procfs_viu_read,//cat
	.write = procfs_viu_write,//echo
};

static int mc_viu_dev_init(struct platform_device *pdev)
{
	int ret = 0;

	dev_info(&pdev->dev, "dev_init\n");

	ret = alloc_chrdev_region(&devno, minor, 1, VIU_NAME);
	if(ret < 0) {
		pr_err("failed to alloc_chrdev_region --> %d\n",ret);
		return ret;
	}
	major = MAJOR(devno);
	minor = MINOR(devno);

    viu_cdev.owner = THIS_MODULE;
	//TODO : fops comes from hld define
   // cdev_init(&viu_cdev, NULL);
    //ret = cdev_add(&viu_cdev, devno, 1);
	//if (ret) {
    //            pr_err("unable to register %s dev\n", VIU_NAME);
    //            return ret;
     //   }

	cls = class_create(THIS_MODULE, VIU_CLASS_NAME);
	if (IS_ERR(cls)) {
                pr_err("unable to create %s\n", VIU_CLASS_NAME);
		return -EBUSY;
	}

	test_device = device_create(cls, NULL, devno, NULL, VIU_NAME);
	if (IS_ERR(test_device)) {
		return -EBUSY;
	}

	return 0;
}

static void mc_viu_dev_deinit(struct platform_device *pdev)
{
	if (cls) {
		device_destroy(cls, devno);
		class_destroy(cls);
	}
	unregister_chrdev(major, "viu");
	dev_info(&pdev->dev, "exit\n");
}
extern irqreturn_t viu_irq_handler(int irq, void *priv);
extern irqreturn_t viu_irq_lite_handler(int irq, void *priv);
extern void set_viu_mgr(struct viu_dev_mgr *viu_mgr);
extern int viu_init_tasklet(void);
extern int viu_rm_tasklet(void);

static int mc_viu_probe(struct platform_device *pdev)
{
	int ret = 0;
	struct device *dev = &pdev->dev;
	struct resource *res;

	//dev_info(dev, "probe start\n");
	dev_info(dev, "VIU_LLD_VER:%s\n",VIU_LLD_VER);

	viu_info = devm_kzalloc(dev, sizeof(struct mc_viu_info), GFP_KERNEL);
	if (!viu_info) {
		return -ENOMEM;
	}
	memset(viu_info,0,sizeof(struct mc_viu_info));
	viu_info->viu_mgr = devm_kzalloc(dev, sizeof(struct viu_dev_mgr), GFP_KERNEL);
	if (!viu_info->viu_mgr) {
		return -ENOMEM;
	}
	memset(viu_info->viu_mgr,0,sizeof(struct viu_dev_mgr));
	//dev_info(dev, "probe:devm_kzalloc mem size:%d\n",sizeof(struct mc_viu_info)+sizeof(struct viu_dev_mgr));
	//dev_info(dev, "probe:const var size:%d\n",sizeof(viu_ch_info)+sizeof(viu_port_info)+sizeof(viu_enc_info));
	//dev_info(dev, "probe:viu_cfg_info:%d,viu_buf_mgr:%d\n",sizeof(viu_cfg_info),sizeof(struct viu_buf_mgr));

	viu_info->dev = &pdev->dev;
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	viu_info->dts_info.viu_base = (uint32_t)devm_ioremap_resource(dev, res);
	if (IS_ERR((__force void *)viu_info->dts_info.viu_base))
		return -1;
	dev_info(dev, "reg base 0x%x\n", viu_info->dts_info.viu_base);
	viu_info->dts_info.viu_lite_base = viu_info->dts_info.viu_base+0x10000;

	viu_info->dts_info.vioaph_base =  (uint32_t)devm_ioremap_nocache(dev, 0x34000000, 0x200);
	viu_info->dts_info.viuclksel_base =  (uint32_t)devm_ioremap_nocache(dev, 0x28100000, 0x1000);
	viu_info->dts_info.gpio0_base = (uint32_t)devm_ioremap_nocache(dev, 0x1b000000, 0x1000);
	viu_info->dts_info.cen_glb_apb_base = (uint32_t)devm_ioremap_nocache(dev, 0x28000000, 0x10000);
	viu_info->dts_info.top_pin_base = (uint32_t)devm_ioremap_nocache(dev, 0x28200000, 0x10000);
	viu_info->dts_info.vio_pin_base = (uint32_t)devm_ioremap_nocache(dev, 0x34400000, 0x10000);
	viu_info->dts_info.vpu_pin_base = (uint32_t)devm_ioremap_nocache(dev, 0x30100000, 0x10000);
	viu_info->dts_info.viu_qos_base = (uint32_t)devm_ioremap_nocache(dev, 0x28000000, 0x100);
	platform_set_drvdata(pdev, viu_info);

	mutex_init(&viu_info->viu_mgr->viu_mgr_lock);

	res = platform_get_resource(pdev, IORESOURCE_IRQ, 0);
	if (!res) {
		dev_err(dev, "get IRQ resource failed.\n");
		ret = -ENXIO;
		goto exit;
	}
	viu_info->dts_info.irq_viu_master = platform_get_irq(pdev, 0);
	ret = devm_request_irq(dev, viu_info->dts_info.irq_viu_master , viu_irq_handler, 0,
			pdev->name, viu_info);
	if (ret) {
		dev_err(dev, "failed to request irq_dhd\n");
		printk(KERN_ERR "failed to request irq_dhd\n");
		goto exit;
	}
	dev_info(dev, "master irq 0x%x\n",viu_info->dts_info.irq_viu_master);

	res = platform_get_resource(pdev, IORESOURCE_IRQ, 1);
	if (!res) {
		dev_err(dev, "get IRQ resource failed.\n");
		ret = -ENXIO;
		goto exit;
	}
	viu_info->dts_info.irq_viu_slave = platform_get_irq(pdev, 1);
	ret = devm_request_irq(dev, viu_info->dts_info.irq_viu_slave , viu_irq_lite_handler, 0,
			pdev->name, viu_info);
	if (ret) {
		dev_err(dev, "failed to request irq_dhd\n");
		printk(KERN_ERR "failed to request irq_dhd\n");
		goto exit;
	}
	dev_info(dev, "slave irq 0x%x\n",viu_info->dts_info.irq_viu_slave);

	ret = mc_viu_dev_init(pdev);
	if (ret) {
		dev_err(dev, "failed to mc_viu_init\n");
		goto exit;
	}

	viu_info->viu_mgr->viu_sys_info = viu_info->dts_info;
	set_viu_mgr(viu_info->viu_mgr);
	viu_init_tasklet();
    /* create debugfs for LLD driver test */
	viu_info->viu_proc_dir = proc_create(VIU_PROC_NAME, 0777, viu_info->viu_proc_dir, &viu_procfs_operations);
	if(viu_info->viu_proc_dir == NULL){
		dev_err(dev, "viu failed to create proc fs\n");
	}
	return 0;

exit:
	mc_viu_dev_deinit(pdev);
	viu_rm_tasklet();
	mutex_destroy(&viu_info->viu_mgr->viu_mgr_lock);

	return ret;
}

static int mc_viu_remove(struct platform_device *pdev)
{
	struct mc_viu_info *viu = platform_get_drvdata(pdev);

	dev_info(&pdev->dev, "remove\n");

	mc_viu_dev_deinit(pdev);
	viu_rm_tasklet();
	cancel_work_sync(&viu->viu_mgr->overflow_recovery_work);
	mutex_destroy(&viu->viu_mgr->viu_mgr_lock);
	if(viu_info->viu_proc_dir)
		remove_proc_entry(VIU_PROC_NAME, NULL);
	devm_kfree(&pdev->dev, viu->viu_mgr);
	devm_kfree(&pdev->dev, viu);
	return 0;
}

static const struct of_device_id mc_viu_match[] = {
	{
		.compatible = "molchip,mc-viu",
	},
	{},
};

MODULE_DEVICE_TABLE(of, mc_viu_match);

static struct platform_driver mc_viu_driver = {
	.probe = mc_viu_probe,
	.remove = mc_viu_remove,
	.driver = {
		.name = "mc_viu",
		.of_match_table = mc_viu_match,
	},
};

static int mc_viu_init(void)
{
	return platform_driver_register(&mc_viu_driver);
}

static void mc_viu_exit(void)
{
	platform_driver_unregister(&mc_viu_driver);
}

module_init(mc_viu_init);
module_exit(mc_viu_exit);
//module_platform_driver(mc_viu_driver);
//MODULE_LICENSE("Dual BSD/GPL");
MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Molchip viu driver");
MODULE_ALIAS("viu module");

