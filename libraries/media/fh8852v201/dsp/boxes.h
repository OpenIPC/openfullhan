/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * What libadvapi_osd has libdsp draw into a channel's pictures
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef BOXES_H
#define BOXES_H

#include <stdint.h>

#define VPSS_BOXES	32

struct vpss_box {
	uint32_t x, y, width, height;	/* in the picture given */
	uint32_t line;
	uint8_t red, green, blue, alpha;
};

/* The outlines from the next picture on, for a picture of that size */
int fh_vpss_boxes(unsigned int chan, uint32_t pic_width, uint32_t pic_height,
		  const struct vpss_box *boxes, unsigned int num);

#endif
