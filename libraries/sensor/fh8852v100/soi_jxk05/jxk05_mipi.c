/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * SOI JX-K05 for the FH885x V100 ISP (FH8852, FH8856), on the interface of
 * the SDK's sensor-build drivers (../soi_jxf22). Where a value comes from
 * the stock driver (jxk05_mipi.h names it), its behaviour is followed.
 */

#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fh_defs.h"
#include "isp_func_def.h"

#include "isp_sensor_if.h"
#include "sensor_ops.h"

#include "isp_enum.h"
#include "jxk05_mipi.h"
#include "mipi_ctrl.h"

/* Not in the V100 SDK's enum; the stock driver takes it for 25 fps. */
#ifndef FORMAT_500WP25
#define FORMAT_500WP25		0x0703
#endif

extern unsigned int NAME(ImageParam)[4], NAME(contrast)[12],
	NAME(saturation)[12], NAME(sharpness)[12],
	NAME(MirrorFlipBayerFormat)[4], NAME(AwbGain)[4][3],
	NAME(LtmMapping00)[128], NAME(LtmMapping01)[128],
	NAME(LtmMapping02)[128], NAME(LtmMapping03)[128],
	NAME(LtmMapping04)[128], NAME(LtmMapping05)[128],
	NAME(LtmMapping06)[128], NAME(LtmMapping07)[128],
	NAME(LtmMapping08)[128], NAME(LtmMapping09)[128],
	NAME(LtmMapping10)[128];

static FH_UINT32 line_len = HTS_500WP25;
static FH_UINT32 frame_lines = FRAM_H_500W;	/* the mode's frame */
static FH_UINT32 vts = FRAM_H_500W;		/* as written, slow shutter included */
static FH_UINT32 m_gain = 0x40;
static FH_UINT32 l_intt = 0x100;
static int low_gain = -1;			/* analog setting written: 1 low, 0 high */
static FH_UINT32 orient;			/* 0x12 bits 5:4, as last asked for */

/*
 * Twice the frame rate, so that 12.5 fps stays whole. Any other format gets
 * 15 fps, as the first version of this driver gave every format.
 */
static int fmt_fps2(FH_UINT32 format)
{
	switch (format) {
	case FORMAT_500WP25:
		return 50;
	case FORMAT_500WP20:
		return 40;
	case FORMAT_500W12P5:
		return 25;
	}
	return 30;
}

static int GetSensorViAttr(ISP_VI_ATTR_S *vi_attr)
{
	if (!vi_attr)
		return FH_ERR_NULL_POINTER;
	vi_attr->u16WndWidth = HTS_TO_FRAM_W(line_len);
	vi_attr->u16WndHeight = frame_lines;
	vi_attr->u16InputWidth = ACTIVE_W_500W;
	vi_attr->u16InputHeight = ACTIVE_H_500W;
	vi_attr->u16PicWidth = ACTIVE_W_500W;
	vi_attr->u16PicHeight = ACTIVE_H_500W;
	vi_attr->u16OffsetX = 0;
	vi_attr->u16OffsetY = 0;
	vi_attr->enBayerType = BAYER_RGGB;
	return 0;
}

static void SensorReset(void)
{
}

static int GetSensorGain(FH_UINT32 *u32Gain)
{
	*u32Gain = m_gain;
	return 0;
}

/*
 * The stock driver retunes two analog registers with the gain: at 4x and
 * below (0x00 <= 0x20) 0x6a = 0x3c and 0x39 = 0x41, above it 0x4c and 0x71,
 * the values the start-up list leaves.
 */
static void SetAnalogForGain(FH_UINT32 reg)
{
	int low = reg <= 0x20;

	if (low == low_gain)
		return;
	Sensor_Write(0x6a, low ? 0x3c : 0x4c);
	Sensor_Write(0x39, low ? 0x41 : 0x71);
	low_gain = low;
}

/* 0x00: bits 6:4 a power-of-two step, bits 3:0 sixteenths above it. */
static int SetSensorGain(FH_UINT32 gain)
{
	FH_UINT32 real_gain, integer, fine, reg;
	FH_UINT8 i = 0;

	if (gain < 0x40)
		gain = 0x40;
	real_gain = gain >> 2;
	integer = real_gain >> 4;
	while (integer >>= 1)
		i++;
	fine = (real_gain >> i) - 0x10;
	reg = ((i & 0x7) << 4) | (fine & 0xf);
	Sensor_Write(0x00, reg);
	SetAnalogForGain(reg);
	m_gain = ((fine + 0x10) << (i & 0x7)) << 2;
	return 0;
}

