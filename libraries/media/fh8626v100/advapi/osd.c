// SPDX-License-Identifier: GPL-2.0-only
/*
 * FHAdv_Osd_*: a bitmap over the picture
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "types/type_def.h"
#include "dsp_ext/FHAdv_OSD_mpi.h"
#include "fh_media_uapi.h"
#include "advapi.h"

#define CELL	8

static struct {
	pthread_mutex_t lock;
	int fd;
	unsigned int width, height;
	/* The cells with text now and before the last change */
	unsigned int cols, rows;
	uint8_t *cells;
} osd = {
	.lock = PTHREAD_MUTEX_INITIALIZER,
	.fd = -1,
};

int adv_ioctl(int fd, unsigned long cmd, void *arg)
{
	int ret;

	do {
		ret = ioctl(fd, cmd, arg);
	} while (ret < 0 && errno == EINTR);

	return ret < 0 ? -errno : 0;
}

void osd_mask(uint8_t *mask, unsigned int cols, unsigned int rows)
{
	unsigned int x, y;

	pthread_mutex_lock(&osd.lock);
	for (y = 0; osd.cells && y < osd.rows; y++)
		for (x = 0; x < osd.cols; x++)
			if (osd.cells[y * osd.cols + x])
				mask[y * rows / osd.rows * cols +
				     x * cols / osd.cols] = 1;
	pthread_mutex_unlock(&osd.lock);
}

/* Bit 0 is now, bit 1 before */
static void osd_cells(const FHT_OSD_Logo_t *logo)
{
	const uint16_t *line = (const uint16_t *)logo->pData;
	unsigned int i, x, y, cx, cy;

	for (i = 0; i < osd.cols * osd.rows; i++)
		osd.cells[i] = osd.cells[i] << 1 & 2;
	if (!logo->enable)
		return;

	for (y = 0; y < logo->area.fHeigh; y++) {
		cy = (logo->area.fTopLeftY + y) / CELL;
		if (cy >= osd.rows)
			break;
		for (x = 0; x < logo->area.fWidth; x++) {
			cx = (logo->area.fTopLeftX + x) / CELL;
			if (line[x] & 0x8000 && cx < osd.cols)
				osd.cells[cy * osd.cols + cx] |= 1;
		}
		line += logo->area.fWidth;
	}
}

static void osd_close(void)
{
	/* The driver takes the bitmap off with it */
	if (osd.fd >= 0)
		close(osd.fd);
	osd.fd = -1;
	free(osd.cells);
	osd.cells = NULL;
}

/* The size is that of the picture positions are in; 0 for the input's */
EXPORT FH_SINT32 FHAdv_Osd_Init(FH_SINT32 width, FH_SINT32 height)
{
	int ret = -1;

	if (width < 0 || height < 0 || width > 8192 || height > 8192)
		return -1;

	pthread_mutex_lock(&osd.lock);
	osd_close();
	osd.width = width;
	osd.height = height;
	osd.cols = (width + CELL - 1) / CELL;
	osd.rows = (height + CELL - 1) / CELL;
	osd.cells = calloc(osd.cols * osd.rows + 1, 1);
	osd.fd = open("/dev/fh_media", O_RDWR | O_CLOEXEC);
	if (osd.cells && osd.fd >= 0)
		ret = 0;
	else
		osd_close();
	pthread_mutex_unlock(&osd.lock);

	return ret;
}

EXPORT FH_SINT32 FHAdv_Osd_Uninit(FH_VOID)
{
	pthread_mutex_lock(&osd.lock);
	osd_close();
	pthread_mutex_unlock(&osd.lock);

	return 0;
}

EXPORT FH_SINT32 FHAdv_Osd_SetLogo(FHT_OSD_Logo_t *logo)
{
	struct fh_vpu_osd cfg = { 0 };
	int ret = -1;

	if (!logo || (logo->enable && !logo->pData))
		return -1;

	pthread_mutex_lock(&osd.lock);
	if (osd.fd < 0)
		goto unlock;

	if (logo->enable) {
		cfg.width = logo->area.fWidth;
		cfg.height = logo->area.fHeigh;
		cfg.x = logo->area.fTopLeftX;
		cfg.y = logo->area.fTopLeftY;
		cfg.pic_width = osd.width;
		cfg.pic_height = osd.height;
		cfg.alpha = logo->alpha > 255 ? 255 : logo->alpha;
		cfg.data = (uintptr_t)logo->pData;
		if (!cfg.width)
			goto unlock;
	}
	ret = adv_ioctl(osd.fd, FH_VPU_OSD, &cfg) ? -1 : 0;
	if (!ret)
		osd_cells(logo);

unlock:
	pthread_mutex_unlock(&osd.lock);

	return ret;
}
