// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fullhan FH8852V201 media blocks: the device node and its memory
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <linux/bootmem.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/sizes.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <mach/fh_chipid.h>
#include <mach/pmu.h>

#include "fh_media.h"

#define FH_DDR_BASE		0xa0000000
/* The ARC's firmware and U-Boot's boot counter */
#define FH_DDR_ARC		SZ_1M

#define FH_JPEG_BASE		0xe8300000
#define FH_BGM_BASE		0xe8600000
#define FH_CSI_WRAP_BASE	0xf1000000
#define FH_CSI_BASE		0xf1100000
#define FH_DPHY_BASE		0xf1700000
#define FH_VEU_BASE		0xe7000000
#define FH_VEU_LAMBDA_BASE	0xe7046000
#define FH_VEU_SRAM_BASE	0x10000000
#define FH_VEU_CTU_BASE		0xe7047000
#define ISPP_IRQ		FH_SPI(7)
#define FH_VEU_IRQ			FH_SPI(9)
#define FH_ARC_IRQ			FH_SPI(32)

static int fh_media_pool_init(struct fh_media *media)
{
	struct fh_media_pool *pool = &media->pool;
	struct fh_chip_info *chip = fh_get_chip_info();
	phys_addr_t end;

	if (!chip || !chip->ddr_size)
		return -ENODEV;

	pool->base = ALIGN(__pa(high_memory - 1) + 1, SZ_1M);
	end = FH_DDR_BASE + chip->ddr_size * (SZ_1M / 8) - FH_DDR_ARC;
	if (pool->base + SZ_4M > end) {
		dev_err(media->dev, "no memory above the kernel's: lower mem=\n");
		return -ENOMEM;
	}
	pool->size = end - pool->base;

	if (!devm_request_mem_region(media->dev, pool->base, pool->size,
				     "fh_media"))
		return -EBUSY;
	pool->map = devm_kcalloc(media->dev,
				 BITS_TO_LONGS(pool->size >> PAGE_SHIFT),
				 sizeof(long), GFP_KERNEL);
	if (!pool->map)
		return -ENOMEM;
	pool->cpu = devm_memremap(media->dev, pool->base, pool->size,
				  MEMREMAP_WC);

	return PTR_ERR_OR_ZERO(pool->cpu);
}

int fh_media_clocks_on(struct device *dev, struct clk **clks,
		       const char *const *names, unsigned int count)
{
	unsigned int i;
	int ret;

	for (i = 0; i < count; i++) {
		clks[i] = clk_get(NULL, names[i]);
		ret = PTR_ERR_OR_ZERO(clks[i]);
		if (!ret) {
			ret = clk_prepare_enable(clks[i]);
			if (ret)
				clk_put(clks[i]);
		}
		if (ret) {
			dev_err(dev, "no clock %s: %d\n", names[i], ret);
			fh_media_clocks_off(clks, i);
			return ret;
		}
	}

	return 0;
}

void fh_media_clocks_off(struct clk **clks, unsigned int count)
{
	while (count--) {
		clk_disable_unprepare(clks[count]);
		clk_put(clks[count]);
	}
}

static struct fh_media_mem *fh_media_pool_alloc(struct fh_media *media,
						struct fh_media_file *owner,
						size_t size)
{
	struct fh_media_mem *mem;
	unsigned long first, pages;

	if (!size || size > SZ_64M)
		return ERR_PTR(-EINVAL);

	mem = kzalloc(sizeof(*mem), GFP_KERNEL);
	if (!mem)
		return ERR_PTR(-ENOMEM);

	kref_init(&mem->ref);
	mem->media = media;
	mem->owner = owner;
	mem->size = PAGE_ALIGN(size);

	mutex_lock(&media->lock);
	pages = mem->size >> PAGE_SHIFT;
	first = bitmap_find_next_zero_area(media->pool.map,
					   media->pool.size >> PAGE_SHIFT,
					   0, pages, 0);
	if (first + pages > media->pool.size >> PAGE_SHIFT) {
		mutex_unlock(&media->lock);
		kfree(mem);
		return ERR_PTR(-ENOMEM);
	}
	bitmap_set(media->pool.map, first, pages);
	mem->cpu = media->pool.cpu + (first << PAGE_SHIFT);
	mem->dma = media->pool.base + (first << PAGE_SHIFT);
	list_add_tail(&mem->node, &media->bufs);
	mutex_unlock(&media->lock);

	return mem;
}

