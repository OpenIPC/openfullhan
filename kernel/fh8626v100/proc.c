// SPDX-License-Identifier: GPL-2.0-only
/*
 * /proc/driver/{vmm,vpu,enc,bgm}, where programs built for the SDK look for
 * its modules
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include "fh_media.h"

static int fh_proc_vmm_show(struct seq_file *s, void *v)
{
	struct fh_media *media = s->private;
	unsigned long total = 0, used = 0;
	struct reserved_mem *pool = NULL;
	struct fh_media_mem *mem;
	struct device_node *np;
	unsigned int i = 0;

	np = of_parse_phandle(media->dev->of_node, "memory-region", 0);
	if (np)
		pool = of_reserved_mem_lookup(np);
	of_node_put(np);
	/* The SDK's own wording: programs take the size from it */
	if (pool) {
		total = pool->size / SZ_1K;
		seq_printf(s, "VMM ZONE:  phys(%pa~0x%08llx), size: %luKB,\tname: \"%s\"\n",
			   &pool->base, (u64)pool->base + pool->size, total,
			   pool->name);
	}

	mutex_lock(&media->lock);
	list_for_each_entry(mem, &media->bufs, node) {
		seq_printf(s, "  BLOCK%02u:  phys(%pad), size: %zuKB\n", i++,
			   &mem->dma, mem->size / SZ_1K);
		used += mem->size / SZ_1K;
	}
	mutex_unlock(&media->lock);
	seq_printf(s, "total %luKB, used %luKB, %u blocks\n", total, used, i);

	return 0;
}

static int fh_proc_vpu_show(struct seq_file *s, void *v)
{
	struct fh_media *media = s->private;

	fh_vpu_show(media->vpu, s);

	return 0;
}

static int fh_proc_enc_show(struct seq_file *s, void *v)
{
	seq_puts(s, "H.264, JPEG\n");

	return 0;
}

static int fh_proc_bgm_show(struct seq_file *s, void *v)
{
	struct fh_media *media = s->private;

	fh_bgm_show(media->bgm, s);

	return 0;
}

/*
 * The SDK is told its buffer sizes and the like here. The driver goes by
 * what it is asked for through the device: there is nothing to set.
 */
static ssize_t fh_proc_write(const char __user *data, size_t len,
			     const char *const *commands)
{
	char cmd[8] = {};

	if (copy_from_user(cmd, data, min(len, sizeof(cmd) - 1)))
		return -EFAULT;
	for (; *commands; commands++)
		if (str_has_prefix(cmd, *commands))
			return len;

	return -EINVAL;
}

static ssize_t fh_proc_vpu_write(struct file *filp, const char __user *data,
				 size_t len, loff_t *pos)
{
	static const char *const commands[] = { "vi_", "cap_", "buf_", NULL };

	return fh_proc_write(data, len, commands);
}

static ssize_t fh_proc_enc_write(struct file *filp, const char __user *data,
				 size_t len, loff_t *pos)
{
	static const char *const commands[] = { "depri_", NULL };

	return fh_proc_write(data, len, commands);
}

static int fh_proc_vpu_open(struct inode *inode, struct file *filp)
{
	return single_open(filp, fh_proc_vpu_show, pde_data(inode));
}

static int fh_proc_enc_open(struct inode *inode, struct file *filp)
{
	return single_open(filp, fh_proc_enc_show, pde_data(inode));
}

static const struct proc_ops fh_proc_vpu_ops = {
	.proc_open = fh_proc_vpu_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_write = fh_proc_vpu_write,
	.proc_release = single_release,
};

static const struct proc_ops fh_proc_enc_ops = {
	.proc_open = fh_proc_enc_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_write = fh_proc_enc_write,
	.proc_release = single_release,
};

int fh_proc_probe(struct fh_media *media)
{
	if (proc_create_single_data("driver/vmm", 0444, NULL,
				    fh_proc_vmm_show, media) &&
	    proc_create_data("driver/vpu", 0644, NULL, &fh_proc_vpu_ops,
			     media) &&
	    proc_create_data("driver/enc", 0644, NULL, &fh_proc_enc_ops,
			     media) &&
	    (!media->bgm ||
	     proc_create_single_data("driver/bgm", 0444, NULL,
				     fh_proc_bgm_show, media)))
		return 0;

	fh_proc_remove(media);

	return -ENOMEM;
}

void fh_proc_remove(struct fh_media *media)
{
	remove_proc_subtree("driver/vmm", NULL);
	remove_proc_subtree("driver/vpu", NULL);
	remove_proc_subtree("driver/enc", NULL);
	remove_proc_subtree("driver/bgm", NULL);
}
