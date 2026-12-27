// SPDX-License-Identifier: GPL-2.0-only
/*
 * H.264 and H.265 parameter sets. The engine writes the slice headers, and
 * these are the only ones that go with them.
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <string.h>

#include "sets.h"

struct bits {
	uint8_t data[128];
	unsigned int num;
};

static void put(struct bits *b, uint32_t val, int count)
{
	while (count--) {
		if (!(b->num & 7))
			b->data[b->num / 8] = 0;
		b->data[b->num / 8] |= (val >> count & 1) << (7 - (b->num & 7));
		b->num++;
	}
}

static void put_ue(struct bits *b, uint32_t val)
{
	int len = 32 - __builtin_clz(val + 1);

	put(b, 0, len - 1);
	put(b, val + 1, len);
}

/* A row of ue(0) */
static void put_zeros(struct bits *b, int count)
{
	while (count--)
		put(b, 1, 1);
}

static bool add_nal(struct sets *sets, unsigned int type, struct bits *b,
		    uint8_t *out, size_t size)
{
	static const uint8_t start[4] = { 0, 0, 0, 1 };
	unsigned int i, zeros = 0;
	size_t len = sizeof(start);

	put(b, 1, 1);
	while (b->num & 7)
		put(b, 0, 1);
	out += sets->len;
	size -= sets->len;
	if (size < len + b->num / 8 * 3 / 2)
		return false;

	memcpy(out, start, sizeof(start));
	for (i = 0; i < b->num / 8; i++) {
		if (zeros == 2 && b->data[i] <= 3) {
			out[len++] = 3;
			zeros = 0;
		}
		out[len++] = b->data[i];
		zeros = b->data[i] ? 0 : zeros + 1;
	}
	sets->nal[sets->num].type = type;
	sets->nal[sets->num++].len = len;
	sets->len += len;
	b->num = 0;

	return true;
}

static void put_crop(struct bits *b, const struct h264_seq *seq)
{
	bool crop = seq->width != seq->coded_width ||
		    seq->height != seq->coded_height;

	put(b, crop, 1);
	if (crop) {
		put_ue(b, 0);
		put_ue(b, (seq->coded_width - seq->width) / 2);
		put_ue(b, 0);
		put_ue(b, (seq->coded_height - seq->height) / 2);
	}
}

/* Full range BT.709 */
static void put_colours(struct bits *b)
{
	put(b, 0, 2);
	put(b, 1, 1);
	put(b, 5, 3);
	put(b, 1, 1);
	put(b, 1, 1);
	put(b, 0x010101, 24);
}

static bool h264_sets(struct sets *sets, const struct h264_seq *seq,
		      unsigned int flags, uint8_t *out, size_t size)
{
	int profile = flags & FH_VEU_8X8 ? H264_PROFILE_HIGH :
		      flags & FH_VEU_CABAC ? H264_PROFILE_MAIN :
					     H264_PROFILE_BASELINE;
	unsigned int refs = flags & FH_VEU_SMART ? 2 : 1;
	struct bits b = { .num = 0 };

	put(&b, 0x67, 8);
	put(&b, profile, 8);
	put(&b, 0, 8);
	put(&b, h264_level(seq), 8);
	put_ue(&b, 0);
	if (profile == H264_PROFILE_HIGH) {
		put_ue(&b, 1);
		put_zeros(&b, 2);
		put(&b, 0, 1);
		put(&b, 1, 1);		/* the default scaling matrices */
		put(&b, 0, 8);
	}
	put_ue(&b, 12);			/* 16 bits of frame_num */
	put_ue(&b, 0);
	put_ue(&b, 12);			/* and of the order count */
	put_ue(&b, refs);
	put(&b, 0, 1);
	put_ue(&b, seq->coded_width / 16 - 1);
	put_ue(&b, seq->coded_height / 16 - 1);
	put(&b, 3, 2);			/* progressive, direct_8x8_inference */
	put_crop(&b, seq);
	put(&b, 1, 1);
	put_colours(&b);
	put(&b, 0, 1);
	put(&b, 1, 1);
	put(&b, seq->fps_den, 32);
	put(&b, seq->fps_num * 2, 32);
	put(&b, 0, 1);			/* the rate is not fixed */
	put(&b, 0, 3);
	put(&b, 1, 1);			/* nothing to wait for before output */
	put(&b, 1, 1);
	put_zeros(&b, 2);
	put_ue(&b, 16);
	put_ue(&b, 16);
	put_ue(&b, 0);
	put_ue(&b, 1);
	if (!add_nal(sets, NALU_SPS, &b, out, size))
		return false;

	put(&b, 0x68, 8);
	put_zeros(&b, 2);
	put(&b, !!(flags & FH_VEU_CABAC), 1);
	put(&b, 0, 1);
	put_zeros(&b, 1);
	put_ue(&b, refs - 1);
	put_ue(&b, refs - 1);
	put(&b, 0, 3);
	put_zeros(&b, 3);		/* QP 26 */
	put(&b, 0, 3);
	if (profile == H264_PROFILE_HIGH) {
		put(&b, 1, 1);
		put(&b, 0, 1);
		put_ue(&b, 0);
	}

	return add_nal(sets, NALU_PPS, &b, out, size);
}

