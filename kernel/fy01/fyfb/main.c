// SPDX-License-Identifier: GPL-2.0
/* The frame buffer devices: modes, memory, mmap, and the module itself */
#include <linux/device/faux.h>
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include "fyfb.h"

#if IS_ENABLED(CONFIG_FRAMEBUFFER_CONSOLE)
#error "The frame buffer console needs drawing functions that fyfb does not have"
#endif

static char *video = "";
module_param(video, charp, 0444);
MODULE_PARM_DESC(video, "memory of each device in KB: vram0_size:17280,vram1_size:0,...");

static unsigned int fbc;
module_param(fbc, uint, 0444);
MODULE_PARM_DESC(fbc, "memory for three compressed pictures of fb0, in KB");

struct fyfb fyfbs[FYFB_CNT] = {
	{ .id = 0, .dev = 0, .gfx = 0, .unit = 4096 * 2160 * 2, .min_size = 17280 * SZ_1K },
	{ .id = 1, .dev = 1, .gfx = 1, .unit = 720 * 576 * 2, .min_size = 810 * SZ_1K },
	{ .id = 2, .dev = 0, .gfx = 2, .unit = 256 * 256 * 2, .min_size = 128 * SZ_1K },
	{ .id = 3, .dev = 1, .gfx = 3, .unit = 256 * 256 * 2, .min_size = 128 * SZ_1K },
};

/* The width of each device's first mode */
static const u32 first_width[FYFB_CNT] = { 4096, 720, 256, 256 };

static struct faux_device *fyfb_parent;

/* ---- formats and modes ---- */

static const struct fyfb_format {
	u32 pixel_format;
	u32 bits;
	struct fb_bitfield transp, red, green, blue;
} formats[] = {
	{ PIXEL_FORMAT_ARGB1555, 16, { 15, 1 }, { 10, 5 }, { 5, 5 }, { 0, 5 } },
	{ PIXEL_FORMAT_ARGB4444, 16, { 12, 4 }, { 8, 4 }, { 4, 4 }, { 0, 4 } },
	{ PIXEL_FORMAT_ARGB8888, 32, { 24, 8 }, { 16, 8 }, { 8, 8 }, { 0, 8 } },
};

/* The alpha tells the formats of 16 bits apart */
static const struct fyfb_format *find_format(const struct fb_var_screeninfo *var)
{
	if (var->bits_per_pixel == 32)
		return &formats[2];
	if (var->bits_per_pixel == 16)
		return &formats[var->transp.length == 4];
	return NULL;
}

u32 fyfb_pixel_format(const struct fb_var_screeninfo *var)
{
	return find_format(var)->pixel_format;
}

static void set_format(struct fb_var_screeninfo *var, const struct fyfb_format *f)
{
	var->bits_per_pixel = f->bits;
	var->transp = f->transp;
	var->red = f->red;
	var->green = f->green;
	var->blue = f->blue;
}

static int fyfb_check_var(struct fb_var_screeninfo *var, struct fb_info *info)
{
	const struct fyfb *fb = info->par;
	const struct fyfb_format *f = find_format(var);

	if (!f) {
		fyfb_err(fb, "%u bits per pixel are not supported\n", var->bits_per_pixel);
		return -EINVAL;
	}
	var->xres_virtual = max(var->xres_virtual, var->xres);
	if (!var->xres || var->xres_virtual > FYFB_MAX_SIDE)
		return -EINVAL;

	/* As many lines as there is memory for */
	var->yres_virtual = min(var->yres_virtual,
				fb->mem.size / (var->xres_virtual * f->bits / 8));
	var->yres = min3(var->yres, var->yres_virtual, (u32)FYFB_MAX_SIDE);
	if (!var->yres)
		return -EINVAL;

	set_format(var, f);
	var->xoffset = min(var->xoffset, var->xres_virtual - var->xres);
	var->yoffset = min(var->yoffset, var->yres_virtual - var->yres);
	return 0;
}

