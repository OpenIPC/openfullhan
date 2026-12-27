/* SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only */
/* Copyright (C) 2026 Difan Zhang */
#include "motion.h"

/*
 * Scene motion for the noise filters, 0..256.
 *
 * Two measurements, the larger wins: the share of the ISP's motion blocks
 * that are set, and the share of zone cells whose green mean changed by
 * more than its noise after removing the global level change. A frame in
 * which an exposure or white-balance change first shows sets every motion
 * block, so it is skipped; a frame in which nearly all blocks are set while
 * few cells changed shape is a global change too. Three times the share,
 * capped, is the motion level: a third of the picture moving is the most.
 * The level rises at once and falls by an eighth per frame.
 */
/*
 * At high gain noise alone sets motion blocks, and in bursts. Learn the
 * block share that noise gives, as a running mean and mean deviation
 * (1/64 per frame, restarted when the gain changes by more than 2x), and
 * count only the excess over mean + 3 deviations that two frames in a row
 * show: moving objects persist, noise bursts do not. Motion that lasts
 * longer than a few seconds is slowly learned as noise.
 */
static uint32_t md_excess(struct motion_state *ms, uint32_t md, uint32_t gain)
{
	uint32_t thr, excess, d;

	if (!ms->floor_valid || gain > ms->floor_gain * 2 || gain * 2 < ms->floor_gain) {
		ms->md_mean = md * 16;
		ms->md_dev = 0;
		ms->md_last = 0;
		ms->floor_gain = gain;
		ms->floor_valid = true;
		return 0;
	}
	thr = (ms->md_mean + 3 * ms->md_dev) / 16 + 4;
	excess = md > thr ? md - thr : 0;
	d = (uint32_t)abs_i32((int32_t)(md * 16) - (int32_t)ms->md_mean);
	ms->md_mean = (uint32_t)((int32_t)ms->md_mean +
				 ((int32_t)(md * 16) - (int32_t)ms->md_mean) / 64);
	ms->md_dev = (uint32_t)((int32_t)ms->md_dev + ((int32_t)d - (int32_t)ms->md_dev) / 64);
	d = excess < ms->md_last ? excess : ms->md_last;
	ms->md_last = excess;
	return d;
}

uint32_t motion_update(struct motion_state *ms, const struct fh8626_grid *grid,
		       uint32_t total_gain, bool masked)
{
	uint64_t cur = 0, prev = 0;
	uint32_t ratio, md = 0, cells = 0, m;
	unsigned int i;

	for (i = 0; i < GRID_CELLS; i++) {
		cur += grid->g[i];
		prev += ms->prev[i];
	}
	if (ms->have_prev && !masked && prev && cur) {
		ratio = (uint32_t)((cur << 8) / prev);
		for (i = 0; i < GRID_CELLS; i++) {
			int32_t pred = (int32_t)(((uint64_t)ms->prev[i] * ratio) >> 8);
			int32_t thr = grid->g[i] / 16 + 32 + (int32_t)(total_gain / 64);

			cells += abs_i32((int32_t)grid->g[i] - pred) > thr;
		}
		if (grid->motion_valid && grid->motion_total) {
			md = grid->motion_blocks * 256 / grid->motion_total;
			if (md >= 230 && cells < 64) {
				md = 0;
			} else {
				md = md_excess(ms, md, total_gain);
			}
		}
		ms->md = md;
		ms->cells = cells;
		m = md > cells ? md : cells;
		m = m * 3 > 256 ? 256 : m * 3;
		ms->raw = m;
		if (m > ms->level)
			ms->level = m;
		else
			ms->level -= (ms->level - m + 7) / 8;
	}
	memcpy(ms->prev, grid->g, sizeof(ms->prev));
	ms->have_prev = true;
	return ms->level;
}
