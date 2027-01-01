// SPDX-License-Identifier: GPL-2.0-only
/*
 * Wrong pixels, sharpening and local tone mapping, each for itself and only
 * when the driver says so. The registers were read out of the vendor's
 * program for the same chip; the sharpening is the FH8626V100's, at other
 * addresses. The settings have not been looked at on a camera.
 *
 * Copyright (C) 2026 OpenIPC
 */

#include "fh_media_uapi.h"
#include "isp.h"

#define SIZE			0x138

/* The lower a threshold, the more is taken for wrong */
#define DPC_CTRL		0x1c0
#define DPC_PAIRS		0x1
#define DPC_MODE(m)		((m) << 1)
#define DPC_MODE_MASK		0x7
#define DPC_LIGHT0		0x1c4
#define DPC_LIGHT1(n)		(0x1c8 + (n) * 4)
#define DPC_DARK0		0x1d0
#define DPC_DARK1(n)		(0x1d4 + (n) * 4)
/* Against flicker, and a median mixed in: both off */
#define DPC_FLICKER		0x1dc
#define DPC_FLICKER_SLOPE	0x1e0
#define DPC_MEDIAN		0x1e4
#define DPC_MEDIAN_STRENGTH	0x1e8

/* Detail, then edge: a filter, how much goes through it, and the limits */
#define APC_GAIN		0xc2c
#define APC_PATH(p, n)		(0xc30 + (p) * 0x20 + (n) * 4)
#define APC_PATH_WORDS		8
#define APC_LIMIT_WORD		6
#define APC_MORE(n)		(0xc70 + (n) * 4)

#define TONE_FIRST		0x594
#define TONE_DETAIL		0x5f0
#define TONE_GRID		0x604
#define TONE_GRID_SECOND	0x20

/* Q6 of what the vendor's program starts with: less for noise */
static const uint8_t tone_detail[GAIN_NODES] = {
	64, 64, 60, 56, 48, 40, 32, 24, 20, 16, 16, 16,
};

static void wr(struct isp *isp, unsigned int reg, uint32_t val)
{
	isp->regs[reg / 4] = val;
}

static void update(struct isp *isp, unsigned int reg, uint32_t mask,
		   uint32_t val)
{
	wr(isp, reg, (isp->regs[reg / 4] & ~mask) | val);
}

void blocks_default(struct isp_block_cfg *cfg)
{
	static const uint8_t light[GAIN_NODES] = {
		96, 96, 80, 64, 56, 48, 40, 32, 28, 24, 24, 24,
	};
	static const uint8_t dark[GAIN_NODES] = {
		128, 128, 112, 96, 80, 72, 64, 56, 48, 48, 48, 48,
	};

	cfg->dpc.bGainMappingEn = 1;
	cfg->dpc.u08DpcMode = 3;
	memcpy(cfg->dpc.u08WhiteThr, light, sizeof(light));
	memcpy(cfg->dpc.u08BlackThr, dark, sizeof(dark));
	cfg->dpc.u08wdc = light[0];
	cfg->dpc.u08bdc = dark[0];
	/* The tone mapping has two enables, and is on with both */
	cfg->ltm.bLtmHwEn = 1;
}

