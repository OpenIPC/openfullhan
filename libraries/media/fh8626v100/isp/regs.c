// SPDX-License-Identifier: GPL-2.0-only
/*
 * The image processor's registers. The sequences and what the fields mean
 * come from Difan Zhang's Linux 4.19 driver.
 *
 * Copyright (C) 2026 Difan Zhang
 * Copyright (C) 2026 OpenIPC
 */
#include <math.h>

#include "isp.h"
#include "regs.h"
#include "defaults.h"

#define ARRAY_SIZE(a)	(sizeof(a) / sizeof((a)[0]))
#define ALIGN(v, a)	(((v) + (a) - 1) & ~((a) - 1))

#define YNR_KNEE0	80
#define YNR_KNEE1	128

/* The physical 2x2 site of the colours R, G, B and the second G */
static const uint8_t bayer_slot[4][4] = {
	{ 0, 1, 3, 2 }, { 1, 0, 2, 3 }, { 3, 2, 0, 1 }, { 2, 3, 1, 0 },
};

static uint32_t rd(struct isp *isp, unsigned int reg)
{
	return isp->regs[reg / 4];
}

static void wr(struct isp *isp, unsigned int reg, uint32_t val)
{
	isp->regs[reg / 4] = val;
}

static void update(struct isp *isp, unsigned int reg, uint32_t mask,
		   uint32_t val)
{
	wr(isp, reg, (rd(isp, reg) & ~mask) | (val & mask));
}

static uint32_t min_u32(uint32_t a, uint32_t b)
{
	return a < b ? a : b;
}

static unsigned int nr3d_stride(unsigned int width)
{
	return ALIGN(width * 10 / 8, 8);
}

static unsigned int nr3d_coeff_stride(unsigned int width)
{
	return ALIGN(width / 4, 8);
}

size_t regs_nr3d_size(unsigned int width, unsigned int height)
{
	return ALIGN(height * nr3d_stride(width), 128);
}

size_t regs_nr3d_coeff_size(unsigned int width, unsigned int height)
{
	return ALIGN(height / 4 * nr3d_coeff_stride(width), 128);
}

static void set_geometry(struct isp *isp)
{
	uint32_t w = isp->width, h = isp->height;
	uint32_t size = (h - 1) << 16 | (w - 1);
	uint32_t grid = ((w >> 5) - 1) | ((h >> 5) - 1) << 8 | 0x0f0f0000;
	unsigned int bank;

	wr(isp, ISP_INPUT_SIZE, size);
	wr(isp, ISP_INPUT_FRAME_SIZE, size);
	wr(isp, ISP_CROP_START, 0);
	wr(isp, ISP_CROP_SIZE, size);
	wr(isp, ISP_NR3D_BUF_STRIDE, nr3d_stride(w));
	wr(isp, ISP_NR3D_COEFF_STRIDE, nr3d_coeff_stride(w));
	wr(isp, 0x1ec, (h / 32 - 1) << 24 | (w / 48 - 1) << 16);
	wr(isp, 0x5c0, 0);
	wr(isp, 0x5c4, size);
	for (bank = 0; bank < 2; bank++) {
		wr(isp, ISP_AWB_WIN_X01(bank), (w / 6 - 1) << 16);
		wr(isp, ISP_AWB_WIN_X23(bank), (w / 3 - 1) | (w / 2 - 1) << 16);
		wr(isp, ISP_AWB_WIN_Y01(bank), (h / 6 - 1) << 16);
		wr(isp, ISP_AWB_WIN_Y23(bank), (h / 3 - 1) | (h / 2 - 1) << 16);
	}
	wr(isp, 0x1cc, grid);
	wr(isp, 0x1d0, 0);
	wr(isp, 0x1d4, 0x1fff1);
	wr(isp, 0x1dc, grid);
	wr(isp, 0x1e0, 0);
	wr(isp, 0x1e4, 0x1fff1);
	wr(isp, 0x38c, (w / 16) << 16);
	wr(isp, 0x390, w / 8 | (3 * w / 16) << 16);
	wr(isp, 0x394, w / 4 | (5 * w / 16) << 16);
	wr(isp, 0x398, 3 * w / 8 | (7 * w / 16) << 16);
	wr(isp, 0x39c, w / 2 - 1);
	wr(isp, 0x3a0, h / 8 | (h / 4) << 16);
	wr(isp, 0x3a4, 3 * h / 8 | (h / 2 - 1) << 16);
	wr(isp, 0x3a8, 0xfff0000);
}

