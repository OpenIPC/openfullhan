/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * libdsp for FH885xV200, FH865x and FH8852V201: the encoder
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef FH_VENC_MPI_H
#define FH_VENC_MPI_H

#include "types/type_def.h"
#include "fh_common.h"

#pragma pack(4)

#define MAX_NALU_CNT	20

typedef enum {
	FH_JPEG = 1 << 0,
	FH_MJPEG = 1 << 1,
	FH_NORMAL_H264 = 1 << 2,
	FH_SMART_H264 = 1 << 3,
	FH_NORMAL_H265 = 1 << 4,
	FH_SMART_H265 = 1 << 5,
	FH_VENC_TYPE_DUMMY = 0xffffffff,
} FH_VENC_TYPE;

typedef enum {
	FH_RC_MJPEG_FIXQP = 0,
	FH_RC_MJPEG_CBR = 1,
	FH_RC_MJPEG_VBR = 2,
	FH_RC_H264_VBR = 3,
	FH_RC_H264_CBR = 4,
	FH_RC_H264_FIXQP = 5,
	FH_RC_H264_AVBR = 6,
	FH_RC_H265_VBR = 7,
	FH_RC_H265_CBR = 8,
	FH_RC_H265_FIXQP = 9,
	FH_RC_H265_AVBR = 10,
	FH_RC_H264_CVBR = 11,
	FH_RC_H265_CVBR = 12,
	FH_RC_H264_QVBR = 13,
	FH_RC_H265_QVBR = 14,
	FH_VENC_RC_MODE_DUMMY = 0xffffffff,
} FH_VENC_RC_MODE;

typedef enum {
	FH_STREAM_JPEG = 1 << 0,
	FH_STREAM_MJPEG = 1 << 1,
	FH_STREAM_H264 = 1 << 2,
	FH_STREAM_H265 = 1 << 3,
	FH_STREAM_ALL = 0xffffffff,
} FH_STREAM_TYPE;

typedef enum {
	H264_PROFILE_BASELINE = 66,
	H264_PROFILE_MAIN = 77,
	H264_PROFILE_HIGH = 100,
	FH_H264_PROFILE_DUMMY = 0xffffffff,
} FH_H264_PROFILE;

typedef enum {
	H265_PROFILE_MAIN = 1,
	FH_H265_PROFILE_DUMMY = 0xffffffff,
} FH_H265_PROFILE;

typedef enum {
	FH_FRAME_P = 0,
	FH_FRAME_B = 1,
	FH_FRAME_I = 2,
	FH_ENC_FRAME_TYPE_DUMMY = 0xffffffff,
} FH_ENC_FRAME_TYPE;

typedef enum {
	FH_REF_IDR = 0,
	FH_REF_P_REF_IDR = 1,
	FH_ENC_REF_TYPE_DUMMY = 0xffffffff,
} FH_ENC_REF_TYPE;

typedef enum {
	NALU_P_SLICE = 0,
	NALU_B_SLICE = 1,
	NALU_I_SLICE = 2,
	NALU_IDR = 5,
	NALU_SEI = 6,
	NALU_SPS = 7,
	NALU_PPS = 8,
	NALU_H265_TRAIL_R = 1,
	NALU_H265_IDR_W_RADL = 19,
	NALU_H265_VPS_NUT = 32,
	NALU_H265_SPS_NUT = 33,
	NALU_H265_PPS_NUT = 34,
	FH_ENC_NALU_TYPE_DUMMY = 0xffffffff,
} FH_ENC_NALU_TYPE;

typedef struct {
	FH_UINT32 support_type;
	FH_SIZE max_size;
} FH_VENC_CHN_CAP;

/* H.264's and H.265's, the smart ones' first fields too */
typedef struct {
	FH_UINT32 profile;
	FH_UINT32 i_frame_intterval;
	FH_SIZE size;
} FH_VENC_H26X_ATTR;

typedef struct {
	FH_UINT32 qp;
	FH_UINT32 rotate;
	FH_UINT32 encode_speed;
} FH_VENC_JPEG_ATTR;

