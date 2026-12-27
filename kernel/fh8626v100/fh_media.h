/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef FH_MEDIA_H
#define FH_MEDIA_H

#include <linux/device.h>
#include <linux/list.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>

#include "fh_media_uapi.h"

struct fh_enc;
struct fh_enc_ctx;

struct fh_media {
	struct device *dev;
	struct miscdevice misc;
	struct fh_enc *enc;
	/* The buffers of every file */
	struct mutex lock;
	struct list_head bufs;
};

struct fh_media_mem {
	struct list_head node;
	struct fh_media_file *owner;
	void *cpu;
	dma_addr_t dma;
	size_t size;
};

struct fh_media_file {
	struct fh_media *media;
	struct mutex lock;
	struct fh_enc_ctx *enc;
};

struct fh_media_mem *fh_media_alloc(struct fh_media_file *file, size_t size);
void fh_media_free(struct fh_media *media, struct fh_media_mem *mem);
bool fh_media_owns(struct fh_media *media, u32 addr, size_t size);

int fh_enc_probe(struct fh_media *media, struct platform_device *pdev);
void fh_enc_remove(struct fh_media *media);
long fh_enc_ioctl(struct fh_media_file *file, unsigned int cmd,
		  void __user *arg);
void fh_enc_release(struct fh_media_file *file);

#endif
