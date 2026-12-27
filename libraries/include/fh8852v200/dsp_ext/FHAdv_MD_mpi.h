/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Motion in the picture, with the interface of the FH885xV200 SDK
 *
 * Positions are in the input's pixels.
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef FHADV_MD_MPI_H
#define FHADV_MD_MPI_H

#include "types/type_def.h"

#define MD_AREA_MAX_NUM	32

#ifndef FHT_RECT_T
#define FHT_RECT_T
typedef struct {
	FH_UINT32 u32X;
	FH_UINT32 u32Y;
	FH_UINT32 u32Width;
	FH_UINT32 u32Height;
} FHT_Rect_t;
#endif

typedef struct {
	FH_UINT32 enable;
	FH_UINT32 threshold;	/* 1-254, the most sensitive the highest */
	FH_UINT32 framedelay;	/* see FHT_MD_CheckMode_e */
	FHT_Rect_t md_area[MD_AREA_MAX_NUM];
} FHT_MDConfig_t;

typedef struct {
	FH_UINT32 enable;
	FH_UINT32 threshold;
	FH_UINT32 framedelay;
} FHT_MDConfig_Ex_t;

typedef struct {
	FH_UINT8 *start;	/* 1 for a cell with motion */
	FH_UINT32 horizontal_count;
	FH_UINT32 vertical_count;
} FHT_MDConfig_Ex_Result_t;

typedef enum {
	FH_MD_FRAME_CHECK = 0,	/* framedelay in pictures */
	FH_MD_TIME_CHEAK = 1,	/* in milliseconds */
} FHT_MD_CheckMode_e;

FH_SINT32 FHAdv_MD_CD_SetViWidthHeightMax(FH_UINT32 width, FH_UINT32 height);
FH_SINT32 FHAdv_MD_Set_Check_Mode(FHT_MD_CheckMode_e mode);
FH_SINT32 FHAdv_MD_CD_Check(void);

/* Areas: a bit for each in the result */
FH_SINT32 FHAdv_MD_Init(void);
FH_SINT32 FHAdv_MD_SetConfig(FHT_MDConfig_t *config);
FH_SINT32 FHAdv_MD_GetConfig(FHT_MDConfig_t *config);
FH_SINT32 FHAdv_MD_GetResult(FH_UINT32 *result);

/* The whole picture, in cells of so many 16x16 blocks: 2x2 unless set */
FH_SINT32 FHAdv_MD_Ex_Init(void);
FH_SINT32 FHAdv_MD_Ex_SetMbNum(FH_UINT32 horizontal, FH_UINT32 vertical);
FH_SINT32 FHAdv_MD_Ex_SetConfig(FHT_MDConfig_Ex_t *config);
FH_SINT32 FHAdv_MD_Ex_GetConfig(FHT_MDConfig_Ex_t *config);
FH_SINT32 FHAdv_MD_Ex_GetResult(FHT_MDConfig_Ex_Result_t *result);

#endif