/* The memory is the file's: it is put when the file is closed */
struct fh_media_mem *fh_media_alloc(struct fh_media_file *file, size_t size)
{
	return fh_media_pool_alloc(file->media, file, size);
}

/* The memory is the driver's, out of reach of mmap() and the blocks' users */
struct fh_media_mem *fh_media_alloc_driver(struct fh_media *media, size_t size)
{
	struct fh_media_mem *mem = fh_media_pool_alloc(media, NULL, size);

	if (!IS_ERR(mem)) {
		mutex_lock(&media->lock);
		list_del_init(&mem->node);
		mutex_unlock(&media->lock);
	}

	return mem;
}

static void fh_media_mem_release(struct kref *ref)
{
	struct fh_media_mem *mem = container_of(ref, struct fh_media_mem, ref);

	struct fh_media_pool *pool = &mem->media->pool;

	list_del(&mem->node);
	bitmap_clear(pool->map, (mem->dma - pool->base) >> PAGE_SHIFT,
		     mem->size >> PAGE_SHIFT);
	kfree(mem);
}

void fh_media_put(struct fh_media_mem *mem)
{
	struct fh_media *media = mem->media;

	mutex_lock(&media->lock);
	kref_put(&mem->ref, fh_media_mem_release);
	mutex_unlock(&media->lock);
}

/* The memory these bytes are in, held until it is put */
struct fh_media_mem *fh_media_get(struct fh_media *media, u32 addr,
				  size_t size)
{
	struct fh_media_mem *mem, *found = NULL;

	mutex_lock(&media->lock);
	list_for_each_entry(mem, &media->bufs, node) {
		if (addr >= mem->dma && size <= mem->size &&
		    addr - mem->dma <= mem->size - size) {
			kref_get(&mem->ref);
			found = mem;
			break;
		}
	}
	mutex_unlock(&media->lock);

	return found;
}

static int fh_media_ioctl_alloc(struct fh_media_file *file, void __user *arg)
{
	struct fh_media_mem *mem;
	struct fh_media_buf buf;

	if (copy_from_user(&buf, arg, sizeof(buf)))
		return -EFAULT;

	mem = fh_media_alloc(file, buf.size);
	if (IS_ERR(mem))
		return PTR_ERR(mem);

	buf.size = mem->size;
	buf.addr = mem->dma;
	if (copy_to_user(arg, &buf, sizeof(buf))) {
		mem->owner = NULL;
		fh_media_put(mem);
		return -EFAULT;
	}

	return 0;
}

static long fh_media_ioctl(struct file *filp, unsigned int cmd,
			   unsigned long data)
{
	struct fh_media_file *file = filp->private_data;
	void __user *arg = (void __user *)data;
	long ret;

	switch (cmd) {
	case FH_MEDIA_ALLOC:
		return fh_media_ioctl_alloc(file, arg);
	}

	ret = fh_isp_ioctl(file, cmd, arg);
	if (ret == -ENOTTY)
		ret = fh_vpu_ioctl(file, cmd, arg);
	if (ret == -ENOTTY)
		ret = fh_bgm_ioctl(file, cmd, arg);
	if (ret == -ENOTTY) {
		mutex_lock(&file->lock);
		ret = fh_jpeg_ioctl(file, cmd, arg);
		if (ret == -ENOTTY)
			ret = fh_enc_ioctl(file, cmd, arg);
		mutex_unlock(&file->lock);
	}

	return ret;
}

static void fh_media_vm_open(struct vm_area_struct *vma)
{
	struct fh_media_mem *mem = vma->vm_private_data;

	kref_get(&mem->ref);
}

