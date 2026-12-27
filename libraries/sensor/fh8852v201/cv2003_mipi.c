// SPDX-License-Identifier: GPL-2.0-only
/*
 * Cista CV2003: 1920x1080 RAW10 on one lane, 25 pictures a second, from a
 * 24 MHz clock.
 *
 * The registers are those of the open driver in pavliha/fh8852v201-dump.
 *
 * Copyright (C) 2026 OpenIPC
 */
#include <string.h>
#include <unistd.h>

#include "../fh8626v100/i2c.h"
#include "isp/isp_enum.h"
#include "isp/isp_func_def.h"
#include "isp/isp_sensor_if.h"
#include "isp_ext/mipi_api.h"
#include "mipi/mipi_clock.h"

#define EXPORT __attribute__((visibility("default")))

#define WIDTH		1920
#define HEIGHT		1080
#define FPS		25
#define LINES		1350		/* of two units of the registers */
#define MAX_LINES	0x7fff
#define MARGIN		4
#define AE_MARGIN	5
#define MIN_LINES	2
#define MIN_GAIN	0x40
#define MAX_GAIN	0x3ff7
#define BLACK		64		/* 10 bits */

static const FH_UINT16 regs[][2] = {
	{ 0x3300, 0x03 }, { 0x3422, 0xbf }, { 0x3401, 0x00 }, { 0x3440, 0x01 },
	{ 0x3442, 0x00 }, { 0x3806, 0x00 }, { 0x3908, 0x5f }, { 0x3909, 0x00 },
	{ 0x3929, 0x01 }, { 0x3158, 0x01 }, { 0x3159, 0x01 }, { 0x315a, 0x01 },
	{ 0x315b, 0x01 }, { 0x35b3, 0x15 }, { 0x3148, 0x64 }, { 0x3031, 0x00 },
	{ 0x3118, 0x01 }, { 0x3119, 0x06 }, { 0x3670, 0x00 }, { 0x3679, 0x02 },
	{ 0x3330, 0x00 }, { 0x320e, 0x02 }, { 0x3804, 0x10 }, { 0x35a1, 0x06 },
	{ 0x35a8, 0x06 }, { 0x35a9, 0x06 }, { 0x35aa, 0x06 }, { 0x35ab, 0x06 },
	{ 0x35ac, 0x06 }, { 0x35ad, 0x06 }, { 0x35ae, 0x07 }, { 0x35af, 0x07 },
	{ 0x333b, 0x01 }, { 0x3338, 0x08 }, { 0x3339, 0x00 }, { 0x3144, 0x20 },
	{ 0x3030, 0x01 }, { 0x3020, 0x8c }, { 0x3021, 0x0a }, { 0x3024, 0xd0 },
	{ 0x3025, 0x02 }, { 0x3038, 0x06 }, { 0x3039, 0x00 }, { 0x303a, 0x80 },
	{ 0x303b, 0x07 }, { 0x3034, 0x04 }, { 0x3035, 0x00 }, { 0x3036, 0x38 },
	{ 0x3037, 0x04 }, { 0x3908, 0x51 }, { 0x390a, 0x02 }, { 0x3000, 0x00 },
};

static FH_UINT32 frame_lines;
static FH_UINT32 lines = MIN_LINES;
static FH_UINT32 gain = MIN_GAIN;
static FH_UINT32 turned;	/* bit 0 flip, bit 1 mirror */

/* The registers hold where in the frame the exposure begins */
static FH_SINT32 set_intt(FH_UINT32 intt, FH_UINT8 frame)
{
	FH_UINT32 begin;

	(void)frame;
	if (intt < MIN_LINES)
		intt = MIN_LINES;
	if (intt > frame_lines - MARGIN)
		intt = frame_lines - MARGIN;
	lines = intt;
	begin = (frame_lines - intt) * 2;

	return i2c_write16(0x304a, begin >> 16) ||
	       i2c_write16(0x3049, begin >> 8) ||
	       i2c_write16(0x3048, begin) ? -1 : 0;
}

/*
 * U10.6: 256 / (256 - n) up to 32 times, and the digital gain behind it. The
 * step is the last one below the gain asked for, never the one that is it.
 */
static FH_SINT32 set_gain(FH_UINT32 val, FH_UINT8 frame)
{
	FH_UINT32 n, digital;

	(void)frame;
	if (val < MIN_GAIN)
		val = MIN_GAIN;
	if (val > MAX_GAIN)
		val = MAX_GAIN;
	gain = val;
	n = val > 0x800 ? 248 : 255 - 256 * 64 / val;
	if (val == MIN_GAIN)
		n = 0;
	digital = val >> 5 > 0x40 ? val >> 5 : 0x40;

	if (val <= 0x400 && i2c_write16(0x3804, 0x10))
		return -1;
	if (val >= 0x800 && i2c_write16(0x3804, 0x15))
		return -1;
	return i2c_write16(0x3154, n) || i2c_write16(0x314d, digital >> 8) ||
	       i2c_write16(0x314c, digital) ? -1 : 0;
}

