/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef FH_MEDIA_H
#define FH_MEDIA_H

#include <linux/device.h>
#include <linux/kref.h>
#include <linux/list.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>

#include "fh_media_uapi.h"

struct fh_bgm;
struct fh_enc;
struct fh_enc_ctx;
struct fh_isp;
struct fh_jpeg;
struct fh_vpu;
struct seq_file;

struct fh_media {
	struct device *dev;
	struct miscdevice misc;
	struct fh_enc *enc;
	struct fh_isp *isp;
	struct fh_vpu *vpu;
	struct fh_jpeg *jpeg;
	struct fh_bgm *bgm;	/* NULL without one */
	/* The buffers of every file */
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
	struct fh_enc_ctx *enc;
	struct fh_media_mem *jpeg;
};

struct fh_media_mem *fh_media_alloc(struct fh_media_file *file, size_t size);
struct fh_media_mem *fh_media_get(struct fh_media *media, u32 addr,
				  size_t size);
void fh_media_put(struct fh_media_mem *mem);

int fh_enc_probe(struct fh_media *media, struct platform_device *pdev);
void fh_enc_remove(struct fh_media *media);
long fh_enc_ioctl(struct fh_media_file *file, unsigned int cmd,
		  void __user *arg);
void fh_enc_release(struct fh_media_file *file);

int fh_jpeg_probe(struct fh_media *media, struct platform_device *pdev);
void fh_jpeg_remove(struct fh_media *media);
long fh_jpeg_ioctl(struct fh_media_file *file, unsigned int cmd,
		   void __user *arg);
void fh_jpeg_release(struct fh_media_file *file);

int fh_isp_probe(struct fh_media *media, struct platform_device *pdev);
void fh_isp_remove(struct fh_media *media);
long fh_isp_ioctl(struct fh_media_file *file, unsigned int cmd,
		  void __user *arg);
void fh_isp_release(struct fh_media_file *file);
void __iomem *fh_isp_regs(struct fh_isp *isp);

int fh_vpu_probe(struct fh_media *media);
void fh_vpu_remove(struct fh_media *media);
long fh_vpu_ioctl(struct fh_media_file *file, unsigned int cmd,
		  void __user *arg);
void fh_vpu_release(struct fh_media_file *file);
int fh_vpu_resume(struct fh_vpu *vpu);
void fh_vpu_suspend(struct fh_vpu *vpu);
void fh_vpu_irq(struct fh_vpu *vpu, bool start, bool end);
int fh_vpu_means(struct fh_vpu *vpu, u8 *dst, unsigned int width,
		 unsigned int height);
void fh_vpu_show(struct fh_vpu *vpu, struct seq_file *s);

int fh_bgm_probe(struct fh_media *media, struct platform_device *pdev);
void fh_bgm_remove(struct fh_media *media);
long fh_bgm_ioctl(struct fh_media_file *file, unsigned int cmd,
		  void __user *arg);
void fh_bgm_release(struct fh_media_file *file);
void fh_bgm_show(struct fh_bgm *bgm, struct seq_file *s);

int fh_proc_probe(struct fh_media *media);
void fh_proc_remove(struct fh_media *media);

#endif
