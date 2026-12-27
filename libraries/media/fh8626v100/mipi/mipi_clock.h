/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (C) 2026 OpenIPC */
#ifndef MIPI_CLOCK_H
#define MIPI_CLOCK_H

/* The sensor's input clock, 0 to stop it. Not in the SDK's libmipi. */
int mipi_sensor_clock(unsigned int hz);

#endif
