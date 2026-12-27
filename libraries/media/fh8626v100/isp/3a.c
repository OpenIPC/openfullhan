// SPDX-License-Identifier: GPL-2.0-only
/*
 * Exposure, white balance and tuning of the running picture
 *
 * Copyright (C) 2026 OpenIPC
 */
#include "3a.h"

static void sensor_set(int (*set)(FH_UINT32), unsigned int val)
{
	if (set)
		set(val);
}

static unsigned int sensor_get(int (*get)(FH_UINT32 *), unsigned int val)
{
	FH_UINT32 v;

	return get && !get(&v) ? v : val;
}

/* A picture that comes back from a pause keeps its gains */
void three_a_init(struct isp *isp, const struct isp_sensor *s)
{
	struct ae_config ae;
	struct awb_config awb;
	unsigned int dgain = isp->dgain ? isp->dgain : 64;

	isp->tuning.gc1054 = !strncmp(s->cb->name, "gc1054", 6);
	isp->tuning.black_fixed = s->black;

	ae_controller_set_defaults(&ae, DEFAULT_AE_TARGET_LUMA);
	ae.frame_lines = s->frame_lines;
	ae.line_time_ns = s->line_ns;
	ae.exposure_margin = s->margin;
	ae_controller_init(&isp->ae, &ae);
	isp->ae.exposure = (struct ae_control_range){
		1, s->frame_lines - s->margin, 1 };
	isp->ae.gain = (struct ae_control_range){ 64, s->max_gain, 1 };
	ae_controller_set_digital_gain_range(&isp->ae, 64, 1023, 1);
	ae_controller_set_current_digital_gain(&isp->ae, dgain);
	isp->dgain = dgain;
	isp->ae_synced = false;
	isp->dgain_late = false;
	memset(&isp->motion, 0, sizeof(isp->motion));

	if (isp->wb[1])
		return;
	awb_controller_set_defaults(&awb);
	awb.mode = isp->tuning.gc1054 ? AWB_MODE_WHITE_POINT :
		   AWB_MODE_GRAY_WORLD;
	awb_controller_init(&isp->awb, &awb);
	awb_controller_sync(&isp->awb);
	isp->wb[0] = isp->wb[1] = isp->wb[2] = AWB_UNIT_GAIN_Q9;
	isp->awb_changed = 0;
	isp_tuning_update(&isp->tuning, 64, 64, 0, isp->wb[0], isp->wb[1],
			  isp->wb[2], 0);
}

static void exposure(struct isp *isp, const struct isp_sensor *s)
{
	const struct isp_sensor_if *cb = s->cb;
	struct ae_controller *ae = &isp->ae;
	uint32_t wb[3] = { isp->wb[0], isp->wb[1], isp->wb[2] };

	if (!isp->ae_synced) {
		ae->current_exposure_lines =
			clamp_u32(sensor_get(cb->get_intt, ae->exposure.max),
				  ae->exposure.min, ae->exposure.max);
		ae->current_analog_gain =
			clamp_u32(sensor_get(cb->get_gain, 64),
				  ae->gain.min, ae->gain.max);
		ae_controller_sync(ae, isp->grid.sequence);
		isp->ae_synced = true;
		return;
	}

	/* It shows a picture sooner than what the sensor is told */
	if (isp->dgain_late) {
		isp->dgain = ae->current_digital_gain;
		isp->dgain_late = false;
	}

	if (!ae_controller_update(ae, &isp->grid, wb))
		return;
	if (ae->target_exposure_lines != ae->current_exposure_lines)
		sensor_set(cb->set_intt, ae->target_exposure_lines);
	if (ae->target_analog_gain != ae->current_analog_gain)
		sensor_set(cb->set_gain, ae->target_analog_gain);
	isp->dgain_late = ae->target_digital_gain != ae->current_digital_gain;
	ae_controller_commit(ae, isp->grid.sequence);
}

/* One picture's statistics; the registers are written behind the next one */
void three_a_run(struct isp *isp, const struct isp_sensor *s)
{
	struct ae_controller *ae = &isp->ae;
	struct awb_controller *awb = &isp->awb;
	uint32_t seq = isp->grid.sequence, gain, again, motion;
	bool masked;

	if (awb_controller_update(awb, &isp->grid)) {
		isp->wb[0] = awb->current_gain_r;
		isp->wb[1] = awb->current_gain_g;
		isp->wb[2] = awb->current_gain_b;
		isp->awb_changed = seq;
	}
	masked = ae_controller_in_transition(ae, seq) ||
		 seq - isp->awb_changed <= ae->config.exposure_delay + 1U;

	exposure(isp, s);
	gain = ae_controller_effective_gain(ae,
			seq + ae->config.digital_gain_delay, &again);
	motion = motion_update(&isp->motion, &isp->grid, gain, masked);
	isp_tuning_update(&isp->tuning, gain, again,
			  (uint64_t)ae->current_exposure_lines * s->line_ns /
			  1000, isp->wb[0], isp->wb[1], isp->wb[2], motion);
}
