// SPDX-License-Identifier: GPL-3.0-only
/*
 * MIS4001, 2560x1440 MIPI 2-lane RAW10, for the FH885x V200 ISP.
 *
 * The register lists, picture attributes and ISP presets in mis4001_mipi.h are
 * those of the library in the Tuya F1602-D2's stock firmware. The code is
 * written here and keeps that library's behaviour, with the changes the
 * comments below mark: the orientation, which that library could leave in a
 * magenta picture (OpenIPC/majestic#416), and smaller faults.
 */

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "isp/isp_sensor_if.h"
#include "isp_ext/mipi_api.h"
#include "sensor_ops.h"
#include "clock_ops.h"

#include "mis4001_mipi.h"

#define SENSOR_NAME "mis4001_mipi"

/* The chip ID in 0x3000:0x3001, at 8-bit address 0x60 or 0x62. */
#define MIS4001_ID_HI   0x13
#define MIS4001_ID_LO   0x11
static const FH_UINT16 mis4001_addr8[] = {0x60, 0x62};
#define I2C_MODE_A16D8  2       /* SensorDevice_Init(): 16-bit register, 8-bit data */

#define REG_ID_HI       0x3000
#define REG_ID_LO       0x3001
#define REG_ORIENT      0x3007  /* bit 0 mirror, bit 1 flip */
#define REG_INTT_H      0x3100  /* integration time, lines */
#define REG_INTT_L      0x3101
#define REG_AGAIN       0x3102  /* analog gain: coarse 6:5, fine 4:0 */
#define REG_VTS_H       0x310c  /* frame length, lines */
#define REG_VTS_L       0x310d
#define REG_HTS_H       0x310e  /* line length */
#define REG_HTS_L       0x310f
#define REG_ROW_START_L 0x3111  /* readout window, low bytes */
#define REG_ROW_END_L   0x3113
#define REG_COL_START_L 0x3115
#define REG_COL_END_L   0x3117

#define MIN_AGAIN       0x40    /* 1x, U.6 */
#define MAX_AGAIN       1008    /* 15.75x: coarse 8x, fine 63/32 */
#define MIN_RST_LINE    5

#define N_MODES ((int)(sizeof(mis4001_modes) / sizeof(mis4001_modes[0])))
#define N_LTM ((FH_UINT32)(sizeof(mis4001_ltm_curve) / sizeof(mis4001_ltm_curve[0])))

/*
 * The Bayer order for each orientation, indexed mirror << 1 | flip, as
 * mis4001_set_flipmirror() moves the readout window. All four checked on the
 * F1602-D2 from a fresh start (OpenIPC/builder#292).
 */
static FH_UINT32 mis4001_bayer[4] = {1, 2, 1, 0};

static struct {
    FH_UINT16 addr8;
    int inited;
    FH_UINT32 lane_num_max;
    FH_UINT32 format;
    int wdr;
    int mode;                   /* index into mis4001_modes, -1 for none */
    FH_UINT32 vts;              /* frame length as set_sns_fmt() read it back */
    FH_UINT32 hsf;              /* lines per second at the mode's own rate */
    FH_UINT32 cur_hsf;          /* lines per second now, with slow shutter */
    FH_UINT32 cur_intt;
    FH_UINT32 cur_again;
    FH_UINT32 exposure_ratio;
    FH_UINT32 max_intt;
    FH_UINT32 full_line_std;
    FH_UINT32 min_rst_line;
    int last_again_reg;         /* the value REG_AGAIN holds, -1 if unknown */
} st = {
    .addr8 = 0x60,
    .mode = -1,
    .exposure_ratio = 0x100,
    .min_rst_line = MIN_RST_LINE,
    .last_again_reg = -1,
};

static int find_mode(void)
{
    int i;

    for (i = 0; i < N_MODES; i++)
        if (mis4001_modes[i].format == st.format &&
            st.lane_num_max >= mis4001_modes[i].lanes)
            return i;
    return -1;
}

