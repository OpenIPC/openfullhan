// SPDX-License-Identifier: GPL-2.0-only
/*
 * FHAdv_Osd_*: a bitmap over the picture, which the scaler shows, and boxes,
 * which libdsp draws
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "types/type_def.h"
#include "dsp/fh_common.h"
#include "dsp/fh_vpu_mpi.h"
#include "dsp_ext/FHAdv_OSD_mpi.h"
#include "dsp/boxes.h"
#include "fh_media_uapi.h"

#define EXPORT		__attribute__((visibility("default")))

#define ERR_SIZE	-1001
#define ERR_INIT	-1002
#define ERR_PARAM	-1005
#define ERR_MEM		-1009
#define ERR_CTRL	((FH_SINT32)0xfffffc13)
#define CHANNELS	2

struct osd_boxes {
	unsigned int num;
	uint8_t id[VPSS_BOXES];
	struct vpss_box box[VPSS_BOXES];
};

static struct {
	pthread_mutex_t lock;
	int fd;
	bool logo_before, box_before;
	struct osd_boxes boxes[CHANNELS];
} osd = {
	.lock = PTHREAD_MUTEX_INITIALIZER,
	.fd = -1,
};

/* Of the picture positions are in */
static int osd_size(FH_UINT32 chan, bool before, FH_SIZE *size)
{
	FH_VPU_CHN_CONFIG cfg;
	FH_VPU_SIZE vi;

	if (before) {
		if (chan || FH_VPSS_GetViAttr(&vi))
			return ERR_SIZE;
		*size = vi.vi_size;
	} else {
		if (chan >= CHANNELS || FH_VPSS_GetChnAttr(chan, &cfg))
			return ERR_SIZE;
		*size = cfg.vpu_chn_size;
	}

	return size->u32Width && size->u32Height ? 0 : ERR_SIZE;
}

static bool osd_inside(const FHT_Rect_t *area, const FH_SIZE *size)
{
	return area->u32Width && area->u32Height &&
	       area->u32X <= size->u32Width &&
	       area->u32Width <= size->u32Width - area->u32X &&
	       area->u32Y <= size->u32Height &&
	       area->u32Height <= size->u32Height - area->u32Y;
}

static int osd_ioctl(struct fh_vpu_osd *cfg)
{
	int ret;

	do {
		ret = ioctl(osd.fd, FH_VPU_OSD, cfg);
	} while (ret < 0 && errno == EINTR);
	if (!ret)
		return 0;

	return errno == ENOMEM ? ERR_MEM : -1;
}

static int osd_draw(FH_UINT32 chan)
{
	const struct osd_boxes *b = &osd.boxes[chan];
	FH_SIZE size;
	unsigned int c;
	int ret;

	ret = osd_size(chan, osd.box_before, &size);
	if (ret)
		return ret;
	if (!osd.box_before)
		return fh_vpss_boxes(chan, size.u32Width, size.u32Height,
				     b->box, b->num);
	for (c = 0; c < CHANNELS; c++)
		fh_vpss_boxes(c, size.u32Width, size.u32Height, b->box,
			      b->num);

	return 0;
}

EXPORT FH_SINT32 FHAdv_Osd_Init(FH_UINT32 debug_level, FH_UINT32 graph_ctrl,
				FH_UINT32 reserved1, FH_UINT32 reserved2)
{
	int ret = 0;

	(void)debug_level;
	(void)reserved1;
	(void)reserved2;

	if (graph_ctrl & graph_ctrl >> 16)
		return ERR_CTRL;

	pthread_mutex_lock(&osd.lock);
	if (osd.fd < 0) {
		osd.logo_before = !(graph_ctrl &
				    FHT_OSD_GRAPH_CTRL_LOGO_AFTER_VP);
		osd.box_before = graph_ctrl &
				 FHT_OSD_GRAPH_CTRL_GBOX_BEFORE_VP;
		memset(osd.boxes, 0, sizeof(osd.boxes));
		osd.fd = open("/dev/fh_media", O_RDWR | O_CLOEXEC);
		if (osd.fd < 0)
			ret = -1;
	}
	pthread_mutex_unlock(&osd.lock);

	return ret;
}

