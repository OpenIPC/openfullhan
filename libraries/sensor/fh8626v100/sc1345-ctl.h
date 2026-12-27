/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * SmartSens SC1345: what is written for an exposure, a gain and so on
 *
 * The gain steps and the timing are those of Difan Zhang's Linux 4.19 driver.
 *
 * Copyright (C) 2026 Difan Zhang
 * Copyright (C) 2026 OpenIPC
 */
#ifndef SC1345_CTL_H
#define SC1345_CTL_H

#include <unistd.h>

#include "i2c.h"
#include "sc1345-regs.h"

#define SC1345_ADDR		0x30
#define SC1345_ID		0xda23
#define SC1345_LINES		750	/* of 1680 pixel clocks, at 30 a second */
#define SC1345_MAX_LINES	0x7fff
#define SC1345_MIN_GAIN		0x40	/* U10.6 */
#define SC1345_MAX_GAIN		0x3f0

/* The registers count half lines, above four bits that are not used */
static int sc1345_write_intt(unsigned int lines)
{
	return i2c_write16(0x3e00, lines >> 11) ||
	       i2c_write16(0x3e01, lines >> 3 & 0xff) ||
	       i2c_write16(0x3e02, lines << 5 & 0xff) ? -1 : 0;
}

/* Doublings in 0x3e08, and 32 steps to each in 0x3e09 */
static int sc1345_write_gain(unsigned int gain)
{
	unsigned int shift = 0;
	int ret;

	while (gain >> shift >= 2 * SC1345_MIN_GAIN)
		shift++;

	if (i2c_write16(0x3e09, gain >> (shift + 1)) ||
	    i2c_write16(0x3e08, (4 << shift) - 1) ||
	    i2c_write16(0x3e07, 0x80) || i2c_write16(0x3e06, 0x00))
		return -1;

	/* 0x3812 holds the analogue settings back until both are written */
	ret = i2c_write16(0x3812, 0x00) ||
	      i2c_write16(0x363a, gain < 4 * SC1345_MIN_GAIN ? 0x0c : 0x16) ||
	      i2c_write16(0x3622, gain < 8 * SC1345_MIN_GAIN ? 0xc6 : 0xd6);
	return i2c_write16(0x3812, 0x30) || ret ? -1 : 0;
}

static int sc1345_write_frame(unsigned int lines)
{
	return i2c_write16(0x320e, lines >> 8) ||
	       i2c_write16(0x320f, lines & 0xff) ? -1 : 0;
}

/* Bit 0 flip, bit 1 mirror */
static int sc1345_write_turn(unsigned int turned)
{
	int val = i2c_read16(0x3221);

	if (val < 0)
		return -1;

	return i2c_write16(0x3221, (val & 0x99) | (turned & 1 ? 0x60 : 0) |
				   (turned & 2 ? 0x06 : 0));
}

static int sc1345_write_mode(void)
{
	unsigned int i;

	if (i2c_write16(0x0103, 0x01))
		return -1;
	usleep(2000);
	for (i = 0; i < sizeof(sc1345_regs) / sizeof(sc1345_regs[0]); i++)
		if (i2c_write16(sc1345_regs[i][0], sc1345_regs[i][1]))
			return -1;
	return 0;
}

static int sc1345_stream(int on)
{
	return i2c_write16(0x0100, on);
}

static int sc1345_read_id(void)
{
	return i2c_read16(0x3107) << 8 | i2c_read16(0x3108);
}

#endif
