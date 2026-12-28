// SPDX-License-Identifier: GPL-2.0
/*
 * /proc/umap/fyfb0 to fyfb3, in Molchip's layout.
 *
 * Writing "fbId=N setAlp=A" to fyfb0 gives fbN the global alpha A, and
 * "fbId=N setX=X setY=Y" moves it, while an application has it open.
 */
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include "fyfb.h"

static const char *on_off(bool on)
{
	return on ? "ON" : "OFF";
}

static int umap_show(struct seq_file *m, void *v)
{
	const struct cmpi_proc_item *item = m->private;
	const struct fyfb *fb = item->data;
	struct fb_info *info = fb->info;
	const struct fb_var_screeninfo *var = &info->var;
	u32 i, phys;
	bool busy;

	lock_fb_info(info);
	seq_printf(m, "[FYFB%u]\n", fb->id);
	seq_printf(m, "   Layer Name                 : layer_%u\n", fb->gfx);
	seq_printf(m, "   Show state                 : %s\n", on_off(fb->shown));
	seq_printf(m, "   Start position             : (%d, %d)\n", fb->pos.x, fb->pos.y);
	seq_puts(m, "   Hardware Scale             : Unsupport\n");
	seq_printf(m, "   ColorFormat                : %s\n",
		   var->bits_per_pixel == 32 ? "ARGB8888" :
		   var->transp.length == 4 ? "ARGB4444" : "ARGB1555");
	seq_printf(m, "   Alpha Enable               : %s\n", on_off(fb->alpha.enable));
	seq_printf(m, "   AlphaChannel Enable        : %s\n", on_off(fb->alpha.map_enable));
	seq_printf(m, "   Alpha0, Alpha1             : %u, %u\n", fb->alpha.alpha0,
		   fb->alpha.alpha1);
	seq_printf(m, "   Alpha Global               : %u\n", fb->alpha.global);
	seq_printf(m, "   Colorkey Enable            : %s\n", on_off(fb->key_enable));
	seq_printf(m, "   Colorkey value             : 0x%x\n", fb->key);
	seq_puts(m, "   Deflicker Mode             : NONE\n");
	seq_puts(m, "   Deflicker Level            : NONE\n");
	if (fb->reversed)
		seq_puts(m, "   Reverse                    : ON\n");
	seq_printf(m, "   IsCompress                 : %s\n", fb->compress ? "YES" : "NO");
	for (i = 0; fb->compress && fyfb_fbc_info(i, &phys, &busy); i++)
		seq_printf(m, "       +-- Buf%u               : 0x%x(%c)\n", i, phys,
			   busy ? 'B' : 'F');
	seq_printf(m, "   fix.smem_start             : 0x%lx\n", info->fix.smem_start);
	seq_printf(m, "   fix.line_length            : %u\n", info->fix.line_length);
	seq_printf(m, "   Mem Size                   : %uKB\n", fb->mem.size >> 10);
	seq_printf(m, "   xres, yres                 : (%u, %u)\n", var->xres, var->yres);
	seq_printf(m, "   xres_virtual, yres_virtual : (%u, %u)\n", var->xres_virtual,
		   var->yres_virtual);
	seq_printf(m, "   xoffset, yoffset           : (%u, %u)\n", var->xoffset, var->yoffset);
	seq_printf(m, "   Display Buffer Mode        : %s\n",
		   fb->buf_mode == FYFB_BUF_ONE ? "SINGLE" : "DOUBLE");
	unlock_fb_info(info);
	return 0;
}

static bool get_number(const char *buf, const char *name, int *val)
{
	const char *p = strstr(buf, name);

	return p && sscanf(p + strlen(name), "%d", val) == 1;
}

static ssize_t umap_write(struct file *file, const char __user *user, size_t len, loff_t *ppos)
{
	struct fyfb_point pos;
	struct fyfb *fb;
	int id, alpha;
	char buf[64];
	bool move;

	if (!len || len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, user, len))
		return -EFAULT;
	buf[len] = 0;
	if (!get_number(buf, "fbId=", &id) || id < 0 || id >= FYFB_CNT)
		return -EINVAL;
	fb = &fyfbs[id];

	lock_fb_info(fb->info);
	if (!fb->vo) {
		unlock_fb_info(fb->info);
		return -ENODEV;
	}
	if (get_number(buf, "setAlp=", &alpha)) {
		const struct fyfb_alpha a = {
			.enable = 1,
			.map_enable = 1,
			.alpha1 = FYFB_ALPHA_MAX,
			.global = clamp(alpha, 0, FYFB_ALPHA_MAX),
		};

		fyfb_apply_alpha(fb, &a);
	}
	pos = fb->pos;
	move = get_number(buf, "setX=", &pos.x);
	move |= get_number(buf, "setY=", &pos.y);
	if (move)
		fyfb_apply_pos(fb, &pos);
	unlock_fb_info(fb->info);
	return len;
}

static const char * const names[FYFB_CNT] = { "fyfb0", "fyfb1", "fyfb2", "fyfb3" };

int fyfb_umap_init(void)
{
	struct cmpi_proc_item *item;
	int i;

	for (i = 0; i < FYFB_CNT; i++) {
		item = CMPI_CreateProc(names[i], umap_show, &fyfbs[i]);
		if (!item) {
			while (i--)
				CMPI_RemoveProc(names[i]);
			return -ENOMEM;
		}
		if (!i)
			item->write = umap_write;
	}
	return 0;
}

void fyfb_umap_exit(void)
{
	int i;

	for (i = 0; i < FYFB_CNT; i++)
		CMPI_RemoveProc(names[i]);
}
