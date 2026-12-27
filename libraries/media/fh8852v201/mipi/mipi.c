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
	switch (frq_range) {
	case R_80_89: case R_90_99:
		return 0x14;
	case R_100_109:
		return 0x12;
	case R_110_129:
		return 0x10;
	case R_130_139:
		return 0x0f;
	case R_140_149: case R_150_169: case R_170_179:
		return 0x0e;
	case R_180_199: case R_200_219: case R_220_239: case R_240_249:
		return 0x0d;
	case R_250_269: case R_270_299: case R_300_329: case R_330_359:
		return 0x0c;
	case R_360_399: case R_400_449: case R_450_499:
		return 0x0b;
	case R_500_549: case R_550_599: case R_600_649: case R_650_699:
	case R_700_749: case R_750_799:
		return 0x0a;
	case R_800_849: case R_850_899: case R_900_949: case R_950_999:
		return 0x09;
	case R_1000_1049: case R_1050_1099: case R_1100_1149:
	case R_1150_1199: case R_1200_1249: case R_1250_1299:
		return 0x08;
	default:
		return 0x07;
	}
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
