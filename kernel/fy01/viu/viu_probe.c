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
#include "viu_mpp.h"

#define VIU_CLASS_NAME		"molchip_class_viu"
#define VIU_NAME		"molchip_viu"
#define VIU_PROC_NAME "viuctl"
static dev_t devno;
static struct class *cls;
static struct device *test_device;
struct mc_viu_info *viu_info;
static ssize_t procfs_viu_read(struct file *filp, char __user *buf, size_t len, loff_t *ops)
{
	viu_lld_dump_mgr(NULL);
	//note:must return 0.I donot want to send any data to userspace
	return 0;
}
static ssize_t procfs_viu_write(struct file *file, const char __user *buf, size_t size, loff_t *ppos)
{
	char cmd;

	if(size == 0)
		return 0;
	if(get_user(cmd, buf))
		return -EFAULT;

	if(cmd == 'c'){
		viu_sample(VIU_TEST_CASE_FIELD);
	}
	if(cmd == 'z'){
		viu_sample(VIU_TEST_CASE_FRAME);
	}
	if(cmd == 'r'){
		viu_proc_clear_cnt();
	}

	return size;
}

static const struct proc_ops viu_procfs_operations = {
	.proc_read = procfs_viu_read,
	.proc_write = procfs_viu_write,
};

static int mc_viu_dev_init(struct platform_device *pdev)
{
	int ret = 0;

	dev_info(&pdev->dev, "dev_init\n");

	ret = alloc_chrdev_region(&devno, 0, 1, VIU_NAME);
	if(ret < 0) {
		pr_err("failed to alloc_chrdev_region --> %d\n",ret);
		return ret;
	}


	cls = class_create(VIU_CLASS_NAME);
	if (IS_ERR(cls)) {
                pr_err("unable to create %s\n", VIU_CLASS_NAME);
		unregister_chrdev_region(devno, 1);
		return -EBUSY;
	}

	test_device = device_create(cls, NULL, devno, NULL, VIU_NAME);
	if (IS_ERR(test_device)) {
		class_destroy(cls);
		unregister_chrdev_region(devno, 1);
		return -EBUSY;
	}

	return 0;
}

static void mc_viu_dev_deinit(struct platform_device *pdev)
{
	device_destroy(cls, devno);
	class_destroy(cls);
	unregister_chrdev_region(devno, 1);
	dev_info(&pdev->dev, "exit\n");
}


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

	viu_info->dts_info.vioaph_base =  (uint32_t)devm_ioremap(dev, 0x34000000, 0x200);
	viu_info->dts_info.viuclksel_base =  (uint32_t)devm_ioremap(dev, 0x28100000, 0x1000);
	viu_info->dts_info.gpio0_base = (uint32_t)devm_ioremap(dev, 0x1b000000, 0x1000);
	viu_info->dts_info.cen_glb_apb_base = (uint32_t)devm_ioremap(dev, 0x28000000, 0x10000);
	viu_info->dts_info.top_pin_base = (uint32_t)devm_ioremap(dev, 0x28200000, 0x10000);
	viu_info->dts_info.vio_pin_base = (uint32_t)devm_ioremap(dev, 0x34400000, 0x10000);
	viu_info->dts_info.vpu_pin_base = (uint32_t)devm_ioremap(dev, 0x30100000, 0x10000);
	viu_info->dts_info.viu_qos_base = (uint32_t)devm_ioremap(dev, 0x28000000, 0x100);
	platform_set_drvdata(pdev, viu_info);

	mutex_init(&viu_info->viu_mgr->viu_mgr_lock);
	/* before the interrupts, whose handlers use both */
	set_viu_mgr(viu_info->viu_mgr);
	viu_info->viu_mgr->viu_sys_info = viu_info->dts_info;
	viu_init_tasklet();
	INIT_WORK(&viu_info->viu_mgr->overflow_recovery_work,
		  viu_overflow_recovery_work);

	ret = platform_get_irq(pdev, 0);
	if (ret < 0)
		goto exit;
	viu_info->dts_info.irq_viu_master = ret;
	ret = request_irq(viu_info->dts_info.irq_viu_master , viu_irq_handler, 0,
			pdev->name, viu_info);
	if (ret) {
		dev_err(dev, "failed to request irq_dhd\n");
		goto exit;
	}
	dev_info(dev, "master irq 0x%x\n",viu_info->dts_info.irq_viu_master);

	ret = platform_get_irq(pdev, 1);
	if (ret < 0)
		goto exit_irq;
	viu_info->dts_info.irq_viu_slave = ret;
	ret = request_irq(viu_info->dts_info.irq_viu_slave , viu_irq_lite_handler, 0,
			pdev->name, viu_info);
	if (ret) {
		dev_err(dev, "failed to request irq_dhd\n");
		goto exit_irq;
	}
	dev_info(dev, "slave irq 0x%x\n",viu_info->dts_info.irq_viu_slave);

	ret = mc_viu_dev_init(pdev);
	if (ret) {
		dev_err(dev, "failed to mc_viu_init\n");
		goto exit_irqs;
	}

	viu_info->viu_mgr->viu_sys_info = viu_info->dts_info;
    /* create debugfs for LLD driver test */
	viu_info->viu_proc_dir = proc_create(VIU_PROC_NAME, 0644, NULL, &viu_procfs_operations);
	if(viu_info->viu_proc_dir == NULL){
		dev_err(dev, "viu failed to create proc fs\n");
	}
	return 0;

exit_irqs:
	free_irq(viu_info->dts_info.irq_viu_slave, viu_info);
exit_irq:
	free_irq(viu_info->dts_info.irq_viu_master, viu_info);
exit:
	viu_rm_tasklet();
	set_viu_mgr(NULL);
	mutex_destroy(&viu_info->viu_mgr->viu_mgr_lock);

	return ret;
}

static void mc_viu_remove(struct platform_device *pdev)
{
	struct mc_viu_info *viu = platform_get_drvdata(pdev);

	dev_info(&pdev->dev, "remove\n");

	if(viu->viu_proc_dir)
		remove_proc_entry(VIU_PROC_NAME, NULL);
	mc_viu_dev_deinit(pdev);

	//first what starts the tasklets and the work, then these
	free_irq(viu->dts_info.irq_viu_slave, viu);
	free_irq(viu->dts_info.irq_viu_master, viu);
	viu_stop_timers(viu->viu_mgr);
	viu_rm_tasklet();
	cancel_work_sync(&viu->viu_mgr->overflow_recovery_work);

	set_viu_mgr(NULL);
	mutex_destroy(&viu->viu_mgr->viu_mgr_lock);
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
		/* There is one VIU, and its state is global */
		.suppress_bind_attrs = true,
	},
};

int mc_viu_init(void)
{
	int ret = platform_driver_register(&mc_viu_driver);

	if(ret == 0 && !get_viu_dev_mgr()){
		pr_err("viu: no device\n");
		platform_driver_unregister(&mc_viu_driver);
		ret = -ENODEV;
	}
	return ret;
}

void mc_viu_exit(void)
{
	platform_driver_unregister(&mc_viu_driver);
}

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Molchip viu driver");
MODULE_ALIAS("viu module");

