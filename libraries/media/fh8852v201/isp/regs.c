// SPDX-License-Identifier: GPL-2.0-only
/*
 * The image processor's registers. What they do was found by Peter Heinrich
 * on an FH8626V200 camera, the same chip.
 *
 * Copyright (C) 2026 OpenIPC
 */
#include <math.h>

#include "fh_media_uapi.h"
#include "isp.h"

#define INPUT			0x028
#define INPUT_BAYER_MASK	0x1e
#define INPUT_BAYER(b)		((b) << 1 | (b) << 3)
#define BLACK_01		0x13c	/* 10 bits a site */
#define BLACK_23		0x140
#define STAT_GRID_ADDR		0x4ec
#define STAT_ADDR		0x524
#define WB_01			0x570	/* Q9 a site */
#define WB_23			0x574
#define SATURATION		0x600	/* Q8 */
#define SATURATION_MAX		0x1c0	/* false colours from 0x1ff on */
#define GAMMA			0x690
#define GAMMA_POINTS		256
#define GAMMA_LAST		0x890	/* the last point, and its place */
#define GAMMA_LAST_PLACE	4064
#define CURVE(c)		(0x1a40 + (c) * 0x140)	/* R, G and B */
#define CURVE_POINTS		160
#define CCM			0xa30
#define RGB_TO_YUV		0xa60	/* Q10, two a register */
#define YC_ADJUST		0xe00
#define YC_ADJUST_MASK		0x00ff03ff
#define CHROMA_GAIN		0xe08	/* Q7 */
#define CHROMA_GAIN_MASK	0x3ff

/* The physical 2x2 site of the colours R, G, B and the second G */
static const uint8_t bayer_slot[4][4] = {
	{ 0, 1, 3, 2 }, { 1, 0, 2, 3 }, { 3, 2, 0, 1 }, { 2, 3, 1, 0 },
};

/*
 * BT.601. After a reset the Cr row is 1.41 times this one, which turns the
 * hues: orange red into crimson.
 */
static const uint32_t rgb_to_yuv[] = {
	0x02590132, 0x0f680074, 0x01c00ed7, 0x0e8801c0, 0x00000fb7,
};

static void wr(struct isp *isp, unsigned int reg, uint32_t val)
{
	isp->regs[reg / 4] = val;
}

static void update(struct isp *isp, unsigned int reg, uint32_t mask,
		   uint32_t val)
{
	wr(isp, reg, (isp->regs[reg / 4] & ~mask) | (val & mask));
}

static uint32_t min_u32(uint32_t a, uint32_t b)
{
	return a < b ? a : b;
}

/* The gains also give back the range that the black level takes */
static void set_levels(struct isp *isp, const struct isp_look *l)
{
	const uint16_t level[4] = {
		l->black[0], l->black[1], l->black[3], l->black[2],
	};
	const uint16_t gain[4] = { l->wb[0], l->wb[1], l->wb[2], l->wb[1] };
	uint32_t mean = (level[0] + level[1] + level[2] + level[3]) / 4;
	uint32_t b[4], g[4];
	unsigned int i;

	for (i = 0; i < 4; i++) {
		unsigned int site = bayer_slot[l->bayer][i];

		b[site] = min_u32(level[i] / 4, 1023);
		g[site] = min_u32((uint64_t)gain[i] * l->dgain * 4096 /
				  (64 * (4096 - mean)), 0x1fff);
	}
	wr(isp, BLACK_01, b[0] | b[1] << 16);
	wr(isp, BLACK_23, b[2] | b[3] << 16);
	wr(isp, WB_01, g[0] | g[1] << 16);
	wr(isp, WB_23, g[2] | g[3] << 16);
}

/*
 * For the two halves of the saturation. An SC2336's are the vendor's program's
 * at a low gain: 0xa0 and 0xf0 where the tuning has 0x120.
 */
