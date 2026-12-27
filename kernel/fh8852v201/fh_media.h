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

struct seq_file;
struct fh_arc;
struct fh_audio;
struct fh_bgm;
struct fh_enc;
struct fh_enc_ctx;
struct fh_isp;
struct fh_jpeg;
struct fh_vpu;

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
	struct fh_isp *isp;
	struct fh_vpu *vpu;
	struct fh_bgm *bgm;
	struct fh_jpeg *jpeg;
	struct fh_arc *arc;
	struct fh_audio *audio;
	struct fh_enc *enc;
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
	struct fh_enc_ctx *enc;
};

struct fh_media_mem *fh_media_alloc(struct fh_media_file *file, size_t size);
struct fh_media_mem *fh_media_alloc_driver(struct fh_media *media,
					   size_t size);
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

int fh_isp_probe(struct fh_media *media, struct platform_device *pdev);
void fh_isp_remove(struct fh_media *media);
long fh_isp_ioctl(struct fh_media_file *file, unsigned int cmd,
		  void __user *arg);
void fh_isp_release(struct fh_media_file *file);
void fh_isp_halt(struct fh_isp *isp);
void __iomem *fh_isp_regs(struct fh_isp *isp);
int fh_isp_prepare(struct fh_isp *isp, unsigned int width,
		   unsigned int height);
void fh_isp_unprepare(struct fh_isp *isp);

int fh_vpu_probe(struct fh_media *media);
long fh_vpu_ioctl(struct fh_media_file *file, unsigned int cmd,
		  void __user *arg);
void fh_vpu_release(struct fh_media_file *file);
int fh_vpu_prepare(struct fh_vpu *vpu);
int fh_vpu_reset_input(struct fh_vpu *vpu);
void fh_vpu_forget(struct fh_vpu *vpu, bool all);
int fh_vpu_resume(struct fh_vpu *vpu);
void fh_vpu_suspend(struct fh_vpu *vpu);
void fh_vpu_picture_end(struct fh_vpu *vpu);

/* The mean luma of the input's 8x8 blocks, for the last picture and the one before */
struct fh_vpu_means {
	unsigned int width;	/* a multiple of 8 */
	unsigned int height;	/* even */
	size_t size;
	dma_addr_t dma[2];
	const u8 *cpu;
};

int fh_vpu_means(struct fh_vpu *vpu, struct fh_vpu_means *means);

int fh_bgm_probe(struct fh_media *media, struct platform_device *pdev);
void fh_bgm_remove(struct fh_media *media);
long fh_bgm_ioctl(struct fh_media_file *file, unsigned int cmd,
		  void __user *arg);
void fh_bgm_release(struct fh_media_file *file);
void fh_bgm_picture_end(struct fh_bgm *bgm);
int fh_bgm_confidence(struct fh_bgm *bgm, u8 *map, unsigned int stride,
		      unsigned int cols, unsigned int rows);

int fh_arc_probe(struct fh_media *media, struct platform_device *pdev);
int fh_arc_start(struct fh_arc *arc);
void fh_arc_stop(struct fh_arc *arc);
int fh_arc_call(struct fh_arc *arc, u32 cmd, const u32 *data, u32 size);
int fh_arc_rpc(struct fh_arc *arc, const u32 *msg, u32 size, u32 *reply,
	       u32 reply_size, bool killable);
u32 fh_arc_starts(struct fh_arc *arc);
void __iomem *fh_arc_mem(struct fh_arc *arc, u32 addr, u32 size);
void fh_arc_on_ready(struct fh_arc *arc, void (*ready)(void *), void *data);

int fh_audio_probe(struct fh_media *media, struct platform_device *pdev);
void fh_audio_remove(struct fh_media *media);

int fh_proc_probe(struct fh_media *media);
void fh_proc_remove(struct fh_media *media);
void fh_vpu_show(struct fh_vpu *vpu, struct seq_file *s);
void fh_bgm_show(struct fh_bgm *bgm, struct seq_file *s);

int fh_enc_probe(struct fh_media *media, struct platform_device *pdev);
void fh_enc_remove(struct fh_media *media);
long fh_enc_ioctl(struct fh_media_file *file, unsigned int cmd,
		  void __user *arg);
void fh_enc_release(struct fh_media_file *file);

#endif
