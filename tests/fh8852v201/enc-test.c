// SPDX-License-Identifier: GPL-2.0-only
/*
 * Encodes a moving pattern and writes it to a file:
 * enc-test h264|main|high|h265 WIDTH HEIGHT FRAMES GOP QP OUTPUT
 * One more argument is the size of a stream buffer too small for a picture.
 * With a GOP of 0 it writes the pattern itself, as NV12, on any machine.
 *
 * Copyright (C) 2026 OpenIPC
 */
/* mmap() offsets are addresses over 2 GiB */
#define _FILE_OFFSET_BITS 64

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "sets.h"

#define PAD	32

static void paint(unsigned char *y, unsigned char *c, int stride, int w, int h,
		  int t)
{
	int i, j;

	for (j = 0; j < h; j++)
		for (i = 0; i < w; i++)
			y[j * stride + i] = 32 + (((i + 3 * t) ^ j) & 127);
	for (j = 0; j < h / 2; j++)
		for (i = 0; i < w; i += 2) {
			c[j * stride + i] = 64 + (i * 128 / w);
			c[j * stride + i + 1] = 64 + (j * 256 / h);
		}
	for (j = h / 4; j < h / 2; j++)
		memset(y + j * stride + (t * 8) % (w / 2), 235, w / 4);
}

static int expect(int fd, unsigned long cmd, void *arg, int error,
		  const char *what)
{
	int ret = ioctl(fd, cmd, arg);

	if (ret != -1 || errno != error) {
		printf("FAIL %s: %d errno %d\n", what, ret, errno);
		return 1;
	}

	return 0;
}

static int refusals(int fd, struct fh_veu_config *cfg,
		    const struct fh_veu_frame *good)
{
	struct fh_veu_frame frame;
	int bad = 0;

	bad += expect(fd, FH_VEU_CONFIG, cfg, EBUSY, "second configuration");
	frame = *good;
	frame.idr = 0;
	frame.header_len = 0;
	bad += expect(fd, FH_VEU_PICTURE, &frame, ENODATA, "P first");
	frame = *good;
	frame.luma = 0xa0000000;
	bad += expect(fd, FH_VEU_PICTURE, &frame, EINVAL, "kernel's memory");
	frame = *good;
	frame.qp = 52;
	bad += expect(fd, FH_VEU_PICTURE, &frame, EINVAL, "QP 52");
	frame = *good;
	frame.header_len = sizeof(frame.header) + 1;
	bad += expect(fd, FH_VEU_PICTURE, &frame, EINVAL, "long header");
	frame = *good;
	frame.stride = cfg->width - 16;
	bad += expect(fd, FH_VEU_PICTURE, &frame, EINVAL, "short lines");

	return bad;
}

int main(int argc, char **argv)
{
	static const char * const names[] = { "h264", "main", "high", "h265" };
	static const int modes[] = {
		0, FH_VEU_CABAC, FH_VEU_CABAC | FH_VEU_8X8, FH_VEU_H265,
	};
	struct fh_veu_config cfg = { .stream_size = 1 << 20 };
	struct fh_media_buf buf;
	unsigned char *stream, *luma;
	int fd, w, h, frames, gop, qp, i, stride, coded = 0;
	FILE *out;

	if (argc < 8)
		return 2;
	for (i = 0; i < 4 && strcmp(argv[1], names[i]); i++)
		;
	if (i == 4)
		return 2;
	cfg.flags = modes[i];
	w = atoi(argv[2]);
	h = atoi(argv[3]);
	frames = atoi(argv[4]);
	gop = atoi(argv[5]);
	qp = atoi(argv[6]);
	out = fopen(argv[7], "wb");
	if (!gop && out) {
		luma = malloc(w * h * 3 / 2);
		for (i = 0; luma && i < frames; i++) {
			paint(luma, luma + w * h, w, w, h, i);
			fwrite(luma, 1, w * h * 3 / 2, out);
		}
		return fclose(out) || !luma;
	}

	if (argc > 8)
		cfg.stream_size = atoi(argv[8]);
	fd = open("/dev/fh_media", O_RDWR);
	cfg.width = w;
	cfg.height = h;
	if (fd < 0 || !out || ioctl(fd, FH_VEU_CONFIG, &cfg)) {
		perror("setup");
		return 1;
	}
	stride = cfg.width + PAD;
	buf.size = stride * cfg.height + 1024 + stride * cfg.height / 2;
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
		int chroma = (stride * cfg.height + 1023) & ~1023;
		struct fh_veu_frame frame = {
			.luma = buf.addr,
			.chroma = buf.addr + chroma,
			.stride = stride,
			.idr = !(i % gop),
			.qp = qp,
		};

		if (frame.idr)
			frame.header_len = cfg.flags & FH_VEU_H265 ?
				sets_h265(frame.header, w, h) :
				sets_h264(frame.header, cfg.flags, w, h);
		paint(luma, luma + chroma, stride, w, h, i);
		if (!i && refusals(fd, &cfg, &frame))
			return 1;
		if (argc > 8) {
			i = expect(fd, FH_VEU_PICTURE, &frame, ENOSPC, "full");
			frame.idr = 0;
			frame.header_len = 0;
			i += expect(fd, FH_VEU_PICTURE, &frame, ENODATA,
				    "P after a lost picture");
			printf("%s full buffer\n", i ? "FAIL" : "PASS");
			return i;
		}
		if (ioctl(fd, FH_VEU_PICTURE, &frame)) {
			perror("encode");
			return 1;
		}
		fwrite(frame.header, 1, frame.header_len, out);
		fwrite(stream + frame.offset, 1, frame.bytes, out);
		coded += frame.bytes;
		if (i < 2)
			printf("%d: %s %u bytes at %u, %u us\n", i,
			       frame.idr ? "I" : "P", frame.bytes,
			       frame.offset, frame.busy_us);
	}
	if (fclose(out)) {
		perror("output");
		return 1;
	}
	printf("PASS %s %dx%d QP %d: %d pictures, %d bytes\n", argv[1], w, h,
	       qp, frames, coded);

	return 0;
}
