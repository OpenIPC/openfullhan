// SPDX-License-Identifier: GPL-2.0-only
/*
 * A sensor library to H.264 through the media libraries:
 * isp-test LIBRARY OUTPUT [late] [before=BLOCKS] [during=BLOCKS]
 *	[switch=BLOCKS] [full] [kill]
 *
 * Exposure and white balance have to settle, take what the caller sets and
 * come back from a pause. With late, the scaler gets its size only after the
 * image processor was started.
 *
 * The others are for the blocks alone, in short: enabled before the start,
 * or while pictures run, or each on, off, on and off again. BLOCKS is of t
 * and p, y and c, the noise filters (temporal, on the pattern, luma and
 * chroma), l, a and d: tone mapping, sharpening and dead pixels; or - for
 * none. With full there is no memory for t and l during. kill ends it as it
 * stands.
 *
 * Copyright (C) 2026 OpenIPC
 */
#define _FILE_OFFSET_BITS 64

#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "dsp/fh_system_mpi.h"
#include "dsp/fh_venc_mpi.h"
#include "dsp/fh_vpu_mpi.h"
#include "isp/isp_api.h"
#include "isp/isp_awb_cb.h"
#include "isp/isp_enum.h"
#include "fh_media_uapi.h"

#define CHECK(call) do {						\
	int ret_ = (call);						\
	if (ret_) {							\
		printf("FAIL %s: %d\n", #call, ret_);			\
		exit(1);						\
	}								\
} while (0)

static FH_SIZE input = { 1920, 1080 };
static volatile int stop;
static unsigned int rounds, failures;
static unsigned int pics;
static FILE *out;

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

static void scaler_open(void)
{
	FH_VPU_SIZE vi = { input };

	CHECK(FH_VPSS_SetViAttr(&vi));
	CHECK(FH_VPSS_Enable(VPU_MODE_ISP));
}

static void encoder_open(void)
{
	FH_VENC_CHN_CAP cap = { FH_NORMAL_H264, { 1280, 720 } };
	FH_VPU_CHN_CONFIG vpu = { { 1280, 720 } };
	FH_VENC_CHN_CONFIG cfg = { 0 };
	FH_H26X_VBR_ATTR *rc = &cfg.rc_attr.h264_vbr;

	CHECK(FH_VPSS_SetChnAttr(0, &vpu));
	CHECK(FH_VPSS_OpenChn(0));
	CHECK(FH_VPSS_SetVOMode(0, VPU_VOMODE_SCAN));
	CHECK(FH_VENC_CreateChn(0, &cap));
	cfg.chn_attr.enc_type = FH_NORMAL_H264;
	cfg.chn_attr.h264_attr.profile = H264_PROFILE_MAIN;
	cfg.chn_attr.h264_attr.i_frame_intterval = 25;
	cfg.chn_attr.h264_attr.size = vpu.vpu_chn_size;
	cfg.rc_attr.rc_type = FH_RC_H264_VBR;
	rc->init_qp = 30;
	rc->bitrate = 2000000;
	rc->IminQP = rc->PminQP = 12;
	rc->ImaxQP = rc->PmaxQP = 48;
	rc->FrameRate.frame_count = 25;
	rc->FrameRate.frame_time = 1;
	CHECK(FH_VENC_SetChnAttr(0, &cfg));
	CHECK(FH_VENC_StartRecvPic(0));
	CHECK(FH_SYS_BindVpu2Enc(0, 0));
}

static void report(const char *name, double at)
{
	ISP_AE_STATUS ae;
	ISP_AWB_STATUS wb;

	CHECK(API_ISP_GetAeStatus(&ae));
	CHECK(API_ISP_GetAwbStatus(&wb));
	printf("%-7s %4.1f line %u gain %u dgain %u luma %u of %u, wb %u %u %u\n",
	       name, at, ae.u16CurrInttLine, ae.u16CurrAgain, ae.u16CurrDgain,
	       ae.u08CurrLuma, ae.u08TarLuma, wb.u16RGain, wb.u16GGain,
	       wb.u16BGain);
}

