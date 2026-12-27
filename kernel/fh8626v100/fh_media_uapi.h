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
 * The FH8852V201's encoder, one coded sequence per file. The size is rounded
 * up to 16x16; the parameter sets crop it. The 8x8 transform goes with
 * H.264's default scaling matrices and H.265 with its default lists.
 */
#define FH_VEU_H265		(1 << 0)
#define FH_VEU_CABAC		(1 << 1)	/* H.264 */
#define FH_VEU_8X8		(1 << 2)	/* H.264, with CABAC */
/*
 * The IDR picture stays a long-term reference, and the blocks the background
 * model takes for background get a coarser QP. The parameter sets have to
 * allow two references: max_num_ref_frames, or long-term pictures.
 */
#define FH_VEU_SMART		(1 << 3)

struct fh_veu_config {
	__u32 width;
	__u32 height;
	__u32 flags;
	__u32 stream_size;
	__u32 stream_addr;	/* out: for mmap() */
};

/*
 * One picture, a single slice, with the engine's own slice header: frame_num
 * and pic_order_cnt_lsb of 16 bits, one reference, no parameter set but the
 * first. An IDR picture brings the parameter sets, start codes included. The
 * stream buffer holds them, then zeros, then the slice.
 *
 * A key picture, of FH_VEU_SMART, refers to the IDR picture alone.
 */
#define FH_VEU_IDR		1
#define FH_VEU_KEY		2

