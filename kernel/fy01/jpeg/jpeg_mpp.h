/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The MPP's side of the JPEG codec: the encoder's channels and the decoder's
 * calls. Molchip's published source has only the hardware layer below them;
 * this is new code with the interface of the jpeg.ko in the SDK, for libmpi.
 */
#ifndef __JPEG_MPP_H__
#define __JPEG_MPP_H__

#include <linux/fs.h>
#include <linux/poll.h>
#include <linux/seq_file.h>

#include "fybase.h"
#include "sys.h"
#include "video_frame.h"

#define FY_ID_JPEGE		11
#define JPEGE_MAX_CHN		32

#define jpeg_err(fmt, ...)	FY_LOG(FY_LOG_ERR, FY_ID_JPEGE, fmt, ##__VA_ARGS__)

/* jpege.c */
int jpege_register(u32 max_chn);
void jpege_unregister(void);
long jpege_ioctl(struct file *file, unsigned int cmd, unsigned long arg);
__poll_t jpege_poll(struct file *file, poll_table *wait);
void jpege_release(struct file *file);

/* jpegd.c */
#define JPEGD_IOC_ALLOC		_IOW('J', 0x33, struct jpegd_buffer)
#define JPEGD_IOC_FREE		_IOW('J', 0x34, struct jpegd_buffer)
#define JPEGD_IOC_GET_VBSOURCE	_IOR('J', 0x35, u32)
#define JPEGD_IOC_SET_VBSOURCE	_IOW('J', 0x36, u32)
#define JPEGD_IOC_DECODE	_IOWR('J', 0x37, struct jpegd_decode)

struct jpegd_buffer {
	u32 size;
	u32 phys;
	u32 base;
	u32 blk;
	s32 pool;
	char name[24];
};

struct jpegd_decode {
	u32 jpg_phys;
	u32 jpg_size;
	u32 luma_phys;
	u32 chroma_phys;
	u32 format;		/* JPEG_FMT_* */
	u32 timeout;		/* ms */
};

/* -ENOIOCTLCMD if the call is not one of the decoder's */
long jpegd_ioctl(struct file *file, unsigned int cmd, unsigned long arg);
void jpegd_exit(void);

/* mc_jpeg.c: how much of the media memory at phys belongs to one buffer */
u32 jpeg_media_room(u32 phys);

#endif
