/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef FH8852V201_MEDIA_H
#define FH8852V201_MEDIA_H

#include <linux/bitmap.h>
#include <linux/clk.h>
#include <linux/device.h>
#include <linux/kref.h>
#include <linux/list.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>

#include "fh_media_uapi.h"

struct fh_jpeg;

/* The DDR between the kernel's memory and the ARC's */
struct fh_media_pool {
	phys_addr_t base;
	size_t size;
	void *cpu;
	unsigned long *map;
};

struct fh_media {
	struct device *dev;
	struct miscdevice misc;
	struct fh_jpeg *jpeg;
	struct fh_media_pool pool;
	/* The pool and the buffers of every file */
	struct mutex lock;
	struct list_head bufs;
};

struct fh_media_mem {
	struct list_head node;
	struct kref ref;
	struct fh_media *media;
	struct fh_media_file *owner;
	void *cpu;
	dma_addr_t dma;
	size_t size;
};

struct fh_media_file {
	struct fh_media *media;
	struct mutex lock;
	struct fh_media_mem *jpeg;
};

struct fh_media_mem *fh_media_alloc(struct fh_media_file *file, size_t size);
struct fh_media_mem *fh_media_get(struct fh_media *media, u32 addr,
				  size_t size);
void fh_media_put(struct fh_media_mem *mem);

int fh_media_clocks_on(struct device *dev, struct clk **clks,
		       const char *const *names, unsigned int count);
void fh_media_clocks_off(struct clk **clks, unsigned int count);

int fh_jpeg_probe(struct fh_media *media, struct platform_device *pdev);
void fh_jpeg_remove(struct fh_media *media);
long fh_jpeg_ioctl(struct fh_media_file *file, unsigned int cmd,
		   void __user *arg);
void fh_jpeg_release(struct fh_media_file *file);

#endif
