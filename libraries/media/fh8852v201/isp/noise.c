// SPDX-License-Identifier: GPL-2.0-only
/*
 * The noise filters: temporal and spatial on the sensor's pattern, then one
 * for luma and one for chroma. What the registers are was read out of the
 * vendor's program for the same chip. The settings are not: they have not
 * been looked at on a camera.
 *
 * Copyright (C) 2026 OpenIPC
 */
#include <math.h>

#include "fh_media_uapi.h"
#include "isp.h"

#define SIZE			0x138

/* Temporal: a grid of means over columns, rows and levels of light */
#define NR			0x250
#define NR_ON			0x2001
#define NR_BYPASS		0x2
#define NR_RATIO(v)		((v) << 3)
#define NR_BLEND_2D(v)		((v) << 8)
#define NR_MOTION		0x00ff0000
#define NR3D_SHOT(n)		(0x254 + (n) * 4)
#define NR3D_FLOOR(n)		(0x25c + (n) * 4)
#define NR3D_LEVEL		0x26c
#define NR3D_MOTION		0x278
#define NR3D_CURVE(n)		(0x27c + (n) * 4)
#define NR3D_CURVE_POINTS	27
#define NR3D_GRID		0x2ac
#define NR3D_GRID_SECOND	0x24
#define GRID_COUNT		0x00
#define GRID_CELL		0x04
#define GRID_LEVEL		0x08
#define GRID_SCALE_XY		0x0c
#define GRID_SCALE_L		0x10
#define NR3D_WEIGHT(n)		(0x2c0 + (n) * 4)

#define NR2D_CTRL		0x400
#define NR2D_NOISE(n)		(0x404 + (n) * 4)
#define NR2D_SHIFT		10

#define YNR_MODE		0xaac
#define YNR_THRESHOLD0		0xab0
#define YNR_THRESHOLD12		0xab4
#define YNR_THRESHOLD_OFF	16		/* as behind a reset */
#define YNR_MOTION		0xab8
#define YNR_STRENGTH(b)		(0xac8 + (b) * 0x20)

#define CNR_STRENGTH		0xb28
#define CNR_FIXED(n)		(0xb2c + (n) * 4)
#define CNR_SATURATION		0xb40
#define CNR_MOTION		0xb44
#define CNR_DECAY(n)		(0xb4c + (n) * 4)
#define CNR_DECAY_POINTS	112

#define NR_ANY			(FH_ISP_NR_SPATIAL | FH_ISP_NR_TEMPORAL)

static void wr(struct isp *isp, unsigned int reg, uint32_t val)
{
	isp->regs[reg / 4] = val;
}

static uint32_t min_u32(uint32_t a, uint32_t b)
{
	return a < b ? a : b;
}

/* Between the nodes, which are gains of 1, 2, 4 and so on; Q6 */
unsigned int at_gain(const uint8_t *map, unsigned int gain)
{
	unsigned int node = 25 - __builtin_clz(gain), base = 64 << node;

	return (map[node] * (2 * base - gain) + map[node + 1] * (gain - base) +
		base / 2) / base;
}

void noise_default(struct isp_block_cfg *cfg)
{
	static const uint8_t curve[GAIN_NODES] = {
		0, 1, 1, 2, 2, 3, 3, 4, 4, 4, 4, 4,
	};
	static const uint8_t nr2d[GAIN_NODES] = {
		4, 6, 8, 12, 16, 20, 24, 28, 32, 36, 40, 48,
	};
	static const uint8_t cnr[GAIN_NODES] = {
		4, 4, 6, 10, 16, 20, 26, 32, 40, 48, 56, 64,
	};

	cfg->nr3d.bGainMappingEn = 1;
	cfg->nr3d.u08CoeffMapIdx = 1;
	cfg->nr3d.u08RefCoeffRatio = 8;
	cfg->nr3d.u08Dc = 12;
	cfg->nr3d.u08MtStr = 16;
	memcpy(cfg->nr3d.u08CoefIdxMap, curve, sizeof(curve));
	memset(cfg->nr3d.u08MtStrMap, 16, sizeof(cfg->nr3d.u08MtStrMap));

	cfg->nr2d.bGainMappingEn = 1;
	cfg->nr2d.u08Str = nr2d[0];
	memcpy(cfg->nr2d.u08StrMap, nr2d, sizeof(nr2d));

	cfg->cnr.bGainMappingEn = 1;
	cfg->cnr.u08CnrStr = cnr[0];
	cfg->cnr.u08ColThl = 24;
	cfg->cnr.u08ColThh = 48;
	memcpy(cfg->cnr.u08StrMap, cnr, sizeof(cnr));
	memset(cfg->cnr.u08ColThlMap, 24, sizeof(cfg->cnr.u08ColThlMap));
	memset(cfg->cnr.u08ColThhMap, 48, sizeof(cfg->cnr.u08ColThhMap));
}

