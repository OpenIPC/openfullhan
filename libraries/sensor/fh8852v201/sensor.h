/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * A sensor library is sensor.c and one of these
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef SENSOR_H
#define SENSOR_H

#include "isp/isp_common.h"
#include "isp/isp_enum.h"
#include "isp_ext/mipi_api.h"

struct sensor_mode {
	int format;
	unsigned int fps;
	unsigned int lines;		/* of a picture, with the blank ones */
};

struct sensor {
	const char *name;
	unsigned int width, height;
	const struct sensor_mode *modes;	/* until one without fps */

	unsigned int lanes;
	enum FRQ_RANGE rate;
	unsigned int bayer[4];		/* as it is, flipped, mirrored, both */
	unsigned int black;		/* 10 bits */

	unsigned int min_intt;		/* lines */
	unsigned int margin;		/* lines the exposure stays under a picture */
	unsigned int max_lines;		/* of a picture */
	unsigned int min_gain, max_gain;	/* U10.6 */
	unsigned int start_us;		/* from the registers to the stream */

	/* Opens the bus and leaves it open, if this is the sensor */
	int (*find)(void);
	int (*write_mode)(void);
	int (*write_frame)(unsigned int lines);
	int (*write_intt)(unsigned int lines);
	int (*write_gain)(unsigned int gain);
	int (*write_turn)(unsigned int turned);	/* bit 0 flip, bit 1 mirror */
	int (*stream)(int on);
	int (*write)(unsigned int reg, unsigned int val);
	int (*read)(unsigned int reg);
};

extern const struct sensor sensor;

/* i2c_write16() and so on, for registers with addresses of 16 and 8 bits */
int sensor_write16(unsigned int reg, unsigned int val);
int sensor_read16(unsigned int reg);
int sensor_write8(unsigned int reg, unsigned int val);
int sensor_read8(unsigned int reg);

/* 0 with the bus open, if the ID is at this address */
int sensor_find(unsigned int addr, int (*read_id)(void), int id);

#endif
