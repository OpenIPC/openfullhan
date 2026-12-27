// SPDX-License-Identifier: GPL-2.0-only
/*
 * FH_VPSS_*: the scaler's channels
 *
 * A thread a channel takes its pictures, has the encoders bound to it code
 * them, and gives them back.
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <errno.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "dsp.h"
#include "map.h"

#define MAX_MAPS	FH_VPU_MAX_BUFFERS
#define HOLD_US		500000

struct vpss_chn {
	FH_SIZE size;
	FH_FRAMERATE rate;
	bool open;
	bool stop;
	pthread_t thread;
	unsigned int bound;	/* encoder channels */
	unsigned int stride;
	unsigned int buf_size;
	uint64_t due;

	/* FH_VPSS_GetChnFrame(): asked for, given, still the caller's */
	bool wanted;
	bool given;
	struct fh_vpu_frame held;

	struct {
		uint32_t addr;
		void *virt;
	} map[MAX_MAPS];
};

static struct {
	/* Opens and closes; taken before the other */
	pthread_mutex_t setup;
	pthread_mutex_t lock;
	pthread_cond_t cond;
	int fd;
	FH_VPU_SIZE vi;
	struct vpss_chn chn[NUM_VPSS];
} vpss = {
	.setup = PTHREAD_MUTEX_INITIALIZER,
	.lock = PTHREAD_MUTEX_INITIALIZER,
	.cond = PTHREAD_COND_INITIALIZER,
	.fd = -1,
};

static bool vpss_ready(void)
{
	if (vpss.fd < 0)
		vpss.fd = media_open();

	return vpss.fd >= 0;
}

/* Whether the channel's rate has a picture at this time */
static bool vpss_due(struct vpss_chn *chn, uint64_t now)
{
	uint64_t step;

	if (!chn->rate.frame_count || !chn->rate.frame_time)
		return true;

	step = 1000000ull * chn->rate.frame_time / chn->rate.frame_count;
	/* 5 ms for the input's own unevenness */
	if (chn->due && now + 5000 < chn->due)
		return false;
	chn->due = chn->due && now < chn->due + step ? chn->due + step :
		   now + step;

	return true;
}

static void *vpss_thread(void *arg)
{
	struct vpss_chn *chn = arg;
	unsigned int index = chn - vpss.chn, bound, i;

	for (;;) {
		struct fh_vpu_frame frame = {
			.channel = index, .timeout_ms = 200,
		};
		struct picture pic;
		bool given = false;
		int ret;

		ret = media_ioctl(vpss.fd, FH_VPU_GET, &frame);

		pthread_mutex_lock(&vpss.lock);
		if (chn->stop) {
			pthread_mutex_unlock(&vpss.lock);
			if (!ret)
				media_ioctl(vpss.fd, FH_VPU_PUT, &frame);
			return NULL;
		}
		bound = chn->bound;
		if (!ret && !vpss_due(chn, frame.time_us))
			bound = 0;
		pic.width = chn->size.u32Width;
		pic.height = chn->size.u32Height;
		pic.stride = chn->stride;
		pthread_mutex_unlock(&vpss.lock);
		if (ret)
			continue;

		pic.luma = frame.luma;
		pic.chroma = frame.chroma;
		pic.time_us = frame.time_us;
		for (i = 0; i < NUM_VENC; i++)
			if (bound & 1u << i)
				venc_encode(i, &pic);

		pthread_mutex_lock(&vpss.lock);
		if (chn->given && frame.time_us - chn->held.time_us > HOLD_US) {
			media_ioctl(vpss.fd, FH_VPU_PUT, &chn->held);
			chn->given = false;
		}
		if (chn->wanted) {
			chn->held = frame;
			chn->wanted = false;
			chn->given = given = true;
			pthread_cond_broadcast(&vpss.cond);
		}
		pthread_mutex_unlock(&vpss.lock);
		if (!given)
			media_ioctl(vpss.fd, FH_VPU_PUT, &frame);
	}
}

static void vpss_close(struct vpss_chn *chn)
{
	struct fh_vpu_channel cfg = { .channel = chn - vpss.chn };
	int i;

	if (!chn->open)
		return;

	pthread_mutex_lock(&vpss.lock);
	chn->stop = true;
	pthread_cond_broadcast(&vpss.cond);
	pthread_mutex_unlock(&vpss.lock);
	pthread_join(chn->thread, NULL);

	for (i = 0; i < MAX_MAPS; i++) {
		if (chn->map[i].virt)
			munmap(chn->map[i].virt, chn->buf_size);
		chn->map[i].virt = NULL;
	}
	chn->given = false;
	chn->wanted = false;
	media_ioctl(vpss.fd, FH_VPU_CHANNEL, &cfg);
	chn->open = false;
}

/* Of a picture a caller has from FH_VPSS_GetChnFrame, or 0 */
unsigned int vpss_stride(uint32_t luma)
{
	unsigned int i, stride = 0;

	pthread_mutex_lock(&vpss.lock);
	for (i = 0; i < NUM_VPSS; i++)
		if (vpss.chn[i].given && vpss.chn[i].held.luma == luma)
			stride = vpss.chn[i].stride;
	pthread_mutex_unlock(&vpss.lock);

	return stride;
}