static void run(const char *name, double seconds)
{
	double start = now(), next = 0;

	while (now() - start < seconds) {
		FH_VENC_STREAM s;
		unsigned int j;

		if (now() - start >= next) {
			report(name, next);
			next += 0.5;
		}
		if (FH_VENC_GetStream_Block(FH_STREAM_H264, &s)) {
			printf("FAIL no stream\n");
			exit(1);
		}
		for (j = 0; j < s.h264_stream.nalu_cnt; j++)
			fwrite(s.h264_stream.nalu[j].start, 1,
			       s.h264_stream.nalu[j].length, out);
		pics++;
		CHECK(FH_VENC_ReleaseStream(s.chan));
	}
	report(name, seconds);
}

static void at_most_700(ISP_AWB_GAIN *gain)
{
	if (gain->u16Rgain > 700)
		gain->u16Rgain = 700;
	mockCb_setWbGain(gain);
}

/* The level the library sets for the sensor: 96 for an SC2336 */
static int usual = 116;

/*
 * The controller goes up to half a stop over it for shadows, one under it for
 * highlights, and rests a quarter off that: 1.30 and 0.65 times here
 */
static void settled(const char *name, int target)
{
	ISP_AE_STATUS ae;
	ISP_AWB_STATUS wb;
	int r, b, ok;

	CHECK(API_ISP_GetAeStatus(&ae));
	CHECK(API_ISP_GetAwbStatus(&wb));
	r = wb.u16RAvg * wb.u16RGain / (wb.u16GAvg + 1);
	b = wb.u16BAvg * wb.u16BGain / (wb.u16GAvg + 1);
	ok = ae.u08TarLuma == target && ae.u08CurrLuma * 100 < target * 130 &&
	     ae.u08CurrLuma * 100 > target * 65 &&
	     abs(r - 512) < 60 && abs(b - 512) < 60;
	printf("%s %s: luma %u of %d, red %d and blue %d of 512\n",
	       ok ? "ok" : "FAIL", name, ae.u08CurrLuma, target, r, b);
	if (!ok)
		exit(1);
}

#define SWITCH(type, name, field) do {					\
	type cfg_;							\
	CHECK(API_ISP_Get##name(&cfg_));				\
	cfg_.field = on;						\
	return API_ISP_Set##name(&cfg_);				\
} while (0)

static int block(char which, int on)
{
	switch (which) {
	case 't':
		SWITCH(ISP_NR3D_CFG, Nr3dCfg, bNR3DEn);
	case 'p':
		SWITCH(ISP_NR2D_CFG, NR2DCfg, bNR2DEn);
	case 'y':
		SWITCH(ISP_YNR_CFG, YnrCfg, bYnrEn);
	case 'c':
		SWITCH(ISP_CNR_CFG, CnrCfg, bCnrEn);
	case 'l':
		SWITCH(ISP_LTM_CFG, LtmCfg, bLtmEn);
	case 'a':
		SWITCH(ISP_APC_CFG, ApcCfg, bApcEn);
	case 'd':
		SWITCH(DYNAMIC_DPC_CFG, DynamicDpc, bDpcEn);
	}
	return 0;
}

/* All off, and what is set without an enable has none on */
static void blocks_off(void)
{
	ISP_NR3D_CFG nr;
	ISP_NR2D_CFG nr2;
	ISP_YNR_CFG ynr;
	ISP_CNR_CFG cnr;
	DYNAMIC_DPC_CFG dpc;
	ISP_LTM_CFG ltm;
	ISP_APC_CFG apc;

	CHECK(!API_ISP_SetNr3dCfg(NULL) || !API_ISP_GetDynamicDpc(NULL));
	CHECK(API_ISP_GetNr3dCfg(&nr) || nr.bNR3DEn || !nr.u08MtStr);
	CHECK(API_ISP_GetNR2DCfg(&nr2) || nr2.bNR2DEn || !nr2.u08Str);
	CHECK(API_ISP_GetYnrCfg(&ynr) || ynr.bYnrEn);
	CHECK(API_ISP_GetCnrCfg(&cnr) || cnr.bCnrEn || !cnr.u08CnrStr);
	CHECK(API_ISP_GetDynamicDpc(&dpc) || dpc.bDpcEn || !dpc.u08wdc);
	CHECK(API_ISP_GetApcCfg(&apc) || apc.bApcEn);
	CHECK(API_ISP_GetLtmCfg(&ltm) || ltm.bLtmEn);
	nr.u08MtStr++;
	dpc.u08wdc++;
	CHECK(API_ISP_SetNr3dCfg(&nr) || API_ISP_SetNR2DCfg(&nr2) ||
	      API_ISP_SetYnrCfg(&ynr) || API_ISP_SetCnrCfg(&cnr) ||
	      API_ISP_SetDynamicDpc(&dpc) || API_ISP_SetApcCfg(&apc) ||
	      API_ISP_SetLtmCfg(&ltm));
	CHECK(API_ISP_GetNr3dCfg(&nr) || nr.bNR3DEn || nr.u08MtStr != 17);
}

