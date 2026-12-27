// SPDX-License-Identifier: GPL-2.0-only
/*
 * libadvapi: finding the sensor, turning the picture
 *
 * Copyright (C) 2026 OpenIPC
 */
#include <stddef.h>

#include "isp/isp_api.h"
#include "dsp_ext/FHAdv_Isp_mpi.h"

#define EXPORT __attribute__((visibility("default")))

static FHADV_ISP_SENSOR_INFO_t sensor;

EXPORT FH_SINT32 FHAdv_Isp_SensorInit(FHADV_ISP_SENSOR_PROBE_INFO_t *probe_info,
				      FHADV_ISP_SENSOR_INFO_t *probed_sensor)
{
	int i;

	if (!probe_info || !probed_sensor)
		return -1;

	for (i = 0; i < probe_info->sensor_num; i++) {
		sensor = probe_info->sensor_infos[i];
		if (!sensor.funcs.sensor_create)
			continue;
		sensor.sensor_handle = sensor.funcs.sensor_create();
		if (!sensor.sensor_handle)
			continue;
		*probed_sensor = sensor;
		return 0;
	}
	sensor.sensor_handle = NULL;

	return -1;
}

EXPORT FH_SINT32 FHAdv_Isp_SetMirrorAndflip(FH_SINT32 mirror, FH_SINT32 flip)
{
	FH_UINT32 *bayer = NULL;

	if (sensor.sensor_handle && sensor.funcs.get_bayer_format)
		bayer = sensor.funcs.get_bayer_format();
	if (!bayer)
		return API_ISP_SetMirrorAndflip(!!mirror, !!flip);

	return API_ISP_SetMirrorAndflipEx(!!mirror, !!flip,
					  bayer[!!mirror << 1 | !!flip]);
}

EXPORT FH_SINT32 FHAdv_Isp_GetMirrorAndflip(FH_SINT32 *pMirror,
					    FH_SINT32 *pFlip)
{
	FH_BOOL mirror, flip;

	if (API_ISP_GetMirrorAndflip(&mirror, &flip) || !pMirror || !pFlip)
		return -1;
	*pMirror = mirror;
	*pFlip = flip;

	return 0;
}