void vpss_exit(void)
{
	int i;

	pthread_mutex_lock(&vpss.setup);
	for (i = NUM_VPSS - 1; i >= 0; i--) {
		vpss_close(&vpss.chn[i]);
		vpss.chn[i].bound = 0;
		memset(&vpss.chn[i].rate, 0, sizeof(vpss.chn[i].rate));
	}
	if (vpss.fd >= 0)
		close(vpss.fd);
	vpss.fd = -1;
	pthread_mutex_unlock(&vpss.setup);
}

int vpss_bind(unsigned int chn, unsigned int venc)
{
	vpss_unbind(venc);
	pthread_mutex_lock(&vpss.lock);
	vpss.chn[chn].bound |= 1u << venc;
	pthread_mutex_unlock(&vpss.lock);

	return RETURN_OK;
}

void vpss_unbind(unsigned int venc)
{
	int i;

	pthread_mutex_lock(&vpss.lock);
	for (i = 0; i < NUM_VPSS; i++)
		vpss.chn[i].bound &= ~(1u << venc);
	pthread_mutex_unlock(&vpss.lock);
}

void vpss_unbind_all(unsigned int chn)
{
	pthread_mutex_lock(&vpss.lock);
	vpss.chn[chn].bound = 0;
	pthread_mutex_unlock(&vpss.lock);
}

EXPORT FH_SINT32 FH_VPSS_SetViAttr(FH_VPU_SIZE *attr)
{
	struct fh_vpu_input in;
	int ret;

	if (!attr)
		return PARAM_NULL;

	in.width = attr->vi_size.u32Width;
	in.height = attr->vi_size.u32Height;
	pthread_mutex_lock(&vpss.setup);
	if (!vpss_ready())
		ret = OPEN_DEVICE_ERR;
	else
		ret = media_ioctl(vpss.fd, FH_VPU_INPUT, &in) ? PARAM_ERR : 0;
	if (!ret)
		vpss.vi = *attr;
	pthread_mutex_unlock(&vpss.setup);

	return ret;
}

EXPORT FH_SINT32 FH_VPSS_GetViAttr(FH_VPU_SIZE *attr)
{
	if (!attr)
		return PARAM_NULL;
	if (!vpss.vi.vi_size.u32Width)
		return NOT_INIT;
	*attr = vpss.vi;

	return RETURN_OK;
}

EXPORT FH_SINT32 FH_VPSS_Enable(FH_VPU_VI_MODE mode)
{
	/* The scaler runs when the image processor does */
	return mode == VPU_MODE_ISP ? RETURN_OK : NOT_SUPPORT;
}

EXPORT FH_SINT32 FH_VPSS_Disable(void)
{
	return RETURN_OK;
}

EXPORT FH_SINT32 FH_VPSS_Reset(void)
{
	return RETURN_OK;
}

EXPORT FH_SINT32 FH_VPSS_SetChnAttr(FH_UINT32 chan,
				    const FH_VPU_CHN_CONFIG *cfg)
{
	const FH_SIZE *size;
	int ret = RETURN_OK;

	if (chan >= NUM_VPSS)
		return CHAN_ERR;
	if (!cfg)
		return PARAM_NULL;

	size = &cfg->vpu_chn_size;
	if (!size->u32Width || size->u32Width % 16 || !size->u32Height ||
	    size->u32Height % 2)
		return ALIGN_ERR;

	pthread_mutex_lock(&vpss.setup);
	if (vpss.chn[chan].open)
		ret = MODULE_ENABLE_ERR;
	else
		vpss.chn[chan].size = *size;
	pthread_mutex_unlock(&vpss.setup);

	return ret;
}

EXPORT FH_SINT32 FH_VPSS_GetChnAttr(FH_UINT32 chan, FH_VPU_CHN_CONFIG *cfg)
{
	if (chan >= NUM_VPSS)
		return CHAN_ERR;
	if (!cfg)
		return PARAM_NULL;
	cfg->vpu_chn_size = vpss.chn[chan].size;

	return RETURN_OK;
}

EXPORT FH_SINT32 FH_VPSS_SetVOMode(FH_UINT32 chan, FH_VPU_VO_MODE mode)
{
	(void)mode;

	/* Pictures are always lines: that suits the encoder too */
	return chan < NUM_VPSS ? RETURN_OK : CHAN_ERR;
}