/* What others can still have of the driver's memory */
static int memory_full(void)
{
	int fd = open("/dev/fh_media", O_RDWR);
	struct fh_media_buf buf;

	CHECK(fd < 0);
	for (buf.size = 1 << 24; buf.size >= 4096; buf.size /= 2) {
		unsigned int size = buf.size;

		while (!ioctl(fd, FH_MEDIA_ALLOC, &buf))
			buf.size = size;
		buf.size = size;
	}
	return fd;
}

static const char *word(int argc, char **argv, const char *name)
{
	size_t len = strlen(name);
	int i;

	for (i = 3; i < argc; i++)
		if (!strncmp(argv[i], name, len))
			return argv[i] + len;
	return NULL;
}

static void block_runs(int argc, char **argv)
{
	const char *c, *during = word(argc, argv, "during=");
	int fd = -1, full = !!word(argc, argv, "full");

	run("start", 2);
	if (full)
		fd = memory_full();
	for (c = during ? during : ""; *c; c++) {
		int ret = block(*c, 1);

		if (full && (*c == 't' || *c == 'l')) {
			CHECK(!ret);
			/* It is as it was */
			CHECK(block(*c, 0));
		} else {
			CHECK(ret);
		}
	}
	if (full) {
		/* One a start had no memory for is not in the way of others */
		CHECK(API_ISP_Pause());
		CHECK(block('t', 1));
		CHECK(API_ISP_Resume());
		run("without", 1);
		CHECK(block('a', 0) || block('a', 1));
		CHECK(!block('t', 1));
		close(fd);
		CHECK(block('t', 1));
	}
	run("during", 2);
	for (c = word(argc, argv, "switch=") ?: ""; *c; c++) {
		int on;

		for (on = 1; on < 5; on++) {
			CHECK(block(*c, on % 2));
			run(on % 2 ? "on" : "off", 1);
		}
	}
	settled("end", usual);
	if (word(argc, argv, "kill")) {
		puts("PASSED so far");
		raise(SIGKILL);
	}
}

