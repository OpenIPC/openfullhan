// SPDX-License-Identifier: GPL-2.0-only
/*
 * A sensor library to H.264 through the media libraries, in the order of
 * the SDK's demo: isp-test LIBRARY SECONDS WIDTHxHEIGHT:KBITS:OUTPUT [NAME]
 *
 * With a name, also NAME.mjpg of 640x360 at 3 Mbit/s and still pictures of
 * the first channel: NAME-QP-ROTATION.jpg
 *
 * Copyright (C) 2026 OpenIPC
 */
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "dsp/fh_system_mpi.h"
#include "dsp/fh_venc_mpi.h"
#include "dsp/fh_vpu_mpi.h"
#include "dsp_ext/FHAdv_Isp_mpi.h"
#include "isp/isp_api.h"
#include "isp/isp_enum.h"

#define CHECK(call) do {						\
	int ret_ = (call);						\
	if (ret_) {							\
		printf("%s: %d\n", #call, ret_);			\
		exit(1);						\
	}								\
} while (0)

static volatile int stop;
static int full_hd;		/* a GC2053, not a GC1054 */
static unsigned int rounds, failures;

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void *isp_thread(void *arg)
{
	while (!stop) {
		if (API_ISP_Run())
			failures++;
		rounds++;
	}
	return arg;
}

static void sensor_open(const char *path)
{
	FHADV_ISP_SENSOR_INFO_t info = { 0 }, found;
	FHADV_ISP_SENSOR_PROBE_INFO_t probe = { &info, 1 };
	void *lib = dlopen(path, RTLD_NOW);

	if (!lib) {
		puts(dlerror());
		exit(1);
	}
	info.funcs.sensor_create = dlsym(lib, "Sensor_Create");
	info.funcs.get_bayer_format = dlsym(lib, "GetMirrorFlipBayerFormat");
	CHECK(FHAdv_Isp_SensorInit(&probe, &found));
	CHECK(API_ISP_SensorRegCb(0, found.sensor_handle));
}

static void encoder_open(int w, int h, int kbits)
{
	FH_VPU_SIZE vi = { { full_hd ? 1920 : 1280, full_hd ? 1080 : 720 } };
	FH_VENC_CHN_CAP cap = { FH_NORMAL_H264, { w, h }, 0 };
	FH_VPU_CHN_CONFIG vpu = { { w, h } };
	FH_VENC_CHN_CONFIG cfg = { 0 };
	FH_H264_VBR_ATTR *rc = &cfg.rc_attr.h264_vbr;

	CHECK(FH_SYS_Init());
	CHECK(FH_VPSS_SetViAttr(&vi));
	CHECK(FH_VPSS_Enable(VPU_MODE_ISP));
	CHECK(FH_VPSS_SetChnAttr(0, &vpu));
	CHECK(FH_VPSS_OpenChn(0));
	CHECK(FH_VPSS_SetVOMode(0, VPU_VOMODE_SCAN));
	CHECK(FH_VENC_CreateChn(0, &cap));
	cfg.chn_attr.enc_type = FH_NORMAL_H264;
	cfg.chn_attr.h264_attr.profile = H264_PROFILE_MAIN;
	cfg.chn_attr.h264_attr.i_frame_intterval = 25;
	cfg.chn_attr.h264_attr.size = vpu.vpu_chn_size;
	cfg.rc_attr.rc_type = FH_RC_H264_VBR;
	rc->init_qp = 35;
	rc->bitrate = kbits * 1000;
	rc->IminQP = rc->PminQP = 12;
	rc->ImaxQP = rc->PmaxQP = 48;
	rc->FrameRate.frame_count = 25;
	rc->FrameRate.frame_time = 1;
	CHECK(FH_VENC_SetChnAttr(0, &cfg));
	CHECK(FH_VENC_StartRecvPic(0));
	CHECK(FH_SYS_BindVpu2Enc(0, 0));
}

static void mjpeg_open(void)
{
	FH_VENC_CHN_CAP cap = { FH_MJPEG, { 640, 360 }, 0 };
	FH_VPU_CHN_CONFIG vpu = { { 640, 360 } };
	FH_VENC_CHN_CONFIG cfg = { 0 };
	FH_MJPEG_VBR_ATTR *rc = &cfg.rc_attr.mjpeg_vbr;

	CHECK(FH_VPSS_SetChnAttr(1, &vpu));
	CHECK(FH_VPSS_OpenChn(1));
	CHECK(FH_VENC_CreateChn(1, &cap));
	cfg.chn_attr.enc_type = FH_MJPEG;
	cfg.chn_attr.mjpeg_attr.pic_size = vpu.vpu_chn_size;
	cfg.rc_attr.rc_type = FH_RC_MJPEG_VBR;
	rc->initqp = 50;
	rc->maxqp = 98;
	rc->bitrate = 3000000;
	rc->FrameRate.frame_count = 25;
	rc->FrameRate.frame_time = 1;
	CHECK(FH_VENC_SetChnAttr(1, &cfg));
	CHECK(FH_VENC_StartRecvPic(1));
	CHECK(FH_SYS_BindVpu2Enc(1, 1));
}

