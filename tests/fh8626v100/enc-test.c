// SPDX-License-Identifier: GPL-2.0-only
/*
 * Encodes a moving pattern and writes it to a file:
 * enc-test WIDTH HEIGHT FRAMES GOP QP OUTPUT
 * With a GOP of 0 it writes the pattern itself, as NV12, on any machine.
 *
 * Copyright (C) 2026 OpenIPC
 */
/* mmap() offsets are addresses over 2 GiB */
#define _FILE_OFFSET_BITS 64

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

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

static void paint(unsigned char *y, unsigned char *c, int w, int h, int t)
{
	int i, j;

	for (j = 0; j < h; j++)
		for (i = 0; i < w; i++)
			y[j * w + i] = 32 + (((i + 3 * t) ^ j) & 127);
	for (j = 0; j < h / 2; j++)
		for (i = 0; i < w; i += 2) {
			c[j * w + i] = 64 + (i * 128 / w);
			c[j * w + i + 1] = 64 + (j * 256 / h);
		}
	for (j = h / 4; j < h / 2; j++)
		memset(y + j * w + (t * 8) % (w / 2), 235, 64);
}

int main(int argc, char **argv)
{
	struct fh_enc_config cfg = { .stream_size = 1 << 20 };
	struct fh_media_buf buf;
	unsigned char *stream, *luma;
	int fd, w, h, frames, gop, qp, i, num = 0;
	FILE *out;

	if (argc < 7)
		return 2;
	w = atoi(argv[1]);
	h = atoi(argv[2]);
	frames = atoi(argv[3]);
	gop = atoi(argv[4]);
	qp = atoi(argv[5]);
	out = fopen(argv[6], "wb");
	if (!gop && out) {
		int cw = (w + 31) & ~31, ch = (h + 15) & ~15;

		luma = malloc(cw * ch * 3 / 2);
		for (i = 0; luma && i < frames; i++) {
			paint(luma, luma + cw * ch, cw, ch, i);
			fwrite(luma, 1, cw * ch * 3 / 2, out);
		}
		return fclose(out) || !luma;
	}
	fd = open("/dev/fh_media", O_RDWR);
	cfg.width = w;
	cfg.height = h;
	if (fd < 0 || !out || ioctl(fd, FH_ENC_CONFIG, &cfg)) {
		perror("setup");
		return 1;
	}
	buf.size = cfg.width * cfg.height * 3 / 2;
	if (ioctl(fd, FH_MEDIA_ALLOC, &buf)) {
		perror("alloc");
		return 1;
	}
	stream = mmap(NULL, cfg.stream_size, PROT_READ, MAP_SHARED, fd,
		      cfg.stream_addr);
	luma = mmap(NULL, buf.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
		    buf.addr);
	if (stream == MAP_FAILED || luma == MAP_FAILED) {
		perror("mmap");
		return 1;
	}

	for (i = 0; i < frames; i++, num++) {
		struct fh_enc_frame frame = {
			.luma = buf.addr,
			.chroma = buf.addr + cfg.width * cfg.height,
			.idr = i % gop == 0,
			.qp = qp,
			.level = 41,
		};
		struct bits b = { .n = 0 };

		if (frame.idr) {
			num = 0;
			frame.idr_pic_id = i / gop & 1;
			parameter_sets(out, w, h, cfg.width, cfg.height);
		}
		frame.frame_num = num;
		ue(&b, 0);
		ue(&b, frame.idr ? 7 : 5);
		ue(&b, 0);
		put(&b, num, 16);
		if (frame.idr) {
			ue(&b, frame.idr_pic_id);
			put(&b, 0, 2);
		} else {
			put(&b, 0, 3);
			ue(&b, 0);
		}
		se(&b, qp - 26);
		while (b.n & 7)
			put(&b, 1, 1);
		frame.header_len = b.n / 8;
		memcpy(frame.header, b.data, frame.header_len);

		paint(luma, luma + cfg.width * cfg.height, cfg.width,
		      cfg.height, i);
		if (ioctl(fd, FH_ENC_FRAME, &frame)) {
			perror("encode");
			return 1;
		}
		fwrite(stream + FH_ENC_NAL_OFFSET, 1, frame.bytes, out);
		printf("%d: %s %u bytes, %u us\n", i, frame.idr ? "I" : "P",
		       frame.bytes, frame.busy_us);
	}
	fclose(out);

	return 0;
}
