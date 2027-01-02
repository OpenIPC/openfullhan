// SPDX-License-Identifier: GPL-2.0-only
/*
 * The API of libisp: the image processor on /dev/fh_media, and the sensor
 * the caller registers.
 *
 * Copyright (C) 2026 OpenIPC
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "fh_media_uapi.h"
#include "isp.h"
#include "isp/isp_func_def.h"
#include "map.h"

#define EXPORT __attribute__((visibility("default")))

#define PARAM_SIZE	0x1a00	/* the vendor's parameters, which we ignore */
#define WAIT_MS		500

static struct isp isp = { .fd = -1 };
static struct isp_sensor sensor;
static ISP_SAT_CFG sat_cfg;
static ISP_BLC_ATTR blc_attr;
static ISP_CONTRAST_CFG contrast_cfg;
static ISP_BRIGHTNESS_CFG brightness_cfg;
static struct isp_block_cfg blocks;
static bool blocks_ready;	/* with the defaults at least */
static uint8_t blocks_set[sizeof(blocks)];	/* the bytes the caller set */
static uint32_t refused;	/* FH_ISP_*: asked for, not there since the start */
static CCM_TABLE ccm_table;
static ISP_CCM_CFG ccm_hw;
static bool sat_set, blc_set, contrast_set, brightness_set, ccm_set, ccm_hw_set;
static bool lost;		/* the last wait for a picture was in vain */
static bool mirrored, flipped;
static unsigned int turned_bayer;
static uint32_t params[PARAM_SIZE / 4];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static int xioctl(unsigned long cmd, void *arg)
{
	int ret;

	do {
		ret = ioctl(isp.fd, cmd, arg);
	} while (ret < 0 && errno == EINTR);

	return ret < 0 ? -errno : 0;
}

static void close_all(void)
{
	if (isp.running)
		xioctl(FH_ISP_STOP, NULL);
	if (isp.stats)
		munmap(isp.stats, 2 * STATS_SLOT_SIZE);
	if (isp.regs)
		munmap((void *)isp.regs, FH_ISP_REGS_SIZE);
	if (isp.fd >= 0)
		close(isp.fd);
	memset(&isp, 0, sizeof(isp));
	isp.fd = -1;
}

EXPORT FH_SINT32 API_ISP_MemInit(FH_UINT32 width, FH_UINT32 height)
{
	struct fh_media_buf buf = { .size = 2 * STATS_SLOT_SIZE };
	int ret = FH_ERR_ISP_INIT;
	void *map;

	if (width < 96 || height < 64)
		return FH_ERR_ISP_INVALID;

	pthread_mutex_lock(&lock);
	close_all();
	isp.fd = open("/dev/fh_media", O_RDWR | O_CLOEXEC);
	if (isp.fd < 0) {
		perror("/dev/fh_media");
		goto out;
	}
	map = map_shared(isp.fd, FH_ISP_REGS_SIZE, PROT_READ | PROT_WRITE,
			 FH_ISP_REGS);
	if (map == MAP_FAILED)
		goto out;
	isp.regs = map;
	ret = FH_ERR_MEMSIZE_UNDERFLOW;
	if (xioctl(FH_MEDIA_ALLOC, &buf))
		goto out;
	map = map_shared(isp.fd, buf.size, PROT_READ | PROT_WRITE, buf.addr);
	if (map == MAP_FAILED)
		goto out;
	isp.stats = map;
	isp.stats_addr = buf.addr;
	ret = 0;
out:
	if (ret)
		close_all();
	pthread_mutex_unlock(&lock);
	return ret;
}

EXPORT FH_SINT32 API_ISP_GetBinAddr(FH_UINT32 *u32BinAddr, FH_UINT32 *u32BinSize)
{
	if (!u32BinAddr || !u32BinSize)
		return FH_ERR_NULL_POINTER;
	*u32BinAddr = (uintptr_t)params;
	*u32BinSize = sizeof(params);
	return 0;
}

/* The vendor's binary; the picture's parameters are those in here instead */
EXPORT FH_SINT32 API_ISP_LoadIspParam(char *isp_param_buff)
{
	return isp_param_buff ? 0 : FH_ERR_NULL_POINTER;
}

EXPORT FH_SINT32 API_ISP_SensorRegCb(FH_UINT32 u32SensorId,
				     struct isp_sensor_if *pstSensorFunc)
{
	(void)u32SensorId;
	if (!pstSensorFunc)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	memset(&sensor, 0, sizeof(sensor));
	sensor.cb = pstSensorFunc;
	/* What was asked for before had no sensor's defaults */
	blocks_ready = false;
	pthread_mutex_unlock(&lock);
	return 0;
}

EXPORT FH_SINT32 API_ISP_SensorUnRegCb(FH_UINT32 u32SensorId)
{
	(void)u32SensorId;
	pthread_mutex_lock(&lock);
	sensor.cb = NULL;
	pthread_mutex_unlock(&lock);
	return 0;
}

EXPORT FH_SINT32 API_ISP_SensorInit(FH_VOID)
{
	int ret = FH_ERR_ISP_NOT_INITED;

	pthread_mutex_lock(&lock);
	if (sensor.cb && sensor.cb->init)
		ret = sensor.cb->init();
	pthread_mutex_unlock(&lock);
	return ret;
}