static int fyfb_set_par(struct fb_info *info)
{
	struct fyfb *fb = info->par;

	info->fix.visual = FB_VISUAL_TRUECOLOR;
	info->fix.line_length = info->var.xres_virtual * info->var.bits_per_pixel / 8;
	info->screen_size = info->var.yres_virtual * info->fix.line_length;
	fyfb_apply_size(fb);
	return 0;
}

/*
 * A picture that vou does not take, for example while the device is off, is not
 * the caller's error, as with Molchip's driver. The log tells.
 */
static int fyfb_pan_display(struct fb_var_screeninfo *var, struct fb_info *info)
{
	fyfb_update(info->par, var->xoffset, var->yoffset);
	return 0;
}

static int fyfb_blank(int blank, struct fb_info *info)
{
	struct fyfb *fb = info->par;

	/* sysfs gets here without an open file */
	if (!fb->vo)
		return -ENODEV;
	fyfb_show(fb, blank == FB_BLANK_UNBLANK);
	return 0;
}

/* ---- files ---- */

static int fyfb_open(struct fb_info *info, int user)
{
	struct fyfb *fb = info->par;
	int ret = fb->opened ? 0 : fyfb_layer_on(fb);

	if (!ret)
		fb->opened++;
	return ret;
}

static int fyfb_release(struct fb_info *info, int user)
{
	struct fyfb *fb = info->par;

	if (!--fb->opened) {
		fyfb_layer_off(fb);
		fb->shown = false;
		/* The next user starts at the corner and opaque, as with Molchip's */
		fb->pos = (struct fyfb_point){};
		fb->alpha = (struct fyfb_alpha){};
	}
	return 0;
}

static ssize_t fyfb_read(struct fb_info *info, char __user *buf, size_t count, loff_t *ppos)
{
	const struct fyfb *fb = info->par;
	ssize_t ret;

	/* Not to lose the memory to fyfb_resize() */
	lock_fb_info(info);
	ret = simple_read_from_buffer(buf, count, ppos, (void __force *)fb->mem.virt,
				      info->screen_size);
	unlock_fb_info(info);
	return ret;
}

static ssize_t fyfb_write(struct fb_info *info, const char __user *buf, size_t count,
			  loff_t *ppos)
{
	const struct fyfb *fb = info->par;
	loff_t pos = *ppos;
	ssize_t ret;

	lock_fb_info(info);
	ret = simple_write_to_buffer((void __force *)fb->mem.virt, info->screen_size, ppos,
				     buf, count);
	if (!ret && count)
		ret = pos > info->screen_size ? -EFBIG : -ENOSPC;
	unlock_fb_info(info);
	return ret;
}

static void fyfb_vm_open(struct vm_area_struct *vma)
{
	struct fyfb *fb = vma->vm_private_data;

	atomic_inc(&fb->maps);
}

static void fyfb_vm_close(struct vm_area_struct *vma)
{
	struct fyfb *fb = vma->vm_private_data;

	atomic_dec(&fb->maps);
}

static const struct vm_operations_struct fyfb_vm_ops = {
	.open	= fyfb_vm_open,
	.close	= fyfb_vm_close,
};

static int fyfb_mmap(struct fb_info *info, struct vm_area_struct *vma)
{
	struct fyfb *fb = info->par;
	int ret;

	if (!fb->mem.phys)
		return -EINVAL;
	vma->vm_page_prot = pgprot_writecombine(vma->vm_page_prot);
	ret = vm_iomap_memory(vma, fb->mem.phys, fb->mem.size);
	if (ret)
		return ret;
	vma->vm_ops = &fyfb_vm_ops;
	vma->vm_private_data = fb;
	fyfb_vm_open(vma);
	return 0;
}

static const struct fb_ops fyfb_ops = {
	.owner		= THIS_MODULE,
	.fb_open	= fyfb_open,
	.fb_release	= fyfb_release,
	.fb_read	= fyfb_read,
	.fb_write	= fyfb_write,
	.fb_check_var	= fyfb_check_var,
	.fb_set_par	= fyfb_set_par,
	.fb_blank	= fyfb_blank,
	.fb_pan_display	= fyfb_pan_display,
	.fb_ioctl	= fyfb_ioctl,
	.fb_mmap	= fyfb_mmap,
};

