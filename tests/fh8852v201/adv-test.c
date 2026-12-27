// SPDX-License-Identifier: GPL-2.0-only
/*
 * What libadvapi_osd shows and libadvapi_md finds, in the pictures of a
 * GC2053: adv-test
 *
 * For QEMU's grey bars, where only the strip at the top changes.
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
#include <unistd.h>

#include "dsp/fh_system_mpi.h"
#include "dsp/fh_vpu_mpi.h"
#include "dsp_ext/FHAdv_MD_mpi.h"
#include "dsp_ext/FHAdv_OSD_mpi.h"
#include "fh_media_uapi.h"
#include "../../libraries/sensor/fh8626v100/gc2053-regs.h"

#define WIDTH	1920
#define HEIGHT	1080
#define LOGO_W	160
#define LOGO_H	64

#define CHECK(call) do {						\
	int ret_ = (call);						\
	if (ret_) {							\
		printf("FAIL line %d %s: %d\n", __LINE__, #call, ret_);	\
		exit(1);						\
	}								\
} while (0)

static const FH_SIZE sizes[2] = { { 1920, 1080 }, { 640, 360 } };
static uint16_t logo_data[LOGO_W * LOGO_H];

static void sensor_start(void)
{
	static const uint8_t exposure[][2] = {
		{ 0xfe, 0 }, { 0x03, 0 }, { 0x04, 60 },
	};
	int fd = open("/dev/i2c-0", O_RDWR);
	unsigned int i;

	CHECK(fd < 0 || ioctl(fd, I2C_SLAVE_FORCE, 0x37));
	for (i = 0; i < sizeof(gc2053_regs) / 2; i++)
		CHECK(write(fd, gc2053_regs[i], 2) != 2);
	/* 60 lines: greys, not white */
	for (i = 0; i < sizeof(exposure) / 2; i++)
		CHECK(write(fd, exposure[i], 2) != 2);
	close(fd);
}

/* Luma at a place given in the input's pixels, of a picture not yet begun */
static int luma(int chan, unsigned int x, unsigned int y)
{
	FH_VPU_STREAM pic;
	int i;

	for (i = 0; i < 5; i++)
		CHECK(FH_VPSS_GetChnFrame(chan, &pic));
	x = x * sizes[chan].u32Width / WIDTH;
	y = y * sizes[chan].u32Height / HEIGHT;

	return ((uint8_t *)pic.yluma.vbase)[y * pic.stride + x];
}

static void expect(const char *name, int chan, unsigned int x, unsigned int y,
		   int want)
{
	int got = luma(chan, x, y);

	printf("%s: channel %d at %u,%u: %d, want %d\n", name, chan, x, y,
	       got, want);
	CHECK(abs(got - want) > 6);
}

static FHT_OSD_Logo_t logo_at(unsigned int x, unsigned int y)
{
	FHT_OSD_Logo_t logo = {
		.enable = 1, .maxW = LOGO_W, .maxH = LOGO_H, .alpha = 255,
		.area = { x, y, LOGO_W, LOGO_H }, .pData = logo_data,
	};

	return logo;
}