EXPORT FH_SINT32 API_ISP_SensorKick(FH_VOID)
{
	int ret = -1;

	pthread_mutex_lock(&lock);
	if (sensor.cb && sensor.cb->kick)
		ret = sensor.cb->kick();
	pthread_mutex_unlock(&lock);
	return ret;
}

static bool is_sc2336(void)
{
	return sensor.cb && sensor.cb->name &&
	       !strncmp(sensor.cb->name, "sc2336", 6);
}

static int read_sensor(void)
{
	Sensor_AE_Default_S ae;
	ISP_SENSOR_COMMON_CMD_DATA0 *data;
	ISP_VI_ATTR_S vi;

	memset(&vi, 0, sizeof(vi));
	memset(&ae, 0, sizeof(ae));
	if (!sensor.cb || !sensor.cb->get_vi_attr)
		return FH_ERR_ISP_NOT_INITED;
	if (sensor.cb->get_vi_attr(&vi))
		return FH_ERR_ISP_NO_SUPPORT_FORMAT;
	if (vi.enBayerType > BAYER_GBRG || vi.u16PicWidth < 96 ||
	    vi.u16PicHeight < 64 || vi.u16WndHeight < vi.u16PicHeight)
		return FH_ERR_ISP_UNEXPECTED_PIC_SIZE;
	if (sensor.cb->get_sns_ae_default)
		sensor.cb->get_sns_ae_default(&ae);

	isp.look.bayer = mirrored || flipped ? turned_bayer : vi.enBayerType;
	sensor.frame_lines = ae.fullLineStd ? ae.fullLineStd : vi.u16WndHeight;
	sensor.line_ns = 1000000000U / ((vi.u16FrameRate ? vi.u16FrameRate :
					 25) * sensor.frame_lines);
	sensor.min_lines = ae.minIntt ? ae.minIntt : 1;
	sensor.max_lines = ae.maxIntt ? ae.maxIntt : sensor.frame_lines - 8;
	sensor.max_gain = ae.maxAGain > 64 ? ae.maxAGain : 8 * 64;
	isp.sc2336 = is_sc2336();
	/* Seen with an SC2336 at 25 pictures a second; with 3 its gain swings */
	sensor.delay = isp.sc2336 ? 2 : 3;
	sensor.black = 256;
	data = calloc(2, sizeof(*data));
	if (data && sensor.cb->common_if &&
	    !sensor.cb->common_if(CMD_GET_BLC_VALUE, data, (void *)(data + 1)))
		sensor.black = clamp_u32(data->blc_param_cfg.blc_value, 0,
					 255) * 4;
	free(data);
	/* The vendor's program takes 65 of 1023, and its curves lift the rest */
	if (isp.sc2336)
		sensor.black = 65 * 4;
	return 0;
}

EXPORT FH_SINT32 API_ISP_SetSensorFmt(FH_UINT32 format)
{
	int ret = FH_ERR_ISP_NOT_INITED;

	pthread_mutex_lock(&lock);
	if (sensor.cb && sensor.cb->set_sns_fmt) {
		ret = sensor.cb->set_sns_fmt(format);
		/* The format may come with another exposure */
		if (isp.running && !read_sensor())
			three_a_init(&isp, &sensor);
		isp.ae_synced = false;
	}
	pthread_mutex_unlock(&lock);
	return ret;
}

EXPORT FH_SINT32 API_ISP_GetViAttr(ISP_VI_ATTR_S *pstViAttr)
{
	int ret = FH_ERR_ISP_NOT_INITED;

	if (!pstViAttr)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	if (sensor.cb && sensor.cb->get_vi_attr)
		ret = sensor.cb->get_vi_attr(pstViAttr);
	pthread_mutex_unlock(&lock);
	return ret;
}

/* The sensor library asks for its clock through libmipi */
EXPORT FH_SINT32 API_ISP_SetCisClk(FH_UINT32 cisClk)
{
	(void)cisClk;
	return 0;
}

static unsigned int by_gain(int lo, int hi, unsigned int frac)
{
	return (lo * (256 - (int)frac) + hi * (int)frac) / 256;
}

/* The caller's matrix for the light nearest to the present one */
static const FH_SINT16 *matrix(void)
{
	const uint16_t *wb = isp.look.wb;
	unsigned int i, best = 0, least = ~0;
	int bg = wb[1] * 4096 / wb[2], rg = wb[1] * 4096 / wb[0];

	if (ccm_hw_set)
		return ccm_hw.s16CcmTable;
	for (i = 0; i < AWB_LOCUS_POINTS; i++) {
		unsigned int off = abs(awb_locus_q12[i][0] - bg) +
				   abs(awb_locus_q12[i][1] - rg);

		if (off < least) {
			least = off;
			best = i;
		}
	}
	return ccm_table.s16CcmTable[best];
}

/* One less than the others have: 0 at 2x, as the vendor's program has it */
static const uint8_t sc2336_nr3d_curve[GAIN_NODES] = {
	0, 0, 0, 1, 1, 2, 2, 3, 3, 3, 3, 3,
};

