// SPDX-License-Identifier: GPL-2.0-only
/*
 * FHAdv_MD_*: motion in areas of the picture, from the means of channel 0's
 * 8x8 blocks at two times
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "types/type_def.h"
#include "dsp_ext/FHAdv_MD_mpi.h"
#include "fh_media_uapi.h"
#include "advapi.h"

#define BLOCK		8
#define MAX_BLOCKS	(1920 / BLOCK * (1088 / BLOCK))

static struct {
	pthread_mutex_t lock;
	int fd;
	FHT_MDConfig_t cfg;
	FHT_MD_CheckMode_e mode;
	FH_UINT32 result;
	/* Two pictures' means, the older one's size (0: none) and time */
	uint8_t *mean[2], *mask;
	unsigned int cur, cols, rows;
	uint32_t sequence;
	uint64_t time_ms;
} md = {
	.lock = PTHREAD_MUTEX_INITIALIZER,
	.fd = -1,
};

static uint64_t md_now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);

	return ts.tv_sec * 1000ull + ts.tv_nsec / 1000000;
}

static void md_close(void)
{
	if (md.fd >= 0)
		close(md.fd);
	md.fd = -1;
	free(md.mean[0]);
	md.mean[0] = NULL;
	memset(&md.cfg, 0, sizeof(md.cfg));
	md.result = 0;
	md.cols = 0;
}

/* The light changing over the whole picture is not motion */
static int md_shift(const uint8_t *now, const uint8_t *was, unsigned int num)
{
	int sum = 0;
	unsigned int i;

	for (i = 0; i < num; i++)
		sum += now[i] - was[i];

	return sum / (int)num;
}

static bool md_area(const FHT_Rect_t *area, const uint8_t *now,
		    const uint8_t *was, int shift)
{
	unsigned int x0, x1, y0, y1, x, y, i, moved = 0;
	int diff, limit;

	x0 = area->fTopLeftX / BLOCK;
	y0 = area->fTopLeftY / BLOCK;
	x1 = (area->fTopLeftX + area->fWidth + BLOCK - 1) / BLOCK;
	y1 = (area->fTopLeftY + area->fHeigh + BLOCK - 1) / BLOCK;
	if (x1 > md.cols)
		x1 = md.cols;
	if (y1 > md.rows)
		y1 = md.rows;
	if (!area->fWidth || !area->fHeigh || x0 >= x1 || y0 >= y1)
		return false;

	/* Levels of luma: 3 at the most sensitive, 28 at the least */
	limit = 3 + (255 - (int)md.cfg.threshold) / 10;
	for (y = y0; y < y1; y++) {
		for (x = x0; x < x1; x++) {
			i = y * md.cols + x;
			diff = now[i] - was[i] - shift;
			moved += !md.mask[i] && abs(diff) > limit;
		}
	}

	/* One or two blocks are noise */
	return moved > 2 + (x1 - x0) * (y1 - y0) / 200;
}

EXPORT FH_SINT32 FHAdv_MD_Init(FH_VOID)
{
	int ret = 0;

	pthread_mutex_lock(&md.lock);
	md_close();
	md.fd = open("/dev/fh_media", O_RDWR | O_CLOEXEC);
	md.mean[0] = malloc(3 * MAX_BLOCKS);
	if (md.fd < 0 || !md.mean[0]) {
		md_close();
		ret = -1;
	} else {
		md.mean[1] = md.mean[0] + MAX_BLOCKS;
		md.mask = md.mean[1] + MAX_BLOCKS;
	}
	pthread_mutex_unlock(&md.lock);

	return ret;
}

EXPORT FH_SINT32 FHAdv_MD_UnInit(FH_VOID)
{
	pthread_mutex_lock(&md.lock);
	md_close();
	pthread_mutex_unlock(&md.lock);

	return 0;
}

EXPORT FH_SINT32 FHAdv_MD_SetConfig(FHT_MDConfig_t *config)
{
	int ret = -1;

	if (!config || config->threshold > 255)
		return -1;

	pthread_mutex_lock(&md.lock);
	if (md.fd >= 0) {
		md.cfg = *config;
		md.result = 0;
		md.cols = 0;
		ret = 0;
	}
	pthread_mutex_unlock(&md.lock);

	return ret;
}

EXPORT FH_SINT32 FHAdv_MD_GetConfig(FHT_MDConfig_t *config)
{
	if (!config)
		return -1;

	pthread_mutex_lock(&md.lock);
	*config = md.cfg;
	pthread_mutex_unlock(&md.lock);

	return 0;
}

EXPORT FH_SINT32 FHAdv_MD_Set_Check_Mode(FHT_MD_CheckMode_e mode)
{
	if (mode != FH_MD_FRAME_CHECK && mode != FH_MD_TIME_CHEAK)
		return -1;

	pthread_mutex_lock(&md.lock);
	md.mode = mode;
	pthread_mutex_unlock(&md.lock);

	return 0;
}

static void md_check(void)
{
	struct fh_vpu_mean mean = { .size = MAX_BLOCKS };
	const uint8_t *now, *was;
	uint64_t time = md_now();
	int i, shift;

	if (md.mode == FH_MD_TIME_CHEAK && md.cols &&
	    time - md.time_ms < md.cfg.framedelay)
		return;

	mean.data = (uintptr_t)md.mean[!md.cur];
	if (adv_ioctl(md.fd, FH_VPU_MEAN, &mean)) {
		/* No pictures: start over with the next */
		md.cols = 0;
		md.result = 0;
		return;
	}
	if (mean.width != md.cols || mean.height != md.rows) {
		md.cols = mean.width;
		md.rows = mean.height;
	} else {
		if (mean.sequence == md.sequence ||
		    (md.mode == FH_MD_FRAME_CHECK &&
		     mean.sequence - md.sequence < md.cfg.framedelay))
			return;

		now = md.mean[!md.cur];
		was = md.mean[md.cur];
		memset(md.mask, 0, md.cols * md.rows);
		osd_mask(md.mask, md.cols, md.rows);
		shift = md_shift(now, was, md.cols * md.rows);
		md.result = 0;
		for (i = 0; i < MD_AREA_MAX_NUM; i++)
			if (md_area(&md.cfg.md_area[i], now, was, shift))
				md.result |= 1u << i;
	}
	md.cur = !md.cur;
	md.sequence = mean.sequence;
	md.time_ms = time;
}

/* To be called all the time; it looks when the delay is over */
EXPORT FH_SINT32 FHAdv_MD_CD_Check(FH_VOID)
{
	int ret = -1;

	pthread_mutex_lock(&md.lock);
	if (md.fd >= 0) {
		if (md.cfg.enable)
			md_check();
		ret = 0;
	}
	pthread_mutex_unlock(&md.lock);

	return ret;
}

EXPORT FH_SINT32 FHAdv_MD_GetResult(FH_UINT32 *result)
{
	int ret = -1;

	if (!result)
		return -1;

	pthread_mutex_lock(&md.lock);
	if (md.fd >= 0) {
		*result = md.result;
		ret = 0;
	}
	pthread_mutex_unlock(&md.lock);

	return ret;
}
