// SPDX-License-Identifier: GPL-2.0-only
/*
 * GC1054 to H.264 through libdsp:
 * dsp-test SECONDS WIDTHxHEIGHT:KBITS:OUTPUT...
 *
 * Copyright (C) 2026 OpenIPC
 */
#define _FILE_OFFSET_BITS 64

#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "dsp/fh_system_mpi.h"
#include "dsp/fh_venc_mpi.h"
#include "dsp/fh_vpu_mpi.h"
#include "fh_media_uapi.h"
#include "../../libraries/sensor/fh8626v100/gc1054-regs.h"

#define CHECK(call) do {						\
	int ret_ = (call);						\
	if (ret_) {							\
		printf("%s: %d\n", #call, ret_);			\
		exit(1);						\
	}								\
} while (0)

static void sensor_start(void)
{
	static const uint8_t on[][2] = {
		{ 0xfe, 0 }, { 0x07, 0 }, { 0x08, 160 }, { 0x03, 2 },
		{ 0x04, 0 }, { 0xfe, 3 }, { 0x10, 0x90 }, { 0xfe, 0 },
	};
	int fd = open("/dev/i2c-0", O_RDWR);
	unsigned int i;

	CHECK(fd < 0 || ioctl(fd, I2C_SLAVE_FORCE, 0x21));
	for (i = 0; i < sizeof(gc1054_regs) / 2; i++)
		CHECK(write(fd, gc1054_regs[i], 2) != 2);
	for (i = 0; i < sizeof(on) / 2; i++)
		CHECK(write(fd, on[i], 2) != 2);
	close(fd);
}

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
	struct { FILE *out; int kbits; unsigned pics, idr, bytes; } chn[3] = { 0 };
	FH_VPU_SIZE vi = { { 1280, 720 } };
	struct fh_csi_config csi = { 1, 5 };
	unsigned int rate = 24000000;
	volatile unsigned int *isp;
	FH_VPU_STREAM pic;
	double end, half;
	int fd = open("/dev/fh_media", O_RDWR), i, n = argc - 2;

	if (n < 1 || n > 3 || fd < 0)
		return 1;
	isp = mmap(NULL, FH_ISP_REGS_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED,
		   fd, FH_ISP_REGS);
	CHECK(isp == MAP_FAILED);
	isp[0x30 / 4] = 719 << 16 | 1279;
	isp[0x168 / 4] = 64 << 3 | 64 << 19;

	CHECK(FH_SYS_Init());
	CHECK(FH_VPSS_SetViAttr(&vi));
	CHECK(FH_VPSS_Enable(VPU_MODE_ISP));
	for (i = 0; i < n; i++) {
		FH_VENC_CHN_CONFIG cfg = { 0 };
		FH_VENC_CHN_CAP cap = { FH_NORMAL_H264, { 1280, 720 }, 0 };
		FH_VPU_CHN_CONFIG vpu;
		FH_H264_VBR_ATTR *rc = &cfg.rc_attr.h264_vbr;
		int w, h, at = 0;

		sscanf(argv[i + 2], "%dx%d:%d:%n", &w, &h, &chn[i].kbits, &at);
		chn[i].out = fopen(argv[i + 2] + at, "wb");
		vpu.vpu_chn_size.u32Width = w;
		vpu.vpu_chn_size.u32Height = h;
		CHECK(FH_VPSS_SetChnAttr(i, &vpu));
		CHECK(FH_VPSS_OpenChn(i));
		CHECK(FH_VPSS_SetVOMode(i, VPU_VOMODE_SCAN));
		CHECK(FH_VENC_CreateChn(i, &cap));
		cfg.chn_attr.enc_type = FH_NORMAL_H264;
		cfg.chn_attr.h264_attr.profile = H264_PROFILE_MAIN;
		cfg.chn_attr.h264_attr.i_frame_intterval = 25;
		cfg.chn_attr.h264_attr.size = vpu.vpu_chn_size;
		cfg.rc_attr.rc_type = FH_RC_H264_VBR;
		rc->init_qp = 35;
		rc->bitrate = chn[i].kbits * 1000;
		rc->IminQP = rc->PminQP = 12;
		rc->ImaxQP = rc->PmaxQP = 48;
		rc->FrameRate.frame_count = 25;
		rc->FrameRate.frame_time = 1;
		CHECK(FH_VENC_SetChnAttr(i, &cfg));
		CHECK(FH_VENC_StartRecvPic(i));
		CHECK(FH_SYS_BindVpu2Enc(i, i));
	}
	CHECK(ioctl(fd, FH_CSI_CLOCK, &rate));
	sensor_start();
	CHECK(ioctl(fd, FH_CSI_START, &csi));
	CHECK(ioctl(fd, FH_ISP_START));

	end = now() + atoi(argv[1]);
	half = now() + atoi(argv[1]) / 2.0;
	while (now() < end) {
		FH_VENC_STREAM s;
		FH_H264_STREAM *h = &s.h264_stream;
		unsigned int j;

		CHECK(FH_VENC_GetStream_Block(FH_STREAM_ALL, &s));
		CHECK(s.stmtype != FH_STREAM_H264);
		for (j = 0; j < h->nalu_cnt; j++)
			fwrite(h->nalu[j].start, 1, h->nalu[j].length,
			       chn[h->chan].out);
		chn[h->chan].pics++;
		chn[h->chan].idr += h->frame_type == FH_FRAME_I;
		if (half && now() > half) {
			/* From here on the rate is what counts */
			for (j = 0; j < 3; j++)
				chn[j].bytes = 0;
			half = 0;
			CHECK(FH_VENC_RequestIDR(0));
			CHECK(FH_VPSS_GetChnFrame(0, &pic));
			printf("frame %ux%u stride %u luma %02x %02x\n",
			       pic.size.u32Width, pic.size.u32Height,
			       pic.stride, ((uint8_t *)pic.yluma.vbase)[0],
			       ((uint8_t *)pic.yluma.vbase)[pic.yluma.size / 2]);
		}
		chn[h->chan].bytes += h->length;
		CHECK(FH_VENC_ReleaseStream(h->chan));
	}
	for (i = 0; i < n; i++)
		printf("channel %d: %u pictures, %u IDR, %.0f kbit/s of %d\n",
		       i, chn[i].pics, chn[i].idr,
		       chn[i].bytes * 8 / 500.0 / atoi(argv[1]), chn[i].kbits);

	CHECK(FH_SYS_Exit());
	CHECK(ioctl(fd, FH_ISP_STOP));
	CHECK(ioctl(fd, FH_CSI_STOP));

	return 0;
}