/* The defaults are the sensor's, and only where the caller has set nothing */
static struct isp_block_cfg *block_cfg(void)
{
	if (!blocks_ready) {
		struct isp_block_cfg c;
		unsigned int i;

		memset(&c, 0, sizeof(c));
		noise_default(&c);
		blocks_default(&c);
		/* Seen on a camera; without them its pictures are soft */
		if (is_sc2336()) {
			memcpy(c.nr3d.u08CoefIdxMap, sc2336_nr3d_curve,
			       sizeof(sc2336_nr3d_curve));
			c.nr3d.u08CoeffMapIdx = sc2336_nr3d_curve[0];
			c.nr2d.bNR2DEn = 1;
			c.ynr.bYnrEn = 1;
			c.cnr.bCnrEn = 1;
			c.dpc.bDpcEn = 1;
			c.apc.bApcEn = 1;
			c.ltm.bLtmEn = 1;
		}
		for (i = 0; i < sizeof(c); i++)
			if (!blocks_set[i])
				((uint8_t *)&blocks)[i] = ((uint8_t *)&c)[i];
		blocks_ready = true;
	}
	return &blocks;
}

static uint32_t blocks_wanted(void)
{
	const struct isp_block_cfg *c = block_cfg();
	uint32_t f = 0;

	if (c->nr3d.bNR3DEn)
		f |= FH_ISP_NR_TEMPORAL;
	if (c->nr2d.bNR2DEn || c->ynr.bYnrEn || c->cnr.bCnrEn)
		f |= FH_ISP_NR_SPATIAL;
	if (c->ltm.bLtmEn && c->ltm.bLtmHwEn)
		f |= FH_ISP_TONE_MAPPING;
	if (c->apc.bApcEn)
		f |= FH_ISP_SHARPENING;
	if (c->dpc.bDpcEn)
		f |= FH_ISP_DEAD_PIXELS;
	return f;
}

/*
 * What the vendor's program runs an SC2336 with, in a room with daylight: read
 * from the registers. The chroma gains are by eye, the vendor's is 360.
 */
static const int16_t sc2336_ccm[9] = {
	494, -45, 46, -44, 577, -20, 40, -95, 568,
};
#define SC2336_CONTRAST		74
#define SC2336_CHROMA		280
#define SC2336_CHROMA_TONE	320	/* with the tone mapping */

static unsigned int default_contrast(void)
{
	return is_sc2336() ? SC2336_CONTRAST : 64;
}

/* The tuning's values, and what the caller has set in place of them */
static void set_look(void)
{
	const struct isp_tuning *t = &isp.tuning;
	struct isp_look *l = &isp.look;
	unsigned int gain = clamp_u32(ae_controller_total_gain(&isp.ae), 64,
				      (64 << (GAIN_NODES - 1)) - 1);
	unsigned int node = 25 - __builtin_clz(gain);
	unsigned int frac = ((uint64_t)(gain - (64 << node)) * 4) >> node, i;

	noise_update(&isp, block_cfg(), gain);
	blocks_update(&isp, block_cfg(), gain);

	l->sat = t->sat;
	l->chroma = !is_sc2336() ? 128 : isp.filters & FH_ISP_TONE_MAPPING ?
		    SC2336_CHROMA_TONE : SC2336_CHROMA;
	if (sat_set)
		l->sat = sat_cfg.bGainMappingEn ?
			 by_gain(sat_cfg.u08SatMap[node],
				 sat_cfg.u08SatMap[node + 1], frac) :
			 sat_cfg.u08Sat;

	memcpy(l->black, t->black, sizeof(l->black));
	if (blc_set) {
		const FH_UINT16 *c = &blc_attr.u16BlcChannel0;

		for (i = 0; i < 4; i++) {
			unsigned int v = blc_attr.bGainmappingEn ?
				by_gain(blc_attr.u16Blc[node],
					blc_attr.u16Blc[node + 1], frac) :
				blc_attr.u16ChannelMode ? c[i] :
				blc_attr.u16Blclv;

			l->black[i] = clamp_u32(v, 0, 255) * 4;
		}
	}

	l->contrast = default_contrast();
	if (contrast_set)
		l->contrast = contrast_cfg.bGainMappingEn ?
			      by_gain(contrast_cfg.u08CrtMap[node],
				      contrast_cfg.u08CrtMap[node + 1], frac) :
			      contrast_cfg.u08Crt;
	l->brightness = 0;
	if (brightness_set)
		l->brightness = brightness_cfg.bGainMappingEn ?
				(int)by_gain(brightness_cfg.s08BrtMap[node],
					     brightness_cfg.s08BrtMap[node + 1],
					     frac) :
				brightness_cfg.s08Brt;

	if (ccm_set || ccm_hw_set) {
		memcpy(l->ccm, matrix(), sizeof(l->ccm));
	} else {
		memset(l->ccm, 0, sizeof(l->ccm));
		for (i = 0; i < 9; i++)
			l->ccm[i] = is_sc2336() ? sc2336_ccm[i] : t->ccm[i];
	}
}

