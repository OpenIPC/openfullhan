/*
 * Copyright (C) 2019 MOLCHIP(Shanghai) Co., Ltd.
 * Author: Tiago Dong<tiago.dong@molchip.com>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 */

#ifndef __JPEG_INTERFACE_H__
#define __JPEG_INTERFACE_H__

#include "mc_jpeg.h"

enum jpeg_img_format {
	JPEG_FMT_GRAY = 0,
	JPEG_FMT_YUV,
	JPEG_FMT_MAX,
};

struct ImgSize {
	uint16_t W;
	uint16_t H;
};

struct ImgRoi {
	uint16_t X;
	uint16_t Y;
	uint16_t W;
	uint16_t H;
};

struct ImgInfo {
	uint16_t PicWidth;
	uint16_t PicHeight;
	uint16_t ClipWidth;
	uint16_t ClipHeight;
	uint16_t MaxWidth;
	uint16_t MaxHeight;
};

struct EncParam {
	uint32_t Luma_Addr;//y data, phyaddr
	uint32_t Chroma_Addr;//uv data, phyaddr
	uint32_t JPG_Addr;//jpg data, phyaddr
	uint32_t JPG_VirAddr;
	uint32_t JPG_BufSize;
	struct ImgSize Img_Size;
	struct ImgRoi Img_Roi;
	uint16_t Stride;//Input Image Address Stride.
	uint8_t Format;
	uint8_t EncEn;
	uint8_t DcmpEn;//TT_ecdc enable, encoder only.
	/*ByteMode: TT_ecdc compression ratio of a tile64x4, encoder only.
	00: 192byte 50%; 01: 224byte 60%; 02: 256byte 66%.
	In TT_ecdc disable, must be 00.*/
	uint8_t EcsEn;
	uint16_t NRST;//NRST = NMCU between two reset markers - 1
	uint32_t Qfactor;//1--255
	uint8_t ByteMode;
	/*ScanMode: 00: Block store; 10: CbCr; 11: CrCb.
	In decoder & TT_ecdc & block store, must be 00.*/
	uint8_t ScanMode;
	/*RotateCfg: 00: 0; 01: 90; 10: 180; 11: 270.
	In decoder & TT_ecdc & block store, must be 00.*/
	uint8_t RotateCfg;
	uint8_t LumaQTbl[8][8];
	uint8_t ChromaQTbl[8][8];
	uint32_t timeout;//ms
};

struct DecParam {
	uint32_t JPG_Addr;//jpg data, phyaddr
	uint32_t JPG_VirAddr;
	uint32_t JPG_Size;
	uint32_t Luma_Addr;//y data, phyaddr
	uint32_t Chroma_Addr;//uv data, phyaddr
	uint8_t Format;
	uint8_t DecEn;
	uint32_t timeout;//ms
};

#endif /* __JPEG_INTERFACE_H__ */

