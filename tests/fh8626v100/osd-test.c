// SPDX-License-Identifier: GPL-2.0-only
/*
 * Overlay, motion areas and background model on two H.264 streams, in the
 * order majestic calls them: osd-test LIBRARY SECONDS OUTPUT
 *
 * Writes OUTPUT-0.264 (1280x720) and OUTPUT-1.264 (640x368). The first half
 * has a bitmap at 16,16 from the first picture on that changes all the time,
 * with a bar in it that grows; the second half, after a second without, one
 * over the right edge, which stays while the image processor is restarted.
 *
 * Copyright (C) 2026 OpenIPC
 */
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "dsp/fh_bgm_mpi.h"
#include "dsp/fh_system_mpi.h"
#include "dsp/fh_venc_mpi.h"
#include "dsp/fh_vpu_mpi.h"
#include "dsp_ext/FHAdv_Isp_mpi.h"
#include "dsp_ext/FHAdv_MD_mpi.h"
#include "dsp_ext/FHAdv_OSD_mpi.h"
#include "isp/isp_api.h"
#include "isp/isp_enum.h"
#include "fh_media_uapi.h"

#define CHECK(call) do {						\
	int ret_ = (call);						\
	if (ret_) {							\
		printf("%s: %d\n", #call, ret_);			\
		exit(1);						\
	}								\
} while (0)

#define WIDTH	320
#define HEIGHT	64

