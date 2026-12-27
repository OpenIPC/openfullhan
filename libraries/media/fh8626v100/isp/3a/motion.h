/* SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only */
/* Copyright (C) 2026 Difan Zhang */
#ifndef _MOTION_H
#define _MOTION_H

#include "fh8626-3ad.h"

struct motion_state {
	uint16_t prev[GRID_CELLS];
	bool have_prev, floor_valid;
	uint32_t level, raw, md, cells;
	uint32_t md_mean, md_dev;	/* Q4 */
	uint32_t md_last, floor_gain;
};

/* The motion level, 0..256. masked: the picture changed as a whole. */
uint32_t motion_update(struct motion_state *ms, const struct fh8626_grid *grid,
		       uint32_t total_gain, bool masked);

#endif