static uint32_t saturation(const struct isp *isp, const struct isp_look *l)
{
	uint32_t sat = min_u32(l->sat * 4, SATURATION_MAX);

	if (!(isp->filters & FH_ISP_TONE_MAPPING))
		return sat;
	if (!isp->sc2336)
		return sat * 0x10001;
	return sat * 5 / 9 << 16 | sat * 5 / 6;
}

/* Writes what differs from the last time, everything with all set */
void regs_apply(struct isp *isp, bool all)
{
	const struct isp_look *l = &isp->look, *old = &isp->applied;
	unsigned int i;

	if (all || l->bayer != old->bayer)
		update(isp, INPUT, INPUT_BAYER_MASK, INPUT_BAYER(l->bayer));
	if (all || l->bayer != old->bayer || l->dgain != old->dgain ||
	    memcmp(l->wb, old->wb, sizeof(l->wb)) ||
	    memcmp(l->black, old->black, sizeof(l->black)))
		set_levels(isp, l);
	if (all || memcmp(l->ccm, old->ccm, sizeof(l->ccm)))
		for (i = 0; i < CCM_COEFFS; i += 2)
			wr(isp, CCM + 2 * i, (l->ccm[i] & 0x1fff) |
			   (uint32_t)(l->ccm[i + 1] & 0x1fff) << 16);
	if (all || l->sat != old->sat)
		wr(isp, SATURATION, saturation(isp, l));
	if (all || l->contrast != old->contrast ||
	    l->brightness != old->brightness)
		update(isp, YC_ADJUST, YC_ADJUST_MASK,
		       min_u32(l->contrast, 0x3ff) |
		       (uint32_t)(l->brightness & 0xff) << 16);
	if (all || l->chroma != old->chroma)
		update(isp, CHROMA_GAIN, CHROMA_GAIN_MASK, l->chroma);
	noise_apply(isp, all);
	blocks_apply(isp, all ? ~0U : 0);
	isp->applied = *l;
}

/* From 0 to 1, a power with a soft start */
static double lift(double x, double toe, double power)
{
	double low = pow(toe, power);

	return (pow(x + toe, power) - low) / (pow(1 + toe, power) - low);
}

/*
 * The colours' curve, and the one behind the tone mapping. Neither has its
 * points at even distances: there are 64 single steps, then longer ones. The
 * driver fills the first as if they were even, which makes a strong lift of
 * the shadows out of its straight line. Without the tone mapping the picture
 * needs that. With it the picture is washed out, and these two are close to
 * the vendor's for an SC2336.
 */
static void set_curves(struct isp *isp, bool tone)
{
	uint32_t p[CURVE_POINTS], t[GAMMA_POINTS + 1];
	unsigned int i, c;

	for (i = 0; i < CURVE_POINTS; i++) {
		unsigned int x = i < 64 ? i : i < 112 ? 64 + (i - 64) * 4 :
				 256 + (i - 112) * 16;

		p[i] = lround(4095 * (tone ? lift(x / 1023.0, 1 / 19.0, 0.38) :
				      i / (CURVE_POINTS - 1.0)));
	}
	for (c = 0; c < 3; c++)
		for (i = 0; i < CURVE_POINTS; i += 2)
			wr(isp, CURVE(c) + 2 * i, p[i] | p[i + 1] << 16);
	if (!tone)
		return;

	/* 64 steps of 1, then 32 each of 2, 4, 8, 16, 32 and 64 */
	for (i = 0; i <= GAMMA_POINTS; i++) {
		unsigned int part = i < 64 ? 0 : (i - 64) / 32;
		unsigned int x = i < 64 ? i :
				 (64 << part) + (i % 32 << (part + 1));

		t[i] = lround(65535 * lift(x / 4096.0, 1 / 160.0, 0.5));
	}
	for (i = 0; i < GAMMA_POINTS; i += 2)
		wr(isp, GAMMA + 2 * i, t[i] | t[i + 1] << 16);
	wr(isp, GAMMA_LAST, t[GAMMA_POINTS] | GAMMA_LAST_PLACE << 16);
}