/* 30 times the lowest level for the size and rate, from Table A.8 */
static unsigned int h265_level(const struct h264_seq *seq)
{
	static const struct {
		uint8_t level;
		uint32_t size;
		uint32_t rate;
	} levels[] = {
		{ 63, 245760, 7372800 },
		{ 90, 552960, 16588800 },
		{ 93, 983040, 33177600 },
		{ 120, 2228224, 66846720 },
		{ 123, 2228224, 133693440 },
		{ 150, 8912896, 267386880 },
	};
	uint32_t size = seq->coded_width * seq->coded_height;
	unsigned int i;

	for (i = 0; i < sizeof(levels) / sizeof(levels[0]); i++)
		if (size <= levels[i].size && (uint64_t)size * seq->fps_num <=
		    (uint64_t)levels[i].rate * seq->fps_den)
			return levels[i].level;

	return 153;
}

static void put_profile(struct bits *b, const struct h264_seq *seq)
{
	put(b, 1, 8);			/* Main */
	put(b, 0x60000000, 32);
	put(b, 0x9, 4);			/* progressive, frames only */
	put(b, 0, 32);
	put(b, 0, 12);
	put(b, h265_level(seq), 8);
}

static bool h265_sets(struct sets *sets, const struct h264_seq *seq,
		      unsigned int flags, uint8_t *out, size_t size)
{
	unsigned int refs = flags & FH_VEU_SMART ? 2 : 1;
	struct bits b = { .num = 0 };

	put(&b, 0x4001, 16);
	put(&b, 0xc, 8);
	put(&b, 1, 8);
	put(&b, 0xffff, 16);
	put_profile(&b, seq);
	put(&b, 1, 1);
	put_ue(&b, refs);
	put_zeros(&b, 2);
	put(&b, 0, 6);
	put_ue(&b, 0);
	put(&b, 0, 2);
	if (!add_nal(sets, NALU_H265_VPS_NUT, &b, out, size))
		return false;

	put(&b, 0x4201, 16);
	put(&b, 1, 8);
	put_profile(&b, seq);
	put_ue(&b, 0);
	put_ue(&b, 1);
	put_ue(&b, seq->coded_width);
	put_ue(&b, seq->coded_height);
	put_crop(&b, seq);
	put_zeros(&b, 2);
	put_ue(&b, 12);			/* 16 bits of the order count */
	put(&b, 1, 1);
	put_ue(&b, refs);
	put_zeros(&b, 2);
	put_ue(&b, 0);			/* coding blocks of 8 to 32 */
	put_ue(&b, 2);
	put_ue(&b, 0);			/* transforms of 4 to 32 */
	put_ue(&b, 3);
	put_zeros(&b, 2);
	put(&b, 1, 1);			/* the default scaling lists */
	put(&b, 0, 2);
	put(&b, 1, 1);			/* SAO */
	put(&b, 0, 1);
	put_ue(&b, 0);
	put(&b, refs > 1, 1);		/* long-term references */
	if (refs > 1)
		put_ue(&b, 0);
	put(&b, 0, 1);
	put(&b, 1, 1);			/* strong intra smoothing */
	put(&b, 1, 1);
	put_colours(&b);
	put(&b, 0, 5);
	put(&b, 1, 1);
	put(&b, seq->fps_den, 32);
	put(&b, seq->fps_num, 32);
	put(&b, 0, 3);
	put(&b, 0, 1);
	if (!add_nal(sets, NALU_H265_SPS_NUT, &b, out, size))
		return false;

	put(&b, 0x4401, 16);
	put_zeros(&b, 2);
	put(&b, 0, 5);
	put(&b, 0, 1);
	put(&b, 1, 1);			/* cabac_init_flag in slices */
	put_ue(&b, refs - 1);
	put_ue(&b, refs - 1);
	put_zeros(&b, 1);		/* QP 26 */
	put(&b, 0, 2);
	put(&b, 1, 1);			/* the QP changes in a block */
	put_ue(&b, 1);
	put_zeros(&b, 2);
	put(&b, 0, 6);
	put(&b, 1, 1);			/* filtered across slices */
	put(&b, 0, 3);
	put_ue(&b, 0);
	put(&b, 0, 2);

	return add_nal(sets, NALU_H265_PPS_NUT, &b, out, size);
}

void sets_make(struct sets *sets, const struct h264_seq *seq,
	       unsigned int flags, uint8_t *out, size_t size)
{
	memset(sets, 0, sizeof(*sets));
	if (!(flags & FH_VEU_H265 ? h265_sets(sets, seq, flags, out, size) :
				    h264_sets(sets, seq, flags, out, size)))
		memset(sets, 0, sizeof(*sets));
}
