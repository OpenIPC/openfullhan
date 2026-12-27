// SPDX-License-Identifier: GPL-2.0
/*
 * Filter coefficients for the scalers, for a given size in and out: a sinc
 * under a Hamming window, 16 phases of 8 or 4 taps, each phase adding up to
 * 256. Molchip has this in a module of its own, sccoef_calc.ko, without
 * source. This is new code that gives the same numbers.
 */

#include <linux/kernel.h>
#include <linux/math64.h>
#include <linux/string.h>

#include "vppu_mpp.h"

#define PHASES			16
#define MAX_TAPS		8

/* sin(x) * 2^21 for a quarter turn in 4096 steps */
#define SIN_STEPS		4096
#define SIN_BITS		21
static s32 sin_tbl[SIN_STEPS + 1];

#define PI_Q60			3622009729038561421ULL	/* pi * 2^60 */

/* The Taylor series in fixed point, 60 bits after the point */
static s32 sin_entry(u32 i)
{
	u64 x = mul_u64_u32_shr(PI_Q60, i, 13);		/* i / 4096 * pi / 2 */
	u64 x2 = mul_u64_u64_shr(x, x, 60);
	u64 term = x;
	s64 sum = x;
	u32 k;

	for (k = 2; term; k += 2) {
		term = div_u64(mul_u64_u64_shr(term, x2, 60), k * (k + 1));
		sum += k & 2 ? -(s64)term : (s64)term;
	}
	return (sum + (1LL << (60 - SIN_BITS - 1))) >> (60 - SIN_BITS);
}

void scaler_coef_init(void)
{
	u32 i;

	for (i = 0; i <= SIN_STEPS; i++)
		sin_tbl[i] = sin_entry(i);
}

/* a is a part of a turn of 2^bits, up to a quarter */
static s32 sin_quadrant(u32 a, u32 bits)
{
	u32 i, frac;

	a <<= SIN_BITS - bits;
	i = a >> 7;
	if (i >= SIN_STEPS)
		return sin_tbl[SIN_STEPS];
	frac = a & 0x7f;
	return (u32)(sin_tbl[i] * (0x80 - frac) + sin_tbl[i + 1] * frac + 0x40) >> 7;
}

static s32 sin_turn(s32 v, u32 bits)
{
	u32 half = 1u << (bits - 1);
	u32 a = abs(v) & (2 * half - 1);
	s32 s;

	if (a <= half / 2)
		s = sin_quadrant(a, bits);
	else if (a <= half)
		s = sin_quadrant(half - a, bits);
	else if (a <= half * 3 / 2)
		s = -sin_quadrant(a - half, bits);
	else
		s = -sin_quadrant(2 * half - a, bits);
	return v < 0 ? -s : s;
}

/* 1024 times the window, x being a part of 1024 */
static s32 hamming(u32 x)
{
	return 0x229 - ((sin_turn(x + 0x100, 10) * 0x1d7 + 0x200000) >> SIN_BITS);
}

static void resample_coef(s16 *out, u32 taps, u32 in, u32 osize, u32 level)
{
	u32 cnt = taps * PHASES, mid = cnt / 2, half = taps / 2;
	u64 r_out = div_u64((u64)osize << 20, max(in, osize)) * level;
	u64 r_in = div_u64(1 << 20, in) * level;
	s32 a[MAX_TAPS * PHASES], sum;
	u32 i, j, n;

	a[mid] = (osize << 16) / max(in, osize);
	for (i = 1; i <= mid; i++) {
		s32 num = sin_turn(div_u64(r_out * i, 0x100), SIN_BITS);
		s32 den = in * sin_turn(div_u64(r_in * i, 0x100), SIN_BITS);

		a[mid - i] = den ? div_s64((s64)num << 16, den) : 0;
		if (i < mid)
			a[mid + i] = a[mid - i];
	}
	for (i = 0; i < cnt; i++)
		a[i] = a[i] * hamming((i << 10) / cnt) >> 10;

	for (i = 0; i < PHASES; i++, out += taps) {
		s32 off = -0x100, step;

		for (j = 0, sum = 0; j < taps; j++)
			sum += a[i + j * PHASES];
		sum = max(sum, 1);
		for (j = 0; j < taps; j++) {
			out[j] = div_s64((s64)a[i + j * PHASES] << 8, sum);
			off += out[j];
		}
		/* Spread what rounding left, from the middle outwards */
		step = off < 0 ? 1 : -1;
		if (off & 1) {
			off += step;
			out[half] += step;
		}
		n = abs(off / 2);
		if (n <= half) {
			for (j = 0; j < n; j++) {
				out[half - 1 - j] += step;
				out[half + j] += step;
			}
			out[half] = min_t(s16, out[half], 0xff);
		}
		for (j = 0; j < half; j++)
			swap(out[j], out[taps - 1 - j]);
	}
}

int scaler_coef(vppu_scaling_coef_t *coef, u32 in_w, u32 in_h, u32 out_w,
		u32 out_h, u32 level)
{
	if (!in_w || !in_h || !out_w || !out_h)
		return -EINVAL;

	resample_coef(coef->hor_y[0], 8, in_w, out_w, 0x10);
	resample_coef(coef->hor_c[0], 4, in_w, out_w, 0x10);
	resample_coef(coef->vert_y[0], 4, in_h, out_h, level);
	memcpy(coef->vert_c, coef->vert_y, sizeof(coef->vert_c));
	return 0;
}