int main(int argc, char **argv)
{
	const char *c, *before = word(argc, argv, "before=");
	ISP_AWB_GAIN held;
	struct isp_sensor_if *(*create)(void);
	FH_UINT32 *bayer, addr, size;
	struct isp_sensor_if *sensor;
	ISP_BRIGHTNESS_CFG brt;
	ISP_CONTRAST_CFG ctr;
	AE_DEFAULT_CFG ae, ae_was;
	AWB_DEFAULT_CFG awb, awb_was;
	ISP_AE_STATUS st;
	ISP_AWB_GAIN gain;
	ISP_SAT_CFG sat, sat_was;
	pthread_t thread;
	int late = !!word(argc, argv, "late");
	void *lib;

	if (argc < 3)
		return 1;
	setvbuf(stdout, NULL, _IONBF, 0);
	out = fopen(argv[2], "wb");
	lib = dlopen(argv[1], RTLD_NOW);
	create = lib ? dlsym(lib, "Sensor_Create") : NULL;
	sensor = create ? create() : NULL;
	if (!sensor || !out) {
		printf("FAIL no sensor %s\n", lib ? "" : dlerror());
		return 1;
	}
	printf("%s\n", sensor->name);
	if (!strncmp(sensor->name, "sc2336", 6))
		usual = 96;
	if (strstr("gc1054_mipi sc1345_mipi", sensor->name))
		input = (FH_SIZE){ 1280, 720 };

	CHECK(FH_SYS_Init());
	if (!late)
		scaler_open();
	CHECK(API_ISP_MemInit(input.u32Width, input.u32Height));
	CHECK(API_ISP_GetBinAddr(&addr, &size));
	CHECK(API_ISP_SensorRegCb(0, sensor));
	CHECK(API_ISP_SensorInit());
	CHECK(API_ISP_SetSensorFmt(input.u32Height == 720 ? FORMAT_720P25 :
							    FORMAT_1080P25));
	for (c = before ? before : ""; *c; c++)
		CHECK(block(*c, 1));
	CHECK(API_ISP_Init());
	CHECK(API_ISP_LoadIspParam((char *)(uintptr_t)addr));
	CHECK(pthread_create(&thread, NULL, isp_thread, NULL));
	CHECK(API_ISP_SensorKick());
	if (late) {
		usleep(300000);
		scaler_open();
	}
	encoder_open();

	if (argc > 3 + late) {
		block_runs(argc, argv);
		goto end;
	}

	run("start", 4);
	settled("start", usual);

	CHECK(API_ISP_GetAeDefaultCfg(&ae_was));
	ae = ae_was;
	ae.stAeLumaCfg.u08LumaRef = 80;
	ae.stAeRangeCfg.u32InttMax = 10000;
	CHECK(API_ISP_SetAeDefaultCfg(&ae));
	run("darker", 2.5);
	settled("darker", 80);
	CHECK(API_ISP_GetAeStatus(&st));
	if (st.u32CurrIntt > 10040) {
		printf("FAIL %u us of 10000\n", st.u32CurrIntt);
		return 1;
	}
	CHECK(API_ISP_SetAeDefaultCfg(&ae_was));

	CHECK(API_ISP_GetAwbDefaultCfg(&awb_was));
	awb = awb_was;
	awb.stAwbEnableCfg.bMwbEn = FH_TRUE;
	awb.stAwbManualCfg.stAwbGain = (ISP_AWB_GAIN){ 700, 512, 900 };
	CHECK(API_ISP_SetAwbDefaultCfg(&awb));
	CHECK(API_ISP_GetSaturation(&sat_was));
	sat = sat_was;
	sat.bGainMappingEn = FH_FALSE;
	sat.u08Sat = 0;
	CHECK(API_ISP_SetSaturation(&sat));
	CHECK(API_ISP_GetContrastCfg(&ctr));
	CHECK(API_ISP_SetContrastCfg(&ctr));
	CHECK(API_ISP_GetBrightnessCfg(&brt));
	brt.s08Brt = -8;
	CHECK(API_ISP_SetBrightnessCfg(&brt));
	run("manual", 1.5);
	CHECK(API_ISP_GetAwbGain(&gain));
	if (gain.u16Rgain != 700 || gain.u16Ggain != 512 ||
	    gain.u16Bgain != 900) {
		printf("FAIL gains %u %u %u\n", gain.u16Rgain, gain.u16Ggain,
		       gain.u16Bgain);
		return 1;
	}
	CHECK(API_ISP_SetAwbDefaultCfg(&awb_was));
	run("grey", 0.5);
	CHECK(API_ISP_GetAwbGain(&gain));
	if (gain.u16Rgain != 512 || gain.u16Ggain != 512 ||
	    gain.u16Bgain != 512) {
		printf("FAIL gains %u %u %u without colour\n", gain.u16Rgain,
		       gain.u16Ggain, gain.u16Bgain);
		return 1;
	}
	CHECK(API_ISP_SetSaturation(&sat_was));

	bayer = sensor->get_sensor_mirror_flip_bayer_format();
	CHECK(API_ISP_SetMirrorAndflipEx(1, 0, bayer[2]));
	CHECK(API_ISP_Pause());
	usleep(300000);
	CHECK(API_ISP_Resume());
	run("resumed", 3);
	settled("resumed", usual);

	CHECK(awb_registerCallback(&(struct awb_callback) {
		mockCb_setWbCfg, at_most_700, mockCb_getWbGain }));
	run("held", 1);
	mockCb_getWbGain(&held);
	CHECK(held.u16Rgain != 700 || held.u16Ggain != 512 ||
	      held.u16Bgain < 600);
	CHECK(awb_registerCallback(&(struct awb_callback) {
		mockCb_setWbCfg, mockCb_setWbGain, mockCb_getWbGain }));
	blocks_off();
	run("let go", 1);
	settled("let go", usual);
	CHECK(API_ISP_DetectPicSize());

end:
	stop = 1;
	pthread_join(thread, NULL);
	fclose(out);
	printf("%u pictures, %u rounds, %u failures\n", pics, rounds, failures);
	CHECK(API_ISP_Exit());
	CHECK(FH_SYS_Exit());
	puts("PASSED");

	return 0;
}
