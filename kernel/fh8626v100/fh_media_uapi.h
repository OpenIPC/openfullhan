/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
/*
 * /dev/fh_media, the FH8626V100 media blocks
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef FH_MEDIA_UAPI_H
#define FH_MEDIA_UAPI_H

#include <linux/ioctl.h>
#include <linux/types.h>

/*
 * Memory the blocks can reach. It belongs to the file it was allocated
 * through and goes away with it; mmap() takes its address as the offset.
 */
struct fh_media_buf {
	__u32 size;
	__u32 addr;
};

/* One coded sequence per file. The size is rounded up to 32x16. */
struct fh_enc_config {
	__u32 width;
	__u32 height;
	__u32 stream_size;
	__u32 stream_addr;	/* out: for mmap() */
};

/*
 * One picture, a single slice. The caller writes the parameter sets and the
 * slice header, whole bytes of it; the engine appends the slice data and
 * escapes both. The NAL unit starts FH_ENC_NAL_OFFSET into the stream
 * buffer with a four-byte start code.
 */
#define FH_ENC_NAL_OFFSET	11

struct fh_enc_frame {
	__u32 luma;		/* 1 KiB aligned, stride = coded width */
	__u32 chroma;		/* CbCr interleaved */
	__u8 idr;
	__u8 qp;
	__u8 level;
	__u8 header_len;
	__u16 frame_num;
	__u16 idr_pic_id;
	__u8 header[32];
	__u32 bytes;		/* out: from the start code on */
	__u32 busy_us;		/* out */
};

#define FH_MEDIA_ALLOC		_IOWR('F', 0x00, struct fh_media_buf)
#define FH_ENC_CONFIG		_IOWR('F', 0x10, struct fh_enc_config)
#define FH_ENC_FRAME		_IOWR('F', 0x11, struct fh_enc_frame)

#endif
