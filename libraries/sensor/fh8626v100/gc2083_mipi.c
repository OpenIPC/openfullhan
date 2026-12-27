// SPDX-License-Identifier: GPL-2.0-only
/*
 * GalaxyCore GC2083: 1920x1080 RAW10 on two lanes, 30 pictures a second or
 * fewer, from a 24 MHz clock.
 *
 * The registers, the gain steps and the timing are those of Rogash1's Linux
 * 4.19 driver, based on Lukasz Sobala's.
 *
 * Copyright (C) 2026 OpenIPC
 */
#include <string.h>
#include <unistd.h>

#include "gc2083-regs.h"
#include "i2c.h"
#include "isp/isp_enum.h"
#include "isp/isp_func_def.h"
#include "isp/isp_sensor_if.h"
#include "mipi/mipi_ctrl.h"
#include "mipi_clock.h"

#define EXPORT __attribute__((visibility("default")))

#define I2C_ADDR	0x37
#define CHIP_ID		0x2083
#define WIDTH		1920
#define HEIGHT		1080
#define LINES		1125
#define MARGIN		8
#define MIN_LINES	1
#define MAX_LINES	0x3fff
#define MIN_GAIN	0x40
#define MAX_GAIN	0x2502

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

static int write_pair(FH_UINT32 reg, FH_UINT32 val)
{
	return i2c_write16(reg, val >> 8) || i2c_write16(reg + 1, val & 0xff) ?
	       -1 : 0;
}

static FH_SINT32 set_intt(FH_UINT32 intt)
{
	if (intt < MIN_LINES)
		intt = MIN_LINES;
	if (intt > frame_lines - MARGIN)
		intt = frame_lines - MARGIN;
	lines = intt;

	return write_pair(0x0d03, intt);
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
		/* d0, dc1, b8, b9, 155, 410 to 413, 414 to 417 */
		FH_UINT8 reg[7];
	} steps[] = {
		{ 64, { 0x00, 0x00, 0x01, 0x00, 0x03, 0x11, 0x6f } },
		{ 77, { 0x10, 0x00, 0x01, 0x0c, 0x03, 0x11, 0x6f } },
		{ 92, { 0x01, 0x00, 0x01, 0x1a, 0x03, 0x11, 0x6f } },
		{ 110, { 0x11, 0x00, 0x01, 0x2b, 0x03, 0x11, 0x6f } },
		{ 128, { 0x02, 0x00, 0x02, 0x00, 0x03, 0x11, 0x6f } },
		{ 154, { 0x12, 0x00, 0x02, 0x18, 0x03, 0x11, 0x6f } },
		{ 186, { 0x03, 0x00, 0x02, 0x33, 0x03, 0x11, 0x6f } },
		{ 223, { 0x13, 0x00, 0x03, 0x15, 0x03, 0x11, 0x6f } },
		{ 266, { 0x04, 0x00, 0x04, 0x00, 0x03, 0x11, 0x6f } },
		{ 323, { 0x14, 0x00, 0x04, 0xe0, 0x03, 0x11, 0x6f } },
		{ 387, { 0x05, 0x00, 0x05, 0x26, 0x03, 0x11, 0x6f } },
		{ 457, { 0x15, 0x00, 0x06, 0x2b, 0x03, 0x11, 0x6f } },
		{ 544, { 0x44, 0x00, 0x08, 0x00, 0x03, 0x11, 0x6f } },
		{ 653, { 0x54, 0x00, 0x09, 0x22, 0x03, 0x11, 0x6f } },
		{ 784, { 0x45, 0x00, 0x0b, 0x0d, 0x03, 0x11, 0x6f } },
		{ 914, { 0x55, 0x00, 0x0d, 0x16, 0x03, 0x11, 0x6f } },
		{ 1078, { 0x04, 0x01, 0x10, 0x00, 0x19, 0x16, 0x6f } },
		{ 1293, { 0x14, 0x01, 0x13, 0x04, 0x19, 0x16, 0x6f } },
		{ 1541, { 0x24, 0x01, 0x16, 0x1a, 0x19, 0x16, 0x6f } },
		{ 1849, { 0x34, 0x01, 0x1a, 0x2b, 0x19, 0x16, 0x6f } },
		{ 2177, { 0x44, 0x01, 0x20, 0x00, 0x36, 0x18, 0x6f } },
		{ 2612, { 0x54, 0x01, 0x26, 0x07, 0x36, 0x18, 0x6f } },
		{ 3136, { 0x64, 0x01, 0x2c, 0x33, 0x36, 0x18, 0x6f } },
		{ 3764, { 0x74, 0x01, 0x35, 0x17, 0x36, 0x18, 0x6f } },
		{ 4504, { 0x84, 0x01, 0x35, 0x17, 0x64, 0x16, 0x72 } },
		{ 5376, { 0x94, 0x01, 0x35, 0x17, 0x64, 0x16, 0x72 } },
		{ 6656, { 0x85, 0x01, 0x35, 0x17, 0x64, 0x16, 0x72 } },
		{ 7988, { 0x95, 0x01, 0x35, 0x17, 0x64, 0x16, 0x72 } },
		{ 9474, { 0xa5, 0x01, 0x35, 0x17, 0x64, 0x16, 0x72 } },
	};
	unsigned int step = sizeof(steps) / sizeof(steps[0]) - 1, rest, i;
	const FH_UINT8 *reg;

	if (val < MIN_GAIN)
		val = MIN_GAIN;
	if (val > MAX_GAIN)
		val = MAX_GAIN;
	while (val < steps[step].gain)
		step--;
	rest = val * 64 / steps[step].gain;
	reg = steps[step].reg;
	gain = val;

	/* 0x031d holds the gain's latch open around its high bits */
	if (i2c_write16(0x00d0, reg[0]) || i2c_write16(0x031d, 0x2e) ||
	    i2c_write16(0x0dc1, reg[1]) || i2c_write16(0x031d, 0x28) ||
	    i2c_write16(0x00b8, reg[2]) || i2c_write16(0x00b9, reg[3]) ||
	    i2c_write16(0x0155, reg[4]))
		return -1;
	for (i = 0; i < 8; i++)
		if (i2c_write16(0x0410 + i, reg[5 + i / 4]))
			return -1;

	return i2c_write16(0x00b1, rest >> 6) ||
	       i2c_write16(0x00b2, (rest & 0x3f) << 2) ? -1 : 0;
}

