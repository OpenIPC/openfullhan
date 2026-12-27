/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * SmartSens SC2336: what is written for an exposure, a gain and so on
 *
 * The gain steps and the timing are those of Difan Zhang's Linux 4.19 driver.
 *
 * Copyright (C) 2026 Difan Zhang
 * Copyright (C) 2026 OpenIPC
 */
#ifndef SC2336_CTL_H
#define SC2336_CTL_H

#include <unistd.h>

#include "i2c.h"
#include "sc2336-regs.h"

#define SC2336_ID		0xcb3a
#define SC2336_LINES		1200	/* of 2250 pixel clocks, at 30 a second */
#define SC2336_MAX_LINES	0x7fff
#define SC2336_MIN_GAIN		0x40	/* U10.6 */
#define SC2336_MAX_GAIN		0xfff

/* Whole lines are above the low four bits */
static int sc2336_write_intt(unsigned int lines)
{
	return i2c_write16(0x3e00, lines >> 12 & 0xf) ||
	       i2c_write16(0x3e01, lines >> 4 & 0xff) ||
	       i2c_write16(0x3e02, lines << 4 & 0xf0) ? -1 : 0;
}

/* Analogue steps of 2, and the rest as the digital gain, 0x80 for 1 */
static int sc2336_write_gain(unsigned int gain)
{
	static const unsigned char steps[] = {
		0x00, 0x08, 0x09, 0x0b, 0x0f, 0x1f,
	};
	unsigned int step = sizeof(steps) - 1;

	while (gain < (unsigned int)SC2336_MIN_GAIN << step)
		step--;

	return i2c_write16(0x3e06, 0) ||
	       i2c_write16(0x3e07, gain * 2 >> step) ||
	       i2c_write16(0x3e09, steps[step]) ? -1 : 0;
}

static int sc2336_write_frame(unsigned int lines)
{
	return i2c_write16(0x320e, lines >> 8) ||
	       i2c_write16(0x320f, lines & 0xff) ? -1 : 0;
}

/* Bit 0 flip, bit 1 mirror */
static int sc2336_write_turn(unsigned int turned)
{
	return i2c_write16(0x3221, (turned & 1 ? 0x60 : 0) |
				   (turned & 2 ? 0x06 : 0));
}

static int sc2336_write_mode(void)
{
	unsigned int i;

	if (i2c_write16(0x0103, 1))
		return -1;
	usleep(2000);
	for (i = 0; i < sizeof(sc2336_regs) / sizeof(sc2336_regs[0]); i++)
		if (i2c_write16(sc2336_regs[i][0], sc2336_regs[i][1]))
			return -1;
	return 0;
}

static int sc2336_stream(int on)
{
	return i2c_write16(0x0100, on);
}

static int sc2336_read_id(void)
{
	return i2c_read16(0x3107) * 256 + i2c_read16(0x3108);
}

#endif
