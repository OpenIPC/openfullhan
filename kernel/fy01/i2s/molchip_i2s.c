/*
 * Copyright (C) 2019 MOLCHIP(Shanghai) Co., Ltd.
 * Author: Junbao Zhang<junbao.zhang@molchip.com>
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
#include <linux/platform_device.h>
#include <linux/delay.h>
#include <linux/regmap.h>
#include <linux/mfd/syscon.h>


#include "regs_i2s.h"
#include "gbl_audio.h"
#include "i2s_com.h"
#include "i2s_dma.h"


static const struct file_operations i2s_fops = {
	.owner = THIS_MODULE,
	.open = i2sdev_open,
	.unlocked_ioctl = i2sdev_ioctl,
	.poll = i2s_poll,
};


#ifdef CONFIG_DEBUG_FS

#include "tp_com.h"
#include "hdmi_com.h"
int i2s_dbgfs_log = 0;
static u32 hdmi_base = 0;

u32 i2s_get_hdmi_base(void)
{
	printk("get hdmi base addr:%x\n",hdmi_base);

	return hdmi_base;
}



#ifdef CONFIG_VIDEO_MOLCHIP_TP28XX
extern int mc_tp2828_audio_init(int port_id);
#endif

static ssize_t debugfs_i2s_write(struct file *file, const char __user *buf, size_t size, loff_t *ppos)
{
	char cmd[10];
	int ret;
	memset(cmd, 0, sizeof(cmd));
	if (size > sizeof(cmd)) {
		printk("debugfs_platcam_write,echo para too large\n");
		return 1;
	}
	ret = copy_from_user(cmd, buf, size);
	if (0 > ret)
		return 0;
	if (cmd[0] == 'r') {
#ifdef CONFIG_VIDEO_MOLCHIP_TP28XX
		mc_tp2828_audio_init(0);
#else
		sample_code();
#endif
		printk("%s \n",cmd);
	}
	if (cmd[0] == 'w') {
		sample_20chn_code();
		printk("%s \n",cmd);
	}
	if (cmd[0] == 't') {
		hdmi_sample_code();
		printk("%s \n",cmd);
	}

	printk("%s\n",__func__);
	return 1;

}
static const struct file_operations i2s_dbg_operations = {
	.write = debugfs_i2s_write,
};

#endif

static int major[4];
static int minor[4];
static dev_t devno[4];
static struct class *i2s_dev_class;
static int i2s_dev_init(void)
{
	pr_info("******%s*******\n",__func__);

	i2s_dev_class = class_create(THIS_MODULE, "i2s-dev");
	if (IS_ERR(i2s_dev_class)) {
		pr_err("unable to create i2s-dev\n");
		return -EBUSY;
	}

	return 0;
}

static int i2s_dev_attach(struct molchip_i2s *i2s)
{
	int rtn = 0;
	int id;

	static struct device *dev;

	id = i2s->id;

	dev_dbg(i2s->dev,"******%s*******\n",__func__);
	rtn = alloc_chrdev_region(&devno[id], minor[id], 1, "i2s");
	if (rtn < 0) {
		dev_err(i2s->dev,"failed to alloc_chrdev_region, %d\n", rtn);
		return rtn;
	}

	major[id] = MAJOR(devno[id]);
	minor[id] = MINOR(devno[id]);

	dev_dbg(i2s->dev,"major=%x minor=%x\n",major[id],minor[id]);

	cdev_init(&i2s->i2s_cdev, &i2s_fops);
	i2s->i2s_cdev.owner = THIS_MODULE;
	rtn = cdev_add(&i2s->i2s_cdev, devno[id], 1);
	if (rtn) {
		dev_err(i2s->dev,"unable to register i2s-%d dev\n", i2s->id);
		return rtn;
	}

	dev = device_create(i2s_dev_class, NULL, devno[id], NULL, "i2s-%d", i2s->id);
	if (IS_ERR(dev)) {
		dev_err(i2s->dev,"unable to create i2s-%d device\n", i2s->id);
		return -EBUSY;
	}

	pr_info("i2s-%d dev attach finished!\n",i2s->id);
	return 0;
}
static int i2s_dev_deinit(void)
{
	if (!IS_ERR(i2s_dev_class)) {
		class_destroy(i2s_dev_class);
	}

	return 0;
}

static int i2s_dev_detach(struct molchip_i2s *i2s)
{
	int id;

	id = i2s->id;

	device_destroy(i2s_dev_class, devno[id]);

	unregister_chrdev(major[id], "i2s");

	return 0;
}
static void molchip_i2s_free(struct molchip_i2s *i2s)
{


}
static int i2s_enable_clk(struct molchip_i2s *i2s)
{
	int ret;

	ret = clk_set_rate(i2s->ap_sys_clk_top, 100000000);//100M
	if (ret)
		goto out;

	i2s->i2s_main_clk = 100000000;

	ret = clk_prepare_enable(i2s->ap_peri_i2s);
	if (ret)
		goto out;
	ret = clk_prepare_enable(i2s->ap_peri_apb_i2s);
	if (ret)
		goto out;
	return 0;

out:
	return ret;
}

static int molchip_i2s_probe(struct platform_device *pdev)
{
	int rtn = 0;
	int id=-1;
	u32 i=0;
	struct molchip_i2s *i2s=NULL;
	struct resource *res=NULL;
	struct device *dev = &pdev->dev;
	char i2s_clk[20];

	i2s = devm_kzalloc(dev, sizeof(*i2s), GFP_KERNEL);
	if (!i2s) {
		dev_err(&pdev->dev,"kzalloc i2s failed\n");
		rtn = -ENOMEM;
		goto err_dev_deinit;
	}

	i2s->dev = &pdev->dev;
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	i2s->base = devm_ioremap_resource(dev, res);
	if (IS_ERR(i2s->base)){
		dev_err(&pdev->dev,"i2s base addr err\n");
		rtn = PTR_ERR(i2s->base);
		goto err_1;
	}

	i2s->phy_base = (void *)res->start;

	platform_set_drvdata(pdev, i2s);

	mutex_init(&i2s->i2s_mutex);

	id = of_alias_get_id(i2s->dev->of_node, "i2s");

	if (id < 0) {
		dev_err(&pdev->dev, "failed to get i2s id\n");
		rtn = -ENXIO;
		goto err_2;
	}

	i2s->id = id;
	i2s_printk("%s id:%x\n",i2s->dev->of_node->name,id);

	sprintf(i2s_clk,"ckg_i2s%d",i2s->id);

	i2s->ap_peri_i2s = devm_clk_get(dev, i2s_clk);
	if (IS_ERR(i2s->ap_peri_i2s)){
		dev_err(&pdev->dev,"ap peri clk failed\n");
		rtn = PTR_ERR(i2s->ap_peri_i2s);
		goto err_2;
	}

	sprintf(i2s_clk,"ckg_apb_i2s%d",i2s->id);

	i2s->ap_peri_apb_i2s = devm_clk_get(dev, i2s_clk);
	if (IS_ERR(i2s->ap_peri_apb_i2s)){
		dev_err(&pdev->dev,"ap peri apb clk failed\n");
		rtn = PTR_ERR(i2s->ap_peri_apb_i2s);
		goto err_2;
	}

	sprintf(i2s_clk,"ckg_topclk_i2s%d",i2s->id);

	i2s->ap_sys_clk_top = devm_clk_get(dev, i2s_clk);
	if (IS_ERR(i2s->ap_sys_clk_top)){
		dev_err(&pdev->dev,"ap sys top clk failed\n");
		rtn = PTR_ERR(i2s->ap_sys_clk_top);
		goto err_2;
	}

	rtn = i2s_enable_clk(i2s);
	if (rtn) {
		dev_err(dev,"i2s enable clk fail!\n");
		goto err_2;
	}

	i2s->ap_apb_reg = syscon_regmap_lookup_by_phandle(dev->of_node, "mochip,syscon-ap-apb");
	if (IS_ERR(i2s->ap_apb_reg)) {
		dev_err(dev, "fail to map ap_apb_reg !\n");
		rtn = PTR_ERR(i2s->ap_apb_reg);
		goto err_2;
	}

	rtn = i2s_dev_attach(i2s);
	if (rtn) {
		dev_err(dev, "failed to i2s_dev_init\n");
		goto err_3;
	}


	i2s_soc_init(i2s);

	for (i=0;i<MAX_CHN;i++) {
		INIT_LIST_HEAD(&i2s->chn_buf_list[i].idle_buf);
		INIT_LIST_HEAD(&i2s->chn_buf_list[i].unmap_buf);
		spin_lock_init(&i2s->chn_buf_list[i].q_spin_lock);
		spin_lock_init(&i2s->chn_buf_list[i].unmap_spin_lock);
	}
	INIT_LIST_HEAD(&i2s->mix_buf_list.idle_buf);
	INIT_LIST_HEAD(&i2s->mix_buf_list.unmap_buf);
	spin_lock_init(&i2s->mix_buf_list.q_spin_lock);
	spin_lock_init(&i2s->mix_buf_list.unmap_spin_lock);

	init_completion(&i2s->rtx_done);
	init_completion(&i2s->unmap_proc);
	spin_lock_init(&i2s->rxf_spinlock);
	spin_lock_init(&i2s->time_stamp_spinlock);
	init_waitqueue_head(&i2s->rtx_queue);

	dev_dbg(dev, "i2s soc init completed\n");

//	i2s->pcm_dma =  devm_kzalloc(dev,sizeof(struct mc_pcm_dma),GFP_KERNEL);

	i2s->pcm_dma = mc_dma64_prep(dev);

	if (!i2s->pcm_dma) {
		dev_err(dev,"kzalloc dma struct failed\n");
		rtn = -ENOMEM;
		goto err_3;
	}

	rtn = i2s_alloc_mem(i2s);
	if (rtn) {
		dev_err(dev,"i2s alloc buffer failed\n");
		goto err_5;
	}

	rtn = i2s_create_thread((void *)i2s);
	if (unlikely(rtn != 0)) {
		dev_err(dev,"fail to create vppu_thread !\n");
		i2s_stop_thread((void *)i2s);
		rtn = -ENOMEM;
		goto err_5;
	}

	dev_dbg(dev, "probe completed\n");

#ifdef CONFIG_DEBUG_FS
	/* create debugfs for I2S driver test */
	i2s->i2s_debugfs_dir= debugfs_create_dir(pdev->name, 0);
   	if (!i2s->i2s_debugfs_dir) {
       	 pr_info(KERN_ALERT "debugfs_sound_err: failed to create /sys/kernel/debug/i2s-%d\n",i2s->id);
	}
	debugfs_create_x32("pr_level", 0777, i2s->i2s_debugfs_dir, &i2s_dbgfs_log);
	debugfs_create_file("ctrl", 0777, i2s->i2s_debugfs_dir, NULL, &i2s_dbg_operations);


	if(!hdmi_base) {
		hdmi_base = (u32)devm_ioremap_nocache(dev, 0x34200000, 0x6000);
		dev_info(dev,"hdmi addr-%x\n",hdmi_base);
	}
