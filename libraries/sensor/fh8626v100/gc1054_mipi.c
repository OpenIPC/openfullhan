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

#include "gc1054-ctl.h"
#include "isp/isp_enum.h"
#include "isp/isp_func_def.h"
#include "isp/isp_sensor_if.h"
#include "mipi/mipi_ctrl.h"
#include "mipi_clock.h"

#define EXPORT __attribute__((visibility("default")))

#define I2C_ADDR	GC1054_ADDR
#define CHIP_ID		GC1054_ID
#define WIDTH		1280
#define HEIGHT		720
#define LINES_X_FPS	GC1054_LINES_X_FPS
#define MARGIN		GC1054_MARGIN
#define MIN_LINES	GC1054_MIN_INTT
#define MAX_LINES	GC1054_MAX_LINES
#define MIN_GAIN	GC1054_MIN_GAIN
#define MAX_GAIN	GC1054_MAX_GAIN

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

	return gc1054_write_intt(intt);
}

static FH_SINT32 get_intt(FH_UINT32 *intt)
{
	*intt = lines;
	return 0;
}

static FH_SINT32 set_gain(FH_UINT32 val)
{
	if (val < MIN_GAIN)
		val = MIN_GAIN;
	if (val > MAX_GAIN)
		val = MAX_GAIN;
	gain = val;

	return gc1054_write_gain(val);
}

static FH_SINT32 get_gain(FH_UINT32 *val)
{
	*val = gain;
	return 0;
}

static FH_SINT32 set_frame_lines(FH_UINT32 total)
{
	if (total > MAX_LINES)
		total = MAX_LINES;
	frame_lines = total;

	return gc1054_write_frame(total);
}

static FH_SINT32 set_frame_height(FH_UINT32 multiple)
{
	if (!multiple || !fps_x2(format))
		return -1;
	return set_frame_lines(LINES_X_FPS * 2 / fps_x2(format) * multiple);
}

static FH_SINT32 set_flipmirror(FH_UINT32 stat)
{
	turned = stat & 3;

	return gc1054_write_turn(turned);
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
	return gc1054_stream(on);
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
	if (gc1054_write_mode() ||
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
		id = gc1054_read_id();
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
