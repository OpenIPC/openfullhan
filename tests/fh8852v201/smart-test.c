// SPDX-License-Identifier: GPL-2.0-only
/*
 * Smart streams of a GC2053, with the background model:
 * smart-test SECONDS WIDTHxHEIGHT h264|h265 normal|smart|alone QP OUTPUT
 *
 * alone is smart without the model, which has to come out as normal. The
 * interval of the I pictures is 10.
 *
 * Copyright (C) 2026 OpenIPC
 */
#define _FILE_OFFSET_BITS 64

#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "dsp/fh_bgm_mpi.h"
#include "dsp/fh_system_mpi.h"
#include "dsp/fh_venc_mpi.h"
#include "dsp/fh_vpu_mpi.h"
#include "fh_media_uapi.h"
#include "../../libraries/sensor/fh8626v100/gc2053-regs.h"

#define INTERVAL	10

#define CHECK(call) do {						\
	int ret_ = (call);						\
	if (ret_) {							\
		printf("FAIL line %d %s: %d\n", __LINE__, #call, ret_);	\
		exit(1);						\
	}								\
} while (0)

static void sensor_start(void)
{
	/* 60 lines: greys, not white */
	static const uint8_t exposure[][2] = {
		{ 0xfe, 0 }, { 0x03, 0 }, { 0x04, 60 },
	};
	int fd = open("/dev/i2c-0", O_RDWR);
	unsigned int i;

	CHECK(fd < 0 || ioctl(fd, I2C_SLAVE_FORCE, 0x37));
	for (i = 0; i < sizeof(gc2053_regs) / 2; i++)
		CHECK(write(fd, gc2053_regs[i], 2) != 2);
	for (i = 0; i < sizeof(exposure) / 2; i++)
		CHECK(write(fd, exposure[i], 2) != 2);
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
	FH_VPU_SIZE vi = { { 1920, 1080 } };
	FH_VPU_CHN_CONFIG vpu;
	FH_VENC_CHN_CAP cap = { 0x3f, { 1920, 1080 } };
	FH_VENC_CHN_CONFIG cfg = { 0 };
	FH_SIZE blocks = { 1920 / 8, 1080 / 8 }, none = { 0, 0 };
	struct fh_csi_config csi = { 2, 8 };
	struct fh_bgm_state state = { 0 };
	unsigned int rate = 24000000, pics = 0, idr = 0, bytes = 0;
	int fd = open("/dev/fh_media", O_RDWR), qp;
	volatile unsigned int *isp;
	bool smart, model, h265;
	double end;
	FILE *out;

	if (argc != 7 || fd < 0 || sscanf(argv[2], "%ux%u",
					  &vpu.vpu_chn_size.u32Width,
					  &vpu.vpu_chn_size.u32Height) != 2)
		return 1;
	h265 = !strcmp(argv[3], "h265");
	model = !strcmp(argv[4], "smart");
	smart = model || !strcmp(argv[4], "alone");
	qp = atoi(argv[5]);
	out = fopen(argv[6], "wb");
	isp = mmap(NULL, FH_ISP_REGS_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED,
		   fd, FH_ISP_REGS);
	CHECK(isp == MAP_FAILED || !out);

	CHECK(FH_SYS_Init());
	CHECK(FH_VPSS_SetViAttr(&vi));
	CHECK(FH_VPSS_SetChnAttr(0, &vpu));
	CHECK(FH_VPSS_OpenChn(0));
	if (model) {
		CHECK(!FH_BGM_Enable());
		CHECK(!FH_BGM_SetConfig(&blocks));
		CHECK(FH_BGM_InitMem(blocks.u32Width, blocks.u32Height));
		CHECK(!FH_BGM_SetConfig(&none));
		CHECK(FH_BGM_SetConfig(&blocks));
		CHECK(FH_BGM_Enable());
		CHECK(FH_SYS_BindVpu2Bgm());
	}
	CHECK(!ioctl(fd, FH_BGM_STATE, &state));

	cfg.chn_attr.enc_type = smart ? (h265 ? FH_SMART_H265 : FH_SMART_H264) :
				(h265 ? FH_NORMAL_H265 : FH_NORMAL_H264);
	cfg.chn_attr.s264_attr.profile = h265 ? (int)H265_PROFILE_MAIN :
						(int)H264_PROFILE_MAIN;
	cfg.chn_attr.s264_attr.i_frame_intterval = INTERVAL;
	cfg.chn_attr.s264_attr.size = vpu.vpu_chn_size;
	cfg.rc_attr.rc_type = h265 ? FH_RC_H265_FIXQP : FH_RC_H264_FIXQP;
	cfg.rc_attr.h264_fixqp.iqp = qp;
	cfg.rc_attr.h264_fixqp.pqp = qp;
	cfg.rc_attr.h264_fixqp.FrameRate.frame_count = 25;
	cfg.rc_attr.h264_fixqp.FrameRate.frame_time = 1;
	CHECK(FH_VENC_CreateChn(0, &cap));
	CHECK(FH_VENC_SetChnAttr(0, &cfg));
	CHECK(FH_VENC_StartRecvPic(0));
	CHECK(FH_SYS_BindVpu2Enc(0, 0));
	CHECK(ioctl(fd, FH_CSI_CLOCK, &rate));
	sensor_start();
	isp[0x28 / 4] |= 2 << 3;
	isp[0x13c / 4] = isp[0x140 / 4] = 0x00420042;
	isp[0x570 / 4] = 0x02000380;
	isp[0x574 / 4] = 0x03800200;
	CHECK(ioctl(fd, FH_CSI_START, &csi));
	CHECK(ioctl(fd, FH_ISP_START));

	end = now() + atoi(argv[1]);
	while (now() < end) {
		FH_VENC_STREAM s;

		CHECK(FH_VENC_GetStream_Block(FH_STREAM_ALL, &s));
		fwrite(s.h264_stream.start, 1, s.h264_stream.length, out);
		pics++;
		bytes += s.h264_stream.length;
		idr += s.h264_stream.frame_type == FH_FRAME_I;
		CHECK(FH_VENC_ReleaseStream(0));
	}
	CHECK(fclose(out));
	ioctl(fd, FH_BGM_STATE, &state);
	printf("%s %s: %u pictures, %u IDR, %u bytes a picture; model %u pictures, %u off, %u changed, %u backgrounds\n",
	       argv[3], argv[4], pics, idr, bytes / pics, state.pictures,
	       state.foreground, state.changed, state.background);
	/* One for each background, and one from before the first of them */
	if (state.pictures)
		CHECK(idr > state.background + 1 ||
		      state.pictures < pics / 2);
	else
		CHECK(idr != (pics + INTERVAL - 1) / INTERVAL);
	CHECK(FH_BGM_Disable());
	CHECK(FH_SYS_Exit());
	CHECK(ioctl(fd, FH_ISP_STOP));
	CHECK(ioctl(fd, FH_CSI_STOP));
	printf("PASSED\n");

	return 0;
}
