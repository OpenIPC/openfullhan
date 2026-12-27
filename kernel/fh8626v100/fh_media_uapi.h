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

/*
 * JPEG files. The engine codes whole blocks of 16x16 and writes that size
 * into SOF0: the caller puts the picture's own there. The quantisers are in
 * zigzag order, luma first.
 */
#define FH_JPEG_MAX_SIZE	4096

struct fh_jpeg_config {
	__u32 stream_size;
	__u32 stream_addr;	/* out: for mmap() */
};

struct fh_jpeg_frame {
	__u32 luma;		/* 64 byte aligned */
	__u32 chroma;		/* CbCr interleaved */
	__u32 stride;		/* a multiple of 16 */
	__u32 width;
	__u32 height;
	__u32 rotate;		/* quarter turns clockwise */
	__u8 quant[128];
	__u32 bytes;		/* out */
	__u32 busy_us;		/* out */
};

/*
 * The sensor's receiver. The rate range is the D-PHY's code for the lanes'
 * bit rate; the clock is the sensor's input clock, 0 to stop it.
 */
struct fh_csi_config {
	__u32 lanes;
	__u32 rate_range;
};

/*
 * The image processor's registers are the caller's to set, through mmap()
 * at FH_ISP_REGS, except those listed here, which belong to the driver:
 * 0x04, 0x08, 0x18, 0x2c, 0x68 and the scaler's 0x600-0xa00 and 0x1600 on.
 * A stop turns off the temporal filter and the statistics, which write to
 * the caller's memory.
 */
#define FH_ISP_REGS		0xe8400000
#define FH_ISP_REGS_SIZE	0x4000

/*
 * Waits for the number of picture starts, or of picture ends, to differ from
 * since. Registers written after an end apply to the whole of the next
 * picture.
 */
#define FH_ISP_WAIT_START	0
#define FH_ISP_WAIT_END		1

struct fh_isp_event {
	__u32 what;
	__u32 since;
	__u32 timeout_ms;
	__u32 starts;		/* out */
	__u32 ends;		/* out */
	__u32 overflows;	/* out */
};

struct fh_vpu_input {
	__u32 width;
	__u32 height;
};

/*
 * Channels 0 and 1 scale the input, 2 scales what 1 gives. NV12, the width
 * a multiple of 16. The lines are padded to 32 bytes and the luma to 16
 * rows, as the encoder reads them. No buffers closes the channel.
 */
#define FH_VPU_CHANNELS		3
#define FH_VPU_MIN_BUFFERS	3
#define FH_VPU_MAX_BUFFERS	8

struct fh_vpu_channel {
	__u32 channel;
	__u32 width;
	__u32 height;
	__u32 buffers;
	__u32 stride;		/* out */
	__u32 size;		/* out: of a buffer, for mmap() */
};

struct fh_vpu_frame {
	__u32 channel;
	__u32 timeout_ms;
	__u32 luma;		/* out; in when it is given back */
	__u32 chroma;		/* out */
	__u64 time_us;		/* out: CLOCK_MONOTONIC */
	__u32 sequence;		/* out: counts the dropped ones too */
	__u32 reserved;
};

#define FH_MEDIA_ALLOC		_IOWR('F', 0x00, struct fh_media_buf)
#define FH_ENC_CONFIG		_IOWR('F', 0x10, struct fh_enc_config)
#define FH_ENC_PICTURE		_IOWR('F', 0x11, struct fh_enc_frame)
#define FH_JPEG_CONFIG		_IOWR('F', 0x18, struct fh_jpeg_config)
#define FH_JPEG_PICTURE		_IOWR('F', 0x19, struct fh_jpeg_frame)
#define FH_CSI_CLOCK		_IOW('F', 0x20, __u32)
#define FH_CSI_START		_IOW('F', 0x21, struct fh_csi_config)
#define FH_CSI_STOP		_IO('F', 0x22)
#define FH_ISP_START		_IO('F', 0x23)
#define FH_ISP_STOP		_IO('F', 0x24)
#define FH_ISP_WAIT		_IOWR('F', 0x25, struct fh_isp_event)
#define FH_VPU_INPUT		_IOW('F', 0x30, struct fh_vpu_input)
#define FH_VPU_CHANNEL		_IOWR('F', 0x31, struct fh_vpu_channel)
#define FH_VPU_GET		_IOWR('F', 0x32, struct fh_vpu_frame)
#define FH_VPU_PUT		_IOW('F', 0x33, struct fh_vpu_frame)

#endif
