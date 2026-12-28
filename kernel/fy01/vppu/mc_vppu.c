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
#include "vppu_mpp.h"

#define VPPU_MAX_BUF_KB		(64 << 10)

static unsigned int wkbuf = 1080;
module_param(wkbuf, uint, 0444);
MODULE_PARM_DESC(wkbuf, "KB of media memory for graphics between two steps");
static unsigned int vgsbuf = 1080;
module_param(vgsbuf, uint, 0444);
MODULE_PARM_DESC(vgsbuf, "KB of media memory for video between two steps");
static unsigned int bypas;
module_param(bypas, uint, 0444);
MODULE_PARM_DESC(bypas, "1: compressed frames go to the display as they are, if it can scale them");

/* ---- /proc/umap/vppu ---- */

static void show_op(struct seq_file *m, const struct vppu_job_info *info)
{
	int i;

	seq_printf(m, "%13x%9u%8u", info->id, info->vdma_cnt, info->vppu_cnt);
	for (i = 0; i < ARRAY_SIZE(info->op); i++)
		seq_printf(m, "    %04ux%04u->%04ux%04u", info->op[i].src_w, info->op[i].src_h,
			   info->op[i].dst_w, info->op[i].dst_h);
	seq_printf(m, "%11lld%9lld%7d\n", info->time, info->hw_time, info->type);
}

static int vppu_proc_show(struct seq_file *m, void *v)
{
	static const char job_titles[] =
		"   JobHdl(HEX)   VdmaN   VppuN   VppuJobOperation(1st)   VppuJobOperation(2nd)   TimeCost   HwCost   Type\n";
	struct vppu_job_state_cnt cnt;
	struct vppu_job_info *info, slowest;
	struct vppu_job_load load;
	u32 phys, size;
	int i;

	info = kcalloc(JOB_INFO_CNT, sizeof(*info), GFP_KERNEL);
	if (!info)
		return -ENOMEM;
	vppu_get_job_info(info, &slowest, &cnt);
	vppu_job_get_load(&load);

	seq_puts(m, "[VPPU] Version:[openfullhan]\n");
	seq_puts(m, "-----VPPU MODULE PARAM-------------------------------------------------------------------\n");
	seq_puts(m, "   MaxJobNum   MaxProcNum   MaxCmdNum   ProcVppu   ProcG2d   ProcVdma   CrtJobNum\n");
	seq_printf(m, "%12u%13u%12u%11u%10u%11u%12u\n\n", JOB_NUM, PROC_NUM, 2,
		   load.vppu, load.g2d, load.vdma, load.jobs);

	seq_puts(m, "-----VPPU WORK BUFFER INFO---------------------------------------------------------------\n");
	seq_puts(m, "   Type      PhyAddr      Size(KB)\n");
	for (i = 0; i < BUF_CNT; i++) {
		vppu_buf_info(i, &phys, &size);
		seq_printf(m, "   %s%13x%13u\n", i == BUF_TDE ? " TDE" : " VGS", phys, size >> 10);
	}

	seq_puts(m, "\n-----VPPU RECENT JOB INFO----------------------------------------------------------------\n");
	seq_printf(m, "   SeqNo%s", job_titles);
	for (i = 0; i < JOB_INFO_CNT; i++) {
		seq_printf(m, "%8u", i);
		show_op(m, &info[i]);
	}
	seq_puts(m, "\n-----VPPU MAX WASTETIME JOB INFO---------------------------------------------------------\n");
	seq_puts(m, job_titles);
	show_op(m, &slowest);

	seq_puts(m, "\n-----VPPU JOB STATE----------------------------------------------------------------------\n");
	seq_puts(m, "   Success   Fail   Cancel   AllJobNum\n");
	seq_printf(m, "%10u%7u%9u%12u\n\n", cnt.success, cnt.fail, cnt.cancel,
		   cnt.success + cnt.fail + cnt.cancel);
	vgs_show(m);
	kfree(info);
	return 0;
}

/* "name=number" somewhere in the text */
static bool get_number(const char *text, const char *name, int *val)
{
	const char *p = strstr(text, name);
	char number[8] = {};

	if (!p)
		return false;
	p += strlen(name);
	strscpy(number, p);
	if (!number[0])
		return false;
	number[1 + strspn(number + 1, "0123456789")] = 0;
	return !kstrtoint(number, 10, val);
}