static const FH_SIZE sizes[2] = { { 1280, 720 }, { 640, 368 } };
static uint16_t canvas[HEIGHT][WIDTH];
static volatile int stop;

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void *isp_thread(void *arg)
{
	while (!stop)
		API_ISP_Run();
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

static void stream_open(int c)
{
	FH_VENC_CHN_CAP cap = { FH_NORMAL_H264, sizes[c], 0 };
	FH_VPU_CHN_CONFIG vpu = { sizes[c] };
	FH_VENC_CHN_CONFIG cfg = { 0 };
	FH_H264_VBR_ATTR *rc = &cfg.rc_attr.h264_vbr;

	CHECK(FH_VPSS_SetChnAttr(c, &vpu));
	CHECK(FH_VPSS_OpenChn(c));
	CHECK(FH_VENC_CreateChn(c, &cap));
	cfg.chn_attr.enc_type = FH_NORMAL_H264;
	cfg.chn_attr.h264_attr.profile = H264_PROFILE_MAIN;
	cfg.chn_attr.h264_attr.i_frame_intterval = 25;
	cfg.chn_attr.h264_attr.size = sizes[c];
	cfg.rc_attr.rc_type = FH_RC_H264_VBR;
	rc->init_qp = 28;
	rc->bitrate = 4000000;
	rc->IminQP = rc->PminQP = 12;
	rc->ImaxQP = rc->PmaxQP = 40;
	rc->FrameRate.frame_count = 25;
	rc->FrameRate.frame_time = 1;
	CHECK(FH_VENC_SetChnAttr(c, &cfg));
	CHECK(FH_VENC_StartRecvPic(c));
	CHECK(FH_SYS_BindVpu2Enc(c, c));
}

/* Nothing, red, green, blue, grey and, on black, a bar */
static void draw(unsigned int bar)
{
	static const uint16_t colour[] = {
		0x0000, 0xfc00, 0x83e0, 0x801f, 0xc210,
	};
	int x, y;

	for (y = 0; y < HEIGHT; y++)
		for (x = 0; x < WIDTH; x++)
			canvas[y][x] = x < 160 ? colour[x / 32] :
				       x - 160u < bar ? 0xffff : 0x8000;
}

static void logo(int enable, int x, int y)
{
	FHT_OSD_Logo_t cfg = {
		enable, 255, { x, y, WIDTH, HEIGHT }, (FH_UINT8 *)canvas,
	};

	CHECK(FHAdv_Osd_SetLogo(&cfg));
}

/* 8x4 areas over the whole picture */
static void motion_open(void)
{
	FHT_MDConfig_t cfg = { 1, 100, 190 };
	int i;

	for (i = 0; i < MD_AREA_MAX_NUM; i++) {
		cfg.md_area[i].fTopLeftX = i % 8 * 160;
		cfg.md_area[i].fTopLeftY = i / 8 * 180;
		cfg.md_area[i].fWidth = 160;
		cfg.md_area[i].fHeigh = 180;
	}
	CHECK(FHAdv_MD_Init());
	CHECK(FHAdv_MD_Set_Check_Mode(FH_MD_TIME_CHEAK));
	CHECK(FHAdv_MD_SetConfig(&cfg));
}

static int background_open(void)
{
	FH_SIZE size = { 160, 90 };
	int ret;

	CHECK(FH_BGM_InitMem(160, 90));
	CHECK(FH_BGM_SetConfig(&size));
	ret = FH_BGM_Enable();
	printf("background model: %d\n", ret);
	if (!ret)
		CHECK(FH_SYS_BindVpu2Bgm());

	return !ret;
}

static void background_report(int fd)
{
	static uint8_t map[160 * 96];
	struct fh_bgm_result res = {
		.size = sizeof(map), .data = (uintptr_t)map,
	};
	unsigned int i, x0 = 160, x1 = 0, y0 = 96, y1 = 0;

	if (ioctl(fd, FH_BGM_RESULT, &res)) {
		perror("FH_BGM_RESULT");
		return;
	}
	for (i = 0; i < res.width * res.height; i++) {
		if (!map[i])
			continue;
		x0 = i % res.width < x0 ? i % res.width : x0;
		x1 = i % res.width > x1 ? i % res.width : x1;
		y0 = i / res.width < y0 ? i / res.width : y0;
		y1 = i / res.width > y1 ? i / res.width : y1;
	}
	printf("background: %ux%u, %u pictures, %u foreground in %u,%u-%u,%u, %u changed\n",
	       res.width, res.height, res.pictures, res.foreground, x0, y0,
	       x1, y1, res.changed);
}

static void show(const char *path)
{
	char buf[1024];
	FILE *f = fopen(path, "r");
	size_t len = f ? fread(buf, 1, sizeof(buf), f) : 0;

	printf("%s:\n%.*s", path, (int)len, buf);
	if (f)
		fclose(f);
}

int main(int argc, char **argv)
{
	int full_hd = argc > 1 && strstr(argv[1], "gc2053");
	FH_VPU_SIZE vi = { { full_hd ? 1920 : 1280, full_hd ? 1080 : 720 } };
	double start, at, seconds, redraw = 0, report = 3, slowest = 0;
	unsigned int addr, size, bar = 0, seen = 0, pics[2] = { 0 };
	int c, fd, bgm, phase = 0;
	FH_UINT32 result;
	pthread_t thread;
	char path[64];
	FILE *out[2];

	if (argc != 4)
		return 1;
	seconds = atof(argv[2]);
	setvbuf(stdout, NULL, _IONBF, 0);
	for (c = 0; c < 2; c++) {
		snprintf(path, sizeof(path), "%s-%d.264", argv[3], c);
		out[c] = fopen(path, "wb");
	}

	CHECK(FH_SYS_Init());
	CHECK(FH_VPSS_SetViAttr(&vi));
	CHECK(FH_VPSS_Enable(VPU_MODE_ISP));
	stream_open(0);
	stream_open(1);
	bgm = background_open();
	CHECK(API_ISP_MemInit(full_hd ? 1920 : 1280, full_hd ? 1080 : 720));
	CHECK(API_ISP_GetBinAddr(&addr, &size));
	sensor_open(argv[1]);
	CHECK(API_ISP_SensorInit());
	CHECK(API_ISP_SetSensorFmt(full_hd ? FORMAT_1080P25 : FORMAT_720P25));
	CHECK(FHAdv_Osd_Init(1280, 720));
	draw(0);
	logo(1, 16, 16);
	CHECK(API_ISP_Init());
	CHECK(API_ISP_LoadIspParam((char *)&addr));
	CHECK(pthread_create(&thread, NULL, isp_thread, NULL));
	CHECK(API_ISP_SensorKick());
	motion_open();
	fd = open("/dev/fh_media", O_RDWR);

	start = now();
	while ((at = now() - start) < seconds) {
		FH_VENC_STREAM s;
		unsigned int j;

		if (!phase && at > seconds / 2) {
			show("/proc/driver/vmm");
			show("/proc/driver/vpu");
			logo(0, 0, 0);
			phase = 1;
		} else if (phase == 1 && at > seconds / 2 + 1) {
			CHECK(FHAdv_Osd_Uninit());
			CHECK(FHAdv_Osd_Init(640, 360));
			draw(80);
			logo(1, 1024 / 2, 640 / 2);
			phase = 2;
		} else if (phase == 2 && at > seconds * 3 / 4) {
			CHECK(API_ISP_Pause());
			CHECK(API_ISP_Resume());
			phase = 3;
		}
		if (!phase && at > redraw) {
			double before = now();

			draw(bar);
			logo(1, 16, 16);
			slowest = now() - before > slowest ? now() - before :
				  slowest;
			bar = (bar + 8) % 160;
			redraw = at + 0.02;
		}
		CHECK(FHAdv_MD_CD_Check());
		CHECK(FHAdv_MD_GetResult(&result));
		/* The exposure has settled by then */
		if (at > 3 && result != seen) {
			printf("%5.1f motion %08x\n", at, result);
			seen = result;
		}
		if (bgm && at > report) {
			background_report(fd);
			report += 1;
		}
		if (FH_VENC_GetStream_Block(FH_STREAM_H264, &s)) {
			puts("no stream");
			continue;
		}
		c = s.h264_stream.chan;
		for (j = 0; j < s.h264_stream.nalu_cnt; j++)
			fwrite(s.h264_stream.nalu[j].start, 1,
			       s.h264_stream.nalu[j].length, out[c]);
		pics[c]++;
		CHECK(FH_VENC_ReleaseStream(c));
	}
	printf("%u and %u pictures, slowest overlay change %.0f ms\n",
	       pics[0], pics[1], slowest * 1000);
	CHECK(FHAdv_MD_UnInit());
	CHECK(FHAdv_Osd_Uninit());
	CHECK(FH_SYS_UnBindbySrc(0));
	CHECK(FH_BGM_Disable());
	stop = 1;
	pthread_join(thread, NULL);
	fclose(out[0]);
	fclose(out[1]);
	close(fd);
	CHECK(API_ISP_Exit());
	CHECK(FH_SYS_Exit());

	return 0;
}
