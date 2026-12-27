/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * libdsp for FH885xV200, FH865x and FH8852V201: the scaler
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef FH_VPU_MPI_H
#define FH_VPU_MPI_H

#include "types/type_def.h"
#include "fh_common.h"

#pragma pack(4)

typedef enum {
	VPU_MODE_ISP = 0,
	VPU_MODE_MEM = 1,
	FH_VPU_VI_MODE_DUMMY = 0xffffffff,
} FH_VPU_VI_MODE;

typedef enum {
	PIXEL_FORMAT_NOCHROME = 0,
	PIXEL_FORMAT_420 = 1,
	FH_VPU_PIXELFORMAT_DUMMY = 0xffffffff,
} FH_VPU_PIXELFORMAT;

typedef struct {
	FH_SIZE vi_size;
} FH_VPU_SIZE;

typedef struct {
	FH_SIZE vpu_chn_size;
} FH_VPU_CHN_CONFIG;

typedef struct {
	FH_VPU_PIXELFORMAT pixelFormat;
	FH_UINT32 stride;
	FH_SIZE size;
	FH_MEM_INFO yluma;
	FH_MEM_INFO chroma;
	FH_UINT64 time_stamp;
} FH_VPU_STREAM;

typedef struct {
	FH_MEM_INFO data;
	FH_UINT32 stride;
} FH_VPU_ONEBUF_DATA;

typedef struct {
	FH_VPU_ONEBUF_DATA luma;
	FH_VPU_ONEBUF_DATA chroma;
} FH_VPU_YC_DATA;

typedef struct {
	FH_VPU_VO_MODE data_format;
	FH_SIZE size;
	FH_UINT64 time_stamp;
	union {
		FH_VPU_YC_DATA frm_blk;
		FH_VPU_YC_DATA frm_scan;
		FH_VPU_ONEBUF_DATA frm_tile192;
		FH_VPU_ONEBUF_DATA frm_tile224;
		FH_VPU_ONEBUF_DATA frm_tile256;
	};
} FH_VPU_STREAM_ADV;

typedef struct {
	FH_UINT32 magic_color_en;
	FH_UINT32 magic_color;
	FH_UINT32 global_alpha_en;
	FH_UINT32 global_alpha;
	FH_UINT32 rgb16_type;
	FH_UINT32 extmode;
	FH_UINT32 dtvmode;
	FH_UINT32 rgbmode;
	FH_SIZE logo_size;
} FH_LOGOV2_CFG;

typedef struct {
	FH_UINT32 logo_enable;
	FH_UINT32 logo_idx;
	FH_UINT32 logo_pixdepth;
	FH_UINT32 logo_addr;
	FH_LOGOV2_CFG logo_cfg;
	FH_POINT logo_startpos;
	FH_UINT32 stride_value;
	FH_UINT32 color[256];
} FH_VPU_LOGOV2;

#pragma pack()

FH_SINT32 FH_VPSS_SetViAttr(FH_VPU_SIZE *attr);
FH_SINT32 FH_VPSS_GetViAttr(FH_VPU_SIZE *attr);
FH_SINT32 FH_VPSS_Enable(FH_VPU_VI_MODE mode);
FH_SINT32 FH_VPSS_Disable(void);
FH_SINT32 FH_VPSS_Reset(void);
FH_SINT32 FH_VPSS_SetChnAttr(FH_UINT32 chan, const FH_VPU_CHN_CONFIG *cfg);
FH_SINT32 FH_VPSS_GetChnAttr(FH_UINT32 chan, FH_VPU_CHN_CONFIG *cfg);
FH_SINT32 FH_VPSS_SetVOMode(FH_UINT32 chan, FH_VPU_VO_MODE mode);
FH_SINT32 FH_VPSS_OpenChn(FH_UINT32 chan);
FH_SINT32 FH_VPSS_CloseChn(FH_UINT32 chan);
FH_SINT32 FH_VPSS_SetFramectrl(FH_UINT32 chan, const FH_FRAMERATE *rate);
FH_SINT32 FH_VPSS_GetFramectrl(FH_UINT32 chan, FH_FRAMERATE *rate);
FH_SINT32 FH_VPSS_GetChnFrame(FH_UINT32 chan, FH_VPU_STREAM *stream);
FH_SINT32 FH_VPSS_LockChnFrameAdv(FH_UINT32 chan, FH_VPU_STREAM_ADV *stream,
				  FH_UINT32 timeout_ms, FH_UINT32 *handle);
FH_SINT32 FH_VPSS_UnlockChnFrameAdv(FH_UINT32 chan, FH_UINT32 handle);
FH_SINT32 FH_VPSS_GetGlbGraphV2(FH_VPU_LOGOV2 *graph);

#endif