static void set_curve(struct isp *isp, unsigned int reg, const uint32_t *points,
		      unsigned int count)
{
	unsigned int i;

	for (i = 0; i < count; i += 2)
		wr(isp, reg + i * 2,
		   points[i] | (i + 1 < count ? points[i + 1] << 16 : 0));
}

/* The GC1054's tuning has a luma curve behind the local tone mapping */
static void set_gamma(struct isp *isp)
{
	unsigned int i, bank;

	for (i = 0; i < ISP_GAMMA_WORDS; i++) {
		for (bank = 0; bank < ISP_GAMMA_Y_BANK; bank++)
			wr(isp, ISP_GAMMA_BANK(bank) + 4 * i,
			   isp_gamma_rgb[2 * i] |
			   (uint32_t)isp_gamma_rgb[2 * i + 1] << 16);
		wr(isp, ISP_GAMMA_BANK(ISP_GAMMA_Y_BANK) + 4 * i,
		   isp_tuning_gamma_y[2 * i] |
		   (uint32_t)isp_tuning_gamma_y[2 * i + 1] << 16);
	}
	update(isp, ISP_PIPE_CTRL,
	       ISP_PIPE_RGB_GAMMA_BYPASS | ISP_PIPE_Y_GAMMA_BYPASS,
	       isp->tuning.gc1054 ? 0 : ISP_PIPE_Y_GAMMA_BYPASS);
	update(isp, ISP_CSC_CTRL, ISP_CSC_Y_CURVE_SEL, 0);
}

/*
 * What the local tone mapping tells apart, in log2 of the 16-bit level, Q8:
 * all below low is one black. The GC1054's is in the defaults.
 */
static void set_ltm_range(struct isp *isp)
{
	const uint32_t low = 2304, mid = 3300, high = 4095;

	if (isp->tuning.gc1054)
		return;
	wr(isp, ISP_LTM_ADAPT_KNEES, ISP_LTM_ADAPT_KNEE_PAIR(low, mid));
	wr(isp, ISP_LTM_ADAPT_LO_SEGMENT, ISP_LTM_ADAPT_MIDPOINT(511) |
	   ISP_LTM_ADAPT_LO_SLOPE_Q12(511 * 4096 / (mid - low)));
	wr(isp, ISP_LTM_ADAPT_HI_SEGMENT,
	   ISP_LTM_ADAPT_HI_SLOPE_Q12(512 * 4096 / (high - mid)));
}

/* Purple fringes: a sector 30 degrees to each side of 15 on the CbCr plane */
static void set_pfc(struct isp *isp)
{
	static const uint32_t thresholds[3] = {
		0x080e62aa, 0x0007fc08, 0x00032014,
	};
	const double deg = M_PI / 180;
	uint32_t t[6];
	unsigned int k;

	for (k = 0; k < 6; k++)
		t[k] = tan(30 / (k + 1) * deg) * 256;
	wr(isp, ISP_PFC_HUE, ISP_PFC_HUE_Q7(lround(cos(15 * deg) * 128),
					    lround(sin(15 * deg) * 128)));
	wr(isp, ISP_PFC_RANGE0, ISP_PFC_RANGE_Q8(t[0], t[1], t[2]));
	wr(isp, ISP_PFC_RANGE1, ISP_PFC_RANGE_Q8(t[3], t[4], t[5]));
	for (k = 0; k < 3; k++)
		wr(isp, ISP_PFC_TH(k), thresholds[k]);
	update(isp, ISP_PFC_CTRL, ISP_PFC_SHIFT_MASK | ISP_PFC_ENABLE,
	       8 << 4 | ISP_PFC_ENABLE);
	update(isp, ISP_PIPE_CTRL, ISP_PIPE_PFC_BYPASS, 0);
}

