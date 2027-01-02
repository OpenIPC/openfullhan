// SPDX-License-Identifier: GPL-2.0-only
/*
 * Exposure, white balance and tuning of the running picture
 *
 * Copyright (C) 2026 OpenIPC
 */
#include "isp.h"

static uint32_t lines_of(const AE_DEFAULT_CFG *cfg, const struct isp_sensor *s,
			 uint32_t intt)
{
	return cfg->stAeEnableCfg.bInttUnitSel || !s->line_ns ? intt :
	       ((uint64_t)intt * 1000 + s->line_ns / 2) / s->line_ns;
}

static struct ae_control_range range(uint32_t lo, uint32_t hi, uint32_t min,
				     uint32_t max)
{
	hi = clamp_u32(hi ? hi : max, min, max);
	return (struct ae_control_range){ clamp_u32(lo, min, hi), hi, 1 };
}

/* What the caller has set, within what the sensor can do */
void three_a_config(struct isp *isp, const struct isp_sensor *s)
{
	const AE_DEFAULT_CFG *cfg = &isp->ae_cfg;
	const AE_ENABLE_CFG *en = &cfg->stAeEnableCfg;
	const AE_RANGE_CFG *r = &cfg->stAeRangeCfg;
	const AE_MANUAL_CFG *m = &cfg->stAeManualCfg;
	struct ae_controller *ae = &isp->ae;
	struct ae_control_range dgain;

	if (!isp->ae_set)
		return;
	isp->ae_hold = !en->bAecEn;
	ae->config.target_luma = clamp_u32(cfg->stAeLumaCfg.u08LumaRef * 16U,
					   16, 4095);
	ae->config.low_light_target = ae->config.target_luma *
		DEFAULT_AE_LOW_LIGHT_TARGET / DEFAULT_AE_TARGET_LUMA;
	ae->config.flicker_mode = !en->bAntiFlickerEn ? AE_ANTIFLICKER_OFF :
		cfg->stAeAntiflickerCfg.u16Frequency % 60 ?
		AE_ANTIFLICKER_50HZ : AE_ANTIFLICKER_60HZ;

	ae->exposure = range(lines_of(cfg, s, r->u16InttMin),
			     lines_of(cfg, s, r->u32InttMax), s->min_lines,
			     s->max_lines);
	ae->gain = range(r->u16AgainMin, r->u16AgainMax, 64, s->max_gain);
	dgain = range(r->u16DgainMin, r->u16DgainMax, 64, DGAIN_MAX);
	if (en->bMscEn && !en->bAscEn)
		ae->exposure.min = ae->exposure.max =
			clamp_u32(lines_of(cfg, s, m->u32MIntt), s->min_lines,
				  s->max_lines);
	if (en->bMgcEn && !en->bAgcEn) {
		ae->gain.min = ae->gain.max =
			clamp_u32(m->u16MAgain, 64, s->max_gain);
		dgain.min = dgain.max = clamp_u32(m->u16MDgain, 64, DGAIN_MAX);
	}
	ae->digital_gain = dgain;
	/* The controller leaves a level that suits it alone */
	ae->stable = false;
	ae->stable_count = 0;
}

static void read_exposure(struct isp *isp, const struct isp_sensor *s)
{
	struct ae_controller *ae = &isp->ae;
	Sensor_AE_INFO_S now = { 0 };

	if (s->cb->get_sns_ae_info)
		s->cb->get_sns_ae_info(&now);
	ae->current_exposure_lines = clamp_u32(now.currIntt ? now.currIntt :
					       ae->exposure.max, s->min_lines,
					       s->max_lines);
	ae->current_analog_gain = clamp_u32(now.currAGain, 64, s->max_gain);
}

/*
 * B/G and R/G of a grey surface for an SC2336, warm to cool, from the vendor's
 * calibration. Its program gives red and blue a little more than that, which
 * is from its gains in two rooms with daylight. In the sun its picture is much
 * warmer than this one.
 */
