// SPDX-License-Identifier: GPL-2.0-only
/*
 * GalaxyCore GC1054: 1280x720 RAW10 on one lane, 30 pictures a second or
 * fewer, from a 24 MHz clock.
 *
 * The registers, the gain steps and the timing are those of Difan Zhang's
 * Linux 4.19 driver.
 *
 * Copyright (C) 2026 Difan Zhang
 * Copyright (C) 2026 OpenIPC
 */
#include <string.h>
#include <unistd.h>

#include "gc1054-regs.h"
#include "i2c.h"
#include "isp/isp_enum.h"
#include "isp/isp_func_def.h"
#include "isp/isp_sensor_if.h"
#include "mipi/mipi_ctrl.h"
#include "mipi_clock.h"

#define EXPORT __attribute__((visibility("default")))

#define I2C_ADDR	0x21
#define CHIP_ID		0x1054
#define WIDTH		1280
#define HEIGHT		720
#define LINES_X_FPS	(746 * 30)
#define VB_EXTRA	16
#define MARGIN		5
#define MIN_LINES	16
#define MAX_LINES	(HEIGHT + 0xfff)
#define MIN_GAIN	0x40
#define MAX_GAIN	0x823

static FH_UINT32 format;
static FH_UINT32 frame_lines;
static FH_UINT32 lines = MIN_LINES;
static FH_UINT32 gain = MIN_GAIN;
static FH_UINT32 turned;	/* bit 0 flip, bit 1 mirror */

static int fps_x2(FH_UINT32 fmt)
{
	switch (fmt) {
	case FORMAT_720P30:
		return 60;
	case FORMAT_720P25:
		return 50;
	case FORMAT_720P25 - 1:
		return 40;
	case FORMAT_720P25 - 2:
		return 30;
	case FORMAT_720P25 - 3:
		return 25;
	}
	return 0;
}

static FH_SINT32 set_intt(FH_UINT32 intt)
{
	if (intt < MIN_LINES)
		intt = MIN_LINES;
	if (intt > frame_lines - MARGIN)
		intt = frame_lines - MARGIN;
	lines = intt;

	return i2c_write(0xfe, 0) || i2c_write(0x03, intt >> 8) ||
	       i2c_write(0x04, intt & 0xff) ? -1 : 0;
}

static FH_SINT32 get_intt(FH_UINT32 *intt)
{
	*intt = lines;
	return 0;
}

/* U10.6: an analogue step, and the rest as the digital gain in front of it */
static FH_SINT32 set_gain(FH_UINT32 val)
{
	static const FH_UINT16 base[] = {
		0x40, 0x5b, 0x7f, 0xb6, 0x101, 0x171, 0x203, 0x2e1, 0x407, 0x5d3,
	};
	unsigned int step = sizeof(base) / sizeof(base[0]) - 1, rest;
	int ret;

	if (val < MIN_GAIN)
		val = MIN_GAIN;
	if (val > MAX_GAIN)
		val = MAX_GAIN;
	while (val < base[step])
		step--;
	rest = val * 64 / base[step];
	gain = val;

	ret = i2c_write(0xfe, 1) || i2c_write(0xb6, step) ||
	      i2c_write(0xb1, rest >> 6) || i2c_write(0xb2, (rest & 0x3f) << 2);
	return i2c_write(0xfe, 0) || ret ? -1 : 0;
}

static FH_SINT32 get_gain(FH_UINT32 *val)
{
	*val = gain;
	return 0;
}

static FH_SINT32 set_frame_lines(FH_UINT32 total)
{
	FH_UINT32 vb;

	if (total > MAX_LINES)
		total = MAX_LINES;
	frame_lines = total;
	vb = total - HEIGHT - VB_EXTRA;

	return i2c_write(0xfe, 0) || i2c_write(0x07, vb >> 8 & 0xf) ||
	       i2c_write(0x08, vb & 0xff) ? -1 : 0;
}

static FH_SINT32 set_frame_height(FH_UINT32 multiple)
{
	if (!multiple || !fps_x2(format))
		return -1;
	return set_frame_lines(LINES_X_FPS * 2 / fps_x2(format) * multiple);
}

static FH_SINT32 set_flipmirror(FH_UINT32 stat)
{
	int val;

	if (i2c_write(0xfe, 0))
		return -1;
	val = i2c_read(0x17);
	if (val < 0)
		return -1;
	turned = stat & 3;

	return i2c_write(0x17, (val & 0xfc) | turned >> 1 | (turned & 1) << 1);
}

static FH_SINT32 get_flipmirror(FH_UINT32 *stat)
{
	*stat = turned;
	return 0;
}

static FH_SINT32 init(FH_VOID)
{
	if (mipi_sensor_clock(24000000))
		return -1;
	return i2c_open(I2C_ADDR);
}

static FH_VOID reset(FH_VOID)
{
}

static FH_SINT32 stream(int on)
{
	return i2c_write(0xfe, 3) || i2c_write(0x10, on ? 0x90 : 0) ||
	       i2c_write(0xfe, 0) ? -1 : 0;
}

static FH_SINT32 deinit(FH_VOID)
{
	stream(0);
	i2c_close();
	return 0;
}