static void set_nr3d(struct isp *isp, const struct isp_tuning *t)
{
	const uint32_t *coeff = isp_nr3d_profiles[t->nr3d.preset - 1];
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(isp_nr3d_profiles[0]); i++)
		if (ISP_NR3D_COEFF(i) == ISP_NR3D_COEFF_CFG)
			wr(isp, ISP_NR3D_COEFF_CFG,
			   (coeff[i] & ~ISP_NR3D_BLEND_MASK) |
			   (uint32_t)t->nr3d.blend << 8);
		else
			wr(isp, ISP_NR3D_COEFF(i), coeff[i]);
	wr(isp, ISP_NR3D_NOISE_TH,
	   ISP_NR_PARAMS(t->nr3d.shift, t->nr3d.noise, t->nr3d.strength));
	update(isp, ISP_NR3D_CTRL, 0xff0, ISP_NR3D_MOTION(t->nr3d.motion));
}

static void set_bnr(struct isp *isp, const struct isp_tuning *t)
{
	unsigned int i;

	for (i = 0; i < 4; i++)
		wr(isp, ISP_BNR_CHANNEL(i),
		   ISP_NR_PARAMS(t->bnr.shift, t->bnr.noise, t->bnr.strength));
}

static void set_ccm(struct isp *isp, const struct isp_tuning *t)
{
	int32_t e[2 * ISP_CCM_WORDS] = { 0 };
	unsigned int i;

	memcpy(e, t->ccm, sizeof(t->ccm));
	for (i = 0; i < ISP_CCM_WORDS; i++)
		wr(isp, ISP_CCM_BASE + 4 * i,
		   (e[2 * i] & 0x1fff) | (e[2 * i + 1] & 0x1fff) << 16);
}

/* The gains also give back the range that the black level takes */
static void set_black_and_wb(struct isp *isp, const uint16_t black[4],
			     const uint16_t wb[3])
{
	const uint16_t level[4] = { black[0], black[1], black[3], black[2] };
	const uint16_t gain[4] = { wb[0], wb[1], wb[2], wb[1] };
	uint32_t mean = (black[0] + black[1] + black[2] + black[3]) / 4;
	uint32_t scale = 0x100000 / (0x1000 - mean);
	uint32_t b[4], g[4];
	unsigned int i;

	for (i = 0; i < 4; i++) {
		b[bayer_slot[isp->bayer][i]] = level[i];
		g[bayer_slot[isp->bayer][i]] =
			min_u32(gain[i] * scale >> 8, 0x1fff);
	}
	wr(isp, ISP_BLC_01, b[0] | b[1] << 16);
	wr(isp, ISP_BLC_23, b[2] | b[3] << 16);
	wr(isp, ISP_WB_GAIN_01, g[0] | g[1] << 16);
	wr(isp, ISP_WB_GAIN_23, g[2] | g[3] << 16);
}

static void set_saturation(struct isp *isp, unsigned int sat)
{
	update(isp, ISP_SATURATION, ISP_SATURATION_MASK,
	       ISP_SATURATION_Q6(min_u32(sat, 255)));
}

static void set_apc(struct isp *isp, const struct isp_tuning *t)
{
	update(isp, ISP_APC_GAIN,
	       ISP_APC_DETAIL_GAIN_MASK | ISP_APC_EDGE_GAIN_MASK,
	       ISP_APC_GAINS(t->apc.gain[0], t->apc.gain[1]));
	update(isp, ISP_APC_DETAIL_CFG, ISP_APC_STRENGTH_MASK,
	       ISP_APC_LIMIT(t->apc.strength[0]));
	update(isp, ISP_APC_EDGE_CFG, ISP_APC_STRENGTH_MASK,
	       ISP_APC_LIMIT(t->apc.strength[1]));
	update(isp, ISP_PIPE_CTRL, ISP_PIPE_APC_BYPASS, 0);
}

/*
 * The noise level goes linearly from none at black to the first at KNEE0
 * and the second at KNEE1, and stays there.
 */
