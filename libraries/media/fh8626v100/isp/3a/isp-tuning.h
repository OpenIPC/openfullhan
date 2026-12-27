/* SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only */
/* Copyright (C) 2026 Difan Zhang */
/* Copyright (C) 2026 OpenIPC */
#ifndef _ISP_TUNING_H
#define _ISP_TUNING_H

#include "fh8626-3ad.h"

#define ISP_GAMMA_POINTS 160

/*
 * Gain- and illuminant-scheduled ISP parameters. The black level and the
 * colour matrices are measured on the GC1054 and only its own; the noise
 * tables serve any sensor until it has some.
 */
struct isp_tuning {
	bool gc1054;
	uint16_t black_fixed;	/* 12-bit pedestal of another sensor */

	bool low_light;		/* low-light profile selected */
	unsigned int profile_count;

	uint16_t black[4];	/* R, Gr, Gb, B */
	struct {
		int32_t strength, noise, shift, motion, blend, preset;
	} nr3d;
	struct {
		int32_t strength, noise, shift;
	} bnr;
	struct {
		uint16_t threshold[3], strength[3], noise[2];
	} ynr;
	struct {
		uint16_t strength, threshold[2];
	} cnr;
	struct {
		uint16_t strength[2], gain[2];	/* detail and edge */
	} apc;
	int32_t sat;		/* Q6 */
	int32_t hlr;		/* highlight chroma threshold, 10-bit luma */
	int32_t ccm[9];		/* Q9 */
};

/* The saturation in daylight at a total gain, both Q6 */
int32_t isp_tuning_saturation(uint32_t gain);

extern const uint16_t isp_tuning_gamma_y[ISP_GAMMA_POINTS];

/*
 * total_gain is sensor analogue gain times ISP digital gain, Q6 (64 = 1x),
 * and again the analogue gain alone. exposure_us is the sensor integration
 * time. gain_r/g/b are the current Q9 white-balance gains. motion is the
 * smoothed share of the scene in motion, 0..256. True if anything changed.
 */
bool isp_tuning_update(struct isp_tuning *t, uint32_t total_gain, uint32_t again,
		       uint32_t exposure_us, uint32_t gain_r, uint32_t gain_g,
		       uint32_t gain_b, uint32_t motion);

#endif