/* -EINVAL while libdsp has not given the picture's size yet */
static int start(void)
{
	struct fh_isp_event ev = { .what = FH_ISP_WAIT_END, .since = ~0 };
	uint32_t filters = blocks_wanted();
	int ret;

	ret = xioctl(FH_ISP_SET_FILTERS, &filters);
	if (ret)
		return ret;
	ret = xioctl(FH_ISP_PREPARE, NULL);
	if (ret)
		return ret;
	if (xioctl(FH_ISP_FILTERS, &isp.filters))
		isp.filters = 0;
	isp.target = isp.filters;
	refused = blocks_wanted() & ~isp.filters;
	set_look();
	memset(isp.stats, 0, 2 * STATS_SLOT_SIZE);
	regs_init(&isp);
	isp.slot = 0;
	isp.slot_dgain = isp.applied.dgain;
	isp.whole = false;
	/* since differs from the number except by a rare chance */
	isp.ends = xioctl(FH_ISP_WAIT, &ev) ? ~0U : ev.ends;
	isp.begin = isp.ends + (isp.ends == ~0U);
	ret = xioctl(FH_ISP_START, NULL);
	if (ret)
		return ret;
	isp.running = true;
	lost = false;
	return 0;
}

static int init(void)
{
	int ret;

	if (isp.wanted)
		return 0;
	if (isp.fd < 0)
		return FH_ERR_ISP_MEM_NOT_INITED;
	ret = read_sensor();
	if (ret)
		return ret;
	three_a_init(&isp, &sensor);
	set_look();
	ret = start();
	if (ret && ret != -EINVAL) {
		fprintf(stderr, "libisp: start: %d\n", ret);
		return FH_ERR_ISP_INIT;
	}
	isp.wanted = true;
	return 0;
}

EXPORT FH_SINT32 API_ISP_Init(FH_VOID)
{
	int ret;

	pthread_mutex_lock(&lock);
	ret = init();
	pthread_mutex_unlock(&lock);
	return ret;
}

EXPORT FH_SINT32 API_ISP_Pause(FH_VOID)
{
	int ret = FH_ERR_ISP_NOT_INITED;

	pthread_mutex_lock(&lock);
	if (isp.running)
		xioctl(FH_ISP_STOP, NULL);
	isp.running = isp.wanted = false;
	if (isp.fd >= 0)
		ret = 0;
	pthread_mutex_unlock(&lock);
	return ret;
}

EXPORT FH_SINT32 API_ISP_Resume(FH_VOID)
{
	return API_ISP_Init();
}

EXPORT FH_SINT32 API_ISP_Exit(FH_VOID)
{
	pthread_mutex_lock(&lock);
	close_all();
	if (sensor.cb && sensor.cb->deinit)
		sensor.cb->deinit();
	sat_set = blc_set = contrast_set = brightness_set = false;
	ccm_set = ccm_hw_set = blocks_ready = false;
	memset(blocks_set, 0, sizeof(blocks_set));
	mirrored = flipped = false;
	pthread_mutex_unlock(&lock);
	return 0;
}

/*
 * Before the next picture: the registers as the last statistics want them.
 * The new ones are for the picture after it. If pictures were missed, they
 * went to the same slot with the same gain, and the last one is in it.
 */
static void picture_ended(uint32_t ends)
{
	unsigned int done = isp.slot, dgain = isp.slot_dgain;
	bool whole = isp.whole;

	isp.ends = ends;
	isp.nr3d_mine = isp.nr3d_mine ||
			ends - isp.begin >= FH_ISP_NR_PICTURES;
	isp.slot ^= 1;
	regs_stats_slot(&isp, isp.slot);
	regs_apply(&isp, false);
	isp.slot_dgain = isp.applied.dgain;
	isp.whole = true;

	if (!whole || !sensor.cb)
		return;
	regs_read_grid(&isp, done, dgain);
	isp.grid.sequence = ends;
	three_a_run(&isp, &sensor);
	set_look();
}

EXPORT FH_SINT32 API_ISP_Run(FH_VOID)
{
	struct fh_isp_event ev = {
		.what = FH_ISP_WAIT_END, .timeout_ms = WAIT_MS,
	};
	int ret = 0;

	pthread_mutex_lock(&lock);
	if (isp.wanted && !isp.running)
		start();
	if (!isp.running) {
		ret = isp.fd < 0 ? FH_ERR_ISP_NOT_INITED : 0;
		pthread_mutex_unlock(&lock);
		usleep(10000);
		return ret;
	}
	ev.since = isp.ends;
	pthread_mutex_unlock(&lock);

	ret = xioctl(FH_ISP_WAIT, &ev);
	pthread_mutex_lock(&lock);
	lost = ret && isp.running;
	/* One from before a start by another thread is not of this run */
	if (!ret && isp.running && (int32_t)(ev.ends - isp.ends) > 0)
		picture_ended(ev.ends);
	pthread_mutex_unlock(&lock);

	return ret ? FH_ERR_WAIT_PICEND_FAILED : 0;
}

/* An error has the caller restart the input */
EXPORT FH_SINT32 API_ISP_DetectPicSize(FH_VOID)
{
	return lost ? FH_ERR_ISP_UNEXPECTED_PIC_SIZE : 0;
}

