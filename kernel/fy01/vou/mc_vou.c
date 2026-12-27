#include "vou_osal.h"
#include "vou_proc.h"
#include "vou_interface.h"
#include "vou_register_list.h"
#include "vou_register_define.h"
#include "vou_register_define.h"
#include "example.h"
#include "mc_vou.h"
#include "vou_mpp.h"

/* Molchip's names; userspace scripts pass them to insmod */
int vo_restore = 1;
module_param_named(restore, vo_restore, int, 0644);
MODULE_PARM_DESC(restore, "restart a device after an error, 0: stop it");

int vo_buf_len = 1;
module_param_named(u32BufLenB, vo_buf_len, int, 0644);
MODULE_PARM_DESC(u32BufLenB, "canvases of a layer that is composed in memory");

int vo_map_alpha0;
module_param_named(s32MapAlpha0, vo_map_alpha0, int, 0644);
MODULE_PARM_DESC(s32MapAlpha0, "ARGB1555: the alpha bit 0 is opaque, not 1");

int vo_depth_max = 8;
module_param_named(u32DepthMax, vo_depth_max, int, 0644);
MODULE_PARM_DESC(u32DepthMax, "upper limit for the depth of a layer");

static int vo_spy;
module_param_named(spy, vo_spy, int, 0644);
MODULE_PARM_DESC(spy, "accepted for compatibility, does nothing");

union _VOU_CHN_INT_STS_tag shadowdone = {
	.mBits.reg_update_done = 1
};

static void vou_tasklet_trigger(struct mc_vou_t *mc_vou, uint8_t devId, uint32_t irqBits)
{
	unsigned long irq_flags;

	spin_lock_irqsave(&mc_vou->tasklet_info.lock[devId], irq_flags);
	mc_vou->tasklet_info.irqBits[devId] |= irqBits;
	spin_unlock_irqrestore(&mc_vou->tasklet_info.lock[devId], irq_flags);

	tasklet_hi_schedule(&mc_vou->tasklet_info.tasklet[devId]);
}

static void vou_tasklet_func(struct mc_vou_t *mc_vou, uint8_t devId)
{
	uint32_t irqBits;
	unsigned long irq_flags;

	spin_lock_irqsave(&mc_vou->tasklet_info.lock[devId], irq_flags);
	irqBits = mc_vou->tasklet_info.irqBits[devId];
	mc_vou->tasklet_info.irqBits[devId] = 0;
	spin_unlock_irqrestore(&mc_vou->tasklet_info.lock[devId], irq_flags);

	if ( irqBits & shadowdone.dwValue)
		irq_shadow_done_handler(&mc_vou->context, devId);

	if ( irqBits & (~shadowdone.dwValue) )
		irq_err_handler(&mc_vou->context, devId, irqBits);
}

static void vou_dhd_tasklet_func(unsigned long data)
{
	struct mc_vou_t *mc_vou = (struct mc_vou_t *)data;
	vou_tasklet_func(mc_vou, VOU_DEV_IDX_DHD);
}

static void vou_dsd_tasklet_func(unsigned long data)
{
	struct mc_vou_t *mc_vou = (struct mc_vou_t *)data;
	vou_tasklet_func(mc_vou, VOU_DEV_IDX_DSD);
}

static int vou_init_tasklet(struct mc_vou_t *mc_vou)
{
	int i;
	for(i=0;i<VOU_DEV_IDX_NUM;i++){
		spin_lock_init(&mc_vou->tasklet_info.lock[i]);
		if ( i == VOU_DEV_IDX_DHD )
			tasklet_init(&mc_vou->tasklet_info.tasklet[i], vou_dhd_tasklet_func, (unsigned long)(mc_vou));
		else
			tasklet_init(&mc_vou->tasklet_info.tasklet[i], vou_dsd_tasklet_func, (unsigned long)(mc_vou));
	}
	return 0;
}

static int vou_deinit_tasklet(struct mc_vou_t *mc_vou)
{
	int i;
	for(i=0;i<VOU_DEV_IDX_NUM;i++){
		tasklet_kill(&mc_vou->tasklet_info.tasklet[i]);
	}
	return 0;
}


