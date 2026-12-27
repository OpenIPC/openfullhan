// SPDX-License-Identifier: GPL-2.0-only
/*
 * Rate control, a QP a picture
 *
 * A picture's bits are taken to halve every 6 QP. What the last pictures
 * would have cost at QP 0 so gives the QP for a wanted size. The bits over
 * or under the target are paid back over a second.
 *
 * In a smart sequence the key picture is what the I picture is to a plain
 * GOP. Its IDR pictures are far apart, and nobody knows when the next one
 * comes: each has a limit, and is paid back slowly, so that the QP does not
 * jump behind it.
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <math.h>

#include "dsp.h"

/* Seconds of the bitrate: an IDR picture's, and all that is still to pay */
#define IDR_LIMIT	0.6
#define LOAN_LIMIT	2.0
/* The pictures the most of it is paid in, as many as are between them */
#define LOAN_PICTURES	160
/* What a smart sequence may make up for, and its part of a VBR's bitrate */
#define SMART_CREDIT	0.1
#define SMART_VBR	0.95

static double clamp(double val, double low, double high)
{
	return val < low ? low : val > high ? high : val;
}

void rc_configure(struct rc *rc, const struct rc_config *cfg)
{
	rc->cfg = *cfg;
	if (!rc->running) {
		rc->qp = cfg->init_qp;
		rc->cost[RC_P] = rc->cost[RC_IDR] = rc->cost[RC_KEY] = 0;
		rc->debt = 0;
		rc->loan = 0;
		rc->smart = false;
	}
	rc->running = true;
	/* A new bitrate does not pay for the old one */
	if (cfg->bitrate)
		rc->debt = clamp(rc->debt, -(double)cfg->bitrate / 2,
				 cfg->bitrate / 2);
	rc->loan = clamp(rc->loan, 0, cfg->bitrate / 2);
}

void rc_smart(struct rc *rc, bool smart)
{
	/* The first one came as that of a plain GOP */
	if (smart && !rc->smart && rc->debt > 0) {
		rc->loan += rc->debt;
		rc->debt = 0;
	}
	rc->smart = smart;
}

/* The P pictures' QP that keeps the next IDR picture within its limit */
static double rc_smart_floor(const struct rc *rc)
{
	return 6 * log2(rc->cost[RC_IDR] / (rc->cfg.bitrate * IDR_LIMIT)) +
	       rc->cfg.ip_delta;
}

int rc_qp(struct rc *rc, enum rc_type type)
{
	const struct rc_config *cfg = &rc->cfg;
	double gop = cfg->gop ? cfg->gop : 1, bits, share, qp;
	bool idr = type == RC_IDR;

	if (cfg->bitrate && rc->cost[RC_P] > 0 && rc->cost[RC_IDR] > 0) {
		/* What a GOP has, and the part its first picture takes of it */
		if (rc->smart)
			share = rc->cost[RC_KEY] / rc->cost[RC_P];
		else
			share = rc->cost[RC_IDR] / rc->cost[RC_P] *
				exp2(cfg->ip_delta / 6.0);
		share = clamp(share, 1, 20);
		bits = cfg->bitrate / cfg->fps * gop / (share + gop - 1);
		if (rc->smart && cfg->vbr)
			bits *= SMART_VBR;
		bits -= rc->debt / cfg->fps;
		bits = clamp(bits, cfg->bitrate / cfg->fps / 8,
			     cfg->bitrate / cfg->fps * 4);
		qp = 6 * log2(rc->cost[RC_P] / bits);
		if (rc->smart)
			qp = fmax(qp, rc_smart_floor(rc));
		rc->qp = clamp(qp, rc->qp - 2, rc->qp + 4);
	}
	rc->qp = clamp(rc->qp, cfg->min_qp[0], cfg->max_qp[0]);

	qp = idr ? clamp(rc->qp - cfg->ip_delta, cfg->min_qp[1],
			 cfg->max_qp[1]) : rc->qp;

	return lround(qp);
}

void rc_update(struct rc *rc, enum rc_type type, int qp, unsigned int bits)
{
	const struct rc_config *cfg = &rc->cfg;
	double cost = bits * exp2(qp / 6.0), over, pay;
	double credit = cfg->vbr ? 0 : rc->smart ? cfg->bitrate * SMART_CREDIT :
			(double)cfg->bitrate / 2;

	if (!cfg->bitrate)
		return;

	if (rc->cost[type] > 0)
		cost = rc->cost[type] + (cost - rc->cost[type]) *
		       (type != RC_P ? 0.5 : cost > rc->cost[RC_P] ? 0.4 : 0.15);
	rc->cost[type] = cost;

	over = bits - cfg->bitrate / cfg->fps;
	if (rc->loan > 0) {
		pay = rc->loan / LOAN_PICTURES;
		rc->loan -= pay;
		over += pay;
	}
	if (rc->smart && type == RC_IDR) {
		rc->loan += over;
		over = fmax(rc->loan - cfg->bitrate * LOAN_LIMIT, 0);
		rc->loan = clamp(rc->loan, 0, cfg->bitrate * LOAN_LIMIT);
	}
	rc->debt += over;
	rc->debt = clamp(rc->debt, -credit, cfg->bitrate * 2.0);
}
