// SPDX-License-Identifier: GPL-2.0
/*
 * Rate control and frame dropping of the encoder.
 *
 * Six steps of the QP halve the size of a picture. So 6 * log2(size) + QP is a
 * number that says how much a picture costs whatever its QP was. The control
 * follows this cost for P and for I pictures and turns the size that it wants
 * for the next picture into a QP.
 *
 * Every GOP has a plan: the bytes of its pictures at the target rate, less a
 * part of what has been spent too much before, split between the I picture and
 * the P pictures. Each P picture also takes back some of what this GOP has
 * spent above its plan.
 *
 * To test it alone: cc -I. a program of your own and veu_rc.c.
 */
#ifdef __KERNEL__
#include <linux/kernel.h>
#include <linux/math64.h>
#include <linux/minmax.h>
#include <linux/string.h>
#else
#include <stdlib.h>
#include <string.h>
#define min(a, b)	((a) < (b) ? (a) : (b))
#define max(a, b)	((a) > (b) ? (a) : (b))
#define clamp(v, l, h)	min(max(v, l), h)
#define div_s64(a, b)	((s64)(a) / (s32)(b))
#define div_u64(a, b)	((u64)(a) / (u32)(b))
#endif

#include "veu_rc.h"

#define QP_MAX		((u32)VEU_QP_MAX)
#define ONE		256		/* a QP step in the costs */
#define NOMINAL_MAX	2500000
#define CREDIT_SECONDS	2		/* of unspent rate that may be kept */
#define DEBT_SECONDS	8
#define JUMP_PICS	4
#define BELOW_I		3	/* a P picture's QP is not lower than the I picture's less this */
#define SLACK		(ONE * 5 / 4)	/* the QP stays if it is off by less */

/* 6 * log2(v) in 1/256 */
static s32 cost_of(u32 v)
{
	s32 r = 0;
	u64 x;
	int i;

	v = max(v, 1u);
	while (r < 31 && v >> (r + 1))
		r++;
	x = ((u64)v << 31) >> r;		/* 1.0 to 2.0, 31 bits after the point */
	for (i = 0; i < 9; i++) {
		x = (x * x) >> 31;
		r <<= 1;
		if (x >> 32) {
			x >>= 1;
			r |= 1;
		}
	}
	return (r * 6 * ONE) >> 9;
}

/* The other way: 2^(v / 6), with v in 1/256. Good to half a percent. */
static u32 size_of(s32 v)
{
	u32 whole, f;

	if (v <= 0)
		return 1;
	whole = min(v / (6 * ONE), 26);
	f = (u32)(v % (6 * ONE)) * 1024 / (6 * ONE);
	return ((u64)(1024 + f * (672 + 352 * f / 1024) / 1024) << whole) >> 10;
}

static s32 round_qp(s32 v)
{
	return (v + ONE / 2) >> 8;
}

static u32 out_fps(const struct vrc_cfg *c)
{
	return max(min(c->src_fps, c->dst_fps), 1u);
}

static void set_nominal(struct vrc *rc)
{
	u64 rate = div_u64((u64)rc->cfg.rate * rc->rate_pct, 100);

	rc->nominal = clamp(div_u64(rate, out_fps(&rc->cfg)), (u64)16, (u64)NOMINAL_MAX);
}

static void sane(struct vrc_cfg *c)
{
	c->gop = clamp(c->gop, 1u, 32768u);
	c->src_fps = clamp(c->src_fps, 1u, 1000u);
	c->dst_fps = clamp(c->dst_fps, 1u, 1000u);
	c->rate = clamp(c->rate, 1000u, 250000000u);
	c->p_qp_max = min(c->p_qp_max, QP_MAX);
	c->p_qp_min = min(c->p_qp_min, c->p_qp_max);
	c->i_qp_max = min(c->i_qp_max, QP_MAX);
	c->i_qp_min = min(c->i_qp_min, c->i_qp_max);
	c->init_qp = min(c->init_qp, QP_MAX);
	c->p_prop = clamp(c->p_prop, 1u, 100u);
	c->i_prop = clamp(c->i_prop, c->p_prop, c->p_prop * 100);
	c->fluct = min(c->fluct, 6u);
	c->max_rate = clamp(c->max_rate, 110u, 800u);
	c->ip_delta = clamp(c->ip_delta, -20, 20);
	c->still_rate = clamp(c->still_rate, 20u, 100u);
	c->still_qp = min(c->still_qp, QP_MAX);
	c->fix_i_qp = min(c->fix_i_qp, QP_MAX);
	c->fix_p_qp = min(c->fix_p_qp, QP_MAX);
}

