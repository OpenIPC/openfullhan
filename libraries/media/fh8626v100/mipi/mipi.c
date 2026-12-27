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
#include "mipi/mipi_ctrl.h"
#include "mipi_clock.h"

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

EXPORT void mipi_init(struct mipi_conf *config)
{
	struct fh_csi_config csi = {
		.lanes = config->lane_num,
		.rate_range = config->frq_range,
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
	static char version[] = "OpenIPC libmipi for FH8626V100";

	if (print_enable)
		puts(version);
	return version;
}
