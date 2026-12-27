/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Inside libisp
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef ISP_H
#define ISP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "isp/isp_api.h"
#include "isp/isp_awb_cb.h"
#include "isp/3a/ae-controller.h"
#include "isp/3a/awb-controller.h"
#include "isp/3a/fh8626-3ad.h"
#include "isp/3a/isp-tuning.h"

#define STATS_SLOT_SIZE	0x7000
#define STATS_GRID	0x2030
#define CCM_COEFFS	12
#define DGAIN_MAX	256		/* Q6: it takes range of the white balance */

#define NR3D_CURVES	8
#define YNR_POINTS	16

/* The noise filters; see noise.c */
struct isp_noise {
	struct {
		bool on;
		unsigned int curve;	/* the higher the weaker */
		unsigned int ratio;	/* 5 bits */
		unsigned int dc;	/* 10 bits */
		uint32_t shot, floor;	/* noise that grows with the light, and not */
	} nr3d;
	uint32_t nr2d;
	struct {
		uint16_t threshold[3], strength[3];
	} ynr;
	struct {
		uint16_t strength, low, high;
	} cnr;
};

struct isp_look {
	unsigned int bayer;
	unsigned int dgain;		/* Q6 */
	uint16_t wb[3];			/* Q9 */
	uint16_t black[4];		/* R, Gr, Gb, B; 12 bits */
	int16_t ccm[CCM_COEFFS];	/* Q9: three rows, three offsets */
	unsigned int sat;		/* Q6 */
	unsigned int contrast;		/* Q6 */
	int brightness;
	struct isp_noise noise;
};

struct isp_sensor {
	struct isp_sensor_if *cb;
	unsigned int frame_lines;
	unsigned int line_ns;
	unsigned int min_lines, max_lines;
	unsigned int max_gain;		/* Q6 */
	unsigned int black;		/* 12 bits */
};

struct isp {
	int fd;
	volatile uint32_t *regs;
	uint32_t stats_addr;
	void *stats;			/* two slots */

	bool wanted, running;
	struct isp_look look, applied;
	uint32_t filters;		/* FH_ISP_NR_* */
	uint32_t begin;			/* the picture count at the start */
	bool nr3d_mine;			/* the driver is done with its register */

	uint32_t ends;
	unsigned int slot;		/* the picture goes to it */
	unsigned int slot_dgain;	/* the gain of that picture */
	bool whole;			/* it has begun with this gain */
	struct fh8626_grid grid;

	struct ae_controller ae;
	bool ae_synced, ae_hold, ae_set;
	AE_DEFAULT_CFG ae_cfg;
	struct awb_controller awb;
	bool awb_set;
	AWB_DEFAULT_CFG awb_cfg;
	uint32_t awb_mean[3];
	struct isp_tuning tuning;
};

void regs_init(struct isp *isp);
void regs_apply(struct isp *isp, bool all);
void regs_stats_slot(struct isp *isp, unsigned int slot);
void regs_read_grid(struct isp *isp, unsigned int slot, unsigned int dgain);

void noise_default(ISP_NR3D_CFG *cfg);
void noise_update(struct isp *isp, const ISP_NR3D_CFG *cfg, unsigned int gain);
void noise_init(struct isp *isp);
void noise_apply(struct isp *isp, bool all);

void three_a_init(struct isp *isp, const struct isp_sensor *sensor);
void three_a_config(struct isp *isp, const struct isp_sensor *sensor);
void three_a_run(struct isp *isp, const struct isp_sensor *sensor);

#endif
