/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The parameter sets of a sequence
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef SETS_H
#define SETS_H

#include "dsp.h"

#define SETS_MAX	3

struct sets {
	struct {
		unsigned int type;
		size_t len;
	} nal[SETS_MAX];
	unsigned int num;
	size_t len;
};

/* With FH_VEU_* flags; without room it makes none */
void sets_make(struct sets *sets, const struct h264_seq *seq,
	       unsigned int flags, uint8_t *out, size_t size);

#endif
