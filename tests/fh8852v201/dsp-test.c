// SPDX-License-Identifier: GPL-2.0-only
/*
 * GC2053 to streams through libdsp:
 * dsp-test SECONDS WIDTHxHEIGHT:base|main|high|h265|mjpeg:KBITS:OUTPUT...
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

#include "dsp/fh_system_mpi.h"
#include "dsp/fh_venc_mpi.h"
#include "dsp/fh_vpu_mpi.h"
#include "fh_media_uapi.h"
#include "../../libraries/sensor/fh8626v100/gc2053-regs.h"

#define SNAP	7

#define CHECK(call) do {						\
	int ret_ = (call);						\
	if (ret_) {							\
		printf("FAIL %s: %d\n", #call, ret_);			\
		exit(1);						\
	}								\
} while (0)

static void sensor_start(void)
{
	int fd = open("/dev/i2c-0", O_RDWR);
	unsigned int i;

	CHECK(fd < 0 || ioctl(fd, I2C_SLAVE_FORCE, 0x37));
	for (i = 0; i < sizeof(gc2053_regs) / 2; i++)
		CHECK(write(fd, gc2053_regs[i], 2) != 2);
	close(fd);
}

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void set_channel(int i, const char *mode, FH_SIZE size, int kbits)
{
	FH_VENC_CHN_CAP cap = { 0x3f, size };
	FH_VENC_CHN_CONFIG cfg = { 0 }, bad;
	FH_H26X_VBR_ATTR *vbr = &cfg.rc_attr.h264_vbr;
	FH_MJPEG_CBR_ATTR *cbr = &cfg.rc_attr.mjpeg_cbr;
	bool h265 = !strcmp(mode, "h265");

	CHECK(FH_VENC_CreateChn(i, &cap));
	CHECK(!FH_VENC_CreateChn(i, &cap));
	CHECK(!FH_VENC_StartRecvPic(i));
	if (!strcmp(mode, "mjpeg")) {
		cfg.chn_attr.enc_type = FH_MJPEG;
		cfg.chn_attr.mjpeg_attr.pic_size = size;
		cfg.rc_attr.rc_type = FH_RC_MJPEG_CBR;
		cbr->initqp = 40;
		cbr->bitrate = kbits * 1000;
		cbr->FrameRate.frame_count = 25;
		cbr->FrameRate.frame_time = 1;
		CHECK(FH_VENC_SetChnAttr(i, &cfg));
		return;
	}

	cfg.chn_attr.enc_type = h265 ? FH_NORMAL_H265 : FH_NORMAL_H264;
	cfg.chn_attr.h264_attr.profile =
		h265 ? (int)H265_PROFILE_MAIN :
		!strcmp(mode, "high") ? H264_PROFILE_HIGH :
		!strcmp(mode, "base") ? H264_PROFILE_BASELINE :
					H264_PROFILE_MAIN;
	cfg.chn_attr.h264_attr.i_frame_intterval = 25;
	cfg.chn_attr.h264_attr.size = size;
	cfg.rc_attr.rc_type = h265 ? FH_RC_H265_VBR : FH_RC_H264_VBR;
	vbr->init_qp = 35;
	vbr->bitrate = kbits * 1000;
	vbr->IminQP = vbr->PminQP = 12;
	vbr->ImaxQP = vbr->PmaxQP = 48;
	vbr->FrameRate.frame_count = 25;
	vbr->FrameRate.frame_time = 1;
	bad = cfg;
	bad.rc_attr.rc_type = h265 ? FH_RC_H264_VBR : FH_RC_H265_VBR;
	CHECK(!FH_VENC_SetChnAttr(i, &bad));
	CHECK(FH_VENC_SetChnAttr(i, &cfg));
}

/* Two pictures of a channel at once, and a JPEG of the locked one */
static void snapshot(void)
{
	FH_VENC_CHN_CONFIG cfg = { 0 };
	FH_VENC_CHN_CAP cap = { FH_JPEG, { 1920, 1080 } };
	FH_VPU_STREAM_ADV adv;
	FH_ENC_FRAME frame;
	FH_VENC_STREAM s;
	FH_VPU_STREAM pic;
	FH_UINT32 handle, other;

	CHECK(FH_VPSS_LockChnFrameAdv(0, &adv, 1000, &handle));
	CHECK(!FH_VPSS_LockChnFrameAdv(0, &adv, 100, &other));
	CHECK(FH_VPSS_GetChnFrame(0, &pic));
	CHECK(pic.yluma.base == adv.frm_scan.luma.data.base);
	CHECK(pic.time_stamp <= adv.time_stamp);
	CHECK(pic.stride != adv.frm_scan.luma.stride);

	cfg.chn_attr.enc_type = FH_JPEG;
	cfg.chn_attr.jpeg_attr.qp = 20;
	CHECK(FH_VENC_CreateChn(SNAP, &cap));
	CHECK(FH_VENC_SetChnAttr(SNAP, &cfg));
	frame.size = adv.size;
	frame.lumma_addr = (FH_ADDR)(uintptr_t)adv.frm_scan.luma.data.base;
	frame.chroma_addr = (FH_ADDR)(uintptr_t)adv.frm_scan.chroma.data.base;
	frame.time_stamp = adv.time_stamp;
	CHECK(FH_VENC_Submit_ENC_Ex(SNAP, &frame, VPU_VOMODE_SCAN));
	CHECK(FH_VENC_GetStream_Block(FH_STREAM_JPEG, &s));
	CHECK(s.chan != SNAP || s.stmtype != FH_STREAM_JPEG);
	CHECK(s.jpeg_stream.time_stamp != adv.time_stamp);
	CHECK(s.jpeg_stream.start[0] != 0xff || s.jpeg_stream.start[1] != 0xd8);
	printf("frame %ux%u stride %u, snapshot %u bytes\n",
	       pic.size.u32Width, pic.size.u32Height, pic.stride,
	       s.jpeg_stream.length);
	CHECK(FH_VENC_ReleaseStream(SNAP));
	CHECK(!FH_VPSS_UnlockChnFrameAdv(0, handle + 4096));
	CHECK(FH_VPSS_UnlockChnFrameAdv(0, handle));
	CHECK(!FH_VPSS_UnlockChnFrameAdv(0, handle));
}

