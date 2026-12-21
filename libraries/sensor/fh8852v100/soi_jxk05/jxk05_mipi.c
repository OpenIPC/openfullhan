#include "clock_ops.h"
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

extern unsigned int NAME(ImageParam)[4], NAME(contrast)[12],
        NAME(saturation)[12], NAME(sharpness)[12],
        NAME(MirrorFlipBayerFormat)[4], NAME(AwbGain)[4][3],
        NAME(LtmMapping00)[128], NAME(LtmMapping01)[128],
        NAME(LtmMapping02)[128], NAME(LtmMapping03)[128],
        NAME(LtmMapping04)[128], NAME(LtmMapping05)[128],
        NAME(LtmMapping06)[128], NAME(LtmMapping07)[128],
        NAME(LtmMapping08)[128], NAME(LtmMapping09)[128],
        NAME(LtmMapping10)[128];

static FH_UINT32 sensor_fmt;
static FH_UINT32 frame_lines = FRAM_H_500WP15;
static FH_UINT32 m_gain = 0x40;
static FH_UINT32 l_intt = 0x100;

static int fmt_fps(FH_UINT32 format) {
    switch (format) {
        case FORMAT_500WP20: return 20;
        case FORMAT_500WP15: return 15;
        case FORMAT_500W12P5: return 12;
    }
    return 15;
}

static int GetSensorViAttr(ISP_VI_ATTR_S *vi_attr) {
    if (!vi_attr) return FH_ERR_NULL_POINTER;
    if (!fmt_fps(sensor_fmt)) return FH_ERR_ISP_NO_SUPPORT_FORMAT;
    vi_attr->u16WndWidth = FRAM_W_500WP15;
    vi_attr->u16WndHeight = frame_lines;
    vi_attr->u16InputWidth = ACTIVE_W_500WP15;
    vi_attr->u16InputHeight = ACTIVE_H_500WP15;
    vi_attr->u16PicWidth = ACTIVE_W_500WP15;
    vi_attr->u16PicHeight = ACTIVE_H_500WP15;
    vi_attr->u16OffsetX = 0;
    vi_attr->u16OffsetY = 0;
    vi_attr->enBayerType = BAYER_RGGB;
    return 0;
}

static void SensorReset(void) {}

static int GetSensorGain(FH_UINT32 *u32Gain) {
    *u32Gain = m_gain;
    return 0;
}

static int SetSensorGain(FH_UINT32 gain) {
    if (gain < 0x40) gain = 0x40;
    FH_UINT32 real_gain = gain >> 2;
    FH_UINT32 integer = real_gain >> 4;
    FH_UINT32 fine;
    FH_UINT8 i = 0;
    while (integer >>= 1) i++;
    fine = (real_gain >> i) - 0x10;
    Sensor_Write(0x00, ((i & 0x7) << 4) | (fine & 0xf));
    m_gain = (((fine + 0x10) << (i & 0x7)) << 2);
    return 0;
}

static int GetSensorIntt(FH_UINT32 *intt) {
    *intt = l_intt;
    return 0;
}

static int SetSensorIntt(FH_UINT32 intt) {
    if (intt < 4) intt = 4;
    if (intt > frame_lines - 4) intt = frame_lines - 4;
    l_intt = intt;
    Sensor_Write(0x02, (intt >> 8) & 0xff);
    Sensor_Write(0x01, intt & 0xff);
    return 0;
}

static int SetExposureRatio(FH_UINT32 r) { return 0; }
static int GetExposureRatio(FH_UINT32 *r) { *r = 16; return 0; }
static int SetSensorFrameHeight(FH_UINT32 m) { return 0; }

static int Sensor_Init(void) {
    SensorDevice_Init(JXK05_I2C_ADDR, 0);
    return 0;
}

static int Sensor_DeInit(void) {
    return SensorDevice_Close();
}

static void SetSensorMipiCfg(void) {
    struct mipi_conf config;
    memset(&config, 0, sizeof(config));
    config.frq_range = R_360_399;
    config.sensor_mode = 0;
    config.raw_type = RAW10;
    config.lane_num = 4;
    mipi_init(&config);
}