EXPORT FH_SINT32 API_ISP_GetAeInfo(ISP_AE_INFO *pstAeInfo)
{
	if (!pstAeInfo)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	pstAeInfo->u32Intt = isp.ae.current_exposure_lines;
	pstAeInfo->u32IspGain = isp.ae.current_digital_gain;
	pstAeInfo->u32SensorGain = isp.ae.current_analog_gain;
	pstAeInfo->u32TotalGain = ae_controller_total_gain(&isp.ae);
	pthread_mutex_unlock(&lock);
	return 0;
}

EXPORT FH_SINT32 API_ISP_GetAeStatus(ISP_AE_STATUS *pstAeStatus)
{
	const struct ae_controller *ae = &isp.ae;
	ISP_AE_STATUS *s = pstAeStatus;

	if (!s)
		return FH_ERR_NULL_POINTER;
	memset(s, 0, sizeof(*s));
	pthread_mutex_lock(&lock);
	s->u08TarLuma = ae->config.target_luma / 16;
	s->u08CurrLuma = clamp_u32(ae->perceived / 16, 0, 255);
	s->u16ErrorLuma = abs(s->u08TarLuma - s->u08CurrLuma);
	s->u16CurrInttLine = ae->current_exposure_lines;
	s->u32CurrIntt = (uint64_t)ae->current_exposure_lines *
			 sensor.line_ns / 1000;
	s->u16CurrDgain = ae->current_digital_gain;
	s->u16CurrAgain = ae->current_analog_gain;
	s->u32CurrTotalGain = ae_controller_total_gain(ae);
	s->u16CurrFrameHeight = sensor.frame_lines;
	s->u16Ev = clamp_u32((uint64_t)s->u16CurrInttLine *
			     s->u32CurrTotalGain / 64, 0, 0xffff);
	s->bOpStatus = !ae->stable;
	s->u16ActInttMax = ae->exposure.max;
	s->u16ActAgainMax = ae->gain.max;
	s->u16ActDgainMax = s->u16DgainMax = ae->digital_gain.max;
	s->u16DgainMin = ae->digital_gain.min;
	s->u16SensorInttMax = sensor.max_lines;
	s->u16SensorInttMin = sensor.min_lines;
	s->u16SensorAgainMax = sensor.max_gain;
	s->u16SensorAgainMin = 64;
	pthread_mutex_unlock(&lock);
	return 0;
}

EXPORT FH_SINT32 API_ISP_GetAeDefaultCfg(AE_DEFAULT_CFG *pstAeDefaultCfg)
{
	const struct ae_controller *ae = &isp.ae;
	AE_DEFAULT_CFG *cfg = pstAeDefaultCfg;

	if (!cfg)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	if (isp.ae_set) {
		*cfg = isp.ae_cfg;
	} else {
		memset(cfg, 0, sizeof(*cfg));
		cfg->stAeEnableCfg.bAecEn = FH_TRUE;
		cfg->stAeEnableCfg.bAscEn = FH_TRUE;
		cfg->stAeEnableCfg.bAgcEn = FH_TRUE;
		cfg->stAeAntiflickerCfg.u16Frequency = 50;
		cfg->stAeLumaCfg.u08LumaRef = three_a_luma(is_sc2336()) / 16;
		cfg->stAeLumaCfg.u08LumaRefHigh = three_a_luma(is_sc2336()) / 16;
		cfg->stAeLumaCfg.u08LumaRefLow =
			DEFAULT_AE_LOW_LIGHT_TARGET / 16;
		cfg->stAeRangeCfg.u16InttMin = sensor.line_ns / 1000 + 1;
		cfg->stAeRangeCfg.u32InttMax =
			(uint64_t)sensor.max_lines * sensor.line_ns / 1000;
		cfg->stAeRangeCfg.u16AgainMin = 64;
		cfg->stAeRangeCfg.u16AgainMax = ae->gain.max;
		cfg->stAeRangeCfg.u16DgainMin = 64;
		cfg->stAeRangeCfg.u16DgainMax = DGAIN_MAX;
		cfg->stAeManualCfg.u32MIntt = 10000;
		cfg->stAeManualCfg.u16MAgain = 64;
		cfg->stAeManualCfg.u16MDgain = 64;
	}
	pthread_mutex_unlock(&lock);
	return 0;
}

EXPORT FH_SINT32 API_ISP_SetAeDefaultCfg(AE_DEFAULT_CFG *pstAeDefaultCfg)
{
	if (!pstAeDefaultCfg)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	isp.ae_cfg = *pstAeDefaultCfg;
	isp.ae_set = true;
	if (sensor.max_lines)
		three_a_config(&isp, &sensor);
	pthread_mutex_unlock(&lock);
	return 0;
}

