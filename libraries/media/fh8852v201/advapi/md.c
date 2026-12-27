// SPDX-License-Identifier: GPL-2.0-only
/*
 * FHAdv_MD_*: motion, from the mean luma of the input's 16x16 blocks at two
 * times
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "types/type_def.h"
#include "dsp/fh_common.h"
#include "dsp/fh_vpu_mpi.h"
#include "dsp_ext/FHAdv_MD_mpi.h"
#include "fh_media_uapi.h"

#define EXPORT		__attribute__((visibility("default")))

#define ERR_PARAM	((FH_SINT32)0xfffffc13)
#define BLOCK		16
#define MAX_COLS	(2304 / BLOCK)
#define MAX_ROWS	(1296 / BLOCK)
#define MAX_BLOCKS	(MAX_COLS * MAX_ROWS)
#define MAX_CELL	256

struct md_user {
	bool init;
	bool enable;
	unsigned int threshold;
};

static struct {
	pthread_mutex_t lock;
	int fd;
	FHT_MD_CheckMode_e mode;
	unsigned int delay;

	struct md_user areas, cells;
	FHT_MDConfig_t areas_cfg;
	FHT_MDConfig_Ex_t cells_cfg;
	FH_UINT32 result;
	unsigned int cell_w, cell_h;
	/* What the caller reads after the lock is given back */
	uint8_t moved[MAX_BLOCKS];

	/* Two pictures' means, the older one's size (0: none) and time */
	uint8_t raw[4 * MAX_BLOCKS];
	uint8_t mean[2][MAX_BLOCKS];
	unsigned int cur, cols, rows;
	uint32_t sequence;
	uint64_t time_ms;
	int shift;
} md = {
	.lock = PTHREAD_MUTEX_INITIALIZER,
	.fd = -1,
	.cell_w = 2,
	.cell_h = 2,
};

static uint64_t md_now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);

	return ts.tv_sec * 1000ull + ts.tv_nsec / 1000000;
}

