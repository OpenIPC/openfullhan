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

#ifndef __VPPU_COMMON_H__
#define __VPPU_COMMON_H__

#include "mc_vppu.h"
#include "vppu_interface.h"
#include "fybase.h"

#define VPPU_SUCCESS		0
#define ALIGN_TO(x, iAlign) ( (((unsigned int)(x)) + (iAlign) - 1) & (~((iAlign) - 1)) )

#define VPPU_LOG_ID			66

#define DBG_INF_ERR			(1)
#define DBG_INF_INFO		(2)
#define DBG_INF_DETAIL		(3)
#define DBG_INF_DEBUG0		(4)
#define DBG_INF_DEBUG1		(5)
#define DBG_INF_DEBUG2		(6)
#define DBG_INF_LEVEL_MASK	(0x0000000f)

/*to the MPP's log*/
#define d_printk(level, fmt, arg...) \
	do { \
			if ((level & DBG_INF_LEVEL_MASK) == DBG_INF_ERR) { \
				FY_LOG(FY_LOG_ERR, VPPU_LOG_ID, fmt, ##arg); \
			} else { \
				if ((level & DBG_INF_LEVEL_MASK) <= DBG_INF_DETAIL) { \
					FY_LOG(FY_LOG_DEBUG, VPPU_LOG_ID, fmt, ##arg); \
				} \
			} \
	} while (0)

#define VPPU_IMG0_MAX_WIDTH			4096
#define VPPU_IMG1_MAX_WIDTH			2048
#define VPPU_OSD_MAX_WIDTH			4096
#define VPPU_WOUT_MAX_WIDTH			4096

#define VPPU_YUVSC0_MAX_WIDTH		4096
#define VPPU_YUVSC1_MAX_WIDTH		2048
#define VPPU_OSD1_RGBSC_MAX_WIDTH	4096
#define VPPU_CH1_RGBSC_MAX_WIDTH	2048

typedef struct {
	struct regmap *vpu_apb_reg;
	uint32_t vppu_cfg_base;
	uint32_t vdma_apb_cfg_base;
	uint32_t vdma_axi_cfg_base;
	struct clk *vpu_vppu_clk;
	struct clk *vpu_mux_vppu;
	struct clk *vpu_apb_vdma;
	struct clk *vpu_axi_vdma;
} vppu_context_t;

uint32_t readreg(uint32_t addr);
void writereg(uint32_t addr, uint32_t val);

uint32_t vppu_int_status(uint8_t chn_id);
void vppu_int_clr(uint8_t chn_id);
int vppu_clk_down(void);
int vppu_clk_on(void);
int vppu_ch0_reset(void);
int vppu_ch1_reset(void);
int vppu_reset(void);
int vppu_check_ch0_cfg_data(vppu_cmd_t *cmd);
int vppu_check_ch1_cfg_data(g2d_cmd_t *cmd);
int vppu_set_ch0_param(void *param, uint32_t cmdptr, uint32_t param_type);
int vppu_set_ch1_param(void *param, uint32_t cmdptr, uint32_t param_type);
int vppu_proc(uint8_t chn_id, uint8_t cmd_num, uint32_t cmdbase);

uint32_t vdma_int_status(void);
void vdma_int_clr(void);
int vdma_clk_down(void);
int vdma_clk_on(void);
int vdma_module_reset(void);
int vdma_check_cfg_data(vdma_cmdset_t *param);
int vdma_set_param(void *param, uint32_t cmdptr, uint8_t is_uv);
int vdma_proc(uint32_t cmdptr);

vppu_context_t *vppu_get_context(void);

#endif /* __VPPU_COMMON_H__ */