static uint64_t square_of(unsigned int gain)
{
	return (uint64_t)gain * gain;
}

/*
 * What noise is taken to be at a total gain, Q6: one part grows with the
 * light and with the gain, the other by the square of the gain above a base.
 * At 1x that is what the vendor's program starts with.
 */
void noise_update(struct isp *isp, const struct isp_block_cfg *config,
		  unsigned int gain)
{
	const ISP_NR3D_CFG *cfg = &config->nr3d;
	const ISP_CNR_CFG *cnr = &config->cnr;
	bool spatial = isp->target & FH_ISP_NR_SPATIAL;
	bool every = isp->target & FH_ISP_NR_SPATIAL_ALL;
	struct isp_noise *n = &isp->look.noise;
	const struct isp_tuning *t = &isp->tuning;
	uint64_t square = square_of(gain);
	unsigned int s;

	n->nr3d.curve = cfg->u08CoeffMapIdx;
	s = cfg->u08MtStr;
	if (cfg->bGainMappingEn) {
		n->nr3d.curve = at_gain(cfg->u08CoefIdxMap, gain);
		s = at_gain(cfg->u08MtStrMap, gain);
	}
	if (isp->sc2336 && n->nr3d.curve)
		n->nr3d.curve--;
	n->nr3d.curve = min_u32(n->nr3d.curve, NR3D_CURVES - 1);
	n->nr3d.ratio = min_u32(cfg->u08RefCoeffRatio * 2, 31);
	n->nr3d.dc = cfg->u08Dc;
	n->nr3d.shot = min_u32((s * (128 + 2 * gain) + 8) / 16, 0x3fff);
	square = s * (128 + (square + 0x1000) / 0x2000) / 16;
	n->nr3d.floor = square > 0x7ffff ? 0x7ffff : square;

	/* A filter that is off has what there is behind a reset */
	n->nr2d = 0;
	memset(&n->ynr, 0, sizeof(n->ynr));
	/* With thresholds of 0 it blurs the most, with no strength as well */
	for (s = 0; s < 3; s++)
		n->ynr.threshold[s] = YNR_THRESHOLD_OFF;
	memset(&n->cnr, 0, sizeof(n->cnr));
	if (spatial && (every || config->nr2d.bNR2DEn)) {
		s = config->nr2d.bGainMappingEn ?
		    at_gain(config->nr2d.u08StrMap, gain) :
		    config->nr2d.u08Str;
		n->nr2d = (uint32_t)NR2D_SHIFT << 28 |
			  min_u32((s * (16 + ((square_of(gain) + 0x20000) >>
					      18)) + 8) / 16, 0x7ffff) << 8 |
			  min_u32((s * (16 + (gain + 128) / 256) + 8) / 16,
				  255);
	}
	if (spatial && (every || config->ynr.bYnrEn)) {
		memcpy(n->ynr.threshold, t->ynr.threshold,
		       sizeof(n->ynr.threshold));
		memcpy(n->ynr.strength, t->ynr.strength,
		       sizeof(n->ynr.strength));
		if (isp->sc2336) {
			n->ynr.threshold[0] = 24;
			n->ynr.threshold[1] = n->ynr.threshold[2] = 12;
			n->ynr.strength[1] = n->ynr.strength[2] = 0;
		}
	}
	if (spatial && (every || cnr->bCnrEn)) {
		bool map = cnr->bGainMappingEn;

		n->cnr.strength = map ? at_gain(cnr->u08StrMap, gain) :
					cnr->u08CnrStr;
		n->cnr.strength = n->cnr.strength ? n->cnr.strength * 4 : 1;
		n->cnr.low = map ? at_gain(cnr->u08ColThlMap, gain) :
				   cnr->u08ColThl;
		n->cnr.high = map ? at_gain(cnr->u08ColThhMap, gain) :
				    cnr->u08ColThh;
		n->cnr.low = min_u32(n->cnr.low, 254);
		if (n->cnr.high <= n->cnr.low)
			n->cnr.high = n->cnr.low + 1;
	}
}