static unsigned int md_count(unsigned int blocks, unsigned int cell)
{
	return (blocks + cell - 1) / cell;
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

/* Whether the mean change is over 3/40 of a level a step of threshold */
static bool md_moved(unsigned int x0, unsigned int y0, unsigned int x1,
		     unsigned int y1, unsigned int threshold)
{
	const uint8_t *now = md.mean[md.cur], *was = md.mean[!md.cur];
	unsigned int x, y, sum = 0;

	if (x1 > md.cols)
		x1 = md.cols;
	if (y1 > md.rows)
		y1 = md.rows;
	if (x0 >= x1 || y0 >= y1)
		return false;

	for (y = y0; y < y1; y++)
		for (x = x0; x < x1; x++)
			sum += abs(now[y * md.cols + x] -
				   was[y * md.cols + x] - md.shift);

	return sum * 40 > (x1 - x0) * (y1 - y0) * (255 - threshold) * 3;
}

static void md_areas(void)
{
	FH_UINT32 result = 0;
	int i;

	for (i = 0; i < MD_AREA_MAX_NUM; i++) {
		const FHT_Rect_t *a = &md.areas_cfg.md_area[i];

		if (md_moved(a->u32X / BLOCK, a->u32Y / BLOCK,
			     (a->u32X + a->u32Width) / BLOCK,
			     (a->u32Y + a->u32Height) / BLOCK,
			     md.areas.threshold))
			result |= 1u << i;
	}
	md.result = result;
}

static void md_cells(void)
{
	uint8_t *moved = md.moved;
	unsigned int x, y;

	for (y = 0; y < md.rows; y += md.cell_h)
		for (x = 0; x < md.cols; x += md.cell_w)
			*moved++ = md_moved(x, y, x + md.cell_w,
					    y + md.cell_h,
					    md.cells.threshold);
}

static void md_restart(void)
{
	md.cols = 0;
	md.rows = 0;
	md.result = 0;
	memset(md.moved, 0, sizeof(md.moved));
}

static int md_init(struct md_user *user)
{
	int ret = 0;

	pthread_mutex_lock(&md.lock);
	if (md.fd < 0)
		md.fd = open("/dev/fh_media", O_RDWR | O_CLOEXEC);
	if (md.fd < 0) {
		ret = -1;
	} else {
		user->init = true;
		user->enable = false;
		md_restart();
	}
	pthread_mutex_unlock(&md.lock);

	return ret;
}

static void md_set(struct md_user *user, bool enable, unsigned int threshold,
		   unsigned int delay)
{
	user->enable = enable;
	user->threshold = threshold;
	md.delay = delay;
	md_restart();
}

/* The means are of 8x8 blocks */
static void md_halve(uint8_t *to, unsigned int width, unsigned int cols,
		     unsigned int rows)
{
	const uint8_t *r;
	unsigned int x, y;

	for (y = 0; y < rows; y++) {
		r = md.raw + 2 * y * width;
		for (x = 0; x < cols; x++, r += 2)
			*to++ = (r[0] + r[1] + r[width] + r[width + 1] + 2) / 4;
	}
}

static void md_check(void)
{
	struct fh_vpu_mean mean = { .size = sizeof(md.raw) };
	unsigned int cols, rows;
	uint64_t time = md_now();
	int ret;

	if (md.mode == FH_MD_TIME_CHEAK && md.cols &&
	    time - md.time_ms < md.delay)
		return;

	mean.data = (uintptr_t)md.raw;
	do {
		ret = ioctl(md.fd, FH_VPU_MEAN, &mean);
	} while (ret < 0 && errno == EINTR);
	if (ret) {
		/* No pictures: start over with the next */
		md_restart();
		return;
	}

	cols = mean.width / 2;
	rows = mean.height / 2;
	if (cols == md.cols && rows == md.rows &&
	    (mean.sequence == md.sequence ||
	     (md.mode == FH_MD_FRAME_CHECK &&
	      mean.sequence - md.sequence < md.delay)))
		return;

	md.cur = !md.cur;
	md_halve(md.mean[md.cur], mean.width, cols, rows);
	md.sequence = mean.sequence;
	md.time_ms = time;
	if (cols != md.cols || rows != md.rows) {
		md_restart();
		md.cols = cols;
		md.rows = rows;
		return;
	}
	md.shift = md_shift(md.mean[md.cur], md.mean[!md.cur], cols * rows);
	if (md.areas.enable)
		md_areas();
	if (md.cells.enable)
		md_cells();
}

/* To be called all the time; it looks when the delay is over */
EXPORT FH_SINT32 FHAdv_MD_CD_Check(void)
{
	pthread_mutex_lock(&md.lock);
	if (md.areas.enable || md.cells.enable)
		md_check();
	pthread_mutex_unlock(&md.lock);

	return 0;
}

EXPORT FH_SINT32 FHAdv_MD_CD_SetViWidthHeightMax(FH_UINT32 width,
						 FH_UINT32 height)
{
	/* There is room for all the driver takes */
	return width && height ? 0 : -1;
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

EXPORT FH_SINT32 FHAdv_MD_Init(void)
{
	return md_init(&md.areas);
}

EXPORT FH_SINT32 FHAdv_MD_SetConfig(FHT_MDConfig_t *config)
{
	FH_VPU_SIZE vi;
	int i, ret = -1;

	if (!config)
		return ERR_PARAM;
	if (config->enable) {
		if (!config->threshold || config->threshold > 254)
			return ERR_PARAM;
		if (FH_VPSS_GetViAttr(&vi))
			return -1;
		for (i = 0; i < MD_AREA_MAX_NUM; i++) {
			const FHT_Rect_t *a = &config->md_area[i];

			if (a->u32X > vi.vi_size.u32Width ||
			    a->u32Width > vi.vi_size.u32Width - a->u32X ||
			    a->u32Y > vi.vi_size.u32Height ||
			    a->u32Height > vi.vi_size.u32Height - a->u32Y)
				return ERR_PARAM;
		}
	}

	pthread_mutex_lock(&md.lock);
	if (md.areas.init) {
		md.areas_cfg = *config;
		md_set(&md.areas, config->enable, config->threshold,
		       config->framedelay);
		ret = 0;
	}
	pthread_mutex_unlock(&md.lock);

	return ret;
}

EXPORT FH_SINT32 FHAdv_MD_GetConfig(FHT_MDConfig_t *config)
{
	if (!config)
		return ERR_PARAM;

	pthread_mutex_lock(&md.lock);
	*config = md.areas_cfg;
	pthread_mutex_unlock(&md.lock);

	return 0;
}

EXPORT FH_SINT32 FHAdv_MD_GetResult(FH_UINT32 *result)
{
	int ret = -1;

	if (!result)
		return ERR_PARAM;

	pthread_mutex_lock(&md.lock);
	if (md.areas.init) {
		*result = md.result;
		ret = 0;
	}
	pthread_mutex_unlock(&md.lock);

	return ret;
}

EXPORT FH_SINT32 FHAdv_MD_Ex_Init(void)
{
	return md_init(&md.cells);
}

EXPORT FH_SINT32 FHAdv_MD_Ex_SetMbNum(FH_UINT32 horizontal,
				      FH_UINT32 vertical)
{
	if (!horizontal || horizontal > MAX_CELL || !vertical ||
	    vertical > MAX_CELL)
		return ERR_PARAM;

	pthread_mutex_lock(&md.lock);
	md.cell_w = horizontal;
	md.cell_h = vertical;
	md_restart();
	pthread_mutex_unlock(&md.lock);

	return 0;
}

EXPORT FH_SINT32 FHAdv_MD_Ex_SetConfig(FHT_MDConfig_Ex_t *config)
{
	int ret = -1;

	if (!config || (config->enable && (!config->threshold ||
					   config->threshold > 254)))
		return ERR_PARAM;

	pthread_mutex_lock(&md.lock);
	if (md.cells.init) {
		md.cells_cfg = *config;
		md_set(&md.cells, config->enable, config->threshold,
		       config->framedelay);
		ret = 0;
	}
	pthread_mutex_unlock(&md.lock);

	return ret;
}

EXPORT FH_SINT32 FHAdv_MD_Ex_GetConfig(FHT_MDConfig_Ex_t *config)
{
	if (!config)
		return ERR_PARAM;

	pthread_mutex_lock(&md.lock);
	*config = md.cells_cfg;
	pthread_mutex_unlock(&md.lock);

	return 0;
}

EXPORT FH_SINT32 FHAdv_MD_Ex_GetResult(FHT_MDConfig_Ex_Result_t *result)
{
	FH_VPU_SIZE vi;
	int ret = -1;

	if (!result)
		return ERR_PARAM;

	pthread_mutex_lock(&md.lock);
	if (md.cells.init && !FH_VPSS_GetViAttr(&vi)) {
		result->start = md.moved;
		result->horizontal_count =
			md_count(vi.vi_size.u32Width / BLOCK, md.cell_w);
		result->vertical_count =
			md_count(vi.vi_size.u32Height / BLOCK, md.cell_h);
		ret = 0;
	}
	pthread_mutex_unlock(&md.lock);

	return ret;
}
