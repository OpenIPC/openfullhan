/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * libacw_mpi: the microphone input. The SDK's own header is not here: the
 * functions, the layouts and the errors are its library's, the field and
 * type names are not.
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef ACW_MPI_H
#define ACW_MPI_H

#include "types/type_def.h"

#define FH_AC_ERR_NOT_INIT	(-1001)
#define FH_AC_ERR_PARAM		(-1005)

typedef enum {
	FH_AC_MIC_IN = 0,
	FH_AC_LINE_IN = 1,
	FH_AC_SPK_OUT = 2,
	FH_AC_LINE_OUT = 3,
} FH_AC_IO_TYPE;

typedef struct {
	FH_UINT32 io_type;
	FH_UINT32 sample_rate;
	FH_UINT32 bit_width;
	FH_UINT32 enc_type;	/* 0: PCM */
	FH_UINT32 channels;
	FH_UINT32 period_size;	/* samples a frame, 80 at least */
	FH_UINT32 volume;	/* 1 to 100, 85 for others */
} FH_AC_CONFIG;

typedef struct {
	FH_UINT32 len;		/* out: bytes */
	FH_UINT8 *data;		/* in: room for a frame */
} FH_AC_FRAME;

FH_SINT32 FH_AC_Init(FH_VOID);
FH_SINT32 FH_AC_DeInit(FH_VOID);
FH_SINT32 FH_AC_Set_Config(FH_AC_CONFIG *config);
FH_SINT32 FH_AC_AI_Enable(FH_VOID);
FH_SINT32 FH_AC_AI_Disable(FH_VOID);
FH_SINT32 FH_AC_AI_SetVol(FH_SINT32 volume);
FH_SINT32 FH_AC_AI_MICIN_SetVol(FH_SINT32 volume);	/* 0 to 3 */
FH_SINT32 FH_AC_AI_GetFrameWithPts(FH_AC_FRAME *frame, FH_UINT64 *pts);

#endif
