/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Turning the picture, with the interface of the FH885xV200 SDK
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef FHADV_ISP_MPI_H
#define FHADV_ISP_MPI_H

#include "types/type_def.h"
#include "isp/isp_sensor_if.h"

/* The sensor's bayer order may change with the picture's direction */
FH_SINT32 FHAdv_Isp_SensorInit(struct isp_sensor_if *sensor);
FH_SINT32 FHAdv_Isp_SetMirrorAndflip(FH_UINT32 mirror, FH_UINT32 flip);
FH_SINT32 FHAdv_Isp_GetMirrorAndflip(FH_UINT32 *mirror, FH_UINT32 *flip);

#endif