static void fh_media_vm_close(struct vm_area_struct *vma)
{
	fh_media_put(vma->vm_private_data);
}

static const struct vm_operations_struct fh_media_vm_ops = {
	.open = fh_media_vm_open,
	.close = fh_media_vm_close,
};

static int fh_media_mmap(struct file *filp, struct vm_area_struct *vma)
{
	struct fh_media_file *file = filp->private_data;
	size_t size = vma->vm_end - vma->vm_start;
	struct fh_media_mem *mem;
	int ret;

	if (vma->vm_pgoff > PHYS_PFN(U32_MAX))
		return -EINVAL;

	if (vma->vm_pgoff == PHYS_PFN(FH_ISP_REGS)) {
		if (size > FH_ISP_REGS_SIZE)
			return -EINVAL;
		vma->vm_page_prot = pgprot_noncached(vma->vm_page_prot);
		return io_remap_pfn_range(vma, vma->vm_start, vma->vm_pgoff,
					  size, vma->vm_page_prot);
	}

	mem = fh_media_get(file->media, PFN_PHYS(vma->vm_pgoff), size);
	if (!mem)
		return -EINVAL;

	vma->vm_page_prot = pgprot_writecombine(vma->vm_page_prot);
	ret = remap_pfn_range(vma, vma->vm_start, vma->vm_pgoff, size,
			      vma->vm_page_prot);
	if (ret) {
		fh_media_put(mem);
		return ret;
	}
	vma->vm_private_data = mem;
	vma->vm_ops = &fh_media_vm_ops;

	return 0;
}

static int fh_media_open(struct inode *inode, struct file *filp)
{
	struct fh_media *media = container_of(filp->private_data,
					      struct fh_media, misc);
	struct fh_media_file *file;

	file = kzalloc(sizeof(*file), GFP_KERNEL);
	if (!file)
		return -ENOMEM;

	file->media = media;
	mutex_init(&file->lock);
	filp->private_data = file;

	return 0;
}

static int fh_media_release(struct inode *inode, struct file *filp)
{
	struct fh_media_file *file = filp->private_data;
	struct fh_media *media = file->media;
	struct fh_media_mem *mem, *next;

	/* The image processor stops before the memory it writes goes */
	fh_isp_release(file);
	fh_bgm_release(file);
	fh_vpu_release(file);
	fh_jpeg_release(file);
	fh_enc_release(file);

	mutex_lock(&media->lock);
	list_for_each_entry_safe(mem, next, &media->bufs, node) {
		if (mem->owner == file) {
			mem->owner = NULL;
			kref_put(&mem->ref, fh_media_mem_release);
		}
	}
	mutex_unlock(&media->lock);
	kfree(file);

	return 0;
}

static const struct file_operations fh_media_fops = {
	.owner = THIS_MODULE,
	.open = fh_media_open,
	.release = fh_media_release,
	.unlocked_ioctl = fh_media_ioctl,
	.mmap = fh_media_mmap,
};

static int fh_media_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct fh_media *media;
	int ret;

	media = devm_kzalloc(dev, sizeof(*media), GFP_KERNEL);
	if (!media)
		return -ENOMEM;

	media->dev = dev;
	mutex_init(&media->lock);
	INIT_LIST_HEAD(&media->bufs);
	platform_set_drvdata(pdev, media);

	ret = fh_media_pool_init(media);
	if (ret)
		return ret;

	ret = fh_jpeg_probe(media, pdev);
	if (ret)
		return ret;

	ret = fh_vpu_probe(media);
	if (ret)
		goto remove_jpeg;

	ret = fh_bgm_probe(media, pdev);
	if (ret)
		goto remove_jpeg;

	ret = fh_isp_probe(media, pdev);
	if (ret)
		goto remove_bgm;

	ret = fh_arc_probe(media, pdev);
	if (ret)
		goto remove_isp;

	ret = fh_enc_probe(media, pdev);
	if (ret)
		goto remove_isp;

	ret = fh_audio_probe(media, pdev);
	if (ret)
		goto remove_enc;

	ret = fh_proc_probe(media);
	if (ret)
		goto remove_audio;

	media->misc.minor = MISC_DYNAMIC_MINOR;
	media->misc.name = "fh_media";
	media->misc.fops = &fh_media_fops;
	media->misc.parent = dev;
	ret = misc_register(&media->misc);
	if (ret)
		goto remove_proc;

	dev_info(dev, "%zu MiB at %pa\n", media->pool.size / SZ_1M,
		 &media->pool.base);

	return 0;