static void test_logo(int base0, int base1)
{
	FHT_OSD_Logo_t logo = logo_at(800, 400), off = { 0 }, bad;

	CHECK(!FHAdv_Osd_Ex_SetLogo(0, &logo));
	CHECK(!FHAdv_Osd_Init(0, 0x10001, 0, 0));
	CHECK(FHAdv_Osd_Init(0, 0, 0, 0));
	CHECK(!FHAdv_Osd_Ex_SetLogo(0, NULL));
	bad = logo_at(WIDTH - 32, 400);
	CHECK(!FHAdv_Osd_Ex_SetLogo(0, &bad));

	/* The left half white, the right one clear */
	CHECK(FHAdv_Osd_Ex_SetLogo(0, &logo));
	expect("logo", 0, 840, 430, 235);
	expect("logo", 1, 840, 430, 235);
	expect("logo's clear part", 0, 920, 430, base0);
	expect("beside the logo", 0, 780, 430, base0);

	logo.alpha = 128;
	CHECK(FHAdv_Osd_Ex_SetLogo(0, &logo));
	expect("half the logo", 0, 840, 430, (base0 + 235) / 2);

	CHECK(FHAdv_Osd_Ex_SetLogo(0, &off));
	CHECK(FHAdv_Osd_Ex_SetLogo(1, &off));
	expect("no logo", 0, 840, 430, base0);
	CHECK(FHAdv_Osd_UnInit());
	CHECK(!FHAdv_Osd_UnInit());

	/* In a channel alone, and then in both, in its own pixels */
	CHECK(FHAdv_Osd_Init(0, FHT_OSD_GRAPH_CTRL_LOGO_AFTER_VP, 0, 0));
	logo = logo_at(240, 120);
	CHECK(FHAdv_Osd_Ex_SetLogo(1, &logo));
	expect("logo in 1", 1, 780, 400, 235);
	expect("logo in 1", 0, 780, 400, base0);
	logo = logo_at(800, 400);
	CHECK(FHAdv_Osd_Ex_SetLogo(0, &logo));
	expect("logo in both", 0, 840, 430, 235);
	expect("logo in both", 1, 780, 400, 235);
	CHECK(FHAdv_Osd_UnInit());
	expect("closed", 0, 840, 430, base0);
	expect("closed", 1, 780, 400, base1);
}

static void test_boxes(int base0, int base1)
{
	FHT_OSD_Gbox_t box = {
		.enable = 1, .gboxId = 5, .gboxLineWidth = 6,
		.area = { 760, 400, 160, 120 },
		.osdColor = { 255, 255, 255, 255 },
	};

	CHECK(FHAdv_Osd_Init(0, FHT_OSD_GRAPH_CTRL_LOGO_BEFORE_VP |
			     FHT_OSD_GRAPH_CTRL_GBOX_BEFORE_VP, 0, 0));
	CHECK(FHAdv_Osd_Ex_SetGbox(0, &box));
	expect("box", 0, 840, 400, 235);
	expect("box", 0, 762, 450, 235);
	expect("box", 1, 840, 400, 235);
	expect("in the box", 0, 840, 460, base0);
	expect("in the box", 1, 840, 460, base1);

	/* The same one elsewhere */
	box.area.u32Y = 600;
	CHECK(FHAdv_Osd_Ex_SetGbox(0, &box));
	expect("box moved", 0, 840, 400, base0);
	expect("box moved", 0, 840, 600, 235);
	box.enable = 0;
	CHECK(FHAdv_Osd_Ex_SetGbox(0, &box));
	expect("no box", 0, 840, 600, base0);
	CHECK(FHAdv_Osd_UnInit());
}

static void check_pictures(int pictures)
{
	FH_VPU_STREAM pic;

	while (pictures--) {
		CHECK(FHAdv_MD_CD_Check());
		CHECK(FH_VPSS_GetChnFrame(1, &pic));
	}
	CHECK(FHAdv_MD_CD_Check());
}

