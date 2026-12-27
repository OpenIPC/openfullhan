// SPDX-License-Identifier: GPL-2.0-only
/*
 * Rate control, a QP a picture
 *
 * A picture's bits are taken to halve every 6 QP. What the last pictures
 * would have cost at QP 0 so gives the QP for a wanted size. The bits over
 * or under the target are paid back over a second.
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <math.h>

#include "dsp.h"

static double clamp(double val, double low, double high)
{
	return val < low ? low : val > high ? high : val;
}

void rc_configure(struct rc *rc, const struct rc_config *cfg)
{
	rc->cfg = *cfg;
	if (!rc->running) {
		rc->qp = cfg->init_qp;
		rc->cost[0] = rc->cost[1] = 0;
		rc->debt = 0;
	}
	rc->running = true;
	/* A new bitrate does not pay for the old one */
	if (cfg->bitrate)
		rc->debt = clamp(rc->debt, -(double)cfg->bitrate / 2,
				 cfg->bitrate / 2);
}

int rc_qp(struct rc *rc, bool idr)
{
	const struct rc_config *cfg = &rc->cfg;
	double gop = cfg->gop ? cfg->gop : 1, bits, share, qp;

	if (cfg->bitrate && rc->cost[0] > 0 && rc->cost[1] > 0) {
		/* What a GOP has, and the part an I picture takes of it */
		share = rc->cost[1] / rc->cost[0] *
			exp2(cfg->ip_delta / 6.0);
		share = clamp(share, 1, 20);
		bits = cfg->bitrate / cfg->fps * gop / (share + gop - 1);
		bits -= rc->debt / cfg->fps;
		bits = clamp(bits, cfg->bitrate / cfg->fps / 8,
			     cfg->bitrate / cfg->fps * 4);
		qp = 6 * log2(rc->cost[0] / bits);
		rc->qp = clamp(qp, rc->qp - 2, rc->qp + 4);
	}
	rc->qp = clamp(rc->qp, cfg->min_qp[0], cfg->max_qp[0]);

	qp = idr ? clamp(rc->qp - cfg->ip_delta, cfg->min_qp[1],
			 cfg->max_qp[1]) : rc->qp;

	return lround(qp);
}

void rc_update(struct rc *rc, bool idr, int qp, unsigned int bits)
{
	const struct rc_config *cfg = &rc->cfg;
	double cost = bits * exp2(qp / 6.0);

	if (!cfg->bitrate)
		return;

	if (rc->cost[idr] > 0)
		cost = rc->cost[idr] + (cost - rc->cost[idr]) *
		       (idr ? 0.5 : cost > rc->cost[0] ? 0.4 : 0.15);
	rc->cost[idr] = cost;
	rc->debt += bits - cfg->bitrate / cfg->fps;
	rc->debt = clamp(rc->debt, cfg->vbr ? 0 : -(double)cfg->bitrate / 2,
			 cfg->bitrate * 2.0);
}
