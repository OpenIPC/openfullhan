/* SPDX-License-Identifier: GPL-2.0 */
/* The picture that the MPP's modules pass on: the SDK's VIDEO_FRAME_INFO_S */
#ifndef __FY_VIDEO_FRAME_H__
#define __FY_VIDEO_FRAME_H__

#include <linux/build_bug.h>
#include <linux/types.h>

/* PIXEL_FORMAT_E */
#define PIXEL_FORMAT_YUV_SEMIPLANAR_420	0x17
#define PIXEL_FORMAT_YUV_420_BLOCK	0x2c	/* the decoder's own layout */

/* VIDEO_FORMAT_E */
#define VIDEO_FORMAT_BUTT		3

/* COMPRESS_MODE_E, those of the tiles */
#define COMPRESS_MODE_NONE		0
#define COMPRESS_MODE_TILE_192		8
#define COMPRESS_MODE_TILE_224		12
#define COMPRESS_MODE_TILE_256		13

/* The types of data that SYS_BIND_SendData() gives with a picture */
#define MPP_DATA_VDEC_FRAME		2
#define MPP_DATA_VPSS_FRAME		3

struct video_frame_info {
	u32 width;
	u32 height;
	u32 field;
	u32 pixel_format;
	u32 video_format;
	u32 compress_mode;

	u32 phys[3];
	u32 virt[3];
	u32 stride[3];

	u32 header_phys[3];
	u32 header_virt[3];
	u32 header_stride[3];

	s16 offset_top;
	s16 offset_bottom;
	s16 offset_left;
	s16 offset_right;

	u64 pts;
	u32 time_ref;
	u32 private_data;

	u32 jpeg_dcf_phys;
	u32 jpeg_dcf_virt;
	u32 flash_type;
	u32 reserved;

	u32 pool;
	u32 reserved2;
};
static_assert(sizeof(struct video_frame_info) == 0x90);

#endif
