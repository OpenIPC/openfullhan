/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * libdsp for FH885xV200, FH865x and FH8852V201: the background model
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef FH_BGM_MPI_H
#define FH_BGM_MPI_H

#include "types/type_def.h"
#include "fh_common.h"

FH_SINT32 FH_BGM_InitMem(FH_UINT32 width, FH_UINT32 height);
FH_SINT32 FH_BGM_SetConfig(const FH_SIZE *size);
FH_SINT32 FH_BGM_GetConfig(FH_SIZE *size);
FH_SINT32 FH_BGM_Enable(void);
FH_SINT32 FH_BGM_Disable(void);

#endif
