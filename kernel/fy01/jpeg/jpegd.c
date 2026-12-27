// SPDX-License-Identifier: GPL-2.0
/*
 * The JPEG decoder's calls: libmpi keeps the channels itself and needs only
 * memory and one decode at a time from here.
 */
#include <linux/io.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/string.h>

#include "jpeg_common.h"
#include "jpeg_api.h"
#include "jpeg_mpp.h"

/* The user of the pools' blocks: the same as the video decoder's */
#define VB_UID_VDEC		4

static u32 vb_source;

/* What this gave out, so that a wrong call cannot free anything else */
struct jpegd_mem {
	struct list_head list;
	u32 phys;
	u32 blk;
};

static LIST_HEAD(mems);
static DEFINE_MUTEX(mem_mutex);
static DEFINE_MUTEX(dec_mutex);

static void mem_put(struct jpegd_mem *mem)
{
	if (mem->blk != VB_INVALID)
		VB_UserSub(VB_Handle2PoolId(mem->blk), mem->phys, VB_UID_VDEC);
	else
		CMPI_MmzFree(mem->phys, NULL);
	list_del(&mem->list);
	kfree(mem);
}

static int jpegd_alloc(struct jpegd_buffer *b)
{
	struct jpegd_mem *mem;
	bool frame;
	u32 size;

	b->name[sizeof(b->name) - 1] = 0;
	b->phys = 0;
	b->blk = VB_INVALID;
	frame = strstr(b->name, "_fb");

	mem = kzalloc_obj(*mem);
	if (!mem)
		return -ENOMEM;

	if (b->pool >= 0) {
		b->blk = VB_GetBlkByPoolId(b->pool, VB_UID_VDEC);
		if (b->blk == VB_INVALID)
			goto fail;
	} else if (frame) {
		if (!vb_source)		/* else it had to come with a pool */
			b->blk = VB_GetBlkBySizeAndModule(b->size, VB_UID_VDEC, NULL);
		if (b->blk == VB_INVALID)
			goto fail;
	} else if (!strstr(b->name, "_stream") && !strstr(b->name, "_work")) {
		b->blk = VB_GetBlkBySizeAndModule(b->size, VB_UID_VDEC, NULL);
	}

	if (b->blk != VB_INVALID) {
		b->phys = VB_Handle2Phys(b->blk);
		size = VB_Handle2BlkSize(b->blk);
		/* Leave larger blocks to the frames */
		if (size < b->size || (b->pool < 0 && !frame && size > b->size)) {
			VB_UserSub(VB_Handle2PoolId(b->blk), b->phys, VB_UID_VDEC);
			b->blk = VB_INVALID;
			b->phys = 0;
			if (b->pool >= 0)
				goto fail;
		}
	}
	if (b->blk == VB_INVALID)
		b->phys = CMPI_MmzMalloc(NULL, b->name, b->size);
	if (!b->phys)
		goto fail;

	mem->phys = b->phys;
	mem->blk = b->blk;
	mutex_lock(&mem_mutex);
	list_add(&mem->list, &mems);
	mutex_unlock(&mem_mutex);
	return 0;

fail:
	jpeg_err("no memory for %s, %u bytes, pool %d\n", b->name, b->size, b->pool);
	kfree(mem);
	return -ENOMEM;
}

static int jpegd_free(const struct jpegd_buffer *b)
{
	struct jpegd_mem *mem;

	if (!b->phys)
		return 0;
	mutex_lock(&mem_mutex);
	list_for_each_entry(mem, &mems, list) {
		if (mem->phys == b->phys) {
			mem_put(mem);
			break;
		}
	}
	mutex_unlock(&mem_mutex);
	return 0;
}

/* After the MPP stopped, its blocks are gone; the rest would stay for ever */
void jpegd_exit(void)
{
	struct jpegd_mem *mem, *n;

	list_for_each_entry_safe(mem, n, &mems, list)
		mem_put(mem);
}

static int jpegd_decode(const struct jpegd_decode *d)
{
	struct DecParam dp = {
		.JPG_Addr = d->jpg_phys,
		.JPG_Size = d->jpg_size,
		.Luma_Addr = d->luma_phys,
		.Chroma_Addr = d->chroma_phys,
		.Format = d->format,
		.DecEn = 1,
		.timeout = d->timeout,
	};
	struct ImgInfo info;
	void __iomem *jpg;
	int ret = 0;
	u32 luma;

	if (!d->jpg_size || d->jpg_size > jpeg_media_room(d->jpg_phys))
		return -EINVAL;
	jpg = ioremap(d->jpg_phys, d->jpg_size);
	if (!jpg)
		return -ENOMEM;
	dp.JPG_VirAddr = (__force uint32_t)jpg;

	/* The first call leaves the picture's size for the second */
	mutex_lock(&dec_mutex);
	if (JPEG_Unalign16_Dec_GetImgInfo(&dp, &info)) {
		ret = -EINVAL;
		goto out;
	}
	luma = info.PicWidth * info.PicHeight;
	if (!luma || luma > jpeg_media_room(d->luma_phys) ||
	    (dp.Format == JPEG_FMT_YUV && luma / 2 > jpeg_media_room(d->chroma_phys))) {
		jpeg_err("no media memory for a picture of %ux%u\n",
			 info.PicWidth, info.PicHeight);
		JPEG_Fix_ImgSize(JPEG_Get_Context()->imgsize_ptr);
		ret = -EINVAL;
		goto out;
	}
	if (JPEG_Unalign16_Dec(&dp))
		ret = -ETIME;
out:
	mutex_unlock(&dec_mutex);
	iounmap(jpg);
	return ret;
}

static int jpegd_do_ioctl(struct file *file, unsigned int cmd, void *arg)
{
	switch (cmd) {
	case JPEGD_IOC_FREE:
		return jpegd_free(arg);
	case JPEGD_IOC_GET_VBSOURCE:
		*(u32 *)arg = vb_source;
		return 0;
	case JPEGD_IOC_SET_VBSOURCE:
		vb_source = !!*(u32 *)arg;
		return 0;
	default:
		return jpegd_decode(arg);
	}
}

long jpegd_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct jpegd_buffer b;
	int ret;

	switch (cmd) {
	case JPEGD_IOC_ALLOC:
		/* Its number does not say that it writes back */
		if (copy_from_user(&b, (void __user *)arg, sizeof(b)))
			return -EFAULT;
		ret = jpegd_alloc(&b);
		if (ret)
			return ret;
		if (copy_to_user((void __user *)arg, &b, sizeof(b))) {
			jpegd_free(&b);
			return -EFAULT;
		}
		return 0;
	case JPEGD_IOC_FREE:
	case JPEGD_IOC_GET_VBSOURCE:
	case JPEGD_IOC_SET_VBSOURCE:
	case JPEGD_IOC_DECODE:
		return CMPI_UserCopy(file, cmd, arg, jpegd_do_ioctl);
	default:
		return -ENOIOCTLCMD;
	}
}
