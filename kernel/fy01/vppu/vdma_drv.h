/*
 * Copyright (C) 2019 MOLCHIP(Shanghai) Co., Ltd.
 * Author: Tiago Dong<tiago.dong@molchip.com>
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

#ifndef __VDMA_DRV_H__
#define __VDMA_DRV_H__

#include "mc_vppu.h"

/*VPU APB CFG*/
#define VDMA_CKG_EN						0x04
#define VDMA_MODULE_RESET				0x10

/*VDMA GLB CFG*/
#define VDMA_INT						0x00
#define VDMA_TC_INT_CLR					0x08
#define VDMA_ERRWDTABT_INT_CLR			0x10
#define VDMA_WOVALUE					0x50

/*VDMA CHN CFG*/
#define VDMA_CHN_CTRL					0x100
#define VDMA_CHN_CFG					0x104
#define VDMA_CHN_SRCADDR				0x108
#define VDMA_CHN_DSTADDR				0x10C
#define VDMA_CHN_LLP					0x110
#define VDMA_CHN_TRANSFER_SIZE			0x114
#define VDMA_CHN_SRCDST_STRIDE			0x118
#define VDMA_CHN_OFFSET					0x20

#define VDMA_MEM_OFFSET					0x40

#endif /* __VDMA_DRV_H__ */