/* A block that is off has what there is behind a reset */
void blocks_update(struct isp *isp, const struct isp_block_cfg *cfg,
		   unsigned int gain)
{
	static const uint8_t start_any[4] = { 0x80, 0x60, 0xe0, 0x80 };
	static const uint8_t start_sc2336[4] = { 0xb4, 0x5a, 0x80, 0x80 };
	const uint8_t *start = isp->sc2336 ? start_sc2336 : start_any;
	const DYNAMIC_DPC_CFG *dpc = &cfg->dpc;
	struct isp_blocks *b = &isp->look.blocks;
	const struct isp_tuning *t = &isp->tuning;
	unsigned int i, scale = at_gain(tone_detail, gain);

	/* Cleared, padding too: it is compared */
	memset(b, 0, sizeof(*b));

	b->dpc.mode = isp->target & FH_ISP_DEAD_PIXELS ?
		      dpc->u08DpcMode & 3 : 0;
	b->dpc.light[0] = dpc->bGainMappingEn ?
			  at_gain(dpc->u08WhiteThr, gain) : dpc->u08wdc;
	b->dpc.dark[0] = dpc->bGainMappingEn ?
			 at_gain(dpc->u08BlackThr, gain) : dpc->u08bdc;
	b->dpc.light[1] = b->dpc.light[0];
	b->dpc.dark[1] = b->dpc.dark[0];
	/* Noise has pairs of its own at a low gain */
	b->dpc.pairs = b->dpc.mode && gain >= 16 * 64;

	for (i = 0; i < 2; i++) {
		b->apc.gain[i] = isp->target & FH_ISP_SHARPENING ?
				 t->apc.gain[i] : 0;
		b->apc.limit[i] = t->apc.strength[i];
	}
	/* More gain than the FH8626V100's and lower limits: crisp, less grain */
	if (isp->sc2336) {
		b->apc.gain[0] = b->apc.gain[0] * 12 / 7;
		b->apc.gain[1] = b->apc.gain[1] * 20 / 8;
		b->apc.limit[0] = b->apc.limit[0] * 17 / 32;
		b->apc.limit[1] = b->apc.limit[1] * 15 / 32;
	}

	for (i = 0; i < 4; i++)
		b->tone.detail[i] = (start[i] * scale + 32) / 64;
}

static void set_dpc(struct isp *isp)
{
	const struct isp_blocks *b = &isp->look.blocks;
	unsigned int i;

	wr(isp, DPC_LIGHT0, b->dpc.light[0] * 0x10001u);
	wr(isp, DPC_DARK0, b->dpc.dark[0] * 0x10001u);
	for (i = 0; i < 2; i++) {
		wr(isp, DPC_LIGHT1(i), b->dpc.light[1] * 0x10001u);
		wr(isp, DPC_DARK1(i), b->dpc.dark[1] * 0x10001u);
	}
	update(isp, DPC_CTRL, DPC_MODE_MASK, DPC_MODE(b->dpc.mode) |
	       (b->dpc.pairs ? DPC_PAIRS : 0));
}

static void set_apc(struct isp *isp)
{
	const struct isp_blocks *b = &isp->look.blocks;
	unsigned int i;

	for (i = 0; i < 2; i++)
		update(isp, APC_PATH(i, APC_LIMIT_WORD), 0xffff0000,
		       b->apc.limit[i] * 0x01010000u);
	wr(isp, APC_GAIN, b->apc.gain[0] | b->apc.gain[1] << 8);
}

static void set_tone(struct isp *isp)
{
	const uint8_t *d = isp->look.blocks.tone.detail;

	wr(isp, TONE_DETAIL, d[0] | d[1] << 8 | d[2] << 16 |
			     (uint32_t)d[3] << 24);
}

static void init_tone(struct isp *isp)
{
	/* From 0x594 to 0x5fc, as the vendor's program starts */
	static const uint32_t first[] = {
		0x00030303, 0x001400a0, 0x00fc0de0, 0x01f80c00,
		0x00000334, 0x000003e6, 0x000000ff, 0x0006e034,
		0x000c208f, 0x00163117, 0x0022e1c4, 0x003a829d,
		0x000004a2, 0x2b211607, 0x514e4639, 0x061c394c,
		0x00067017, 0x001340ab, 0x003b0263, 0x007a2589,
		0x00d689b1, 0x00000f1e, 0x000000c7, 0x80e06080,
		0x04006480, 0x04006480, 0x00b40d9a,
	};
	static const struct {
		uint16_t reg;
		uint32_t val;
	} run[] = {
		{ 0x598, 0 }, { 0x59c, 0x00600600 }, { 0x5a0, 0x00c00600 },
		{ 0x5a8, 0 }, { 0x5ec, 0xdc }, { 0x5f4, 0x04206480 },
		{ 0x5f8, 0x04206480 }, { 0x5fc, 0x00800d48 },
	};
	uint32_t size = isp->regs[SIZE / 4];
	unsigned int width = size & 0xfff, height = size >> 16 & 0xfff, i;
	struct isp_grid x, y, l;

	for (i = 0; i < sizeof(first) / sizeof(first[0]); i++)
		wr(isp, TONE_FIRST + i * 4, first[i]);
	/* What it runs an SC2336 with where that differs */
	for (i = 0; isp->sc2336 && i < sizeof(run) / sizeof(run[0]); i++)
		wr(isp, run[i].reg, run[i].val);
	/* About 9 x 16 cells, and 8 levels: the driver's memory for them */
	y = grid_of(height + 1, 8, height / 18 - 1);
	x = grid_of(width + 1, 15, width / 18 - 1);
	l = grid_of(0x3000, 7, 0x2fff / 22 - 1);
	grid_write(isp, TONE_GRID, TONE_GRID_SECOND, &x, &y, &l);
	wr(isp, 0x618, 0x3523120a);
	wr(isp, 0x61c, 0x9b5e9b5b);
	wr(isp, 0x620, 0xff);
	wr(isp, 0x664, isp->sc2336 ? 0x00201fc0 : 0x00202200);
	wr(isp, 0x668, 0);
	wr(isp, 0x66c, 0x3f0);
}