static FH_SINT32 kick(FH_VOID)
{
	return stream(1);
}

static FH_SINT32 set_sns_fmt(int fmt)
{
	struct mipi_conf mipi = {
		.frq_range = R_300_329,
		.sensor_mode = NON_WDR,
		.raw_type = RAW10,
		.lane_num = 1,
	};

	if (!fps_x2(fmt))
		return FH_ERR_ISP_NO_SUPPORT_FORMAT;
	format = fmt;

	mipi_init(&mipi);
	if (i2c_write_all(gc1054_regs, sizeof(gc1054_regs) / 2) ||
	    set_frame_height(1) || set_intt(lines) || set_gain(gain) ||
	    set_flipmirror(turned) || stream(1))
		return -1;

	return 0;
}

static FH_SINT32 get_vi_attr(ISP_VI_ATTR_S *vi)
{
	if (!vi)
		return FH_ERR_NULL_POINTER;
	if (!frame_lines)
		return FH_ERR_ISP_NO_SUPPORT_FORMAT;
	memset(vi, 0, sizeof(*vi));
	vi->u16WndWidth = WIDTH;
	vi->u16WndHeight = frame_lines;
	vi->u16InputWidth = vi->u16PicWidth = WIDTH;
	vi->u16InputHeight = vi->u16PicHeight = HEIGHT;
	vi->enBayerType = BAYER_RGGB;
	return 0;
}

static FH_SINT32 get_vi_mode(int *mode)
{
	*mode = 5;		/* MIPI */
	return 0;
}

static FH_SINT32 set_sns_reg(FH_UINT16 addr, FH_UINT16 data)
{
	return i2c_write(addr, data);
}

static FH_SINT32 get_sns_reg(FH_UINT16 addr, FH_UINT16 *data)
{
	int val = i2c_read(addr);

	*data = val;
	return val < 0 ? -1 : 0;
}

/* What libisp asks for */
static FH_SINT32 get_sensor_attribute(char *name, FH_UINT32 *value)
{
	if (!strcmp(name, "format"))
		*value = format;
	else if (!strcmp(name, "exposure_margin"))
		*value = MARGIN;
	else if (!strcmp(name, "max_gain"))
		*value = MAX_GAIN;
	else
		return -1;
	return 0;
}

static FH_SINT32 set_exposure_ratio(FH_UINT32 ratio)
{
	(void)ratio;
	return 0;
}

static FH_SINT32 get_exposure_ratio(FH_UINT32 *ratio)
{
	*ratio = 16;
	return 0;
}

static struct isp_sensor_if gc1054 = {
	.name = "gc1054_mipi",
	.set_gain = set_gain,
	.get_vi_attr = get_vi_attr,
	.get_gain = get_gain,
	.set_intt = set_intt,
	.set_frame_height = set_frame_height,
	.get_intt = get_intt,
	.set_flipmirror = set_flipmirror,
	.get_flipmirror = get_flipmirror,
	.init = init,
	.reset = reset,
	.deinit = deinit,
	.set_sns_fmt = set_sns_fmt,
	.kick = kick,
	.set_sns_reg = set_sns_reg,
	.get_vi_mode = get_vi_mode,
	.set_exposure_ratio = set_exposure_ratio,
	.get_exposure_ratio = get_exposure_ratio,
	.get_sensor_attribute = get_sensor_attribute,
	.get_sns_reg = get_sns_reg,
};

/* NULL when the camera has another sensor */
EXPORT struct isp_sensor_if *Sensor_Create(void)
{
	int id = -1;

	if (!init()) {
		usleep(10000);
		id = i2c_read(0xf0) << 8 | i2c_read(0xf1);
		i2c_close();
	}
	return id == CHIP_ID ? &gc1054 : NULL;
}

EXPORT FH_VOID Sensor_Destroy(struct isp_sensor_if *s_if)
{
	(void)s_if;
}

/* The sensor library of the SDK spells it so */
EXPORT FH_VOID Sensor_Destory(struct isp_sensor_if *s_if)
{
	Sensor_Destroy(s_if);
}

/* The parameters are in libisp */
EXPORT FH_UINT32 *GetDefaultParam(void)
{
	static FH_UINT32 param[4];

	return param;
}

/* By sensor_en_stat. The window moves with the picture: always the same. */
EXPORT FH_UINT32 *GetMirrorFlipBayerFormat(void)
{
	static FH_UINT32 bayer[4] = {
		BAYER_RGGB, BAYER_RGGB, BAYER_RGGB, BAYER_RGGB,
	};

	return bayer;
}

/* Q9 red, green and blue for a neutral surface, from warm to cool light */
EXPORT FH_UINT32 *GetSensorAwbGain(int idx)
{
	static FH_UINT32 gains[4][3] = {
		{ 557, 512, 1675 }, { 693, 512, 1283 },
		{ 854, 512, 946 }, { 1008, 512, 717 },
	};

	return gains[idx >= 0 && idx < 4 ? idx : 3];
}

EXPORT FH_UINT32 *GetSensorLtmCurve(int idx)
{
	static FH_UINT32 curve[128];

	(void)idx;
	return curve;
}