static void set_ynr(struct isp *isp, const struct isp_tuning *t)
{
	static const uint16_t weight[ISP_YNR_LUT_POINTS] = {
		96, 96, 80, 80, 64, 64, 48, 48, 32, 32, 16, 16, 5, 5, 5, 5,
	};
	uint32_t y0 = t->ynr.noise[0], y1 = t->ynr.noise[1];
	unsigned int band, i;

	update(isp, ISP_YNR_TH0, ISP_YNR_TH0_MASK,
	       ISP_YNR_THRESHOLD0(t->ynr.threshold[0]));
	wr(isp, ISP_YNR_TH12, ISP_YNR_THRESHOLDS12(t->ynr.threshold[1],
						   t->ynr.threshold[2]));
	update(isp, ISP_YNR_MODE, ISP_YNR_MODE_MASK, 0);
	wr(isp, ISP_YNR_CURVE0,
	   ISP_YNR_INITIAL_SLOPE_Q8(min_u32((y0 << 8) / YNR_KNEE0, 0x3ff)));
	wr(isp, ISP_YNR_CURVE1,
	   ISP_YNR_SEGMENT(YNR_KNEE0, y0,
			   min_u32(((y1 - y0) << 8) / (YNR_KNEE1 - YNR_KNEE0),
				   0x3ff)));
	wr(isp, ISP_YNR_CURVE2, ISP_YNR_SEGMENT(YNR_KNEE1, y1, 0));
	for (band = 0; band < ISP_YNR_BANDS; band++) {
		uint32_t s = t->ynr.strength[band];

		for (i = 0; i < ISP_YNR_LUT_POINTS; i += 2)
			wr(isp, ISP_YNR_LUT(band) + 2 * i,
			   min_u32(weight[i] * s >> 6, 0x3ff) |
			   min_u32(weight[i + 1] * s >> 6, 0x3ff) << 16);
	}
	update(isp, ISP_PIPE_CTRL, ISP_PIPE_YNR_BYPASS, 0);
}

static void set_cnr(struct isp *isp, const struct isp_tuning *t)
{
	wr(isp, ISP_CNR_TH, ISP_CNR_THRESHOLDS(t->cnr.threshold[1],
					       t->cnr.threshold[0]));
	update(isp, ISP_CNR_CFG, ISP_CNR_STRENGTH_MASK | ISP_CNR_FMT_MASK,
	       ISP_CNR_STRENGTH(t->cnr.strength) |
	       (rd(isp, ISP_CSC_CTRL) & ISP_CSC_CTRL_FMT_MASK));
	update(isp, ISP_PIPE_CTRL, ISP_PIPE_CNR_BYPASS, 0);
}

static void set_bayer(struct isp *isp)
{
	update(isp, ISP_BAYER_FMT, 0x1e, isp->bayer << 1 | isp->bayer << 3);
	update(isp, ISP_RGBA_CTRL, ISP_RGBA_BAYER_MASK, isp->bayer << 14);
}

#define CHANGED(field) \
	(all || memcmp(&t->field, &old->field, sizeof(t->field)))

/* Writes what differs from the last time, everything with all set */
void regs_apply(struct isp *isp, bool all)
{
	const struct isp_tuning *t = &isp->tuning, *old = &isp->applied.tuning;
	uint32_t gain = isp->dgain << 3 | isp->dgain << 19;

	if (all || isp->bayer != isp->applied.bayer)
		set_bayer(isp);
	if (CHANGED(nr3d))
		set_nr3d(isp, t);
	if (CHANGED(bnr))
		set_bnr(isp, t);
	if (CHANGED(ccm))
		set_ccm(isp, t);
	if (CHANGED(black) || isp->bayer != isp->applied.bayer ||
	    memcmp(isp->wb, isp->applied.wb, sizeof(isp->wb)))
		set_black_and_wb(isp, t->black, isp->wb);
	if (CHANGED(sat))
		set_saturation(isp, t->sat);
	if (CHANGED(apc))
		set_apc(isp, t);
	if (CHANGED(hlr))
		update(isp, ISP_HLR_CFG, ISP_HLR_THRESHOLD_MASK, t->hlr);
	if (CHANGED(ynr))
		set_ynr(isp, t);
	if (CHANGED(cnr))
		set_cnr(isp, t);
	if (all || isp->dgain != isp->applied.dgain) {
		wr(isp, ISP_GAIN_0, gain);
		wr(isp, ISP_GAIN_1, gain);
	}

	isp->applied.tuning = *t;
	isp->applied.dgain = isp->dgain;
	isp->applied.bayer = isp->bayer;
	memcpy(isp->applied.wb, isp->wb, sizeof(isp->wb));
}

