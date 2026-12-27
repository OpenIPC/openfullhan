// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fullhan FH8626V100 media blocks: the device node and its memory
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include "fh_media.h"

#define FH_MEDIA_ALIGN		1024

/* The memory is the file's: it is put when the file is closed */
struct fh_media_mem *fh_media_alloc(struct fh_media_file *file, size_t size)
{
	struct fh_media *media = file->media;
	struct fh_media_mem *mem;

	if (!size || size > SZ_64M)
		return ERR_PTR(-EINVAL);

	mem = kzalloc(sizeof(*mem), GFP_KERNEL);
	if (!mem)
		return ERR_PTR(-ENOMEM);

	kref_init(&mem->ref);
	mem->media = media;
	mem->owner = file;
	mem->size = PAGE_ALIGN(size);
	mem->cpu = dma_alloc_wc(media->dev, mem->size, &mem->dma, GFP_KERNEL);
	if (!mem->cpu) {
		kfree(mem);
		return ERR_PTR(-ENOMEM);
	}

	mutex_lock(&media->lock);
	list_add_tail(&mem->node, &media->bufs);
	mutex_unlock(&media->lock);

	return mem;
}

static void fh_media_mem_release(struct kref *ref)
{
	struct fh_media_mem *mem = container_of(ref, struct fh_media_mem, ref);

	list_del(&mem->node);
	dma_free_wc(mem->media->dev, mem->size, mem->cpu, mem->dma);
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
		ret = fh_enc_ioctl(file, cmd, arg);
		if (ret == -ENOTTY)
			ret = fh_jpeg_ioctl(file, cmd, arg);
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
	fh_enc_release(file);
	fh_jpeg_release(file);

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

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;

	ret = of_reserved_mem_device_init(dev);
	if (ret && ret != -ENODEV)
		return dev_err_probe(dev, ret, "no memory region\n");

	ret = fh_enc_probe(media, pdev);
	if (ret)
		goto release_mem;

	ret = fh_jpeg_probe(media, pdev);
	if (ret)
		goto remove_enc;

	ret = fh_vpu_probe(media);
	if (ret)
		goto remove_jpeg;

	ret = fh_isp_probe(media, pdev);
	if (ret)
		goto remove_vpu;

	ret = fh_bgm_probe(media, pdev);
	if (ret)
		goto remove_isp;

	ret = fh_proc_probe(media);
	if (ret)
		goto remove_bgm;

	media->misc.minor = MISC_DYNAMIC_MINOR;
	media->misc.name = "fh_media";
	media->misc.fops = &fh_media_fops;
	media->misc.parent = dev;
	ret = misc_register(&media->misc);
	if (ret)
		goto remove_proc;

	return 0;

remove_proc:
	fh_proc_remove(media);
remove_bgm:
	fh_bgm_remove(media);
remove_isp:
	fh_isp_remove(media);
remove_vpu:
	fh_vpu_remove(media);
remove_jpeg:
	fh_jpeg_remove(media);
remove_enc:
	fh_enc_remove(media);
release_mem:
	of_reserved_mem_device_release(dev);
	return ret;
}

static void fh_media_remove(struct platform_device *pdev)
{
	struct fh_media *media = platform_get_drvdata(pdev);

	misc_deregister(&media->misc);
	fh_proc_remove(media);
	fh_bgm_remove(media);
	fh_isp_remove(media);
	fh_vpu_remove(media);
	fh_jpeg_remove(media);
	fh_enc_remove(media);
	of_reserved_mem_device_release(&pdev->dev);
}

static const struct of_device_id fh_media_of_match[] = {
	{ .compatible = "fullhan,fh8626v100-media" },
	{ }
};
MODULE_DEVICE_TABLE(of, fh_media_of_match);

static struct platform_driver fh_media_driver = {
	.probe = fh_media_probe,
	.remove = fh_media_remove,
	.driver = {
		.name = "fh_media",
		.of_match_table = fh_media_of_match,
		/* Open files point at the device */
		.suppress_bind_attrs = true,
	},
};
module_platform_driver(fh_media_driver);

MODULE_DESCRIPTION("Fullhan FH8626V100 media blocks");
MODULE_LICENSE("GPL");
