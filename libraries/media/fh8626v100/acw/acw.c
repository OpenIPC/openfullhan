// SPDX-License-Identifier: GPL-2.0-only
/*
 * libacw_mpi: the microphone input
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

#define DEFAULT_VOLUME	85
/* majestic's loudest: it scales its 0 to 100 % to this */
#define FULL_VOLUME	62

/* Whoever closes the device holds it for writing */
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

static uint32_t volume_gain(int volume)
{
	if (volume <= 0)
		return 0;
	if (volume >= FULL_VOLUME)
		return FH_AUDIO_MAX_GAIN;

	return (volume * FH_AUDIO_MAX_GAIN + FULL_VOLUME / 2) / FULL_VOLUME;
}

EXPORT FH_SINT32 FH_AC_Init(FH_VOID)
{
	int ret = -1;

	pthread_rwlock_wrlock(&lock);
	if (fd < 0) {
		fd = open("/dev/fh_audio", O_RDWR | O_CLOEXEC);
		if (fd < 0) {
			perror("libacw_mpi: /dev/fh_audio");
			ret = FH_AC_ERR_NOT_INIT;
		} else {
			period = 0;
			ret = 0;
		}
	}
	pthread_rwlock_unlock(&lock);

	return ret;
}

EXPORT FH_SINT32 FH_AC_DeInit(FH_VOID)
{
	/* Whoever waits for a frame lets go of the lock */
	call(FH_AUDIO_STOP, NULL);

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
	uint32_t gain;
	int ret = FH_AC_ERR_NOT_INIT;

	if (!config || config->period_size < 80)
		return FH_AC_ERR_PARAM;
	if (config->io_type > FH_AC_LINE_IN || config->bit_width != 16 ||
	    config->enc_type || config->channels != 1) {
		fprintf(stderr, "libacw_mpi: only 16-bit mono PCM input\n");
		return FH_AC_ERR_PARAM;
	}

	cfg.input = config->io_type == FH_AC_LINE_IN ? FH_AUDIO_LINE :
						       FH_AUDIO_MIC;
	cfg.rate = config->sample_rate;
	cfg.period = config->period_size;
	gain = volume_gain(config->volume && config->volume <= 100 ?
			   config->volume : DEFAULT_VOLUME);

	pthread_rwlock_wrlock(&lock);
	if (fd >= 0) {
		ret = audio_ioctl(FH_AUDIO_CONFIG, &cfg);
		if (!ret) {
			period = cfg.period;
			ret = audio_ioctl(FH_AUDIO_GAIN, &gain);
		}
	}
	pthread_rwlock_unlock(&lock);

	return ret;
}

EXPORT FH_SINT32 FH_AC_AI_Enable(FH_VOID)
{
	return call(FH_AUDIO_START, NULL);
}

EXPORT FH_SINT32 FH_AC_AI_Disable(FH_VOID)
{
	return call(FH_AUDIO_STOP, NULL);
}

EXPORT FH_SINT32 FH_AC_AI_SetVol(FH_SINT32 volume)
{
	uint32_t gain = volume_gain(volume);

	return call(FH_AUDIO_GAIN, &gain);
}

EXPORT FH_SINT32 FH_AC_AI_MICIN_SetVol(FH_SINT32 volume)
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
	if (fd >= 0 && !period) {
		ret = FH_AC_ERR_PARAM;
	} else if (fd >= 0) {
		f.data = (uintptr_t)frame->data;
		ret = audio_ioctl(FH_AUDIO_GET, &f);
		if (!ret)
			frame->len = period * sizeof(FH_SINT16);
	}
	pthread_rwlock_unlock(&lock);

	if (!ret && pts)
		*pts = f.time_us;

	return ret;
}