/* ---- memory ---- */

static void mem_free(struct fyfb *fb)
{
	if (fb->mem.virt)
		iounmap(fb->mem.virt);
	if (fb->mem.phys)
		CMPI_MmzFree(fb->mem.phys, NULL);
	fb->mem = (struct fyfb_mem){};
}

static int mem_alloc(struct fyfb *fb, u32 size)
{
	char name[] = "fyfb0";

	if (!size)
		return 0;
	name[4] += fb->id;
	fb->mem.phys = CMPI_MmzMalloc(NULL, name, PAGE_ALIGN(size));
	if (!fb->mem.phys)
		return -ENOMEM;
	fb->mem.virt = ioremap_wc(fb->mem.phys, PAGE_ALIGN(size));
	if (!fb->mem.virt) {
		mem_free(fb);
		return -ENOMEM;
	}
	fb->mem.size = size;
	/* Nobody gets to see what was there before */
	memset_io(fb->mem.virt, 0, PAGE_ALIGN(size));
	return 0;
}

/* Tell the frame buffer core about the memory */
static void mem_publish(struct fyfb *fb)
{
	struct fb_info *info = fb->info;

	info->screen_base = fb->mem.virt;
	info->fix.smem_start = fb->mem.phys;
	info->fix.smem_len = fb->mem.size;
	/* Without memory there is nothing to read or write */
	info->screen_size = min(info->var.yres_virtual * info->fix.line_length, fb->mem.size);
}

/* For another buffer mode: other memory, unless somebody still uses this one */
int fyfb_resize(struct fyfb *fb, u32 size)
{
	const struct fyfb_size screen = fb->screen;
	struct fb_info *info = fb->info;
	u32 old = fb->mem.size;
	int ret;

	if (size == old)
		return 0;
	if (info->screen_size > size) {
		fyfb_err(fb, "the mode in use needs more than %u bytes\n", size);
		return -EBUSY;
	}

	mutex_lock(&info->mm_lock);
	if (atomic_read(&fb->maps)) {
		mutex_unlock(&info->mm_lock);
		fyfb_err(fb, "the memory is mapped, so it cannot be replaced\n");
		return -EBUSY;
	}
	fyfb_layer_off(fb);
	mem_free(fb);
	ret = mem_alloc(fb, size);
	if (ret) {
		fyfb_err(fb, "no memory for %u KB\n", size / SZ_1K);
		/* It was just freed, but others allocate too */
		if (mem_alloc(fb, old))
			fyfb_err(fb, "and the old memory is gone\n");
	}
	mem_publish(fb);
	mutex_unlock(&info->mm_lock);

	if (fyfb_layer_on(fb))
		fb->shown = false;
	if (fb->shown) {
		fb->shown = false;
		fyfb_show(fb, true);
	}
	fb->screen = screen;
	return ret;
}

/* ---- the module ---- */

static int __init parse_video(void)
{
	char *options, *rest, *opt;
	int ret = 0;

	options = kstrdup(video, GFP_KERNEL);
	if (!options)
		return -ENOMEM;
	rest = options;
	while ((opt = strsep(&rest, ","))) {
		u32 id, kb;
		char end;

		if (!*opt)
			continue;
		if (sscanf(opt, "vram%u_size:%u%c", &id, &kb, &end) != 2 || id >= FYFB_CNT) {
			pr_info("fyfb: unknown parameter: %s\n", opt);
			continue;
		}
		if (kb > SZ_1G / SZ_1K) {
			pr_err("fyfb: %s is too much\n", opt);
			ret = -EINVAL;
			break;
		}
		fyfbs[id].min_size = kb * SZ_1K;
	}
	kfree(options);
	return ret;
}

static void fyfb_remove(struct fyfb *fb)
{
	if (fb->info) {
		unregister_framebuffer(fb->info);
		fb_dealloc_cmap(&fb->info->cmap);
		framebuffer_release(fb->info);
		fb->info = NULL;
	}
	mem_free(fb);
}

