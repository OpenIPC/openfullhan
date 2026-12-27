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
#include <sys/mman.h>
#include <unistd.h>

#include "3a.h"
#include "fh_media_uapi.h"
#include "isp/isp_func_def.h"

#define EXPORT __attribute__((visibility("default")))

#define PARAM_SIZE	0xcc4	/* the vendor's parameters, which we ignore */
#define WAIT_MS		500

static struct isp isp = { .fd = -1 };
static struct isp_sensor sensor;
static ISP_SAT_CFG sat_cfg;
static ISP_BLC_ATTR blc_attr;
static bool sat_set, blc_set;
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

static int alloc(struct isp_buffer *buf, uint32_t size)
{
	struct fh_media_buf req = { .size = size };

	if (xioctl(FH_MEDIA_ALLOC, &req))
		return -1;
	buf->map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, isp.fd,
			req.addr);
	if (buf->map == MAP_FAILED) {
		buf->map = NULL;
		return -1;
	}
	buf->addr = req.addr;
	buf->size = size;

	return 0;
}

static void unmap(struct isp_buffer *buf)
{
	if (buf->map)
		munmap(buf->map, buf->size);
	memset(buf, 0, sizeof(*buf));
}

static void close_all(void)
{
	if (isp.running)
		xioctl(FH_ISP_STOP, NULL);
	unmap(&isp.stats);
	unmap(&isp.nr3d);
	unmap(&isp.nr3d_coeff);
	if (isp.regs)
		munmap((void *)isp.regs, FH_ISP_REGS_SIZE);
	if (isp.fd >= 0)
		close(isp.fd);
	memset(&isp, 0, sizeof(isp));
	isp.fd = -1;
}

