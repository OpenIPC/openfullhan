// SPDX-License-Identifier: GPL-2.0-only
/*
 * FH8852V201 JPEG: codes a drawn picture, and tries what must be refused
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "../../libraries/media/fh8626v100/dsp/dsp.h"
#include "fh_media_uapi.h"

static int failed;

static void check(const char *what, int ok)
{
	printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	failed |= !ok;
}

static int refused(int fd, struct fh_jpeg_frame f, int want)
{
	return ioctl(fd, FH_JPEG_PICTURE, &f) < 0 && errno == want;
}

static void draw(uint8_t *y, uint8_t *c, unsigned int stride,
		 unsigned int width, unsigned int height)
{
	unsigned int i, j;

	for (j = 0; j < height; j++)
		for (i = 0; i < width; i++)
			y[j * stride + i] = 16 + (i * 200 / width + j * 20 / height) % 220;
	for (j = 0; j < height / 2; j++)
		for (i = 0; i < width / 2; i++) {
			c[j * stride + i * 2] = 64 + i * 256 / width;
			c[j * stride + i * 2 + 1] = 64 + j * 256 / height;
		}
}

int main(int argc, char **argv)
{
	unsigned int width = argc > 2 ? atoi(argv[2]) : 1920;
	unsigned int height = argc > 3 ? atoi(argv[3]) : 1080;
	unsigned int stride = (width + 31) & ~31, rows = (height + 15) & ~15;
	struct fh_media_buf buf = { .size = stride * rows * 3 / 2 };
	struct fh_jpeg_config cfg = { .stream_size = 1 << 20 };
	struct fh_jpeg_config small = { .stream_size = 4096 };
	struct fh_jpeg_frame f = { .width = width, .height = height,
				   .stride = stride }, bad;
	int fd = open("/dev/fh_media", O_RDWR), fd2, out;
	uint8_t *pic, *jpg;

	if (fd < 0 || argc < 2) {
		fprintf(stderr, "jpeg-test <file> [width height]\n");
		return 2;
	}
	jpeg_quant(30, f.quant);
	check("picture before the stream refused", refused(fd, f, EINVAL));
	check("allocate", !ioctl(fd, FH_MEDIA_ALLOC, &buf));
	check("configure", !ioctl(fd, FH_JPEG_CONFIG, &cfg));
	check("second configure refused",
	      ioctl(fd, FH_JPEG_CONFIG, &cfg) < 0 && errno == EBUSY);
	pic = mmap(NULL, buf.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
		   buf.addr);
	jpg = mmap(NULL, cfg.stream_size, PROT_READ, MAP_SHARED, fd,
		   cfg.stream_addr);
	if (pic == MAP_FAILED || jpg == MAP_FAILED) {
		perror("mmap");
		return 1;
	}
	f.luma = buf.addr;
	f.chroma = buf.addr + stride * rows;
	draw(pic, pic + stride * rows, stride, width, height);

	bad = f;
	bad.luma = 0xa0000000;
	check("the kernel's memory refused", refused(fd, bad, EINVAL));
	bad = f;
	bad.chroma = f.luma + buf.size - 64;
	check("chroma past the buffer refused", refused(fd, bad, EINVAL));
	bad = f;
	bad.quant[5] = 0;
	check("zero quantiser refused", refused(fd, bad, EINVAL));

	fd2 = open("/dev/fh_media", O_RDWR);
	check("small stream", !ioctl(fd2, FH_JPEG_CONFIG, &small));
	bad = f;
	check("too small a stream reported",
	      ioctl(fd2, FH_JPEG_PICTURE, &bad) < 0);
	close(fd2);

	check("picture", !ioctl(fd, FH_JPEG_PICTURE, &f));
	printf("     %u bytes in %u us\n", f.bytes, f.busy_us);
	if (f.bytes) {
		uint8_t *copy = malloc(f.bytes);

		memcpy(copy, jpg, f.bytes);
		jpeg_set_size(copy, f.bytes, width, height);
		out = open(argv[1], O_WRONLY | O_CREAT | O_TRUNC, 0644);
		check("write", write(out, copy, f.bytes) == (int)f.bytes);
		close(out);
	}
	printf("%s\n", failed ? "FAILED" : "PASSED");

	return failed;
}