EXPORT FH_SINT32 API_ISP_GetAwbDefaultCfg(AWB_DEFAULT_CFG *pstAwbDefaultCfg)
{
	if (!pstAwbDefaultCfg)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	if (isp.awb_set) {
		*pstAwbDefaultCfg = isp.awb_cfg;
	} else {
		memset(pstAwbDefaultCfg, 0, sizeof(*pstAwbDefaultCfg));
		pstAwbDefaultCfg->stAwbEnableCfg.bAwbEn = FH_TRUE;
		pstAwbDefaultCfg->stAwbManualCfg.stAwbGain.u16Rgain =
			isp.look.wb[0];
		pstAwbDefaultCfg->stAwbManualCfg.stAwbGain.u16Ggain =
			isp.look.wb[1];
		pstAwbDefaultCfg->stAwbManualCfg.stAwbGain.u16Bgain =
			isp.look.wb[2];
	}
	pthread_mutex_unlock(&lock);
	return 0;
}

EXPORT FH_SINT32 API_ISP_SetAwbDefaultCfg(AWB_DEFAULT_CFG *pstAwbDefaultCfg)
{
	if (!pstAwbDefaultCfg)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	isp.awb_cfg = *pstAwbDefaultCfg;
	isp.awb_set = true;
	pthread_mutex_unlock(&lock);
	return 0;
}

EXPORT FH_SINT32 API_ISP_GetAwbGain(ISP_AWB_GAIN *pstAwbGain)
{
	if (!pstAwbGain)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	pstAwbGain->u16Rgain = isp.look.wb[0];
	pstAwbGain->u16Ggain = isp.look.wb[1];
	pstAwbGain->u16Bgain = isp.look.wb[2];
	pthread_mutex_unlock(&lock);
	return 0;
}

EXPORT FH_SINT32 API_ISP_GetAwbStatus(ISP_AWB_STATUS *pstAwbStatus)
{
	const uint32_t *mean = isp.awb_mean;

	if (!pstAwbStatus)
		return FH_ERR_NULL_POINTER;
	memset(pstAwbStatus, 0, sizeof(*pstAwbStatus));
	pthread_mutex_lock(&lock);
	pstAwbStatus->u16RGain = isp.look.wb[0];
	pstAwbStatus->u16GGain = isp.look.wb[1];
	pstAwbStatus->u16BGain = isp.look.wb[2];
	pstAwbStatus->u16RAvg = mean[0] / 16;
	pstAwbStatus->u16GAvg = mean[1] / 16;
	pstAwbStatus->u16BAvg = mean[2] / 16;
	if (mean[1]) {
		pstAwbStatus->u16CurrBOverG =
			clamp_u32(mean[2] * 1024 / mean[1], 0, 0xffff);
		pstAwbStatus->u16CurrROverG =
			clamp_u32(mean[0] * 1024 / mean[1], 0, 0xffff);
	}
	pthread_mutex_unlock(&lock);
	return 0;
}

EXPORT FH_SINT32 API_ISP_GetSaturation(ISP_SAT_CFG *pstCeCfg)
{
	unsigned int i;

	if (!pstCeCfg)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	if (sat_set) {
		*pstCeCfg = sat_cfg;
	} else {
		memset(pstCeCfg, 0, sizeof(*pstCeCfg));
		pstCeCfg->bGainMappingEn = FH_TRUE;
		pstCeCfg->u08Sat = 64;
		for (i = 0; i < GAIN_NODES; i++)
			pstCeCfg->u08SatMap[i] = isp_tuning_saturation(64 << i);
	}
	pthread_mutex_unlock(&lock);
	return 0;
}

EXPORT FH_SINT32 API_ISP_GetBlcAttr(ISP_BLC_ATTR *pstBlcAttr)
{
	unsigned int i;

	if (!pstBlcAttr)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	if (blc_set) {
		*pstBlcAttr = blc_attr;
	} else {
		memset(pstBlcAttr, 0, sizeof(*pstBlcAttr));
		pstBlcAttr->u16Blclv = isp.look.black[0] / 4;
		pstBlcAttr->u16BlcChannel0 = isp.look.black[0] / 4;
		pstBlcAttr->u16BlcChannel1 = isp.look.black[1] / 4;
		pstBlcAttr->u16BlcChannel2 = isp.look.black[2] / 4;
		pstBlcAttr->u16BlcChannel3 = isp.look.black[3] / 4;
		for (i = 0; i < GAIN_NODES; i++)
			pstBlcAttr->u16Blc[i] = isp.look.black[0] / 4;
	}
	pthread_mutex_unlock(&lock);
	return 0;
}

EXPORT FH_SINT32 API_ISP_GetContrastCfg(ISP_CONTRAST_CFG *pstContrastCfg)
{
	if (!pstContrastCfg)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	if (contrast_set) {
		*pstContrastCfg = contrast_cfg;
	} else {
		memset(pstContrastCfg, 0, sizeof(*pstContrastCfg));
		pstContrastCfg->bYcEn = FH_TRUE;
		pstContrastCfg->u08Crt = default_contrast();
		memset(pstContrastCfg->u08CrtMap, default_contrast(),
		       GAIN_NODES);
	}
	pthread_mutex_unlock(&lock);
	return 0;
}

