/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Inside libadvapi
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef ADVAPI_H
#define ADVAPI_H

#include <stdint.h>

#define EXPORT __attribute__((visibility("default")))

int adv_ioctl(int fd, unsigned long cmd, void *arg);

/* Sets the cells of a cols x rows grid over the picture that have text */
void osd_mask(uint8_t *mask, unsigned int cols, unsigned int rows);

#endif