static const int32_t sc2336_locus[AWB_LOCUS_POINTS][2] = {
	{ 1420, 3342 }, { 1775, 2732 }, { 2363, 2203 }, { 3476, 1816 },
};
#define SC2336_WARMTH	264
#define SC2336_LUMA	1536

/* The level of the automatic exposure while the caller has set none */
unsigned int three_a_luma(bool sc2336)
{
	return sc2336 ? SC2336_LUMA : DEFAULT_AE_TARGET_LUMA;
}

/* A picture that comes back from a pause keeps its gains */
void three_a_init(struct isp *isp, const struct isp_sensor *s)
{
	struct ae_config ae;
	struct awb_config awb;
	unsigned int i;

	isp->tuning.black_fixed = s->black;
	if (!isp->look.dgain)
		isp->look.dgain = 64;

	ae_controller_set_defaults(&ae, three_a_luma(isp->sc2336));
	ae.frame_lines = s->frame_lines;
	ae.line_time_ns = s->line_ns;
	ae.min_lines = s->min_lines;
	ae.exposure_delay = s->delay;
	ae.gain_delay = s->delay;
	ae_controller_init(&isp->ae, &ae);
	isp->ae.exposure = (struct ae_control_range){
		s->min_lines, s->max_lines, 1 };
	isp->ae.gain = (struct ae_control_range){ 64, s->max_gain, 1 };
	ae_controller_set_digital_gain_range(&isp->ae, 64, DGAIN_MAX, 1);
	ae_controller_set_current_digital_gain(&isp->ae, isp->look.dgain);
	isp->ae_synced = false;
	read_exposure(isp, s);
	three_a_config(isp, s);

	if (isp->look.wb[1])
		return;
	awb_controller_set_defaults(&awb);
	awb.mode = AWB_MODE_GRAY_WORLD;
	if (isp->sc2336) {
		awb.mode = AWB_MODE_WHITE_POINT;
		awb.locus = sc2336_locus;
		awb.warmth = SC2336_WARMTH;
		awb.flat = true;
	}
	awb_controller_init(&isp->awb, &awb);
	awb_controller_sync(&isp->awb);
	for (i = 0; i < 3; i++)
		isp->look.wb[i] = AWB_UNIT_GAIN_Q9;
	isp_tuning_update(&isp->tuning, 64, 64, 0, AWB_UNIT_GAIN_Q9,
			  AWB_UNIT_GAIN_Q9, AWB_UNIT_GAIN_Q9, 0);
}

static void exposure(struct isp *isp, const struct isp_sensor *s)
{
	const struct isp_sensor_if *cb = s->cb;
	struct ae_controller *ae = &isp->ae;
	uint32_t wb[3] = { isp->look.wb[0], isp->look.wb[1], isp->look.wb[2] };

	if (!isp->ae_synced) {
		read_exposure(isp, s);
		ae_controller_sync(ae, isp->grid.sequence);
		isp->ae_synced = true;
		return;
	}

	/* It shows a picture sooner than what the sensor is told */
	isp->look.dgain = ae->current_digital_gain;

	if (!ae_controller_update(ae, &isp->grid, wb) || isp->ae_hold)
		return;
	if (cb->set_sns_intt &&
	    ae->target_exposure_lines != ae->current_exposure_lines)
		cb->set_sns_intt(ae->target_exposure_lines, 0);
	if (cb->set_sns_gain &&
	    ae->target_analog_gain != ae->current_analog_gain)
		cb->set_sns_gain(ae->target_analog_gain, 0);
	ae_controller_commit(ae, isp->grid.sequence);
}

#define EXPORT __attribute__((visibility("default")))

/* The gains the calls below are about */
static ISP_AWB_GAIN awb_gain;

EXPORT void mockCb_setWbCfg(void)
{
}

EXPORT void mockCb_setWbGain(ISP_AWB_GAIN *gain)
{
	awb_gain.u16Rgain = clamp_u32(gain->u16Rgain, 1, AWB_MAX_GAIN_Q9);
	awb_gain.u16Ggain = clamp_u32(gain->u16Ggain, 1, AWB_MAX_GAIN_Q9);
	awb_gain.u16Bgain = clamp_u32(gain->u16Bgain, 1, AWB_MAX_GAIN_Q9);
}