/*
 * u16FrameRate is left as the ISP set it: the stock library never wrote it,
 * and that is what has run on the camera. A rate of 12 stands for 12.5 fps.
 *
 * The attributes are those of the format set_sns_fmt() last accepted. The
 * stock library read through a null table here before any format, or after a
 * refused one; this reports that there is none.
 */
static FH_SINT32 mis4001_get_vi_attr(ISP_VI_ATTR_S *vi)
{
    const ISP_VI_ATTR_S *src;

    if (!vi)
        return -3002;
    if (st.mode < 0 || st.mode >= N_MODES)
        return -3005;
    src = mis4001_modes[st.mode].vi;
    vi->u16WndHeight = src->u16WndHeight;
    vi->u16WndWidth = src->u16WndWidth;
    vi->u16InputHeight = src->u16InputHeight;
    vi->u16InputWidth = src->u16InputWidth;
    vi->u16OffsetX = src->u16OffsetX;
    vi->u16OffsetY = src->u16OffsetY;
    vi->u16PicHeight = src->u16PicHeight;
    vi->u16PicWidth = src->u16PicWidth;
    vi->enBayerType = src->enBayerType;
    if (src->u16FrameRate == 12)
        st.hsf = 25 * src->u16WndHeight / 2;
    else
        st.hsf = src->u16FrameRate * src->u16WndHeight;
    return 0;
}

static FH_SINT32 mis4001_set_sns_intt(FH_UINT32 intt, FH_UINT8 fNo)
{
    (void)fNo;
    Sensor_Write(REG_INTT_H, (intt >> 8) & 0xff);
    Sensor_Write(REG_INTT_L, intt & 0xff);
    st.cur_intt = intt;
    return 0;
}

static FH_SINT32 mis4001_calc_sns_valid_intt(FH_UINT32 *intt)
{
    (void)intt;
    return 0;
}

/*
 * The gain in U.6, 1x to 15.75x: the coarse power of two in bits 6:5 of
 * REG_AGAIN and 32 fine steps of it in bits 4:0. The register is written only
 * when the value for it changes, so gains that round to the same step cost no
 * I2C. The stock library compared the requested gain with a byte-wide copy of
 * the last one: after a gain above 255 a request equal to its low byte was
 * skipped and the sensor kept the old gain.
 */
static FH_SINT32 mis4001_set_sns_gain(FH_UINT32 again, FH_UINT8 fNo)
{
    FH_UINT32 g = again;
    unsigned int shift = 0;
    int reg;

    (void)fNo;
    if (g < MIN_AGAIN)
        g = MIN_AGAIN;
    if (g > MAX_AGAIN)
        g = MAX_AGAIN;
    while (shift <= 4 && g > 63) {
        g >>= 1;
        shift++;
    }
    reg = (32 * (shift - 1) + g - 32) & 0xff;
    st.cur_again = g << shift;
    if (reg == st.last_again_reg)
        return 0;
    Sensor_Write(REG_AGAIN, reg);
    st.last_again_reg = reg;
    return 0;
}

static FH_SINT32 mis4001_calc_sns_valid_gain(FH_UINT32 *again)
{
    (void)again;
    return 0;
}

/*
 * Slow shutter: the line length stretched by frameH / VTS and the exposure
 * opened to the frame, as the stock library does it. The frame keeps its VTS
 * lines, each longer, so the line rate the AE is told falls by the same
 * ratio; the stock library went on reporting the mode's own.
 */
static FH_SINT32 mis4001_set_sns_frame_height(FH_UINT32 frameH)
{
    ISP_VI_ATTR_S vi;
    FH_UINT32 hts;

    memset(&vi, 0, sizeof(vi));
    if (mis4001_get_vi_attr(&vi) != 0 || st.vts == 0 || frameH == 0)
        return -1;
    hts = frameH * vi.u16WndWidth / st.vts;
    Sensor_Write(REG_HTS_L, hts & 0xff);
    Sensor_Write(REG_HTS_H, (hts >> 8) & 0xff);
    st.cur_hsf = (FH_UINT32)((unsigned long long)st.hsf * st.vts / frameH);
    mis4001_set_sns_intt(st.vts - MIN_RST_LINE, 0);
    return 0;
}

