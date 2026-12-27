// SPDX-License-Identifier: GPL-2.0-only
/*
 * SmartSens SC2336: 1920x1080 RAW10 on two lanes, 30 pictures a second or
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

#include "sc2336-regs.h"
#include "i2c.h"
#include "isp/isp_enum.h"
#include "isp/isp_func_def.h"
#include "isp/isp_sensor_if.h"
#include "mipi/mipi_ctrl.h"
#include "mipi_clock.h"

#define EXPORT __attribute__((visibility("default")))

#define CHIP_ID		0xcb3a
#define WIDTH		1920
#define HEIGHT		1080
#define LINES		1200
#define MARGIN		4
#define MIN_LINES	1
#define MAX_LINES	0x7fff
#define MIN_GAIN	0x40
#define MAX_GAIN	0xfff
#define BLACK_LEVEL	250

static FH_UINT32 format;
static FH_UINT32 frame_lines;
static FH_UINT32 lines = MIN_LINES;
static FH_UINT32 gain = MIN_GAIN;
static FH_UINT32 turned;	/* bit 0 flip, bit 1 mirror */
static unsigned int i2c_addr = 0x30;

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

static int write_pair(FH_UINT32 reg, FH_UINT32 val)
{
	return i2c_write16(reg, val >> 8) || i2c_write16(reg + 1, val & 0xff) ?
	       -1 : 0;
}

/* Whole lines are above the low four bits */
static FH_SINT32 set_intt(FH_UINT32 intt)
{
	if (intt > frame_lines - MARGIN)
		intt = frame_lines - MARGIN;
	if (intt < MIN_LINES)
		intt = MIN_LINES;
	lines = intt;

	return i2c_write16(0x3e00, intt >> 12 & 0xf) ||
	       write_pair(0x3e01, intt << 4 & 0xfff0) ? -1 : 0;
}

static FH_SINT32 get_intt(FH_UINT32 *intt)
{
	*intt = lines;
	return 0;
}

/* U10.6: analogue steps of 2, and the rest as the digital gain, 0x80 for 1 */
static FH_SINT32 set_gain(FH_UINT32 val)
{
	static const FH_UINT8 steps[] = { 0x00, 0x08, 0x09, 0x0b, 0x0f, 0x1f };
	unsigned int step = sizeof(steps) - 1;

	if (val < MIN_GAIN)
		val = MIN_GAIN;
	if (val > MAX_GAIN)
		val = MAX_GAIN;
	while (val < (unsigned int)MIN_GAIN << step)
		step--;
	gain = val;

	return i2c_write16(0x3e06, 0) ||
	       i2c_write16(0x3e07, val * 2 >> step) ||
	       i2c_write16(0x3e09, steps[step]) ? -1 : 0;
}

static FH_SINT32 get_gain(FH_UINT32 *val)
{
	*val = gain;
	return 0;
}

/* The line stays 2250 pixel clocks: the picture rate is the number of lines */
static FH_SINT32 set_frame_height(FH_UINT32 multiple)
{
	FH_UINT32 total;

	if (!multiple || !fps_x2(format))
		return -1;
	total = LINES * 60 / fps_x2(format) * multiple;
	if (total > MAX_LINES)
		total = MAX_LINES;
	frame_lines = total;

	return write_pair(0x320e, total);
}

static FH_SINT32 set_flipmirror(FH_UINT32 stat)
{
	turned = stat & 3;

	return i2c_write16(0x3221, (turned & 1 ? 0x60 : 0) |
				   (turned & 2 ? 0x06 : 0));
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
	return i2c_open(i2c_addr);
}

static FH_VOID reset(FH_VOID)
{
}

static FH_SINT32 stream(int on)
{
	return i2c_write16(0x0100, on);
}

static FH_SINT32 deinit(FH_VOID)
{
	stream(0);
	i2c_close();
	return 0;
}

static FH_SINT32 write_mode(void)
{
	unsigned int i;

	if (i2c_write16(0x0103, 1))
		return -1;
	usleep(2000);
	for (i = 0; i < sizeof(sc2336_regs) / sizeof(sc2336_regs[0]); i++)
		if (i2c_write16(sc2336_regs[i][0], sc2336_regs[i][1]))
			return -1;
	return 0;
}

static FH_SINT32 kick(FH_VOID)
{
	return stream(1);
}

static FH_SINT32 set_sns_fmt(int fmt)
{
	struct mipi_conf mipi = {
		/* From the camera's device tree; the lanes run at 405 Mbit/s */
		.frq_range = R_750_799,
		.sensor_mode = NON_WDR,
		.raw_type = RAW10,
		.lane_num = 2,
	};

	if (!fps_x2(fmt))
		return FH_ERR_ISP_NO_SUPPORT_FORMAT;
	format = fmt;

	mipi_init(&mipi);
	if (write_mode() || set_frame_height(1) || set_intt(lines) ||
	    set_gain(gain) || set_flipmirror(turned) || stream(1))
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
	vi->enBayerType = BAYER_BGGR;
	return 0;
}

static FH_SINT32 get_vi_mode(int *mode)
{
	*mode = 5;		/* MIPI */
	return 0;
}

static FH_SINT32 set_sns_reg(FH_UINT16 addr, FH_UINT16 data)
{
	return i2c_write16(addr, data);
}

static FH_SINT32 get_sns_reg(FH_UINT16 addr, FH_UINT16 *data)
{
	int val = i2c_read16(addr);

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
	else if (!strcmp(name, "black_level"))
		*value = BLACK_LEVEL;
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

static struct isp_sensor_if sc2336 = {
	.name = "sc2336_mipi",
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

/* NULL when the camera has another sensor. A pin selects the address. */
EXPORT struct isp_sensor_if *Sensor_Create(void)
{
	int id;

	for (i2c_addr = 0x30; i2c_addr <= 0x32; i2c_addr += 2) {
		if (init())
			break;
		usleep(10000);
		id = i2c_read16(0x3107) * 256 + i2c_read16(0x3108);
		i2c_close();
		if (id == CHIP_ID)
			return &sc2336;
	}
	return NULL;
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

/* By flip and mirror. The window moves with the picture: always the same. */
EXPORT FH_UINT32 *GetMirrorFlipBayerFormat(void)
{
	static FH_UINT32 bayer[4] = {
		BAYER_BGGR, BAYER_BGGR, BAYER_BGGR, BAYER_BGGR,
	};

	return bayer;
}

/* Q9 red, green and blue for a neutral surface: not measured */
EXPORT FH_UINT32 *GetSensorAwbGain(int idx)
{
	static FH_UINT32 gains[3] = { 512, 512, 512 };

	(void)idx;
	return gains;
}

EXPORT FH_UINT32 *GetSensorLtmCurve(int idx)
{
	static FH_UINT32 curve[128];

	(void)idx;
	return curve;
}