EXPORT void mockCb_getWbGain(ISP_AWB_GAIN *gain)
{
	*gain = awb_gain;
}

static struct awb_callback awb_cb = {
	mockCb_setWbCfg, mockCb_setWbGain, mockCb_getWbGain,
};

EXPORT FH_SINT32 awb_registerCallback(const struct awb_callback *callback)
{
	if (!callback || !callback->set_gain)
		return -1;
	awb_cb = *callback;

	return 0;
}

/*
 * Light greener than daylight is that of lamps, and a scene under them is dim.
 * In the sun it is that of leaves: 0 up to 8 lines of exposure, 256 from 32.
 */
static uint16_t lamp_green(const struct ae_controller *ae)
{
	uint64_t lines = (uint64_t)ae->current_exposure_lines *
			 ae->current_analog_gain * ae->current_digital_gain /
			 64;	/* Q6 */

	if (lines <= 8 * 64)
		return 0;
	if (lines >= 32 * 64)
		return 256;

	return (lines - 8 * 64) * 256 / (24 * 64);
}

static void white_balance(struct isp *isp)
{
	const AWB_ENABLE_CFG *en = &isp->awb_cfg.stAwbEnableCfg;
	const ISP_AWB_GAIN *m = &isp->awb_cfg.stAwbManualCfg.stAwbGain;
	const struct fh8626_grid *g = &isp->grid;
	struct awb_controller *awb = &isp->awb;
	uint16_t *wb = isp->look.wb;
	unsigned int i;

	memset(isp->awb_mean, 0, sizeof(isp->awb_mean));
	for (i = 0; i < GRID_CELLS; i++) {
		isp->awb_mean[0] += g->r[i];
		isp->awb_mean[1] += g->g[i];
		isp->awb_mean[2] += g->b[i];
	}
	for (i = 0; i < 3; i++)
		isp->awb_mean[i] /= GRID_CELLS;

	if (isp->awb_set && en->bMwbEn) {
		wb[0] = clamp_u32(m->u16Rgain, 1, AWB_MAX_GAIN_Q9);
		wb[1] = clamp_u32(m->u16Ggain, 1, AWB_MAX_GAIN_Q9);
		wb[2] = clamp_u32(m->u16Bgain, 1, AWB_MAX_GAIN_Q9);
	} else if (!isp->awb_set || en->bAwbEn) {
		ISP_AWB_GAIN found;

		awb->green = lamp_green(&isp->ae);
		awb_controller_update(awb, g);
		found.u16Rgain = awb->current_gain_r;
		found.u16Ggain = awb->current_gain_g;
		found.u16Bgain = awb->current_gain_b;
		awb_cb.set_gain(&found);
		wb[0] = awb_gain.u16Rgain;
		wb[1] = awb_gain.u16Ggain;
		wb[2] = awb_gain.u16Bgain;
		/*
		 * A picture without colour is one of infrared light, which all
		 * pixels see alike: gains would only take the bright parts to
		 * white.
		 */
		if (!isp->look.sat)
			for (i = 0; i < 3; i++)
				wb[i] = AWB_UNIT_GAIN_Q9;
	}
}

/* One picture's statistics; the registers are written behind the next one */
void three_a_run(struct isp *isp, const struct isp_sensor *s)
{
	struct ae_controller *ae = &isp->ae;
	const uint16_t *wb = isp->look.wb;
	uint32_t gain, again;

	white_balance(isp);
	exposure(isp, s);
	gain = ae_controller_effective_gain(ae, isp->grid.sequence +
					    ae->config.digital_gain_delay,
					    &again);
	isp_tuning_update(&isp->tuning, gain, again,
			  (uint64_t)ae->current_exposure_lines * s->line_ns /
			  1000, wb[0], wb[1], wb[2], 0);
}
