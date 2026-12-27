/* SPDX-License-Identifier: GPL-2.0-only */
/* Registers of Molchip's I2S, from regs_i2s.h of the SDK's kernel and i2s.ko */
#ifndef __REGS_I2S_H__
#define __REGS_I2S_H__

#include <linux/bits.h>

#define I2S_FIFO		0x00
#define I2S_CLKDIV		0x04
#define I2S_CTL0		0x08
#define   CTL0_SLAVE		BIT(3)
#define   CTL0_MODE		GENMASK(7, 6)	/* 1: receive, 2: transmit */
#define   CTL0_SHORT_FRAME	BIT(8)
#define   CTL0_SCK		BIT(11)
#define   CTL0_DUMMY		GENMASK(14, 13)
#define   CTL0_DMA		BIT(14)		/* also runs a master */
#define I2S_CTL1		0x0c
#define   CTL1_DEFAULT		0xf11
#define   CTL1_SLAVE_TX		BIT(14)
#define   CTL1_SLAVE_RX		BIT(15)
#define I2S_CTL2		0x10
#define I2S_CTL3		0x14		/* the receiver's thresholds */
#define I2S_CTL4		0x38		/* the transmitter's thresholds */
#define   TX_FULL		0x3f
#define   FIFO_THRESHOLD	0x20
#define   FIFO_THRESHOLD_20CHN	0x1e
#define I2S_CTL5		0x40
#define I2S_CLKML		0x50
#define I2S_CLKMH		0x54
#define I2S_CLKNL		0x58
#define I2S_CLKNH		0x5c
#define I2S_CTL6		0x60		/* half the bits of a frame */
#define I2S_CTL7		0x64		/* i2s.ko sets bit 15 for shared pins */
#define   CTL7_SHARED		BIT(15)

/* Soft resets in the AP's APB registers */
#define AP_APB_RESET		0x08

#endif
