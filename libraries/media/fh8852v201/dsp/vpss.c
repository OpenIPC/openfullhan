// SPDX-License-Identifier: GPL-2.0-only
/*
 * FH_VPSS_*: the scaler's channels
 *
 * A thread a channel takes its pictures, has the encoders bound to it code
 * them, and gives them back. A caller can have two of a channel's pictures:
 * the last from FH_VPSS_GetChnFrame() and one it locks.
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <errno.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "dsp.h"
#include "map.h"
#include "boxes.h"

#define MAX_MAPS	FH_VPU_MAX_BUFFERS
#define HOLD_US		500000

enum { HOLD_GET, HOLD_LOCK, HOLDS };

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

	struct vpss_box box[VPSS_BOXES];
	unsigned int boxes, pic_width, pic_height;

	/* What callers asked for, and what they have */
	struct vpss_hold {
		bool wanted;
		bool given;
		struct fh_vpu_frame frame;
	} hold[HOLDS];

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

static void vpss_put(struct vpss_hold *hold)
{
	if (hold->given)
		media_ioctl(vpss.fd, FH_VPU_PUT, &hold->frame);
	hold->given = false;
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

static uint8_t vpss_mix(uint8_t old, uint8_t new, uint8_t alpha)
{
	return alpha == 255 ? new :
	       (old * (255 - alpha) + new * alpha + 127) / 255;
}

static uint8_t vpss_clip(int value, int max)
{
	return value < 16 ? 16 : value > max ? max : value;
}

/* Even edges, inside the picture; the colours as the overlay makes them */
static void vpss_fill(struct vpss_chn *chn, uint8_t *luma, uint8_t *chroma,
		      unsigned int x0, unsigned int y0, unsigned int x1,
		      unsigned int y1, const struct vpss_box *box)
{
	int r = box->red, g = box->green, b = box->blue;
	uint8_t color[3] = {
		vpss_clip((77 * r + 150 * g + 29 * b) >> 8, 235),
		vpss_clip((-43 * r - 85 * g + 128 * b + 32768) >> 8, 240),
		vpss_clip((128 * r - 107 * g - 21 * b + 32768) >> 8, 240),
	};
	unsigned int x, y;
	uint8_t *row;

	for (y = y0; y < y1; y++) {
		row = luma + y * chn->stride;
		if (box->alpha == 255) {
			memset(row + x0, color[0], x1 - x0);
			continue;
		}
		for (x = x0; x < x1; x++)
			row[x] = vpss_mix(row[x], color[0], box->alpha);
	}
	for (y = y0 / 2; y < y1 / 2; y++) {
		row = chroma + y * chn->stride;
		for (x = x0; x < x1; x++)
			row[x] = vpss_mix(row[x], color[1 + x % 2],
					  box->alpha);
	}
}

/* With vpss.lock */
static void vpss_draw(struct vpss_chn *chn, const struct fh_vpu_frame *frame)
{
	unsigned int width = chn->size.u32Width, height = chn->size.u32Height;
	uint8_t *luma, *chroma;
	unsigned int i;

	if (!chn->boxes)
		return;
	luma = vpss_map(chn, frame->luma);
	if (!luma)
		return;
	chroma = luma + (frame->chroma - frame->luma);

	for (i = 0; i < chn->boxes; i++) {
		const struct vpss_box *b = &chn->box[i];
		unsigned int x0, y0, x1, y1, line;

		x0 = b->x * width / chn->pic_width & ~1;
		y0 = b->y * height / chn->pic_height & ~1;
		x1 = (b->x + b->width) * width / chn->pic_width & ~1;
		y1 = (b->y + b->height) * height / chn->pic_height & ~1;
		line = (b->line * width / chn->pic_width + 1) & ~1;
		if (!line)
			line = 2;
		if (x1 > width || y1 > height || x0 >= x1 || y0 >= y1)
			continue;
		if (x1 - x0 <= 2 * line || y1 - y0 <= 2 * line) {
			vpss_fill(chn, luma, chroma, x0, y0, x1, y1, b);
			continue;
		}
		vpss_fill(chn, luma, chroma, x0, y0, x1, y0 + line, b);
		vpss_fill(chn, luma, chroma, x0, y1 - line, x1, y1, b);
		vpss_fill(chn, luma, chroma, x0, y0 + line, x0 + line,
			  y1 - line, b);
		vpss_fill(chn, luma, chroma, x1 - line, y0 + line, x1,
			  y1 - line, b);
	}
}

EXPORT int fh_vpss_boxes(unsigned int chan, uint32_t pic_width,
			 uint32_t pic_height, const struct vpss_box *boxes,
			 unsigned int num)
{
	struct vpss_chn *chn;

	if (chan >= NUM_VPSS)
		return CHAN_ERR;
	if (num > VPSS_BOXES || !pic_width || !pic_height)
		return PARAM_ERR;

	chn = &vpss.chn[chan];
	pthread_mutex_lock(&vpss.lock);
	if (num)
		memcpy(chn->box, boxes, num * sizeof(*boxes));
	chn->boxes = num;
	chn->pic_width = pic_width;
	chn->pic_height = pic_height;
	pthread_mutex_unlock(&vpss.lock);

	return RETURN_OK;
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
		if (!ret)
			vpss_draw(chn, &frame);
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
		if (chn->hold[HOLD_GET].given && frame.time_us -
		    chn->hold[HOLD_GET].frame.time_us > HOLD_US)
			vpss_put(&chn->hold[HOLD_GET]);
		for (i = 0; i < HOLDS && !given; i++) {
			if (!chn->hold[i].wanted)
				continue;
			chn->hold[i].frame = frame;
			chn->hold[i].wanted = false;
			chn->hold[i].given = given = true;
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
	memset(chn->hold, 0, sizeof(chn->hold));
	media_ioctl(vpss.fd, FH_VPU_CHANNEL, &cfg);
	chn->open = false;
}

/* Of a picture a caller has, or 0 */
unsigned int vpss_stride(uint32_t luma)
{
	unsigned int i, k, stride = 0;

	pthread_mutex_lock(&vpss.lock);
	for (i = 0; i < NUM_VPSS; i++)
		for (k = 0; k < HOLDS; k++)
			if (vpss.chn[i].hold[k].given &&
			    vpss.chn[i].hold[k].frame.luma == luma)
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

/* Waits for the next picture; the channel is open and vpss.lock held */
static bool vpss_wait(struct vpss_hold *hold, unsigned int ms)
{
	struct timespec until;
	int ret = 0;

	clock_gettime(CLOCK_REALTIME, &until);
	until.tv_sec += ms / 1000;
	until.tv_nsec += ms % 1000 * 1000000;
	if (until.tv_nsec >= 1000000000) {
		until.tv_nsec -= 1000000000;
		until.tv_sec++;
	}
	hold->wanted = true;
	while (!hold->given && !ret)
		ret = pthread_cond_timedwait(&vpss.cond, &vpss.lock, &until);
	hold->wanted = false;

	return hold->given;
}

static int vpss_hold(FH_UINT32 chan, unsigned int which, unsigned int ms,
		     struct fh_vpu_frame *frame, uint8_t **virt)
{
	struct vpss_chn *chn = &vpss.chn[chan];
	struct vpss_hold *hold = &chn->hold[which];
	int ret = RETURN_OK;

	pthread_mutex_lock(&vpss.setup);
	pthread_mutex_lock(&vpss.lock);
	if (!chn->open || (which == HOLD_LOCK && hold->given)) {
		ret = NOT_READY;
		goto unlock;
	}
	vpss_put(hold);
	if (!vpss_wait(hold, ms)) {
		ret = NOT_READY;
		goto unlock;
	}

	*frame = hold->frame;
	*virt = vpss_map(chn, frame->luma);
	if (!*virt) {
		vpss_put(hold);
		ret = MEM_NULL;
	}

unlock:
	pthread_mutex_unlock(&vpss.lock);
	pthread_mutex_unlock(&vpss.setup);

	return ret;
}

/* The next picture. It stays the caller's until the next call or HOLD_US. */
EXPORT FH_SINT32 FH_VPSS_GetChnFrame(FH_UINT32 chan, FH_VPU_STREAM *stream)
{
	struct fh_vpu_frame frame;
	struct vpss_chn *chn;
	uint8_t *virt;
	int ret;

	if (chan >= NUM_VPSS)
		return CHAN_ERR;
	if (!stream)
		return PARAM_NULL;
	ret = vpss_hold(chan, HOLD_GET, 1000, &frame, &virt);
	if (ret)
		return ret;

	chn = &vpss.chn[chan];
	memset(stream, 0, sizeof(*stream));
	stream->pixelFormat = PIXEL_FORMAT_420;
	stream->stride = chn->stride;
	stream->size = chn->size;
	stream->time_stamp = frame.time_us;
	stream->yluma.base = frame.luma;
	stream->yluma.vbase = virt;
	stream->yluma.size = chn->stride * chn->size.u32Height;
	stream->chroma.base = frame.chroma;
	stream->chroma.vbase = virt + (frame.chroma - frame.luma);
	stream->chroma.size = stream->yluma.size / 2;

	return RETURN_OK;
}

/* A picture that stays the caller's until it is unlocked */
EXPORT FH_SINT32 FH_VPSS_LockChnFrameAdv(FH_UINT32 chan,
					 FH_VPU_STREAM_ADV *stream,
					 FH_UINT32 timeout_ms,
					 FH_UINT32 *handle)
{
	struct fh_vpu_frame frame;
	struct vpss_chn *chn;
	FH_VPU_YC_DATA *yc;
	uint8_t *virt;
	int ret;

	if (chan >= NUM_VPSS)
		return CHAN_ERR;
	if (!stream || !handle)
		return PARAM_NULL;
	ret = vpss_hold(chan, HOLD_LOCK, timeout_ms, &frame, &virt);
	if (ret)
		return ret;

	chn = &vpss.chn[chan];
	memset(stream, 0, sizeof(*stream));
	stream->data_format = VPU_VOMODE_SCAN;
	stream->size = chn->size;
	stream->time_stamp = frame.time_us;
	yc = &stream->frm_scan;
	yc->luma.data.base = frame.luma;
	yc->luma.data.vbase = virt;
	yc->luma.data.size = chn->stride * chn->size.u32Height;
	yc->luma.stride = chn->stride;
	yc->chroma.data.base = frame.chroma;
	yc->chroma.data.vbase = virt + (frame.chroma - frame.luma);
	yc->chroma.data.size = yc->luma.data.size / 2;
	yc->chroma.stride = chn->stride;
	*handle = frame.luma;

	return RETURN_OK;
}

EXPORT FH_SINT32 FH_VPSS_UnlockChnFrameAdv(FH_UINT32 chan, FH_UINT32 handle)
{
	struct vpss_hold *hold;
	int ret = PARAM_ERR;

	if (chan >= NUM_VPSS)
		return CHAN_ERR;

	hold = &vpss.chn[chan].hold[HOLD_LOCK];
	pthread_mutex_lock(&vpss.lock);
	if (hold->given && hold->frame.luma == handle) {
		vpss_put(hold);
		ret = RETURN_OK;
	}
	pthread_mutex_unlock(&vpss.lock);

	return ret;
}

/* Nothing is shown over the picture but what libadvapi_osd puts there */
EXPORT FH_SINT32 FH_VPSS_GetGlbGraphV2(FH_VPU_LOGOV2 *graph)
{
	FH_UINT32 index;

	if (!graph)
		return PARAM_NULL;
	index = graph->logo_idx;
	memset(graph, 0, sizeof(*graph));
	graph->logo_idx = index;

	return RETURN_OK;
}