EXPORT FH_SINT32 FHAdv_Osd_UnInit(void)
{
	unsigned int c;
	int ret = 0;

	pthread_mutex_lock(&osd.lock);
	if (osd.fd < 0) {
		ret = ERR_INIT;
	} else {
		for (c = 0; c < CHANNELS; c++)
			fh_vpss_boxes(c, 1, 1, NULL, 0);
		/* The driver takes the bitmaps off with it */
		close(osd.fd);
		osd.fd = -1;
	}
	pthread_mutex_unlock(&osd.lock);

	return ret;
}

EXPORT FH_SINT32 FHAdv_Osd_Ex_SetLogo(FH_UINT32 chan, FHT_OSD_Logo_t *logo)
{
	struct fh_vpu_osd cfg = { 0 };
	FH_SIZE size;
	int ret;

	if (!logo || chan > CHANNELS)
		return ERR_PARAM;

	pthread_mutex_lock(&osd.lock);
	if (osd.fd < 0) {
		ret = ERR_INIT;
		goto unlock;
	}

	cfg.channel = osd.logo_before ? 0 : chan + 1;
	if (logo->enable && logo->pData) {
		const FHT_Rect_t *a = &logo->area;

		ret = osd_size(chan, osd.logo_before, &size);
		if (ret)
			goto unlock;
		if (!osd_inside(a, &size) || logo->rotate ||
		    (a->u32Width | a->u32Height) & 1) {
			ret = ERR_PARAM;
			goto unlock;
		}
		cfg.width = a->u32Width;
		cfg.height = a->u32Height;
		cfg.x = a->u32X & ~1;
		cfg.y = a->u32Y & ~1;
		cfg.pic_width = size.u32Width;
		cfg.pic_height = size.u32Height;
		cfg.alpha = logo->alpha > 255 ? 255 : logo->alpha;
		cfg.data = (uintptr_t)logo->pData;
	} else if (osd.logo_before ? chan : chan >= CHANNELS) {
		/* Off already */
		ret = 0;
		goto unlock;
	}
	ret = osd_ioctl(&cfg);

unlock:
	pthread_mutex_unlock(&osd.lock);

	return ret;
}

EXPORT FH_SINT32 FHAdv_Osd_SetLogo(FHT_OSD_Logo_t *logo)
{
	return FHAdv_Osd_Ex_SetLogo(0, logo);
}

EXPORT FH_SINT32 FHAdv_Osd_Ex_SetGbox(FH_UINT32 chan, FHT_OSD_Gbox_t *box)
{
	struct osd_boxes *b;
	struct vpss_box *v;
	unsigned int i;
	FH_SIZE size;
	int ret;

	if (!box || chan > CHANNELS || box->gboxId > 255)
		return ERR_PARAM;

	pthread_mutex_lock(&osd.lock);
	if (osd.fd < 0) {
		ret = ERR_INIT;
		goto unlock;
	}
	ret = osd_size(chan, osd.box_before, &size);
	if (ret)
		goto unlock;
	if (!osd_inside(&box->area, &size)) {
		ret = ERR_PARAM;
		goto unlock;
	}

	b = &osd.boxes[chan];
	for (i = 0; i < b->num; i++)
		if (b->id[i] == box->gboxId)
			break;
	if (box->enable) {
		if (i == VPSS_BOXES) {
			ret = ERR_MEM;
			goto unlock;
		}
		if (i == b->num)
			b->num++;
		b->id[i] = box->gboxId;
		v = &b->box[i];
		v->x = box->area.u32X;
		v->y = box->area.u32Y;
		v->width = box->area.u32Width;
		v->height = box->area.u32Height;
		v->line = box->gboxLineWidth ? box->gboxLineWidth : 1;
		v->red = box->osdColor.fRed;
		v->green = box->osdColor.fGreen;
		v->blue = box->osdColor.fBlue;
		v->alpha = box->osdColor.fAlpha;
	} else if (i < b->num) {
		b->num--;
		b->id[i] = b->id[b->num];
		b->box[i] = b->box[b->num];
	}
	ret = osd_draw(chan);

unlock:
	pthread_mutex_unlock(&osd.lock);

	return ret;
}

EXPORT FH_SINT32 FHAdv_Osd_SetGbox(FHT_OSD_Gbox_t *box)
{
	return FHAdv_Osd_Ex_SetGbox(0, box);
}