EXPORT FH_SINT32 API_ISP_GetBrightnessCfg(ISP_BRIGHTNESS_CFG *pstBrightnessCfg)
{
	if (!pstBrightnessCfg)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	if (brightness_set) {
		*pstBrightnessCfg = brightness_cfg;
	} else {
		memset(pstBrightnessCfg, 0, sizeof(*pstBrightnessCfg));
		pstBrightnessCfg->bYcEn = FH_TRUE;
	}
	pthread_mutex_unlock(&lock);
	return 0;
}

#define SETTER(name, type, var, flag)			\
EXPORT FH_SINT32 name(type *cfg)			\
{							\
	if (!cfg)					\
		return FH_ERR_NULL_POINTER;		\
	pthread_mutex_lock(&lock);			\
	var = *cfg;					\
	flag = true;					\
	pthread_mutex_unlock(&lock);			\
	return 0;					\
}

SETTER(API_ISP_SetSaturation, ISP_SAT_CFG, sat_cfg, sat_set)
SETTER(API_ISP_SetBlcAttr, ISP_BLC_ATTR, blc_attr, blc_set)
SETTER(API_ISP_SetContrastCfg, ISP_CONTRAST_CFG, contrast_cfg, contrast_set)
SETTER(API_ISP_SetBrightnessCfg, ISP_BRIGHTNESS_CFG, brightness_cfg,
       brightness_set)
SETTER(API_ISP_SetCcmCfg, CCM_TABLE, ccm_table, ccm_set)
SETTER(API_ISP_SetCcm2Cfg, ISP_CCM_CFG, ccm_hw, ccm_hw_set)
SETTER(API_ISP_SetCcmHwCfg, const ISP_CCM_CFG, ccm_hw, ccm_hw_set)
SETTER(API_ISP_SetCcm2HwCfg, const ISP_CCM_CFG, ccm_hw, ccm_hw_set)

EXPORT FH_SINT32 API_ISP_GetCcmCfg(CCM_TABLE *pstCcmCfg)
{
	unsigned int i;

	if (!pstCcmCfg)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	for (i = 0; i < 4; i++)
		memcpy(pstCcmCfg->s16CcmTable[i], ccm_set ?
		       ccm_table.s16CcmTable[i] : isp.look.ccm,
		       sizeof(pstCcmCfg->s16CcmTable[i]));
	pthread_mutex_unlock(&lock);
	return 0;
}

/* The chip has one matrix: the SDK's second one is it as well */
EXPORT FH_SINT32 API_ISP_GetCcmHwCfg(ISP_CCM_CFG *pstCcmCfg)
{
	if (!pstCcmCfg)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	memcpy(pstCcmCfg->s16CcmTable, isp.look.ccm,
	       sizeof(pstCcmCfg->s16CcmTable));
	pthread_mutex_unlock(&lock);
	return 0;
}

EXPORT FH_SINT32 API_ISP_GetCcm2HwCfg(ISP_CCM_CFG *pstCcmCfg)
{
	return API_ISP_GetCcmHwCfg(pstCcmCfg);
}

EXPORT FH_SINT32 API_ISP_GetCcm2Cfg(ISP_CCM_CFG *pstCcmCfg)
{
	return API_ISP_GetCcmHwCfg(pstCcmCfg);
}

/*
 * Has the blocks on that the settings ask for. What can not be done while
 * pictures run takes a stop and start of the image processor, about a tenth
 * of a second without pictures. One refused at the start is asked for again
 * only by its own call.
 */
static int blocks_changed(uint32_t which)
{
	uint32_t filters;
	int ret;

	if (!isp.running)
		return 0;
	refused &= ~which;
	filters = blocks_wanted() & ~refused;
	ret = xioctl(FH_ISP_SET_FILTERS, &filters);
	if (ret)
		return ret;
	if (filters & FH_ISP_FILTERS_RESTART) {
		xioctl(FH_ISP_STOP, NULL);
		isp.running = false;
		ret = start();
		return ret ? ret : refused & which ? -1 : 0;
	}
	isp.target = filters;
	set_look();
	if (filters != isp.filters)
		regs_switch(&isp, filters);
	return 0;
}

static FH_SINT32 set_block(uint32_t which, void *cfg, const void *from,
			   size_t size)
{
	struct isp_block_cfg old;
	int ret;

	if (!from)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	old = *block_cfg();
	memcpy(cfg, from, size);
	ret = blocks_changed(which);
	if (ret && isp.running)
		blocks = old;
	else
		memset(blocks_set + ((uint8_t *)cfg - (uint8_t *)&blocks), 1,
		       size);
	pthread_mutex_unlock(&lock);
	return ret ? FH_ERR_MEMSIZE_UNDERFLOW : 0;
}

static FH_SINT32 get_block(void *to, const void *cfg, size_t size)
{
	if (!to)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	block_cfg();
	memcpy(to, cfg, size);
	pthread_mutex_unlock(&lock);
	return 0;
}

/*
 * What acts of each, beside its enable:
 * the temporal noise filter: the curve and the strength by gain, the ratio
 * and the level;
 * the one on the sensor's pattern: the strength by gain;
 * the one for chroma: the strength and the two bounds by gain;
 * wrong pixels: the mode and the thresholds by gain.
 * The rest is only kept.
 */