static int __init fyfb_add(struct fyfb *fb)
{
	struct fb_info *info;
	struct fb_var_screeninfo *var;
	int ret;

	info = framebuffer_alloc(0, &fyfb_parent->dev);
	if (!info)
		return -ENOMEM;
	info->par = fb;
	fb->info = info;
	fb->buf_mode = FYFB_BUF_ONE;
	/* A device without memory is there, but useless, as with Molchip's */
	if (mem_alloc(fb, fb->min_size))
		pr_err("fyfb: no memory for fb%u, %u KB\n", fb->id, fb->min_size / SZ_1K);

	ret = fb_alloc_cmap(&info->cmap, 256, 0);
	if (ret)
		goto err;
	info->fbops = &fyfb_ops;
	strscpy(info->fix.id, "fyfb");
	info->fix.type = FB_TYPE_PACKED_PIXELS;
	info->fix.accel = FB_ACCEL_NONE;
	info->fix.xpanstep = 1;
	info->fix.ypanstep = 1;
	mem_publish(fb);

	var = &info->var;
	set_format(var, &formats[0]);
	var->height = -1;
	var->width = -1;
	var->vmode = FB_VMODE_NONINTERLACED;
	var->xres = first_width[fb->id];
	var->xres_virtual = var->xres;
	var->yres_virtual = fb->mem.size / (var->xres_virtual * 2);
	var->yres = min_t(u32, var->yres_virtual, FYFB_MAX_SIDE);
	fyfb_set_par(info);

	ret = register_framebuffer(info);
	if (!ret)
		return 0;
	pr_err("fyfb: cannot register fb%u: %d\n", fb->id, ret);
	fb_dealloc_cmap(&info->cmap);
err:
	framebuffer_release(info);
	fb->info = NULL;
	mem_free(fb);
	return ret;
}

static int mpp_init(void *data)
{
	return 0;
}

static void mpp_exit(void)
{
}

static u32 mpp_version(void)
{
	return FY_VERSION_MAGIC;
}

static struct fyfb_funcs {
	void (*buffer_done)(u32 dev, u32 gfx, u32 phys);
} fyfb_funcs = {
	.buffer_done = fyfb_buffer_done,
};

static struct umap_module fyfb_module = {
	.owner		= THIS_MODULE,
	.name		= "fyfb",
	.id		= FY_ID_FB,
	.init		= mpp_init,
	.exit		= mpp_exit,
	.ver_checker	= mpp_version,
	.export_funcs	= &fyfb_funcs,
};

static int __init fyfb_init(void)
{
	int i, ret = parse_video();

	if (ret)
		return ret;
	fyfb_parent = faux_device_create("fyfb", NULL, NULL);
	if (!fyfb_parent)
		return -ENODEV;
	ret = fyfb_surface_init(fbc);
	if (ret)
		goto err_parent;
	ret = -EBUSY;
	if (CMPI_RegisterModule(&fyfb_module))
		goto err_surface;
	for (i = 0; i < FYFB_CNT; i++) {
		ret = fyfb_add(&fyfbs[i]);
		if (ret)
			goto err_fbs;
	}
	ret = fyfb_umap_init();
	if (ret)
		goto err_fbs;
	return 0;

err_fbs:
	while (i--)
		fyfb_remove(&fyfbs[i]);
	CMPI_UnRegisterModule(FY_ID_FB);
err_surface:
	fyfb_surface_exit();
err_parent:
	faux_device_destroy(fyfb_parent);
	return ret;
}

static void __exit fyfb_exit(void)
{
	int i;

	fyfb_umap_exit();
	for (i = 0; i < FYFB_CNT; i++)
		fyfb_remove(&fyfbs[i]);
	CMPI_UnRegisterModule(FY_ID_FB);
	fyfb_surface_exit();
	faux_device_destroy(fyfb_parent);
}

module_init(fyfb_init);
module_exit(fyfb_exit);
MODULE_DESCRIPTION("Frame buffers for the graphics layers of Molchip FY01's display");
MODULE_LICENSE("GPL");