static FH_SINT32 mis4001_set_exposure_ratio(FH_UINT32 ratio)
{
    st.exposure_ratio = ratio;
    return 0;
}

static FH_SINT32 mis4001_get_exposure_ratio(FH_UINT32 *ratio)
{
    *ratio = 16 * st.cur_intt;
    return 0;
}

static FH_SINT32 mis4001_get_sns_ae_default(Sensor_AE_Default_S *d)
{
    d->minIntt = 1;
    d->maxIntt = st.max_intt;
    d->minAGain = MIN_AGAIN;
    /*
     * The stock library's ceiling, not the sensor's 15.75x: the tuning was
     * made against it, and told the truth the AE settled at about 0.76x the
     * gain and a picture about 15 % darker, well short of either limit
     * (OpenIPC/majestic#416, measured on the F1602-D2).  What reaches the
     * sensor is still capped at MAX_AGAIN by mis4001_set_sns_gain().
     */
    d->maxAGain = 0x7fff;
    d->fullLineStd = st.full_line_std;
    d->MinRstLine = st.min_rst_line;
    return 0;
}

static FH_SINT32 mis4001_get_sns_ae_info(Sensor_AE_INFO_S *info)
{
    info->currIntt = st.cur_intt;
    info->currAGain = st.cur_again;
    info->currHsf = st.cur_hsf ? st.cur_hsf : st.hsf;
    info->currFrameH = st.vts;
    return 0;
}

/*
 * sensor_en_stat: bit 0 flip, bit 1 mirror (isp_sensor_if.h).
 *
 * The readout window moves by a pixel so that each orientation reads out in
 * the Bayer order mis4001_bayer[] gives: a column for mirror alone, a row for
 * mirror with flip. Both windows are written every time, from the orientation
 * asked for, so the result does not depend on the one before.
 *
 * The stock library wrote REG_ORIENT, read it straight back and wrote only one
 * of the two windows, chosen by what it read. When the readback still showed
 * the previous orientation the other window kept a stale offset, and the
 * picture stayed magenta until the next switch (OpenIPC/majestic#416). The
 * four states written here are the ones it reached from a fresh start.
 */
static FH_SINT32 mis4001_set_flipmirror(FH_UINT32 sensor_en_stat)
{
    const int flip = sensor_en_stat & 1;
    const int mirror = (sensor_en_stat >> 1) & 1;

    Sensor_Write(REG_ORIENT, (flip << 1) | mirror);
    Sensor_Write(REG_COL_START_L, (mirror && !flip) ? 0x11 : 0x10);
    Sensor_Write(REG_COL_END_L, (mirror && !flip) ? 0x10 : 0x0f);
    Sensor_Write(REG_ROW_START_L, (mirror && flip) ? 0xfd : 0xfc);
    Sensor_Write(REG_ROW_END_L, (mirror && flip) ? 0x9e : 0x9d);
    return 0;
}

/* Both bits, as isp_sensor_if.h defines them; the stock library returned the
 * flip bit alone. */
static FH_SINT32 mis4001_get_flipmirror(FH_UINT32 *sensor_en_stat)
{
    const FH_UINT16 r = Sensor_Read(REG_ORIENT);

    if (r > 0xff)
        return -1;
    *sensor_en_stat = ((r >> 1) & 1) | ((r & 1) << 1);
    return 0;
}

static FH_UINT32 *mis4001_get_mirror_flip_bayer_format(void)
{
    return mis4001_bayer;
}