static void test_motion(void)
{
	FHT_MDConfig_t cfg = {
		.enable = 1, .threshold = 200, .framedelay = 3,
		.md_area = {
			[0] = { 0, 0, WIDTH, 80 },
			[1] = { 0, 160, WIDTH, 800 },
			[31] = { WIDTH / 2, 0, WIDTH / 2, 80 },
		},
	};
	FHT_MDConfig_Ex_t cells = { 1, 200, 3 };
	FHT_MDConfig_Ex_Result_t res;
	unsigned int top, rest, i, k;
	FH_UINT32 areas, seen = 0;

	CHECK(!FHAdv_MD_SetConfig(&cfg));
	CHECK(FHAdv_MD_CD_SetViWidthHeightMax(WIDTH, HEIGHT));
	CHECK(FHAdv_MD_Set_Check_Mode(FH_MD_FRAME_CHECK));
	CHECK(FHAdv_MD_Init());
	CHECK(FHAdv_MD_Ex_Init());
	cfg.threshold = 255;
	CHECK(!FHAdv_MD_SetConfig(&cfg));
	cfg.threshold = 200;
	CHECK(FHAdv_MD_SetConfig(&cfg));
	CHECK(FHAdv_MD_Ex_SetMbNum(4, 4));
	CHECK(FHAdv_MD_Ex_SetConfig(&cells));

	for (k = 0; k < 6; k++) {
		check_pictures(5);
		CHECK(FHAdv_MD_GetResult(&areas));
		CHECK(FHAdv_MD_Ex_GetResult(&res));
		CHECK(res.horizontal_count != 30 || res.vertical_count != 17);
		for (i = top = rest = 0; i < 30 * 17; i++)
			*(i < 60 ? &top : &rest) += res.start[i];
		printf("motion: areas %08x, cells %u at the top, %u below\n",
		       areas, top, rest);
		CHECK(rest || areas & ~0x80000001u);
		if (top)
			seen |= areas;
	}
	CHECK(seen != 0x80000001);

	cfg.enable = cells.enable = 0;
	CHECK(FHAdv_MD_SetConfig(&cfg));
	CHECK(FHAdv_MD_Ex_SetConfig(&cells));
	check_pictures(5);
	CHECK(FHAdv_MD_GetResult(&areas) || areas);
}

static void test_means(int fd)
{
	static uint8_t data[WIDTH / 8 * (HEIGHT / 8)];
	struct fh_vpu_mean mean = {
		.size = sizeof(data), .data = (uintptr_t)data,
	};
	unsigned int x;

	CHECK(ioctl(fd, FH_VPU_MEAN, &mean));
	CHECK(mean.width != WIDTH / 8 || mean.height != HEIGHT / 8);
	for (x = 120; x < WIDTH; x += 240) {
		int want = luma(0, x, 804);
		int got = data[100 * mean.width + x / 8];

		printf("mean at %u: %d, want %d\n", x, got, want);
		CHECK(abs(got - want) > 3);
	}
	mean.size--;
	CHECK(!ioctl(fd, FH_VPU_MEAN, &mean));
}

int main(void)
{
	FH_VPU_SIZE vi = { { WIDTH, HEIGHT } };
	struct fh_csi_config csi = { 2, 0xa };
	int fd = open("/dev/fh_media", O_RDWR), i, base0, base1;
	unsigned int rate = 24000000;
	volatile unsigned int *isp;

	if (fd < 0)
		return 1;
	isp = mmap(NULL, FH_ISP_REGS_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED,
		   fd, FH_ISP_REGS);
	CHECK(isp == MAP_FAILED);
	for (i = 0; i < LOGO_W * LOGO_H; i++)
		logo_data[i] = i % LOGO_W < LOGO_W / 2 ? 0xffff : 0x7fff;

	CHECK(FH_SYS_Init());
	CHECK(FH_VPSS_SetViAttr(&vi));
	for (i = 0; i < 2; i++) {
		FH_VPU_CHN_CONFIG vpu = { sizes[i] };

		CHECK(FH_VPSS_SetChnAttr(i, &vpu));
		CHECK(FH_VPSS_OpenChn(i));
	}
	CHECK(ioctl(fd, FH_CSI_CLOCK, &rate));
	sensor_start();
	isp[0x28 / 4] |= 2 << 3;
	isp[0x13c / 4] = isp[0x140 / 4] = 0x00420042;
	isp[0x570 / 4] = 0x02000380;
	isp[0x574 / 4] = 0x03800200;
	CHECK(ioctl(fd, FH_CSI_START, &csi));
	CHECK(ioctl(fd, FH_ISP_START));

	base0 = luma(0, 840, 430);
	base1 = luma(1, 840, 430);
	printf("without: %d and %d\n", base0, base1);
	CHECK(base0 < 40 || base0 > 200);
	test_means(fd);
	test_logo(base0, base1);
	test_boxes(base0, base1);
	test_motion();

	CHECK(FH_SYS_Exit());
	CHECK(ioctl(fd, FH_ISP_STOP));
	CHECK(ioctl(fd, FH_CSI_STOP));
	printf("PASSED\n");

	return 0;
}
