/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * libacw_mpi: the microphone and the speaker, with the interface of the
 * FH885xV200 SDK's library. Its own header is not here: the names of the
 * types and the fields are not its.
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef ACW_MPI_H
#define ACW_MPI_H

#include "types/type_def.h"

#define FH_AC_ERR_OPEN		((FH_SINT32)0x8013000d)
#define FH_AC_ERR_NOT_INIT	((FH_SINT32)0x8013000e)
#define FH_AC_ERR_PARAM		((FH_SINT32)0x8013000f)

typedef enum {
	FH_AC_MIC_IN = 0,
	FH_AC_LINE_IN = 1,
	FH_AC_SPK_OUT = 2,
	FH_AC_LINE_OUT = 3,
} FH_AC_IO_TYPE;

typedef struct {
	FH_UINT32 io_type;
	FH_UINT32 sample_rate;
	FH_UINT32 bit_width;	/* 16 */
	FH_UINT32 enc_type;	/* 0: PCM */
	FH_UINT32 channels;	/* 1 */
	FH_UINT32 period_size;	/* samples a frame, 32 to 2048 */
	FH_UINT32 volume;	/* 0 to 100 */
} FH_AC_CONFIG;

typedef struct {
	FH_UINT32 len;		/* bytes */
	FH_UINT8 *data;		/* of an input: room for a frame */
} FH_AC_FRAME;

FH_SINT32 FH_AC_Init(void);
FH_SINT32 FH_AC_DeInit(void);
/* The direction is that of the type */
FH_SINT32 FH_AC_Set_Config(FH_AC_CONFIG *config);

FH_SINT32 FH_AC_AI_Enable(void);
FH_SINT32 FH_AC_AI_Disable(void);
FH_SINT32 FH_AC_AI_SetVol(FH_UINT32 volume);
FH_SINT32 FH_AC_AI_MICIN_SetVol(FH_UINT32 volume);	/* 0 to 3 */
FH_SINT32 FH_AC_AI_GetFrame(FH_AC_FRAME *frame);
FH_SINT32 FH_AC_AI_GetFrameWithPts(FH_AC_FRAME *frame, FH_UINT64 *pts);

FH_SINT32 FH_AC_AO_Enable(void);
FH_SINT32 FH_AC_AO_Disable(void);
FH_SINT32 FH_AC_AO_SetVol(FH_UINT32 volume);
/* 2048 bytes at most; it waits for room */
FH_SINT32 FH_AC_AO_SendFrame(FH_AC_FRAME *frame);

#endif