EXPORT FH_SINT32 API_ISP_MemInit(FH_UINT32 width, FH_UINT32 height)
{
	void *regs;
	int ret = FH_ERR_ISP_INIT;

	if (width < 96 || height < 64)
		return FH_ERR_ISP_INVALID;

	pthread_mutex_lock(&lock);
	close_all();
	isp.fd = open("/dev/fh_media", O_RDWR | O_CLOEXEC);
	if (isp.fd < 0) {
		perror("/dev/fh_media");
		goto out;
	}
	regs = mmap(NULL, FH_ISP_REGS_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED,
		    isp.fd, FH_ISP_REGS);
	if (regs == MAP_FAILED)
		goto out;
	isp.regs = regs;
	if (alloc(&isp.stats, 2 * STATS_SLOT_SIZE) ||
	    alloc(&isp.nr3d, regs_nr3d_size(width, height)) ||
	    alloc(&isp.nr3d_coeff, regs_nr3d_coeff_size(width, height))) {
		ret = FH_ERR_MEMSIZE_UNDERFLOW;
		goto out;
	}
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

static unsigned int attribute(char *name, unsigned int val)
{
	FH_UINT32 v;

	if (sensor.cb->get_sensor_attribute &&
	    !sensor.cb->get_sensor_attribute(name, &v))
		return v;
	return val;
}

static int read_sensor(void)
{
	static const unsigned char fps_x2[] = {
		25, 30, 40, 50, 60, 80, 100, 120, 240,
	};
	ISP_VI_ATTR_S vi;
	unsigned int fps;

	memset(&vi, 0, sizeof(vi));
	if (!sensor.cb || !sensor.cb->get_vi_attr)
		return FH_ERR_ISP_NOT_INITED;
	if (sensor.cb->get_vi_attr(&vi))
		return FH_ERR_ISP_NO_SUPPORT_FORMAT;
	if (vi.enBayerType > BAYER_GBRG || vi.u16PicWidth < 96 ||
	    vi.u16PicHeight < 64 || vi.u16WndHeight < vi.u16PicHeight)
		return FH_ERR_ISP_UNEXPECTED_PIC_SIZE;

	isp.width = vi.u16PicWidth;
	isp.height = vi.u16PicHeight;
	isp.bayer = mirrored || flipped ? turned_bayer : vi.enBayerType;
	sensor.frame_lines = vi.u16WndHeight;
	fps = attribute("format", ~0) & 0xff;
	fps = vi.u16FrameRate ? vi.u16FrameRate * 2U :
	      fps < sizeof(fps_x2) ? fps_x2[fps] : 50;
	sensor.line_ns = 2000000000U / (fps * sensor.frame_lines);
	sensor.margin = attribute("exposure_margin", 8);
	sensor.max_gain = attribute("max_gain", 8 * 64);
	sensor.black = attribute("black_level", 256);
	return 0;
}

EXPORT FH_SINT32 API_ISP_SetSensorFmt(FH_UINT32 format)
{
	int ret = FH_ERR_ISP_NOT_INITED;

	pthread_mutex_lock(&lock);
	if (sensor.cb && sensor.cb->set_sns_fmt) {
		ret = sensor.cb->set_sns_fmt(format);
		/* The format may come with another exposure */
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

static int start(void)
{
	unsigned int width = isp.width, height = isp.height;
	struct fh_isp_event ev = { .what = FH_ISP_WAIT_START };
	int ret;

	if (isp.running)
		return 0;
	if (isp.fd < 0)
		return FH_ERR_ISP_MEM_NOT_INITED;
	ret = read_sensor();
	if (ret)
		return ret;
	if (regs_nr3d_size(isp.width, isp.height) > isp.nr3d.size ||
	    regs_nr3d_coeff_size(isp.width, isp.height) > isp.nr3d_coeff.size) {
		isp.width = width;
		isp.height = height;
		return FH_ERR_MEMSIZE_UNDERFLOW;
	}

	memset(isp.stats.map, 0, isp.stats.size);
	memset(isp.nr3d.map, 0, isp.nr3d.size);
	memset(isp.nr3d_coeff.map, 0, isp.nr3d_coeff.size);
	three_a_init(&isp, &sensor);
	regs_init(&isp);

	/* since differs from the number except by a rare chance */
	ev.since = ~0;
	isp.first = xioctl(FH_ISP_WAIT, &ev) ? ~0U : ev.starts;
	isp.starts = isp.first;
	isp.filling = isp.next = 0;
	isp.have_grid = false;
	ret = xioctl(FH_ISP_START, NULL);
	if (ret) {
		fprintf(stderr, "libisp: start: %d\n", ret);
		return FH_ERR_ISP_INIT;
	}
	isp.running = true;
	lost = false;
	return 0;
}

EXPORT FH_SINT32 API_ISP_Init(FH_VOID)
{
	int ret;

	pthread_mutex_lock(&lock);
	ret = start();
	pthread_mutex_unlock(&lock);
	return ret;
}

EXPORT FH_SINT32 API_ISP_Pause(FH_VOID)
{
	int ret = FH_ERR_ISP_NOT_INITED;

	pthread_mutex_lock(&lock);
	if (isp.running) {
		xioctl(FH_ISP_STOP, NULL);
		isp.running = false;
	}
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
	sat_set = blc_set = false;
	mirrored = flipped = false;
	pthread_mutex_unlock(&lock);
	return 0;
}

static unsigned int by_gain(unsigned int lo, unsigned int hi, unsigned int frac)
{
	return (lo * (256 - frac) + hi * frac) / 256;
}

/* What the caller has set in place of the tuning's own values */
static void caller_settings(void)
{
	struct isp_tuning *t = &isp.tuning;
	unsigned int gain = clamp_u32(ae_controller_total_gain(&isp.ae), 64,
				      (64 << (GAIN_NODES - 1)) - 1);
	unsigned int node = 25 - __builtin_clz(gain);
	unsigned int frac = (gain - (64 << node)) * 4 >> node, i;

	if (sat_set) {
		t->sat = sat_cfg.bGainMappingEn ?
			 by_gain(sat_cfg.u08SatMap[node],
				 sat_cfg.u08SatMap[node + 1], frac) :
			 sat_cfg.u08Sat;
	}
	if (blc_set) {
		const FH_UINT16 *c = &blc_attr.u16BlcChannel0;

		for (i = 0; i < 4; i++) {
			unsigned int v = blc_attr.bGainmappingEn ?
				by_gain(blc_attr.u16Blc[node],
					blc_attr.u16Blc[node + 1], frac) :
				blc_attr.u16ChannelMode ? c[i] :
				blc_attr.u16Blclv;

			t->black[i] = clamp_u32(v, 0, 1023);
		}
	}
}

/* Between the picture's start and its end */
static void picture_started(uint32_t starts)
{
	unsigned int done = isp.filling;
	bool each = starts - isp.starts == 1;

	isp.starts = starts;
	if (starts - isp.first == 2)
		regs_nr3d_history(&isp);

	/*
	 * The address is taken at a picture's start. After one that was
	 * missed only the slot in the register is known to be in use.
	 */
	isp.filling = isp.next;
	isp.next ^= 1;
	each = each && isp.filling != done;
	if (each)
		regs_read_grid(&isp, done, &isp.grid);
	regs_stats_slot(&isp, isp.next);

	if (!each)
		return;
	isp.grid.sequence = starts;
	isp.have_grid = true;
	three_a_run(&isp, &sensor);
	caller_settings();
}

EXPORT FH_SINT32 API_ISP_Run(FH_VOID)
{
	struct fh_isp_event ev = {
		.what = FH_ISP_WAIT_START, .timeout_ms = WAIT_MS,
	};
	uint32_t ends;
	int ret;

	pthread_mutex_lock(&lock);
	if (!isp.running) {
		ret = isp.fd < 0 ? FH_ERR_ISP_NOT_INITED : 0;
		pthread_mutex_unlock(&lock);
		usleep(10000);
		return ret;
	}
	ev.since = isp.starts;
	pthread_mutex_unlock(&lock);

	ret = xioctl(FH_ISP_WAIT, &ev);
	pthread_mutex_lock(&lock);
	lost = ret && isp.running;
	if (ret || !isp.running) {
		pthread_mutex_unlock(&lock);
		return ret ? FH_ERR_WAIT_PICEND_FAILED : 0;
	}
	ends = ev.ends;
	if (sensor.cb)
		picture_started(ev.starts);
	pthread_mutex_unlock(&lock);

	ev.what = FH_ISP_WAIT_END;
	ev.since = ends;
	xioctl(FH_ISP_WAIT, &ev);
	pthread_mutex_lock(&lock);
	if (isp.running) {
		isp.motion_blocks = regs_motion_blocks(&isp);
		regs_apply(&isp, false);
	}
	pthread_mutex_unlock(&lock);

	return 0;
}

/* An error has the caller restart the input */
EXPORT FH_SINT32 API_ISP_DetectPicSize(FH_VOID)
{
	return lost ? FH_ERR_ISP_UNEXPECTED_PIC_SIZE : 0;
}

EXPORT FH_SINT32 API_ISP_GetAeInfo(ISP_AE_INFO *pstAeInfo)
{
	const struct ae_controller *ae = &isp.ae;

	if (!pstAeInfo)
		return FH_ERR_NULL_POINTER;
	memset(pstAeInfo, 0, sizeof(*pstAeInfo));
	pthread_mutex_lock(&lock);
	pstAeInfo->u32Intt = ae->current_exposure_lines;
	pstAeInfo->u32IspGain = ae->current_digital_gain;
	pstAeInfo->u32IspGainShift = 6;
	pstAeInfo->u32SensorGain = ae->current_analog_gain;
	pstAeInfo->u32TotalGain = ae_controller_total_gain(ae);
	pthread_mutex_unlock(&lock);
	return 0;
}

EXPORT FH_SINT32 API_ISP_GetAeCfg(AE_DEFAULT_CFG *pstAeDefaultCfg)
{
	const struct ae_controller *ae = &isp.ae;

	if (!pstAeDefaultCfg)
		return FH_ERR_NULL_POINTER;
	memset(pstAeDefaultCfg, 0, sizeof(*pstAeDefaultCfg));
	pthread_mutex_lock(&lock);
	pstAeDefaultCfg->bAscEn = FH_TRUE;
	pstAeDefaultCfg->bAgcEn = FH_TRUE;
	pstAeDefaultCfg->u08LumaRef = ae->config.target_luma / 16;
	pstAeDefaultCfg->u16DgainMax = ae->digital_gain.max;
	pstAeDefaultCfg->u16SensorGainMax = ae->gain.max;
	pstAeDefaultCfg->u16InttMax = ae->exposure.max;
	pstAeDefaultCfg->u08InttMin = ae->exposure.min;
	pthread_mutex_unlock(&lock);
	return 0;
}

/* Nine blocks, three by three, of 12-bit luma */
EXPORT FH_SINT32 API_ISP_GetAeStat(ISP_AE_STAT *pstAeStat)
{
	static const unsigned char edge[4] = { 0, 5, 11, 16 };
	const struct fh8626_grid *g = &isp.grid;
	unsigned int block, x, y;

	if (!pstAeStat)
		return FH_ERR_NULL_POINTER;
	memset(pstAeStat, 0, sizeof(*pstAeStat));
	pthread_mutex_lock(&lock);
	for (block = 0; isp.have_grid && block < 9; block++) {
		uint32_t sum = 0, cells = 0;
		unsigned int px = isp.width / 16 * (isp.height / 16);

		for (y = edge[block / 3]; y < edge[block / 3 + 1]; y++) {
			for (x = edge[block % 3]; x < edge[block % 3 + 1]; x++) {
				unsigned int i = y * GRID_COLS + x;

				sum += (77U * g->r[i] + 150U * g->g[i] +
					29U * g->b[i]) >> 8;
				cells++;
			}
		}
		pstAeStat->stAeStat1.u32Cnt[block] = cells * px;
		pstAeStat->stAeStat1.u32SumLuma[block] =
			(uint64_t)sum * px / 16;
	}
	pthread_mutex_unlock(&lock);
	return isp.have_grid ? 0 : FH_ERR_ISP_NOT_INITED;
}

EXPORT FH_SINT32 API_ISP_GetSaturation(ISP_SAT_CFG *pstCeCfg)
{
	unsigned int i;

	if (!pstCeCfg)
		return FH_ERR_NULL_POINTER;
	if (sat_set) {
		*pstCeCfg = sat_cfg;
		return 0;
	}
	memset(pstCeCfg, 0, sizeof(*pstCeCfg));
	pstCeCfg->bGainMappingEn = FH_TRUE;
	pstCeCfg->u08Sat = 64;
	for (i = 0; i < GAIN_NODES; i++)
		pstCeCfg->u08SatMap[i] = isp_tuning_saturation(64 << i);
	return 0;
}

EXPORT FH_SINT32 API_ISP_SetSaturation(ISP_SAT_CFG *pstCeCfg)
{
	if (!pstCeCfg)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	sat_cfg = *pstCeCfg;
	sat_set = true;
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
		pstBlcAttr->u16Blclv = isp.tuning.black[0];
		pstBlcAttr->u16BlcChannel0 = isp.tuning.black[0];
		pstBlcAttr->u16BlcChannel1 = isp.tuning.black[1];
		pstBlcAttr->u16BlcChannel2 = isp.tuning.black[2];
		pstBlcAttr->u16BlcChannel3 = isp.tuning.black[3];
		for (i = 0; i < GAIN_NODES; i++)
			pstBlcAttr->u16Blc[i] = isp.tuning.black[0];
	}
	pthread_mutex_unlock(&lock);
	return 0;
}

EXPORT FH_SINT32 API_ISP_SetBlcAttr(ISP_BLC_ATTR *pstBlcAttr)
{
	if (!pstBlcAttr)
		return FH_ERR_NULL_POINTER;
	pthread_mutex_lock(&lock);
	blc_attr = *pstBlcAttr;
	blc_set = true;
	pthread_mutex_unlock(&lock);
	return 0;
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
			isp.bayer = turned_bayer = bayer;
		}
	}
	pthread_mutex_unlock(&lock);
	return ret;
}

EXPORT FH_SINT32 API_ISP_SetMirrorAndflip(FH_BOOL mirror, FH_BOOL flip)
{
	return API_ISP_SetMirrorAndflipEx(mirror, flip, isp.bayer);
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
	static char version[] = "OpenIPC libisp for FH8626V100";

	if (print_enable)
		puts(version);
	return version;
}