/*
 * Values for tests: the background and the alpha of the tde's compression
 * (glbAlp= bgR= bgG= bgB=, taken once a colour is given), the brightness of
 * the vgs (setBrt=) and the alpha threshold of ARGB1555 (setAlpThr=).
 */
static ssize_t vppu_proc_write(struct file *file, const char __user *buf, size_t count,
			       loff_t *ppos)
{
	static const char * const bg_names[] = { "bgR=", "bgG=", "bgB=" };
	static int alpha, bg[3];
	static DEFINE_MUTEX(lock);
	bool any = false;
	char text[65];
	int i, val;

	count = min(count, sizeof(text) - 1);
	if (!count || copy_from_user(text, buf, count))
		return -EFAULT;
	text[count] = 0;

	mutex_lock(&lock);
	get_number(text, "glbAlp=", &alpha);
	for (i = 0; i < ARRAY_SIZE(bg); i++)
		any |= get_number(text, bg_names[i], &bg[i]);
	if (any) {
		vppu_glb_alpha = alpha;
		for (i = 0; i < ARRAY_SIZE(bg); i++)
			vppu_fbc_background[i] = bg[i];
	}
	if (get_number(text, "setBrt=", &val))
		vppu_brightness = val;
	if (get_number(text, "setAlpThr=", &val))
		vppu_alpha_threshold = val;
	mutex_unlock(&lock);
	return count;
}

/* ---- /dev/vppu, for libmpi ---- */

static int mcvppu_open(struct inode *node, struct file *file)
{
	return 0;
}

static int mcvppu_release(struct inode *node, struct file *file)
{
	vppu_job_cancel_owner(file);
	return 0;
}

static long mcvppu_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *uarg = (void __user *)arg;
	long ret;

	ret = tde_ioctl(file, cmd, uarg);
	if (ret == -ENOIOCTLCMD)
		ret = vgs_task_ioctl(file, cmd, uarg);
	if (ret == -ENOIOCTLCMD)
		ret = vgs_ioctl(file, cmd, uarg);
	if (ret == -ENOIOCTLCMD) {
		vppu_err("ioctl 0x%x is not known\n", cmd);
		ret = 0;
	}
	return ret;
}

static const struct file_operations mcvppu_fops = {
	.owner = THIS_MODULE,
	.open = mcvppu_open,
	.release = mcvppu_release,
	.unlocked_ioctl = mcvppu_ioctl,
};

static struct fymedia_device mcvppu_device = {
	.minor = FY_ID_VGS,
	.devfs_name = "vppu",
	.owner = THIS_MODULE,
	.fops = &mcvppu_fops,
};

/* ---- the MPP modules ---- */

static u32 mcvppu_ver(void)
{
	return FY_VERSION_MAGIC;
}

static int mcvppu_mod_init(void *data)
{
	return 0;
}

static void mcvppu_mod_exit(void)
{
}

static struct umap_module mcvppu_modules[] = {
	{
		.name = "vppulld",
		.id = FY_ID_VPPU,
	}, {
		.name = "tde",
		.id = FY_ID_TDE,
		.export_funcs = (void *)&tde_funcs,
	}, {
		.name = "vgs",
		.id = FY_ID_VGS,
		.export_funcs = (void *)&vgs_funcs,
	},
};

static void mcvppu_unregister(int cnt)
{
	while (cnt--)
		CMPI_UnRegisterModule(mcvppu_modules[cnt].id);
}

static int mcvppu_register(void)
{
	struct cmpi_proc_item *item;
	int i;

	for (i = 0; i < ARRAY_SIZE(mcvppu_modules); i++) {
		struct umap_module *m = &mcvppu_modules[i];

		m->owner = THIS_MODULE;
		m->init = mcvppu_mod_init;
		m->exit = mcvppu_mod_exit;
		m->ver_checker = mcvppu_ver;
		if (CMPI_RegisterModule(m)) {
			mcvppu_unregister(i);
			return -EBUSY;
		}
	}
	item = CMPI_CreateProc("vppu", vppu_proc_show, NULL);
	if (item)
		item->write = vppu_proc_write;
	if (CMPI_RegisterDevice(&mcvppu_device)) {
		if (item)
			CMPI_RemoveProc("vppu");
		mcvppu_unregister(ARRAY_SIZE(mcvppu_modules));
		return -EBUSY;
	}
	return 0;
}