void vrc_init(struct vrc *rc, const struct vrc_cfg *cfg)
{
	memset(rc, 0, sizeof(*rc));
	rc->cfg = *cfg;
	sane(&rc->cfg);
	rc->rate_pct = 100;
	rc->motion = 1000 * 16;
	set_nominal(rc);
	rc->p_plan = rc->nominal;
	rc->qp_i = clamp(rc->cfg.init_qp, rc->cfg.i_qp_min, rc->cfg.i_qp_max);
	rc->qp_p = clamp(rc->cfg.init_qp, rc->cfg.p_qp_min, rc->cfg.p_qp_max);
	rc->mean_qp = rc->qp_p * ONE;
}

void vrc_change(struct vrc *rc, const struct vrc_cfg *cfg)
{
	u32 rate = rc->cfg.rate;

	rc->cfg = *cfg;
	sane(&rc->cfg);
	if (rc->cfg.mode != VRC_AVBR)
		rc->rate_pct = 100;
	set_nominal(rc);
	if (rc->cfg.rate == rate)
		return;
	/* The old rate's debts say nothing about the new one */
	rc->level = 0;
	rc->debt = 0;
	rc->peak_cnt = 0;
	rc->peak_pos = 0;
	rc->peak_sum = 0;
	rc->p_plan = rc->nominal;
	rc->jump = JUMP_PICS;
}

void vrc_set_fps(struct vrc *rc, u32 src, u32 dst)
{
	rc->cfg.src_fps = src;
	rc->cfg.dst_fps = dst;
	sane(&rc->cfg);
	rc->drop_acc = 0;
	set_nominal(rc);
}

bool vrc_drop(struct vrc *rc)
{
	if (rc->cfg.dst_fps >= rc->cfg.src_fps)
		return false;
	rc->drop_acc += rc->cfg.dst_fps;
	if (rc->drop_acc < rc->cfg.src_fps)
		return true;
	rc->drop_acc -= rc->cfg.src_fps;
	return false;
}

/* AVBR: a scene without motion needs less than the rate */
static void follow_motion(struct vrc *rc, u32 moving, u32 still)
{
	u32 now = moving + still ? div_u64((u64)moving * 1000, moving + still) : 1000;
	u32 pct = rc->rate_pct, motion;

	rc->motion = (rc->motion * 9 + now * 16) / 10;
	motion = rc->motion / 16;
	rc->still_cnt = motion < 100 ? rc->still_cnt + 1 : 0;
	rc->move_cnt = motion > 200 ? rc->move_cnt + 1 : 0;
	rc->high_qp_cnt = rc->qp_p > (s32)rc->cfg.still_qp ? rc->high_qp_cnt + 1 : 0;

	if (pct < 100 && (rc->move_cnt >= 5 || rc->high_qp_cnt >= 10)) {
		pct += motion > 600 ? 15 : motion > 400 ? 10 : 5;
		rc->move_cnt = 0;
		rc->high_qp_cnt = 0;
		rc->still_cnt = 0;
	} else if (rc->still_cnt >= 8 * out_fps(&rc->cfg) && !rc->high_qp_cnt) {
		pct = pct > rc->cfg.still_rate + 5 ? pct - 5 : rc->cfg.still_rate;
		rc->still_cnt = 0;
	}
	pct = min(pct, 100u);
	if (pct != rc->rate_pct) {
		rc->rate_pct = pct;
		set_nominal(rc);
	}
}

