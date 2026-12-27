// SPDX-License-Identifier: GPL-2.0-only
/*
 * H.264 parameter sets and slice headers: Main profile, CABAC, one
 * reference, a picture a slice
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <string.h>

#include "dsp.h"

struct bits {
	uint8_t data[64];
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

static void put_se(struct bits *b, int val)
{
	put_ue(b, val <= 0 ? -2 * val : 2 * val - 1);
}

static size_t put_nal(uint8_t type, struct bits *b, uint8_t *out, size_t size)
{
	static const uint8_t start[4] = { 0, 0, 0, 1 };
	unsigned int i, zeros = 0;
	size_t len = 5;

	put(b, 1, 1);
	while (b->num & 7)
		put(b, 0, 1);
	if (size < 5 + sizeof(b->data) * 3 / 2)
		return 0;

	memcpy(out, start, sizeof(start));
	out[4] = type;
	for (i = 0; i < b->num / 8; i++) {
		if (zeros == 2 && b->data[i] <= 3) {
			out[len++] = 3;
			zeros = 0;
		}
		out[len++] = b->data[i];
		zeros = b->data[i] ? 0 : zeros + 1;
	}

	return len;
}

/* The lowest level for the size and rate, from Table A-1 */
unsigned int h264_level(const struct h264_seq *seq)
{
	static const struct {
		uint8_t level;
		uint32_t size;
		uint32_t rate;
	} levels[] = {
		{ 21, 792, 19800 },
		{ 30, 1620, 40500 },
		{ 31, 3600, 108000 },
		{ 32, 5120, 216000 },
		{ 40, 8192, 245760 },
		{ 42, 8704, 522240 },
	};
	uint32_t mbs = seq->coded_width / 16 * (seq->coded_height / 16);
	unsigned int i;

	for (i = 0; i < sizeof(levels) / sizeof(levels[0]); i++)
		if (mbs <= levels[i].size && (uint64_t)mbs * seq->fps_num <=
		    (uint64_t)levels[i].rate * seq->fps_den)
			return levels[i].level;

	return 51;
}

size_t h264_sps(const struct h264_seq *seq, uint8_t *out, size_t size)
{
	struct bits b = { .num = 0 };
	bool crop = seq->width != seq->coded_width ||
		    seq->height != seq->coded_height;

	put(&b, H264_PROFILE_MAIN, 8);
	put(&b, 0, 8);
	put(&b, seq->level, 8);
	put_ue(&b, 0);
	put_ue(&b, 12);		/* 16 bits of frame_num */
	put_ue(&b, 2);		/* output order is decoding order */
	put_ue(&b, 1);
	put(&b, 0, 1);
	put_ue(&b, seq->coded_width / 16 - 1);
	put_ue(&b, seq->coded_height / 16 - 1);
	put(&b, 3, 2);		/* progressive, direct_8x8_inference */
	put(&b, crop, 1);
	if (crop) {
		put_ue(&b, 0);
		put_ue(&b, (seq->coded_width - seq->width) / 2);
		put_ue(&b, 0);
		put_ue(&b, (seq->coded_height - seq->height) / 2);
	}

	put(&b, 1, 1);		/* VUI */
	put(&b, 0, 4);
	put(&b, 1, 1);
	put(&b, seq->fps_den, 32);
	put(&b, seq->fps_num * 2, 32);
	put(&b, 0, 1);		/* the rate is not fixed */
	put(&b, 0, 3);
	put(&b, 1, 1);		/* nothing to wait for before output */
	put(&b, 1, 1);
	put_ue(&b, 0);
	put_ue(&b, 0);
	put_ue(&b, 16);
	put_ue(&b, 16);
	put_ue(&b, 0);
	put_ue(&b, 1);

	return put_nal(0x67, &b, out, size);
}

size_t h264_pps(uint8_t *out, size_t size)
{
	struct bits b = { .num = 0 };

	put_ue(&b, 0);
	put_ue(&b, 0);
	put(&b, 2, 2);		/* CABAC */
	put_ue(&b, 0);
	put_ue(&b, 0);
	put_ue(&b, 0);
	put(&b, 0, 3);
	put_se(&b, 0);
	put_se(&b, 0);
	put_se(&b, 0);
	put(&b, 0, 3);

	return put_nal(0x68, &b, out, size);
}

void h264_slice(struct fh_enc_frame *frame)
{
	struct bits b = { .num = 0 };

	put_ue(&b, 0);
	put_ue(&b, frame->idr ? 7 : 5);
	put_ue(&b, 0);
	put(&b, frame->frame_num, 16);
	if (frame->idr) {
		put_ue(&b, frame->idr_pic_id);
		put(&b, 0, 2);
	} else {
		put(&b, 0, 3);
		put_ue(&b, 0);
	}
	put_se(&b, frame->qp - 26);
	while (b.num & 7)
		put(&b, 1, 1);

	frame->header_len = b.num / 8;
	memcpy(frame->header, b.data, frame->header_len);
}