static irqreturn_t vou_irq_handler(int irq, void *priv)
{
	vou_dev_idx_e devId;
	union _VOU_CHN_INT_STS_tag sts = {};
	struct mc_vou_t *mc_vou = priv;

	uint32_t chn_base[VOU_DEV_IDX_NUM] = {
		DHD_CHN_BASE,
		DSD_CHN_BASE
	};

	if ( mc_vou->context.regbase.irq_dhd == irq ) {
		devId = VOU_DEV_IDX_DHD;
	}
	else if ( mc_vou->context.regbase.irq_dsd == irq ) {
		devId = VOU_DEV_IDX_DSD;
	}
	else {
		return IRQ_NONE;
	}

	sts.dwValue = vou_read_register(&mc_vou->context.regbase, chn_base[devId], CHN_INT_STS_OFFSET);
	if ( sts.dwValue ) {
		if ( sts.dwValue & (~shadowdone.dwValue) ) {
			vou_write_register(&mc_vou->context.regbase, chn_base[devId], CHN_INT_MASK_OFFSET, shadowdone.dwValue); // stop sending err irqs
		}
		vou_write_register(&mc_vou->context.regbase, chn_base[devId], CHN_INT_CLR_OFFSET, sts.dwValue);

		vou_tasklet_trigger(mc_vou, devId, sts.dwValue);
		return IRQ_HANDLED;
	}
	else {
		return IRQ_NONE;
	}
}
struct platform_device *g_pdev;
//int vou_dbgfs_para = 0;
static ssize_t debugfs_vou_write(struct file *file, const char __user *buf, size_t size, loff_t *ppos)
{
	char cmd[10];
	memset(cmd, 0, sizeof(cmd));
	if(size > sizeof(cmd)){
		printe("debugfs_vou_write, echo para too large\n");
		return -EINVAL;
	}
	if (copy_from_user(cmd, buf, size))
		return -EFAULT;
	if (cmd[0] != 'r' && cmd[0] != 't' && cmd[0] != '4')
		return -EINVAL;
	if (!vo_test_begin())
		return -EBUSY;
	if (cmd[0] == 'r') {
		printx("starting vou test example\n");
		example(g_pdev);
	}
	else if (cmd[0] == 't') {
		printx("starting vou test pattern: 1080p color block\n");
		testp(g_pdev);
	}
	else if (cmd[0] == '4') {
		printx("starting vou test pattern: 4k color block\n");
		testp4k(g_pdev);
	}
	vo_test_end();
	return size;
}

static const struct file_operations vou_dbg_operations = {
	.owner = THIS_MODULE,
	.write = debugfs_vou_write,
};

static void mc_vou_quiesce(struct mc_vou_t *mc_vou)
{
	if (mc_vou->context.regbase.irq_dhd > 0)
		devm_free_irq(mc_vou->dev, mc_vou->context.regbase.irq_dhd, mc_vou);
	if (mc_vou->context.regbase.irq_dsd > 0)
		devm_free_irq(mc_vou->dev, mc_vou->context.regbase.irq_dsd, mc_vou);
	vou_deinit_tasklet(mc_vou);
	vou_one_time_destroy(&mc_vou->context);
	mutex_destroy(&mc_vou->mutex);
}

