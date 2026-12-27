// SPDX-License-Identifier: GPL-2.0-only
/*
 * GalaxyCore GC2083: 1920x1080 RAW10 on two lanes, 30 pictures a second or
 * fewer, from a 24 MHz clock.
 *
 * Copyright (C) 2026 OpenIPC
 */
#include "../fh8626v100/gc2083-ctl.h"
#include "sensor.h"

static const struct sensor_mode modes[] = {
	{ FORMAT_1080P30, 30, GC2083_LINES },
	{ FORMAT_1080P25, 25, GC2083_LINES * 30 / 25 },
	{ FORMAT_1080P20, 20, GC2083_LINES * 30 / 20 },
	{ FORMAT_1080P15, 15, GC2083_LINES * 30 / 15 },
	{ 0 },
};

static int find(void)
{
	return sensor_find(GC2083_ADDR, gc2083_read_id, GC2083_ID);
}

const struct sensor sensor = {
	.name = "gc2083_mipi",
	.width = 1920,
	.height = 1080,
	.modes = modes,
	.lanes = 2,
	.rate = R_600_649,
	/* The same in every direction, as in the stock firmware */
	.bayer = { BAYER_RGGB, BAYER_RGGB, BAYER_RGGB, BAYER_RGGB },
	.black = 64,
	.min_intt = 1,
	.margin = GC2083_MARGIN,
	.max_lines = GC2083_MAX_LINES,
	.min_gain = GC2083_MIN_GAIN,
	.max_gain = GC2083_MAX_GAIN,
	.start_us = 80000,
	.find = find,
	.write_mode = gc2083_write_mode,
	.write_frame = gc2083_write_frame,
	.write_intt = gc2083_write_intt,
	.write_gain = gc2083_write_gain,
	.write_turn = gc2083_write_turn,
	.stream = gc2083_stream,
	.write = sensor_write16,
	.read = sensor_read16,
};
