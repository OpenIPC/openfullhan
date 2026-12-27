// SPDX-License-Identifier: GPL-2.0-only
/*
 * libacw_mpi: the microphone and the speaker
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "acw/acw_mpi.h"
#include "fh_audio_uapi.h"

#define EXPORT __attribute__((visibility("default")))

/* Whoever opens or closes the device holds it for writing */
static pthread_rwlock_t lock = PTHREAD_RWLOCK_INITIALIZER;
static int fd = -1;
static unsigned int period;

static int audio_ioctl(unsigned long cmd, void *arg)
{
	int ret;

	do {
		ret = ioctl(fd, cmd, arg);
	} while (ret < 0 && errno == EINTR);

	return ret;
}

static int call(unsigned long cmd, void *arg)
{
	int ret = FH_AC_ERR_NOT_INIT;

	pthread_rwlock_rdlock(&lock);
	if (fd >= 0)
		ret = audio_ioctl(cmd, arg);
	pthread_rwlock_unlock(&lock);

	return ret;
}

EXPORT FH_SINT32 FH_AC_Init(void)
{
	int ret = 0;

	pthread_rwlock_wrlock(&lock);
	if (fd < 0) {
		fd = open("/dev/fh_audio", O_RDWR | O_CLOEXEC);
		period = 0;
		if (fd < 0) {
			perror("libacw_mpi: /dev/fh_audio");
			ret = FH_AC_ERR_OPEN;
		}
	}
	pthread_rwlock_unlock(&lock);

	return ret;
}

EXPORT FH_SINT32 FH_AC_DeInit(void)
{
	/* Whoever waits for a frame or for room lets go of the lock */
	call(FH_AUDIO_STOP, NULL);
	call(FH_AUDIO_OUT_STOP, NULL);

	pthread_rwlock_wrlock(&lock);
	if (fd >= 0)
		close(fd);
	fd = -1;
	pthread_rwlock_unlock(&lock);

	return 0;
}

EXPORT FH_SINT32 FH_AC_Set_Config(FH_AC_CONFIG *config)
{
	struct fh_audio_config cfg;
	uint32_t level;
	int ret = FH_AC_ERR_NOT_INIT;
	int out;

	if (!config)
		return FH_AC_ERR_PARAM;
	if (config->io_type > FH_AC_LINE_OUT || config->bit_width != 16 ||
	    config->enc_type || config->channels != 1) {
		fprintf(stderr, "libacw_mpi: only 16-bit mono PCM\n");
		return FH_AC_ERR_PARAM;
	}

	out = config->io_type >= FH_AC_SPK_OUT;
	cfg.input = config->io_type % 2 ? FH_AUDIO_LINE : FH_AUDIO_MIC;
	cfg.rate = config->sample_rate;
	cfg.period = config->period_size;
	level = config->volume;

	pthread_rwlock_wrlock(&lock);
	if (fd >= 0) {
		ret = audio_ioctl(out ? FH_AUDIO_OUT_CONFIG : FH_AUDIO_CONFIG,
				  &cfg);
		if (!ret)
			ret = audio_ioctl(out ? FH_AUDIO_OUT_GAIN :
						FH_AUDIO_GAIN, &level);
		if (!ret && !out)
			period = cfg.period;
	}
	pthread_rwlock_unlock(&lock);

	return ret;
}

EXPORT FH_SINT32 FH_AC_AI_Enable(void)
{
	return call(FH_AUDIO_START, NULL);
}

EXPORT FH_SINT32 FH_AC_AI_Disable(void)
{
	return call(FH_AUDIO_STOP, NULL);
}

EXPORT FH_SINT32 FH_AC_AI_SetVol(FH_UINT32 volume)
{
	uint32_t level = volume;

	return call(FH_AUDIO_GAIN, &level);
}

EXPORT FH_SINT32 FH_AC_AI_MICIN_SetVol(FH_UINT32 volume)
{
	uint32_t boost = volume;

	return call(FH_AUDIO_BOOST, &boost);
}

EXPORT FH_SINT32 FH_AC_AI_GetFrameWithPts(FH_AC_FRAME *frame, FH_UINT64 *pts)
{
	struct fh_audio_frame f = { 0 };
	int ret = FH_AC_ERR_NOT_INIT;

	if (!frame || !frame->data)
		return FH_AC_ERR_PARAM;
	frame->len = 0;

	pthread_rwlock_rdlock(&lock);
	if (fd >= 0) {
		f.data = (uintptr_t)frame->data;
		ret = audio_ioctl(FH_AUDIO_GET, &f);
		if (!ret)
			frame->len = period * sizeof(int16_t);
	}
	pthread_rwlock_unlock(&lock);

	if (!ret && pts)
		*pts = f.time_us;

	return ret;
}

EXPORT FH_SINT32 FH_AC_AI_GetFrame(FH_AC_FRAME *frame)
{
	return FH_AC_AI_GetFrameWithPts(frame, NULL);
}

EXPORT FH_SINT32 FH_AC_AO_Enable(void)
{
	return call(FH_AUDIO_OUT_START, NULL);
}

EXPORT FH_SINT32 FH_AC_AO_Disable(void)
{
	return call(FH_AUDIO_OUT_STOP, NULL);
}

EXPORT FH_SINT32 FH_AC_AO_SetVol(FH_UINT32 volume)
{
	uint32_t level = volume;

	return call(FH_AUDIO_OUT_GAIN, &level);
}

EXPORT FH_SINT32 FH_AC_AO_SendFrame(FH_AC_FRAME *frame)
{
	struct fh_audio_samples samples = { 0 };

	if (!frame || !frame->data || !frame->len || frame->len % 2 ||
	    frame->len > FH_AUDIO_MAX_PUT)
		return FH_AC_ERR_PARAM;

	samples.data = (uintptr_t)frame->data;
	samples.size = frame->len;

	return call(FH_AUDIO_PUT, &samples);
}