struct fh_veu_frame {
	__u32 luma;		/* 1 KiB aligned */
	__u32 chroma;		/* CbCr interleaved */
	__u32 stride;		/* a multiple of 16 */
	__u8 idr;		/* FH_VEU_IDR, FH_VEU_KEY or 0 */
	__u8 qp;
	__u16 header_len;
	__u8 header[128];
	__u32 offset;		/* out: of the slice's start code */
	__u32 bytes;		/* out: from there on */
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

/*
 * A bitmap over the input, so in every channel: ARGB1555, lines of width * 2
 * bytes. The top bit shows a pixel, with the alpha given. The place is that
 * in a picture of pic_width x pic_height, stretched over the input; the
 * bitmap is not stretched. No width turns it off. It is copied: a change to
 * the bitmap alone shows from one picture to the next.
 *
 * FH8852V201: one more for each channel, over that channel alone.
 */
struct fh_vpu_osd {
	__u32 width;		/* even, as x and y are */
	__u32 height;
	__u32 x;
	__u32 y;
	__u32 pic_width;
	__u32 pic_height;
	__u32 alpha;		/* 0-255 */
	__u32 channel;		/* 0: the input, else the channel + 1 */
	__u64 data;		/* pointer */
};

/*
 * The mean luma of 8x8 blocks, a byte each, as it is now: of channel 0, on
 * FH8852V201 of the input
 */
struct fh_vpu_mean {
	__u32 size;		/* of the memory at data */
	__u32 width;		/* out: in blocks */
	__u32 height;		/* out */
	__u32 sequence;		/* out: counts the pictures */
	__u64 data;		/* pointer */
};

/*
 * The background model over those means, a few times a second. The height is
 * rounded up to 8. It takes 17 bytes a block. No width stops it.
 */
struct fh_bgm_config {
	__u32 width;		/* in blocks, a multiple of 8 */
	__u32 height;
};

struct fh_bgm_result {
	__u32 size;		/* of the memory at data, 0 for none */
	__u32 width;		/* out */
	__u32 height;		/* out */
	__u32 pictures;		/* out: since the start */
	__u32 foreground;	/* out: blocks */
	__u32 changed;		/* out: blocks, against the last picture */
	__u64 data;		/* pointer: 1 for a block in the foreground */
};

/* FH8852V201: -ENODATA without a result of the last half a second */
struct fh_bgm_state {
	__u32 pictures;		/* since the start */
	__u32 foreground;	/* blocks */
	__u32 changed;		/* blocks, against the last picture */
	__u32 background;	/* counts the pictures taken for background */
};

#define FH_MEDIA_ALLOC		_IOWR('F', 0x00, struct fh_media_buf)
#define FH_ENC_CONFIG		_IOWR('F', 0x10, struct fh_enc_config)
#define FH_ENC_PICTURE		_IOWR('F', 0x11, struct fh_enc_frame)
#define FH_VEU_CONFIG		_IOWR('F', 0x12, struct fh_veu_config)
#define FH_VEU_PICTURE		_IOWR('F', 0x13, struct fh_veu_frame)
#define FH_JPEG_CONFIG		_IOWR('F', 0x18, struct fh_jpeg_config)
#define FH_JPEG_PICTURE		_IOWR('F', 0x19, struct fh_jpeg_frame)
#define FH_CSI_CLOCK		_IOW('F', 0x20, __u32)
#define FH_CSI_START		_IOW('F', 0x21, struct fh_csi_config)
#define FH_CSI_STOP		_IO('F', 0x22)
#define FH_ISP_START		_IO('F', 0x23)
#define FH_ISP_STOP		_IO('F', 0x24)
#define FH_ISP_WAIT		_IOWR('F', 0x25, struct fh_isp_event)
/*
 * FH8852V201: resets the image processor to a neutral picture unless it is
 * fresh from a reset. FH_ISP_START keeps what is written to the registers
 * between the two. -EINVAL before FH_VPU_INPUT.
 */
#define FH_ISP_PREPARE		_IO('F', 0x26)
/*
 * FH8852V201: the noise filters and the other blocks that are on. What they
 * are to be comes from FH_ISP_SET_FILTERS and is the file's; the module's
 * parameters go before it. The temporal filter is bypassed for the first
 * pictures, and FH_ISP_NR_PICTURES after it has been switched its register is
 * the caller's.
 */
#define FH_ISP_NR_SPATIAL	(1 << 0)
#define FH_ISP_NR_TEMPORAL	(1 << 1)
#define FH_ISP_NR_PICTURES	6
#define FH_ISP_TONE_MAPPING	(1 << 2)
#define FH_ISP_SHARPENING	(1 << 3)
#define FH_ISP_DEAD_PIXELS	(1 << 4)
#define FH_ISP_FILTERS_ALL	0x1f
/* Out: all the spatial filters, by the module's parameter */
#define FH_ISP_NR_SPATIAL_ALL	(1 << 5)
/* Out of FH_ISP_SET_FILTERS: nothing has changed, it takes a stop and start */
#define FH_ISP_FILTERS_RESTART	(1U << 31)
#define FH_ISP_FILTERS		_IOR('F', 0x27, __u32)
/*
 * In: the ones wanted; out: the ones on. While pictures run -ENOMEM if one
 * has no memory, which changes nothing; otherwise from FH_ISP_PREPARE on.
 */
#define FH_ISP_SET_FILTERS	_IOWR('F', 0x28, __u32)
#define FH_VPU_INPUT		_IOW('F', 0x30, struct fh_vpu_input)
#define FH_VPU_CHANNEL		_IOWR('F', 0x31, struct fh_vpu_channel)
#define FH_VPU_GET		_IOWR('F', 0x32, struct fh_vpu_frame)
#define FH_VPU_PUT		_IOW('F', 0x33, struct fh_vpu_frame)
#define FH_VPU_OSD		_IOW('F', 0x34, struct fh_vpu_osd)
#define FH_VPU_MEAN		_IOWR('F', 0x35, struct fh_vpu_mean)
#define FH_BGM_CONFIG		_IOW('F', 0x38, struct fh_bgm_config)
#define FH_BGM_RESULT		_IOWR('F', 0x39, struct fh_bgm_result)
#define FH_BGM_STATE		_IOR('F', 0x3a, struct fh_bgm_state)

#endif