static int GetSensorIntt(FH_UINT32 *intt)
{
	*intt = l_intt;
	return 0;
}

static int SetSensorIntt(FH_UINT32 intt)
{
	if (intt < 4)
		intt = 4;
	if (intt > vts - 4)
		intt = vts - 4;
	l_intt = intt;
	Sensor_Write(0x02, (intt >> 8) & 0xff);
	Sensor_Write(0x01, intt & 0xff);
	return 0;
}

static int SetExposureRatio(FH_UINT32 r)
{
	return 0;
}

static int GetExposureRatio(FH_UINT32 *r)
{
	*r = 16;
	return 0;
}

/* A shorter frame first brings the shutter inside it. */
static void WriteFrameLength(FH_UINT32 lines)
{
	if (lines > 0xffff)
		lines = 0xffff;
	vts = lines;
	if (l_intt > vts - 4)
		SetSensorIntt(l_intt);
	Sensor_Write(0x23, (lines >> 8) & 0xff);
	Sensor_Write(0x22, lines & 0xff);
}

/*
 * Slow shutter. The JX-K05 does not lengthen its frame for a long shutter,
 * so, as the stock driver does, the frame is the mode's times the multiple
 * the ISP asks for.
 */
static int SetSensorFrameHeight(FH_UINT32 multiple)
{
	if (multiple < 1)
		multiple = 1;
	WriteFrameLength(frame_lines * multiple);
	return 0;
}

static int Sensor_Init(void)
{
	SensorDevice_Init(JXK05_I2C_ADDR, 0);
	return 0;
}

static int Sensor_DeInit(void)
{
	return SensorDevice_Close();
}

/* The stock driver's, set in its init: 400-449 Mbit/s, long-frame VC 255. */
static void SetSensorMipiCfg(void)
{
	struct mipi_conf config;

	memset(&config, 0, sizeof(config));
	config.frq_range = R_400_449;
	config.sensor_mode = 0;
	config.raw_type = RAW10;
	config.lf_vc_id = 255;
	config.sf_vc_id = 0;
	config.lane_num = 4;
	mipi_init(&config);
}

/*
 * 25 fps is the stock 25 fps list as it is. 20 fps and below take the stock
 * 20 fps line length and, below 20, a longer frame: 2000 x 20 / fps lines.
 */
static int SetSensorFmt(int format)
{
	const int n = sizeof(Sensor_Cfg_JXK05_MIPI) /
		      sizeof(Sensor_Cfg_JXK05_MIPI[0]) / 2;
	int fps2 = fmt_fps2(format);
	int i;

	if (fps2 == 50) {
		line_len = HTS_500WP25;
		frame_lines = FRAM_H_500W;
	} else {
		line_len = HTS_500WP20;
		frame_lines = FRAM_H_500W * 40 / fps2;
	}
	low_gain = -1;

	SetSensorMipiCfg();
	/*
	 * The list opens with standby (0x12 = 0x40) and ends by leaving it
	 * (0x12 = 0x00); both keep the orientation.
	 */
	Sensor_Write(Sensor_Cfg_JXK05_MIPI[0], Sensor_Cfg_JXK05_MIPI[1] | orient);
	usleep(10000);
	for (i = 1; i < n - 1; i++)
		Sensor_Write(Sensor_Cfg_JXK05_MIPI[2 * i],
			     Sensor_Cfg_JXK05_MIPI[2 * i + 1]);
	Sensor_Write(0x21, (line_len >> 8) & 0xff);
	Sensor_Write(0x20, line_len & 0xff);
	WriteFrameLength(frame_lines);
	SetSensorIntt(frame_lines - 16);
	SetSensorGain(0x40);
	Sensor_Write(Sensor_Cfg_JXK05_MIPI[2 * (n - 1)],
		     Sensor_Cfg_JXK05_MIPI[2 * (n - 1) + 1] | orient);
	usleep(10000);
	return 0;
}

/*
 * API_ISP_SensorKick() fails with -1 when this is unset (../galaxycore_gc4653).
 * The list has already left standby; this says so again. 0x12 is written
 * from what was asked for, not read back: a failed read gives 0xffff.
 */
static int Sensor_Kick(void)
{
	Sensor_Write(0x12, orient);
	return 0;
}

static int GetSensorAttribute(char *name, FH_UINT32 *val)
{
	return -1;
}

static int SetSensorReg(unsigned short addr, unsigned short data)
{
	Sensor_Write(addr, data);
	return 0;
}

