// SPDX-License-Identifier: GPL-2.0
/*
 * The user's picture: what a channel sends instead of its input, a picture or
 * a colour. With userpic_mode 1 all channels send the picture as it is; with
 * 0 the VGS module makes a copy of each size that a channel needs.
 */
#include <linux/slab.h>

#include "viu_mpp.h"

#define FY_ID_VGS		45
#define USERPIC_COLOUR		1
#define VIDEO_FIELD_INTERLACED	3

struct userpic {
	struct list_head list;
	struct video_frame_info frame;
};

/* What CMPI_GetModuleFuncById(FY_ID_VGS) points to */
struct vgs_task {
	struct video_frame_info src;
	struct video_frame_info dst;
	u32 private_data[4];
	u32 reserved[2];
};

struct vgs_colour {
	s32 x, y;
	u32 w, h;
	u32 colour;
};

struct vgs_funcs {
	int (*begin)(s32 *job);
	int (*scale)(s32 job, struct vgs_task *task);
	int (*fill)(s32 job, struct video_frame_info *dst, struct vgs_colour *colour);
	int (*unused)(void);
	int (*end)(s32 job);		/* waits */
};

/* The first one is the user's own */
static LIST_HEAD(pics);
static DEFINE_SPINLOCK(pics_lock);
static bool is_colour;			/* under viu_mutex, and so is this: */
static u32 pic_colour;

static bool in_block(u32 base, u32 size, u32 phys, u64 len)
{
	return phys >= base && phys - base < size && len <= size - (phys - base);
}

/* The planes have to be in the picture's own video buffer */
static bool frame_ok(const struct video_frame_info *f)
{
	u32 blk = VB_Phy2Handle(f->phys[0]), base, size;
	u64 line = max(f->stride[0], f->width);	/* VGS goes by the width */
	u32 luma = f->height, chroma = f->height;

	if (blk == VB_INVALID)
		return false;
	base = VB_Handle2Phys(blk);
	size = VB_Handle2BlkSize(blk);
	if (f->pixel_format == PIXEL_FORMAT_YUV_SEMIPLANAR_420)
		chroma /= 2;
	/* The size of a compressed picture is not known: check where it starts */
	if (f->compress_mode) {
		luma = 0;
		chroma = 0;
	}

	if (!in_block(base, size, f->phys[0], line * luma))
		return false;
	if (f->field == VIDEO_FIELD_INTERLACED && f->phys[2])
		return in_block(base, size, f->phys[1], line * (luma / 2)) &&
		       in_block(base, size, f->phys[2], line * chroma);
	if (!f->phys[1])
		return f->pixel_format != PIXEL_FORMAT_YUV_SEMIPLANAR_420 &&
		       f->pixel_format != PIXEL_FORMAT_YUV_SEMIPLANAR_422;
	return in_block(base, size, f->phys[1], line * chroma);
}

static void put_pics(struct list_head *old)
{
	struct userpic *p, *n;

	list_for_each_entry_safe(p, n, old, list) {
		VB_UserSub(p->frame.pool, p->frame.phys[0], VIU_VB_UID);
		kfree(p);
	}
}

void viu_userpic_drop(void)
{
	LIST_HEAD(old);

	spin_lock_bh(&pics_lock);
	list_splice_init(&pics, &old);
	spin_unlock_bh(&pics_lock);
	put_pics(&old);
}

int viu_userpic_set(const struct viu_user_pic *info)
{
	struct userpic *p = NULL;

	lockdep_assert_held(&viu_mutex);
	if (!info->mode) {
		if (!frame_ok(&info->frame)) {
			viu_log(ERR, "the picture at 0x%08x is not in a video buffer",
				info->frame.phys[0]);
			return VIU_ERR(INVALID_PARA);
		}
		p = kmalloc(sizeof(*p), GFP_KERNEL);
		if (!p)
			return VIU_ERR(NOMEM);
		p->frame = info->frame;
		if (VB_UserAdd(p->frame.pool, p->frame.phys[0], VIU_VB_UID)) {
			kfree(p);
			return VIU_ERR(INVALID_PARA);
		}
	}

	viu_userpic_drop();
	is_colour = info->mode;
	pic_colour = info->colour;
	if (p) {
		spin_lock_bh(&pics_lock);
		list_add(&p->list, &pics);
		spin_unlock_bh(&pics_lock);
	}
	return 0;
}

