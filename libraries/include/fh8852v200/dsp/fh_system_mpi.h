/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * libdsp for FH885xV200, FH865x and FH8852V201: start, end, bindings. The
 * SDK's headers for it are not here: the functions and the layouts are its
 * library's.
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef FH_SYSTEM_MPI_H
#define FH_SYSTEM_MPI_H

#include "types/type_def.h"
#include "fh_common.h"

FH_SINT32 FH_SYS_Init(void);
FH_SINT32 FH_SYS_Exit(void);
FH_SINT32 FH_SYS_GetVersion(FH_VERSION_INFO *info);
FH_SINT32 FH_SYS_BindVpu2Enc(FH_UINT32 srcchn, FH_UINT32 dstchn);
FH_SINT32 FH_SYS_BindVpu2Bgm(void);
FH_SINT32 FH_SYS_UnBindbySrc(FH_UINT32 srcchn);
FH_SINT32 FH_SYS_UnBindbyDst(FH_UINT32 dstchn);

#endif