static void still(const char *name, int w, int h, int qp, int rotate)
{
	FH_VENC_CHN_CAP cap = { FH_JPEG, { w, h }, 0 };
	FH_VENC_CHN_CONFIG cfg = { 0 };
	FH_VPU_STREAM pic;
	FH_ENC_FRAME frame;
	FH_VENC_STREAM s;
	static int created;
	char path[64];
	FILE *out;

	if (!created++)
		CHECK(FH_VENC_CreateChn(7, &cap));
	cfg.chn_attr.enc_type = FH_JPEG;
	cfg.chn_attr.jpeg_attr.qp = qp;
	cfg.chn_attr.jpeg_attr.rotate = rotate;
	CHECK(FH_VENC_SetChnAttr(7, &cfg));
	CHECK(FH_VPSS_GetChnFrame(0, &pic));
	frame.lumma_addr = (FH_ADDR)(uintptr_t)pic.yluma.base;
	frame.chroma_addr = (FH_ADDR)(uintptr_t)pic.chroma.base;
	frame.time_stamp = pic.time_stamp;
	frame.size = pic.size;
	CHECK(FH_VENC_Submit_ENC_Ex(7, &frame, VPU_VOMODE_SCAN));
	CHECK(FH_VENC_GetStream_Block(FH_STREAM_JPEG, &s));
	CHECK(s.jpeg_stream.chan != 7);
	snprintf(path, sizeof(path), "%s-%d-%d.jpg", name, qp, rotate);
	out = fopen(path, "wb");
	fwrite(s.jpeg_stream.start, 1, s.jpeg_stream.length, out);
	fclose(out);
	CHECK(FH_VENC_ReleaseStream(7));
}

static void report(double at)
{
	ISP_AE_INFO ae;
	ISP_AE_STAT stat;
	unsigned long long sum = 0;
	unsigned int i;

	CHECK(API_ISP_GetAeInfo(&ae));
	if (API_ISP_GetAeStat(&stat)) {
		printf("%5.1f no statistics\n", at);
		return;
	}
	for (i = 0; i < 9; i++)
		sum += stat.stAeStat1.u32SumLuma[i] /
		       stat.stAeStat1.u32Cnt[i];
	printf("%5.1f lines %u gain %u isp %u luma %llu of 4095\n", at,
	       ae.u32Intt, ae.u32SensorGain, ae.u32IspGain, sum / 9);
}

int main(int argc, char **argv)
{
	unsigned int addr, size, pics = 0, idr = 0;
	int w, h, kbits, at = 0, restarted = 0, stills = 0;
	unsigned int jpegs = 0, jpeg_bytes = 0;
	FILE *mjpg = NULL;
	double start, next = 0, seconds;
	pthread_t thread;
	FILE *out;

	if (argc < 4 || argc > 5 ||
	    sscanf(argv[3], "%dx%d:%d:%n", &w, &h, &kbits, &at) != 3)
		return 1;
	seconds = atof(argv[2]);
	out = fopen(argv[3] + at, "wb");
	setvbuf(stdout, NULL, _IONBF, 0);

	full_hd = !!strstr(argv[1], "gc2053");
	encoder_open(w, h, kbits);
	if (argc == 5) {
		char path[64];

		snprintf(path, sizeof(path), "%s.mjpg", argv[4]);
		mjpg = fopen(path, "wb");
		mjpeg_open();
	}
	CHECK(API_ISP_MemInit(full_hd ? 1920 : 1280, full_hd ? 1080 : 720));
	CHECK(API_ISP_GetBinAddr(&addr, &size));
	sensor_open(argv[1]);
	CHECK(API_ISP_SensorInit());
	CHECK(API_ISP_SetSensorFmt(full_hd ? FORMAT_1080P25 : FORMAT_720P25));
	CHECK(API_ISP_Init());
	CHECK(API_ISP_LoadIspParam((char *)&addr));
	CHECK(pthread_create(&thread, NULL, isp_thread, NULL));
	CHECK(API_ISP_SensorKick());

	start = now();
	while (now() - start < seconds) {
		FH_VENC_STREAM s;
		unsigned int j;

		if (now() - start >= next) {
			report(next);
			next += next < 3 ? 0.5 : 2;
		}
		if (!restarted && now() - start > seconds * 2 / 3) {
			CHECK(API_ISP_Pause());
			CHECK(API_ISP_Resume());
			puts("resumed");
			CHECK(FHAdv_Isp_SetMirrorAndflip(1, 0));
			restarted = 1;
		}
		if (mjpg && stills < (h % 16 ? 3 : 6) &&
		    now() - start > 2 + stills / 4.0) {
			static const int qp[] = { 0, 50, 98, 50, 50, 50 };

			still(argv[4], w, h, qp[stills],
			      stills < 3 ? 0 : stills - 2);
			stills++;
		}
		if (FH_VENC_GetStream_Block(FH_STREAM_H264 | FH_STREAM_MJPEG,
					    &s)) {
			puts("no stream");
			continue;
		}
		if (s.stmtype == FH_STREAM_MJPEG) {
			fwrite(s.mjpeg_stream.start, 1, s.mjpeg_stream.length,
			       mjpg);
			jpegs++;
			if (now() - start > 2)
				jpeg_bytes += s.mjpeg_stream.length;
			CHECK(FH_VENC_ReleaseStream(s.mjpeg_stream.chan));
			continue;
		}
		for (j = 0; j < s.h264_stream.nalu_cnt; j++)
			fwrite(s.h264_stream.nalu[j].start, 1,
			       s.h264_stream.nalu[j].length, out);
		pics++;
		idr += s.h264_stream.frame_type == FH_FRAME_I;
		CHECK(FH_VENC_ReleaseStream(s.h264_stream.chan));
	}
	stop = 1;
	pthread_join(thread, NULL);
	fclose(out);
	printf("%u pictures, %u IDR, %u rounds, %u failures\n", pics, idr,
	       rounds, failures);
	if (mjpg) {
		fclose(mjpg);
		printf("%u JPEG, %.0f kbit/s of 3000\n", jpegs,
		       jpeg_bytes * 8 / 1000.0 / (seconds - 2));
	}
	CHECK(API_ISP_Exit());
	CHECK(FH_SYS_Exit());

	return 0;
}