EXPORT FH_SINT32 API_ISP_SetNr3dCfg(ISP_NR3D_CFG *pstNr3dCfg)
{
	return set_block(FH_ISP_NR_TEMPORAL, &blocks.nr3d, pstNr3dCfg,
			 sizeof(blocks.nr3d));
}

EXPORT FH_SINT32 API_ISP_GetNr3dCfg(ISP_NR3D_CFG *pstNr3dCfg)
{
	return get_block(pstNr3dCfg, &blocks.nr3d, sizeof(blocks.nr3d));
}

EXPORT FH_SINT32 API_ISP_SetNR2DCfg(ISP_NR2D_CFG *pstNr2dCfg)
{
	return set_block(FH_ISP_NR_SPATIAL, &blocks.nr2d, pstNr2dCfg,
			 sizeof(blocks.nr2d));
}

EXPORT FH_SINT32 API_ISP_GetNR2DCfg(ISP_NR2D_CFG *pstNr2dCfg)
{
	return get_block(pstNr2dCfg, &blocks.nr2d, sizeof(blocks.nr2d));
}

EXPORT FH_SINT32 API_ISP_SetYnrCfg(ISP_YNR_CFG *pstYnrCfg)
{
	return set_block(FH_ISP_NR_SPATIAL, &blocks.ynr, pstYnrCfg,
			 sizeof(blocks.ynr));
}

EXPORT FH_SINT32 API_ISP_GetYnrCfg(ISP_YNR_CFG *pstYnrCfg)
{
	return get_block(pstYnrCfg, &blocks.ynr, sizeof(blocks.ynr));
}

EXPORT FH_SINT32 API_ISP_SetCnrCfg(ISP_CNR_CFG *pstCnrCfg)
{
	return set_block(FH_ISP_NR_SPATIAL, &blocks.cnr, pstCnrCfg,
			 sizeof(blocks.cnr));
}

EXPORT FH_SINT32 API_ISP_GetCnrCfg(ISP_CNR_CFG *pstCnrCfg)
{
	return get_block(pstCnrCfg, &blocks.cnr, sizeof(blocks.cnr));
}

EXPORT FH_SINT32 API_ISP_SetDynamicDpc(DYNAMIC_DPC_CFG *pstDynamicDpc)
{
	return set_block(FH_ISP_DEAD_PIXELS, &blocks.dpc, pstDynamicDpc,
			 sizeof(blocks.dpc));
}

EXPORT FH_SINT32 API_ISP_GetDynamicDpc(DYNAMIC_DPC_CFG *pstDynamicDpc)
{
	return get_block(pstDynamicDpc, &blocks.dpc, sizeof(blocks.dpc));
}

EXPORT FH_SINT32 API_ISP_SetApcCfg(ISP_APC_CFG *pstApcCfg)
{
	return set_block(FH_ISP_SHARPENING, &blocks.apc, pstApcCfg,
			 sizeof(blocks.apc));
}

EXPORT FH_SINT32 API_ISP_GetApcCfg(ISP_APC_CFG *pstApcCfg)
{
	return get_block(pstApcCfg, &blocks.apc, sizeof(blocks.apc));
}

EXPORT FH_SINT32 API_ISP_SetLtmCfg(ISP_LTM_CFG *pstLtmCfg)
{
	return set_block(FH_ISP_TONE_MAPPING, &blocks.ltm, pstLtmCfg,
			 sizeof(blocks.ltm));
}

EXPORT FH_SINT32 API_ISP_GetLtmCfg(ISP_LTM_CFG *pstLtmCfg)
{
	return get_block(pstLtmCfg, &blocks.ltm, sizeof(blocks.ltm));
}

/* bayer: the pattern the turned picture starts with */
EXPORT FH_SINT32 API_ISP_SetMirrorAndflipEx(FH_BOOL mirror, FH_BOOL flip,
					    FH_UINT32 bayer)
{
	int ret = FH_ERR_ISP_NOT_INITED;

	if (bayer > BAYER_GBRG)
		return FH_ERR_ISP_INVALID;
	pthread_mutex_lock(&lock);
	if (sensor.cb && sensor.cb->set_flipmirror) {
		ret = sensor.cb->set_flipmirror(!!mirror << 1 | !!flip);
		if (!ret) {
			mirrored = mirror;
			flipped = flip;
			isp.look.bayer = turned_bayer = bayer;
		}
	}
	pthread_mutex_unlock(&lock);
	return ret;
}

EXPORT FH_SINT32 API_ISP_SetMirrorAndflip(FH_BOOL mirror, FH_BOOL flip)
{
	return API_ISP_SetMirrorAndflipEx(mirror, flip, isp.look.bayer);
}

EXPORT FH_SINT32 API_ISP_GetMirrorAndflip(FH_BOOL *mirror, FH_BOOL *flip)
{
	if (!mirror || !flip)
		return FH_ERR_NULL_POINTER;
	*mirror = mirrored;
	*flip = flipped;
	return 0;
}

EXPORT FH_CHAR *FH_ISP_Version(FH_UINT32 print_enable)
{
	static char version[] = "OpenIPC libisp for FH8852V201";

	if (print_enable)
		puts(version);
	return version;
}
