/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (C) 2026 OpenIPC */
#ifndef THREE_A_H
#define THREE_A_H

#include "isp/isp_api.h"
#include "isp.h"

struct isp_sensor {
	struct isp_sensor_if *cb;
	unsigned int frame_lines;
	unsigned int line_ns;
	unsigned int margin;		/* lines the exposure leaves free */
	unsigned int max_gain;		/* Q6 */
	unsigned int black;		/* 12 bits */
};

void three_a_init(struct isp *isp, const struct isp_sensor *sensor);
void three_a_run(struct isp *isp, const struct isp_sensor *sensor);

#endif