static int mc_vou_probe(struct platform_device *pdev)
{
	int ret = 0;
	struct device *dev = &pdev->dev;
	struct resource *res;
	struct mc_vou_t *mc_vou;
	g_pdev = pdev;

	mc_vou = devm_kzalloc(dev, sizeof(*mc_vou), GFP_KERNEL);
	if (!mc_vou) {
		dev_err(dev, "mem alloc failed\n");
		return -ENOMEM;
	}
	ZERO_FILL_POINTER(mc_vou);

	mc_vou->ref_cnt = 0;

	mc_vou->dev = &pdev->dev;

	mc_vou->context.regbase.topapb = devm_ioremap(dev, REG_TOP_APB_REG_BASE, 0x100);
	dev_info(dev, "reg topapb %p\n", mc_vou->context.regbase.topapb);

	mc_vou->context.regbase.topclk = devm_ioremap(dev, REG_TOP_CLK_CFG_BASE, 0x100);
	dev_info(dev, "reg topclk %p\n", mc_vou->context.regbase.topclk);

	mc_vou->context.regbase.analog = devm_ioremap(dev, REG_ANALOG_BASE, 0x100);
	dev_info(dev, "reg analog %p\n", mc_vou->context.regbase.analog);

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	mc_vou->context.regbase.base = devm_ioremap_resource(dev, res);
	if (IS_ERR((__force void *)mc_vou->context.regbase.base))
		return PTR_ERR((__force void *)mc_vou->context.regbase.base);
	dev_info(dev, "reg base %p\n", mc_vou->context.regbase.base);

	mc_vou->context.regbase.vioapb = devm_ioremap(dev, REG_VIO_APB_REG_BASE, 0x100);
	dev_info(dev, "reg clk %p\n", mc_vou->context.regbase.vioapb);

	if (!mc_vou->context.regbase.topapb || !mc_vou->context.regbase.topclk ||
			!mc_vou->context.regbase.analog || !mc_vou->context.regbase.vioapb)
		return -ENOMEM;

	res = platform_get_resource(pdev, IORESOURCE_MEM, 1);
	mc_vou->context.regbase.cvbs = devm_ioremap_resource(dev, res);
	if (IS_ERR((__force void *)mc_vou->context.regbase.cvbs))
		return PTR_ERR((__force void *)mc_vou->context.regbase.cvbs);
	dev_info(dev, "reg cvbs %p\n", mc_vou->context.regbase.cvbs);

	mc_vou->context.regbase.hdmi = devm_ioremap(dev, REG_HDMI_BASE, 0x10000);
	dev_info(dev, "reg hdmi %p\n", mc_vou->context.regbase.hdmi);

	mc_vou->context.regbase.qos = devm_ioremap(dev, REG_VOU_QOS_BASE, 0x100);
	dev_info(dev, "reg qos %p\n", mc_vou->context.regbase.qos);
	if (!mc_vou->context.regbase.hdmi || !mc_vou->context.regbase.qos)
		return -ENOMEM;

	// everything that the interrupt handler uses, before the interrupts
	mutex_init(&mc_vou->mutex);
	vou_one_time_prepare(&mc_vou->context);
	vou_init_tasklet(mc_vou);
	platform_set_drvdata(pdev, mc_vou);

	ret = platform_get_irq(pdev, 0);
	if (ret < 0)
		goto exit;
	mc_vou->context.regbase.irq_dhd = ret;
	ret = devm_request_irq(dev, mc_vou->context.regbase.irq_dhd, vou_irq_handler, 0,
			pdev->name, mc_vou);
	if (ret) {
		mc_vou->context.regbase.irq_dhd = 0;
		dev_err(dev, "failed to request irq_dhd\n");
		printe(KERN_ERR "failed to request irq_dhd\n");
		goto exit;
	}

	ret = platform_get_irq(pdev, 1);
	if (ret < 0)
		goto exit;
	mc_vou->context.regbase.irq_dsd = ret;
	ret = devm_request_irq(dev, mc_vou->context.regbase.irq_dsd, vou_irq_handler, 0,
			pdev->name, mc_vou);
	if (ret) {
		mc_vou->context.regbase.irq_dsd = 0;
		dev_err(dev, "failed to request irq_dsd\n");
		printe(KERN_ERR "failed to request irq_dsd\n");
		goto exit;
	}

	ret = vo_mpp_init(pdev);
	if (ret)
		goto exit;

	/* create debugfs for LLD driver test */
	mc_vou->debugfs_dir= debugfs_create_dir("vou", 0);
	if (!mc_vou->debugfs_dir) {
		printe(KERN_ALERT "debugfs: failed to create /sys/kernel/debug/vou\n");
	}
//	debugfs_create_x32("para", 0777, mc_vou->debugfs_dir, &vou_dbgfs_para);
	debugfs_create_file("ctrl", S_IFREG | S_IRUGO, mc_vou->debugfs_dir, NULL, &vou_dbg_operations);

	printk(KERN_INFO "load vou.ko OK!\n");
//	dev_info(dev, "probe done\n");

//	example(g_pdev);
//	printe("echo r > /sys/kernel/debug/vou/ctrl\n");
	return 0;

exit:
	mc_vou_quiesce(mc_vou);
	return ret;
}

static void mc_vou_remove(struct platform_device *pdev)
{
	struct mc_vou_t *mc_vou = platform_get_drvdata(pdev);

	printe(KERN_INFO "mc_vou_remove\n");

	debugfs_remove(mc_vou->debugfs_dir);
	vo_mpp_exit();
	mc_vou_quiesce(mc_vou);
	printk(KERN_INFO "unload vou.ko OK!\n");
}

static const struct of_device_id mc_vou_match[] = {
    {
		.compatible = "molchip,mc-vou",
	},
	{},
};

MODULE_DEVICE_TABLE(of, mc_vou_match);

static struct platform_driver mc_vou_driver = {
	.probe = mc_vou_probe,
	.remove = mc_vou_remove,
	.driver = {
		.name = "mc_vou",
		.of_match_table = mc_vou_match,
	},
};

static int mc_vou_init(void)
{
	return platform_driver_register(&mc_vou_driver);
}

static void mc_vou_exit(void)
{
	platform_driver_unregister(&mc_vou_driver);
}

module_init(mc_vou_init);
module_exit(mc_vou_exit);
//module_platform_driver(mc_vou_driver);
//MODULE_LICENSE("Dual BSD/GPL");
MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("fy01-vou driver");
MODULE_ALIAS("vou module");



