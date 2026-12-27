// SPDX-License-Identifier: GPL-2.0
/*
 * From a frame buffer's memory to the screen: colour key, compression and the
 * swapped lines for NTSC, then the picture goes to vou.
 */
#include <linux/io.h>
#include <linux/rcupdate.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/wait.h>

#include "fyfb.h"

/* Another module that has functions for us, held until module_put() */
static struct umap_module *get_module(u32 id)
{
	struct umap_module *m;

	/* A module's memory stays until RCU's readers are done */
	rcu_read_lock();
	m = CMPI_GetModuleById(id);
	if (m && (!m->export_funcs || !try_module_get(m->owner)))
		m = NULL;
	rcu_read_unlock();
	return m;
}

/* ---- the drawing engine, module 42 ---- */

#define TDE_ARGB4444		0x08
#define TDE_ARGB1555		0x0c
#define TDE_ARGB8888		0x14

struct tde_surface {
	u32 phys;
	u32 format;
	u32 height;
	u32 width;
	u32 stride;		/* tde goes by the width in what we ask for */
	u32 reserved0[2];
	u32 alpha_max_is_255;
	u32 reserved1;
	u8 alpha0;
	u8 alpha1;
	u8 reserved2[2];
	u32 phys2;
	u32 reserved3;
};

static_assert(sizeof(struct tde_surface) == 0x30);

struct tde_end { u32 job, sync, block, timeout; };

typedef int (*tde_op)(u32 job, const struct tde_surface *src, const struct tde_surface *dst);

struct tde_funcs {
	int (*begin)(u32 *job);
	tde_op compress;
	int (*end)(const struct tde_end *arg);
	int (*cancel)(u32 job);
	tde_op reverse;
};

/* f's picture through one operation into dst; f is then that picture */
static int run_tde(struct video_frame_info *f, u32 dst, bool compress)
{
	struct umap_module *m = get_module(FY_ID_TDE);
	struct tde_surface from = {
		.phys = f->phys[0],
		.format = f->pixel_format == PIXEL_FORMAT_ARGB8888 ? TDE_ARGB8888 :
			  f->pixel_format == PIXEL_FORMAT_ARGB4444 ? TDE_ARGB4444 :
								     TDE_ARGB1555,
		.height = f->height,
		.width = f->width,
		.stride = f->stride[0],
		.alpha_max_is_255 = 1,
		.alpha1 = 0xff,
	}, to = from;
	const struct tde_funcs *tde;
	struct tde_end end = { .sync = 1 };
	int ret;

	if (!m)
		return FY_ERR(FY_ID_TDE, FY_ERR_NOTREADY);
	tde = m->export_funcs;
	to.phys = dst;
	ret = tde->begin(&end.job);
	if (!ret) {
		ret = (compress ? tde->compress : tde->reverse)(end.job, &from, &to);
		if (ret)
			tde->cancel(end.job);
		else
			ret = tde->end(&end);
	}
	module_put(m->owner);
	if (!ret)
		f->phys[0] = dst;
	return ret;
}

/* ---- buffers for compressed pictures ---- */

#define FBC_BUFS		3
#define FBC_HEADER		0x40
#define FBC_WAIT_MS		30
#define COMPRESS_MODE_ARGB	11

static struct {
	u32 phys;		/* of all three */
	u32 size;		/* of each */
	spinlock_t lock;
	wait_queue_head_t wait;
	bool busy[FBC_BUFS];
} fbc = {
	.lock = __SPIN_LOCK_UNLOCKED(fbc.lock),
	.wait = __WAIT_QUEUE_HEAD_INITIALIZER(fbc.wait),
};

int fyfb_surface_init(u32 fbc_kb)
{
	if (!fbc_kb)
		return 0;
	if (fbc_kb > SZ_1G / SZ_1K)
		return -EINVAL;
	fbc.size = round_down(fbc_kb * SZ_1K / FBC_BUFS, 8);
	fbc.phys = CMPI_MmzMalloc(NULL, "fyfb0_fbc", fbc_kb * SZ_1K);
	if (fbc.phys)
		return 0;
	pr_err("fyfb: no memory for compression, %u KB\n", fbc_kb);
	fbc.size = 0;
	return -ENOMEM;
}

void fyfb_surface_exit(void)
{
	if (fbc.phys)
		CMPI_MmzFree(fbc.phys, NULL);
}

bool fyfb_fbc_info(u32 i, u32 *phys, bool *busy)
{
	if (i >= FBC_BUFS || !fbc.phys)
		return false;
	*phys = fbc.phys + i * fbc.size;
	*busy = READ_ONCE(fbc.busy[i]);
	return true;
}

/* A free buffer, or 0 */
static bool fbc_take(u32 *phys)
{
	u32 i;

	*phys = 0;
	spin_lock(&fbc.lock);
	for (i = 0; i < FBC_BUFS; i++) {
		if (!fbc.busy[i]) {
			fbc.busy[i] = true;
			*phys = fbc.phys + i * fbc.size;
			break;
		}
	}
	spin_unlock(&fbc.lock);
	return *phys;
}

