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
#include "jpeg_mpp.h"
#include "media-mem.h"

static unsigned int echnnum = JPEGE_MAX_CHN;
module_param(echnnum, uint, 0444);
MODULE_PARM_DESC(echnnum, "encoder channels, 1 to 32");

/* ---- /dev/jpeg, for libmpi ---- */

u32 jpeg_media_room(u32 phys)
{
	unsigned long offset;
	fyl_mmb_t *mmb = fyl_mmb_getby_phys_2(phys, &offset);

	return mmb && offset < mmb->length ? mmb->length - offset : 0;
}

static int mcjpeg_open(struct inode *node, struct file *file)
{
	file->private_data = NULL;
	return 0;
}

static int mcjpeg_release(struct inode *node, struct file *file)
{
	jpege_release(file);
	return 0;
}

static long mcjpeg_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	long ret = jpegd_ioctl(file, cmd, arg);

	return ret == -ENOIOCTLCMD ? jpege_ioctl(file, cmd, arg) : ret;
}

/*
 * Only media memory. libmpi asks for twice the size of the stream buffer, but
 * no file wraps around in it: what is after the buffer stays unmapped.
 */
static int mcjpeg_mmap(struct file *file, struct vm_area_struct *vma)
{
	unsigned long size = vma->vm_end - vma->vm_start;
	u32 room = 0;

	if (vma->vm_pgoff <= PHYS_PFN(U32_MAX))
		room = jpeg_media_room(PFN_PHYS(vma->vm_pgoff));
	if (!room)
		return -EPERM;

	vma->vm_page_prot = pgprot_noncached(vma->vm_page_prot);
	return remap_pfn_range(vma, vma->vm_start, vma->vm_pgoff,
			       min(size, PAGE_ALIGN(room)), vma->vm_page_prot);
}

static const struct file_operations mcjpeg_fops = {
	.owner = THIS_MODULE,
	.open = mcjpeg_open,
	.release = mcjpeg_release,
	.unlocked_ioctl = mcjpeg_ioctl,
	.poll = jpege_poll,
	.mmap = mcjpeg_mmap,
};

static struct fymedia_device mcjpeg_device = {
	.minor = FY_ID_JPEGE,
	.devfs_name = "jpeg",
	.owner = THIS_MODULE,
	.fops = &mcjpeg_fops,
};

/* ---- the codec ---- */

static int mc_jpeg_probe(struct platform_device *pdev)
{
	int rtn = 0;
	struct mc_jpeg *jpeg;
	struct device *dev = &pdev->dev;
	jpeg_context_t *jpeg_handle = NULL;

	jpeg = devm_kzalloc(dev, sizeof(*jpeg), GFP_KERNEL);
	if (!jpeg)
		return -ENOMEM;
	jpeg->dev = dev;

	jpeg->reg.vdu_jpeg_clk = devm_clk_get(dev, "vdu_jpeg_clk");
	if (IS_ERR(jpeg->reg.vdu_jpeg_clk))
		return dev_err_probe(dev, PTR_ERR(jpeg->reg.vdu_jpeg_clk),
				     "no vdu_jpeg_clk\n");

	jpeg->reg.vdu_ahb_reg = syscon_regmap_lookup_by_phandle(dev->of_node, "mochip,syscon-ap-vdu");
	if (IS_ERR(jpeg->reg.vdu_ahb_reg))
		return dev_err_probe(dev, PTR_ERR(jpeg->reg.vdu_ahb_reg),
				     "no mochip,syscon-ap-vdu\n");

	jpeg->reg.jpeg_cfg_base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(jpeg->reg.jpeg_cfg_base))
		return PTR_ERR(jpeg->reg.jpeg_cfg_base);

	jpeg->reg.jpeg_irq = platform_get_irq(pdev, 0);
	if (jpeg->reg.jpeg_irq < 0)
		return jpeg->reg.jpeg_irq;

	jpeg_handle = JPEG_Create_Handle();
	if (!jpeg_handle)
		return -ENOMEM;
	JPEG_Set_Context(jpeg_handle);
	jpeg_handle->vdu_ahb_reg = jpeg->reg.vdu_ahb_reg;
	jpeg_handle->jpeg_cfg_base = (__force uint32_t)jpeg->reg.jpeg_cfg_base;
	jpeg_handle->vdu_jpeg_clk = jpeg->reg.vdu_jpeg_clk;
	mutex_init(&jpeg_handle->jpeg_mutex);

	/* Clock and reset, before an interrupt can come */
	if (JPEG_Init()) {
		rtn = -EIO;
		goto err_handle;
	}
	rtn = request_irq(jpeg->reg.jpeg_irq, JPEG_Irq_Handler, 0, pdev->name, jpeg);
	if (rtn)
		goto err_clk;
	platform_set_drvdata(pdev, jpeg);

	rtn = jpege_register(echnnum);
	if (rtn)
		goto err_irq;
	if (CMPI_RegisterDevice(&mcjpeg_device)) {
		rtn = -EBUSY;
		goto err_mpp;
	}
	return 0;

err_mpp:
	jpege_unregister();
err_irq:
	free_irq(jpeg->reg.jpeg_irq, jpeg);
err_clk:
	JPEG_Deinit();
err_handle:
	JPEG_Destroy_Handle();
	JPEG_Set_Context(NULL);
	return rtn;
}

static const struct of_device_id mc_jpeg_match[] = {
	{
		.compatible = "molchip,mc-jpeg",
	},
	{},
};

MODULE_DEVICE_TABLE(of, mc_jpeg_match);

static void mc_jpeg_remove(struct platform_device *pdev)
{
	struct mc_jpeg *jpeg = platform_get_drvdata(pdev);

	CMPI_UnRegisterDevice(&mcjpeg_device);
	jpege_unregister();
	jpegd_exit();
	free_irq(jpeg->reg.jpeg_irq, jpeg);
	JPEG_Deinit();
	JPEG_Destroy_Handle();
	JPEG_Set_Context(NULL);
}

static struct platform_driver mc_jpeg_driver = {
	.probe = mc_jpeg_probe,
	.remove = mc_jpeg_remove,
	.driver = {
		.name = "mc_jpeg",
		.of_match_table = mc_jpeg_match,
		/* There is one codec, and its state is global */
		.suppress_bind_attrs = true,
	},
};

static int __init mc_jpeg_init(void)
{
	if (echnnum < 1 || echnnum > JPEGE_MAX_CHN) {
		pr_err("jpeg: echnnum is %u, not 1 to %u\n", echnnum, JPEGE_MAX_CHN);
		return -EINVAL;
	}
	return platform_driver_register(&mc_jpeg_driver);
}

static void __exit mc_jpeg_exit(void)
{
	platform_driver_unregister(&mc_jpeg_driver);
}

module_init(mc_jpeg_init);
module_exit(mc_jpeg_exit);
MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Molchip JPEG driver");
MODULE_ALIAS("jpeg module");
