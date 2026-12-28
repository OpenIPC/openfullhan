// SPDX-License-Identifier: GPL-2.0-only
/*
 * The interface of the SDK's sensor libraries, for what sensor.h describes
 *
 * Copyright (C) 2026 OpenIPC
 */
#include <string.h>
#include <unistd.h>

#include "../fh8626v100/i2c.h"
#include "isp/isp_func_def.h"
#include "isp/isp_sensor_if.h"
#include "mipi/mipi_clock.h"
#include "sensor.h"

#define EXPORT __attribute__((visibility("default")))

static const struct sensor_mode *mode;
static FH_UINT32 frame_lines;
static FH_UINT32 lines;
static FH_UINT32 gain;
static FH_UINT32 turned;
static int (*found_id)(void);
static int found;

int sensor_write16(unsigned int reg, unsigned int val)
{
	return i2c_write16(reg, val);
}

int sensor_read16(unsigned int reg)
{
	return i2c_read16(reg);
}

int sensor_write8(unsigned int reg, unsigned int val)
{
	return i2c_write(reg, val);
}

int sensor_read8(unsigned int reg)
{
	return i2c_read(reg);
}

static void leave(void)
{
	i2c_close();
	found_id = NULL;
}

int sensor_find(unsigned int addr, int (*read_id)(void), int id)
{
	if (i2c_open(addr))
		return -1;
	if (read_id() == id) {
		found_id = read_id;
		found = id;
		return 0;
	}
	leave();
	return -1;
}

static FH_UINT32 limit(FH_UINT32 val, FH_UINT32 min, FH_UINT32 max)
{
	return val < min ? min : val > max ? max : val;
}

static FH_SINT32 set_intt(FH_UINT32 intt, FH_UINT8 frame)
{
	(void)frame;
	lines = limit(intt, sensor.min_intt, frame_lines - sensor.margin);

	return sensor.write_intt(lines);
}

static FH_SINT32 set_gain(FH_UINT32 val, FH_UINT8 frame)
{
	(void)frame;
	gain = limit(val, sensor.min_gain, sensor.max_gain);

	return sensor.write_gain(gain);
}

/* A shorter picture has the exposure cut first */
static FH_SINT32 set_frame_height(FH_UINT32 total)
{
	if (!mode)
		return FH_ERR_ISP_NO_SUPPORT_FORMAT;
	frame_lines = limit(total, mode->lines, sensor.max_lines);
	if (lines > frame_lines - sensor.margin && set_intt(lines, 0))
		return -1;

	return sensor.write_frame(frame_lines);
}

static FH_SINT32 set_flipmirror(FH_UINT32 stat)
{
	turned = stat & 3;

	return sensor.write_turn(turned);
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
	usleep(10000);
	return sensor.find();
}

static FH_VOID reset(FH_VOID)
{
}

static FH_SINT32 deinit(FH_VOID)
{
	sensor.stream(0);
	leave();
	return 0;
}

static FH_SINT32 kick(FH_VOID)
{
	return sensor.stream(1);
}

static FH_SINT32 set_sns_fmt(int format)
{
	struct mipi_conf mipi = {
		.frq_range = sensor.rate,
		.sensor_mode = NON_WDR,
		.raw_type = RAW10,
		.lane_num = sensor.lanes,
	};
	const struct sensor_mode *m = sensor.modes;

	while (m->fps && m->format != format)
		m++;
	if (!m->fps)
		return FH_ERR_ISP_NO_SUPPORT_FORMAT;
	mode = m;

	mipi_init(&mipi);
	if (sensor.write_mode() || set_frame_height(m->lines) ||
	    set_intt(lines, 0) || set_gain(gain, 0) || set_flipmirror(turned))
		return -1;
	if (sensor.start_us)
		usleep(sensor.start_us);

	return sensor.stream(1);
}

static FH_SINT32 get_vi_attr(ISP_VI_ATTR_S *vi)
{
	if (!vi)
		return FH_ERR_NULL_POINTER;
	if (!mode)
		return FH_ERR_ISP_NO_SUPPORT_FORMAT;
	memset(vi, 0, sizeof(*vi));
	vi->u16WndWidth = sensor.width;
	vi->u16WndHeight = frame_lines;
	vi->u16InputWidth = vi->u16PicWidth = sensor.width;
	vi->u16InputHeight = vi->u16PicHeight = sensor.height;
	vi->u16FrameRate = mode->fps;
	vi->enBayerType = sensor.bayer[0];
	return 0;
}

static FH_SINT32 set_sns_reg(FH_UINT16 addr, FH_UINT16 data)
{
	return sensor.write(addr, data);
}

static FH_SINT32 get_sns_reg(FH_UINT16 addr, FH_UINT16 *data)
{
	int val = sensor.read(addr);

	*data = val;
	return val < 0 ? -1 : 0;
}

static FH_SINT32 get_ae_default(Sensor_AE_Default_S *ae)
{
	if (!mode)
		return FH_ERR_ISP_NO_SUPPORT_FORMAT;
	ae->minIntt = sensor.min_intt;
	ae->maxIntt = mode->lines - sensor.margin;
	ae->minAGain = sensor.min_gain;
	ae->maxAGain = sensor.max_gain;
	ae->fullLineStd = mode->lines;
	ae->MinRstLine = sensor.margin;
	return 0;
}

static FH_SINT32 get_ae_info(Sensor_AE_INFO_S *ae)
{
	if (!mode)
		return FH_ERR_ISP_NO_SUPPORT_FORMAT;
	ae->currIntt = lines;
	ae->currAGain = gain;
	ae->currHsf = mode->lines * mode->fps;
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
	data0->blc_param_cfg.blc_value = sensor.black;
	return 0;
}

static FH_UINT32 *mirror_flip_bayer(void)
{
	static FH_UINT32 bayer[4];
	int i;

	for (i = 0; i < 4; i++)
		bayer[i] = sensor.bayer[i];

	return bayer;
}

/* Without a word to the clock: that would reset it */
static FH_SINT32 is_connected(void)
{
	return found_id ? found_id() == found : !sensor.find();
}

static struct isp_sensor_if sensor_if = {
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
	leave();
	sensor_if.name = (FH_CHAR *)sensor.name;
	return &sensor_if;
}

EXPORT FH_VOID Sensor_Destroy(struct isp_sensor_if *s_if)
{
	(void)s_if;
}
