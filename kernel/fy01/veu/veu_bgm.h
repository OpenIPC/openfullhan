/* SPDX-License-Identifier: GPL-2.0 */
/*
 * What the encoder and the background model tell each other.
 *
 * Before the encoder codes a picture of a smart or an AVBR channel it asks with
 * SYS_BIND_SendData(8, 0, channel, 0, VEU_BGM_QUESTION, &question). The program
 * has bound the channel to module 62 (BGMSW) for that. The layouts are those of
 * Molchip's modules, so each side also works with Molchip's other one.
 *
 * Rules for the side that answers:
 * - The question is copied; the caller's is gone when the call returns.
 * - If the call returned 0, answer() is called exactly once, also when the
 *   model stops or its module goes: NULL then. It may be called before the
 *   call returns. The encoder's module cannot go before that.
 * - answer() is called without spin locks, and not from an interrupt.
 * - The place for the map can be written until answer() is called, not later.
 */
#ifndef __VEU_BGM_H__
#define __VEU_BGM_H__

#include <linux/build_bug.h>
#include <linux/types.h>

#define FY_ID_BGMSW		62
#define VEU_BGM_QUESTION	3	/* the data type */

struct veu_bgm_map {
	u32 phys;
	u32 user;
	u32 size;
	void *virt;		/* an uncached mapping of media memory */
	u32 reserved[4];
};

struct veu_bgm_answer {
	struct veu_bgm_map map;
	u32 foreground;		/* pixels of the small picture */
	u32 changed;		/* since the picture before */
	u32 more[10];
	u32 permille;		/* foreground of all pixels */
	u32 scene_change;
	u32 renewed;
	u32 renewals;		/* of the background, counted */
	u64 pts_asked;
	u64 pts;
};
static_assert(sizeof(struct veu_bgm_answer) == 0x70);

struct veu_bgm_question {
	u32 value;		/* for answer() */
	void (*answer)(u32 value, const struct veu_bgm_answer *a);
	u32 w, h;		/* in whole blocks of 16 */
	/* One byte a block of 16x16, line by line: 0 (still) to 7 (moving) */
	struct veu_bgm_map map;
	u64 pts;
	u32 patience;
	u32 reserved[3];
};
static_assert(sizeof(struct veu_bgm_question) == 0x48);

#endif