EXPORT FH_SINT32 FH_VPSS_OpenChn(FH_UINT32 chan)
{
	struct vpss_chn *chn;
	struct fh_vpu_channel cfg;
	int ret = RETURN_OK;

	if (chan >= NUM_VPSS)
		return CHAN_ERR;

	chn = &vpss.chn[chan];
	pthread_mutex_lock(&vpss.setup);
	if (chn->open)
		goto unlock;
	if (!vpss_ready()) {
		ret = OPEN_DEVICE_ERR;
		goto unlock;
	}

	cfg.channel = chan;
	cfg.width = chn->size.u32Width;
	cfg.height = chn->size.u32Height;
	cfg.buffers = 4;
	ret = media_ioctl(vpss.fd, FH_VPU_CHANNEL, &cfg);
	if (ret == -ENOMEM) {
		cfg.buffers = 3;
		ret = media_ioctl(vpss.fd, FH_VPU_CHANNEL, &cfg);
	}
	if (ret) {
		ret = ret == -ENOMEM ? MEM_NULL : PARAM_ERR;
		goto unlock;
	}

	chn->stride = cfg.stride;
	chn->buf_size = cfg.size;
	chn->stop = false;
	chn->due = 0;
	if (pthread_create(&chn->thread, NULL, vpss_thread, chn)) {
		cfg.buffers = 0;
		media_ioctl(vpss.fd, FH_VPU_CHANNEL, &cfg);
		ret = SDK_ERR;
		goto unlock;
	}
	chn->open = true;

unlock:
	pthread_mutex_unlock(&vpss.setup);

	return ret;
}

EXPORT FH_SINT32 FH_VPSS_CloseChn(FH_UINT32 chan)
{
	if (chan >= NUM_VPSS)
		return CHAN_ERR;

	pthread_mutex_lock(&vpss.setup);
	vpss_close(&vpss.chn[chan]);
	pthread_mutex_unlock(&vpss.setup);

	return RETURN_OK;
}

EXPORT FH_SINT32 FH_VPSS_SetFramectrl(FH_UINT32 chan, const FH_FRAMERATE *rate)
{
	if (chan >= NUM_VPSS)
		return CHAN_ERR;
	if (!rate)
		return PARAM_NULL;

	pthread_mutex_lock(&vpss.lock);
	vpss.chn[chan].rate = *rate;
	vpss.chn[chan].due = 0;
	pthread_mutex_unlock(&vpss.lock);

	return RETURN_OK;
}

EXPORT FH_SINT32 FH_VPSS_GetFramectrl(FH_UINT32 chan, FH_FRAMERATE *rate)
{
	if (chan >= NUM_VPSS)
		return CHAN_ERR;
	if (!rate)
		return PARAM_NULL;
	*rate = vpss.chn[chan].rate;

	return RETURN_OK;
}

static void *vpss_map(struct vpss_chn *chn, uint32_t addr)
{
	int i;

	for (i = 0; i < MAX_MAPS; i++) {
		if (chn->map[i].virt && chn->map[i].addr == addr)
			return chn->map[i].virt;
		if (!chn->map[i].virt) {
			void *virt = map_shared(vpss.fd, chn->buf_size,
						PROT_READ | PROT_WRITE, addr);

			if (virt == MAP_FAILED)
				return NULL;
			chn->map[i].virt = virt;
			chn->map[i].addr = addr;
			return virt;
		}
	}

	return NULL;
}

/* The next picture. It stays the caller's until the next call or HOLD_US. */
EXPORT FH_SINT32 FH_VPSS_GetChnFrame(FH_UINT32 chan, FH_VPU_STREAM *stream)
{
	struct timespec until;
	struct vpss_chn *chn;
	uint8_t *virt;
	int ret = 0;

	if (chan >= NUM_VPSS)
		return CHAN_ERR;
	if (!stream)
		return PARAM_NULL;

	chn = &vpss.chn[chan];
	pthread_mutex_lock(&vpss.setup);
	if (!chn->open) {
		pthread_mutex_unlock(&vpss.setup);
		return NOT_READY;
	}

	clock_gettime(CLOCK_REALTIME, &until);
	until.tv_sec++;
	pthread_mutex_lock(&vpss.lock);
	if (chn->given)
		media_ioctl(vpss.fd, FH_VPU_PUT, &chn->held);
	chn->given = false;
	chn->wanted = true;
	while (!chn->given && !ret)
		ret = pthread_cond_timedwait(&vpss.cond, &vpss.lock, &until);
	chn->wanted = false;
	if (!chn->given) {
		pthread_mutex_unlock(&vpss.lock);
		pthread_mutex_unlock(&vpss.setup);
		return NOT_READY;
	}

	virt = vpss_map(chn, chn->held.luma);
	memset(stream, 0, sizeof(*stream));
	stream->pixelFormat = PIXEL_FORMAT_420;
	stream->stride = chn->stride;
	stream->size = chn->size;
	stream->time_stamp = chn->held.time_us;
	stream->yluma.base = chn->held.luma;
	stream->yluma.vbase = virt;
	stream->yluma.size = chn->stride * chn->size.u32Height;
	stream->chroma.base = chn->held.chroma;
	stream->chroma.vbase = virt ?
		virt + (chn->held.chroma - chn->held.luma) : NULL;
	stream->chroma.size = stream->yluma.size / 2;
	pthread_mutex_unlock(&vpss.lock);
	pthread_mutex_unlock(&vpss.setup);

	return virt ? RETURN_OK : MEM_NULL;
}
