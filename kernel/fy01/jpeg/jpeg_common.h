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

#ifndef __JPEG_COMMON_H__
#define __JPEG_COMMON_H__

#include "mc_jpeg.h"

#define DBG_INF_ERR			(1)
#define DBG_INF_INFO		(2)
#define DBG_INF_DETAIL		(3)
#define DBG_INF_DEBUG		(4)
#define DBG_INF_LEVEL_MASK	(0x0000000f)

/*dmesg.proc kmsg*/
#define d_printk(level, fmt, arg...) \
	do { \
			if ((level & DBG_INF_LEVEL_MASK) == DBG_INF_ERR) { \
				printk(KERN_ERR "[jpegllderr]: " fmt, ##arg); \
			} else { \
				if ((level & DBG_INF_LEVEL_MASK) <= DBG_INF_DETAIL) { \
					printk(KERN_INFO "[jpeglld]: " fmt, ##arg); \
				} \
			} \
	} while (0)

#define ALIGN_TO(x, iAlign) ( (((unsigned int)(x)) + (iAlign) - 1) & (~((iAlign) - 1)) )

#define JPEG_WIDTH_MAX		4096
#define JPEG_HEIGHT_MAX		4095

enum jpeg_tags {
	JPEG_IMAGE_START = 0xFFD8,
	JPEG_IMAGE_END = 0xFFD9,
	JPEG_SCAN_START = 0xFFDA,
	JPEG_MODULO_START = 0xFFD0,
	JPEG_MODULO_END = 0xFFD7,
	JPEG_FRAME_START = 0xFFC0,
	JPEG_FRAME_SOF1 = 0xFFC1,//some pic use this
};

struct jpeg_size {
	uint16_t width;
	uint16_t height;
};

typedef struct {
	uint32_t init_cnt;
	struct regmap *vdu_ahb_reg;
	uint32_t jpeg_cfg_base;
	struct clk *vdu_jpeg_clk;
	uint32_t stm_len;
	uint32_t imgsize_ptr;
	struct jpeg_size imgsize;
	struct completion irq_done;
	struct mutex jpeg_mutex;
} jpeg_context_t;

uint32_t JPEG_ReadReg(uint32_t addr);
void JPEG_WriteReg(uint32_t addr, uint32_t val);

uint32_t JPEG_GetIntStatus(void);
void JPEG_SetIntClear(void);
void JPEG_SetReg1(uint32_t val);
void JPEG_SetNMCU(uint32_t NMCU);
void JPEG_SetReg3(uint32_t val);
void JPEG_SetReg4(uint32_t val);
void JPEG_SetReg5(uint32_t val);
void JPEG_SetReg6(uint32_t val);
void JPEG_SetSTMAddr0(uint32_t STMAddr0);
void JPEG_SetSTMAddr1(uint32_t STMAddr1);
void JPEG_SetBuff0Size(uint32_t Buff0Size);
void JPEG_SetBuff1Size(uint32_t Buff1Size);
void JPEG_SetCurLumaOffset(uint32_t CurLumaOffset);
void JPEG_SetCurChromaOffset(uint32_t CurChromaOffset);
void JPEG_SetReg10(uint32_t val);
void JPEG_SetReg11(uint32_t val);
void JPEG_SetOutLengthMux(uint32_t val);
uint32_t JPEG_GetOutLength(void);
void JPEG_SetMbRateCtrl(uint32_t val);

void JPEG_SetLumaQMem(uint32_t *LumaQTbl);
void JPEG_SetChromaQMem(uint32_t *ChromaQTbl);
void JPEG_SetQMem(void);
void JPEG_MakeTables(uint32_t Qfactor, uint8_t *LumaQTbl, uint8_t *ChromaQTbl);
void JPEG_Fix_ImgSize(uint32_t imgsize_ptr);
void JPEG_SetDHTMem(void);
void JPEG_SetHuffEnc(void);

void JPEG_SetIntEnable(void);
void JPEG_SetEncDecStart(void);
uint32_t JPEG_GetSTMLenStatus(void);

void *JPEG_Create_Handle(void);
void JPEG_Destroy_Handle(void);
irqreturn_t JPEG_Irq_Handler(int irq, void *priv);

void JPEG_Set_Context(jpeg_context_t *jpeg_context);
jpeg_context_t *JPEG_Get_Context(void);

#endif /* __JPEG_COMMON_H__ */