int main(int argc, char **argv)
{
	struct { FILE *out; int kbits; unsigned pics, idr, bytes; } chn[2] = { 0 };
	FH_VPU_SIZE vi = { { 1920, 1080 } };
	struct fh_csi_config csi = { 2, 0xa };
	unsigned int rate = 24000000;
	volatile unsigned int *isp;
	double end, half;
	int fd = open("/dev/fh_media", O_RDWR), i, n = argc - 2;

	if (n < 1 || n > 2 || fd < 0)
		return 1;
	isp = mmap(NULL, FH_ISP_REGS_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED,
		   fd, FH_ISP_REGS);
	CHECK(isp == MAP_FAILED);

	CHECK(FH_SYS_Init());
	CHECK(FH_VPSS_SetViAttr(&vi));
	CHECK(FH_VPSS_Enable(VPU_MODE_ISP));
	for (i = 0; i < n; i++) {
		FH_VPU_CHN_CONFIG vpu;
		char mode[8];
		int at = 0;

		if (sscanf(argv[i + 2], "%ux%u:%7[^:]:%d:%n",
			   &vpu.vpu_chn_size.u32Width,
			   &vpu.vpu_chn_size.u32Height, mode, &chn[i].kbits,
			   &at) < 4)
			return 1;
		chn[i].out = fopen(argv[i + 2] + at, "wb");
		CHECK(!chn[i].out);
		CHECK(FH_VPSS_SetChnAttr(i, &vpu));
		CHECK(FH_VPSS_SetVOMode(i, VPU_VOMODE_SCAN));
		CHECK(FH_VPSS_OpenChn(i));
		set_channel(i, mode, vpu.vpu_chn_size, chn[i].kbits);
		CHECK(FH_VENC_StartRecvPic(i));
		CHECK(FH_SYS_BindVpu2Enc(i, i));
	}
	CHECK(ioctl(fd, FH_CSI_CLOCK, &rate));
	sensor_start();
	isp[0x28 / 4] |= 2 << 3;
	isp[0x13c / 4] = isp[0x140 / 4] = 0x00420042;
	isp[0x570 / 4] = 0x02000380;
	isp[0x574 / 4] = 0x03800200;
	CHECK(ioctl(fd, FH_CSI_START, &csi));
	CHECK(ioctl(fd, FH_ISP_START));

	end = now() + atoi(argv[1]);
	half = now() + atoi(argv[1]) / 2.0;
	while (now() < end) {
		FH_VENC_STREAM s;
		unsigned int j, len;

		CHECK(FH_VENC_GetStream_Block(FH_STREAM_ALL & ~FH_STREAM_JPEG,
					      &s));
		CHECK(s.chan >= (unsigned int)n);
		if (s.stmtype == FH_STREAM_MJPEG) {
			len = s.mjpeg_stream.length;
			fwrite(s.mjpeg_stream.start, 1, len, chn[s.chan].out);
		} else {
			FH_H26X_STREAM *h = &s.h264_stream;

			for (j = len = 0; j < h->nalu_cnt; j++) {
				CHECK(h->nalu[j].start != h->start + len);
				len += h->nalu[j].length;
			}
			CHECK(len != h->length);
			CHECK((h->frame_type == FH_FRAME_I) !=
			      (h->nalu_cnt > 1));
			fwrite(h->start, 1, len, chn[s.chan].out);
			chn[s.chan].idr += h->frame_type == FH_FRAME_I;
		}
		chn[s.chan].pics++;
		chn[s.chan].bytes += len;
		CHECK(FH_VENC_ReleaseStream(s.chan));
		if (half && now() > half) {
			half = 0;
			CHECK(FH_VENC_RequestIDR(0));
			snapshot();
		}
	}
	for (i = 0; i < n; i++) {
		CHECK(fclose(chn[i].out));
		printf("channel %d: %u pictures, %u IDR, %.0f kbit/s of %d\n",
		       i, chn[i].pics, chn[i].idr,
		       chn[i].bytes * 8 / 1000.0 / atoi(argv[1]), chn[i].kbits);
	}

	CHECK(FH_SYS_Exit());
	CHECK(ioctl(fd, FH_ISP_STOP));
	CHECK(ioctl(fd, FH_CSI_STOP));
	printf("PASSED\n");

	return 0;
}