remove_proc:
	fh_proc_remove(media);
remove_audio:
	fh_audio_remove(media);
remove_enc:
	fh_enc_remove(media);
remove_isp:
	fh_isp_remove(media);
remove_bgm:
	fh_bgm_remove(media);
remove_jpeg:
	fh_jpeg_remove(media);
	return ret;
}

static int fh_media_remove(struct platform_device *pdev)
{
	struct fh_media *media = platform_get_drvdata(pdev);

	misc_deregister(&media->misc);
	fh_proc_remove(media);
	fh_audio_remove(media);
	fh_arc_stop(media->arc);
	fh_enc_remove(media);
	fh_isp_remove(media);
	fh_bgm_remove(media);
	fh_jpeg_remove(media);

	return 0;
}

static struct platform_driver fh_media_driver = {
	.probe = fh_media_probe,
	.remove = fh_media_remove,
	.driver = {
		.name = "fh_media",
		/* Open files point at the device */
		.suppress_bind_attrs = true,
	},
};

static const struct resource fh_media_resources[] = {
	DEFINE_RES_MEM_NAMED(FH_ISP_REGS, FH_ISP_REGS_SIZE, "isp"),
	DEFINE_RES_MEM_NAMED(FH_CSI_WRAP_BASE, 0x40, "csi-wrap"),
	DEFINE_RES_MEM_NAMED(FH_CSI_BASE, 0x200, "csi"),
	DEFINE_RES_MEM_NAMED(FH_DPHY_BASE, 0x200, "dphy"),
	DEFINE_RES_IRQ_NAMED(ISPP_IRQ, "isp"),
	DEFINE_RES_MEM_NAMED(FH_BGM_BASE, 0x6800, "bgm"),
	DEFINE_RES_IRQ_NAMED(BGM_IRQ, "bgm"),
	DEFINE_RES_MEM_NAMED(FH_JPEG_BASE, 0x600, "jpeg"),
	DEFINE_RES_IRQ_NAMED(JPEG_IRQ, "jpeg"),
	DEFINE_RES_MEM_NAMED(FH_VEU_BASE, 0x100, "veu"),
	DEFINE_RES_MEM_NAMED(FH_VEU_LAMBDA_BASE, 0x100, "veu-lambda"),
	DEFINE_RES_MEM_NAMED(FH_VEU_CTU_BASE, 0x1000, "veu-ctu"),
	DEFINE_RES_MEM_NAMED(FH_VEU_SRAM_BASE, 0x4000, "veu-tables"),
	DEFINE_RES_IRQ_NAMED(FH_VEU_IRQ, "veu"),
	DEFINE_RES_IRQ_NAMED(FH_ARC_IRQ, "arc"),
};

static struct platform_device *fh_media_pdev;

static int __init fh_media_init(void)
{
	int ret = platform_driver_register(&fh_media_driver);

	if (ret)
		return ret;

	fh_media_pdev = platform_device_register_simple("fh_media", -1,
							fh_media_resources,
							ARRAY_SIZE(fh_media_resources));
	if (IS_ERR(fh_media_pdev)) {
		platform_driver_unregister(&fh_media_driver);
		return PTR_ERR(fh_media_pdev);
	}

	return 0;
}
module_init(fh_media_init);

static void __exit fh_media_exit(void)
{
	platform_device_unregister(fh_media_pdev);
	platform_driver_unregister(&fh_media_driver);
}
module_exit(fh_media_exit);

MODULE_DESCRIPTION("Fullhan FH8852V201 media blocks");
MODULE_LICENSE("GPL");