typedef struct {
	FH_SIZE pic_size;
	FH_UINT32 rotate;
	FH_UINT32 encode_speed;
} FH_VENC_MJPEG_ATTR;

typedef struct {
	FH_VENC_TYPE enc_type;
	union {
		FH_VENC_JPEG_ATTR jpeg_attr;
		FH_VENC_MJPEG_ATTR mjpeg_attr;
		FH_VENC_H26X_ATTR h264_attr;
		FH_VENC_H26X_ATTR s264_attr;
		FH_VENC_H26X_ATTR h265_attr;
		FH_VENC_H26X_ATTR s265_attr;
		FH_UINT32 reserved[20];
	};
} FH_VENC_CHN_ATTR;

typedef struct {
	FH_UINT32 iqp;
	FH_UINT32 pqp;
	FH_FRAMERATE FrameRate;
} FH_H26X_FIXQP_ATTR;

typedef struct {
	FH_UINT32 init_qp;
	FH_UINT32 bitrate;
	FH_FRAMERATE FrameRate;
	FH_UINT32 maxrate_percent;
	FH_UINT32 IFrmMaxBits;
	FH_SINT32 IP_QPDelta;
	FH_SINT32 I_BitProp;
	FH_SINT32 P_BitProp;
	FH_SINT32 fluctuate_level;
} FH_H26X_CBR_ATTR;

/* VBR, and the first fields of AVBR and QVBR */
typedef struct {
	FH_UINT32 init_qp;
	FH_UINT32 bitrate;
	FH_UINT32 IminQP;
	FH_UINT32 ImaxQP;
	FH_UINT32 PminQP;
	FH_UINT32 PmaxQP;
	FH_FRAMERATE FrameRate;
	FH_UINT32 maxrate_percent;
	FH_UINT32 IFrmMaxBits;
	FH_SINT32 IP_QPDelta;
	FH_SINT32 I_BitProp;
	FH_SINT32 P_BitProp;
	FH_SINT32 fluctuate_level;
} FH_H26X_VBR_ATTR;

typedef struct {
	FH_UINT32 init_qp;
	FH_UINT32 stbitrate;
	FH_UINT32 ltbitrate;
	FH_UINT32 maxrate_percent;
	FH_UINT32 IminQP;
	FH_UINT32 ImaxQP;
	FH_UINT32 PminQP;
	FH_UINT32 PmaxQP;
	FH_FRAMERATE FrameRate;
	FH_UINT32 IFrmMaxBits;
	FH_SINT32 IP_QPDelta;
	FH_SINT32 I_BitProp;
	FH_SINT32 P_BitProp;
	FH_SINT32 fluctuate_level;
	FH_SINT32 acceptable_qp;
} FH_H26X_CVBR_ATTR;

typedef struct {
	FH_UINT32 qp;
	FH_FRAMERATE FrameRate;
} FH_MJPEG_FIXQP_ATTR;

typedef struct {
	FH_UINT32 initqp;
	FH_UINT32 bitrate;
	FH_FRAMERATE FrameRate;
} FH_MJPEG_CBR_ATTR;

typedef struct {
	FH_UINT32 initqp;
	FH_UINT32 bitrate;
	FH_UINT32 minqp;
	FH_UINT32 maxqp;
	FH_FRAMERATE FrameRate;
} FH_MJPEG_VBR_ATTR;

typedef struct {
	FH_VENC_RC_MODE rc_type;
	union {
		FH_MJPEG_FIXQP_ATTR mjpeg_fixqp;
		FH_MJPEG_CBR_ATTR mjpeg_cbr;
		FH_MJPEG_VBR_ATTR mjpeg_vbr;
		FH_H26X_FIXQP_ATTR h264_fixqp;
		FH_H26X_CBR_ATTR h264_cbr;
		FH_H26X_VBR_ATTR h264_vbr;
		FH_H26X_CVBR_ATTR h264_cvbr;
		FH_H26X_FIXQP_ATTR h265_fixqp;
		FH_H26X_CBR_ATTR h265_cbr;
		FH_H26X_VBR_ATTR h265_vbr;
		FH_H26X_CVBR_ATTR h265_cvbr;
		FH_UINT32 reserved[16];
	};
} FH_VENC_RC_ATTR;

