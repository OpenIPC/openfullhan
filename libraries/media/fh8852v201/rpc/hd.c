// SPDX-License-Identifier: GPL-2.0-only
/*
 * libhd_rpc: the person detector FH885xV200 has in its ARC firmware. This
 * chip's firmware has none, so none can be created; its pictures can be.
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "types/type_def.h"

#define EXPORT		__attribute__((visibility("default")))

#define ERR_PARAM	(-1)
#define MIN_SIDE	16
#define MAX_SIDE	4096

struct picture {
	uint32_t addr;
	uint16_t width, height;
	uint32_t stride;
};

EXPORT const char *VB_ODET_Version(int print)
{
	static const char version[] = "OpenIPC libhd_rpc: no detector here";

	if (print)
		puts(version);
	return version;
}

EXPORT void *VB_ODET_create(void *config)
{
	(void)config;

	return NULL;
}

EXPORT FH_SINT32 VB_ODET_destroy(void *detector)
{
	(void)detector;

	return ERR_PARAM;
}

EXPORT FH_SINT32 VB_ODET_detectObject(void *detector, void *picture,
				      void *found, int num)
{
	(void)detector;
	(void)picture;
	(void)found;
	(void)num;

	return ERR_PARAM;
}

EXPORT void *VB_IM_createBufferY8_ext(int width, int height)
{
	struct picture *p;

	if (width < MIN_SIDE || width > MAX_SIDE || height < MIN_SIDE ||
	    height > MAX_SIDE)
		return NULL;
	p = calloc(1, sizeof(*p));
	if (p) {
		p->width = width;
		p->height = height;
		p->stride = (width + 15) & ~15;
	}

	return p;
}

EXPORT FH_SINT32 VB_IM_fillBufferY8_ext(void *picture, uint32_t addr)
{
	struct picture *p = picture;

	if (!p || !addr)
		return ERR_PARAM;
	p->addr = addr;

	return 0;
}

EXPORT FH_SINT32 VB_IM_destroyBufferY8_ext(void *picture)
{
	free(picture);

	return picture ? 0 : ERR_PARAM;
}
