/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Where a background model (Molchip's bgm.ko, not written yet) plugs into the
 * encoder.
 *
 * AVBR channels take the number of moving and still blocks from it. "Smart"
 * channels, which code the background as a long-term reference and give each
 * block a QP by its class, need the rest of the structure and are refused by
 * the encoder until there is a model to test them with.
 */
#ifndef __VEU_BGM_H__
#define __VEU_BGM_H__

#include <linux/module.h>
#include <linux/types.h>

struct veu_background_info {
	/* Blocks of 16x16 */
	u32 moving;
	u32 still;
	/*
	 * For smart channels: one byte a block, 0 (still) to 7 (moving), valid
	 * until the next call for this channel, and whether the background has
	 * changed so much that it has to be coded again.
	 */
	const u8 *classes;
	u32 cols, rows;
	bool changed;
};

struct veu_background {
	struct module *owner;
	/*
	 * About the picture with this time stamp of an encoder channel. In the
	 * encoder's thread, may sleep for a short time. 0 if there is an answer.
	 */
	int (*get)(u32 chn, u64 pts, struct veu_background_info *info);
};

int veu_register_background(const struct veu_background *bg);
/* Returns when get() is not running any more */
void veu_unregister_background(const struct veu_background *bg);

#endif