static void fbc_give(u32 phys)
{
	u32 i;

	for (i = 0; i < FBC_BUFS; i++) {
		if (fbc.phys && phys == fbc.phys + i * fbc.size) {
			spin_lock(&fbc.lock);
			fbc.busy[i] = false;
			spin_unlock(&fbc.lock);
			wake_up(&fbc.wait);
		}
	}
}

/* From vou, for each surface that it took and no longer needs */
void fyfb_buffer_done(u32 dev, u32 gfx, u32 phys)
{
	if (gfx == FYFB_GUI0)
		fbc_give(phys);
}

/*
 * Compression only saves memory bandwidth, so a picture that cannot be
 * compressed is shown as it is. A picture of noise does not get smaller: a
 * buffer must have room for all of it, or the hardware writes past the end.
 */
static bool compress(struct fyfb *fb, struct video_frame_info *f)
{
	u32 bpp = f->pixel_format == PIXEL_FORMAT_ARGB8888 ? 4 : 2;
	u32 need = f->width * f->height * bpp + FBC_HEADER;
	u32 buf;
	int ret;

	if (fb->id != FYFB_GUI0 || f->stride[0] != f->width)
		return false;
	if (need > fbc.size) {
		pr_info_once("fyfb: not compressed: %ux%u needs the parameter fbc=%u\n",
			     f->width, f->height, DIV_ROUND_UP(need, SZ_1K) * FBC_BUFS);
		return false;
	}
	if (!wait_event_timeout(fbc.wait, fbc_take(&buf),
				msecs_to_jiffies(FBC_WAIT_MS))) {
		fyfb_err(fb, "all buffers for compression are in use\n");
		return false;
	}
	ret = run_tde(f, buf, true);
	if (ret) {
		fyfb_err(fb, "compression failed: 0x%x\n", ret);
		fbc_give(buf);
		return false;
	}
	f->compress_mode = COMPRESS_MODE_ARGB;
	return true;
}

/* ---- swapped lines ---- */

/* NTSC on device 1 shows the fields the other way round */
static bool reverse(struct fyfb *fb, struct video_frame_info *f)
{
	u32 bpp = f->pixel_format == PIXEL_FORMAT_ARGB8888 ? 4 : 2;
	u32 size = f->width * f->height * bpp, yes = 0;
	int ret;

	if (fb->vo->needs_reverse(fb->dev, fb->gfx, &yes) || !yes)
		return false;
	if (f->stride[0] != f->width) {
		fyfb_err(fb, "no swapped lines with a virtual width\n");
		return false;
	}
	if (size > fb->reverse_size) {
		/* vou still shows the old one: it is only replaced with the layer off */
		if (fb->reverse_phys)
			return false;
		fb->reverse_phys = CMPI_MmzMalloc(NULL, "fyfb_reverse",
						  max(size, fb->unit * 2));
		if (!fb->reverse_phys) {
			fyfb_err(fb, "no memory to swap the lines\n");
			return false;
		}
		fb->reverse_size = max(size, fb->unit * 2);
	}
	ret = run_tde(f, fb->reverse_phys, false);
	if (ret)
		fyfb_err(fb, "swapping the lines failed: 0x%x\n", ret);
	return !ret;
}

/* ---- colour key ---- */

/*
 * The hardware has none: give the pixels of that colour an alpha of 0, or the
 * lower one of the two that ARGB1555 has. This changes the application's memory,
 * as with Molchip's driver.
 */
static void apply_key(const struct fyfb *fb, const struct video_frame_info *f, u32 offset)
{
	const struct fb_info *info = fb->info;
	bool wide = f->pixel_format == PIXEL_FORMAT_ARGB8888;
	u32 len = f->width * (wide ? 4 : 2);
	u16 key16 = fb->key & 0x7fff, bit = 0;
	u32 key32 = fb->key & 0xffffff;
	void *line;
	u32 x, y;

	if (fb->alpha.map_enable == 1 && fb->alpha.alpha1 < fb->alpha.alpha0)
		bit = 0x8000;
	if (f->pixel_format == PIXEL_FORMAT_ARGB4444)
		return;
	line = kmalloc(len, GFP_KERNEL);
	if (!line)
		return;
	for (y = 0; y < f->height; y++, offset += info->fix.line_length) {
		bool changed = false;

		memcpy_fromio(line, fb->mem.virt + offset, len);
		for (x = 0; x < f->width; x++) {
			u32 *p32 = (u32 *)line + x;
			u16 *p16 = (u16 *)line + x;

			if (wide && (*p32 & 0xffffff) == key32 && *p32 != key32) {
				*p32 = key32;
				changed = true;
			} else if (!wide && (*p16 & 0x7fff) == key16 && *p16 != (key16 | bit)) {
				*p16 = key16 | bit;
				changed = true;
			}
		}
		if (changed)
			memcpy_toio(fb->mem.virt + offset, line, len);
	}
	wmb();	/* the display reads it next */
	kfree(line);
}

