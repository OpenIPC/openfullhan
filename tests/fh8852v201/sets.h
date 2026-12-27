/* SPDX-License-Identifier: GPL-2.0-only */
/* The parameter sets the encoder's slice headers go with, for the tests */
#ifndef SETS_H
#define SETS_H

#include <string.h>

#include "../../kernel/fh8626v100/fh_media_uapi.h"

struct bits {
	unsigned char data[128];
	unsigned int n;
};

static void put(struct bits *b, unsigned int val, int count)
{
	while (count--) {
		if (!(b->n & 7))
			b->data[b->n / 8] = 0;
		b->data[b->n / 8] |= (val >> count & 1) << (7 - (b->n & 7));
		b->n++;
	}
}

static void ue(struct bits *b, unsigned int val)
{
	int len = 32 - __builtin_clz(val + 1);

	put(b, 0, len - 1);
	put(b, val + 1, len);
}

static unsigned int nal(unsigned char *out, struct bits *b)
{
	unsigned int i, zeros = 0, n = 0;

	put(b, 1, 1);
	while (b->n & 7)
		put(b, 0, 1);
	memcpy(out, "\0\0\0\1", 4);
	n = 4;
	for (i = 0; i < b->n / 8; i++) {
		if (zeros == 2 && b->data[i] <= 3) {
			out[n++] = 3;
			zeros = 0;
		}
		out[n++] = b->data[i];
		zeros = b->data[i] ? 0 : zeros + 1;
	}
	b->n = 0;

	return n;
}

static unsigned int sets_h264(unsigned char *out, int flags, int w, int h)
{
	int profile = flags & FH_VEU_8X8 ? 100 : flags & FH_VEU_CABAC ? 77 : 66;
	int cw = (w + 15) & ~15, ch = (h + 15) & ~15;
	struct bits b = { .n = 0 };
	unsigned int n;

	put(&b, 0x67, 8);
	put(&b, profile, 8);
	put(&b, 0, 8);
	put(&b, 41, 8);
	ue(&b, 0);
	if (profile == 100) {
		ue(&b, 1);
		ue(&b, 0);
		ue(&b, 0);
		put(&b, 0, 1);
		put(&b, 1, 1);		/* default scaling matrices */
		put(&b, 0, 8);
	}
	ue(&b, 12);			/* 16 bits of frame_num */
	ue(&b, 0);
	ue(&b, 12);			/* and of the order count */
	ue(&b, 1);
	put(&b, 0, 1);
	ue(&b, cw / 16 - 1);
	ue(&b, ch / 16 - 1);
	put(&b, 3, 2);
	put(&b, cw != w || ch != h, 1);
	if (cw != w || ch != h) {
		ue(&b, 0);
		ue(&b, (cw - w) / 2);
		ue(&b, 0);
		ue(&b, (ch - h) / 2);
	}
	put(&b, 0, 1);
	n = nal(out, &b);

	put(&b, 0x68, 8);
	ue(&b, 0);
	ue(&b, 0);
	put(&b, !!(flags & FH_VEU_CABAC), 1);
	put(&b, 0, 1);
	ue(&b, 0);
	ue(&b, 0);
	ue(&b, 0);
	put(&b, 0, 3);
	ue(&b, 0);			/* QP 26 */
	ue(&b, 0);
	ue(&b, 0);
	put(&b, 0, 3);
	if (profile == 100) {
		put(&b, 1, 1);
		put(&b, 0, 1);
		ue(&b, 0);
	}

	return n + nal(out + n, &b);
}

static void profile_h265(struct bits *b)
{
	put(b, 1, 8);
	put(b, 0x60000000, 32);
	put(b, 0, 32);
	put(b, 0, 16);
	put(b, 123, 8);
}

static unsigned int sets_h265(unsigned char *out, int w, int h)
{
	int cw = (w + 15) & ~15, ch = (h + 15) & ~15;
	struct bits b = { .n = 0 };
	unsigned int n;

	put(&b, 0x4001, 16);
	put(&b, 0xc, 8);
	put(&b, 1, 8);
	put(&b, 0xffff, 16);
	profile_h265(&b);
	put(&b, 1, 1);
	ue(&b, 1);
	ue(&b, 0);
	ue(&b, 0);
	put(&b, 0, 6);
	ue(&b, 0);
	put(&b, 0, 2);
	n = nal(out, &b);

	put(&b, 0x4201, 16);
	put(&b, 1, 8);
	profile_h265(&b);
	ue(&b, 0);
	ue(&b, 1);
	ue(&b, cw);
	ue(&b, ch);
	put(&b, cw != w || ch != h, 1);
	if (cw != w || ch != h) {
		ue(&b, 0);
		ue(&b, (cw - w) / 2);
		ue(&b, 0);
		ue(&b, (ch - h) / 2);
	}
	ue(&b, 0);
	ue(&b, 0);
	ue(&b, 12);			/* 16 bits of the order count */
	put(&b, 1, 1);
	ue(&b, 1);
	ue(&b, 0);
	ue(&b, 0);
	ue(&b, 0);			/* coding blocks of 8 to 32 */
	ue(&b, 2);
	ue(&b, 0);			/* transforms of 4 to 32 */
	ue(&b, 3);
	ue(&b, 0);
	ue(&b, 0);
	put(&b, 1, 1);			/* default scaling lists */
	put(&b, 0, 1);
	put(&b, 0, 1);
	put(&b, 1, 1);			/* SAO */
	put(&b, 0, 1);
	ue(&b, 0);
	put(&b, 0, 1);
	put(&b, 0, 1);
	put(&b, 1, 1);			/* strong intra smoothing */
	put(&b, 0, 2);
	n += nal(out + n, &b);

	put(&b, 0x4401, 16);
	ue(&b, 0);
	ue(&b, 0);
	put(&b, 0, 6);
	put(&b, 1, 1);			/* cabac_init_flag in slices */
	ue(&b, 0);
	ue(&b, 0);
	ue(&b, 0);			/* QP 26 */
	put(&b, 0, 2);
	put(&b, 1, 1);			/* the QP changes in a block */
	ue(&b, 1);
	ue(&b, 0);
	ue(&b, 0);
	put(&b, 0, 6);
	put(&b, 1, 1);			/* filtered across slices */
	put(&b, 0, 3);
	ue(&b, 0);
	put(&b, 0, 2);

	return n + nal(out + n, &b);
}

#endif
