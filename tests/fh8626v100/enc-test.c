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

#include "h264.h"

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
	int fd, w, h, frames, gop, qp, i;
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

	for (i = 0; i < frames; i++) {
		struct fh_enc_frame frame = {
			.luma = buf.addr,
			.chroma = buf.addr + cfg.width * cfg.height,
			.qp = qp,
		};

		h264_header(out, &frame, i, gop, w, h, cfg.width, cfg.height);
		paint(luma, luma + cfg.width * cfg.height, cfg.width,
		      cfg.height, i);
		if (ioctl(fd, FH_ENC_PICTURE, &frame)) {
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
