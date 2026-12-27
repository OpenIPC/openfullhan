// SPDX-License-Identifier: GPL-2.0
/* The ioctls of the SDK's mpi_fb.h */
#include <linux/uaccess.h>

#include "fyfb.h"

struct fyfb_key { u32 enable, key; };

struct fyfb_layer_info {
	u32 buf_mode;
	u32 unused[10];		/* taken and ignored by Molchip's driver, too */
	u32 mask;
};

static_assert(sizeof(struct fyfb_layer_info) == 0x30);
#define LAYER_MASK_BUF_MODE	BIT(0)

/* Some of the SDK's have a pointer's size in their number, not the struct's */
#define FBIOGET_COLORKEY	_IOR('F', 90, struct fyfb_key)
#define FBIOPUT_COLORKEY	_IOW('F', 91, struct fyfb_key)
#define FBIOGET_ALPHA		_IOR('F', 92, struct fyfb_alpha)
#define FBIOPUT_ALPHA		_IOW('F', 93, struct fyfb_alpha)
#define FBIOGET_SCREEN_ORIGIN	_IOR('F', 94, struct fyfb_point)
#define FBIOPUT_SCREEN_ORIGIN	_IOW('F', 95, struct fyfb_point)
#define FBIOPUT_SHOW		_IOW('F', 101, u32)
#define FBIOGET_SHOW		_IOR('F', 102, u32)
#define FBIOPUT_LAYER_INFO	_IOW('F', 120, u32)
#define FBIOGET_LAYER_INFO	_IOR('F', 121, u32)
#define FBIOPUT_SCREENSIZE	_IOW('F', 130, u32)
#define FBIOGET_SCREENSIZE	_IOR('F', 131, u32)
#define FBIOPUT_COMPRESSION	_IOW('F', 133, u32)
#define FBIOGET_COMPRESSION	_IOR('F', 134, u32)

/* The SDK's own numbers are from here to 140 */
#define FYFB_FIRST_NR		90

/* The hardware's 255 is 128. alpha0 and alpha1 are halved, global is cut. */
static void put_alpha(struct fyfb *fb, struct fyfb_alpha *a)
{
	if (a->map_enable == 1) {
		if (a->alpha0 > FYFB_ALPHA_MAX)
			a->alpha0 = (a->alpha0 + 1) / 2;
		if (a->alpha1 > FYFB_ALPHA_MAX)
			a->alpha1 = (a->alpha1 + 1) / 2;
	}
	a->global = min(a->global, FYFB_ALPHA_MAX);
	fyfb_apply_alpha(fb, a);
}

static int put_layer_info(struct fyfb *fb, const struct fyfb_layer_info *li)
{
	u32 size;
	int ret;

	if (!(li->mask & LAYER_MASK_BUF_MODE) || fb->gfx > 1)
		return 0;
	switch (li->buf_mode) {
	case FYFB_BUF_DOUBLE:
		size = max(fb->mem.size, fb->unit * 2);
		break;
	case FYFB_BUF_ONE:
		if (fb->buf_mode == FYFB_BUF_ONE)
			return 0;
		size = max(fb->min_size, fb->unit);
		break;
	default:
		return 0;
	}
	ret = fyfb_resize(fb, size);
	if (!ret)
		fb->buf_mode = li->buf_mode;
	return ret;
}

int fyfb_ioctl(struct fb_info *info, unsigned int cmd, unsigned long arg)
{
	struct fyfb *fb = info->par;
	void __user *user = (void __user *)arg;
	union {
		u8 flag;
		struct fyfb_key key;
		struct fyfb_alpha alpha;
		struct fyfb_point pos;
		struct fyfb_size size;
		struct fyfb_layer_info li;
	} a = {};
	size_t size;

	if (!fb->vo)
		return -ENODEV;

	switch (cmd) {
	case FBIOPUT_SHOW:
	case FBIOGET_SHOW:
	case FBIOPUT_COMPRESSION:
	case FBIOGET_COMPRESSION:
		/* Molchip's driver uses one byte of the four */
		size = sizeof(a.flag);
		break;
	case FBIOPUT_LAYER_INFO:
	case FBIOGET_LAYER_INFO:
		size = sizeof(a.li);
		break;
	case FBIOPUT_SCREENSIZE:
	case FBIOGET_SCREENSIZE:
		size = sizeof(a.size);
		break;
	case FBIOGET_COLORKEY:
	case FBIOPUT_COLORKEY:
	case FBIOGET_ALPHA:
	case FBIOPUT_ALPHA:
	case FBIOGET_SCREEN_ORIGIN:
	case FBIOPUT_SCREEN_ORIGIN:
		size = _IOC_SIZE(cmd);
		break;
	default:
		if (_IOC_TYPE(cmd) != 'F' || _IOC_NR(cmd) < FYFB_FIRST_NR)
			return -ENOTTY;
		/* The SDK has them, Molchip's driver does nothing and says yes */
		pr_info_ratelimited("fyfb: fb%u: ioctl %u is not supported\n", fb->id,
				    _IOC_NR(cmd));
		return 0;
	}

	if ((_IOC_DIR(cmd) & _IOC_WRITE) && copy_from_user(&a, user, size))
		return -EFAULT;

	switch (cmd) {
	case FBIOPUT_SHOW:
		fyfb_show(fb, a.flag);
		return 0;
	case FBIOPUT_COMPRESSION:
		fb->compress = a.flag;
		return 0;
	case FBIOPUT_COLORKEY:
		fb->key_enable = a.key.enable;
		fb->key = a.key.key;
		return 0;
	case FBIOPUT_ALPHA:
		put_alpha(fb, &a.alpha);
		return 0;
	case FBIOPUT_SCREEN_ORIGIN:
		fyfb_apply_pos(fb, &a.pos);
		return 0;
	case FBIOPUT_SCREENSIZE:
		/* There is no scaler behind the layers: only show the picture again */
		fb->screen = a.size;
		fyfb_update(fb, info->var.xoffset, info->var.yoffset);
		return 0;
	case FBIOPUT_LAYER_INFO:
		return put_layer_info(fb, &a.li);

	case FBIOGET_SHOW:
		a.flag = fb->shown;
		break;
	case FBIOGET_COMPRESSION:
		a.flag = fb->compress;
		break;
	case FBIOGET_COLORKEY:
		a.key = (struct fyfb_key){ fb->key_enable, fb->key };
		break;
	case FBIOGET_ALPHA:
		a.alpha = fb->alpha;
		break;
	case FBIOGET_SCREEN_ORIGIN:
		a.pos = fb->pos;
		break;
	case FBIOGET_SCREENSIZE:
		a.size = fb->screen;
		break;
	case FBIOGET_LAYER_INFO:
		a.li.buf_mode = fb->buf_mode;
		a.li.mask = LAYER_MASK_BUF_MODE;
		break;
	}
	return copy_to_user(user, &a, size) ? -EFAULT : 0;
}