static int GetSensorReg(unsigned short addr, unsigned short *data)
{
	*data = Sensor_Read(addr);
	return 0;
}

/* 0x12: bit 5 mirror, bit 4 flip; the Bayer order stays RGGB. */
static int SetSensorFlipMirror(FH_UINT32 stat)
{
	FH_UINT32 mirror = (stat >> 1) & 1;
	FH_UINT32 flip = stat & 1;

	orient = (mirror << 5) | (flip << 4);
	Sensor_Write(0x12, orient);
	return 0;
}

static int GetSensorFlipMirror(FH_UINT32 *stat)
{
	FH_UINT32 tmp = Sensor_Read(0x12);

	if (tmp > 0xff)
		tmp = orient;
	*stat = (tmp >> 4) & 0x3;
	return 0;
}

int GetViMode(int *vi_mode)
{
	*vi_mode = 5;
	return 0;
}

FH_UINT32 *NAME(GetDefaultParam)()
{
	return NAME(ImageParam);
}

FH_UINT32 *NAME(GetContrast)()
{
	return NAME(contrast);
}

FH_UINT32 *NAME(GetSaturation)()
{
	return NAME(saturation);
}

FH_UINT32 *NAME(GetSharpness)()
{
	return NAME(sharpness);
}

FH_UINT32 *NAME(GetMirrorFlipBayerFormat)()
{
	return NAME(MirrorFlipBayerFormat);
}

FH_UINT32 *NAME(GetSensorAwbGain)(int idx)
{
	return NAME(AwbGain)[idx];
}

FH_UINT32 *NAME(GetSensorLtmCurve)(int idx)
{
	static unsigned int *const c[] = {
		NAME(LtmMapping00), NAME(LtmMapping01), NAME(LtmMapping02),
		NAME(LtmMapping03), NAME(LtmMapping04), NAME(LtmMapping05),
		NAME(LtmMapping06), NAME(LtmMapping07), NAME(LtmMapping08),
		NAME(LtmMapping09), NAME(LtmMapping10),
	};

	return c[(idx >= 0 && idx < 11) ? idx : 0];
}

#if MULTI_SENSOR
static int Sensor_Isconnect(void)
{
	unsigned short id;

	SensorDevice_Init(JXK05_I2C_ADDR, 0);
	id = (Sensor_Read(0x0a) << 8) | Sensor_Read(0x0b);
	SensorDevice_Close();
	return id == JXK05_CHIP_ID;
}
#endif

#define SENSOR_JXK05_MIPI "jxk05_mipi"
struct isp_sensor_if jxk05_mipi;

struct isp_sensor_if *NAME(Sensor_Create)()
{
#if MULTI_SENSOR
	if (!Sensor_Isconnect())
		return 0;
#endif
	memset(&jxk05_mipi, 0, sizeof(struct isp_sensor_if));
	jxk05_mipi.name = SENSOR_JXK05_MIPI;
	jxk05_mipi.init = Sensor_Init;
	jxk05_mipi.get_vi_attr = GetSensorViAttr;
	jxk05_mipi.set_sns_fmt = SetSensorFmt;
	jxk05_mipi.kick = Sensor_Kick;
	jxk05_mipi.get_vi_mode = GetViMode;
	jxk05_mipi.set_gain = SetSensorGain;
	jxk05_mipi.get_gain = GetSensorGain;
	jxk05_mipi.reset = SensorReset;
	jxk05_mipi.get_intt = GetSensorIntt;
	jxk05_mipi.set_intt = SetSensorIntt;
	jxk05_mipi.set_sns_reg = SetSensorReg;
	jxk05_mipi.set_frame_height = SetSensorFrameHeight;
	jxk05_mipi.set_flipmirror = SetSensorFlipMirror;
	jxk05_mipi.get_flipmirror = GetSensorFlipMirror;
	jxk05_mipi.set_exposure_ratio = SetExposureRatio;
	jxk05_mipi.get_exposure_ratio = GetExposureRatio;
	jxk05_mipi.get_sensor_attribute = GetSensorAttribute;
	jxk05_mipi.get_sns_reg = GetSensorReg;
	jxk05_mipi.deinit = Sensor_DeInit;
	return &jxk05_mipi;
}

/* "Destory" is the SDK's spelling of the symbol the ISP looks up. */
void NAME(Sensor_Destory)(struct isp_sensor_if *s_if)
{
	memset(&jxk05_mipi, 0, sizeof(struct isp_sensor_if));
}

void NAME(Sensor_Destroy)(struct isp_sensor_if *s_if)
{
	NAME(Sensor_Destory)(s_if);
}