static struct userpic *find_pic(u32 w, u32 h)
{
	struct userpic *p;

	list_for_each_entry(p, &pics, list)
		if (userpic_mode || (p->frame.width == w && p->frame.height == h))
			return p;
	return NULL;
}

int viu_userpic_get(u32 w, u32 h, struct video_frame_info *f)
{
	struct userpic *p;
	int ret = VIU_ERR(BUF_EMPTY);

	spin_lock_bh(&pics_lock);
	p = find_pic(w, h);
	if (p) {
		*f = p->frame;
		ret = VB_UserAdd(f->pool, f->phys[0], VIU_VB_UID);
	}
	spin_unlock_bh(&pics_lock);
	return ret;
}

static int vgs_draw(const struct video_frame_info *src, struct video_frame_info *dst)
{
	struct vgs_funcs *vgs = CMPI_GetModuleFuncById(FY_ID_VGS);
	struct vgs_colour colour = { .w = dst->width, .h = dst->height, .colour = pic_colour };
	struct vgs_task *task;
	s32 job = 0;
	int ret, end;

	if (!vgs) {
		viu_log(ERR, "there is no VGS module");
		return FY_FAILURE;
	}
	task = kzalloc(sizeof(*task), GFP_KERNEL);
	if (!task)
		return FY_FAILURE;

	ret = vgs->begin(&job);
	if (ret)
		goto out;
	if (src) {
		task->src = *src;
		task->src.offset_top = 0;
		task->src.offset_bottom = 0;
		task->src.offset_left = 0;
		task->src.offset_right = 0;
		task->src.stride[0] = src->width;
		task->dst = *dst;
		ret = vgs->scale(job, task);
	} else {
		ret = vgs->fill(job, dst, &colour);
	}
	end = vgs->end(job);
	ret = ret ?: end;
out:
	kfree(task);
	if (ret)
		viu_log(ERR, "VGS cannot make a %ux%u picture: 0x%x", dst->width, dst->height, ret);
	return ret;
}

/* Have a picture of this size, if userpic_mode needs one */
int viu_userpic_make(u32 w, u32 h)
{
	struct video_frame_info src = {};
	struct userpic *p;
	bool any, found;
	u32 blk;

	lockdep_assert_held(&viu_mutex);
	spin_lock_bh(&pics_lock);
	any = !list_empty(&pics);
	if (any)
		src = list_first_entry(&pics, struct userpic, list)->frame;
	found = find_pic(w, h);
	spin_unlock_bh(&pics_lock);
	if (found)
		return 0;
	if (userpic_mode || (!is_colour && !any))
		return VIU_ERR(BUF_EMPTY);

	p = kzalloc_obj(*p);
	if (!p)
		return VIU_ERR(NOMEM);
	blk = VB_GetBlkBySize(w * h * 2, VIU_VB_UID, NULL);
	if (blk == VB_INVALID) {
		kfree(p);
		return VIU_ERR(NOMEM);
	}
	p->frame.width = w;
	p->frame.height = h;
	p->frame.pixel_format = is_colour ? PIXEL_FORMAT_YUV_SEMIPLANAR_422 : src.pixel_format;
	p->frame.compress_mode = is_colour ? COMPRESS_MODE_NONE : src.compress_mode;
	p->frame.pool = VB_Handle2PoolId(blk);
	p->frame.phys[0] = VB_Handle2Phys(blk);
	p->frame.phys[1] = p->frame.phys[0] + w * h;
	p->frame.stride[0] = w;
	p->frame.stride[1] = w;
	if (vgs_draw(is_colour ? NULL : &src, &p->frame)) {
		VB_UserSub(p->frame.pool, p->frame.phys[0], VIU_VB_UID);
		kfree(p);
		return VIU_ERR(NOT_SUPPORT);
	}

	spin_lock_bh(&pics_lock);
	list_add_tail(&p->list, &pics);
	spin_unlock_bh(&pics_lock);
	return 0;
}
