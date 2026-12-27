/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * GalaxyCore GC1054: what is written for an exposure, a gain and so on
 *
 * The gain steps and the timing are those of Difan Zhang's Linux 4.19 driver.
 *
 * Copyright (C) 2026 Difan Zhang
 * Copyright (C) 2026 OpenIPC
 */
#ifndef GC1054_CTL_H
#define GC1054_CTL_H

#include "gc1054-regs.h"
#include "i2c.h"

#define GC1054_ADDR		0x21
#define GC1054_ID		0x1054
#define GC1054_ROWS		720
#define GC1054_LINES_X_FPS	(746 * 30)
#define GC1054_BLANK		16	/* besides what the register has */
#define GC1054_MARGIN		5
#define GC1054_MIN_INTT		16
#define GC1054_MAX_LINES	(GC1054_ROWS + 0xfff)
#define GC1054_MIN_GAIN		0x40	/* U10.6 */
#define GC1054_MAX_GAIN		0x823

static int gc1054_write_intt(unsigned int lines)
{
	return i2c_write(0xfe, 0) || i2c_write(0x03, lines >> 8) ||
	       i2c_write(0x04, lines & 0xff) ? -1 : 0;
}

/* An analogue step, and the rest as the digital gain in front of it */
static int gc1054_write_gain(unsigned int gain)
{
	static const unsigned short base[] = {
		0x40, 0x5b, 0x7f, 0xb6, 0x101, 0x171, 0x203, 0x2e1, 0x407, 0x5d3,
	};
	unsigned int step = sizeof(base) / sizeof(base[0]) - 1, rest;
	int ret;

	while (gain < base[step])
		step--;
	rest = gain * 64 / base[step];

	ret = i2c_write(0xfe, 1) || i2c_write(0xb6, step) ||
	      i2c_write(0xb1, rest >> 6) || i2c_write(0xb2, (rest & 0x3f) << 2);
	return i2c_write(0xfe, 0) || ret ? -1 : 0;
}

static int gc1054_write_frame(unsigned int lines)
{
	unsigned int blank = lines - GC1054_ROWS - GC1054_BLANK;

	return i2c_write(0xfe, 0) || i2c_write(0x07, blank >> 8 & 0xf) ||
	       i2c_write(0x08, blank & 0xff) ? -1 : 0;
}

/* Bit 0 flip, bit 1 mirror */
static int gc1054_write_turn(unsigned int turned)
{
	int val;

	if (i2c_write(0xfe, 0))
		return -1;
	val = i2c_read(0x17);
	if (val < 0)
		return -1;

	return i2c_write(0x17, (val & 0xfc) | turned >> 1 | (turned & 1) << 1);
}

static int gc1054_write_mode(void)
{
	return i2c_write_all(gc1054_regs, sizeof(gc1054_regs) / 2);
}

static int gc1054_stream(int on)
{
	return i2c_write(0xfe, 3) || i2c_write(0x10, on ? 0x90 : 0) ||
	       i2c_write(0xfe, 0) ? -1 : 0;
}

static int gc1054_read_id(void)
{
	return i2c_read(0xf0) << 8 | i2c_read(0xf1);
}

#endif
