// SPDX-License-Identifier: GPL-2.0-only
/*
 * SmartSens SC1345: 1280x720 RAW10 on one lane of 378 Mbit/s, 30 pictures a
 * second or fewer, from a 24 MHz clock.
 *
 * Copyright (C) 2026 OpenIPC
 */
#include "../fh8626v100/sc1345-ctl.h"
#include "sensor.h"

static const struct sensor_mode modes[] = {
	{ FORMAT_720P30, 30, SC1345_LINES },
	{ FORMAT_720P25, 25, SC1345_LINES * 30 / 25 },
	{ FORMAT_720P25 - 1, 20, SC1345_LINES * 30 / 20 },
	{ FORMAT_720P25 - 2, 15, SC1345_LINES * 30 / 15 },
	{ 0 },
};

static int find(void)
{
	return sensor_find(SC1345_ADDR, sc1345_read_id, SC1345_ID);
}

const struct sensor sensor = {
	.name = "sc1345_mipi",
	.width = 1280,
	.height = 720,
	.modes = modes,
	.lanes = 1,
	.rate = R_360_399,
	/* The window moves with the picture */
	.bayer = { BAYER_BGGR, BAYER_BGGR, BAYER_BGGR, BAYER_BGGR },
	.black = 62,
	.min_intt = 1,
	.margin = 4,
	.max_lines = SC1345_MAX_LINES,
	.min_gain = SC1345_MIN_GAIN,
	.max_gain = SC1345_MAX_GAIN,
	.find = find,
	.write_mode = sc1345_write_mode,
	.write_frame = sc1345_write_frame,
	.write_intt = sc1345_write_intt,
	.write_gain = sc1345_write_gain,
	.write_turn = sc1345_write_turn,
	.stream = sc1345_stream,
	.write = sensor_write16,
	.read = sensor_read16,
};
