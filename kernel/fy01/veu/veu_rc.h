/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Rate control and frame dropping of the encoder. Integers only, no locks, no
 * other part of the driver: it also compiles in user space (see veu_rc.c).
 */
#ifndef __VEU_RC_H__
#define __VEU_RC_H__

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdbool.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef int32_t s32;
typedef uint64_t u64;
typedef int64_t s64;
#endif

#define VEU_QP_MAX	51

enum vrc_mode { VRC_CBR, VRC_VBR, VRC_AVBR, VRC_FIXQP };

struct vrc_cfg {
	enum vrc_mode mode;
	u32 gop;		/* pictures from one I picture to the next */
	u32 src_fps;
	u32 dst_fps;
	u32 rate;		/* bytes a second */
	u32 p_qp_min, p_qp_max;
	u32 i_qp_min, i_qp_max;
	u32 init_qp;
	u32 i_prop, p_prop;	/* sizes of an I and a P picture, I : P */
	u32 fluct;		/* 0 to 6: how far the QP may leave the GOP's mean */
	u32 max_rate;		/* percent of the rate, over one second */
	u32 i_max_bytes;	/* of an I picture, 0: any */
	s32 ip_delta;		/* QP of P less QP of I */
	/* AVBR, for scenes without motion */
	u32 still_rate;		/* percent of the rate */
	u32 still_qp;		/* spend more again above this one */
	/* FIXQP */
	u32 fix_i_qp, fix_p_qp;
};

enum vrc_type {
	VRC_P,
	VRC_I,
	VRC_REFRESH,	/* a P picture that starts a GOP, from an old reference */
};

#define VRC_PEAK	25	/* pictures of the peak rate */

struct vrc {
	struct vrc_cfg cfg;

	/* Bytes above the nominal rate, and above what the GOP's plan foresees */
	s64 level;
	s64 debt;
	u32 nominal;		/* bytes a picture, of the target rate */
	u32 p_plan;		/* bytes of this GOP's P pictures */
	u32 target;		/* bytes of the picture that is being coded */

	/* 6 * log2(bytes) + QP, in 1/256: what a picture costs whatever its QP */
	s32 cost_p, cost_i, cost_r;
	s32 cost_p_at_i;	/* cost_p when cost_i was measured */
	bool have_p, have_i, have_r;
	bool after_i;		/* the next picture follows an I picture */

	s32 qp_p, qp_i;		/* the last ones */
	s32 mean_qp;		/* of the P pictures, in 1/256 */
	s32 run;		/* pictures in a row above or below cost_p */
	u32 jump;		/* pictures left with free steps after a scene change */

	u32 peak[VRC_PEAK];
	u32 peak_pos, peak_cnt;
	u64 peak_sum;

	/* AVBR */
	u32 rate_pct;
	u32 motion;		/* mean per mille, in 1/16 */
	u32 still_cnt, move_cnt, high_qp_cnt;

	/* Dropping: what of an output picture's time has gone by */
	u32 drop_acc;
};

void vrc_init(struct vrc *rc, const struct vrc_cfg *cfg);
/* Another rate or other limits; what is known about the pictures stays */
void vrc_change(struct vrc *rc, const struct vrc_cfg *cfg);
void vrc_set_fps(struct vrc *rc, u32 src, u32 dst);

/* Once for every picture that comes in: do not code this one */
bool vrc_drop(struct vrc *rc);
/*
 * The QP of the next picture; rc->target is its size. moving and still count
 * the picture's blocks of these kinds, both 0 if that is not known.
 */
u32 vrc_start(struct vrc *rc, enum vrc_type type, u32 moving, u32 still);
void vrc_done(struct vrc *rc, enum vrc_type type, u32 qp, u32 bytes);
/* The picture came to nothing, or went away after it was coded */
void vrc_lost(struct vrc *rc);

#endif
