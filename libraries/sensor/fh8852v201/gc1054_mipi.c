// SPDX-License-Identifier: GPL-2.0-only
/*
 * GalaxyCore GC1054: 1280x720 RAW10 on one lane of 312 Mbit/s, 30 pictures a
 * second or fewer, from a 24 MHz clock.
 *
 * Copyright (C) 2026 OpenIPC
 */
#include "../fh8626v100/gc1054-ctl.h"
#include "sensor.h"

static const struct sensor_mode modes[] = {
	{ FORMAT_720P30, 30, GC1054_LINES_X_FPS / 30 },
	{ FORMAT_720P25, 25, GC1054_LINES_X_FPS / 25 },
	{ FORMAT_720P25 - 1, 20, GC1054_LINES_X_FPS / 20 },
	{ FORMAT_720P25 - 2, 15, GC1054_LINES_X_FPS / 15 },
	{ 0 },
};

static int find(void)
{
	return sensor_find(GC1054_ADDR, gc1054_read_id, GC1054_ID);
}

const struct sensor sensor = {
	.name = "gc1054_mipi",
	.width = 1280,
	.height = 720,
	.modes = modes,
	.lanes = 1,
	.rate = R_300_329,
	/* The window stays, so the picture's direction moves the colours */
	.bayer = { BAYER_RGGB, BAYER_GBRG, BAYER_GRBG, BAYER_BGGR },
	/* The registers have it at half of the usual */
	.black = 32,
	.min_intt = 1,
	.margin = GC1054_MARGIN,
	.max_lines = GC1054_MAX_LINES,
	.min_gain = GC1054_MIN_GAIN,
	.max_gain = GC1054_MAX_GAIN,
	.find = find,
	.write_mode = gc1054_write_mode,
	.write_frame = gc1054_write_frame,
	.write_intt = gc1054_write_intt,
	.write_gain = gc1054_write_gain,
	.write_turn = gc1054_write_turn,
	.stream = gc1054_stream,
	.write = sensor_write8,
	.read = sensor_read8,
};