/* Everything, for a stopped image processor */
void regs_init(struct isp *isp)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(isp_defaults); i++)
		wr(isp, isp_defaults[i].reg, isp_defaults[i].value);
	set_curve(isp, ISP_LTM_Y_CURVE_WORD(0), isp_ltm_y,
		  ARRAY_SIZE(isp_ltm_y));
	set_curve(isp, ISP_LTM_SAT_CURVE_WORD(0), isp_ltm_saturation,
		  ARRAY_SIZE(isp_ltm_saturation));
	for (i = 0; i + 1 < ARRAY_SIZE(isp_ltm_lut); i++)
		wr(isp, ISP_LTM_LUT(i), ISP_LTM_CURVE_PAIR(isp_ltm_lut[i],
							   isp_ltm_lut[i + 1]));
	wr(isp, 0x178, 0x44);
	wr(isp, ISP_BAYER_FMT, (0x0a71eb14 | ISP_BAYER_NR3D_BYPASS) & ~0x1e);
	wr(isp, ISP_PIPE_CTRL, 0x610);
	set_geometry(isp);

	wr(isp, ISP_NR3D_COEFF_ADDR, isp->nr3d_coeff.addr);
	wr(isp, ISP_NR3D_BUF_ADDR, isp->nr3d.addr);
	regs_stats_slot(isp, 0);

	set_ltm_range(isp);
	set_gamma(isp);
	set_pfc(isp);
	update(isp, ISP_LUMA_ADJ, ISP_CONTRAST_MASK | ISP_BRIGHTNESS_MASK, 64);
	wr(isp, ISP_CHROMA_OFFSET, ISP_CHROMA_NEUTRAL);
	regs_apply(isp, true);

	/* The filter has no picture to look back at yet */
	update(isp, ISP_NR3D_CTRL, ISP_NR3D_FIRST_FRAME, ISP_NR3D_FIRST_FRAME);
	update(isp, ISP_BAYER_FMT, ISP_BAYER_NR3D_BYPASS, 0);
}

void regs_nr3d_history(struct isp *isp)
{
	update(isp, ISP_NR3D_CTRL, ISP_NR3D_FIRST_FRAME, 0);
}

/* Where the statistics go from the next picture start on */
void regs_stats_slot(struct isp *isp, unsigned int slot)
{
	uint32_t addr = isp->stats.addr + slot * STATS_SLOT_SIZE;

	wr(isp, ISP_STAT_ADDR0, addr + STATS_BANK0);
	wr(isp, ISP_STAT_ADDR1, addr + STATS_BANK1);
}

/* Each site has 4 KiB of cells: the sum, the count, the maximum, the minimum */
void regs_read_grid(struct isp *isp, unsigned int slot, struct fh8626_grid *grid)
{
	const volatile uint32_t *base = (void *)((uint8_t *)isp->stats.map +
				slot * STATS_SLOT_SIZE + STATS_BANK0);
	unsigned int i, c;

	for (i = 0; i < GRID_CELLS; i++) {
		uint32_t mean[4], max = 0;

		for (c = 0; c < 4; c++) {
			const volatile uint32_t *cell = base + i * 4 +
				bayer_slot[isp->bayer][c] * 0x400;
			uint32_t count = cell[1], top = cell[2];

			mean[c] = count ? min_u32(((uint64_t)cell[0] << 4) /
						  count, GRID_MEAN_MAX) : 0;
			if (top > max)
				max = top;
		}
		grid->r[i] = mean[0];
		grid->g[i] = (mean[1] + mean[3]) / 2;
		grid->b[i] = mean[2];
		grid->max[i] = min_u32(max, GRID_MEAN_MAX);
	}
	grid->motion_valid = true;
	grid->motion_total = MOTION_WORDS * 32;
	grid->motion_blocks = isp->motion_blocks;
}

unsigned int regs_motion_blocks(struct isp *isp)
{
	unsigned int i, n = 0;

	for (i = 0; i < MOTION_WORDS; i++)
		n += __builtin_popcount(rd(isp, ISP_MOTION_MAP + 4 * i));

	return n;
}
