/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Bitmaps and boxes over the picture, with the interface of the FH885xV200
 * SDK
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef FHADV_OSD_MPI_H
#define FHADV_OSD_MPI_H

#include "types/type_def.h"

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
	FH_UINT8 fRed;
	FH_UINT8 fGreen;
	FH_UINT8 fBlue;
	FH_UINT8 fAlpha;
} FHT_RgbColor_t;

/*
 * Before the scaler something is in every channel, given as channel 0, and
 * placed in the input's pixels; after it, in one channel and in that one's.
 * 0 is the bitmap before and the boxes after.
 */
#define FHT_OSD_GRAPH_CTRL_LOGO_BEFORE_VP	(1 << 0)
#define FHT_OSD_GRAPH_CTRL_GBOX_BEFORE_VP	(1 << 2)
#define FHT_OSD_GRAPH_CTRL_LOGO_AFTER_VP	(1 << 16)
#define FHT_OSD_GRAPH_CTRL_GBOX_AFTER_VP	(1 << 18)

/* ARGB1555 */
typedef struct {
	FH_UINT32 enable;
	FH_UINT32 rotate;	/* 0 */
	FH_UINT32 maxW;
	FH_UINT32 maxH;
	FH_UINT32 alpha;
	FHT_Rect_t area;	/* even */
	FH_VOID *pData;
} FHT_OSD_Logo_t;

typedef struct {
	FH_UINT32 enable;
	FH_UINT32 gboxId;	/* 0-255 */
	FH_UINT32 rotate;	/* 0 */
	FH_UINT32 gboxLineWidth;
	FHT_Rect_t area;
	FHT_RgbColor_t osdColor;
	FH_UINT32 max_frame_w;
	FH_UINT32 max_frame_h;
} FHT_OSD_Gbox_t;

FH_SINT32 FHAdv_Osd_Init(FH_UINT32 debug_level, FH_UINT32 graph_ctrl,
			 FH_UINT32 reserved1, FH_UINT32 reserved2);
FH_SINT32 FHAdv_Osd_UnInit(void);
FH_SINT32 FHAdv_Osd_SetLogo(FHT_OSD_Logo_t *logo);
FH_SINT32 FHAdv_Osd_Ex_SetLogo(FH_UINT32 chan, FHT_OSD_Logo_t *logo);
FH_SINT32 FHAdv_Osd_SetGbox(FHT_OSD_Gbox_t *box);
FH_SINT32 FHAdv_Osd_Ex_SetGbox(FH_UINT32 chan, FHT_OSD_Gbox_t *box);

#endif
