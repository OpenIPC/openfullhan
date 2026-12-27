/* SPDX-License-Identifier: GPL-2.0-only */
/* H.264 headers for the tests */
#ifndef H264_H
#define H264_H

#include <stdio.h>
#include <string.h>

#include "../../kernel/fh8626v100/fh_media_uapi.h"

struct bits {
	unsigned char data[64];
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

static void se(struct bits *b, int val)
{
	ue(b, val <= 0 ? -2 * val : 2 * val - 1);
}

static void nal(FILE *f, int type, struct bits *b)
{
	unsigned int i, zeros = 0;

	put(b, 1, 1);
	while (b->n & 7)
		put(b, 0, 1);
	fwrite("\0\0\0\1", 1, 4, f);
	fputc(type, f);
	for (i = 0; i < b->n / 8; i++) {
		if (zeros == 2 && b->data[i] <= 3) {
			fputc(3, f);
			zeros = 0;
		}
		fputc(b->data[i], f);
		zeros = b->data[i] ? 0 : zeros + 1;
	}
}

static void parameter_sets(FILE *f, int w, int h, int cw, int ch)
{
	struct bits b = { .n = 0 };

	put(&b, 77, 8);
	put(&b, 0, 8);
	put(&b, 41, 8);
	ue(&b, 0);
	ue(&b, 12);
	ue(&b, 2);
	ue(&b, 1);
	put(&b, 0, 1);
	ue(&b, cw / 16 - 1);
	ue(&b, ch / 16 - 1);
	put(&b, 3, 2);
	put(&b, 1, 1);
	ue(&b, 0);
	ue(&b, (cw - w) / 2);
	ue(&b, 0);
	ue(&b, (ch - h) / 2);
	put(&b, 0, 1);
	nal(f, 0x67, &b);

	b.n = 0;
	ue(&b, 0);
	ue(&b, 0);
	put(&b, 2, 2);
	ue(&b, 0);
	ue(&b, 0);
	ue(&b, 0);
	put(&b, 0, 3);
	se(&b, 0);
	se(&b, 0);
	se(&b, 0);
	put(&b, 0, 3);
	nal(f, 0x68, &b);
}

/* Picture n of a sequence with an IDR picture every gop */
static inline void h264_header(FILE *f, struct fh_enc_frame *frame, int n,
			       int gop, int w, int h, int cw, int ch)
{
	struct bits b = { .n = 0 };
	int num = n % gop;

	frame->idr = !num;
	frame->level = 41;
	frame->frame_num = num;
	if (frame->idr) {
		frame->idr_pic_id = n / gop & 1;
		parameter_sets(f, w, h, cw, ch);
	}
	ue(&b, 0);
	ue(&b, frame->idr ? 7 : 5);
	ue(&b, 0);
	put(&b, num, 16);
	if (frame->idr) {
		ue(&b, frame->idr_pic_id);
		put(&b, 0, 2);
	} else {
		put(&b, 0, 3);
		ue(&b, 0);
	}
	se(&b, frame->qp - 26);
	while (b.n & 7)
		put(&b, 1, 1);
	frame->header_len = b.n / 8;
	memcpy(frame->header, b.data, frame->header_len);
}

#endif
