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

#ifndef __VPPU_DRV_H__
#define __VPPU_DRV_H__

#include "mc_vppu.h"

/*VPU APB CFG*/
#define VPPU_CKG_EN							0x08
#define VPPU_CKG_SEL						0x0C
#define VPPU_MODULE_RESET					0x10

/*register offset*/
#define VPPU_CH0_CFG_OFFSET					0x100
#define VPPU_CH0_CMD_OFFSET					0x200
#define VPPU_CH0_COEF0_OFFSET				0x300
#define VPPU_CH0_COEF1_OFFSET				0x600
#define VPPU_CH1_CFG_OFFSET					0xA00
#define VPPU_CH1_CMD_OFFSET					0xB00
#define VPPU_CH1_COEF_OFFSET				0xC00

/*command queue offset*/
#define VPPU_CMD_CHN0_CMDOFFSET				0x700
#define VPPU_CMD_CHN1_CMDOFFSET				0x400

/*VPPU_MOD_GLB_CFG*/
#define VPPU_VERSION_ID						0x00
#define VPPU_CHN_CK_EB						0x04
#define VPPU_AXI_CFG						0x08
#define VPPU_AXI_STS						0x0C
#define VPPU_GLB_STS0						0xF0
#define VPPU_GLB_STS1						0xF4
#define VPPU_GLB_STS2						0xF8
#define VPPU_REG_ECO						0xFC

/*VPPU_MOD_CHN_CFG*/
#define VPPU_CHN_START						0x00
#define VPPU_CHN_CMD_NUM					0x04
#define VPPU_CHN_CMD_PTR					0x08
#define VPPU_CHN_BG_INFO					0x0C
#define VPPU_CHN_INT_STS					0x10
#define VPPU_CHN_INT_MASK					0x14
#define VPPU_CHN_INT_CLR					0x18
#define VPPU_CHN_INT_RAW					0x1C
#define VPPU_CH0_CSC_MATRIX_COEFF0			0x20
#define VPPU_CH0_CSC_MATRIX_COEFF1			0x24
#define VPPU_CH0_CSC_MATRIX_COEFF2			0x28
#define VPPU_CH0_CSC_MATRIX_OFFSET			0x2C
#define VPPU_IMG0_RIM_COLOR0				0x30
#define VPPU_IMG0_RIM_COLOR1				0x34
#define VPPU_IMG0_RIM_WIDTH					0x38
#define VPPU_CH0_CLIP_INFO					0x3C
#define VPPU_CH0_STS0						0xE0
#define VPPU_CH0_STS1						0xE4
#define VPPU_CH0_STS2						0xE8
#define VPPU_CH0_STS3						0xEC
#define VPPU_CH1_STS0						0xF0
#define VPPU_CH1_STS1						0xF4
#define VPPU_CH1_STS2						0xF8
#define VPPU_CH1_STS3						0xFC

/*VPPU_MOD_CHN_CMD*/
#define VPPU_CMD_WORK_MODE					0x00
#define VPPU_CMD_IMG0_SRC_CTRL				0x04
#define VPPU_CMD_OSD_G1_CTRL				0x04
#define VPPU_CMD_IMG0_SRC_START				0x08
#define VPPU_CMD_OSD_G1_SRC_START			0x08
#define VPPU_CMD_IMG0_SRC_SIZE				0x0C
#define VPPU_CMD_OSD_G1_SRC_SIZE			0x0C
#define VPPU_CMD_IMG0_SRC_PITCH				0x10
#define VPPU_CMD_OSD_G1_SRC_PITCH			0x10
#define VPPU_CMD_IMG0_SRC_BASE_ADDR_Y		0x14
#define VPPU_CMD_OSD_G1_SRC_BASE_ADDR		0x14
#define VPPU_CMD_IMG0_SRC_BASE_ADDR_UV		0x18
#define VPPU_CMD_OSD_G1_ALPHA_PARA			0x18
#define VPPU_CMD_IMG0_DES_START				0x1C
#define VPPU_CMD_OSD_G1_DES_START			0x1C
#define VPPU_CMD_IMG0_DES_SIZE				0x20
#define VPPU_CMD_OSD_G1_DES_SIZE			0x20