/* The sizes of the GOP that starts now; gives the first picture's */
static u32 plan_gop(struct vrc *rc, enum vrc_type type)
{
	const struct vrc_cfg *c = &rc->cfg;
	s64 all = (s64)rc->nominal * c->gop, back, p, i;
	/* Give back what is spent too much over about 4 seconds, or 2 GOPs */
	u32 window = max(2 * c->gop, 4 * out_fps(c));

	back = div_s64(rc->level * c->gop, window);
	back = clamp(back, -div_s64(all, 4), div_s64(all * 2, 5));
	all -= back;
	rc->debt = 0;

	if (type == VRC_REFRESH) {
		/* As large as it gets with the QP that qp_refresh() takes */
		i = rc->have_r ? size_of(rc->cost_r - rc->mean_qp + c->ip_delta * ONE) :
				 2 * rc->nominal;
		i = clamp(i, (s64)rc->nominal, div_s64(all, 2) + 1);
		p = c->gop > 1 ? div_s64(all - i, c->gop - 1) : i;
		rc->p_plan = clamp(p, (s64)(rc->nominal / 8 + 1), (s64)rc->nominal * 4);
		return i;
	}

	p = div_s64(all * c->p_prop, c->p_prop * (c->gop - 1) + c->i_prop);
	i = div_s64(p * c->i_prop, c->p_prop);
	if (c->i_max_bytes && i > c->i_max_bytes) {
		i = c->i_max_bytes;
		if (c->gop > 1)
			p = div_s64(all - i, c->gop - 1);
	}
	rc->p_plan = clamp(p, (s64)(rc->nominal / 8 + 1), (s64)rc->nominal * 4);
	return clamp(i, (s64)16, (s64)NOMINAL_MAX * 4);
}

static u32 qp_i(struct vrc *rc)
{
	const struct vrc_cfg *c = &rc->cfg;
	s32 qp, from_p, step;

	rc->target = plan_gop(rc, VRC_I);
	if (!rc->have_i)
		return clamp(c->init_qp, c->i_qp_min, c->i_qp_max);

	/* The scene has changed since the last I picture as the P pictures say */
	qp = rc->cost_i - cost_of(rc->target);
	if (rc->have_p) {
		qp += rc->cost_p - rc->cost_p_at_i;
		from_p = rc->mean_qp - c->ip_delta * ONE;
		qp = (qp + from_p) / 2;
	}
	step = rc->level * 2 > rc->nominal * (s64)out_fps(c) || rc->jump ? 12 : 4;
	return clamp(round_qp(qp), max(rc->qp_i - step, (s32)c->i_qp_min),
		     min(rc->qp_i + step, (s32)c->i_qp_max));
}

/* Better than the P pictures, as an I picture is */
static u32 qp_refresh(struct vrc *rc)
{
	const struct vrc_cfg *c = &rc->cfg;
	s32 qp = round_qp(rc->mean_qp) - c->ip_delta;

	rc->target = plan_gop(rc, VRC_REFRESH);
	return clamp(clamp(qp, rc->qp_p - 4, rc->qp_p + 4), (s32)c->p_qp_min, (s32)c->p_qp_max);
}

static u32 qp_p(struct vrc *rc)
{
	static const u8 bands[] = { 3, 4, 6, 9, 12, 16, QP_MAX };
	const struct vrc_cfg *c = &rc->cfg;
	s32 last = rc->after_i ? round_qp(rc->mean_qp) : rc->qp_p;
	s32 qp = last, want, lo, hi, step, floor, band = bands[c->fluct];
	u64 peak_max;
	s64 t;

	/* Take the GOP's debt back over the next second or so */
	t = rc->p_plan - div_s64(rc->debt, clamp(c->gop / 2, 10u, 30u));
	rc->target = clamp(t, (s64)(rc->p_plan / 3 + 1), (s64)rc->p_plan * 3);
	if (!rc->have_p)
		return clamp(qp, (s32)c->p_qp_min, (s32)c->p_qp_max);

	want = rc->cost_p - cost_of(rc->target);
	/* Stay with the last QP while it is about right: steps can be seen */
	if (want > qp * ONE + SLACK || want < qp * ONE - SLACK)
		qp = round_qp(want);

	if (rc->jump) {
		lo = last - 2;
		hi = last + 10;
	} else {
		/* Two steps only if it is far off */
		step = abs(want - last * ONE) > 4 * ONE ? 2 : 1;
		lo = max(last - step, (rc->mean_qp >> 8) - band);
		hi = min(last + step, (rc->mean_qp >> 8) + 1 + band);
		/* The band moves with the mean: never against the wanted way */
		lo = min(lo, last);
		hi = max(hi, last);
	}
	qp = clamp(qp, lo, hi);
	/*
	 * Much finer than the I picture it would code that one's faults, and be
	 * as large as an I picture itself.
	 */
	floor = min(rc->qp_i - BELOW_I, (s32)c->p_qp_max);
	if (rc->have_i)
		qp = max(qp, floor);

	peak_max = div_u64((u64)rc->nominal * c->max_rate, 100) * VRC_PEAK;
	if (rc->peak_cnt == VRC_PEAK && rc->peak_sum > peak_max)
		qp = max(qp, last + 2);
	return clamp(qp, (s32)c->p_qp_min, (s32)c->p_qp_max);
}