#endif

	return 0;
err_5:
	i2s_free_dma_mem(i2s);
	kfree(i2s->pcm_dma);
err_3:
	i2s_dev_detach(i2s);
err_2:
	mutex_destroy(&i2s->i2s_mutex);
err_1:
	kfree(i2s);
err_dev_deinit:
	i2s_dev_deinit();

	return rtn;

}

static int molchip_i2s_remove(struct platform_device *pdev)
{
	struct device *dev;
	struct molchip_i2s *i2s = platform_get_drvdata(pdev);

	dev = i2s->dev;

	dev_dbg(dev,"%s\n",__func__);
	i2s_dev_deinit();
	i2s_dev_detach(i2s);
	i2s_free_dma_mem(i2s);
	mutex_destroy(&i2s->i2s_mutex);
	molchip_i2s_free(i2s);

	return 0;
}

static const struct of_device_id molchip_i2s_dt_ids[] = {
	{ .compatible = "molchip,i2s0" },
	{ .compatible = "molchip,i2s1" },
	{ .compatible = "molchip,i2s2" },
	{ .compatible = "molchip,i2s3" },
	{ /* sentinel */ }
};

MODULE_DEVICE_TABLE(of, molchip_i2s_dt_ids);

static struct platform_driver molchip_i2s_driver = {
	.probe  = molchip_i2s_probe,
	.remove = molchip_i2s_remove,
	.driver = {
		.name = "molchip-i2s",
		.of_match_table = molchip_i2s_dt_ids,
	},
};

static int mc_i2s_init(void)
{
	i2s_dev_init();

	return platform_driver_register(&molchip_i2s_driver);
}
static void mc_i2s_exit(void)
{
	i2s_dev_deinit();

	return platform_driver_unregister(&molchip_i2s_driver);
}

module_init(mc_i2s_init);
module_exit(mc_i2s_exit);


MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Molchip i2s driver");
MODULE_ALIAS("molchip i2s module");