/* ---- the scaler ---- */

static int mcvppu_get_resources(struct platform_device *pdev)
{
	vppu_context_t *ctx = vppu_get_context();
	struct device *dev = &pdev->dev;
	const struct {
		const char *name;
		struct clk **clk;
	} clks[] = {
		{ "vpu_vppu_clk", &ctx->vpu_vppu_clk },
		{ "vpu_mux_vppu", &ctx->vpu_mux_vppu },
		{ "vpu_apb_vdma", &ctx->vpu_apb_vdma },
		{ "vpu_axi_vdma", &ctx->vpu_axi_vdma },
	};
	uint32_t *bases[] = {
		&ctx->vppu_cfg_base, &ctx->vdma_apb_cfg_base, &ctx->vdma_axi_cfg_base,
	};
	void __iomem *base;
	int i;

	for (i = 0; i < ARRAY_SIZE(clks); i++) {
		*clks[i].clk = devm_clk_get(dev, clks[i].name);
		if (IS_ERR(*clks[i].clk))
			return dev_err_probe(dev, PTR_ERR(*clks[i].clk), "no %s\n", clks[i].name);
	}
	ctx->vpu_apb_reg = syscon_regmap_lookup_by_phandle(dev->of_node, "mochip,syscon-ap-vpu");
	if (IS_ERR(ctx->vpu_apb_reg))
		return dev_err_probe(dev, PTR_ERR(ctx->vpu_apb_reg), "no mochip,syscon-ap-vpu\n");
	for (i = 0; i < ARRAY_SIZE(bases); i++) {
		base = devm_platform_ioremap_resource(pdev, i);
		if (IS_ERR(base))
			return PTR_ERR(base);
		*bases[i] = (__force uint32_t)base;
	}
	return 0;
}

static int mc_vppu_probe(struct platform_device *pdev)
{
	int rtn;

	rtn = mcvppu_get_resources(pdev);
	if (rtn)
		return rtn;
	vppu_hal_init();
	rtn = vppu_buf_init(wkbuf << 10, vgsbuf << 10);
	if (rtn)
		return rtn;
	rtn = vppu_init(pdev);
	if (rtn)
		goto err_buf;
	rtn = vgs_init(bypas == 1);
	if (rtn)
		goto err_jobs;
	rtn = mcvppu_register();
	if (rtn)
		goto err_vgs;
	return 0;

err_vgs:
	vgs_exit();
err_jobs:
	vppu_deinit();
err_buf:
	vppu_buf_exit();
	return rtn;
}

static const struct of_device_id mc_vppu_match[] = {
	{
		.compatible = "molchip,mc-vppu",
	},
	{},
};

MODULE_DEVICE_TABLE(of, mc_vppu_match);

static void mc_vppu_remove(struct platform_device *pdev)
{
	CMPI_UnRegisterDevice(&mcvppu_device);
	CMPI_RemoveProc("vppu");
	mcvppu_unregister(ARRAY_SIZE(mcvppu_modules));
	vgs_exit();
	vppu_deinit();
	vppu_buf_exit();
}

static struct platform_driver mc_vppu_driver = {
	.probe = mc_vppu_probe,
	.remove = mc_vppu_remove,
	.driver = {
		.name = "mc_vppu",
		.of_match_table = mc_vppu_match,
		/* There is one scaler, and its state is global */
		.suppress_bind_attrs = true,
	},
};

static int __init mc_vppu_init(void)
{
	if (wkbuf > VPPU_MAX_BUF_KB || vgsbuf > VPPU_MAX_BUF_KB) {
		pr_err("vppu: a work buffer can have %u KB\n", VPPU_MAX_BUF_KB);
		return -EINVAL;
	}
	return platform_driver_register(&mc_vppu_driver);
}

static void __exit mc_vppu_exit(void)
{
	platform_driver_unregister(&mc_vppu_driver);
}

module_init(mc_vppu_init);
module_exit(mc_vppu_exit);
MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Molchip VPPU driver");
MODULE_ALIAS("vppu module");