/* Behind the driver's neutral settings, for a stopped image processor */
void regs_init(struct isp *isp)
{
	uint32_t p[GAMMA_POINTS];
	unsigned int i;

	/* The stage before it lifts the shadows more than it should */
	for (i = 0; i < GAMMA_POINTS; i++)
		p[i] = lround(65535 * pow(i / (GAMMA_POINTS - 1.0), 1.7));
	for (i = 0; i < GAMMA_POINTS; i += 2)
		wr(isp, GAMMA + 2 * i, p[i] | p[i + 1] << 16);
	if (isp->sc2336 && isp->filters & FH_ISP_TONE_MAPPING)
		set_curves(isp, true);
	for (i = 0; i < sizeof(rgb_to_yuv) / sizeof(rgb_to_yuv[0]); i++)
		wr(isp, RGB_TO_YUV + 4 * i, rgb_to_yuv[i]);
	noise_init(isp);
	blocks_init(isp, ~0U);
	regs_stats_slot(isp, 0);
	regs_apply(isp, true);
}

/*
 * Blocks that the driver has switched while pictures run. The one that goes
 * gets its neutral settings first, the one that comes all of its registers.
 * Those of the tone mapping are there: it has been on before.
 */
void regs_switch(struct isp *isp, uint32_t filters)
{
	const uint32_t noise = FH_ISP_NR_SPATIAL | FH_ISP_NR_TEMPORAL;
	uint32_t on = filters & ~isp->filters;
	bool first = on & noise && !(isp->filters & noise);

	if ((filters ^ isp->filters) & FH_ISP_TONE_MAPPING) {
		isp->applied.sat = ~0U;
		if (isp->sc2336)
			set_curves(isp, filters & FH_ISP_TONE_MAPPING);
	}
	isp->nr3d_mine = false;
	isp->begin = isp->ends;
	isp->filters |= filters;
	if (first)
		noise_init(isp);
	noise_apply(isp, first || on & FH_ISP_NR_TEMPORAL);
	blocks_init(isp, on & ~FH_ISP_TONE_MAPPING);
	blocks_apply(isp, on);
	isp->applied.noise = isp->look.noise;
	isp->applied.blocks = isp->look.blocks;
	isp->filters = filters;
}

/* Where the statistics go from the next picture on */
void regs_stats_slot(struct isp *isp, unsigned int slot)
{
	uint32_t addr = isp->stats_addr + slot * STATS_SLOT_SIZE;

	wr(isp, STAT_ADDR, addr);
	wr(isp, STAT_GRID_ADDR, addr + STATS_GRID);
}

/*
 * Each site has 4 KiB of cells: the sum, the count, the maximum, the minimum.
 * They are of 10-bit samples, the controllers expect 12 bits. They expect the
 * digital gain in them as well, which is in the white balance here.
 */
void regs_read_grid(struct isp *isp, unsigned int slot, unsigned int dgain)
{
	const volatile uint32_t *base = (void *)((uint8_t *)isp->stats +
				slot * STATS_SLOT_SIZE + STATS_GRID);
	struct fh8626_grid *grid = &isp->grid;
	unsigned int i, c;

	for (i = 0; i < GRID_CELLS; i++) {
		uint32_t mean[4], max = 0;

		for (c = 0; c < 4; c++) {
			const volatile uint32_t *cell = base + i * 4 +
				bayer_slot[isp->applied.bayer][c] * 0x400;
			uint32_t count = cell[1], top = cell[2];

			mean[c] = count ? min_u32((uint64_t)cell[0] * dgain /
						  count,
						  GRID_MEAN_MAX) : 0;
			if (top > max)
				max = top;
		}
		grid->r[i] = mean[0];
		grid->g[i] = (mean[1] + mean[3]) / 2;
		grid->b[i] = mean[2];
		grid->max[i] = min_u32(max * dgain / 16, GRID_MEAN_MAX);
	}
	grid->motion_valid = false;
}