static FH_SINT32 mis4001_is_sensor_connect(void)
{
    size_t i;

    for (i = 0; i < sizeof(mis4001_addr8) / sizeof(mis4001_addr8[0]); i++) {
        FH_UINT16 hi, lo;

        SensorDevice_Init(mis4001_addr8[i] >> 1, I2C_MODE_A16D8);
        hi = Sensor_Read(REG_ID_HI);
        lo = Sensor_Read(REG_ID_LO);
        SensorDevice_Close();
        if (hi == MIS4001_ID_HI && lo == MIS4001_ID_LO) {
            st.addr8 = mis4001_addr8[i];
            return 1;
        }
    }
    return 0;
}

static FH_VOID mis4001_reset(FH_VOID)
{
}

/*
 * The stock library probed before setting the sensor clock, ignored all three
 * results and went on at 0x60 when no MIS4001 answered. This sets the clock
 * first, so the probe does not depend on someone else having set it, and
 * fails when anything does, so the ISP reports the sensor missing rather than
 * streaming from registers nobody wrote.
 */
static FH_SINT32 mis4001_init(FH_VOID)
{
    st.inited = 0;
    if (set_clk_rate(cis_clk, 24000000) != 0)
        return -1;
    if (!mis4001_is_sensor_connect()) {
        fprintf(stderr, SENSOR_NAME ": no MIS4001 at 0x60 or 0x62\n");
        return -1;
    }
    if (SensorDevice_Init(st.addr8 >> 1, I2C_MODE_A16D8) != 0)
        return -1;
    mis4001_reset();
    st.inited = 1;
    return 0;
}

static FH_SINT32 mis4001_deinit(FH_VOID)
{
    mis4001_reset();
    st.inited = 0;
    return SensorDevice_Close();
}

static FH_SINT32 mis4001_set_lane_num_max(FH_UINT32 lane_num_max)
{
    st.lane_num_max = lane_num_max;
    return 0;
}

static FH_SINT32 mis4001_set_sns_fmt(int format)
{
    const struct mis4001_mode *m;
    struct mipi_conf conf;
    FH_UINT32 i;

    st.format = format;
    st.wdr = (format >> 16) & 1;
    st.mode = -1;
    st.cur_hsf = 0;
    if (!st.inited)
        return -1;
    st.mode = find_mode();
    if (st.mode < 0)
        return -3005;
    m = &mis4001_modes[st.mode];

    memset(&conf, 0, sizeof(conf));
    conf.frq_range = m->frq_range;
    conf.sensor_mode = NON_WDR;
    conf.raw_type = RAW10;
    conf.lf_vc_id = 0;
    conf.sf_vc_id = st.wdr;
    conf.lane_num = m->lanes;
    mipi_init(&conf);

    for (i = 0; i < m->count; i++)
        Sensor_Write(m->regs[i].addr, m->regs[i].val);
    usleep(10000);

    st.vts = (Sensor_Read(REG_VTS_H) << 8) | Sensor_Read(REG_VTS_L);
    st.full_line_std = st.vts;
    st.min_rst_line = st.wdr ? st.vts / 7 + MIN_RST_LINE : MIN_RST_LINE;
    st.max_intt = st.vts - st.min_rst_line;
    mis4001_set_sns_intt(st.max_intt, 0);
    mis4001_set_exposure_ratio(st.exposure_ratio);
    /* The list may have written the gain: write the minimum regardless. */
    st.last_again_reg = -1;
    mis4001_set_sns_gain(MIN_AGAIN, 0);
    return 0;
}

static FH_SINT32 mis4001_kick(FH_VOID)
{
    return 0;
}

static FH_SINT32 mis4001_set_iris(FH_UINT32 iris)
{
    (void)iris;
    return 0;
}

/*
 * A direct write to REG_AGAIN moves the value mis4001_set_sns_gain() compares
 * with, or the next AE gain equal to its last one would be skipped and the
 * sensor would keep this write's gain.
 */