u32 vrc_start(struct vrc *rc, enum vrc_type type, u32 moving, u32 still)
{
	if (rc->cfg.mode == VRC_FIXQP) {
		rc->target = 0;
		return type == VRC_I ? rc->cfg.fix_i_qp : rc->cfg.fix_p_qp;
	}
	if (rc->cfg.mode == VRC_AVBR)
		follow_motion(rc, moving, still);
	return type == VRC_I ? qp_i(rc) : type == VRC_REFRESH ? qp_refresh(rc) : qp_p(rc);
}

static void spend(struct vrc *rc, u32 bytes, u32 planned)
{
	s64 second = (s64)rc->nominal * out_fps(&rc->cfg);

	rc->level = clamp(rc->level + bytes - rc->nominal,
			  -CREDIT_SECONDS * second, DEBT_SECONDS * second);
	rc->debt = clamp(rc->debt + bytes - planned, -second, DEBT_SECONDS * second);

	if (rc->peak_cnt == VRC_PEAK)
		rc->peak_sum -= rc->peak[rc->peak_pos];
	else
		rc->peak_cnt++;
	rc->peak[rc->peak_pos] = bytes;
	rc->peak_sum += bytes;
	rc->peak_pos = (rc->peak_pos + 1) % VRC_PEAK;
}

void vrc_done(struct vrc *rc, enum vrc_type type, u32 qp, u32 bytes)
{
	s32 cost = cost_of(bytes) + (s32)qp * ONE, off;

	if (rc->cfg.mode == VRC_FIXQP)
		return;
	if (type == VRC_REFRESH) {
		rc->cost_r = cost;
		rc->have_r = true;
		spend(rc, bytes, rc->target);
		return;
	}
	if (type == VRC_I) {
		rc->cost_i = cost;
		rc->cost_p_at_i = rc->cost_p;
		rc->have_i = true;
		rc->after_i = true;
		rc->qp_i = qp;
		spend(rc, bytes, rc->target);
		return;
	}

	off = cost - rc->cost_p;
	if (!rc->have_p) {
		rc->cost_p = cost;
		if (rc->have_i)
			rc->cost_p_at_i = cost;
		rc->have_p = true;
		rc->mean_qp = qp * ONE;
		/* The first QP was a guess */
		rc->jump = JUMP_PICS;
	} else if (off > 6 * ONE && (s32)qp >= rc->qp_p && !rc->jump) {
		/* Twice as expensive: another scene */
		rc->cost_p = cost;
		rc->jump = JUMP_PICS;
	} else {
		/*
		 * A picture with a lower QP than the one before also codes what
		 * that one left out, and one with a higher QP saves it. So a
		 * single picture says little: follow slowly, but not if several
		 * agree.
		 */
		if ((off > 0) != (rc->run > 0))
			rc->run = 0;
		rc->run = clamp(rc->run + (off > 0 ? 1 : -1), -8, 8);
		off = clamp(off, -6 * ONE, 6 * ONE);
		rc->cost_p += off / (rc->jump ? 2 : abs(rc->run) >= 4 ? 4 : 8);
		if (rc->jump)
			rc->jump--;
	}
	rc->qp_p = qp;
	rc->after_i = false;
	if (rc->jump)
		rc->mean_qp = qp * ONE;
	else
		rc->mean_qp += ((s32)qp * ONE - rc->mean_qp) / 16;
	spend(rc, bytes, rc->p_plan);
}

void vrc_lost(struct vrc *rc)
{
	if (rc->cfg.mode != VRC_FIXQP)
		spend(rc, 0, rc->p_plan);
}