static int SetSensorFmt(int format) {
    const int n = sizeof(Sensor_Cfg_JXK05_MIPI) / sizeof(Sensor_Cfg_JXK05_MIPI[0]) / 2;
    int fps = fmt_fps(format);
    int i;
    if (!fps) return FH_ERR_ISP_NO_SUPPORT_FORMAT;
    sensor_fmt = format;
    frame_lines = FRAM_H_500WP15 * 15 / fps;
    SetSensorMipiCfg();
    Sensor_Write(Sensor_Cfg_JXK05_MIPI[0], Sensor_Cfg_JXK05_MIPI[1]);
    usleep(10000);
    for (i = 1; i < n; i++)
        Sensor_Write(Sensor_Cfg_JXK05_MIPI[2 * i], Sensor_Cfg_JXK05_MIPI[2 * i + 1]);
    Sensor_Write(0x23, (frame_lines >> 8) & 0xff);
    Sensor_Write(0x22, frame_lines & 0xff);
    SetSensorIntt(frame_lines - 16);
    SetSensorGain(0x40);
    usleep(10000);
    return 0;
}

static int Sensor_Kick(void) {
    Sensor_Write(0x12, 0x00);
    return 0;
}

static int GetSensorAttribute(char *name, FH_UINT32 *val) { return -1; }
static int SetSensorReg(unsigned short addr, unsigned short data) { Sensor_Write(addr, data); return 0; }
static int GetSensorReg(unsigned short addr, unsigned short *data) { *data = Sensor_Read(addr); return 0; }

static int SetSensorFlipMirror(FH_UINT32 stat) {
    FH_UINT32 tmp = Sensor_Read(0x12);
    FH_UINT32 mirror = (stat >> 1) & 1;
    FH_UINT32 flip = stat & 1;
    Sensor_Write(0x12, (tmp & 0xffcf) | (mirror << 5) | (flip << 4));
    return 0;
}

static int GetSensorFlipMirror(FH_UINT32 *stat) {
    FH_UINT32 tmp = Sensor_Read(0x12);
    *stat = (tmp >> 4) & 0x3;
    return 0;
}

int GetViMode(int *vi_mode) { *vi_mode = 5; return 0; }
FH_UINT32 *NAME(GetDefaultParam)() { return NAME(ImageParam); }
FH_UINT32 *NAME(GetContrast)() { return NAME(contrast); }
FH_UINT32 *NAME(GetSaturation)() { return NAME(saturation); }
FH_UINT32 *NAME(GetSharpness)() { return NAME(sharpness); }
FH_UINT32 NAME(*GetMirrorFlipBayerFormat)() { return NAME(MirrorFlipBayerFormat); }
FH_UINT32 *NAME(GetSensorAwbGain)(int idx) { return NAME(AwbGain)[idx]; }
FH_UINT32 *NAME(GetSensorLtmCurve)(int idx) {
    static unsigned int *const c[] = {
        NAME(LtmMapping00), NAME(LtmMapping01), NAME(LtmMapping02),
        NAME(LtmMapping03), NAME(LtmMapping04), NAME(LtmMapping05),
        NAME(LtmMapping06), NAME(LtmMapping07), NAME(LtmMapping08),
        NAME(LtmMapping09), NAME(LtmMapping10),
    };
    return c[(idx >= 0 && idx < 11) ? idx : 0];
}

#define SENSOR_JXK05_MIPI "jxk05_mipi"
struct isp_sensor_if jxk05_mipi;

struct isp_sensor_if *NAME(Sensor_Create)() {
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

void NAME(Sensor_Destory)(struct isp_sensor_if *s_if) {
    memset(&jxk05_mipi, 0, sizeof(struct isp_sensor_if));
}
void NAME(Sensor_Destroy)(struct isp_sensor_if *s_if) {
    NAME(Sensor_Destory)(s_if);
}
