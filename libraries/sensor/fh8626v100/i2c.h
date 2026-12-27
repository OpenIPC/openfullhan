/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (C) 2026 OpenIPC */
#ifndef SENSOR_I2C_H
#define SENSOR_I2C_H

#include <stdint.h>

/* 8-bit registers of 8 bits, on /dev/i2c-0 */
int i2c_open(unsigned int addr);
void i2c_close(void);
int i2c_write(uint8_t reg, uint8_t val);
int i2c_write_all(const uint8_t (*regs)[2], unsigned int count);
int i2c_read(uint8_t reg);		/* the value, or below 0 */

/* The same with 16-bit register addresses */
int i2c_write16(uint16_t reg, uint8_t val);
int i2c_read16(uint16_t reg);

#endif
