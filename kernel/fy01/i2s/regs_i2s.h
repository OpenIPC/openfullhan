/*
 * Copyright (C) 2019 MOLCHIP(Shanghai) Co., Ltd.
 * Author: Junbao Zhang<junbao.zhang@molchip.com>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 */

#ifndef __MOLCHIP_REGS_IIS_H__
#define __MOLCHIP_REGS_IIS_H__

#define MOLCHIP_IISFIFO			(0x00)
#define MOLCHIP_IISCLKDIV		(0x04)
#define MOLCHIP_IISCTL0			(0x08)
#define MOLCHIP_IISCTL1			(0x0C)
#define MOLCHIP_IISCTL2			(0x10)
#define MOLCHIP_IISCTL3			(0x14)
#define MOLCHIP_IISINTEN		(0x18)
#define MOLCHIP_IISINTCLR		(0x1C)
#define MOLCHIP_IISRAWINT		(0x20)
#define MOLCHIP_IISCTL4			(0x38)
#define MOLCHIP_IISCTL5			(0x40)
#define MOLCHIP_IISCLKML		(0x50)
#define MOLCHIP_IISCLKMH		(0x54)
#define MOLCHIP_IISCLKNL		(0x58)
#define MOLCHIP_IISCLKNH		(0x5C)
#define MOLCHIP_IISCTL6			(0x60)

//CTL0
#define NG_RX			BIT(0)
#define NG_TX			BIT(1)

#define I2S_MSB_MASK	2

#define I2S_MASTER_MASK	3
#define Master(x)		(x << I2S_MASTER_MASK)


#define RTxMode_Offset	6
#define RTXMode(x)		(x << RTxMode_Offset)

#define SHRTF_Offset	8
#define SHRTF(x)		(x << SHRTF_Offset)

#define I2S_SCK_MASK	11
#define I2S_DUMMY_MASK	13

#define I2S_DMA_MASK	14
#define DMA_EN(x)		(x << I2S_DMA_MASK)

//CTL1
#define SLV_TX_MASK		14
#define SLV_RX_MASK		15

#define SLV_TX_EN(x)	(x << SLV_TX_MASK)
#define SLV_RX_EN(x)	(x << SLV_RX_MASK)

#define TX_FULL_THREASHOLD	0x3F
#define TX_EMPTY_THREASHOLD	0x20
#define AMD_TX_EMPTY_THREASHOLD  0x1E

#define AMD_RX_FULL_THREASHOLD	0x1E
#define RX_FULL_THREASHOLD	0x20
#define RX_EMPTY_THREASHOLD	0x0

#define THREASHOLD_OFFSET	8

#define RX_OVF_INT_EN		(1 << 4)

#endif /* __MOLCHIP_REGS_IIS_H__ */

