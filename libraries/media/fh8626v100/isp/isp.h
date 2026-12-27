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

#include "3a/ae-controller.h"
#include "3a/awb-controller.h"
#include "3a/fh8626-3ad.h"
#include "3a/isp-tuning.h"
#include "3a/motion.h"

#define STATS_SLOT_SIZE	0x21270
#define STATS_BANK0	0x5c8
#define STATS_BANK1	0x105c8
#define MOTION_WORDS	12

struct isp_buffer {
	uint32_t addr;
	uint32_t size;
	void *map;
};

struct isp {
	int fd;
	volatile uint32_t *regs;
	struct isp_buffer stats;	/* two slots */
	struct isp_buffer nr3d;
	struct isp_buffer nr3d_coeff;

	unsigned int width, height;
	bool running;

	/* What the picture is to look like, and what is in the registers */
	unsigned int bayer;
	unsigned int dgain;		/* Q6 */
	uint16_t wb[3];			/* Q9 */
	struct isp_tuning tuning;
	struct {
		unsigned int bayer;
		unsigned int dgain;
		uint16_t wb[3];
		struct isp_tuning tuning;
	} applied;

	/* The pictures */
	uint32_t starts;
	uint32_t first;			/* the number at the start */
	unsigned int filling;		/* the slot the picture is written to */
	unsigned int next;		/* and the next one */
	unsigned int motion_blocks;
	struct fh8626_grid grid;
	bool have_grid;

	struct ae_controller ae;
	bool ae_synced;
	bool dgain_late;
	struct awb_controller awb;
	uint32_t awb_changed;
	struct motion_state motion;
};

size_t regs_nr3d_size(unsigned int width, unsigned int height);
size_t regs_nr3d_coeff_size(unsigned int width, unsigned int height);
void regs_init(struct isp *isp);
void regs_apply(struct isp *isp, bool all);
void regs_nr3d_history(struct isp *isp);
void regs_stats_slot(struct isp *isp, unsigned int slot);
void regs_read_grid(struct isp *isp, unsigned int slot,
		    struct fh8626_grid *grid);
unsigned int regs_motion_blocks(struct isp *isp);

#endif