static FH_SINT32 mis4001_set_sns_reg(FH_UINT16 addr, FH_UINT16 data)
{
    Sensor_Write(addr, data);
    if (addr == REG_AGAIN)
        st.last_again_reg = data & 0xff;
    return 0;
}

static FH_SINT32 mis4001_get_sns_reg(FH_UINT16 addr, FH_UINT16 *data)
{
    *data = Sensor_Read(addr);
    return 0;
}

static FH_SINT32 mis4001_get_sensor_attribute(char *name, FH_UINT32 *value)
{
    if (strcmp(name, "WDR") != 0)
        return -1;
    *value = st.wdr;
    return 0;
}

static FH_SINT32 mis4001_get_awb_gain(FH_UINT32 *awb_gain)
{
    (void)awb_gain;
    return 0;
}

static FH_SINT32 mis4001_set_awb_gain(FH_UINT32 *awb_gain)
{
    (void)awb_gain;
    return 0;
}

static FH_SINT32 mis4001_common_if(unsigned int cmd,
    ISP_SENSOR_COMMON_CMD_DATA0 *data0, ISP_SENSOR_COMMON_CMD_DATA1 *data1)
{
    (void)cmd;
    (void)data0;
    (void)data1;
    return -1;
}

static FH_UINT32 *mis4001_get_user_awb_gain(FH_UINT32 idx)
{
    return (FH_UINT32 *)&mis4001_user_awb_gain[3 * idx];
}

static FH_UINT32 *mis4001_get_user_ltm_curve(FH_UINT32 idx)
{
    if (st.wdr)
        return NULL;
    if (idx >= N_LTM)
        idx = 0;
    return (FH_UINT32 *)mis4001_ltm_curve[idx];
}

struct isp_sensor_if mis4001_mipi_sensor_if = {
    .name = SENSOR_NAME,
    .get_vi_attr = mis4001_get_vi_attr,
    .set_flipmirror = mis4001_set_flipmirror,
    .get_flipmirror = mis4001_get_flipmirror,
    .set_iris = mis4001_set_iris,
    .init = mis4001_init,
    .reset = mis4001_reset,
    .deinit = mis4001_deinit,
    .set_sns_fmt = mis4001_set_sns_fmt,
    .kick = mis4001_kick,
    .set_sns_reg = mis4001_set_sns_reg,
    .set_exposure_ratio = mis4001_set_exposure_ratio,
    .get_exposure_ratio = mis4001_get_exposure_ratio,
    .get_sensor_attribute = mis4001_get_sensor_attribute,
    .set_lane_num_max = mis4001_set_lane_num_max,
    .get_sns_reg = mis4001_get_sns_reg,
    .get_awb_gain = mis4001_get_awb_gain,
    .set_awb_gain = mis4001_set_awb_gain,
    .data = NULL,
    .common_if = mis4001_common_if,
    .get_sns_ae_default = mis4001_get_sns_ae_default,
    .get_sns_ae_info = mis4001_get_sns_ae_info,
    .set_sns_intt = mis4001_set_sns_intt,
    .calc_sns_valid_intt = mis4001_calc_sns_valid_intt,
    .set_sns_gain = mis4001_set_sns_gain,
    .calc_sns_valid_gain = mis4001_calc_sns_valid_gain,
    .set_sns_frame_height = mis4001_set_sns_frame_height,
    .get_sensor_mirror_flip_bayer_format = mis4001_get_mirror_flip_bayer_format,
    .get_user_awb_gain = mis4001_get_user_awb_gain,
    .get_user_ltm_curve = mis4001_get_user_ltm_curve,
    .is_sensor_connect = mis4001_is_sensor_connect,
};

struct isp_sensor_if *Sensor_Create(void)
{
    return &mis4001_mipi_sensor_if;
}

FH_VOID Sensor_Destroy(struct isp_sensor_if *s_if)
{
    (void)s_if;
}
