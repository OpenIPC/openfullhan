// SPDX-License-Identifier: GPL-2.0-only
/*
 * JPEG quantisers, the picture's size and the MJPEG rate
 *
 * Copyright (C) 2026 Difan Zhang
 * Copyright (C) 2026 OpenIPC
 */

#include <math.h>
#include <stdlib.h>

#include "dsp.h"

static const uint8_t zigzag[64] = {
	 0,  1,  8, 16,  9,  2,  3, 10,
	17, 24, 32, 25, 18, 11,  4,  5,
	12, 19, 26, 33, 40, 48, 41, 34,
	27, 20, 13,  6,  7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36,
	29, 22, 15, 23, 30, 37, 44, 51,
	58, 59, 52, 45, 38, 31, 39, 46,
	53, 60, 61, 54, 47, 55, 62, 63,
};

/* ITU-T T.81 Annex K */
static const uint8_t luma[64] = {
	16,  11,  10,  16,  24,  40,  51,  61,
	12,  12,  14,  19,  26,  58,  60,  55,
	14,  13,  16,  24,  40,  57,  69,  56,
	14,  17,  22,  29,  51,  87,  80,  62,
	18,  22,  37,  56,  68, 109, 103,  77,
	24,  35,  55,  64,  81, 104, 113,  92,
	49,  64,  78,  87, 103, 121, 120, 101,
	72,  92,  95,  98, 112, 100, 103,  99
};

static const uint8_t chroma[64] = {
	17,  18,  24,  47,  99,  99,  99,  99,
	18,  21,  26,  66,  99,  99,  99,  99,
	24,  26,  56,  99,  99,  99,  99,  99,
	47,  66,  99,  99,  99,  99,  99,  99,
	99,  99,  99,  99,  99,  99,  99,  99,
	99,  99,  99,  99,  99,  99,  99,  99,
	99,  99,  99,  99,  99,  99,  99,  99,
	99,  99,  99,  99,  99,  99,  99,  99
};

static uint8_t quantiser(uint8_t val, unsigned int percent)
{
	unsigned int q = (val * percent + 50) / 100;

	return q < 1 ? 1 : q > 255 ? 255 : q;
}

/* The SDK's tables for QP 0 to 98; it has none above */
void jpeg_quant(int qp, uint8_t quant[128])
{
	unsigned int i;

	for (i = 0; i < 64; i++) {
		quant[i] = quantiser(luma[zigzag[i]], qp + 1);
		quant[64 + i] = quantiser(chroma[zigzag[i]], qp + 1);
	}
}

/* The engine writes the coded size, whole blocks, into SOF0 */
void jpeg_set_size(uint8_t *p, size_t len, unsigned int width,
		   unsigned int height)
{
	size_t pos = 2;

	while (pos + 9 <= len && p[pos] == 0xff) {
		if (p[pos + 1] == 0xc0) {
			p[pos + 5] = height >> 8;
			p[pos + 6] = height;
			p[pos + 7] = width >> 8;
			p[pos + 8] = width;
			return;
		}
		if (p[pos + 1] == 0xda)
			return;
		pos += 2 + (p[pos + 2] << 8 | p[pos + 3]);
	}
}

/* Bits are taken to be inverse to the quantisers */
int jpeg_rc_qp(struct jpeg_rc *rc)
{
	double picture = rc->bitrate / rc->fps, bits;
	int qp;

	if (rc->bitrate && rc->cost > 0) {
		bits = picture - rc->debt / rc->fps;
		bits = fmin(fmax(bits, picture / 4), picture * 2);
		qp = lround(fmin(rc->cost / bits, JPEG_MAX_QP + 1)) - 1;
		/* Small steps only flicker */
		if (abs(qp - rc->qp) > 1)
			rc->qp = qp;
	}
	if (rc->qp < rc->min_qp)
		rc->qp = rc->min_qp;
	if (rc->qp > rc->max_qp)
		rc->qp = rc->max_qp;

	return rc->qp;
}

void jpeg_rc_update(struct jpeg_rc *rc, int qp, unsigned int bits)
{
	double cost = (double)bits * (qp + 1);

	if (!rc->bitrate)
		return;
	rc->cost = rc->cost > 0 ? (rc->cost + cost) / 2 : cost;
	rc->debt += bits - rc->bitrate / rc->fps;
	rc->debt = fmin(fmax(rc->debt, -(double)rc->bitrate / 2), rc->bitrate);
}