/* The share of the present picture by how far a point is off the last one */
static void set_curve(struct isp *isp, unsigned int index)
{
	static const struct {
		float slope, middle;
	} curves[NR3D_CURVES] = {
		{ 1.36, 2.6 }, { 0.99, 3.4 }, { 0.75, 4.2 }, { 0.62, 5.0 },
		{ 0.54, 5.5 }, { 0.46, 6.2 }, { 0.40, 7.0 }, { 0.34, 8.0 },
	};
	uint32_t p[NR3D_CURVE_POINTS] = { 5, 50 };
	unsigned int i;

	for (i = 2; i < NR3D_CURVE_POINTS - 1; i++)
		p[i] = lroundf(1023 / (1 + expf(curves[index].slope *
						(curves[index].middle - i))));
	p[NR3D_CURVE_POINTS - 1] = 1023;
	/*
	 * With less than this of the present picture in it the noise does not
	 * average out: what is left of a difference rounds to nothing, and the
	 * noise of some old picture stays. 50 is too little, 120 filters less.
	 */
	for (i = 0; isp->sc2336 && i < NR3D_CURVE_POINTS; i++)
		if (p[i] < 80)
			p[i] = 80;
	for (i = 0; i < NR3D_CURVE_POINTS; i += 3)
		wr(isp, NR3D_CURVE(i / 3), p[i] | p[i + 1] << 10 |
					   p[i + 2] << 20);
}

/*
 * Cells of an even size over so many points: about the number wanted, not
 * under a least size, and the last one not too narrow. The scale is one
 * over a cell, with the shift.
 */
struct isp_grid grid_of(unsigned int points, unsigned int wanted,
			unsigned int least)
{
	struct isp_grid g;
	unsigned int log2, last;

	g.cell = min_u32((points - 1) / wanted, (points - 1) / 2);
	if (g.cell < least + 1)
		g.cell = least + 1;
	if (g.cell % 2)
		g.cell += g.cell > least + 1 ? -1 : 1;
	for (;;) {
		last = (points - g.cell / 2) % g.cell;
		if (last > 7 || !last || g.cell < least + 3)
			break;
		g.cell -= 2;
	}
	g.count = (points - 1) / g.cell + 1;
	log2 = 31 - __builtin_clz(g.cell);
	g.shift = log2 + 2;
	g.scale = ((g.cell / 2) + (1024 << log2)) / g.cell - 1;

	return g;
}

/* Two sets of the same, and what goes from a point to its cell */
void grid_write(struct isp *isp, unsigned int base, unsigned int second,
		const struct isp_grid *x, const struct isp_grid *y,
		const struct isp_grid *l)
{
	unsigned int i;

	for (i = 0; i < 2; i++) {
		unsigned int reg = base + i * second;

		wr(isp, reg + GRID_COUNT, y->count | x->count << 8 |
					  l->count << 16);
		wr(isp, reg + GRID_CELL, (y->cell - 1) | (x->cell - 1) << 16);
		wr(isp, reg + GRID_LEVEL, l->cell - 1);
	}
	wr(isp, base + GRID_SCALE_XY, y->scale | y->shift << 10 |
				      x->scale << 16 | x->shift << 26);
	wr(isp, base + GRID_SCALE_L, l->scale | l->shift << 10);
}

static void set_grid(struct isp *isp)
{
	uint32_t size = isp->regs[SIZE / 4];
	unsigned int width = (size & 0xfff) + 1;
	unsigned int height = (size >> 16 & 0xfff) + 1;
	struct isp_grid x, y, l;

	/* No more than 32 cells, and 16 levels: the driver's memory for them */
	y = grid_of(height, 13, height < 221 ? 7 : height * 10 / 315);
	x = grid_of(width, 23, width < 221 ? 7 : width * 10 / 315);
	l = grid_of(1024, 5, 66);
	grid_write(isp, NR3D_GRID, NR3D_GRID_SECOND, &x, &y, &l);
}

/* Its shift takes the number of points to a million at most */
static uint32_t level(struct isp *isp)
{
	uint32_t size = isp->regs[SIZE / 4], points, shift = 0;

	points = ((size & 0xfff) + 1) * ((size >> 16 & 0xfff) + 1);
	while (points >> shift > 0x100000)
		shift++;

	return shift << 24 | 1;
}

static void set_nr3d(struct isp *isp, bool all)
{
	const struct isp_noise *n = &isp->look.noise;
	const struct isp_noise *old = &isp->applied.noise;
	bool on = isp->filters & isp->target & FH_ISP_NR_TEMPORAL;
	uint32_t shot = n->nr3d.shot * 0x10001;
	unsigned int i;

	if (all || isp->nr3d_mine) {
		uint32_t val = NR_ON | NR_RATIO(n->nr3d.ratio) |
			       NR_BLEND_2D(25) | NR_MOTION;

		/* The driver lets it go behind the first pictures */
		if (all || !on)
			val |= NR_BYPASS;
		if (all || isp->regs[NR / 4] != val)
			wr(isp, NR, val);
	}
	if (!(isp->filters & FH_ISP_NR_TEMPORAL))
		return;
	if (all || n->nr3d.shot != old->nr3d.shot)
		for (i = 0; i < 2; i++)
			wr(isp, NR3D_SHOT(i), shot);
	if (all || n->nr3d.floor != old->nr3d.floor)
		for (i = 0; i < 4; i++)
			wr(isp, NR3D_FLOOR(i), n->nr3d.floor);
	if (all || n->nr3d.dc != old->nr3d.dc)
		wr(isp, NR3D_LEVEL, level(isp) | n->nr3d.dc << 12);
	if (all || n->nr3d.curve != old->nr3d.curve)
		set_curve(isp, n->nr3d.curve);
}