static void init_apc(struct isp *isp)
{
	static const uint32_t path[2][APC_PATH_WORDS] = {
		{ 0x00800404, 0x007f7f7f, 0, 0x03000000,
		  0x0a140204, 0x0a141325, 0x1325, 0x03ff0004 },
		{ 0x01000404, 0x7f7f7e7e, 0x0000007f, 0x04000000,
		  0x0a140204, 0x0a141325, 0x1325, 0x03ff0000 },
	};
	/* The vendor's program's for this sensor */
	static const uint32_t path_sc2336[2][APC_PATH_WORDS] = {
		{ 0x0100080b, 0x007f7d7d, 0, 0x04000000,
		  0x15140403, 0x15142625, 0x2625, 0x03ff0000 },
		{ 0x00410408, 0x7d040303, 0x7f7e7e7d, 0x05000000,
		  0x060b0101, 0x040d060b, 0x040d, 0x03ff0000 },
	};
	static const uint32_t more_sc2336[] = { 0x00060501, 5, 0x7eff };
	unsigned int p, i;

	for (p = 0; p < 2; p++)
		for (i = 0; i < APC_PATH_WORDS; i++)
			wr(isp, APC_PATH(p, i), isp->sc2336 ?
			   path_sc2336[p][i] : path[p][i]);
	for (i = 0; isp->sc2336 && i < 3; i++)
		wr(isp, APC_MORE(i), more_sc2336[i]);
}

/* The tone mapping's only for a stopped image processor */
void blocks_init(struct isp *isp, uint32_t which)
{
	which &= isp->filters;
	if (which & FH_ISP_TONE_MAPPING)
		init_tone(isp);
	if (which & FH_ISP_SHARPENING)
		init_apc(isp);
	if (which & FH_ISP_DEAD_PIXELS) {
		wr(isp, DPC_FLICKER, 0);
		wr(isp, DPC_FLICKER_SLOPE, 0x3ff);
		wr(isp, DPC_MEDIAN, 0xffffffff);
		wr(isp, DPC_MEDIAN_STRENGTH, 0);
	}
}

/* What differs from the last time, and everything of the ones in all */
void blocks_apply(struct isp *isp, uint32_t all)
{
	const struct isp_blocks *b = &isp->look.blocks;
	const struct isp_blocks *old = &isp->applied.blocks;
	uint32_t on = isp->filters;

	all &= on;
	if (all & FH_ISP_DEAD_PIXELS || (on & FH_ISP_DEAD_PIXELS &&
	    memcmp(&b->dpc, &old->dpc, sizeof(b->dpc))))
		set_dpc(isp);
	if (all & FH_ISP_SHARPENING || (on & FH_ISP_SHARPENING &&
	    memcmp(&b->apc, &old->apc, sizeof(b->apc))))
		set_apc(isp);
	if (all & FH_ISP_TONE_MAPPING || (on & FH_ISP_TONE_MAPPING &&
	    memcmp(&b->tone, &old->tone, sizeof(b->tone))))
		set_tone(isp);
}