static FH_SINT32 get_gain(FH_UINT32 *val)
{
	*val = gain;
	return 0;
}

/* The line stays 2962 pixel clocks: the picture rate is the number of lines */
static FH_SINT32 set_frame_height(FH_UINT32 multiple)
{
	FH_UINT32 total;

	if (!multiple || !fps_x2(format))
		return -1;
	total = LINES * 60 / fps_x2(format) * multiple;
	if (total > MAX_LINES)
		total = MAX_LINES;
	frame_lines = total;

	return write_pair(0x0d41, total);
}

static FH_SINT32 set_flipmirror(FH_UINT32 stat)
{
	int val;

	turned = stat & 3;
	val = turned >> 1 | (turned & 1) << 1;

	return i2c_write16(0x0015, val) || i2c_write16(0x0d15, val) ? -1 : 0;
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
	return i2c_write16(0x023e, on ? 0x99 : 0x00);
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

	for (i = 0; i < sizeof(gc2083_regs) / sizeof(gc2083_regs[0]); i++)
		if (i2c_write16(gc2083_regs[i][0], gc2083_regs[i][1]))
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
		.frq_range = R_600_649,
		.sensor_mode = NON_WDR,
		.raw_type = RAW10,
		.lane_num = 2,
	};

	if (!fps_x2(fmt))
		return FH_ERR_ISP_NO_SUPPORT_FORMAT;
	format = fmt;

	mipi_init(&mipi);
	if (write_mode() || set_frame_height(1) || set_intt(lines) ||
	    set_gain(gain) || set_flipmirror(turned))
		return -1;
	usleep(80000);
	if (stream(1))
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

static struct isp_sensor_if gc2083 = {
	.name = "gc2083_mipi",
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
		id = i2c_read16(0x03f0) << 8 | i2c_read16(0x03f1);
		i2c_close();
	}
	return id == CHIP_ID ? &gc2083 : NULL;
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

/* By flip and mirror: the window stays, so either moves the colours */
EXPORT FH_UINT32 *GetMirrorFlipBayerFormat(void)
{
	static FH_UINT32 bayer[4] = {
		BAYER_RGGB, BAYER_GBRG, BAYER_GRBG, BAYER_BGGR,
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
