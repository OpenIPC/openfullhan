// SPDX-License-Identifier: GPL-2.0-only
/*
 * GC2053 through the scaler to JPEG: cap-test FRAMES LINES WIDTHxHEIGHT:OUTPUT...
 * LINES the exposure. An output a scaler channel. The input is then stopped and started again.
 *
 * Copyright (C) 2026 OpenIPC
 */
#define _FILE_OFFSET_BITS 64

#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "../../libraries/media/fh8626v100/dsp/dsp.h"
#include "../../libraries/sensor/fh8626v100/gc2053-regs.h"
#include "fh_media_uapi.h"

#define ISP_INPUT	0x28
#define ISP_BLACK	0x13c
#define ISP_WB_BG	0x570
#define ISP_WB_GR	0x574

static int die(const char *what)
{
	perror(what);
	exit(1);
}

static void sensor_start(unsigned int lines)
{
	const uint8_t shutter[][2] = {
		{ 0xfe, 0 }, { 0x03, lines >> 8 }, { 0x04, lines },
	};
	int fd = open("/dev/i2c-0", O_RDWR);
	uint8_t reg = 0xf0, id[2];
	unsigned int i;

	if (fd < 0 || ioctl(fd, I2C_SLAVE_FORCE, 0x37))
		die("i2c");
	if (write(fd, &reg, 1) != 1 || read(fd, id, 1) != 1)
		die("sensor");
	reg = 0xf1;
	if (write(fd, &reg, 1) != 1 || read(fd, id + 1, 1) != 1)
		die("sensor");
	printf("sensor %02x%02x\n", id[0], id[1]);
	for (i = 0; i < sizeof(gc2053_regs) / 2; i++)
		if (write(fd, gc2053_regs[i], 2) != 2)
			die("sensor");
	for (i = 0; i < sizeof(shutter) / 2; i++)
		if (write(fd, shutter[i], 2) != 2)
			die("sensor");
	close(fd);
}

static void start(int fd)
{
	struct fh_csi_config csi = { 2, 0xb };
	struct fh_isp_event event = { .timeout_ms = 2000 };
	unsigned int i;

	if (ioctl(fd, FH_CSI_START, &csi) || ioctl(fd, FH_ISP_START))
		die("start");
	for (i = 0; i < 2; i++) {
		event.what = i;
		if (ioctl(fd, FH_ISP_WAIT, &event))
			die("wait");
	}
}

static void capture(int fd, int c, int frames, const struct fh_vpu_channel *ch,
		    const struct fh_jpeg_config *jpeg, const uint8_t *stream,
		    const char *name)
{
	unsigned long long t0 = 0, last = 0;
	unsigned int first = 0, busy = 0;
	struct fh_jpeg_frame f = {
		.width = ch->width, .height = ch->height, .stride = ch->stride,
	};
	uint8_t *copy;
	FILE *out;
	int i;

	jpeg_quant(30, f.quant);
	for (i = 0; i < frames; i++) {
		struct fh_vpu_frame pic = { .channel = c, .timeout_ms = 3000 };

		if (ioctl(fd, FH_VPU_GET, &pic))
			die("get");
		if (!i) {
			first = pic.sequence;
			t0 = pic.time_us;
		} else if (pic.time_us <= last) {
			printf("FAIL channel %d: pictures out of order\n", c);
			exit(1);
		}
		last = pic.time_us;
		f.luma = pic.luma;
		f.chroma = pic.chroma;
		if (ioctl(fd, FH_JPEG_PICTURE, &f))
			die("jpeg");
		busy += f.busy_us;
		if (ioctl(fd, FH_VPU_PUT, &pic))
			die("put");
		if (!ioctl(fd, FH_VPU_PUT, &pic)) {
			printf("FAIL channel %d: put twice\n", c);
			exit(1);
		}
		if (i == frames - 1)
			printf("channel %d: %d pictures of %u in %llu ms, %u us each, last %u bytes\n",
			       c, frames, pic.sequence - first + 1,
			       (last - t0) / 1000, busy / frames, f.bytes);
	}
	copy = malloc(f.bytes);
	out = fopen(name, "wb");
	if (!copy || !out || f.bytes > jpeg->stream_size)
		die(name);
	memcpy(copy, stream, f.bytes);
	jpeg_set_size(copy, f.bytes, ch->width, ch->height);
	if (fwrite(copy, 1, f.bytes, out) != f.bytes || fclose(out))
		die(name);
	free(copy);
}

int main(int argc, char **argv)
{
	struct fh_vpu_input in = { 1920, 1080 };
	struct fh_jpeg_config jpeg = { .stream_size = 1 << 20 };
	struct fh_vpu_channel ch[2], bad = { 2, 640, 360, 3, 0, 0 };
	struct fh_vpu_frame pic = { .timeout_ms = 200 };
	int fd = open("/dev/fh_media", O_RDWR), other, i, n, round;
	unsigned int rate = 24000000;
	volatile uint32_t *isp;
	uint8_t *stream;

	if (argc < 4 || argc > 5 || fd < 0)
		die("cap-test FRAMES LINES WIDTHxHEIGHT:OUTPUT...");
	if (ioctl(fd, FH_CSI_CLOCK, &rate) || ioctl(fd, FH_VPU_INPUT, &in) ||
	    ioctl(fd, FH_JPEG_CONFIG, &jpeg))
		die("setup");
	stream = mmap(NULL, jpeg.stream_size, PROT_READ, MAP_SHARED, fd,
		      jpeg.stream_addr);
	isp = mmap(NULL, FH_ISP_REGS_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED,
		   fd, FH_ISP_REGS);
	if (stream == MAP_FAILED || isp == MAP_FAILED)
		die("mmap");

	other = open("/dev/fh_media", O_RDWR);
	if (!ioctl(fd, FH_VPU_CHANNEL, &bad) || !ioctl(other, FH_VPU_INPUT, &in)) {
		printf("FAIL a channel or an input that is not to be had\n");
		return 1;
	}
	close(other);

	for (i = 3; i < argc; i++) {
		memset(&ch[i - 3], 0, sizeof(ch[0]));
		ch[i - 3].channel = i - 3;
		ch[i - 3].buffers = 3;
		sscanf(argv[i], "%ux%u:%n", &ch[i - 3].width,
		       &ch[i - 3].height, &n);
		if (ioctl(fd, FH_VPU_CHANNEL, &ch[i - 3]))
			die("channel");
		argv[i] += n;
	}

	sensor_start(atoi(argv[2]));
	for (round = 0; round < 2; round++) {
		if (round && ioctl(fd, FH_VPU_INPUT, &in))
			die("input");
		isp[ISP_INPUT / 4] |= 2 << 3;
		isp[ISP_BLACK / 4] = 0x00420042;
		isp[ISP_BLACK / 4 + 1] = 0x00420042;
		isp[ISP_WB_BG / 4] = 0x02000380;
		isp[ISP_WB_GR / 4] = 0x03800200;
		start(fd);
		for (i = 3; i < argc; i++)
			capture(fd, i - 3, atoi(argv[1]), &ch[i - 3], &jpeg,
				stream, argv[i]);
		if (ioctl(fd, FH_ISP_STOP))
			die("stop");
		while (!ioctl(fd, FH_VPU_GET, &pic))
			ioctl(fd, FH_VPU_PUT, &pic);
		if (errno != ETIMEDOUT)
			die("pictures after the stop");
		if (ioctl(fd, FH_CSI_STOP))
			die("stop");
	}
	printf("PASSED\n");

	return 0;
}