#define VPPU_CMD_IMG0_OT_BASE_ADDR_Y		0x24
#define VPPU_CMD_IMG0_OT_BASE_ADDR_UV		0x28

#define VPPU_CMD_IMG0_CM_PARA0				0x30
#define VPPU_CMD_IMG0_CM_PARA1				0x34
#define VPPU_CMD_IMG0_CM_PARA2				0x38
#define VPPU_CMD_IMG0_CM_PARA3				0x3C

#define VPPU_CMD_IMG1_SRC_CTRL				0x40
#define VPPU_CMD_OSD_G0_CTRL				0x40
#define VPPU_CMD_OSD_G2_CTRL				0x40
#define VPPU_CMD_IMG1_SRC_START				0x44
#define VPPU_CMD_OSD_G0_SRC_START			0x44
#define VPPU_CMD_OSD_G2_SRC_START			0x44
#define VPPU_CMD_IMG1_SRC_SIZE				0x48
#define VPPU_CMD_OSD_G0_SRC_SIZE			0x48
#define VPPU_CMD_OSD_G2_SRC_SIZE			0x48
#define VPPU_CMD_IMG1_SRC_PITCH				0x4C
#define VPPU_CMD_OSD_G0_SRC_PITCH			0x4C
#define VPPU_CMD_OSD_G2_SRC_PITCH			0x4C
#define VPPU_CMD_IMG1_SRC_BASE_ADDR_Y		0x50
#define VPPU_CMD_OSD_G0_SRC_BASE_ADDR		0x50
#define VPPU_CMD_OSD_G2_SRC_BASE_ADDR		0x50
#define VPPU_CMD_IMG1_SRC_BASE_ADDR_UV		0x54
#define VPPU_CMD_OSD_G0_ALPHA_PARA			0x54
#define VPPU_CMD_OSD_G2_ALPHA_PARA			0x54
#define VPPU_CMD_IMG1_DES_START				0x58
#define VPPU_CMD_OSD_G0_DES_START			0x58
#define VPPU_CMD_OSD_G2_DES_START			0x58

#define VPPU_CMD_CH0_WOUT0_CTRL				0x60
#define VPPU_CMD_CH0_WOUT0_BLK_SIZE			0x64
#define VPPU_CMD_CH0_WOUT0_BLK_START		0x68
#define VPPU_CMD_CH0_WOUT0_DISP_PITCH		0x6C
#define VPPU_CMD_CH0_WOUT0_BASE_ADDR_Y		0x70
#define VPPU_CMD_CH0_WOUT0_BASE_ADDR_UV		0x74

#define VPPU_CMD_CH0_WOUT1_CTRL				0x80
#define VPPU_CMD_CH0_WOUT1_BLK_SIZE			0x84
#define VPPU_CMD_CH0_WOUT1_BLK_START		0x88
#define VPPU_CMD_CH0_WOUT1_DISP_PITCH		0x8C
#define VPPU_CMD_CH0_WOUT1_BASE_ADDR_Y		0x90
#define VPPU_CMD_CH0_WOUT1_BASE_ADDR_UV		0x94

#define VPPU_CMD_CH0_WOUT2_CTRL				0xA0
#define VPPU_CMD_CH0_WOUT2_BLK_SIZE			0xA4
#define VPPU_CMD_CH0_WOUT2_BLK_START		0xA8
#define VPPU_CMD_CH0_WOUT2_DISP_PITCH		0xAC
#define VPPU_CMD_CH0_WOUT2_BASE_ADDR_Y		0xB0
#define VPPU_CMD_CH0_WOUT2_BASE_ADDR_UV		0xB4

#define VPPU_CMD_CH1_WOUT0_CTRL				0x60
#define VPPU_CMD_CH1_WOUT0_BLK_SIZE			0x64
#define VPPU_CMD_CH1_WOUT0_BLK_START		0x68
#define VPPU_CMD_CH1_WOUT0_DISP_PITCH		0x6C
#define VPPU_CMD_CH1_WOUT0_BASE_ADDR_Y		0x70
#define VPPU_CMD_CH1_WOUT0_BASE_ADDR_UV		0x74

#define VPPU_CMD_CH1_SC_RGB_INPUT_SIZE		0x78
#define VPPU_CMD_CH1_SC_RGB_CTRL			0x7C

