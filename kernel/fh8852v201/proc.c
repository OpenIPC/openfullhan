// SPDX-License-Identifier: GPL-2.0-only
/*
 * /proc/driver/{vmm,vpu,enc,bgm}, where programs built for the SDK look for
 * its modules
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include "fh_media.h"

static int fh_proc_vmm_show(struct seq_file *s, void *v)
{
	struct fh_media *media = s->private;
	unsigned long total = media->pool.size / SZ_1K, used = 0;
	phys_addr_t end = media->pool.base + media->pool.size;
	struct fh_media_mem *mem;
	unsigned int i = 0;

	/* The SDK's own wording: programs take the size from it */
	seq_printf(s, "VMM ZONE:  phys(%pa~%pa), size: %luKB,\tname: \"%s\"\n",
		   &media->pool.base, &end, total, "anonymous");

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
	seq_puts(s, "H.264, H.265, JPEG\n");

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
		if (!strncmp(cmd, *commands, strlen(*commands)))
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
	return single_open(filp, fh_proc_vpu_show, PDE_DATA(inode));
}

static int fh_proc_enc_open(struct inode *inode, struct file *filp)
{
	return single_open(filp, fh_proc_enc_show, PDE_DATA(inode));
}

static const struct file_operations fh_proc_vpu_ops = {
	.open = fh_proc_vpu_open,
	.read = seq_read,
	.llseek = seq_lseek,
	.write = fh_proc_vpu_write,
	.release = single_release,
};

static const struct file_operations fh_proc_enc_ops = {
	.open = fh_proc_enc_open,
	.read = seq_read,
	.llseek = seq_lseek,
	.write = fh_proc_enc_write,
	.release = single_release,
};

static int fh_proc_vmm_open(struct inode *inode, struct file *filp)
{
	return single_open(filp, fh_proc_vmm_show, PDE_DATA(inode));
}

static int fh_proc_bgm_open(struct inode *inode, struct file *filp)
{
	return single_open(filp, fh_proc_bgm_show, PDE_DATA(inode));
}

static const struct file_operations fh_proc_vmm_ops = {
	.open = fh_proc_vmm_open,
	.read = seq_read,
	.llseek = seq_lseek,
	.release = single_release,
};

static const struct file_operations fh_proc_bgm_ops = {
	.open = fh_proc_bgm_open,
	.read = seq_read,
	.llseek = seq_lseek,
	.release = single_release,
};

int fh_proc_probe(struct fh_media *media)
{
	if (proc_create_data("driver/vmm", 0444, NULL, &fh_proc_vmm_ops,
			     media) &&
	    proc_create_data("driver/vpu", 0644, NULL, &fh_proc_vpu_ops,
			     media) &&
	    proc_create_data("driver/enc", 0644, NULL, &fh_proc_enc_ops,
			     media) &&
	    proc_create_data("driver/bgm", 0444, NULL, &fh_proc_bgm_ops,
			     media))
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
