// SPDX-License-Identifier: GPL-2.0-only
/*
 * FH_BGM_*: the background model of channel 0's picture. Sizes are in its
 * 8x8 blocks.
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <errno.h>
#include <unistd.h>

#include "dsp/fh_bgm_mpi.h"
#include "dsp.h"

static struct {
	pthread_mutex_t lock;
	int fd;
	FH_SIZE max, size;
} bgm = {
	.lock = PTHREAD_MUTEX_INITIALIZER,
	.fd = -1,
};

static void bgm_disable(void)
{
	/* The driver stops the model with it */
	if (bgm.fd >= 0)
		close(bgm.fd);
	bgm.fd = -1;
}

void bgm_exit(void)
{
	pthread_mutex_lock(&bgm.lock);
	bgm_disable();
	bgm.max.u32Width = 0;
	bgm.size.u32Width = 0;
	pthread_mutex_unlock(&bgm.lock);
}

/* The memory is taken when the model starts */
EXPORT FH_SINT32 FH_BGM_InitMem(FH_UINT32 width, FH_UINT32 height)
{
	if (!width || !height)
		return PARAM_ERR;

	pthread_mutex_lock(&bgm.lock);
	bgm.max.u32Width = width;
	bgm.max.u32Height = height;
	pthread_mutex_unlock(&bgm.lock);

	return RETURN_OK;
}

EXPORT FH_SINT32 FH_BGM_SetConfig(const FH_SIZE *size)
{
	int ret = RETURN_OK;

	if (!size)
		return PARAM_NULL;

	pthread_mutex_lock(&bgm.lock);
	if (!bgm.max.u32Width)
		ret = NOT_INIT;
	else if (size->u32Width < 8 || size->u32Width > bgm.max.u32Width ||
		 !size->u32Height || size->u32Height > bgm.max.u32Height)
		ret = PARAM_ERR;
	else if (bgm.fd >= 0)
		ret = MODULE_ENABLE_ERR;
	else
		bgm.size = *size;
	pthread_mutex_unlock(&bgm.lock);

	return ret;
}

EXPORT FH_SINT32 FH_BGM_GetConfig(FH_SIZE *size)
{
	if (!size)
		return PARAM_NULL;

	pthread_mutex_lock(&bgm.lock);
	*size = bgm.size;
	pthread_mutex_unlock(&bgm.lock);

	return RETURN_OK;
}

EXPORT FH_SINT32 FH_BGM_Enable(void)
{
	struct fh_bgm_config cfg;
	int ret = RETURN_OK;

	pthread_mutex_lock(&bgm.lock);
	if (bgm.fd >= 0)
		goto unlock;
	if (!bgm.size.u32Width) {
		ret = NOT_INIT;
		goto unlock;
	}

	bgm.fd = media_open();
	if (bgm.fd < 0) {
		ret = OPEN_DEVICE_ERR;
		goto unlock;
	}
	cfg.width = bgm.size.u32Width & ~7u;
	cfg.height = bgm.size.u32Height;
	ret = media_ioctl(bgm.fd, FH_BGM_CONFIG, &cfg);
	if (ret) {
		bgm_disable();
		ret = ret == -ENOMEM ? MEM_NULL :
		      ret == -ENODEV ? NOT_SUPPORT : PARAM_ERR;
	}

unlock:
	pthread_mutex_unlock(&bgm.lock);

	return ret;
}

EXPORT FH_SINT32 FH_BGM_Disable(void)
{
	pthread_mutex_lock(&bgm.lock);
	bgm_disable();
	pthread_mutex_unlock(&bgm.lock);

	return RETURN_OK;
}

/* Channel 0 is what the model takes its pictures from anyway */
EXPORT FH_SINT32 FH_SYS_BindVpu2Bgm(void)
{
	return RETURN_OK;
}