static void set_ynr(struct isp *isp)
{
	/* Less of it the lighter the point */
	static const uint16_t weight[YNR_POINTS] = {
		96, 96, 80, 80, 64, 64, 48, 48, 32, 32, 16, 16, 5, 5, 5, 5,
	};
	/* As the vendor's program has it at a gain of about 2 */
	static const uint16_t weight_sc2336[YNR_POINTS] = {
		864, 864, 864, 864, 720, 720, 720, 720,
		576, 576, 576, 576, 576, 576, 576, 576,
	};
	const uint16_t *w = isp->sc2336 ? weight_sc2336 : weight;
	const struct isp_noise *n = &isp->look.noise;
	unsigned int band, i;

	wr(isp, YNR_THRESHOLD0, (uint32_t)n->ynr.threshold[0] << 16);
	wr(isp, YNR_THRESHOLD12, n->ynr.threshold[1] |
				 (uint32_t)n->ynr.threshold[2] << 16);
	for (band = 0; band < 3; band++) {
		uint32_t s = n->ynr.strength[band];

		for (i = 0; i < YNR_POINTS; i += 2)
			wr(isp, YNR_STRENGTH(band) + 2 * i,
			   min_u32(w[i] * s >> 6, 0x3ff) |
			   min_u32(w[i + 1] * s >> 6, 0x3ff) << 16);
	}
}

static void set_cnr(struct isp *isp)
{
	const struct isp_noise *n = &isp->look.noise;

	if (!n->cnr.strength) {
		wr(isp, CNR_STRENGTH, 0);
		return;
	}
	wr(isp, CNR_STRENGTH, n->cnr.strength |
			      0x1000 / (n->cnr.high - n->cnr.low) << 16);
	wr(isp, CNR_SATURATION, 0x1414 | (uint32_t)n->cnr.low << 16 |
				(uint32_t)n->cnr.high << 24);
}

/* For a stopped image processor, behind FH_ISP_PREPARE */
void noise_init(struct isp *isp)
{
	static const uint32_t cnr_fixed[] = {
		0x02800280, 0x07800780, 0x01200120, 0x00360036, 0x00260026,
	};
	unsigned int i;

	isp->nr3d_mine = false;
	if (!(isp->filters & NR_ANY))
		return;

	if (isp->filters & FH_ISP_NR_TEMPORAL) {
		set_grid(isp);
		wr(isp, NR3D_MOTION, isp->sc2336 ? 0x80080906 : 0xc8081a0a);
		wr(isp, NR3D_WEIGHT(0), 0x3523120a);
		wr(isp, NR3D_WEIGHT(1), 0x9b5e9b5b);
		wr(isp, NR3D_WEIGHT(2), 0xff);
	}
	/* None of the others looks at what the temporal one has found */
	wr(isp, NR2D_CTRL, 0);
	wr(isp, YNR_MODE, 0);
	wr(isp, YNR_MOTION, 0);
	wr(isp, CNR_MOTION, 0);
	for (i = 0; i < 5; i++)
		wr(isp, CNR_FIXED(i), cnr_fixed[i]);
	for (i = 0; i < CNR_DECAY_POINTS; i += 2)
		wr(isp, CNR_DECAY(i / 2),
		   min_u32(1024 * exp(i / -16.0), 1023) |
		   (uint32_t)(1024 * exp((i + 1) / -16.0)) << 16);
}

void noise_apply(struct isp *isp, bool all)
{
	const struct isp_noise *n = &isp->look.noise;
	const struct isp_noise *old = &isp->applied.noise;
	unsigned int i;

	if (!(isp->filters & NR_ANY))
		return;
	set_nr3d(isp, all);
	if (all || n->nr2d != old->nr2d)
		for (i = 0; i < 4; i++)
			wr(isp, NR2D_NOISE(i), n->nr2d);
	if (all || memcmp(&n->ynr, &old->ynr, sizeof(n->ynr)))
		set_ynr(isp);
	if (all || memcmp(&n->cnr, &old->cnr, sizeof(n->cnr)))
		set_cnr(isp);
}
