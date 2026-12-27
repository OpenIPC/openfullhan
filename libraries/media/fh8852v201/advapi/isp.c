// SPDX-License-Identifier: GPL-2.0-only
/*
 * FHAdv_Isp_*: turning the picture
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <stddef.h>

#include "isp/isp_common.h"
#include "isp/isp_api.h"
#include "dsp_ext/FHAdv_Isp_mpi.h"

#define EXPORT __attribute__((visibility("default")))

static struct isp_sensor_if *sensor;

EXPORT FH_SINT32 FHAdv_Isp_SensorInit(struct isp_sensor_if *new_sensor)
{
	if (!new_sensor)
		return -1;
	sensor = new_sensor;

	return 0;
}

EXPORT FH_SINT32 FHAdv_Isp_SetMirrorAndflip(FH_UINT32 mirror, FH_UINT32 flip)
{
	FH_UINT32 *bayer = NULL;

	if (!sensor)
		return -1;
	if (sensor->get_sensor_mirror_flip_bayer_format)
		bayer = sensor->get_sensor_mirror_flip_bayer_format();
	if (!bayer)
		return API_ISP_SetMirrorAndflip(!!mirror, !!flip);

	return API_ISP_SetMirrorAndflipEx(!!mirror, !!flip,
					  bayer[!!mirror << 1 | !!flip]);
}

EXPORT FH_SINT32 FHAdv_Isp_GetMirrorAndflip(FH_UINT32 *mirror,
					    FH_UINT32 *flip)
{
	FH_BOOL m, f;

	if (!mirror || !flip || API_ISP_GetMirrorAndflip(&m, &f))
		return -1;
	*mirror = m;
	*flip = f;

	return 0;
}
