// SPDX-License-Identifier: GPL-2.0-only
/*
 * GC1054 to H.264: cap-test FRAMES SLOW_MS WIDTHxHEIGHT:OUTPUT...
 * An output a scaler channel, each coded by a process of its own that
 * sleeps SLOW_MS a picture.
 *
 * Copyright (C) 2026 OpenIPC
 */
#define _FILE_OFFSET_BITS 64

#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "h264.h"
#include "../../libraries/sensor/fh8626v100/gc1054-regs.h"

static int die(const char *what)
{
	perror(what);
	exit(1);
}

static void sensor_start(void)
{
	static const uint8_t on[][2] = {
		{ 0xfe, 0 }, { 0x07, 0 }, { 0x08, 160 }, { 0x03, 2 },
		{ 0x04, 0 }, { 0xfe, 3 }, { 0x10, 0x90 }, { 0xfe, 0 },
	};
	int fd = open("/dev/i2c-0", O_RDWR);
	unsigned int i;

	if (fd < 0 || ioctl(fd, I2C_SLAVE_FORCE, 0x21))
		die("i2c");
	for (i = 0; i < sizeof(gc1054_regs) / 2; i++)
		if (write(fd, gc1054_regs[i], 2) != 2)
			die("sensor");
	for (i = 0; i < sizeof(on) / 2; i++)
		if (write(fd, on[i], 2) != 2)
			die("sensor");
	close(fd);
}

static int channel(int c, int frames, int slow, int w, int h, const char *name)
{
	struct fh_vpu_channel ch = { c, w, h, 4 };
	struct fh_enc_config cfg = { w, h, 1 << 20 };
	int fd = open("/dev/fh_media", O_RDWR), i;
	FILE *out = fopen(name, "wb");
	unsigned int first = 0, bytes = 0;
	unsigned long long t0 = 0;
	unsigned char *stream;

	if (fd < 0 || !out || ioctl(fd, FH_VPU_CHANNEL, &ch) ||
	    ioctl(fd, FH_ENC_CONFIG, &cfg))
		die(name);
	stream = mmap(NULL, cfg.stream_size, PROT_READ, MAP_SHARED, fd,
		      cfg.stream_addr);
	if (stream == MAP_FAILED)
		die("mmap");
	for (i = 0; i < frames; i++) {
		struct fh_vpu_frame pic = { .channel = c, .timeout_ms = 3000 };
		struct fh_enc_frame frame = { .qp = 28 };

		if (ioctl(fd, FH_VPU_GET, &pic))
			die("get");
		if (!i) {
			first = pic.sequence;
			t0 = pic.time_us;
		}
		frame.luma = pic.luma;
		frame.chroma = pic.chroma;
		h264_header(out, &frame, i, 12, w, h, cfg.width, cfg.height);
		if (ioctl(fd, FH_ENC_PICTURE, &frame))
			die("encode");
		fwrite(stream + FH_ENC_NAL_OFFSET, 1, frame.bytes, out);
		bytes += frame.bytes;
		usleep(slow * 1000);
		if (ioctl(fd, FH_VPU_PUT, &pic))
			die("put");
		if (i == frames - 1)
			printf("%s: %d pictures of %u in %llu ms, %u bytes\n",
			       name, frames, pic.sequence - first + 1,
			       (pic.time_us - t0) / 1000, bytes);
	}
	fclose(out);

	return 0;
}

int main(int argc, char **argv)
{
	struct fh_vpu_input in = { 1280, 720 };
	struct fh_csi_config csi = { 1, 5 };
	struct fh_isp_event event = { .timeout_ms = 1000 };
	volatile unsigned int *isp;
	unsigned int rate = 24000000;
	int fd = open("/dev/fh_media", O_RDWR), i, status, ret = 0;

	if (argc < 4 || fd < 0)
		die("usage");
	isp = mmap(NULL, FH_ISP_REGS_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED,
		   fd, FH_ISP_REGS);
	if (isp == MAP_FAILED)
		die("isp");
	isp[0x30 / 4] = 719 << 16 | 1279;
	isp[0x168 / 4] = 64 << 3 | 64 << 19;
	if (ioctl(fd, FH_VPU_INPUT, &in) || ioctl(fd, FH_CSI_CLOCK, &rate))
		die("input");
	for (i = 3; i < argc; i++) {
		int w, h, n = 0;

		sscanf(argv[i], "%dx%d:%n", &w, &h, &n);
		if (!fork())
			return channel(i - 3, atoi(argv[1]), atoi(argv[2]), w,
				       h, argv[i] + n);
		/* Channel 2 wants channel 1 there */
		usleep(300000);
	}
	sensor_start();
	if (ioctl(fd, FH_CSI_START, &csi) || ioctl(fd, FH_ISP_START))
		die("start");
	if (ioctl(fd, FH_ISP_WAIT, &event))
		die("wait");
	while (wait(&status) > 0)
		ret |= status;
	event.since = ~0;
	ioctl(fd, FH_ISP_WAIT, &event);
	printf("%u starts, %u ends, %u overflows, status %d\n", event.starts,
	       event.ends, event.overflows, ret);
	if (ioctl(fd, FH_ISP_STOP) || ioctl(fd, FH_CSI_STOP))
		die("stop");

	return !!ret;
}
