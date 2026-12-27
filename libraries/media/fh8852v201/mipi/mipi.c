// SPDX-License-Identifier: GPL-2.0-only
/*
 * libmipi: the sensor's receiver and input clock, for the sensor libraries.
 * The receiver runs until the process ends.
 *
 * Copyright (C) 2026 OpenIPC
 */
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/ioctl.h>

#include "fh_media_uapi.h"
#include "isp_ext/mipi_api.h"
#include "mipi/mipi_clock.h"

#define EXPORT __attribute__((visibility("default")))

static int device(void)
{
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	static int fd = -1;

	pthread_mutex_lock(&lock);
	if (fd < 0) {
		fd = open("/dev/fh_media", O_RDWR | O_CLOEXEC);
		if (fd < 0)
			perror("libmipi: /dev/fh_media");
	}
	pthread_mutex_unlock(&lock);

	return fd;
}

/* The SDK's names of the bit rates to this PHY's codes, which go down */
static unsigned int rate_range(int frq_range)
{
	static const unsigned char code[] = {
		0x0f, 0x0d, 0x0b, 0x09, 0x09, 0x08, 0x08,
		0x07, 0x07, 0x07, 0x07, 0x07, 0x06,
	};

	if (frq_range == R_100_109)
		return 0x0d;
	if (frq_range == R_130_139 || frq_range == R_140_149)
		return 0x0c;
	frq_range &= 0xf;
	return frq_range < (int)sizeof(code) ? code[frq_range] : 0x06;
}

EXPORT void mipi_init(struct mipi_conf *config)
{
	struct fh_csi_config csi = {
		.lanes = config->lane_num,
		.rate_range = rate_range(config->frq_range),
	};

	if (config->raw_type != RAW10)
		fprintf(stderr, "libmipi: only RAW10 is supported\n");
	else if (ioctl(device(), FH_CSI_START, &csi))
		perror("libmipi: receiver");
}

EXPORT int mipi_sensor_clock(unsigned int hz)
{
	return ioctl(device(), FH_CSI_CLOCK, &hz);
}

EXPORT char *get_mipi_version(unsigned int print_enable)
{
	static char version[] = "OpenIPC libmipi for FH8852V201";

	if (print_enable)
		puts(version);
	return version;
}
