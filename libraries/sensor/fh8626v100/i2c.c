// SPDX-License-Identifier: GPL-2.0-only
/*
 * A sensor's registers
 *
 * Copyright (C) 2026 OpenIPC
 */
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "i2c.h"

static int fd = -1;
static unsigned int dev;

int i2c_open(unsigned int addr)
{
	dev = addr;
	if (fd < 0)
		fd = open("/dev/i2c-0", O_RDWR | O_CLOEXEC);
	if (fd < 0)
		perror("/dev/i2c-0");
	return fd < 0 ? -1 : 0;
}

void i2c_close(void)
{
	if (fd >= 0)
		close(fd);
	fd = -1;
}

int i2c_write(uint8_t reg, uint8_t val)
{
	uint8_t buf[2] = { reg, val };
	struct i2c_msg msg = { .addr = dev, .len = 2, .buf = buf };
	struct i2c_rdwr_ioctl_data xfer = { &msg, 1 };

	return ioctl(fd, I2C_RDWR, &xfer) == 1 ? 0 : -1;
}

int i2c_write_all(const uint8_t (*regs)[2], unsigned int count)
{
	unsigned int i;

	for (i = 0; i < count; i++)
		if (i2c_write(regs[i][0], regs[i][1]))
			return -1;
	return 0;
}

int i2c_read(uint8_t reg)
{
	uint8_t val;
	struct i2c_msg msg[2] = {
		{ .addr = dev, .len = 1, .buf = &reg },
		{ .addr = dev, .flags = I2C_M_RD, .len = 1, .buf = &val },
	};
	struct i2c_rdwr_ioctl_data xfer = { msg, 2 };

	return ioctl(fd, I2C_RDWR, &xfer) == 2 ? val : -1;
}

int i2c_write16(uint16_t reg, uint8_t val)
{
	uint8_t buf[3] = { reg >> 8, reg, val };
	struct i2c_msg msg = { .addr = dev, .len = 3, .buf = buf };
	struct i2c_rdwr_ioctl_data xfer = { &msg, 1 };

	return ioctl(fd, I2C_RDWR, &xfer) == 1 ? 0 : -1;
}

int i2c_read16(uint16_t reg)
{
	uint8_t buf[2] = { reg >> 8, reg }, val;
	struct i2c_msg msg[2] = {
		{ .addr = dev, .len = 2, .buf = buf },
		{ .addr = dev, .flags = I2C_M_RD, .len = 1, .buf = &val },
	};
	struct i2c_rdwr_ioctl_data xfer = { msg, 2 };

	return ioctl(fd, I2C_RDWR, &xfer) == 2 ? val : -1;
}