typedef struct {
	FH_VENC_CHN_ATTR chn_attr;
	FH_VENC_RC_ATTR rc_attr;
} FH_VENC_CHN_CONFIG;

typedef struct {
	FH_ADDR lumma_addr;
	FH_ADDR chroma_addr;
	FH_UINT64 time_stamp;
	FH_SIZE size;
} FH_ENC_FRAME;

typedef struct {
	FH_ENC_NALU_TYPE type;
	FH_UINT32 length;
	FH_ADDR start;
} FH_ENC_STREAM_NALU;

typedef struct {
	FH_ADDR start;
	FH_ENC_FRAME_TYPE frame_type;
	FH_UINT32 length;
	FH_UINT64 time_stamp;
	FH_UINT32 nalu_cnt;
	FH_ENC_STREAM_NALU nalu[MAX_NALU_CNT];
	FH_ENC_REF_TYPE ref_type;
} FH_H26X_STREAM;

typedef struct {
	FH_ADDR start;
	FH_UINT32 length;
	FH_UINT32 qp;
	FH_UINT64 time_stamp;
} FH_JPEG_STREAM;

typedef struct {
	FH_UINT32 MeanQp;
	FH_UINT32 ResidualBitNum;
	FH_UINT32 HeadBitNum;
	FH_UINT32 MadiVal;
	FH_UINT32 MadpVal;
	FH_UINT32 MseLcuCnt;
	FH_UINT32 MseSum;
	FH_DOUBLE psnr;
	FH_UINT64 distortion;
} FH_H26X_ADV_STREAM_INFO;

typedef struct {
	FH_STREAM_TYPE stmtype;
	FH_UINT32 chan;
	union {
		FH_JPEG_STREAM jpeg_stream;
		FH_JPEG_STREAM mjpeg_stream;
		FH_H26X_STREAM h264_stream;
		FH_H26X_STREAM h265_stream;
	};
	FH_H26X_ADV_STREAM_INFO info;
} FH_VENC_STREAM;

typedef struct {
	FH_UINT32 entropy_coding_mode;
	FH_UINT32 cabac_init_idc;
} FH_H264_ENTROPY;

#pragma pack()

FH_SINT32 FH_VENC_CreateChn(FH_UINT32 chan, const FH_VENC_CHN_CAP *cap);
FH_SINT32 FH_VENC_SetChnAttr(FH_UINT32 chan, const FH_VENC_CHN_CONFIG *cfg);
FH_SINT32 FH_VENC_GetChnAttr(FH_UINT32 chan, FH_VENC_CHN_CONFIG *cfg);
FH_SINT32 FH_VENC_SetRCAttr(FH_UINT32 chan, const FH_VENC_RC_ATTR *attr);
FH_SINT32 FH_VENC_GetRCAttr(FH_UINT32 chan, FH_VENC_RC_ATTR *attr);
FH_SINT32 FH_VENC_SetH264Entropy(FH_UINT32 chan,
				 const FH_H264_ENTROPY *entropy);
FH_SINT32 FH_VENC_StartRecvPic(FH_UINT32 chan);
FH_SINT32 FH_VENC_StopRecvPic(FH_UINT32 chan);
FH_SINT32 FH_VENC_RequestIDR(FH_UINT32 chan);
FH_SINT32 FH_VENC_Submit_ENC_Ex(FH_UINT32 chan, const FH_ENC_FRAME *frame,
				FH_VPU_VO_MODE mode);
FH_SINT32 FH_VENC_GetStream(FH_UINT32 types, FH_VENC_STREAM *stream);
FH_SINT32 FH_VENC_GetStream_Block(FH_UINT32 types, FH_VENC_STREAM *stream);
FH_SINT32 FH_VENC_ReleaseStream(FH_UINT32 chan);

#endif