/*VPPU_MOD_CHN_COEF*/
#define VPPU_CMD_CH0_SC_COEF_H_Y_TABLE0		0x100
#define VPPU_CMD_CH0_SC_COEF_H_C_TABLE0		0x200
#define VPPU_CMD_CH0_SC_COEF_V_Y_TABLE0		0x300
#define VPPU_CMD_CH0_SC_COEF_V_C_TABLE0		0x380

#define VPPU_CMD_CH0_SC_COEF_H_Y_TABLE1		0x400
#define VPPU_CMD_CH0_SC_COEF_H_C_TABLE1		0x500
#define VPPU_CMD_CH0_SC_COEF_V_Y_TABLE1		0x600
#define VPPU_CMD_CH0_SC_COEF_V_C_TABLE1		0x680

#define VPPU_CMD_CH1_SC_COEF_H_Y_TABLE		0x100
#define VPPU_CMD_CH1_SC_COEF_H_C_TABLE		0x200
#define VPPU_CMD_CH1_SC_COEF_V_Y_TABLE		0x300
#define VPPU_CMD_CH1_SC_COEF_V_C_TABLE		0x380

union _vppu_addr_tag {
	struct _vppu_addr_map {
		volatile unsigned int addr					:32;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_start_tag {
	struct _vppu_start_map {
		volatile unsigned int x						:12;
		volatile unsigned int reserved0				:4;
		volatile unsigned int y						:12;
		volatile unsigned int reserved1				:4;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_size_tag {
	struct _vppu_size_map {
		volatile unsigned int width					:13;
		volatile unsigned int reserved0				:3;
		volatile unsigned int height				:13;
		volatile unsigned int reserved1				:3;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_pitch_tag {
	struct _vppu_pitch_map {
		volatile unsigned int pitch					:13;
		volatile unsigned int reserved0				:3;
		volatile unsigned int orig_height			:13;
		volatile unsigned int reserved1				:3;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_chn_bg_info_tag {
	struct _vppu_chn_bg_info_map {
		volatile unsigned int backgroundr			:8;
		volatile unsigned int backgroundg			:8;
		volatile unsigned int backgroundb			:8;
		volatile unsigned int backgrounda			:8;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_ch0_csc_matrix_coeff_tag {
	struct _vppu_ch0_csc_matrix_coeff_map {
		volatile unsigned int gy					:10;
		volatile unsigned int bcb					:10;
		volatile unsigned int rcr					:10;
		volatile unsigned int reserved				:2;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_ch0_csc_matrix_offset_tag {
	struct _vppu_ch0_csc_matrix_offset_map {
		volatile unsigned int gyofs					:10;
		volatile unsigned int bcbofs				:10;
		volatile unsigned int rcrofs				:10;
		volatile unsigned int reserved				:2;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_img0_rim_color_tag {
	struct _vppu_img0_rim_color_map {
		volatile unsigned int rim_c_y				:8;
		volatile unsigned int rim_c_cb				:8;
		volatile unsigned int rim_c_cr				:8;
		volatile unsigned int reserved				:8;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_img0_rim_width_tag {
	struct _vppu_img0_rim_width_map {
		volatile unsigned int rim_width				:2;
		volatile unsigned int reserved				:30;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_ch0_clip_info_tag {
	struct _vppu_ch0_clip_info_map {
		volatile unsigned int yrgbcliplow			:8;
		volatile unsigned int yrgbcliphigh			:8;
		volatile unsigned int cbcrcliplow			:8;
		volatile unsigned int cbcrcliphigh			:8;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_cmd_work_mode_tag {
	struct _vppu_cmd_work_mode_map {
		volatile unsigned int layer1_eb				:1;
		volatile unsigned int reserved0				:1;
		volatile unsigned int layer2_eb				:1;
		volatile unsigned int layer2_is_img1		:1;
		volatile unsigned int img0_deci_en			:1;
		volatile unsigned int img0_deci_mode		:2;
		volatile unsigned int reserved1				:1;
		volatile unsigned int ch0_wout1_eb			:1;
		volatile unsigned int ch0_wout2_eb			:1;
		volatile unsigned int reserved2				:6;
		volatile unsigned int img0_galpha			:8;
		volatile unsigned int img1_galpha			:8;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_cmd_img_src_ctrl_tag {
	struct _vppu_cmd_img_src_ctrl_map {
		volatile unsigned int img_format			:1;
		volatile unsigned int reserved0				:1;
		volatile unsigned int img0_fbc_en			:1;
		volatile unsigned int img_uv_order			:1;
		volatile unsigned int reserved1				:1;
		volatile unsigned int img0_rim_en			:1;
		volatile unsigned int img0_rim_color_sel	:1;
		volatile unsigned int img0_scalar_en		:1;
		volatile unsigned int reserved2				:24;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_cmd_img0_cm_para0_tag {
	struct _vppu_cmd_img0_cm_para0_map {
		volatile unsigned int brightness			:8;
		volatile unsigned int satvxcontrs			:11;
		volatile unsigned int reserved				:13;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_cmd_img0_cm_para1_tag {
	struct _vppu_cmd_img0_cm_para1_map {
		volatile unsigned int huesinvalue			:6;
		volatile unsigned int sighuesin				:1;
		volatile unsigned int reserved0				:1;
		volatile unsigned int huecosvalue			:6;
		volatile unsigned int sighuecos				:1;
		volatile unsigned int reserved1				:17;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_cmd_img0_cm_para2_tag {
	struct _vppu_cmd_img0_cm_para2_map {
		volatile unsigned int shth0					:8;
		volatile unsigned int shth1					:8;
		volatile unsigned int k0					:4;
		volatile unsigned int k1					:4;
		volatile unsigned int reserved				:8;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_cmd_img0_cm_para3_tag {
	struct _vppu_cmd_img0_cm_para3_map {
		volatile unsigned int controffset			:8;
		volatile unsigned int reserved0				:8;
		volatile unsigned int contrslope			:5;
		volatile unsigned int reserved1				:11;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_cmd_osd_src_ctrl_tag {
	struct _vppu_cmd_osd_src_ctrl_map {
		volatile unsigned int osd_format			:2;
		volatile unsigned int osd_fbc_en			:1;
		volatile unsigned int osd_alpha_order		:1;
		volatile unsigned int osd_byte_order		:1;
		volatile unsigned int reserved0				:2;
		volatile unsigned int osd_rgb_extend		:2;
		volatile unsigned int reserved1				:23;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_cmd_osd_alpha_para_tag {
	struct _vppu_cmd_osd_alpha_para_map {
		volatile unsigned int osd_palpha_en			:1;
		volatile unsigned int osd_pre_multi_en		:1;
		volatile unsigned int osd_palpha_range		:1;
		volatile unsigned int reserved				:5;
		volatile unsigned int osd_galpha			:8;
		volatile unsigned int osd_alpha_v0			:8;
		volatile unsigned int osd_alpha_v1			:8;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_cmd_wout_ctrl_tag {
	struct _vppu_cmd_wout_ctrl_map {
		volatile unsigned int wout_format			:3;
		volatile unsigned int wout_fbc_en			:1;
		volatile unsigned int wout_endian			:3;
		volatile unsigned int alphauv_order			:1;
		volatile unsigned int argb1555_threshold	:8;
		volatile unsigned int argb1555_compare_mode	:1;
		volatile unsigned int rgb2yuv_matrix_sel	:2;
		volatile unsigned int rgb2yuv_clip_en		:1;
		volatile unsigned int rgb2yuv_clip_mode		:1;
		volatile unsigned int wout_mirror_mode		:1;
		volatile unsigned int wout_flip_mode		:1;
		volatile unsigned int wout_img0_bypass		:1;
		volatile unsigned int reserved				:8;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_cmd_sc_rgb_ctrl_tag {
	struct _vppu_cmd_sc_rgb_ctrl_map {
		volatile unsigned int sc_rgb_en				:1;
		volatile unsigned int sc_rgb_after_blending	:1;
		volatile unsigned int reserved				:30;
	}mbits;
	volatile unsigned int dwvalue;
};

union _vppu_cmd_scaling_coef_tag {
	struct _vppu_cmd_scaling_coef_map {
		volatile unsigned int coef0					:9;
		volatile unsigned int coef1					:9;
		volatile unsigned int reserved				:14;
	}mbits;
	volatile unsigned int dwvalue;
};

#endif /* __VPPU_DRV_H__ */