/* ---- the layer ---- */

/* Show what the memory has at this place */
int fyfb_update(struct fyfb *fb, u32 xoffset, u32 yoffset)
{
	const struct fb_info *info = fb->info;
	const struct fb_var_screeninfo *var = &info->var;
	u32 bpp = var->bits_per_pixel / 8;
	u32 offset = yoffset * info->fix.line_length + xoffset * bpp;
	struct video_frame_info f = {
		.width = var->xres,
		.height = var->yres,
		.field = 4,		/* a whole frame */
		.pixel_format = fyfb_pixel_format(var),
		.phys = { fb->mem.phys + offset },
		.stride = { info->fix.line_length / bpp },
		.pool = VB_INVALID,
	}, plain;
	int ret;

	if (!fb->shown || !fb->mem.phys)
		return 0;
	/* The mode is older than the memory when a change of buffers failed */
	if (offset + (var->yres - 1) * info->fix.line_length + var->xres * bpp > fb->mem.size) {
		fyfb_err(fb, "the picture is not within the memory\n");
		return -EINVAL;
	}
	if (fb->key_enable)
		apply_key(fb, &f, offset);

	fb->reversed = reverse(fb, &f);
	plain = f;
	if (!fb->reversed && fb->compress && compress(fb, &f)) {
		ret = fb->vo->update(fb->dev, fb->gfx, &f, 0);
		if (!ret)
			return 0;
		fbc_give(f.phys[0]);
		fyfb_err(fb, "vou did not take the compressed picture: 0x%x\n", ret);
	}
	ret = fb->vo->update(fb->dev, fb->gfx, &plain, 0);
	if (ret)
		fyfb_err(fb, "vou did not take the picture: 0x%x\n", ret);
	return ret;
}

void fyfb_apply_size(struct fyfb *fb)
{
	const struct fyfb_size size = { fb->info->var.xres, fb->info->var.yres };
	int ret;

	fb->screen = size;
	if (!fb->vo)
		return;
	ret = fb->vo->set_size(fb->dev, fb->gfx, &size);
	if (ret)
		fyfb_err(fb, "vou did not take the size %ux%u: 0x%x\n", size.w, size.h, ret);
}

int fyfb_apply_pos(struct fyfb *fb, const struct fyfb_point *pos)
{
	int ret = fb->vo->set_pos(fb->dev, fb->gfx, pos);

	if (ret)
		fyfb_err(fb, "vou did not take the position %d,%d: 0x%x\n", pos->x, pos->y, ret);
	else
		fb->pos = *pos;
	return ret;
}

int fyfb_apply_alpha(struct fyfb *fb, const struct fyfb_alpha *alpha)
{
	int ret;

	fb->alpha = *alpha;
	ret = fb->vo->set_alpha(fb->dev, fb->gfx, alpha);
	if (ret)
		fyfb_err(fb, "vou did not take the alpha: 0x%x\n", ret);
	return ret;
}

int fyfb_show(struct fyfb *fb, bool on)
{
	const struct fb_var_screeninfo *var = &fb->info->var;
	bool before = fb->shown;
	int ret;

	if (on)
		fyfb_apply_size(fb);
	ret = fb->vo->show(fb->dev, fb->gfx, on);
	if (ret) {
		fyfb_err(fb, "vou did not %s the layer: 0x%x\n", on ? "show" : "hide", ret);
		return ret;
	}
	fb->shown = on;
	return on && !before ? fyfb_update(fb, var->xoffset, var->yoffset) : 0;
}

/* The first file opens the layer. It stays invisible until it is shown. */
int fyfb_layer_on(struct fyfb *fb)
{
	struct umap_module *m = get_module(FY_ID_VOU);
	const struct fyfb_vo_funcs *vo;
	int ret;

	if (!m) {
		fyfb_err(fb, "vou is not loaded\n");
		return -ENODEV;
	}
	vo = m->export_funcs;
	ret = vo->enable(fb->dev, fb->gfx, 1);
	if (ret) {
		fyfb_err(fb, "vou did not enable the layer: 0x%x\n", ret);
		module_put(m->owner);
		return -EIO;
	}
	fb->vo = vo;
	fb->vo_owner = m->owner;
	fyfb_apply_size(fb);
	fyfb_apply_pos(fb, &fb->pos);
	fyfb_apply_alpha(fb, &fb->alpha);
	return 0;
}

/* After this the hardware reads none of our memory */
void fyfb_layer_off(struct fyfb *fb)
{
	int ret;

	if (!fb->vo)
		return;
	ret = fb->vo->enable(fb->dev, fb->gfx, 0);
	if (ret)
		fyfb_err(fb, "vou did not disable the layer: 0x%x\n", ret);
	fb->vo = NULL;
	module_put(fb->vo_owner);
	if (fb->reverse_phys)
		CMPI_MmzFree(fb->reverse_phys, NULL);
	fb->reverse_phys = 0;
	fb->reverse_size = 0;
	fb->reversed = false;
}