static FH_SINT32 set_frame_height(FH_UINT32 total)
{
	if (total < LINES)
		total = LINES;
	if (total > MAX_LINES)
		total = MAX_LINES;
	frame_lines = total;

	/* The exposure is counted from the frame's end */
	return i2c_write16(0x3021, total * 2 >> 8) ||
	       i2c_write16(0x3020, total * 2) || set_intt(lines, 0) ? -1 : 0;
}

static FH_SINT32 set_flipmirror(FH_UINT32 stat)
{
	int val = i2c_read16(0x3028);

	if (val < 0)
		return -1;
	turned = stat & 3;

	return i2c_write16(0x3028, (val & 0xfc) | turned >> 1 |
			   (turned & 1) << 1);
}

static FH_SINT32 get_flipmirror(FH_UINT32 *stat)
{
	*stat = turned;
	return 0;
}

static FH_SINT32 is_connected(void)
{
	int id = i2c_read16(0x307a);

	return (id == 0x02 || id == 0x20) && i2c_read16(0x3138) == 0x03;
}

static FH_SINT32 init(FH_VOID)
{
	static const unsigned char addrs[] = { 0x35, 0x36 };
	unsigned int i;

	if (mipi_sensor_clock(24000000))
		return -1;
	usleep(10000);
	for (i = 0; i < sizeof(addrs); i++) {
		if (i2c_open(addrs[i]))
			return -1;
		if (is_connected())
			return 0;
	}
	i2c_close();
	return -1;
}

static FH_VOID reset(FH_VOID)
{
}

static FH_SINT32 deinit(FH_VOID)
{
	i2c_close();
	return 0;
}

static FH_SINT32 kick(FH_VOID)
{
	return 0;
}

static FH_SINT32 set_sns_fmt(int fmt)
{
	struct mipi_conf mipi = {
		.frq_range = R_800_849,
		.sensor_mode = NON_WDR,
		.raw_type = RAW10,
		.lane_num = 1,
	};
	unsigned int i;

	if (fmt != FORMAT_1080P25)
		return FH_ERR_ISP_NO_SUPPORT_FORMAT;

	mipi_init(&mipi);
	for (i = 0; i < sizeof(regs) / sizeof(regs[0]); i++)
		if (i2c_write16(regs[i][0], regs[i][1]))
			return -1;
	usleep(10000);
	return i2c_write16(0x3141, 0x01) || set_frame_height(LINES) ||
	       set_gain(gain, 0) || set_flipmirror(turned) ? -1 : 0;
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
	vi->u16FrameRate = FPS;
	vi->enBayerType = BAYER_RGGB;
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

static FH_SINT32 get_ae_default(Sensor_AE_Default_S *ae)
{
	ae->minIntt = MIN_LINES;
	ae->maxIntt = LINES - AE_MARGIN;
	ae->minAGain = MIN_GAIN;
	ae->maxAGain = MAX_GAIN;
	ae->fullLineStd = LINES;
	ae->MinRstLine = AE_MARGIN;
	return 0;
}

static FH_SINT32 get_ae_info(Sensor_AE_INFO_S *ae)
{
	ae->currIntt = lines;
	ae->currAGain = gain;
	ae->currHsf = LINES * FPS;
	ae->currFrameH = frame_lines;
	return 0;
}

static FH_SINT32 as_it_is(FH_UINT32 *val)
{
	(void)val;
	return 0;
}

static FH_SINT32 common_if(unsigned int cmd, ISP_SENSOR_COMMON_CMD_DATA0 *data0,
			   ISP_SENSOR_COMMON_CMD_DATA1 *data1)
{
	(void)data1;
	if (cmd != CMD_GET_BLC_VALUE)
		return -1;
	data0->blc_param_cfg.blc_value = BLACK;
	return 0;
}

/* By set_flipmirror's value */
static FH_UINT32 *mirror_flip_bayer(void)
{
	static FH_UINT32 bayer[4] = {
		BAYER_RGGB, BAYER_GBRG, BAYER_GRBG, BAYER_BGGR,
	};

	return bayer;
}

static struct isp_sensor_if cv2003 = {
	.name = "cv2003_mipi",
	.get_vi_attr = get_vi_attr,
	.set_flipmirror = set_flipmirror,
	.get_flipmirror = get_flipmirror,
	.init = init,
	.reset = reset,
	.deinit = deinit,
	.set_sns_fmt = set_sns_fmt,
	.kick = kick,
	.set_sns_reg = set_sns_reg,
	.get_sns_reg = get_sns_reg,
	.common_if = common_if,
	.get_sns_ae_default = get_ae_default,
	.get_sns_ae_info = get_ae_info,
	.set_sns_intt = set_intt,
	.calc_sns_valid_intt = as_it_is,
	.set_sns_gain = set_gain,
	.calc_sns_valid_gain = as_it_is,
	.set_sns_frame_height = set_frame_height,
	.get_sensor_mirror_flip_bayer_format = mirror_flip_bayer,
	.is_sensor_connect = is_connected,
};

/* NULL when the camera has another sensor */
EXPORT struct isp_sensor_if *Sensor_Create(void)
{
	if (init())
		return NULL;
	i2c_close();
	return &cv2003;
}

EXPORT FH_VOID Sensor_Destroy(struct isp_sensor_if *s_if)
{
	(void)s_if;
}
