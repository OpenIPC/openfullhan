// SPDX-License-Identifier: GPL-2.0-only
/*
 * GalaxyCore GC2053: 1920x1080 RAW10 on two lanes, 30 pictures a second or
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

#include "gc2053-regs.h"
#include "i2c.h"
#include "isp/isp_enum.h"
#include "isp/isp_func_def.h"
#include "isp/isp_sensor_if.h"
#include "mipi/mipi_ctrl.h"
#include "mipi_clock.h"

#define EXPORT __attribute__((visibility("default")))

#define I2C_ADDR	0x37
#define CHIP_ID		0x2053
#define WIDTH		1920
#define HEIGHT		1080
#define LINES		1125
#define PIXEL_RATE	74250000
#define MARGIN		5
#define MIN_LINES	1
#define MAX_LINES	0x3fff
#define MIN_GAIN	0x40
#define MAX_GAIN	0x1ba1

static FH_UINT32 format;
static FH_UINT32 frame_lines;
static FH_UINT32 lines = MIN_LINES;
static FH_UINT32 gain = MIN_GAIN;
static FH_UINT32 turned;	/* bit 0 flip, bit 1 mirror */

static int fps_x2(FH_UINT32 fmt)
{
	switch (fmt) {
	case FORMAT_1080P30:
		return 60;
	case FORMAT_1080P25:
		return 50;
	case FORMAT_1080P25 - 1:
		return 40;
	case FORMAT_1080P25 - 2:
		return 30;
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
	static const struct {
		FH_UINT16 gain;
		FH_UINT8 b4, b3, b8, b9;
	} steps[] = {
		{ 0x0040, 0x00, 0x00, 0x01, 0x00 },
		{ 0x004a, 0x00, 0x10, 0x01, 0x0c },
		{ 0x0059, 0x00, 0x20, 0x01, 0x1b },
		{ 0x0066, 0x00, 0x30, 0x01, 0x2c },
		{ 0x007f, 0x00, 0x40, 0x01, 0x3f },
		{ 0x0093, 0x00, 0x50, 0x02, 0x16 },
		{ 0x00b1, 0x00, 0x60, 0x02, 0x35 },
		{ 0x00cb, 0x00, 0x70, 0x03, 0x16 },
		{ 0x0104, 0x00, 0x80, 0x04, 0x02 },
		{ 0x012c, 0x00, 0x90, 0x04, 0x31 },
		{ 0x0169, 0x00, 0xa0, 0x05, 0x32 },
		{ 0x019f, 0x00, 0xb0, 0x06, 0x35 },
		{ 0x01f8, 0x00, 0xc0, 0x08, 0x04 },
		{ 0x0245, 0x00, 0x5a, 0x09, 0x19 },
		{ 0x02d2, 0x00, 0x83, 0x0b, 0x0f },
		{ 0x0340, 0x00, 0x93, 0x0d, 0x12 },
		{ 0x0403, 0x00, 0x84, 0x10, 0x00 },
		{ 0x049e, 0x00, 0x94, 0x12, 0x3a },
		{ 0x0580, 0x01, 0x2c, 0x1a, 0x02 },
		{ 0x0655, 0x01, 0x3c, 0x1b, 0x20 },
		{ 0x07c6, 0x00, 0x8c, 0x20, 0x0f },
		{ 0x08f3, 0x00, 0x9c, 0x26, 0x07 },
		{ 0x0b22, 0x02, 0x64, 0x36, 0x21 },
		{ 0x0cd2, 0x02, 0x74, 0x37, 0x3a },
		{ 0x0fd0, 0x00, 0xc6, 0x3d, 0x02 },
		{ 0x143c, 0x00, 0xdc, 0x3f, 0x3f },
		{ 0x157c, 0x02, 0x85, 0x3f, 0x3f },
		{ 0x1a58, 0x02, 0x95, 0x3f, 0x3f },
		{ 0x1ba1, 0x00, 0xce, 0x3f, 0x3f },
	};
	unsigned int step = sizeof(steps) / sizeof(steps[0]) - 1, rest;

	if (val < MIN_GAIN)
		val = MIN_GAIN;
	if (val > MAX_GAIN)
		val = MAX_GAIN;
	while (val < steps[step].gain)
		step--;
	rest = val * 64 / steps[step].gain;
	gain = val;

	return i2c_write(0xfe, 0) || i2c_write(0xb4, steps[step].b4) ||
	       i2c_write(0xb3, steps[step].b3) ||
	       i2c_write(0xb8, steps[step].b8) ||
	       i2c_write(0xb9, steps[step].b9) ||
	       i2c_write(0xb1, rest >> 6) ||
	       i2c_write(0xb2, (rest & 0x3f) << 2) ? -1 : 0;
}

static FH_SINT32 get_gain(FH_UINT32 *val)
{
	*val = gain;
	return 0;
}

static FH_SINT32 set_frame_height(FH_UINT32 multiple)
{
	FH_UINT32 total = LINES * multiple;

	if (!multiple || !fps_x2(format))
		return -1;
	if (total > MAX_LINES)
		total = MAX_LINES;
	frame_lines = total;

	return i2c_write(0xfe, 0) || i2c_write(0x41, total >> 8) ||
	       i2c_write(0x42, total & 0xff) ? -1 : 0;
}

/* In pairs of pixel clocks: the picture rate is the line's length */
static FH_SINT32 set_line_length(void)
{
	unsigned int len = PIXEL_RATE / LINES / fps_x2(format);

	return i2c_write(0xfe, 0) || i2c_write(0x05, len >> 8) ||
	       i2c_write(0x06, len & 0xff) ? -1 : 0;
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
	return i2c_write(0xfe, 0) || i2c_write(0x3e, on ? 0x91 : 0x11) ? -1 : 0;
}

static FH_SINT32 deinit(FH_VOID)
{
	stream(0);
	i2c_close();
	return 0;
}

static FH_SINT32 soft_reset(void)
{
	int i;

	for (i = 0; i < 3; i++) {
		if (i2c_write(0xfe, 0x80))
			return -1;
		usleep(2000);
	}
	return i2c_write(0xfe, 0);
}

static FH_SINT32 kick(FH_VOID)
{
	return stream(1);
}

static FH_SINT32 set_sns_fmt(int fmt)
{
	struct mipi_conf mipi = {
		.frq_range = R_400_449,
		.sensor_mode = NON_WDR,
		.raw_type = RAW10,
		.lane_num = 2,
	};

	if (!fps_x2(fmt))
		return FH_ERR_ISP_NO_SUPPORT_FORMAT;
	format = fmt;

	mipi_init(&mipi);
	if (soft_reset() ||
	    i2c_write_all(gc2053_regs, sizeof(gc2053_regs) / 2) ||
	    set_line_length() || set_frame_height(1) || set_intt(lines) || set_gain(gain) ||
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

static struct isp_sensor_if gc2053 = {
	.name = "gc2053_mipi",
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
	return id == CHIP_ID ? &gc2053 : NULL;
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
