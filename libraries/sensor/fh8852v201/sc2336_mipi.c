// SPDX-License-Identifier: GPL-2.0-only
/*
 * SmartSens SC2336: 1920x1080 RAW10 on two lanes of 405 Mbit/s, 30 pictures
 * a second or fewer, from a 24 MHz clock.
 *
 * Copyright (C) 2026 OpenIPC
 */
#include "../fh8626v100/sc2336-ctl.h"
#include "sensor.h"

static const struct sensor_mode modes[] = {
	{ FORMAT_1080P30, 30, SC2336_LINES },
	{ FORMAT_1080P25, 25, SC2336_LINES * 30 / 25 },
	{ FORMAT_1080P20, 20, SC2336_LINES * 30 / 20 },
	{ FORMAT_1080P15, 15, SC2336_LINES * 30 / 15 },
	{ 0 },
};

/* A pin selects the address */
static int find(void)
{
	return sensor_find(0x30, sc2336_read_id, SC2336_ID) &&
	       sensor_find(0x32, sc2336_read_id, SC2336_ID) ? -1 : 0;
}

const struct sensor sensor = {
	.name = "sc2336_mipi",
	.width = 1920,
	.height = 1080,
	.modes = modes,
	.lanes = 2,
	/* The code FH8626V200 cameras have for it, on the same receiver */
	.rate = R_1300_1349,
	/* The window moves with the picture */
	.bayer = { BAYER_BGGR, BAYER_BGGR, BAYER_BGGR, BAYER_BGGR },
	.black = 62,
	.min_intt = 1,
	.margin = 10,
	.max_lines = SC2336_MAX_LINES,
	.min_gain = SC2336_MIN_GAIN,
	.max_gain = SC2336_MAX_GAIN,
	.find = find,
	.write_mode = sc2336_write_mode,
	.write_frame = sc2336_write_frame,
	.write_intt = sc2336_write_intt,
	.write_gain = sc2336_write_gain,
	.write_turn = sc2336_write_turn,
	.stream = sc2336_stream,
	.write = sensor_write16,
	.read = sensor_read16,
};
