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

#include "vppu_common.h"
#include "vppu_drv.h"

typedef enum {
	VPPU_MOD_CHN_CFG = 0,
	VPPU_MOD_CHN_CMD,
} vppu_module_id_e;

typedef enum {
	VPPU_IMG_YUV420 = 0,
	VPPU_IMG_YUV422 = 1,
} vppu_yuv_format_e;

typedef enum {
	VPPU_OSD_ARGB1555 = 0,
	VPPU_OSD_ARGB4444 = 1,
	VPPU_OSD_ARGB8888 = 2,
} vppu_argb_format_e;

typedef enum {
	VPPU_WOUT_YUV420 = 0,
	VPPU_WOUT_YUV422,
	VPPU_WOUT_ARGB1555 = 4,
	VPPU_WOUT_ARGB4444,
	VPPU_WOUT_ARGB8888,
} vppu_wout_format_e;

typedef enum {
	VPPU_IMG0_SCALAR0 = 0,
	VPPU_IMG0_SCALAR1,
	VPPU_CHN1_SCALAR,
} vppu_sc_module_e;

typedef struct {
	int coef[3][3];
	int offset[3];
} vppu_y2r_matrix_t;

/*typedef struct {
	int16_t hor_y[16][8];
	int16_t hor_c[16][4];
	int16_t vert_y[16][4];
	int16_t vert_c[16][4];
} vppu_scaling_coef_t;*/

int Y2R_Matrix601[12] = {
	4096, 0, 5743, -735052,
	4096, -1410, -2925, 554840,
	4096, 7258, 0, -929038,
};

int Reduce_Y2R_Matrix601[12] = {
	4769, 0, 6537, -913087,
	4769, -1605, -3330, 555316,
	4769, 8263, 0, -1133920,
};

int R2Y_Matrix601[12] = {
	1225, 2404, 467, 0,
	-691, -1357, 2048, 524288,
	2048, -1715, -333, 524288,
};

int Reduce_R2Y_Matrix601[12] = {
	1052, 2065, 401, 65536,
	-607, -1192, 1799, 524288,
	1799, -1506, -293, 524288,
};

int Y2R_Matrix709[12] = {
	4096, 0, 6450, -825649,
	4096, -767, -1917, 343644,
	4096, 7601, 0, -927869,
};

int Reduce_Y2R_Matrix709[12] = {
	4769, 0, 7343, -1016222,
	4769, -873, -2183, 314893,
	4769, 8652, 0, -1183816,
};

int R2Y_Matrix709[12] = {
	871, 2929, 296, 0,
	-469, -1579, 2048, 524288,
	2048, -1860, -188, 524288,
};

int Reduce_R2Y_Matrix709[12] = {
	748, 2516, 254, 65536,
	-412, -1387, 1799, 524288,
	1799, -1634, -165, 524288,
};

int Y2R_Matrix2020[12] = {
	4096, 0, 6040, -773115,
	4096, -674, -2340, 385827,
	4096, 7706, 0, -986395,
};

int Reduce_Y2R_Matrix2020[12] = {
	4769, 0, 6876, -956418,
	4769, -767, -2664, 362913,
	4769, 8773, 0, -1199215,
};

int R2Y_Matrix2020[12] = {
	1076, 2777, 243, 0,
	-572, -1476, 2048, 524288,
	2048, -1883, -165, 524288,
};

int Reduce_R2Y_Matrix2020[12] = {
	924, 2385, 209, 65536,
	-502, -1297, 1799, 524288,
	1799, -1654, -145, 524288,
};

//Min-Proximity Interpolation
int16_t vppu_minprox_8tap[16][8] = {
	{0, 0, 0, 255, 1, 0, 0, 0}, {0, 0, 0, 255, 1, 0, 0, 0},
	{0, 0, 0, 255, 1, 0, 0, 0}, {0, 0, 0, 255, 1, 0, 0, 0},
	{0, 0, 0, 255, 1, 0, 0, 0}, {0, 0, 0, 255, 1, 0, 0, 0},
	{0, 0, 0, 255, 1, 0, 0, 0}, {0, 0, 0, 255, 1, 0, 0, 0},
	{0, 0, 0, 255, 1, 0, 0, 0}, {0, 0, 0, 255, 1, 0, 0, 0},
	{0, 0, 0, 255, 1, 0, 0, 0}, {0, 0, 0, 255, 1, 0, 0, 0},
	{0, 0, 0, 255, 1, 0, 0, 0}, {0, 0, 0, 255, 1, 0, 0, 0},
	{0, 0, 0, 255, 1, 0, 0, 0}, {0, 0, 0, 255, 1, 0, 0, 0},
};

int16_t vppu_minprox_4tap[16][4] = {
	{0, 255, 1, 0}, {0, 255, 1, 0},
	{0, 255, 1, 0}, {0, 255, 1, 0},
	{0, 255, 1, 0}, {0, 255, 1, 0},
	{0, 255, 1, 0}, {0, 255, 1, 0},
	{0, 255, 1, 0}, {0, 255, 1, 0},
	{0, 255, 1, 0}, {0, 255, 1, 0},
	{0, 255, 1, 0}, {0, 255, 1, 0},
	{0, 255, 1, 0}, {0, 255, 1, 0},
};

//Linear Interpolation
int16_t vppu_linear_8tap[16][8] = {
	{0, 0, 0, 255, 1, 0, 0, 0}, {0, 0, 0, 240, 16, 0, 0, 0},
	{0, 0, 0, 224, 32, 0, 0, 0}, {0, 0, 0, 208, 48, 0, 0, 0},
	{0, 0, 0, 192, 64, 0, 0, 0}, {0, 0, 0, 176, 80, 0, 0, 0},
	{0, 0, 0, 160, 96, 0, 0, 0}, {0, 0, 0, 144, 112, 0, 0, 0},
	{0, 0, 0, 128, 128, 0, 0, 0}, {0, 0, 0, 112, 144, 0, 0, 0},
	{0, 0, 0, 96, 160, 0, 0, 0}, {0, 0, 0, 80, 176, 0, 0, 0},
	{0, 0, 0, 64, 192, 0, 0, 0}, {0, 0, 0, 48, 208, 0, 0, 0},
	{0, 0, 0, 32, 224, 0, 0, 0}, {0, 0, 0, 16, 240, 0, 0, 0},
};

int16_t vppu_linear_4tap[16][4] = {
	{0, 255, 1, 0}, {0, 240, 16, 0},
	{0, 224, 32, 0}, {0, 208, 48, 0},
	{0, 192, 64, 0}, {0, 176, 80, 0},
	{0, 160, 96, 0}, {0, 144, 112, 0},
	{0, 128, 128, 0}, {0, 112, 144, 0},
	{0, 96, 160, 0}, {0, 80, 176, 0},
	{0, 64, 192, 0}, {0, 48, 208, 0},
	{0, 32, 224, 0}, {0, 16, 240, 0},
};

//Filter Interpolation
//512x512 -- 2048x2048
int16_t vppu_up_8tap[16][8] = {
	{0, 0, 0, 255, 1, 0, 0, 0}, {-1, 3, -12, 255, 14, -4, 1, 0},
	{-1, 7, -23, 249, 31, -9, 2, 0}, {-2, 9, -31, 241, 51, -15, 4, -1},
	{-2, 11, -36, 228, 71, -20, 5, -1}, {-2, 12, -40, 214, 92, -26, 7, -1 },
	{-3, 12, -41, 198, 114, -31, 9, -2}, {-2, 12, -41, 178, 136, -35, 10, -2},
	{-2, 11, -39, 158, 158, -39, 11, -2}, {-2, 10, -35, 136, 178, -41, 12, -2},
	{-2, 9, -31, 115, 197, -41, 12, -3}, {-1, 7, -26, 92, 214, -40, 12, -2},
	{-1, 5, -20, 70, 229, -36, 11, -2}, {-1, 4, -15, 51, 241, -31, 9, -2},
	{0, 2, -9, 31, 249, -23, 7, -1}, {0, 1, -4, 15, 254, -12, 3, -1},
};

int16_t vppu_up_4tap[16][4] = {
	{0, 255, 1, 0}, {-7, 254, 9, 0},
	{-12, 247, 22, -1}, {-15, 236, 37, -2},
	{-16, 221, 54, -3}, {-16, 203, 74, -5},
	{-15, 183, 95, -7}, {-13, 161, 117, -9},
	{-11, 139, 139, -11}, {-9, 117, 161, -13},
	{-7, 95, 183, -15}, {-5, 74, 203, -16},
	{-3, 54, 221, -16}, {-2, 37, 236, -15},
	{-1, 22, 247, -12}, {0, 9, 254, -7},
};

//2048x2048 -- 512x512
int16_t vppu_down_8tap[16][8] = {
	{4, 26, 59, 77, 60, 26, 4, 0}, {4, 24, 57, 77, 61, 28, 5, 0},
	{3, 22, 56, 76, 63, 30, 6, 0}, {3, 20, 53, 77, 65, 31, 7, 0},
	{2, 18, 52, 75, 66, 35, 8, 0}, {2, 17, 49, 74, 68, 37, 9, 0},
	{1, 15, 47, 75, 69, 39, 10, 0}, {1, 14, 45, 73, 71, 41, 11, 0},
	{1, 12, 43, 72, 72, 43, 12, 1}, {0, 11, 41, 71, 73, 45, 14, 1},
	{0, 10, 39, 70, 74, 47, 15, 1}, {0, 9, 37, 68, 74, 49, 17, 2},
	{0, 8, 35, 66, 75, 52, 18, 2}, {0, 7, 31, 66, 76, 53, 20, 3},
	{0, 6, 30, 63, 76, 56, 22, 3}, {0, 5, 28, 62, 76, 57, 24, 4},
};

int16_t vppu_down_4tap[16][4] = {
	{61, 127, 62, 6}, {55, 127, 68, 6},
	{49, 126, 74, 7}, {44, 124, 80, 8},
	{38, 122, 86, 10}, {34, 119, 91, 12},
	{29, 116, 97, 14}, {25, 112, 102, 17},
	{21, 107, 107, 21}, {17, 102, 112, 25},
	{14, 97, 116, 29}, {12, 92, 118, 34},
	{10, 86, 122, 38}, {8, 80, 124, 44},
	{7, 74, 126, 49}, {6, 68, 127, 55},
};

//filterlevel
int16_t vppu_filterlevel1_4tap[16][4] = {
	{32, 192, 32, 0}, {32, 192, 32, 0},
	{32, 192, 32, 0}, {32, 192, 32, 0},
	{32, 192, 32, 0}, {32, 192, 32, 0},
	{32, 192, 32, 0}, {32, 192, 32, 0},
	{32, 192, 32, 0}, {32, 192, 32, 0},
	{32, 192, 32, 0}, {32, 192, 32, 0},
	{32, 192, 32, 0}, {32, 192, 32, 0},
	{32, 192, 32, 0}, {32, 192, 32, 0},
};

int16_t vppu_filterlevel2_4tap[16][4] = {
	{64, 128, 64, 0}, {64, 128, 64, 0},
	{64, 128, 64, 0}, {64, 128, 64, 0},
	{64, 128, 64, 0}, {64, 128, 64, 0},
	{64, 128, 64, 0}, {64, 128, 64, 0},
	{64, 128, 64, 0}, {64, 128, 64, 0},
	{64, 128, 64, 0}, {64, 128, 64, 0},
	{64, 128, 64, 0}, {64, 128, 64, 0},
	{64, 128, 64, 0}, {64, 128, 64, 0},
};

int16_t vppu_filterlevel3_4tap[16][4] = {
	{80, 96, 80, 0}, {80, 96, 80, 0},
	{80, 96, 80, 0}, {80, 96, 80, 0},
	{80, 96, 80, 0}, {80, 96, 80, 0},
	{80, 96, 80, 0}, {80, 96, 80, 0},
	{80, 96, 80, 0}, {80, 96, 80, 0},
	{80, 96, 80, 0}, {80, 96, 80, 0},
	{80, 96, 80, 0}, {80, 96, 80, 0},
	{80, 96, 80, 0}, {80, 96, 80, 0},
};

static uint32_t vppu_cfg_read(uint16_t offset)
{
	uint32_t addr = 0;
	vppu_context_t *cxt = vppu_get_context();

	if (cxt == NULL) {
		d_printk(DBG_INF_ERR, "vppu_cfg_read fail: cxt %p !\n", cxt);
		return 0;
	}
	addr = cxt->vppu_cfg_base + offset;

	return readreg(addr);
}

static void vppu_cfg_write(uint16_t offset, uint32_t val)
{
	uint32_t addr = 0;
	uint32_t before = 0;
	vppu_context_t *cxt = vppu_get_context();

	if (cxt == NULL) {
		d_printk(DBG_INF_ERR, "vppu_cfg_write fail: cxt %p !\n", cxt);
		return;
	}

	addr = cxt->vppu_cfg_base + offset;
	before = readreg(addr);
	writereg(addr, val);
	#if VPPU_REG_CHECK
	{
		uint32_t after = 0;
		d_printk(DBG_INF_INFO, "VPPU addr[0x%X] = 0x%08X\n", addr, val);
		after = readreg(addr);
		if (after != val) {
			d_printk(DBG_INF_INFO, "addr[0x%X] = 0x%X !\n", addr, val);
			d_printk(DBG_INF_INFO, "before = 0x%X, after = 0x%X !\n", before, after);
		}
	}
	#endif
}

#if VPPU_REG_CHECK
static void vppu_reg_write(uint32_t addr, uint32_t val)
{
	uint32_t before = 0;
	uint32_t after = 0;

	before = readreg(addr);
	writereg(addr, val);
	d_printk(DBG_INF_INFO, "VPPU addr[0x%X] = 0x%08X\n", addr, val);
	after = readreg(addr);
	if (after != val) {
		d_printk(DBG_INF_INFO, "addr[0x%X] = 0x%X !\n", addr, val);
		d_printk(DBG_INF_INFO, "before = 0x%X, after = 0x%X !\n", before, after);
	}
}
#endif

static void vppu_write(uint8_t module_id, uint8_t chn_id,
	uint32_t cmdptr, uint16_t offset, uint32_t val)
{
	uint32_t addr = 0;
	uint32_t base = 0;
	vppu_context_t *cxt = vppu_get_context();

	if (cxt == NULL) {
		d_printk(DBG_INF_ERR, "vppu_write fail: cxt %p !\n", cxt);
		return;
	}
	base = cxt->vppu_cfg_base;

	if (module_id == VPPU_MOD_CHN_CFG) {
		if (chn_id == 0)
			addr = base + VPPU_CH0_CFG_OFFSET + offset;
		else
			addr = base + VPPU_CH1_CFG_OFFSET + offset;
	} else if (module_id == VPPU_MOD_CHN_CMD) {
		addr = cmdptr + offset;
	}
	#if VPPU_REG_CHECK
	vppu_reg_write(addr, val);
	#else
	writereg(addr, val);
	#endif
}

static void vppu_chn_start_write(uint8_t chn_id)
{
	uint16_t offset = 0;

	if (chn_id == 0)
		offset = VPPU_CH0_CFG_OFFSET + VPPU_CHN_START;
	else
		offset = VPPU_CH1_CFG_OFFSET + VPPU_CHN_START;
	vppu_cfg_write(offset, 1);
}

static void vppu_chn_cfg_write(uint8_t chn_id, uint8_t cmd_num)
{
	uint16_t offset = 0;

	if (chn_id == 0)
		offset = VPPU_CH0_CFG_OFFSET + VPPU_CHN_CMD_NUM;
	else
		offset = VPPU_CH1_CFG_OFFSET + VPPU_CHN_CMD_NUM;
	vppu_cfg_write(offset, (cmd_num - 1));
}

static void vppu_chn_cmd_ptr_write(uint8_t chn_id, uint32_t cmdptr)
{
	uint16_t offset = 0;

	if (chn_id == 0)
		offset = VPPU_CH0_CFG_OFFSET + VPPU_CHN_CMD_PTR;
	else
		offset = VPPU_CH1_CFG_OFFSET + VPPU_CHN_CMD_PTR;
	vppu_cfg_write(offset, cmdptr);
}

static void vppu_chn_bg_info_write(uint8_t chn_id, vppu_background_t *info)
{
	uint8_t module_id = VPPU_MOD_CHN_CFG;
	uint16_t offset = VPPU_CHN_BG_INFO;
	union _vppu_chn_bg_info_tag param;

	if (info == NULL) {
		d_printk(DBG_INF_ERR, "vppu_chn_bg_info fail: info %p !\n", info);
		return;
	}

	param.dwvalue = 0;
	if (info->valid) {
		param.mbits.backgroundr = info->bg_info.r;
		param.mbits.backgroundg = info->bg_info.g;
		param.mbits.backgroundb = info->bg_info.b;
		param.mbits.backgrounda = info->bg_alpha;
	} else {
		param.mbits.backgroundr = 0;
		param.mbits.backgroundg = 0;
		param.mbits.backgroundb = 0;
		param.mbits.backgrounda = 0;
	}
	vppu_write(module_id, chn_id, 0, offset, param.dwvalue);
}

static void vppu_ch0_csc_matrix_write(vppu_y2r_matrix_t *matrix)
{
	uint8_t module_id = VPPU_MOD_CHN_CFG;
	uint16_t offset = 0;
	union _vppu_ch0_csc_matrix_coeff_tag param_coff0;
	union _vppu_ch0_csc_matrix_coeff_tag param_coff1;
	union _vppu_ch0_csc_matrix_coeff_tag param_coff2;
	union _vppu_ch0_csc_matrix_offset_tag param_offset;

	if (matrix == NULL) {
		d_printk(DBG_INF_ERR, "vppu_ch0_csc_matrix fail: matrix %p !\n", matrix);
		return;
	}

	param_coff0.dwvalue = 0;
	param_coff1.dwvalue = 0;
	param_coff2.dwvalue = 0;
	param_offset.dwvalue = 0;
	param_coff0.mbits.gy = matrix->coef[0][0] & 0x3ff;
	param_coff0.mbits.bcb = matrix->coef[0][1] & 0x3ff;
	param_coff0.mbits.rcr = matrix->coef[0][2] & 0x3ff;
	offset = VPPU_CH0_CSC_MATRIX_COEFF0;
	vppu_write(module_id, 0, 0, offset, param_coff0.dwvalue);
	param_coff1.mbits.gy = matrix->coef[1][0] & 0x3ff;
	param_coff1.mbits.bcb = matrix->coef[1][1] & 0x3ff;
	param_coff1.mbits.rcr = matrix->coef[1][2] & 0x3ff;
	offset = VPPU_CH0_CSC_MATRIX_COEFF1;
	vppu_write(module_id, 0, 0, offset, param_coff1.dwvalue);
	param_coff2.mbits.gy = matrix->coef[2][0] & 0x3ff;
	param_coff2.mbits.bcb = matrix->coef[2][1] & 0x3ff;
	param_coff2.mbits.rcr = matrix->coef[2][2] & 0x3ff;
	offset = VPPU_CH0_CSC_MATRIX_COEFF2;
	vppu_write(module_id, 0, 0, offset, param_coff2.dwvalue);
	param_offset.mbits.gyofs = matrix->offset[0] & 0x3ff;
	param_offset.mbits.bcbofs = matrix->offset[1] & 0x3ff;
	param_offset.mbits.rcrofs = matrix->offset[2] & 0x3ff;
	offset = VPPU_CH0_CSC_MATRIX_OFFSET;
	vppu_write(module_id, 0, 0, offset, param_offset.dwvalue);
}

static void vppu_ch0_img0_rim_info_write(vppu_rim_info_t *info)
{
	uint8_t module_id = VPPU_MOD_CHN_CFG;
	uint16_t offset = 0;
	union _vppu_img0_rim_color_tag rim_color;
	union _vppu_img0_rim_width_tag rim_width;

	if (info == NULL) {
		d_printk(DBG_INF_ERR, "vppu_ch0_img0_rim_info fail: info %p !\n", info);
		return;
	}

	rim_color.dwvalue = 0;
	rim_width.dwvalue = 0;
	rim_color.mbits.rim_c_y = info->color[0].y;
	rim_color.mbits.rim_c_cb = info->color[0].u;
	rim_color.mbits.rim_c_cr = info->color[0].v;
	offset = VPPU_IMG0_RIM_COLOR0;
	vppu_write(module_id, 0, 0, offset, rim_color.dwvalue);
	rim_color.mbits.rim_c_y = info->color[1].y;
	rim_color.mbits.rim_c_cb = info->color[1].u;
	rim_color.mbits.rim_c_cr = info->color[1].v;
	offset = VPPU_IMG0_RIM_COLOR1;
	vppu_write(module_id, 0, 0, offset, rim_color.dwvalue);
	rim_width.mbits.rim_width = info->rim_width;
	offset = VPPU_IMG0_RIM_WIDTH;
	vppu_write(module_id, 0, 0, offset, rim_width.dwvalue);
}

static void vppu_ch0_clip_info_write(vppu_clip_info_t *info)
{
	uint8_t module_id = VPPU_MOD_CHN_CFG;
	uint16_t offset = VPPU_CH0_CLIP_INFO;
	union _vppu_ch0_clip_info_tag param;

	if (info == NULL) {
		d_printk(DBG_INF_ERR, "vppu_ch0_clip_info fail: info %p !\n", info);
		return;
	}

	param.dwvalue = 0;
	param.mbits.yrgbcliplow = info->yrgb_clip_low;
	param.mbits.yrgbcliphigh= info->yrgb_clip_high;
	param.mbits.cbcrcliplow = info->uv_clip_low;
	param.mbits.cbcrcliphigh= info->uv_clip_high;
	vppu_write(module_id, 0, 0, offset, param.dwvalue);
}

static void vppu_ch0_img0_cm_info_write(uint32_t cmdptr, vppu_cm_info_t *cm_info)
{
	uint8_t module_id = VPPU_MOD_CHN_CMD;
	uint16_t offset = 0;
	union _vppu_cmd_img0_cm_para0_tag param0;
	union _vppu_cmd_img0_cm_para1_tag param1;
	union _vppu_cmd_img0_cm_para2_tag param2;
	union _vppu_cmd_img0_cm_para3_tag param3;

	if ((cm_info == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_ch0_img0_cm_info fail: cm_info %p, cmdptr 0x%x !\n", cm_info, cmdptr);
		return;
	}

	param0.dwvalue = 0;
	param1.dwvalue = 0;
	param2.dwvalue = 0;
	param3.dwvalue = 0;
	param0.mbits.brightness = cm_info->brightness;
	param0.mbits.satvxcontrs = cm_info->satvxcontrs;
	offset = VPPU_CMD_IMG0_CM_PARA0;
	vppu_write(module_id, 0, cmdptr, offset, param0.dwvalue);
	param1.mbits.huesinvalue = cm_info->huesinvalue;
	param1.mbits.sighuesin = cm_info->sighuesin;
	param1.mbits.huecosvalue = cm_info->huecosvalue;
	param1.mbits.sighuecos = cm_info->sighuecos;
	offset = VPPU_CMD_IMG0_CM_PARA1;
	vppu_write(module_id, 0, cmdptr, offset, param1.dwvalue);
	param2.mbits.shth0 = cm_info->sharpthr[0];
	param2.mbits.shth1 = cm_info->sharpthr[1];
	param2.mbits.k0 = cm_info->sharpk[0];
	param2.mbits.k1 = cm_info->sharpk[1];
	offset = VPPU_CMD_IMG0_CM_PARA2;
	vppu_write(module_id, 0, cmdptr, offset, param2.dwvalue);
	param3.mbits.controffset = cm_info->contrastoffset;
	param3.mbits.contrslope = cm_info->contrastslope;
	offset = VPPU_CMD_IMG0_CM_PARA3;
	vppu_write(module_id, 0, cmdptr, offset, param3.dwvalue);
}

static void vppu_ch0_set_y2r_matrix(vppu_cmd_t *cmd)
{
	uint8_t mode = 0;
	uint8_t i = 0, j = 0;
	uint8_t idx = 0;
	int coef[12];
	vppu_y2r_matrix_t matrix;

	if (cmd == NULL) {
		d_printk(DBG_INF_ERR, "vppu_ch0_set_y2r_matrix fail: cmd %p !\n", cmd);
		return;
	}

	memset((void *)coef, 0x00, sizeof(coef));
	memset((void *)&matrix, 0x00, sizeof(matrix));
	if (cmd->y2r_matrix_sel.valid) {
		mode = cmd->y2r_matrix_sel.mode;
		if (mode == MATRIX_BT601) {
			memcpy((void *)&coef[0], (void *)&Y2R_Matrix601[4], sizeof(int32_t) * 4);/*g coef*/
			memcpy((void *)&coef[4], (void *)&Y2R_Matrix601[8], sizeof(int32_t) * 4);/*b coef*/
			memcpy((void *)&coef[8], (void *)&Y2R_Matrix601[0], sizeof(int32_t) * 4);/*r coef*/
		}
		if (mode == MATRIX_BT709) {
			memcpy((void *)&coef[0], (void *)&Y2R_Matrix709[4], sizeof(int32_t) * 4);
			memcpy((void *)&coef[4], (void *)&Y2R_Matrix709[8], sizeof(int32_t) * 4);
			memcpy((void *)&coef[8], (void *)&Y2R_Matrix709[0], sizeof(int32_t) * 4);
		}
		if (mode == MATRIX_BT2020) {
			memcpy((void *)&coef[0], (void *)&Y2R_Matrix2020[4], sizeof(int32_t) * 4);
			memcpy((void *)&coef[4], (void *)&Y2R_Matrix2020[8], sizeof(int32_t) * 4);
			memcpy((void *)&coef[8], (void *)&Y2R_Matrix2020[0], sizeof(int32_t) * 4);
		}
	} else {
		memcpy((void *)&coef[0], (void *)&Y2R_Matrix601[4], sizeof(int32_t) * 4);
		memcpy((void *)&coef[4], (void *)&Y2R_Matrix601[8], sizeof(int32_t) * 4);
		memcpy((void *)&coef[8], (void *)&Y2R_Matrix601[0], sizeof(int32_t) * 4);
	}
	for (i = 0; i < 3; i++) {
		for (j = 0; j < 3; j++) {
			matrix.coef[i][j] = (coef[idx++] + 8) >> 4;
		}
		matrix.offset[i] = (coef[idx++] + 2048) >> 12;
	}
	vppu_ch0_csc_matrix_write(&matrix);
}

static void vppu_ch0_img0_set_cm_info(vppu_cmd_t *cmd, uint32_t cmdptr)
{
	vppu_cm_info_t cm_info;

	if ((cmd == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_ch0_img0_set_cm_info fail: cmd %p, cmdptr 0x%x !\n", cmd, cmdptr);
		return;
	}

	memset((void *)&cm_info, 0x00, sizeof(cm_info));

	if (cmd->yuv_layer.img_info.img0_cm_info.valid) {
		memcpy((void *)&cm_info, (void *)&cmd->yuv_layer.img_info.img0_cm_info, sizeof(cm_info));
	} else {
		cm_info.brightness = 0;
		cm_info.satvxcontrs = 0x200;
		cm_info.huesinvalue = 0;
		cm_info.sighuesin = 0;
		cm_info.huecosvalue = 0x20;
		cm_info.sighuecos = 0;
		cm_info.sharpthr[0] = 0;
		cm_info.sharpthr[1] = 0;
		cm_info.sharpk[0] = 0;
		cm_info.sharpk[1] = 0;
		cm_info.contrastoffset = 0;
		cm_info.contrastslope = 0x10;
	}
	vppu_ch0_img0_cm_info_write(cmdptr, &cm_info);
}

static void vppu_cmd_ch0_workmode_write(vppu_cmd_t *cmd, uint32_t cmdptr)
{
	uint8_t module_id = VPPU_MOD_CHN_CMD;
	uint16_t offset = VPPU_CMD_WORK_MODE;
	union _vppu_cmd_work_mode_tag param;

	if ((cmd == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_ch0_workmode fail: cmd %p, cmdptr 0x%x !\n", cmd, cmdptr);
		return;
	}

	param.dwvalue = 0;
	param.mbits.layer1_eb = cmd->workmode.layer1_eb;
	param.mbits.layer2_eb = cmd->workmode.layer2_eb;
	param.mbits.layer2_is_img1 = cmd->workmode.layer2_is_img1;
	param.mbits.ch0_wout1_eb = cmd->workmode.ch0_wout1_eb;
	param.mbits.ch0_wout2_eb = cmd->workmode.ch0_wout2_eb;
	param.mbits.img0_deci_en = cmd->yuv_layer.img_info.img0_deci_en;
	param.mbits.img0_deci_mode = cmd->yuv_layer.img_info.img0_deci_mode;
	param.mbits.img0_galpha = cmd->yuv_layer.img_info.glb_alpha;
	param.mbits.img1_galpha = cmd->yuv1_layer.img_info.glb_alpha;
	vppu_write(module_id, 0, cmdptr, offset, param.dwvalue);
}

static void vppu_cmd_ch1_workmode_write(g2d_cmd_t *cmd, uint32_t cmdptr)
{
	uint8_t module_id = VPPU_MOD_CHN_CMD;
	uint16_t offset = VPPU_CMD_WORK_MODE;
	union _vppu_cmd_work_mode_tag param;

	if ((cmd == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_ch1_workmode fail: cmd %p, cmdptr 0x%x !\n", cmd, cmdptr);
		return;
	}

	param.dwvalue = 0;
	param.mbits.layer1_eb = cmd->workmode.layer1_eb;
	param.mbits.layer2_eb = cmd->workmode.layer2_eb;
	vppu_write(module_id, 1, cmdptr, offset, param.dwvalue);
}

static void vppu_cmd_img0_reg_write(vppu_cmd_t *cmd, uint32_t cmdptr)
{
	uint8_t module_id = VPPU_MOD_CHN_CMD;
	uint16_t offset = 0;
	uint8_t format = 0;
	union _vppu_cmd_img_src_ctrl_tag src_ctrl;
	union _vppu_start_tag src_start;
	union _vppu_size_tag src_size;
	union _vppu_pitch_tag src_pitch;
	union _vppu_addr_tag src_y_addr;
	union _vppu_addr_tag src_uv_addr;
	union _vppu_start_tag dst_start;
	union _vppu_size_tag dst_size;

	if ((cmd == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_img0_reg fail: cmd %p, cmdptr 0x%x !\n", cmd, cmdptr);
		return;
	}

	src_ctrl.dwvalue = 0;
	src_start.dwvalue = 0;
	src_size.dwvalue = 0;
	src_pitch.dwvalue = 0;
	src_y_addr.dwvalue = 0;
	src_uv_addr.dwvalue = 0;
	dst_start.dwvalue = 0;
	dst_size.dwvalue = 0;
	format = cmd->yuv_layer.img_info.format;
	if ((format == FORMAT_YUV420SP) || (format == FORMAT_YVU420SP))
		src_ctrl.mbits.img_format = VPPU_IMG_YUV420;
	if ((format == FORMAT_YUV422SP) || (format == FORMAT_YVU422SP))
		src_ctrl.mbits.img_format = VPPU_IMG_YUV422;
	src_ctrl.mbits.img0_fbc_en = cmd->yuv_layer.img_info.img0_fbc_en;
	if ((format == FORMAT_YUV420SP) || (format == FORMAT_YUV422SP))
		src_ctrl.mbits.img_uv_order = 0;
	if ((format == FORMAT_YVU420SP) || (format == FORMAT_YVU422SP))
		src_ctrl.mbits.img_uv_order = 1;
	/*src_ctrl.mbits.img_uv_order = cmd->yuv_layer.img_info.uv_order;*/
	src_ctrl.mbits.img0_rim_en = cmd->yuv_layer.img_info.img0_rim_info.rim_en;
	src_ctrl.mbits.img0_rim_color_sel = cmd->yuv_layer.img_info.img0_rim_info.rim_color_sel;
	src_ctrl.mbits.img0_scalar_en = cmd->yuv_layer.img_info.img0_scalar_en;
	if ((format == FORMAT_YUV420SP) || (format == FORMAT_YVU420SP))
		src_ctrl.mbits.img0_scalar_en = 1;
	offset = VPPU_CMD_IMG0_SRC_CTRL;
	vppu_write(module_id, 0, cmdptr, offset, src_ctrl.dwvalue);
	src_start.mbits.x = cmd->yuv_layer.img_info.src_roi.x;
	src_start.mbits.y = cmd->yuv_layer.img_info.src_roi.y;
	offset = VPPU_CMD_IMG0_SRC_START;
	vppu_write(module_id, 0, cmdptr, offset, src_start.dwvalue);
	src_size.mbits.width = cmd->yuv_layer.img_info.src_roi.w;
	src_size.mbits.height = cmd->yuv_layer.img_info.src_roi.h;
	offset = VPPU_CMD_IMG0_SRC_SIZE;
	vppu_write(module_id, 0, cmdptr, offset, src_size.dwvalue);
	src_pitch.mbits.pitch = cmd->yuv_layer.img_info.src_pitch;
	if (cmd->yuv_layer.img_info.img0_fbc_en == 1)
		src_pitch.mbits.orig_height = cmd->yuv_layer.img_info.img_size.h;
	offset = VPPU_CMD_IMG0_SRC_PITCH;
	vppu_write(module_id, 0, cmdptr, offset, src_pitch.dwvalue);
	src_y_addr.mbits.addr = cmd->yuv_layer.y_img_addr;
	offset = VPPU_CMD_IMG0_SRC_BASE_ADDR_Y;
	vppu_write(module_id, 0, cmdptr, offset, src_y_addr.dwvalue);
	src_uv_addr.mbits.addr = cmd->yuv_layer.uv_img_addr;
	offset = VPPU_CMD_IMG0_SRC_BASE_ADDR_UV;
	vppu_write(module_id, 0, cmdptr, offset, src_uv_addr.dwvalue);
	src_y_addr.mbits.addr = cmd->yuv_layer.y_ot_img_addr;
	offset = VPPU_CMD_IMG0_OT_BASE_ADDR_Y;
	vppu_write(module_id, 0, cmdptr, offset, src_y_addr.dwvalue);
	src_uv_addr.mbits.addr = cmd->yuv_layer.uv_ot_img_addr;
	offset = VPPU_CMD_IMG0_OT_BASE_ADDR_UV;
	vppu_write(module_id, 0, cmdptr, offset, src_uv_addr.dwvalue);
	dst_start.mbits.x = cmd->yuv_layer.img_info.dst_roi.x;
	dst_start.mbits.y = cmd->yuv_layer.img_info.dst_roi.y;
	offset = VPPU_CMD_IMG0_DES_START;
	vppu_write(module_id, 0, cmdptr, offset, dst_start.dwvalue);
	dst_size.mbits.width = cmd->yuv_layer.img_info.dst_roi.w;
	dst_size.mbits.height = cmd->yuv_layer.img_info.dst_roi.h;
	offset = VPPU_CMD_IMG0_DES_SIZE;
	vppu_write(module_id, 0, cmdptr, offset, dst_size.dwvalue);
	vppu_ch0_img0_set_cm_info(cmd, cmdptr);
}

static void vppu_cmd_img1_reg_write(vppu_cmd_t *cmd, uint32_t cmdptr)
{
	uint8_t module_id = VPPU_MOD_CHN_CMD;
	uint16_t offset = 0;
	uint8_t format = 0;
	union _vppu_cmd_img_src_ctrl_tag src_ctrl;
	union _vppu_start_tag src_start;
	union _vppu_size_tag src_size;
	union _vppu_pitch_tag src_pitch;
	union _vppu_addr_tag src_y_addr;
	union _vppu_addr_tag src_uv_addr;
	union _vppu_start_tag dst_start;

	if ((cmd == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_img1_reg fail: cmd %p, cmdptr 0x%x !\n", cmd, cmdptr);
		return;
	}

	src_ctrl.dwvalue = 0;
	src_start.dwvalue = 0;
	src_size.dwvalue = 0;
	src_pitch.dwvalue = 0;
	src_y_addr.dwvalue = 0;
	src_uv_addr.dwvalue = 0;
	dst_start.dwvalue = 0;
	format = cmd->yuv1_layer.img_info.format;
	if ((format == FORMAT_YUV420SP) || (format == FORMAT_YVU420SP))
		src_ctrl.mbits.img_format = VPPU_IMG_YUV420;
	if ((format == FORMAT_YUV422SP) || (format == FORMAT_YVU422SP))
		src_ctrl.mbits.img_format = VPPU_IMG_YUV422;
	if ((format == FORMAT_YUV420SP) || (format == FORMAT_YUV422SP))
		src_ctrl.mbits.img_uv_order = 0;
	if ((format == FORMAT_YVU420SP) || (format == FORMAT_YVU422SP))
		src_ctrl.mbits.img_uv_order = 1;
	/*src_ctrl.mbits.img_uv_order = cmd->yuv1_layer.img_info.uv_order;*/
	offset = VPPU_CMD_IMG1_SRC_CTRL;
	vppu_write(module_id, 0, cmdptr, offset, src_ctrl.dwvalue);
	src_start.mbits.x = cmd->yuv1_layer.img_info.src_roi.x;
	src_start.mbits.y = cmd->yuv1_layer.img_info.src_roi.y;
	offset = VPPU_CMD_IMG1_SRC_START;
	vppu_write(module_id, 0, cmdptr, offset, src_start.dwvalue);
	src_size.mbits.width = cmd->yuv1_layer.img_info.src_roi.w;
	src_size.mbits.height = cmd->yuv1_layer.img_info.src_roi.h;
	offset = VPPU_CMD_IMG1_SRC_SIZE;
	vppu_write(module_id, 0, cmdptr, offset, src_size.dwvalue);
	src_pitch.mbits.pitch = cmd->yuv1_layer.img_info.src_pitch;
	offset = VPPU_CMD_IMG1_SRC_PITCH;
	vppu_write(module_id, 0, cmdptr, offset, src_pitch.dwvalue);
	src_y_addr.mbits.addr = cmd->yuv1_layer.y_img_addr;
	offset = VPPU_CMD_IMG1_SRC_BASE_ADDR_Y;
	vppu_write(module_id, 0, cmdptr, offset, src_y_addr.dwvalue);
	src_uv_addr.mbits.addr = cmd->yuv1_layer.uv_img_addr;
	offset = VPPU_CMD_IMG1_SRC_BASE_ADDR_UV;
	vppu_write(module_id, 0, cmdptr, offset, src_uv_addr.dwvalue);
	dst_start.mbits.x = cmd->yuv1_layer.img_info.dst_roi.x;
	dst_start.mbits.y = cmd->yuv1_layer.img_info.dst_roi.y;
	offset = VPPU_CMD_IMG1_DES_START;
	vppu_write(module_id, 0, cmdptr, offset, dst_start.dwvalue);
}

static void vppu_cmd_osd_g0_reg_write(vppu_cmd_t *cmd, uint32_t cmdptr)
{
	uint8_t module_id = VPPU_MOD_CHN_CMD;
	uint16_t offset = 0;
	uint8_t format = 0;
	union _vppu_cmd_osd_src_ctrl_tag osd_ctrl;
	union _vppu_cmd_osd_alpha_para_tag osd_alpha_para;
	union _vppu_start_tag src_start;
	union _vppu_size_tag src_size;
	union _vppu_pitch_tag src_pitch;
	union _vppu_addr_tag argb_addr;
	union _vppu_start_tag des_start;

	if ((cmd == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_osd_g0_reg fail: cmd %p, cmdptr 0x%x !\n", cmd, cmdptr);
		return;
	}

	osd_ctrl.dwvalue = 0;
	osd_alpha_para.dwvalue = 0;
	src_start.dwvalue = 0;
	src_size.dwvalue = 0;
	src_pitch.dwvalue = 0;
	argb_addr.dwvalue = 0;
	des_start.dwvalue = 0;
	format = cmd->argb_layer_osd0.img_info.format;
	if ((format == FORMAT_ARGB8888) || (format == FORMAT_RGBA8888) ||
		(format == FORMAT_ABGR8888) || (format == FORMAT_BGRA8888))
		osd_ctrl.mbits.osd_format = VPPU_OSD_ARGB8888;
	if ((format == FORMAT_ARGB4444) || (format == FORMAT_GBAR4444))
		osd_ctrl.mbits.osd_format = VPPU_OSD_ARGB4444;
	if ((format == FORMAT_ARGB1555) || (format == FORMAT_GBAR1555))
		osd_ctrl.mbits.osd_format = VPPU_OSD_ARGB1555;
	osd_ctrl.mbits.osd_fbc_en = cmd->argb_layer_osd0.img_info.osd_fbc_en;
	osd_ctrl.mbits.osd_rgb_extend = cmd->argb_layer_osd0.img_info.extend_mode;
	if (cmd->argb_layer_osd0.img_info.osd_fbc_en == 0) {
		if ((format == FORMAT_ABGR8888) || (format == FORMAT_GBAR4444) || (format == FORMAT_GBAR1555)) {
			osd_ctrl.mbits.osd_alpha_order = 0;
			osd_ctrl.mbits.osd_byte_order = 0;
		}
		if ((format == FORMAT_RGBA8888) || (format == FORMAT_ARGB4444) || (format == FORMAT_ARGB1555)) {
			osd_ctrl.mbits.osd_alpha_order = 0;
			osd_ctrl.mbits.osd_byte_order = 1;
		}
		if (format == FORMAT_BGRA8888) {
			osd_ctrl.mbits.osd_alpha_order = 1;
			osd_ctrl.mbits.osd_byte_order = 0;
		}
		if (format == FORMAT_ARGB8888) {
			osd_ctrl.mbits.osd_alpha_order = 1;
			osd_ctrl.mbits.osd_byte_order = 1;
		}
	}
	/*osd_ctrl.mbits.osd_alpha_order = cmd->argb_layer_osd0.img_info.alpha_order;*/
	/*osd_ctrl.mbits.osd_byte_order = cmd->argb_layer_osd0.img_info.byte_order;*/
	offset = VPPU_CMD_OSD_G0_CTRL;
	vppu_write(module_id, 0, cmdptr, offset, osd_ctrl.dwvalue);
	osd_alpha_para.mbits.osd_palpha_en = cmd->argb_layer_osd0.img_info.pixel_alpha_en;
	osd_alpha_para.mbits.osd_pre_multi_en = cmd->argb_layer_osd0.img_info.premultiplied;
	osd_alpha_para.mbits.osd_palpha_range = cmd->argb_layer_osd0.img_info.pixel_alpha_range;
	osd_alpha_para.mbits.osd_galpha = cmd->argb_layer_osd0.img_info.glb_alpha;
	osd_alpha_para.mbits.osd_alpha_v0 = cmd->argb_layer_osd0.img_info.alpha0;
	osd_alpha_para.mbits.osd_alpha_v1 = cmd->argb_layer_osd0.img_info.alpha1;
	offset = VPPU_CMD_OSD_G0_ALPHA_PARA;
	vppu_write(module_id, 0, cmdptr, offset, osd_alpha_para.dwvalue);
	src_start.mbits.x = cmd->argb_layer_osd0.img_info.src_roi.x;
	src_start.mbits.y = cmd->argb_layer_osd0.img_info.src_roi.y;
	offset = VPPU_CMD_OSD_G0_SRC_START;
	vppu_write(module_id, 0, cmdptr, offset, src_start.dwvalue);
	src_size.mbits.width = cmd->argb_layer_osd0.img_info.src_roi.w;
	src_size.mbits.height = cmd->argb_layer_osd0.img_info.src_roi.h;
	offset = VPPU_CMD_OSD_G0_SRC_SIZE;
	vppu_write(module_id, 0, cmdptr, offset, src_size.dwvalue);
	src_pitch.mbits.pitch = cmd->argb_layer_osd0.img_info.src_pitch;
	if (cmd->argb_layer_osd0.img_info.osd_fbc_en == 1)
		src_pitch.mbits.orig_height = cmd->argb_layer_osd0.img_info.img_size.h;
	offset = VPPU_CMD_OSD_G0_SRC_PITCH;
	vppu_write(module_id, 0, cmdptr, offset, src_pitch.dwvalue);
	argb_addr.mbits.addr = cmd->argb_layer_osd0.argb_img_addr;
	offset = VPPU_CMD_OSD_G0_SRC_BASE_ADDR;
	vppu_write(module_id, 0, cmdptr, offset, argb_addr.dwvalue);
	des_start.mbits.x = cmd->argb_layer_osd0.img_info.dst_roi.x;
	des_start.mbits.y = cmd->argb_layer_osd0.img_info.dst_roi.y;
	offset = VPPU_CMD_OSD_G0_DES_START;
	vppu_write(module_id, 0, cmdptr, offset, des_start.dwvalue);
}

static void vppu_cmd_osd_g1_reg_write(g2d_cmd_t *cmd, uint32_t cmdptr)
{
	uint8_t module_id = VPPU_MOD_CHN_CMD;
	uint16_t offset = 0;
	uint8_t format = 0;
	union _vppu_cmd_osd_src_ctrl_tag osd_ctrl;
	union _vppu_cmd_osd_alpha_para_tag osd_alpha_para;
	union _vppu_start_tag src_start;
	union _vppu_size_tag src_size;
	union _vppu_pitch_tag src_pitch;
	union _vppu_addr_tag argb_addr;
	union _vppu_start_tag des_start;
	union _vppu_size_tag dst_size;

	if ((cmd == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_osd_g1_reg fail: cmd %p, cmdptr 0x%x !\n", cmd, cmdptr);
		return;
	}

	osd_ctrl.dwvalue = 0;
	osd_alpha_para.dwvalue = 0;
	src_start.dwvalue = 0;
	src_size.dwvalue = 0;
	src_pitch.dwvalue = 0;
	argb_addr.dwvalue = 0;
	des_start.dwvalue = 0;
	dst_size.dwvalue = 0;
	format = cmd->argb_layer_osd1.img_info.format;
	if ((format == FORMAT_ARGB8888) || (format == FORMAT_RGBA8888) ||
		(format == FORMAT_ABGR8888) || (format == FORMAT_BGRA8888))
		osd_ctrl.mbits.osd_format = VPPU_OSD_ARGB8888;
	if ((format == FORMAT_ARGB4444) || (format == FORMAT_GBAR4444))
		osd_ctrl.mbits.osd_format = VPPU_OSD_ARGB4444;
	if ((format == FORMAT_ARGB1555) || (format == FORMAT_GBAR1555))
		osd_ctrl.mbits.osd_format = VPPU_OSD_ARGB1555;
	osd_ctrl.mbits.osd_fbc_en = cmd->argb_layer_osd1.img_info.osd_fbc_en;
	osd_ctrl.mbits.osd_rgb_extend = cmd->argb_layer_osd1.img_info.extend_mode;
	if (cmd->argb_layer_osd1.img_info.osd_fbc_en == 0) {
		if ((format == FORMAT_ABGR8888) || (format == FORMAT_GBAR4444) || (format == FORMAT_GBAR1555)) {
			osd_ctrl.mbits.osd_alpha_order = 0;
			osd_ctrl.mbits.osd_byte_order = 0;
		}
		if ((format == FORMAT_RGBA8888) || (format == FORMAT_ARGB4444) || (format == FORMAT_ARGB1555)) {
			osd_ctrl.mbits.osd_alpha_order = 0;
			osd_ctrl.mbits.osd_byte_order = 1;
		}
		if (format == FORMAT_BGRA8888) {
			osd_ctrl.mbits.osd_alpha_order = 1;
			osd_ctrl.mbits.osd_byte_order = 0;
		}
		if (format == FORMAT_ARGB8888) {
			osd_ctrl.mbits.osd_alpha_order = 1;
			osd_ctrl.mbits.osd_byte_order = 1;
		}
	}
	/*osd_ctrl.mbits.osd_alpha_order = cmd->argb_layer_osd1.img_info.alpha_order;*/
	/*osd_ctrl.mbits.osd_byte_order = cmd->argb_layer_osd1.img_info.byte_order;*/
	offset = VPPU_CMD_OSD_G1_CTRL;
	vppu_write(module_id, 1, cmdptr, offset, osd_ctrl.dwvalue);
	osd_alpha_para.mbits.osd_palpha_en = cmd->argb_layer_osd1.img_info.pixel_alpha_en;
	osd_alpha_para.mbits.osd_pre_multi_en = cmd->argb_layer_osd1.img_info.premultiplied;
	osd_alpha_para.mbits.osd_palpha_range = cmd->argb_layer_osd1.img_info.pixel_alpha_range;
	osd_alpha_para.mbits.osd_galpha = cmd->argb_layer_osd1.img_info.glb_alpha;
	osd_alpha_para.mbits.osd_alpha_v0 = cmd->argb_layer_osd1.img_info.alpha0;
	osd_alpha_para.mbits.osd_alpha_v1 = cmd->argb_layer_osd1.img_info.alpha1;
	offset = VPPU_CMD_OSD_G1_ALPHA_PARA;
	vppu_write(module_id, 1, cmdptr, offset, osd_alpha_para.dwvalue);
	src_start.mbits.x = cmd->argb_layer_osd1.img_info.src_roi.x;
	src_start.mbits.y = cmd->argb_layer_osd1.img_info.src_roi.y;
	offset = VPPU_CMD_OSD_G1_SRC_START;
	vppu_write(module_id, 1, cmdptr, offset, src_start.dwvalue);
	src_size.mbits.width = cmd->argb_layer_osd1.img_info.src_roi.w;
	src_size.mbits.height = cmd->argb_layer_osd1.img_info.src_roi.h;
	offset = VPPU_CMD_OSD_G1_SRC_SIZE;
	vppu_write(module_id, 1, cmdptr, offset, src_size.dwvalue);
	src_pitch.mbits.pitch = cmd->argb_layer_osd1.img_info.src_pitch;
	if (cmd->argb_layer_osd1.img_info.osd_fbc_en == 1)
		src_pitch.mbits.orig_height = cmd->argb_layer_osd1.img_info.img_size.h;
	offset = VPPU_CMD_OSD_G1_SRC_PITCH;
	vppu_write(module_id, 1, cmdptr, offset, src_pitch.dwvalue);
	argb_addr.mbits.addr = cmd->argb_layer_osd1.argb_img_addr;
	offset = VPPU_CMD_OSD_G1_SRC_BASE_ADDR;
	vppu_write(module_id, 1, cmdptr, offset, argb_addr.dwvalue);
	des_start.mbits.x = cmd->argb_layer_osd1.img_info.dst_roi.x;
	des_start.mbits.y = cmd->argb_layer_osd1.img_info.dst_roi.y;
	offset = VPPU_CMD_OSD_G1_DES_START;
	vppu_write(module_id, 1, cmdptr, offset, des_start.dwvalue);
	dst_size.mbits.width = cmd->argb_layer_osd1.img_info.dst_roi.w;
	dst_size.mbits.height = cmd->argb_layer_osd1.img_info.dst_roi.h;
	offset = VPPU_CMD_OSD_G1_DES_SIZE;
	vppu_write(module_id, 1, cmdptr, offset, dst_size.dwvalue);
}

static void vppu_cmd_osd_g2_reg_write(g2d_cmd_t *cmd, uint32_t cmdptr)
{
	uint8_t module_id = VPPU_MOD_CHN_CMD;
	uint16_t offset = 0;
	uint8_t format = 0;
	union _vppu_cmd_osd_src_ctrl_tag osd_ctrl;
	union _vppu_cmd_osd_alpha_para_tag osd_alpha_para;
	union _vppu_start_tag src_start;
	union _vppu_size_tag src_size;
	union _vppu_pitch_tag src_pitch;
	union _vppu_addr_tag argb_addr;
	union _vppu_start_tag des_start;

	if ((cmd == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_osd_g2_reg fail: cmd %p, cmdptr 0x%x !\n", cmd, cmdptr);
		return;
	}

	osd_ctrl.dwvalue = 0;
	osd_alpha_para.dwvalue = 0;
	src_start.dwvalue = 0;
	src_size.dwvalue = 0;
	src_pitch.dwvalue = 0;
	argb_addr.dwvalue = 0;
	des_start.dwvalue = 0;
	format = cmd->argb_layer_osd2.img_info.format;
	if ((format == FORMAT_ARGB8888) || (format == FORMAT_RGBA8888) ||
		(format == FORMAT_ABGR8888) || (format == FORMAT_BGRA8888))
		osd_ctrl.mbits.osd_format = VPPU_OSD_ARGB8888;
	if ((format == FORMAT_ARGB4444) || (format == FORMAT_GBAR4444))
		osd_ctrl.mbits.osd_format = VPPU_OSD_ARGB4444;
	if ((format == FORMAT_ARGB1555) || (format == FORMAT_GBAR1555))
		osd_ctrl.mbits.osd_format = VPPU_OSD_ARGB1555;
	osd_ctrl.mbits.osd_fbc_en = cmd->argb_layer_osd2.img_info.osd_fbc_en;
	osd_ctrl.mbits.osd_rgb_extend = cmd->argb_layer_osd2.img_info.extend_mode;
	if (cmd->argb_layer_osd2.img_info.osd_fbc_en == 0) {
		if ((format == FORMAT_ABGR8888) || (format == FORMAT_GBAR4444) || (format == FORMAT_GBAR1555)) {
			osd_ctrl.mbits.osd_alpha_order = 0;
			osd_ctrl.mbits.osd_byte_order = 0;
		}
		if ((format == FORMAT_RGBA8888) || (format == FORMAT_ARGB4444) || (format == FORMAT_ARGB1555)) {
			osd_ctrl.mbits.osd_alpha_order = 0;
			osd_ctrl.mbits.osd_byte_order = 1;
		}
		if (format == FORMAT_BGRA8888) {
			osd_ctrl.mbits.osd_alpha_order = 1;
			osd_ctrl.mbits.osd_byte_order = 0;
		}
		if (format == FORMAT_ARGB8888) {
			osd_ctrl.mbits.osd_alpha_order = 1;
			osd_ctrl.mbits.osd_byte_order = 1;
		}
	}
	/*osd_ctrl.mbits.osd_alpha_order = cmd->argb_layer_osd2.img_info.alpha_order;*/
	/*osd_ctrl.mbits.osd_byte_order = cmd->argb_layer_osd2.img_info.byte_order;*/
	offset = VPPU_CMD_OSD_G2_CTRL;
	vppu_write(module_id, 1, cmdptr, offset, osd_ctrl.dwvalue);
	osd_alpha_para.mbits.osd_palpha_en = cmd->argb_layer_osd2.img_info.pixel_alpha_en;
	osd_alpha_para.mbits.osd_pre_multi_en = cmd->argb_layer_osd2.img_info.premultiplied;
	osd_alpha_para.mbits.osd_palpha_range = cmd->argb_layer_osd2.img_info.pixel_alpha_range;
	osd_alpha_para.mbits.osd_galpha = cmd->argb_layer_osd2.img_info.glb_alpha;
	osd_alpha_para.mbits.osd_alpha_v0 = cmd->argb_layer_osd2.img_info.alpha0;
	osd_alpha_para.mbits.osd_alpha_v1 = cmd->argb_layer_osd2.img_info.alpha1;
	offset = VPPU_CMD_OSD_G2_ALPHA_PARA;
	vppu_write(module_id, 1, cmdptr, offset, osd_alpha_para.dwvalue);
	src_start.mbits.x = cmd->argb_layer_osd2.img_info.src_roi.x;
	src_start.mbits.y = cmd->argb_layer_osd2.img_info.src_roi.y;
	offset = VPPU_CMD_OSD_G2_SRC_START;
	vppu_write(module_id, 1, cmdptr, offset, src_start.dwvalue);
	src_size.mbits.width = cmd->argb_layer_osd2.img_info.src_roi.w;
	src_size.mbits.height = cmd->argb_layer_osd2.img_info.src_roi.h;
	offset = VPPU_CMD_OSD_G2_SRC_SIZE;
	vppu_write(module_id, 1, cmdptr, offset, src_size.dwvalue);
	src_pitch.mbits.pitch = cmd->argb_layer_osd2.img_info.src_pitch;
	if (cmd->argb_layer_osd2.img_info.osd_fbc_en == 1)
		src_pitch.mbits.orig_height = cmd->argb_layer_osd2.img_info.img_size.h;
	offset = VPPU_CMD_OSD_G2_SRC_PITCH;
	vppu_write(module_id, 1, cmdptr, offset, src_pitch.dwvalue);
	argb_addr.mbits.addr = cmd->argb_layer_osd2.argb_img_addr;
	offset = VPPU_CMD_OSD_G2_SRC_BASE_ADDR;
	vppu_write(module_id, 1, cmdptr, offset, argb_addr.dwvalue);
	des_start.mbits.x = cmd->argb_layer_osd2.img_info.dst_roi.x;
	des_start.mbits.y = cmd->argb_layer_osd2.img_info.dst_roi.y;
	offset = VPPU_CMD_OSD_G2_DES_START;
	vppu_write(module_id, 1, cmdptr, offset, des_start.dwvalue);
}

static void vppu_cmd_ch0_wout0_reg_write(vppu_cmd_t *cmd, uint32_t cmdptr)
{
	uint8_t module_id = VPPU_MOD_CHN_CMD;
	uint16_t offset = 0;
	uint8_t format = 0;
	union _vppu_cmd_wout_ctrl_tag wout_ctrl;
	union _vppu_size_tag wout_size;
	union _vppu_start_tag wout_start;
	union _vppu_pitch_tag disp_pitch;
	union _vppu_addr_tag img_addr;
	union _vppu_addr_tag uv_addr;

	if ((cmd == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_ch0_wout0_reg fail: cmd %p, cmdptr 0x%x !\n", cmd, cmdptr);
		return;
	}

	wout_ctrl.dwvalue = 0;
	wout_size.dwvalue = 0;
	wout_start.dwvalue = 0;
	disp_pitch.dwvalue = 0;
	img_addr.dwvalue = 0;
	uv_addr.dwvalue = 0;
	format = cmd->ch0_wout0_info.format;
	if ((format == FORMAT_YUV420SP) || (format == FORMAT_YVU420SP))
		wout_ctrl.mbits.wout_format = VPPU_WOUT_YUV420;
	if ((format == FORMAT_YUV422SP) || (format == FORMAT_YVU422SP))
		wout_ctrl.mbits.wout_format = VPPU_WOUT_YUV422;
	if ((format == FORMAT_ARGB8888) || (format == FORMAT_RGBA8888) ||
		(format == FORMAT_ABGR8888) || (format == FORMAT_BGRA8888))
		wout_ctrl.mbits.wout_format = VPPU_WOUT_ARGB8888;
	if ((format == FORMAT_ARGB4444) || (format == FORMAT_GBAR4444))
		wout_ctrl.mbits.wout_format = VPPU_WOUT_ARGB4444;
	if ((format == FORMAT_ARGB1555) || (format == FORMAT_GBAR1555))
		wout_ctrl.mbits.wout_format = VPPU_WOUT_ARGB1555;
	wout_ctrl.mbits.wout_fbc_en = cmd->ch0_wout0_info.wout_fbc_en;
	if ((format == FORMAT_YUV420SP) || (format == FORMAT_YUV422SP)) {
		wout_ctrl.mbits.wout_endian = 0;
		wout_ctrl.mbits.alphauv_order = 0;
	}
	if ((format == FORMAT_YVU420SP) || (format == FORMAT_YVU422SP)) {
		wout_ctrl.mbits.wout_endian = 0;
		wout_ctrl.mbits.alphauv_order = 1;
	}
	if (cmd->ch0_wout0_info.wout_fbc_en == 0) {
		if ((format == FORMAT_ABGR8888) || (format == FORMAT_GBAR4444) || (format == FORMAT_GBAR1555)) {
			wout_ctrl.mbits.alphauv_order = 0;
			wout_ctrl.mbits.wout_endian = 0;
		}
		if (format == FORMAT_RGBA8888) {
			wout_ctrl.mbits.alphauv_order = 0;
			wout_ctrl.mbits.wout_endian = 1;
		}
		if (format == FORMAT_BGRA8888) {
			wout_ctrl.mbits.alphauv_order = 1;
			wout_ctrl.mbits.wout_endian = 0;
		}
		if (format == FORMAT_ARGB8888) {
			wout_ctrl.mbits.alphauv_order = 1;
			wout_ctrl.mbits.wout_endian = 1;
		}
		if ((format == FORMAT_ARGB4444) || (format == FORMAT_ARGB1555)) {
			wout_ctrl.mbits.alphauv_order = 0;
			wout_ctrl.mbits.wout_endian = 3;
		}
	}
	/*wout_ctrl.mbits.alphauv_order = cmd->ch0_wout0_info.alphauv_order;*/
	/*wout_ctrl.mbits.wout_endian = cmd->ch0_wout0_info.wout_endian;*/
	if (cmd->ch0_wout0_info.argb1555_thr_state) {
		wout_ctrl.mbits.argb1555_threshold = cmd->ch0_wout0_info.argb1555_threshold;
		wout_ctrl.mbits.argb1555_compare_mode = cmd->ch0_wout0_info.argb1555_compare_mode;
	} else {
		wout_ctrl.mbits.argb1555_threshold = 16;
		wout_ctrl.mbits.argb1555_compare_mode = 0;
	}
	if (cmd->ch0_wout0_info.r2y_matrix_sel.valid)
		wout_ctrl.mbits.rgb2yuv_matrix_sel = cmd->ch0_wout0_info.r2y_matrix_sel.mode;
	else
		wout_ctrl.mbits.rgb2yuv_matrix_sel = 0;
	wout_ctrl.mbits.rgb2yuv_clip_en = cmd->ch0_wout0_info.r2y_clip_info.clip_en;
	wout_ctrl.mbits.rgb2yuv_clip_mode = cmd->ch0_wout0_info.r2y_clip_info.clip_mode;
	if (cmd->ch0_wout0_info.mirror_mode.valid) {
		if (cmd->ch0_wout0_info.mirror_mode.mode == MIRROR_HOR) {
			wout_ctrl.mbits.wout_mirror_mode = 1;
			wout_ctrl.mbits.wout_flip_mode = 0;
		}
		if (cmd->ch0_wout0_info.mirror_mode.mode == MIRROR_VER) {
			wout_ctrl.mbits.wout_mirror_mode = 0;
			wout_ctrl.mbits.wout_flip_mode = 1;
		}
		if (cmd->ch0_wout0_info.mirror_mode.mode == MIRROR_BOTH) {
			wout_ctrl.mbits.wout_mirror_mode = 1;
			wout_ctrl.mbits.wout_flip_mode = 1;
		}
	} else {
		wout_ctrl.mbits.wout_mirror_mode = 0;
		wout_ctrl.mbits.wout_flip_mode = 0;
	}
	wout_ctrl.mbits.wout_img0_bypass = cmd->ch0_wout0_info.wout_img0_bypass;
	offset = VPPU_CMD_CH0_WOUT0_CTRL;
	vppu_write(module_id, 0, cmdptr, offset, wout_ctrl.dwvalue);
	wout_size.mbits.width = cmd->ch0_wout0_info.wout_roi.w;
	wout_size.mbits.height = cmd->ch0_wout0_info.wout_roi.h;
	offset = VPPU_CMD_CH0_WOUT0_BLK_SIZE;
	vppu_write(module_id, 0, cmdptr, offset, wout_size.dwvalue);
	wout_start.mbits.x = cmd->ch0_wout0_info.wout_roi.x;
	wout_start.mbits.y = cmd->ch0_wout0_info.wout_roi.y;
	offset = VPPU_CMD_CH0_WOUT0_BLK_START;
	vppu_write(module_id, 0, cmdptr, offset, wout_start.dwvalue);
	disp_pitch.mbits.pitch = cmd->ch0_wout0_info.display_pitch;
	offset = VPPU_CMD_CH0_WOUT0_DISP_PITCH;
	vppu_write(module_id, 0, cmdptr, offset, disp_pitch.dwvalue);
	img_addr.mbits.addr = cmd->ch0_wout0_info.wout_img_addr;
	offset = VPPU_CMD_CH0_WOUT0_BASE_ADDR_Y;
	vppu_write(module_id, 0, cmdptr, offset, img_addr.dwvalue);
	uv_addr.mbits.addr = cmd->ch0_wout0_info.wout_uv_img_addr;
	offset = VPPU_CMD_CH0_WOUT0_BASE_ADDR_UV;
	vppu_write(module_id, 0, cmdptr, offset, uv_addr.dwvalue);
}

static void vppu_cmd_ch0_wout1_reg_write(vppu_cmd_t *cmd, uint32_t cmdptr)
{
	uint8_t module_id = VPPU_MOD_CHN_CMD;
	uint16_t offset = 0;
	uint8_t format = 0;
	union _vppu_cmd_wout_ctrl_tag wout_ctrl;
	union _vppu_size_tag wout_size;
	union _vppu_start_tag wout_start;
	union _vppu_pitch_tag disp_pitch;
	union _vppu_addr_tag y_addr;
	union _vppu_addr_tag uv_addr;

	if ((cmd == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_ch0_wout1_reg fail: cmd %p, cmdptr 0x%x !\n", cmd, cmdptr);
		return;
	}

	wout_ctrl.dwvalue = 0;
	wout_size.dwvalue = 0;
	wout_start.dwvalue = 0;
	disp_pitch.dwvalue = 0;
	y_addr.dwvalue = 0;
	uv_addr.dwvalue = 0;
	format = cmd->ch0_wout1_info.format;
	if ((format == FORMAT_YUV420SP) || (format == FORMAT_YVU420SP))
		wout_ctrl.mbits.wout_format = VPPU_WOUT_YUV420;
	if ((format == FORMAT_YUV422SP) || (format == FORMAT_YVU422SP))
		wout_ctrl.mbits.wout_format = VPPU_WOUT_YUV422;
	if ((format == FORMAT_YUV420SP) || (format == FORMAT_YUV422SP)) {
		wout_ctrl.mbits.wout_endian = 0;
		wout_ctrl.mbits.alphauv_order = 0;
	}
	if ((format == FORMAT_YVU420SP) || (format == FORMAT_YVU422SP)) {
		wout_ctrl.mbits.wout_endian = 0;
		wout_ctrl.mbits.alphauv_order = 1;
	}
	/*wout_ctrl.mbits.alphauv_order = cmd->ch0_wout1_info.alphauv_order;*/
	/*wout_ctrl.mbits.wout_endian = cmd->ch0_wout1_info.wout_endian;*/
	if (cmd->ch0_wout1_info.mirror_mode.valid) {
		if (cmd->ch0_wout1_info.mirror_mode.mode == MIRROR_HOR) {
			wout_ctrl.mbits.wout_mirror_mode = 1;
			wout_ctrl.mbits.wout_flip_mode = 0;
		}
		if (cmd->ch0_wout1_info.mirror_mode.mode == MIRROR_VER) {
			wout_ctrl.mbits.wout_mirror_mode = 0;
			wout_ctrl.mbits.wout_flip_mode = 1;
		}
		if (cmd->ch0_wout1_info.mirror_mode.mode == MIRROR_BOTH) {
			wout_ctrl.mbits.wout_mirror_mode = 1;
			wout_ctrl.mbits.wout_flip_mode = 1;
		}
	} else {
		wout_ctrl.mbits.wout_mirror_mode = 0;
		wout_ctrl.mbits.wout_flip_mode = 0;
	}
	offset = VPPU_CMD_CH0_WOUT1_CTRL;
	vppu_write(module_id, 0, cmdptr, offset, wout_ctrl.dwvalue);
	wout_size.mbits.width = cmd->ch0_wout1_info.wout_roi.w;
	wout_size.mbits.height = cmd->ch0_wout1_info.wout_roi.h;
	offset = VPPU_CMD_CH0_WOUT1_BLK_SIZE;
	vppu_write(module_id, 0, cmdptr, offset, wout_size.dwvalue);
	wout_start.mbits.x = cmd->ch0_wout1_info.wout_roi.x;
	wout_start.mbits.y = cmd->ch0_wout1_info.wout_roi.y;
	offset = VPPU_CMD_CH0_WOUT1_BLK_START;
	vppu_write(module_id, 0, cmdptr, offset, wout_start.dwvalue);
	disp_pitch.mbits.pitch = cmd->ch0_wout1_info.display_pitch;
	offset = VPPU_CMD_CH0_WOUT1_DISP_PITCH;
	vppu_write(module_id, 0, cmdptr, offset, disp_pitch.dwvalue);
	y_addr.mbits.addr = cmd->ch0_wout1_info.wout_img_addr;
	offset = VPPU_CMD_CH0_WOUT1_BASE_ADDR_Y;
	vppu_write(module_id, 0, cmdptr, offset, y_addr.dwvalue);
	uv_addr.mbits.addr = cmd->ch0_wout1_info.wout_uv_img_addr;
	offset = VPPU_CMD_CH0_WOUT1_BASE_ADDR_UV;
	vppu_write(module_id, 0, cmdptr, offset, uv_addr.dwvalue);
}

static void vppu_cmd_ch0_wout2_reg_write(vppu_cmd_t *cmd, uint32_t cmdptr)
{
	uint8_t module_id = VPPU_MOD_CHN_CMD;
	uint16_t offset = 0;
	uint8_t format = 0;
	union _vppu_cmd_wout_ctrl_tag wout_ctrl;
	union _vppu_size_tag wout_size;
	union _vppu_start_tag wout_start;
	union _vppu_pitch_tag disp_pitch;
	union _vppu_addr_tag y_addr;
	union _vppu_addr_tag uv_addr;

	if ((cmd == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_ch0_wout2_reg fail: cmd %p, cmdptr 0x%x !\n", cmd, cmdptr);
		return;
	}

	wout_ctrl.dwvalue = 0;
	wout_size.dwvalue = 0;
	wout_start.dwvalue = 0;
	disp_pitch.dwvalue = 0;
	y_addr.dwvalue = 0;
	uv_addr.dwvalue = 0;
	format = cmd->ch0_wout2_info.format;
	if ((format == FORMAT_YUV420SP) || (format == FORMAT_YVU420SP))
		wout_ctrl.mbits.wout_format = VPPU_WOUT_YUV420;
	if ((format == FORMAT_YUV422SP) || (format == FORMAT_YVU422SP))
		wout_ctrl.mbits.wout_format = VPPU_WOUT_YUV422;
	if ((format == FORMAT_YUV420SP) || (format == FORMAT_YUV422SP)) {
		wout_ctrl.mbits.wout_endian = 0;
		wout_ctrl.mbits.alphauv_order = 0;
	}
	if ((format == FORMAT_YVU420SP) || (format == FORMAT_YVU422SP)) {
		wout_ctrl.mbits.wout_endian = 0;
		wout_ctrl.mbits.alphauv_order = 1;
	}
	/*wout_ctrl.mbits.alphauv_order = cmd->ch0_wout2_info.alphauv_order;*/
	/*wout_ctrl.mbits.wout_endian = cmd->ch0_wout2_info.wout_endian;*/
	if (cmd->ch0_wout2_info.mirror_mode.valid) {
		if (cmd->ch0_wout2_info.mirror_mode.mode == MIRROR_HOR) {
			wout_ctrl.mbits.wout_mirror_mode = 1;
			wout_ctrl.mbits.wout_flip_mode = 0;
		}
		if (cmd->ch0_wout2_info.mirror_mode.mode == MIRROR_VER) {
			wout_ctrl.mbits.wout_mirror_mode = 0;
			wout_ctrl.mbits.wout_flip_mode = 1;
		}
		if (cmd->ch0_wout2_info.mirror_mode.mode == MIRROR_BOTH) {
			wout_ctrl.mbits.wout_mirror_mode = 1;
			wout_ctrl.mbits.wout_flip_mode = 1;
		}
	} else {
		wout_ctrl.mbits.wout_mirror_mode = 0;
		wout_ctrl.mbits.wout_flip_mode = 0;
	}
	offset = VPPU_CMD_CH0_WOUT2_CTRL;
	vppu_write(module_id, 0, cmdptr, offset, wout_ctrl.dwvalue);
	wout_size.mbits.width = cmd->ch0_wout2_info.wout_roi.w;
	wout_size.mbits.height = cmd->ch0_wout2_info.wout_roi.h;
	offset = VPPU_CMD_CH0_WOUT2_BLK_SIZE;
	vppu_write(module_id, 0, cmdptr, offset, wout_size.dwvalue);
	wout_start.mbits.x = cmd->ch0_wout2_info.wout_roi.x;
	wout_start.mbits.y = cmd->ch0_wout2_info.wout_roi.y;
	offset = VPPU_CMD_CH0_WOUT2_BLK_START;
	vppu_write(module_id, 0, cmdptr, offset, wout_start.dwvalue);
	disp_pitch.mbits.pitch = cmd->ch0_wout2_info.display_pitch;
	offset = VPPU_CMD_CH0_WOUT2_DISP_PITCH;
	vppu_write(module_id, 0, cmdptr, offset, disp_pitch.dwvalue);
	y_addr.mbits.addr = cmd->ch0_wout2_info.wout_img_addr;
	offset = VPPU_CMD_CH0_WOUT2_BASE_ADDR_Y;
	vppu_write(module_id, 0, cmdptr, offset, y_addr.dwvalue);
	uv_addr.mbits.addr = cmd->ch0_wout2_info.wout_uv_img_addr;
	offset = VPPU_CMD_CH0_WOUT2_BASE_ADDR_UV;
	vppu_write(module_id, 0, cmdptr, offset, uv_addr.dwvalue);
}

static void vppu_cmd_ch1_wout0_reg_write(g2d_cmd_t *cmd, uint32_t cmdptr)
{
	uint8_t module_id = VPPU_MOD_CHN_CMD;
	uint16_t offset = 0;
	uint8_t format = 0;
	union _vppu_cmd_wout_ctrl_tag wout_ctrl;
	union _vppu_size_tag wout_size;
	union _vppu_start_tag wout_start;
	union _vppu_pitch_tag disp_pitch;
	union _vppu_addr_tag img_addr;
	union _vppu_addr_tag uv_addr;

	if ((cmd == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_ch1_wout0_reg fail: cmd %p, cmdptr 0x%x !\n", cmd, cmdptr);
		return;
	}

	wout_ctrl.dwvalue = 0;
	wout_size.dwvalue = 0;
	wout_start.dwvalue = 0;
	disp_pitch.dwvalue = 0;
	img_addr.dwvalue = 0;
	uv_addr.dwvalue = 0;
	format = cmd->ch1_wout0_info.format;
	if ((format == FORMAT_ARGB8888) || (format == FORMAT_RGBA8888) ||
		(format == FORMAT_ABGR8888) || (format == FORMAT_BGRA8888))
		wout_ctrl.mbits.wout_format = VPPU_WOUT_ARGB8888;
	if ((format == FORMAT_ARGB4444) || (format == FORMAT_GBAR4444))
		wout_ctrl.mbits.wout_format = VPPU_WOUT_ARGB4444;
	if ((format == FORMAT_ARGB1555) || (format == FORMAT_GBAR1555))
		wout_ctrl.mbits.wout_format = VPPU_WOUT_ARGB1555;
	wout_ctrl.mbits.wout_fbc_en = cmd->ch1_wout0_info.wout_fbc_en;
	if (cmd->ch1_wout0_info.wout_fbc_en == 0) {
		if ((format == FORMAT_ABGR8888) || (format == FORMAT_GBAR4444) || (format == FORMAT_GBAR1555)) {
			wout_ctrl.mbits.alphauv_order = 0;
			wout_ctrl.mbits.wout_endian = 0;
		}
		if (format == FORMAT_RGBA8888) {
			wout_ctrl.mbits.alphauv_order = 0;
			wout_ctrl.mbits.wout_endian = 1;
		}
		if (format == FORMAT_BGRA8888) {
			wout_ctrl.mbits.alphauv_order = 1;
			wout_ctrl.mbits.wout_endian = 0;
		}
		if (format == FORMAT_ARGB8888) {
			wout_ctrl.mbits.alphauv_order = 1;
			wout_ctrl.mbits.wout_endian = 1;
		}
		if (format == FORMAT_ARGB4444 || format == FORMAT_ARGB1555) {
			wout_ctrl.mbits.alphauv_order = 0;
			wout_ctrl.mbits.wout_endian = 3;
		}
	}
	/*wout_ctrl.mbits.alphauv_order = cmd->ch1_wout0_info.alphauv_order;*/
	/*wout_ctrl.mbits.wout_endian = cmd->ch1_wout0_info.wout_endian;*/
	if (cmd->ch1_wout0_info.argb1555_thr_state) {
		wout_ctrl.mbits.argb1555_threshold = cmd->ch1_wout0_info.argb1555_threshold;
		wout_ctrl.mbits.argb1555_compare_mode = cmd->ch1_wout0_info.argb1555_compare_mode;
	} else {
		wout_ctrl.mbits.argb1555_threshold = 16;
		wout_ctrl.mbits.argb1555_compare_mode = 0;
	}
	if (cmd->ch1_wout0_info.mirror_mode.valid) {
		if (cmd->ch1_wout0_info.mirror_mode.mode == MIRROR_HOR) {
			wout_ctrl.mbits.wout_mirror_mode = 1;
			wout_ctrl.mbits.wout_flip_mode = 0;
		}
		if (cmd->ch1_wout0_info.mirror_mode.mode == MIRROR_VER) {
			wout_ctrl.mbits.wout_mirror_mode = 0;
			wout_ctrl.mbits.wout_flip_mode = 1;
		}
		if (cmd->ch1_wout0_info.mirror_mode.mode == MIRROR_BOTH) {
			wout_ctrl.mbits.wout_mirror_mode = 1;
			wout_ctrl.mbits.wout_flip_mode = 1;
		}
	} else {
		wout_ctrl.mbits.wout_mirror_mode = 0;
		wout_ctrl.mbits.wout_flip_mode = 0;
	}
	offset = VPPU_CMD_CH1_WOUT0_CTRL;
	vppu_write(module_id, 1, cmdptr, offset, wout_ctrl.dwvalue);
	wout_size.mbits.width = cmd->ch1_wout0_info.wout_roi.w;
	wout_size.mbits.height = cmd->ch1_wout0_info.wout_roi.h;
	offset = VPPU_CMD_CH1_WOUT0_BLK_SIZE;
	vppu_write(module_id, 1, cmdptr, offset, wout_size.dwvalue);
	wout_start.mbits.x = cmd->ch1_wout0_info.wout_roi.x;
	wout_start.mbits.y = cmd->ch1_wout0_info.wout_roi.y;
	offset = VPPU_CMD_CH1_WOUT0_BLK_START;
	vppu_write(module_id, 1, cmdptr, offset, wout_start.dwvalue);
	disp_pitch.mbits.pitch = cmd->ch1_wout0_info.display_pitch;
	offset = VPPU_CMD_CH1_WOUT0_DISP_PITCH;
	vppu_write(module_id, 1, cmdptr, offset, disp_pitch.dwvalue);
	img_addr.mbits.addr = cmd->ch1_wout0_info.wout_img_addr;
	offset = VPPU_CMD_CH1_WOUT0_BASE_ADDR_Y;
	vppu_write(module_id, 1, cmdptr, offset, img_addr.dwvalue);
	uv_addr.mbits.addr = cmd->ch1_wout0_info.wout_uv_img_addr;
	offset = VPPU_CMD_CH1_WOUT0_BASE_ADDR_UV;
	vppu_write(module_id, 1, cmdptr, offset, uv_addr.dwvalue);
}

static void vppu_cmd_ch1_rgbsc_reg_write(g2d_cmd_t *cmd, uint32_t cmdptr)
{
	uint8_t module_id = VPPU_MOD_CHN_CMD;
	uint16_t offset = 0;
	union _vppu_size_tag rgbsc_in_size;
	union _vppu_cmd_sc_rgb_ctrl_tag rgbsc_ctrl;

	if ((cmd == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_ch1_rgbsc_reg fail: cmd %p, cmdptr 0x%x !\n", cmd, cmdptr);
		return;
	}

	rgbsc_in_size.dwvalue = 0;
	rgbsc_ctrl.dwvalue = 0;
	rgbsc_in_size.mbits.width = cmd->ch1_rgbsc_info.rgb_in_w;
	rgbsc_in_size.mbits.height = cmd->ch1_rgbsc_info.rgb_in_h;
	offset = VPPU_CMD_CH1_SC_RGB_INPUT_SIZE;
	vppu_write(module_id, 1, cmdptr, offset, rgbsc_in_size.dwvalue);
	if (cmd->ch1_rgbsc_info.rgbsc_en == 0) {
		rgbsc_ctrl.mbits.sc_rgb_en = 0;
		rgbsc_ctrl.mbits.sc_rgb_after_blending = 0;
	} else {
		rgbsc_ctrl.mbits.sc_rgb_en = 1;
		rgbsc_ctrl.mbits.sc_rgb_after_blending = cmd->ch1_rgbsc_info.rgbsc_after_blending;
	}
	offset = VPPU_CMD_CH1_SC_RGB_CTRL;
	vppu_write(module_id, 1, cmdptr, offset, rgbsc_ctrl.dwvalue);
}

static void vppu_cmd_ch0_scalar_coef_tbl0_write(uint32_t cmdptr, vppu_scaling_coef_t *sccoef)
{
	uint8_t module_id = VPPU_MOD_CHN_CMD;
	uint16_t offset = 0;
	uint8_t i = 0, j = 0, tmp = 0;
	union _vppu_cmd_scaling_coef_tag sc_coef;

	if ((sccoef == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_ch0_scalar_coef_tbl0 fail: sccoef %p, cmdptr 0x%x !\n", sccoef, cmdptr);
		return;
	}

	sc_coef.dwvalue = 0;
	offset = VPPU_CMD_CH0_SC_COEF_H_Y_TABLE0;
	tmp = 0;
	for (i=0; i<16; i++) {
		for (j=0; j<4; j++) {
			sc_coef.mbits.coef0 = sccoef->hor_y[i][j*2];
			sc_coef.mbits.coef1 = sccoef->hor_y[i][j*2+1];
			vppu_write(module_id, 0, cmdptr, offset+tmp,
				sc_coef.dwvalue);
			tmp += 4;
		}
	}
	offset = VPPU_CMD_CH0_SC_COEF_H_C_TABLE0;
	tmp = 0;
	for (i=0; i<16; i++) {
		for (j=0; j<2; j++) {
			sc_coef.mbits.coef0 = sccoef->hor_c[i][j*2];
			sc_coef.mbits.coef1 = sccoef->hor_c[i][j*2+1];
			vppu_write(module_id, 0, cmdptr, offset+tmp,
				sc_coef.dwvalue);
			tmp += 4;
		}
	}
	offset = VPPU_CMD_CH0_SC_COEF_V_Y_TABLE0;
	tmp = 0;
	for (i=0; i<16; i++) {
		for (j=0; j<2; j++) {
			sc_coef.mbits.coef0 = sccoef->vert_y[i][j*2];
			sc_coef.mbits.coef1 = sccoef->vert_y[i][j*2+1];
			vppu_write(module_id, 0, cmdptr, offset+tmp,
				sc_coef.dwvalue);
			tmp += 4;
		}
	}
	offset = VPPU_CMD_CH0_SC_COEF_V_C_TABLE0;
	tmp = 0;
	for (i=0; i<16; i++) {
		for (j=0; j<2; j++) {
			sc_coef.mbits.coef0 = sccoef->vert_c[i][j*2];
			sc_coef.mbits.coef1 = sccoef->vert_c[i][j*2+1];
			vppu_write(module_id, 0, cmdptr, offset+tmp,
				sc_coef.dwvalue);
			tmp += 4;
		}
	}
}

static void vppu_cmd_ch0_scalar_coef_tbl1_write(uint32_t cmdptr, vppu_scaling_coef_t *sccoef)
{
	uint8_t module_id = VPPU_MOD_CHN_CMD;
	uint16_t offset = 0;
	uint8_t i = 0, j = 0, tmp = 0;
	union _vppu_cmd_scaling_coef_tag sc_coef;

	if ((sccoef == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_ch0_scalar_coef_tbl1 fail: sccoef %p, cmdptr 0x%x !\n", sccoef, cmdptr);
		return;
	}

	sc_coef.dwvalue = 0;
	offset = VPPU_CMD_CH0_SC_COEF_H_Y_TABLE1;
	tmp = 0;
	for (i=0; i<16; i++) {
		for (j=0; j<4; j++) {
			sc_coef.mbits.coef0 = sccoef->hor_y[i][j*2];
			sc_coef.mbits.coef1 = sccoef->hor_y[i][j*2+1];
			vppu_write(module_id, 0, cmdptr, offset+tmp,
				sc_coef.dwvalue);
			tmp += 4;
		}
	}
	offset = VPPU_CMD_CH0_SC_COEF_H_C_TABLE1;
	tmp = 0;
	for (i=0; i<16; i++) {
		for (j=0; j<2; j++) {
			sc_coef.mbits.coef0 = sccoef->hor_c[i][j*2];
			sc_coef.mbits.coef1 = sccoef->hor_c[i][j*2+1];
			vppu_write(module_id, 0, cmdptr, offset+tmp,
				sc_coef.dwvalue);
			tmp += 4;
		}
	}
	offset = VPPU_CMD_CH0_SC_COEF_V_Y_TABLE1;
	tmp = 0;
	for (i=0; i<16; i++) {
		for (j=0; j<2; j++) {
			sc_coef.mbits.coef0 = sccoef->vert_y[i][j*2];
			sc_coef.mbits.coef1 = sccoef->vert_y[i][j*2+1];
			vppu_write(module_id, 0, cmdptr, offset+tmp,
				sc_coef.dwvalue);
			tmp += 4;
		}
	}
	offset = VPPU_CMD_CH0_SC_COEF_V_C_TABLE1;
	tmp = 0;
	for (i=0; i<16; i++) {
		for (j=0; j<2; j++) {
			sc_coef.mbits.coef0 = sccoef->vert_c[i][j*2];
			sc_coef.mbits.coef1 = sccoef->vert_c[i][j*2+1];
			vppu_write(module_id, 0, cmdptr, offset+tmp,
				sc_coef.dwvalue);
			tmp += 4;
		}
	}
}

static void vppu_cmd_ch1_scalar_coef_tbl_write(uint32_t cmdptr, vppu_scaling_coef_t *sccoef)
{
	uint8_t module_id = VPPU_MOD_CHN_CMD;
	uint16_t offset = 0;
	uint8_t i = 0, j = 0, tmp = 0;
	union _vppu_cmd_scaling_coef_tag sc_coef;

	if ((sccoef == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_ch1_scalar_coef_tbl fail: sccoef %p, cmdptr 0x%x !\n", sccoef, cmdptr);
		return;
	}

	sc_coef.dwvalue = 0;
	offset = VPPU_CMD_CH1_SC_COEF_H_Y_TABLE;
	tmp = 0;
	for (i=0; i<16; i++) {
		for (j=0; j<4; j++) {
			sc_coef.mbits.coef0 = sccoef->hor_y[i][j*2];
			sc_coef.mbits.coef1 = sccoef->hor_y[i][j*2+1];
			vppu_write(module_id, 0, cmdptr, offset+tmp,
				sc_coef.dwvalue);
			tmp += 4;
		}
	}
	offset = VPPU_CMD_CH1_SC_COEF_H_C_TABLE;
	tmp = 0;
	for (i=0; i<16; i++) {
		for (j=0; j<2; j++) {
			sc_coef.mbits.coef0 = sccoef->hor_c[i][j*2];
			sc_coef.mbits.coef1 = sccoef->hor_c[i][j*2+1];
			vppu_write(module_id, 0, cmdptr, offset+tmp,
				sc_coef.dwvalue);
			tmp += 4;
		}
	}
	offset = VPPU_CMD_CH1_SC_COEF_V_Y_TABLE;
	tmp = 0;
	for (i=0; i<16; i++) {
		for (j=0; j<2; j++) {
			sc_coef.mbits.coef0 = sccoef->vert_y[i][j*2];
			sc_coef.mbits.coef1 = sccoef->vert_y[i][j*2+1];
			vppu_write(module_id, 0, cmdptr, offset+tmp,
				sc_coef.dwvalue);
			tmp += 4;
		}
	}
	offset = VPPU_CMD_CH1_SC_COEF_V_C_TABLE;
	tmp = 0;
	for (i=0; i<16; i++) {
		for (j=0; j<2; j++) {
			sc_coef.mbits.coef0 = sccoef->vert_c[i][j*2];
			sc_coef.mbits.coef1 = sccoef->vert_c[i][j*2+1];
			vppu_write(module_id, 0, cmdptr, offset+tmp,
				sc_coef.dwvalue);
			tmp += 4;
		}
	}
}

static void vppu_cmd_set_filterlevel_vcoef(vppu_scaling_coef_t *sc_coef, uint8_t filter_level)
{
	if (sc_coef == NULL) {
		d_printk(DBG_INF_ERR, "vppu_cmd_set_filterlevel_vcoef fail: sc_coef %p !\n", sc_coef);
		return;
	}

	switch (filter_level) {
	case FILTER_LEVEL1: {
		memcpy((void *)sc_coef->vert_y, (void *)vppu_filterlevel1_4tap, sizeof(sc_coef->vert_y));
		memcpy((void *)sc_coef->vert_c, (void *)vppu_filterlevel1_4tap, sizeof(sc_coef->vert_c));
		break;
	}
	case FILTER_LEVEL2: {
		memcpy((void *)sc_coef->vert_y, (void *)vppu_filterlevel2_4tap, sizeof(sc_coef->vert_y));
		memcpy((void *)sc_coef->vert_c, (void *)vppu_filterlevel2_4tap, sizeof(sc_coef->vert_c));
		break;
	}
	case FILTER_LEVEL3: {
		memcpy((void *)sc_coef->vert_y, (void *)vppu_filterlevel3_4tap, sizeof(sc_coef->vert_y));
		memcpy((void *)sc_coef->vert_c, (void *)vppu_filterlevel3_4tap, sizeof(sc_coef->vert_c));
		break;
	}
	default:
		break;
	}
}

static void vppu_cmd_fill_sc_coef(vppu_scaling_coef_t *sc_coef,
	uint8_t scalar_mode, uint8_t is_scalarup, uint8_t filter_level)
{
	if (sc_coef == NULL) {
		d_printk(DBG_INF_ERR, "vppu_cmd_fill_sc_coef fail: sc_coef %p !\n", sc_coef);
		return;
	}

	if (filter_level == FILTER_LEVEL_NONE) {
		if (scalar_mode == SCALAR_MODE_FILTER) {
			if (is_scalarup == 1) {
				memcpy((void *)sc_coef->hor_y, (void *)vppu_up_8tap, sizeof(sc_coef->hor_y));
				memcpy((void *)sc_coef->hor_c, (void *)vppu_up_4tap, sizeof(sc_coef->hor_c));
				memcpy((void *)sc_coef->vert_y, (void *)vppu_up_4tap, sizeof(sc_coef->vert_y));
				memcpy((void *)sc_coef->vert_c, (void *)vppu_up_4tap, sizeof(sc_coef->vert_c));
			} else {
				memcpy((void *)sc_coef->hor_y, (void *)vppu_down_8tap, sizeof(sc_coef->hor_y));
				memcpy((void *)sc_coef->hor_c, (void *)vppu_down_4tap, sizeof(sc_coef->hor_c));
				memcpy((void *)sc_coef->vert_y, (void *)vppu_down_4tap, sizeof(sc_coef->vert_y));
				memcpy((void *)sc_coef->vert_c, (void *)vppu_down_4tap, sizeof(sc_coef->vert_c));
			}
		} else if (scalar_mode == SCALAR_MODE_LINEAR) {
			memcpy((void *)sc_coef->hor_y, (void *)vppu_linear_8tap, sizeof(sc_coef->hor_y));
			memcpy((void *)sc_coef->hor_c, (void *)vppu_linear_4tap, sizeof(sc_coef->hor_c));
			memcpy((void *)sc_coef->vert_y, (void *)vppu_linear_4tap, sizeof(sc_coef->vert_y));
			memcpy((void *)sc_coef->vert_c, (void *)vppu_linear_4tap, sizeof(sc_coef->vert_c));
		} else if (scalar_mode == SCALAR_MODE_MINPROX) {
			memcpy((void *)sc_coef->hor_y, (void *)vppu_minprox_8tap, sizeof(sc_coef->hor_y));
			memcpy((void *)sc_coef->hor_c, (void *)vppu_minprox_4tap, sizeof(sc_coef->hor_c));
			memcpy((void *)sc_coef->vert_y, (void *)vppu_minprox_4tap, sizeof(sc_coef->vert_y));
			memcpy((void *)sc_coef->vert_c, (void *)vppu_minprox_4tap, sizeof(sc_coef->vert_c));
		}
	} else {
		memcpy((void *)sc_coef->hor_y, (void *)vppu_up_8tap, sizeof(sc_coef->hor_y));
		memcpy((void *)sc_coef->hor_c, (void *)vppu_up_4tap, sizeof(sc_coef->hor_c));
		vppu_cmd_set_filterlevel_vcoef(sc_coef, filter_level);
	}
}

static void vppu_cmd_ch0_set_scaling_coef(vppu_cmd_t *cmd,
	uint32_t cmdptr, uint8_t scalar_module, uint8_t is_scalarup)
{
	uint8_t scalar_mode = 0;
	vppu_scaling_coef_t sc_coef;

	if ((cmd == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_ch0_set_scaling_coef fail: cmd %p, cmdptr 0x%x !\n", cmd, cmdptr);
		return;
	}

	memset((void *)&sc_coef, 0x00, sizeof(sc_coef));

	switch (scalar_module) {
	case VPPU_IMG0_SCALAR0: {
		if (((cmd->yuv_layer.img_info.format == FORMAT_YUV420SP) ||
			(cmd->yuv_layer.img_info.format == FORMAT_YVU420SP)) ||
			cmd->yuv_layer.img_info.img0_scalar_en) {
			scalar_mode = cmd->yuv_layer.img_info.scalar0_mode;
			if (cmd->sccoef0_valid)
				memcpy((void *)&sc_coef, (void *)&cmd->scalercoef0, sizeof(sc_coef));
			else
				vppu_cmd_fill_sc_coef(&sc_coef, scalar_mode, is_scalarup, 0);
			vppu_cmd_ch0_scalar_coef_tbl0_write(cmdptr, &sc_coef);
		}
		break;
	}
	case VPPU_IMG0_SCALAR1: {
		if (cmd->workmode.ch0_wout1_eb) {
			scalar_mode = cmd->yuv_layer.img_info.scalar1_mode;
			vppu_cmd_fill_sc_coef(&sc_coef, scalar_mode, is_scalarup, 0);
			vppu_cmd_ch0_scalar_coef_tbl1_write(cmdptr, &sc_coef);
		}
		break;
	}
	default:
		break;
	}
}

static void vppu_cmd_ch1_set_scaling_coef(g2d_cmd_t *cmd,
	uint32_t cmdptr, uint8_t scalar_module, uint8_t is_scalarup)
{
	uint8_t scalar_mode = 0;
	uint8_t filter_level = 0;
	vppu_scaling_coef_t sc_coef;

	if ((cmd == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_ch1_set_scaling_coef fail: cmd %p, cmdptr 0x%x !\n", cmd, cmdptr);
		return;
	}

	memset((void *)&sc_coef, 0x00, sizeof(sc_coef));

	switch (scalar_module) {
	case VPPU_CHN1_SCALAR: {
		filter_level = cmd->ch1_rgbsc_info.filter_level;
		if (cmd->ch1_rgbsc_info.rgbsc_en || (filter_level != FILTER_LEVEL_NONE)) {
			scalar_mode = cmd->ch1_rgbsc_info.scalar_mode;
			if (cmd->ch1_rgbsc_info.sccoef_valid) {
				memcpy((void *)&sc_coef, (void *)(&cmd->ch1_rgbsc_info.scalercoef), sizeof(sc_coef));
			} else {
				vppu_cmd_fill_sc_coef(&sc_coef, scalar_mode, is_scalarup, filter_level);
			}
			vppu_cmd_ch1_scalar_coef_tbl_write(cmdptr, &sc_coef);
		}
		break;
	}
	default:
		break;
	}
}

static void vppu_ch0_cfg_register_write(vppu_cmd_t *cmd)
{
	if (cmd == NULL) {
		d_printk(DBG_INF_ERR, "vppu_ch0_cfg_register fail: cmd %p !\n", cmd);
		return;
	}

	vppu_chn_bg_info_write(0, &cmd->ch0_bk_info);
	vppu_ch0_set_y2r_matrix(cmd);
	if (cmd->yuv_layer.img_info.img0_rim_info.rim_en)
		vppu_ch0_img0_rim_info_write(&cmd->yuv_layer.img_info.img0_rim_info);
	if (cmd->ch0_wout0_info.r2y_clip_info.clip_en)
		vppu_ch0_clip_info_write(&cmd->ch0_wout0_info.r2y_clip_info);
}

static void vppu_ch1_cfg_register_write(g2d_cmd_t *cmd)
{
	if (cmd == NULL) {
		d_printk(DBG_INF_ERR, "vppu_ch1_cfg_register fail: cmd %p !\n", cmd);
		return;
	}

	vppu_chn_bg_info_write(1, &cmd->ch1_bk_info);
}

static void vppu_ch0_cmd_register_write(vppu_cmd_t *cmd, uint32_t cmdptr)
{
	if ((cmd == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_ch0_cmd_register fail: cmd %p, cmdptr 0x%x !\n", cmd, cmdptr);
		return;
	}

	vppu_cmd_ch0_workmode_write(cmd, cmdptr);
	if (cmd->workmode.layer1_eb == 1)
		vppu_cmd_img0_reg_write(cmd, cmdptr);
	if (cmd->workmode.layer2_eb == 1) {
		if (cmd->workmode.layer2_is_img1 == 0)
			vppu_cmd_osd_g0_reg_write(cmd, cmdptr);
		else
			vppu_cmd_img1_reg_write(cmd, cmdptr);
	}
	vppu_cmd_ch0_wout0_reg_write(cmd, cmdptr);
	if (cmd->workmode.ch0_wout1_eb)
		vppu_cmd_ch0_wout1_reg_write(cmd, cmdptr);
	if (cmd->workmode.ch0_wout2_eb)
		vppu_cmd_ch0_wout2_reg_write(cmd, cmdptr);
	if (cmd->yuv_layer.img_info.src_roi.w <= cmd->yuv_layer.img_info.dst_roi.w)
		vppu_cmd_ch0_set_scaling_coef(cmd, cmdptr, VPPU_IMG0_SCALAR0, 1);
	else
		vppu_cmd_ch0_set_scaling_coef(cmd, cmdptr, VPPU_IMG0_SCALAR0, 0);
	if (cmd->yuv_layer.img_info.src_roi.w <= cmd->ch0_wout1_info.wout_roi.w)
		vppu_cmd_ch0_set_scaling_coef(cmd, cmdptr, VPPU_IMG0_SCALAR1, 1);
	else
		vppu_cmd_ch0_set_scaling_coef(cmd, cmdptr, VPPU_IMG0_SCALAR1, 0);
}

static void vppu_ch1_cmd_register_write(g2d_cmd_t *cmd, uint32_t cmdptr)
{
	if ((cmd == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vppu_ch1_cmd_register fail: cmd %p, cmdptr 0x%x !\n", cmd, cmdptr);
		return;
	}

	vppu_cmd_ch1_workmode_write(cmd, cmdptr);
	if (cmd->workmode.layer1_eb == 1)
		vppu_cmd_osd_g1_reg_write(cmd, cmdptr);
	if (cmd->workmode.layer2_eb == 1)
		vppu_cmd_osd_g2_reg_write(cmd, cmdptr);
	vppu_cmd_ch1_wout0_reg_write(cmd, cmdptr);
	vppu_cmd_ch1_rgbsc_reg_write(cmd, cmdptr);
	if (cmd->ch1_rgbsc_info.rgbsc_after_blending) {
		if (cmd->ch1_rgbsc_info.rgb_in_w <= cmd->ch1_wout0_info.wout_roi.w)
			vppu_cmd_ch1_set_scaling_coef(cmd, cmdptr, VPPU_CHN1_SCALAR, 1);
		else
			vppu_cmd_ch1_set_scaling_coef(cmd, cmdptr, VPPU_CHN1_SCALAR, 0);
	} else {
		if (cmd->argb_layer_osd1.img_info.src_roi.w <= cmd->argb_layer_osd1.img_info.dst_roi.w)
			vppu_cmd_ch1_set_scaling_coef(cmd, cmdptr, VPPU_CHN1_SCALAR, 1);
		else
			vppu_cmd_ch1_set_scaling_coef(cmd, cmdptr, VPPU_CHN1_SCALAR, 0);
	}
}

static void vppu_int_mask(void)
{
	uint16_t offset = 0;

	offset = VPPU_CH0_CFG_OFFSET + VPPU_CHN_INT_MASK;
	vppu_cfg_write(offset, 0x1);
	offset = VPPU_CH1_CFG_OFFSET + VPPU_CHN_INT_MASK;
	vppu_cfg_write(offset, 0x1);
}

uint32_t vppu_int_status(uint8_t chn_id)
{
	uint32_t status = 0;
	uint16_t offset = 0;

	if (chn_id == 0) {
		offset = VPPU_CH0_CFG_OFFSET + VPPU_CHN_INT_STS;
		status = vppu_cfg_read(offset);
	} else {
		offset = VPPU_CH1_CFG_OFFSET + VPPU_CHN_INT_STS;
		status = vppu_cfg_read(offset);
	}
	return status;
}

void vppu_int_clr(uint8_t chn_id)
{
	uint16_t offset = 0;

	if (chn_id == 0) {
		offset = VPPU_CH0_CFG_OFFSET + VPPU_CHN_INT_CLR;
		vppu_cfg_write(offset, 0x1);
	} else {
		offset = VPPU_CH1_CFG_OFFSET + VPPU_CHN_INT_CLR;
		vppu_cfg_write(offset, 0x1);
	}
}

static void vppu_chn_clkeb(uint8_t ch0_eb, uint8_t ch1_eb)
{
	uint32_t val = 0;

	d_printk(DBG_INF_DEBUG2, "vppu_chn_clkeb: ch0_eb %d, ch1_eb %d\n", ch0_eb, ch1_eb);
	val = (ch1_eb << 1) | ch0_eb;
	vppu_cfg_write(VPPU_CHN_CK_EB, val);
}

static void vppu_axi_cfg(uint8_t rch_stop, uint8_t wch_stop)
{
	uint32_t val = 0;

	d_printk(DBG_INF_DEBUG2, "vppu_axi_cfg: rch_stop %d, wch_stop %d\n", rch_stop, wch_stop);
	val = (rch_stop << 8) | (wch_stop << 9);
	vppu_cfg_write(VPPU_AXI_CFG, val);
}

static uint32_t vppu_axi_status(void)
{
	return vppu_cfg_read(VPPU_AXI_STS);
}

int vppu_ch0_reset(void)
{
	int rtn = 0;
	vppu_context_t *cxt = vppu_get_context();

	if (cxt == NULL) {
		d_printk(DBG_INF_ERR, "vppu_ch0_reset fail: cxt %p !\n", cxt);
		return -1;
	}

	rtn = regmap_update_bits(cxt->vpu_apb_reg, VPPU_MODULE_RESET, (1 << 4), (1 << 4));//bit4
	if (rtn) {
		d_printk(DBG_INF_ERR, "vppu ch0 reset fail !\n");
		goto exit;
	}
	rtn = regmap_update_bits(cxt->vpu_apb_reg, VPPU_MODULE_RESET, (1 << 4), ~(1 << 4));
	if (rtn) {
		d_printk(DBG_INF_ERR, "vppu ch0 reset fail !\n");
		goto exit;
	}

	vppu_chn_clkeb(1, 1);/*ch0 en & ch1 en*/
	vppu_int_mask();

exit:
	return rtn;
}

int vppu_ch1_reset(void)
{
	int rtn = 0;
	vppu_context_t *cxt = vppu_get_context();

	if (cxt == NULL) {
		d_printk(DBG_INF_ERR, "vppu_ch1_reset fail: cxt %p !\n", cxt);
		return -1;
	}

	rtn = regmap_update_bits(cxt->vpu_apb_reg, VPPU_MODULE_RESET, (1 << 3), (1 << 3));//bit3
	if (rtn) {
		d_printk(DBG_INF_ERR, "vppu ch1 reset fail !\n");
		goto exit;
	}
	rtn = regmap_update_bits(cxt->vpu_apb_reg, VPPU_MODULE_RESET, (1 << 3), ~(1 << 3));
	if (rtn) {
		d_printk(DBG_INF_ERR, "vppu ch1 reset fail !\n");
		goto exit;
	}

	vppu_chn_clkeb(1, 1);/*ch0 en & ch1 en*/
	vppu_int_mask();

exit:
	return rtn;
}

static int vppu_module_reset(void)
{
	int rtn = 0;
	vppu_context_t *cxt = vppu_get_context();

	if (cxt == NULL) {
		d_printk(DBG_INF_ERR, "vppu_module_reset fail: cxt %p !\n", cxt);
		return -1;
	}

	rtn = regmap_update_bits(cxt->vpu_apb_reg, VPPU_MODULE_RESET, 0x19, 0x19);//bit4 bit3 bit0
	if (rtn) {
		d_printk(DBG_INF_ERR, "vppu module reset fail !\n");
		goto exit;
	}
	rtn = regmap_update_bits(cxt->vpu_apb_reg, VPPU_MODULE_RESET, 0x19, ~(0x19));
	if (rtn) {
		d_printk(DBG_INF_ERR, "vppu module reset fail !\n");
		goto exit;
	}

	vppu_chn_clkeb(1, 1);/*ch0 en & ch1 en*/
	vppu_int_mask();

exit:
	return rtn;
}

int vppu_reset(void)
{
	int rtn = 0;
	uint32_t axi_sts = 0;

	vppu_axi_cfg(1, 1);
	while (1) {
		axi_sts = vppu_axi_status();
		if ((axi_sts & 0x1) == 0) {
			rtn = vppu_module_reset();
			if (rtn) {
				d_printk(DBG_INF_ERR, "vppu_module_reset fail !\n");
				rtn = -1;
				goto exit;
			}
			break;
		}
		msleep(1);
	}

exit:
	return rtn;
}

int vppu_clk_down(void)
{
	int rtn = 0;
	vppu_context_t *cxt = vppu_get_context();

	if (cxt == NULL) {
		d_printk(DBG_INF_ERR, "vppu_clk_down fail: cxt %p !\n", cxt);
		return -1;
	}

	clk_disable_unprepare(cxt->vpu_vppu_clk);

	return rtn;
}

int vppu_clk_on(void)
{
	int rtn = 0;
	vppu_context_t *cxt = vppu_get_context();

	if (cxt == NULL) {
		d_printk(DBG_INF_ERR, "vppu_clk_on fail: cxt %p !\n", cxt);
		return -1;
	}

	rtn = clk_prepare_enable(cxt->vpu_vppu_clk);
	if (rtn) {
		d_printk(DBG_INF_ERR, "vppu clk_prepare_enable fail !\n");
		goto exit;
	}
	rtn = clk_set_rate(cxt->vpu_mux_vppu, 333500000);//330M
	if (rtn) {
		d_printk(DBG_INF_ERR, "vppu clk_set_rate fail !\n");
		goto exit;
	}

	rtn = vppu_reset();
	if (rtn) {
		d_printk(DBG_INF_ERR, "vppu reset fail !\n");
		goto exit;
	}

exit:
	return rtn;
}

static int vppu_check_roi(img_roi_t *roi, uint16_t width, uint16_t height)
{
	int rtn = 0;

	if (roi == NULL) {
		d_printk(DBG_INF_ERR, "vppu_check_roi fail: roi %p !\n", roi);
		return -1;
	}

	if ((roi->x > width) || (roi->y > height)) {
		goto exit;
	}
	if (((roi->x + roi->w) > width) || ((roi->y + roi->h) > height)) {
		goto exit;
	}
	return rtn;

exit:
	d_printk(DBG_INF_ERR, "ERR vppuparam: roi(%d, %d, %d, %d), size(%d, %d)\n",
		roi->x, roi->y, roi->w, roi->h, width, height);
	rtn = -1;
	return rtn;
}

static int vppu_check_img0_cfg(vppu_cmd_t *cmd)
{
	int rtn = 0;
	vppu_yuv_layer_t *yuv_layer = NULL;
	vppu_yuv_info_t *img_info = NULL;

	if (cmd == NULL) {
		d_printk(DBG_INF_ERR, "vppu_check_img0_cfg fail: cmd %p !\n", cmd);
		return -1;
	}
	yuv_layer = &cmd->yuv_layer;
	img_info = &yuv_layer->img_info;

	d_printk(DBG_INF_DEBUG2, "vppu_check_img0_cfg\n");
	if ((img_info->format == FORMAT_YUV420SP) || (img_info->format == FORMAT_YVU420SP) ||
		(img_info->format == FORMAT_YUV422SP) || (img_info->format == FORMAT_YVU422SP)) {
		if ((yuv_layer->y_img_addr == 0) || (yuv_layer->uv_img_addr == 0) ||
			(((yuv_layer->y_img_addr) & (0x7)) != 0) || (((yuv_layer->uv_img_addr) & (0x7)) != 0)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: image addr need align 8byte.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: img0, y_img_addr 0x%x, uv_img_addr 0x%x\n", yuv_layer->y_img_addr, yuv_layer->uv_img_addr);
			goto exit;
		}
	} else {
		d_printk(DBG_INF_ERR, "ERR vppuparam: img0 not support format %d\n", img_info->format);
		goto exit;
	}
	if (((img_info->format == FORMAT_YUV420SP) || (img_info->format == FORMAT_YVU420SP)) && (img_info->img0_fbc_en == 1)) {
		if ((yuv_layer->y_ot_img_addr == 0) || (yuv_layer->uv_ot_img_addr == 0) ||
			(((yuv_layer->y_ot_img_addr) & (0x7)) != 0) || (((yuv_layer->uv_ot_img_addr) & (0x7)) != 0)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: image addr need align 8byte.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: y_ot_img_addr 0x%x, uv_ot_img_addr 0x%x\n", yuv_layer->y_ot_img_addr, yuv_layer->uv_ot_img_addr);
			goto exit;
		}
		if ((ALIGN_TO(img_info->src_pitch, 16) != img_info->src_pitch) || (ALIGN_TO(img_info->img_size.h, 8) != img_info->img_size.h)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: cf10, src_pitch %d, img_size(w%d, h%d), ori w need align 16, ori h need align 8.\n",
				img_info->src_pitch, img_info->img_size.w, img_info->img_size.h);
			goto exit;
		}
	}
	if (((img_info->format == FORMAT_YUV422SP) || (img_info->format == FORMAT_YVU422SP)) && (img_info->img0_fbc_en == 1)) {
		if ((ALIGN_TO(img_info->src_pitch, 8) != img_info->src_pitch) || (ALIGN_TO(img_info->img_size.h, 8) != img_info->img_size.h)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: slice, src_pitch %d, img_size(w%d, h%d), ori w need align 8, ori h need align 8.\n",
				img_info->src_pitch, img_info->img_size.w, img_info->img_size.h);
			goto exit;
		}
		if ((img_info->src_roi.x != 0) || (img_info->src_roi.y != 0) ||
			(img_info->src_roi.w != img_info->img_size.w) || (img_info->src_roi.h != img_info->img_size.h) ||
			(img_info->src_roi.w != img_info->src_pitch)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: Not support crop when the slice type.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: img0 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
			d_printk(DBG_INF_ERR, "ERR vppuparam: img0 src_roi(%d, %d, %d, %d)\n", img_info->src_roi.x, img_info->src_roi.y, img_info->src_roi.w, img_info->src_roi.h);
			d_printk(DBG_INF_ERR, "ERR vppuparam: img0 src_pitch %d\n", img_info->src_pitch);
			goto exit;
		}
	}
	if (img_info->img0_fbc_en == 0) {
		if (ALIGN_TO(img_info->src_pitch, 8) != img_info->src_pitch) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: img0 src_pitch %d, img_size(w%d, h%d), src_pitch need align 8.\n",
				img_info->src_pitch, img_info->img_size.w, img_info->img_size.h);
			goto exit;
		}
	}
	if ((img_info->img_size.w == 0) || (img_info->img_size.h == 0) ||
		(img_info->src_roi.w == 0) || (img_info->src_roi.h == 0) || (img_info->src_pitch == 0) ||
		(img_info->dst_roi.w == 0) || (img_info->dst_roi.h == 0)) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: img0 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: img0 src(w%d, h%d), src_pitch %d\n", img_info->src_roi.w, img_info->src_roi.h, img_info->src_pitch);
		d_printk(DBG_INF_ERR, "ERR vppuparam: img0 dst(w%d, h%d)\n", img_info->dst_roi.w, img_info->dst_roi.h);
		goto exit;
	}
	if (img_info->src_roi.w > VPPU_IMG0_MAX_WIDTH) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: img0(w%d, h%d)\n", img_info->src_roi.w, img_info->src_roi.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: img0_max_width %d\n", VPPU_IMG0_MAX_WIDTH);
		goto exit;
	}
	rtn = vppu_check_roi(&img_info->src_roi, img_info->img_size.w, img_info->img_size.h);
	if (rtn) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: crop, img0 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: crop, img0 src_roi(%d, %d, %d, %d)\n", img_info->src_roi.x, img_info->src_roi.y, img_info->src_roi.w, img_info->src_roi.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: crop, img0 src_pitch %d\n", img_info->src_pitch);
		goto exit;
	}
	if ((img_info->format == FORMAT_YUV420SP) || (img_info->format == FORMAT_YVU420SP)) {
		if (!img_info->img0_scalar_en) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: must set img0_scalar_en 1 when the format is YUV420.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: format %d, img0_scalar_en %d\n", img_info->format, img_info->img0_scalar_en);
			goto exit;
		}
	}
	if (img_info->img0_deci_en) {
		if (!img_info->img0_scalar_en) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: must set img0_scalar_en 1 when set deci_en 1.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: img0_deci_en %d, img0_scalar_en %d\n", img_info->img0_deci_en, img_info->img0_scalar_en);
			goto exit;
		}
	}
	if (img_info->img0_scalar_en) {
		if (cmd->workmode.ch0_wout1_eb) {
			if (cmd->yuv_layer.img_info.dst_roi.w > (VPPU_YUVSC0_MAX_WIDTH / 2)) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: img0 dst(w%d, h%d)\n", cmd->yuv_layer.img_info.dst_roi.w, cmd->yuv_layer.img_info.dst_roi.h);
				d_printk(DBG_INF_ERR, "ERR vppuparam: wout1_eb %d, sc0_max_width %d\n", cmd->workmode.ch0_wout1_eb, (VPPU_YUVSC0_MAX_WIDTH / 2));
				goto scalar_exit;
			}
		} else {
			if (cmd->yuv_layer.img_info.dst_roi.w > VPPU_YUVSC0_MAX_WIDTH) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: img0 dst(w%d, h%d)\n", cmd->yuv_layer.img_info.dst_roi.w, cmd->yuv_layer.img_info.dst_roi.h);
				d_printk(DBG_INF_ERR, "ERR vppuparam: wout1_eb %d, sc0_max_width %d\n", cmd->workmode.ch0_wout1_eb, VPPU_YUVSC0_MAX_WIDTH);
				goto scalar_exit;
			}
		}
		rtn = vppu_check_roi(&img_info->dst_roi, cmd->ch0_wout0_info.wout_roi.w, cmd->ch0_wout0_info.wout_roi.h);
		if (rtn) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: img0 dst_roi(%d, %d, %d, %d)\n", img_info->dst_roi.x, img_info->dst_roi.y, img_info->dst_roi.w, img_info->dst_roi.h);
			d_printk(DBG_INF_ERR, "ERR vppuparam: ch0_wout0(w%d, h%d)\n", cmd->ch0_wout0_info.wout_roi.w, cmd->ch0_wout0_info.wout_roi.h);
			goto exit;
		}
		if (img_info->src_roi.w <= img_info->dst_roi.w) {
			if (img_info->img0_deci_en) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: must set img0_deci_en 0 when scalar up.\n");
				goto scalar_exit;
			}
			if ((img_info->dst_roi.w > (img_info->src_roi.w * 4)) || (img_info->dst_roi.h > (img_info->src_roi.h * 4))) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: scalar capacity exceeded.\n");
				goto scalar_exit;
			}
		} else {
			if ((img_info->src_roi.w > (img_info->dst_roi.w * 4)) || (img_info->src_roi.h > (img_info->dst_roi.h * 4))) {
				if (img_info->img0_deci_en) {
					if (img_info->img0_deci_mode == 0) {
						if ((img_info->src_roi.w > (img_info->dst_roi.w * 8)) || (img_info->src_roi.h > (img_info->dst_roi.h * 8))) {
							d_printk(DBG_INF_ERR, "ERR vppuparam: scalar capacity exceeded.\n");
							goto scalar_exit;
						}
					}
					if (img_info->img0_deci_mode == 1) {
						if (((img_info->src_roi.w > (img_info->dst_roi.w * 16)) || (img_info->src_roi.h > (img_info->dst_roi.h * 16))) ||
							((img_info->src_roi.w < (img_info->dst_roi.w * 8)) && (img_info->src_roi.h < (img_info->dst_roi.h * 8)))) {
							d_printk(DBG_INF_ERR, "ERR vppuparam: scalar capacity exceeded.\n");
							goto scalar_exit;
						}
					}
					if (img_info->img0_deci_mode == 2) {
						if (((img_info->src_roi.w > (img_info->dst_roi.w * 32)) || (img_info->src_roi.h > (img_info->dst_roi.h * 32))) ||
							((img_info->src_roi.w < (img_info->dst_roi.w * 16)) && (img_info->src_roi.h < (img_info->dst_roi.h * 16)))) {
							d_printk(DBG_INF_ERR, "ERR vppuparam: scalar capacity exceeded.\n");
							goto scalar_exit;
						}
					}
					if (img_info->img0_deci_mode == 3) {
						if (((img_info->src_roi.w > (img_info->dst_roi.w * 64)) || (img_info->src_roi.h > (img_info->dst_roi.h * 64))) ||
							((img_info->src_roi.w < (img_info->dst_roi.w * 32)) && (img_info->src_roi.h < (img_info->dst_roi.h * 32)))) {
							d_printk(DBG_INF_ERR, "ERR vppuparam: scalar capacity exceeded.\n");
							goto scalar_exit;
						}
					}
				} else {
					d_printk(DBG_INF_ERR, "ERR vppuparam: scalar capacity exceeded.\n");
					goto scalar_exit;
				}
			} else {
				if (img_info->img0_deci_en) {
					d_printk(DBG_INF_ERR, "ERR vppuparam: Not need set img0_deci_en 1.\n");
					goto scalar_exit;
				}
			}
		}
	} else {
		if ((img_info->src_roi.w != img_info->dst_roi.w) || (img_info->src_roi.h != img_info->dst_roi.h)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: must set src_wxh = dst_wxh when the img0 sc0 disable.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: img0 src(w%d, h%d), dst(w%d, h%d)\n", img_info->src_roi.w, img_info->src_roi.h, img_info->dst_roi.w, img_info->dst_roi.h);
			goto exit;
		}
		if (((img_info->src_roi.w + img_info->dst_roi.x) > cmd->ch0_wout0_info.wout_roi.w) ||
			((img_info->src_roi.h + img_info->dst_roi.y) > cmd->ch0_wout0_info.wout_roi.h)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: img0 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
			d_printk(DBG_INF_ERR, "ERR vppuparam: img0 src_roi(%d, %d, %d, %d)\n", img_info->src_roi.x, img_info->src_roi.y, img_info->src_roi.w, img_info->src_roi.h);
			d_printk(DBG_INF_ERR, "ERR vppuparam: img0 src_pitch %d\n", img_info->src_pitch);
			d_printk(DBG_INF_ERR, "ERR vppuparam: img0 dst_roi(%d, %d, %d, %d)\n", img_info->dst_roi.x, img_info->dst_roi.y, img_info->dst_roi.w, img_info->dst_roi.h);
			d_printk(DBG_INF_ERR, "ERR vppuparam: ch0_wout0(w%d, h%d)\n", cmd->ch0_wout0_info.wout_roi.w, cmd->ch0_wout0_info.wout_roi.h);
			goto exit;
		}
	}
	if (img_info->img0_rim_info.rim_en) {
		if ((cmd->ch0_wout0_info.format == FORMAT_YUV420SP) || (cmd->ch0_wout0_info.format == FORMAT_YVU420SP) ||
			(cmd->ch0_wout0_info.format == FORMAT_YUV422SP) || (cmd->ch0_wout0_info.format == FORMAT_YVU422SP)) {
			if ((img_info->img0_rim_info.rim_width == 0) || (img_info->img0_rim_info.rim_width == 2)) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: img0 rim_width %d, only support set 2&4 pixel for YUV format.\n", img_info->img0_rim_info.rim_width);
				goto exit;
			}
		}
	}
	return rtn;

scalar_exit:
	d_printk(DBG_INF_ERR, "ERR vppuparam: img0_deci_en %d, img0_deci_mode %d\n", img_info->img0_deci_en, img_info->img0_deci_mode);
	d_printk(DBG_INF_ERR, "ERR vppuparam: img0_scalar_en %d, ch0_wout1_eb %d\n", img_info->img0_scalar_en, cmd->workmode.ch0_wout1_eb);
	d_printk(DBG_INF_ERR, "ERR vppuparam: img0 src(w%d, h%d), dst(w%d, h%d)\n", img_info->src_roi.w, img_info->src_roi.h, img_info->dst_roi.w, img_info->dst_roi.h);
exit:
	rtn = -1;
	return rtn;
}

static int vppu_check_img1_cfg(vppu_cmd_t *cmd)
{
	int rtn = 0;
	vppu_yuv_layer_t *yuv_layer = NULL;
	vppu_yuv_info_t *img_info = NULL;

	if (cmd == NULL) {
		d_printk(DBG_INF_ERR, "vppu_check_img1_cfg fail: cmd %p !\n", cmd);
		return -1;
	}
	yuv_layer = &cmd->yuv1_layer;
	img_info = &yuv_layer->img_info;

	d_printk(DBG_INF_DEBUG2, "vppu_check_img1_cfg\n");
	if ((img_info->format == FORMAT_YUV420SP) || (img_info->format == FORMAT_YVU420SP) ||
		(img_info->format == FORMAT_YUV422SP) || (img_info->format == FORMAT_YVU422SP)) {
		if ((yuv_layer->y_img_addr == 0) || (yuv_layer->uv_img_addr == 0) ||
			(((yuv_layer->y_img_addr) & (0x7)) != 0) || (((yuv_layer->uv_img_addr) & (0x7)) != 0)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: image addr need align 8byte.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: img1, y_img_addr 0x%x, uv_img_addr 0x%x\n", yuv_layer->y_img_addr, yuv_layer->uv_img_addr);
			goto exit;
		}
	} else {
		d_printk(DBG_INF_ERR, "ERR vppuparam: img1 not support format %d\n", img_info->format);
		goto exit;
	}
	if (ALIGN_TO(img_info->src_pitch, 8) != img_info->src_pitch) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: img1 src_pitch %d, img_size(w%d, h%d), src_pitch need align 8.\n",
			img_info->src_pitch, img_info->img_size.w, img_info->img_size.h);
		goto exit;
	}
	if ((img_info->img_size.w == 0) || (img_info->img_size.h == 0) ||
		(img_info->src_roi.w == 0) || (img_info->src_roi.h == 0) || (img_info->src_pitch == 0)) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: img1 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: img1 src(w%d, h%d), src_pitch %d\n", img_info->src_roi.w, img_info->src_roi.h, img_info->src_pitch);
		goto exit;
	}
	if (img_info->src_roi.w > VPPU_IMG1_MAX_WIDTH) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: img1(w%d, h%d)\n", img_info->src_roi.w, img_info->src_roi.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: img1_max_width %d\n", VPPU_IMG1_MAX_WIDTH);
		goto exit;
	}
	rtn = vppu_check_roi(&img_info->src_roi, img_info->img_size.w, img_info->img_size.h);
	if (rtn) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: crop, img1 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: crop, img1 src_roi(%d, %d, %d, %d)\n", img_info->src_roi.x, img_info->src_roi.y, img_info->src_roi.w, img_info->src_roi.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: crop, img1 src_pitch %d\n", img_info->src_pitch);
		goto exit;
	}
	if (((img_info->src_roi.w + img_info->dst_roi.x) > cmd->ch0_wout0_info.wout_roi.w) ||
		((img_info->src_roi.h + img_info->dst_roi.y) > cmd->ch0_wout0_info.wout_roi.h)) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: img1 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: img1 src_roi(%d, %d, %d, %d)\n", img_info->src_roi.x, img_info->src_roi.y, img_info->src_roi.w, img_info->src_roi.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: img1 src_pitch %d\n", img_info->src_pitch);
		d_printk(DBG_INF_ERR, "ERR vppuparam: img1 dst_roi(%d, %d, %d, %d)\n", img_info->dst_roi.x, img_info->dst_roi.y, img_info->dst_roi.w, img_info->dst_roi.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch0_wout0(w%d, h%d)\n", cmd->ch0_wout0_info.wout_roi.w, cmd->ch0_wout0_info.wout_roi.h);
		goto exit;
	}
	return rtn;

exit:
	rtn = -1;
	return rtn;
}

static int vppu_check_osd0_cfg(vppu_cmd_t *cmd)
{
	int rtn = 0;
	vppu_argb_layer_t *argb_layer = NULL;
	vppu_argb_info_t *img_info = NULL;

	if (cmd == NULL) {
		d_printk(DBG_INF_ERR, "vppu_check_osd0_cfg fail: cmd %p !\n", cmd);
		return -1;
	}
	argb_layer = &cmd->argb_layer_osd0;
	img_info = &argb_layer->img_info;

	d_printk(DBG_INF_DEBUG2, "vppu_check_osd0_cfg\n");
	if ((img_info->format == FORMAT_ARGB8888) || (img_info->format == FORMAT_RGBA8888) ||
		(img_info->format == FORMAT_ABGR8888) || (img_info->format == FORMAT_BGRA8888) ||
		(img_info->format == FORMAT_ARGB4444) || (img_info->format == FORMAT_GBAR4444) ||
		(img_info->format == FORMAT_ARGB1555) || (img_info->format == FORMAT_GBAR1555)) {
		if ((argb_layer->argb_img_addr == 0) || (((argb_layer->argb_img_addr) & (0x7)) != 0)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: image addr need align 8byte.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd0, argb_img_addr 0x%x\n", argb_layer->argb_img_addr);
			goto exit;
		}
	} else {
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd0 not support format %d\n", img_info->format);
		goto exit;
	}
	if (img_info->osd_fbc_en == 1) {
		if (ALIGN_TO(img_info->src_pitch, 8) != img_info->src_pitch) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd0 src_pitch %d, img_size(w%d, h%d), osdcmp ori w need align 8.\n",
				img_info->src_pitch, img_info->img_size.w, img_info->img_size.h);
			goto exit;
		}
		if ((img_info->src_roi.x != 0) || (img_info->src_roi.y != 0) ||
			(img_info->src_roi.w != img_info->img_size.w) || (img_info->src_roi.h != img_info->img_size.h) ||
			(img_info->src_roi.w != img_info->src_pitch)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: Not support crop when set osd_fbc_en 1.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd0 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd0 src_roi(%d, %d, %d, %d)\n", img_info->src_roi.x, img_info->src_roi.y, img_info->src_roi.w, img_info->src_roi.h);
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd0 src_pitch %d\n", img_info->src_pitch);
			goto exit;
		}
	} else {
		if (ALIGN_TO(img_info->src_pitch, img_info->format == FORMAT_ARGB8888 ? 2 : 4) != img_info->src_pitch) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd0 src_pitch %d, img_size(w%d, h%d), src_pitch need align.\n",
				img_info->src_pitch, img_info->img_size.w, img_info->img_size.h);
			goto exit;
		}
	}
	if ((img_info->img_size.w == 0) || (img_info->img_size.h == 0) ||
		(img_info->src_roi.w == 0) || (img_info->src_roi.h == 0) || (img_info->src_pitch == 0)) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd0 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd0 src(w%d, h%d), src_pitch %d\n", img_info->src_roi.w, img_info->src_roi.h, img_info->src_pitch);
		goto exit;
	}
	if (img_info->src_roi.w > VPPU_OSD_MAX_WIDTH) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd0 src(w%d, h%d)\n", img_info->src_roi.w, img_info->src_roi.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd_max_width %d\n", VPPU_OSD_MAX_WIDTH);
		goto exit;
	}
	rtn = vppu_check_roi(&img_info->src_roi, img_info->img_size.w, img_info->img_size.h);
	if (rtn) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: crop, osd0 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: crop, osd0 src_roi(%d, %d, %d, %d)\n", img_info->src_roi.x, img_info->src_roi.y, img_info->src_roi.w, img_info->src_roi.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: crop, osd0 src_pitch %d\n", img_info->src_pitch);
		goto exit;
	}
	if (((img_info->src_roi.w + img_info->dst_roi.x) > cmd->ch0_wout0_info.wout_roi.w) ||
		((img_info->src_roi.h + img_info->dst_roi.y) > cmd->ch0_wout0_info.wout_roi.h)) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd0 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd0 src_roi(%d, %d, %d, %d)\n", img_info->src_roi.x, img_info->src_roi.y, img_info->src_roi.w, img_info->src_roi.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd0 src_pitch %d\n", img_info->src_pitch);
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd0 dst_roi(%d, %d, %d, %d)\n", img_info->dst_roi.x, img_info->dst_roi.y, img_info->dst_roi.w, img_info->dst_roi.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch1_wout0(w%d, h%d)\n", cmd->ch0_wout0_info.wout_roi.w, cmd->ch0_wout0_info.wout_roi.h);
		goto exit;
	}
	return rtn;

exit:
	rtn = -1;
	return rtn;
}

static int vppu_check_osd1_cfg(g2d_cmd_t *cmd)
{
	int rtn = 0;
	vppu_argb_layer_t *argb_layer = NULL;
	vppu_argb_info_t *img_info = NULL;

	if (cmd == NULL) {
		d_printk(DBG_INF_ERR, "vppu_check_osd1_cfg fail: cmd %p !\n", cmd);
		return -1;
	}
	argb_layer = &cmd->argb_layer_osd1;
	img_info = &argb_layer->img_info;

	d_printk(DBG_INF_DEBUG2, "vppu_check_osd1_cfg\n");
	if ((img_info->format == FORMAT_ARGB8888) || (img_info->format == FORMAT_RGBA8888) ||
		(img_info->format == FORMAT_ABGR8888) || (img_info->format == FORMAT_BGRA8888) ||
		(img_info->format == FORMAT_ARGB4444) || (img_info->format == FORMAT_GBAR4444) ||
		(img_info->format == FORMAT_ARGB1555) || (img_info->format == FORMAT_GBAR1555)) {
		if ((argb_layer->argb_img_addr == 0) || (((argb_layer->argb_img_addr) & (0x7)) != 0)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: image addr need align 8byte.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd1, argb_img_addr 0x%x\n", argb_layer->argb_img_addr);
			goto exit;
		}
	} else {
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 not support format %d\n", img_info->format);
		goto exit;
	}
	if (img_info->osd_fbc_en == 1) {
		if (ALIGN_TO(img_info->src_pitch, 8) != img_info->src_pitch) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 src_pitch %d, img_size(w%d, h%d), osdcmp ori w need align 8.\n",
				img_info->src_pitch, img_info->img_size.w, img_info->img_size.h);
			goto exit;
		}
		if ((img_info->src_roi.x != 0) || (img_info->src_roi.y != 0) ||
			(img_info->src_roi.w != img_info->img_size.w) || (img_info->src_roi.h != img_info->img_size.h) ||
			(img_info->src_roi.w != img_info->src_pitch)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: Not support crop when set osd_fbc_en 1.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 src_roi(%d, %d, %d, %d)\n", img_info->src_roi.x, img_info->src_roi.y, img_info->src_roi.w, img_info->src_roi.h);
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 src_pitch %d\n", img_info->src_pitch);
			goto exit;
		}
	} else {
		if (ALIGN_TO(img_info->src_pitch, img_info->format == FORMAT_ARGB8888 ? 2 : 4) != img_info->src_pitch) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 src_pitch %d, img_size(w%d, h%d), src_pitch need align.\n",
				img_info->src_pitch, img_info->img_size.w, img_info->img_size.h);
			goto exit;
		}
	}
	if (img_info->src_roi.w > VPPU_OSD_MAX_WIDTH) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 src(w%d, h%d)\n", img_info->src_roi.w, img_info->src_roi.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd_max_width %d\n", VPPU_OSD_MAX_WIDTH);
		goto exit;
	}
	rtn = vppu_check_roi(&img_info->src_roi, img_info->img_size.w, img_info->img_size.h);
	if (rtn) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: crop, osd1 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: crop, osd1 src_roi(%d, %d, %d, %d)\n", img_info->src_roi.x, img_info->src_roi.y, img_info->src_roi.w, img_info->src_roi.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: crop, osd1 src_pitch %d\n", img_info->src_pitch);
		goto exit;
	}
	if (cmd->ch1_rgbsc_info.rgbsc_en) {
		if (cmd->ch1_rgbsc_info.rgbsc_after_blending == 0) {
			if ((img_info->img_size.w == 0) || (img_info->img_size.h == 0) ||
				(img_info->src_roi.w == 0) || (img_info->src_roi.h == 0) || (img_info->src_pitch == 0) ||
				(img_info->dst_roi.w == 0) || (img_info->dst_roi.h == 0)) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
				d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 src(w%d, h%d), src_pitch %d\n", img_info->src_roi.w, img_info->src_roi.h, img_info->src_pitch);
				d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 dst(w%d, h%d)\n", img_info->dst_roi.w, img_info->dst_roi.h);
				goto exit;
			}
			if (img_info->dst_roi.w > VPPU_OSD1_RGBSC_MAX_WIDTH) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 dst(w%d, h%d)\n", img_info->dst_roi.w, img_info->dst_roi.h);
				d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 rgbsc_max_width %d\n", VPPU_OSD1_RGBSC_MAX_WIDTH);
				goto scalar_exit;
			}
			rtn = vppu_check_roi(&img_info->dst_roi, cmd->ch1_wout0_info.wout_roi.w, cmd->ch1_wout0_info.wout_roi.h);
			if (rtn) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 dst_roi(%d, %d, %d, %d)\n", img_info->dst_roi.x, img_info->dst_roi.y, img_info->dst_roi.w, img_info->dst_roi.h);
				d_printk(DBG_INF_ERR, "ERR vppuparam: ch1_wout0(w%d, h%d)\n", cmd->ch1_wout0_info.wout_roi.w, cmd->ch1_wout0_info.wout_roi.h);
				goto exit;
			}
			if (img_info->src_roi.w <= img_info->dst_roi.w) {
				if ((img_info->dst_roi.w > (img_info->src_roi.w * 4)) || (img_info->dst_roi.h > (img_info->src_roi.h * 4))) {
					d_printk(DBG_INF_ERR, "ERR vppuparam: scalar capacity exceeded.\n");
					goto scalar_exit;
				}
			} else {
				if ((img_info->src_roi.w > (img_info->dst_roi.w * 4)) || (img_info->src_roi.h > (img_info->dst_roi.h * 4))) {
					d_printk(DBG_INF_ERR, "ERR vppuparam: scalar capacity exceeded.\n");
					goto scalar_exit;
				}
			}
		}
	} else {
		if ((img_info->img_size.w == 0) || (img_info->img_size.h == 0) ||
			(img_info->src_roi.w == 0) || (img_info->src_roi.h == 0) || (img_info->src_pitch == 0)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 src(w%d, h%d), src_pitch %d\n", img_info->src_roi.w, img_info->src_roi.h, img_info->src_pitch);
			goto exit;
		}
		if (((img_info->src_roi.w + img_info->dst_roi.x) > cmd->ch1_wout0_info.wout_roi.w) ||
			((img_info->src_roi.h + img_info->dst_roi.y) > cmd->ch1_wout0_info.wout_roi.h)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 src_roi(%d, %d, %d, %d)\n", img_info->src_roi.x, img_info->src_roi.y, img_info->src_roi.w, img_info->src_roi.h);
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 src_pitch %d\n", img_info->src_pitch);
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 dst_roi(%d, %d, %d, %d)\n", img_info->dst_roi.x, img_info->dst_roi.y, img_info->dst_roi.w, img_info->dst_roi.h);
			d_printk(DBG_INF_ERR, "ERR vppuparam: ch1_wout0(w%d, h%d)\n", cmd->ch1_wout0_info.wout_roi.w, cmd->ch1_wout0_info.wout_roi.h);
			goto exit;
		}
	}
	return rtn;

scalar_exit:
	d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 rgbsc_en %d, rgbsc_after_blending %d\n", cmd->ch1_rgbsc_info.rgbsc_en, cmd->ch1_rgbsc_info.rgbsc_after_blending);
	d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 src(w%d, h%d), dst(w%d, h%d)\n", img_info->src_roi.w, img_info->src_roi.h, img_info->dst_roi.w, img_info->dst_roi.h);
exit:
	rtn = -1;
	return rtn;
}

static int vppu_check_osd2_cfg(g2d_cmd_t *cmd)
{
	int rtn = 0;
	vppu_argb_layer_t *argb_layer = NULL;
	vppu_argb_info_t *img_info = NULL;

	if (cmd == NULL) {
		d_printk(DBG_INF_ERR, "vppu_check_osd2_cfg fail: cmd %p !\n", cmd);
		return -1;
	}
	argb_layer = &cmd->argb_layer_osd2;
	img_info = &argb_layer->img_info;

	d_printk(DBG_INF_DEBUG2, "vppu_check_osd2_cfg\n");
	if ((img_info->format == FORMAT_ARGB8888) || (img_info->format == FORMAT_RGBA8888) ||
		(img_info->format == FORMAT_ABGR8888) || (img_info->format == FORMAT_BGRA8888) ||
		(img_info->format == FORMAT_ARGB4444) || (img_info->format == FORMAT_GBAR4444) ||
		(img_info->format == FORMAT_ARGB1555) || (img_info->format == FORMAT_GBAR1555)) {
		if ((argb_layer->argb_img_addr == 0) || (((argb_layer->argb_img_addr) & (0x7)) != 0)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: image addr need align 8byte.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd2, argb_img_addr 0x%x\n", argb_layer->argb_img_addr);
			goto exit;
		}
	} else {
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd2 not support format %d\n", img_info->format);
		goto exit;
	}
	if (img_info->osd_fbc_en == 1) {
		if (ALIGN_TO(img_info->src_pitch, 8) != img_info->src_pitch) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd2 src_pitch %d, img_size(w%d, h%d), osdcmp ori w need align 8.\n",
				img_info->src_pitch, img_info->img_size.w, img_info->img_size.h);
			goto exit;
		}
		if ((img_info->src_roi.x != 0) || (img_info->src_roi.y != 0) ||
			(img_info->src_roi.w != img_info->img_size.w) || (img_info->src_roi.h != img_info->img_size.h) ||
			(img_info->src_roi.w != img_info->src_pitch)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: Not support crop when set osd_fbc_en 1.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd2 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd2 src_roi(%d, %d, %d, %d)\n", img_info->src_roi.x, img_info->src_roi.y, img_info->src_roi.w, img_info->src_roi.h);
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd2 src_pitch %d\n", img_info->src_pitch);
			goto exit;
		}
	} else {
		if (ALIGN_TO(img_info->src_pitch, img_info->format == FORMAT_ARGB8888 ? 2 : 4) != img_info->src_pitch) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: osd2 src_pitch %d, img_size(w%d, h%d), src_pitch need align.\n",
				img_info->src_pitch, img_info->img_size.w, img_info->img_size.h);
			goto exit;
		}
	}
	if ((img_info->img_size.w == 0) || (img_info->img_size.h == 0) ||
		(img_info->src_roi.w == 0) || (img_info->src_roi.h == 0) || (img_info->src_pitch == 0)) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd2 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd2 src(w%d, h%d), src_pitch %d\n", img_info->src_roi.w, img_info->src_roi.h, img_info->src_pitch);
		goto exit;
	}
	if (img_info->src_roi.w > VPPU_OSD_MAX_WIDTH) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd2 src(w%d, h%d)\n", img_info->src_roi.w, img_info->src_roi.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd_max_width %d\n", VPPU_OSD_MAX_WIDTH);
		goto exit;
	}
	rtn = vppu_check_roi(&img_info->src_roi, img_info->img_size.w, img_info->img_size.h);
	if (rtn) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: crop, osd2 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: crop, osd2 src_roi(%d, %d, %d, %d)\n", img_info->src_roi.x, img_info->src_roi.y, img_info->src_roi.w, img_info->src_roi.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: crop, osd2 src_pitch %d\n", img_info->src_pitch);
		goto exit;
	}
	if (((img_info->src_roi.w + img_info->dst_roi.x) > cmd->ch1_wout0_info.wout_roi.w) ||
		((img_info->src_roi.h + img_info->dst_roi.y) > cmd->ch1_wout0_info.wout_roi.h)) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd2 img_size(w%d, h%d)\n", img_info->img_size.w, img_info->img_size.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd2 src_roi(%d, %d, %d, %d)\n", img_info->src_roi.x, img_info->src_roi.y, img_info->src_roi.w, img_info->src_roi.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd2 src_pitch %d\n", img_info->src_pitch);
		d_printk(DBG_INF_ERR, "ERR vppuparam: osd2 dst_roi(%d, %d, %d, %d)\n", img_info->dst_roi.x, img_info->dst_roi.y, img_info->dst_roi.w, img_info->dst_roi.h);
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch1_wout0(w%d, h%d)\n", cmd->ch1_wout0_info.wout_roi.w, cmd->ch1_wout0_info.wout_roi.h);
		goto exit;
	}
	return rtn;

exit:
	rtn = -1;
	return rtn;
}

static int vppu_check_ch0_wout0_cfg(vppu_cmd_t *cmd)
{
	int rtn = 0;
	vppu_wout_info_t *wout_info = NULL;

	if (cmd == NULL) {
		d_printk(DBG_INF_ERR, "vppu_check_ch0_wout0_cfg fail: cmd %p !\n", cmd);
		return -1;
	}
	wout_info = &cmd->ch0_wout0_info;

	d_printk(DBG_INF_DEBUG2, "vppu_check_ch0_wout0_cfg\n");
	if ((wout_info->format == FORMAT_YUV420SP) || (wout_info->format == FORMAT_YVU420SP) ||
		(wout_info->format == FORMAT_YUV422SP) || (wout_info->format == FORMAT_YVU422SP)) {
		if ((wout_info->wout_img_addr == 0) || (wout_info->wout_uv_img_addr == 0) ||
			(((wout_info->wout_img_addr) & (0x7)) != 0) || (((wout_info->wout_uv_img_addr) & (0x7)) != 0)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: image addr need align 8byte.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout0, yuv, wout_img_addr 0x%x, wout_uv_img_addr 0x%x\n", wout_info->wout_img_addr, wout_info->wout_uv_img_addr);
			goto exit;
		}
	} else {
		if ((wout_info->wout_img_addr == 0) || (((wout_info->wout_img_addr) & (0x7)) != 0)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: image addr need align 8byte.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout0, rgb, wout_img_addr 0x%x\n", wout_info->wout_img_addr);
			goto exit;
		}
	}
	if ((wout_info->wout_roi.w == 0) || (wout_info->wout_roi.h == 0) || (wout_info->display_pitch == 0)) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout0(w%d, h%d), display_pitch %d\n", wout_info->wout_roi.w, wout_info->wout_roi.h, wout_info->display_pitch);
		goto exit;
	}
	if ((wout_info->wout_roi.w > VPPU_WOUT_MAX_WIDTH) || (wout_info->wout_roi.w > wout_info->display_pitch)) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout0(w%d, h%d), display_pitch %d\n", wout_info->wout_roi.w, wout_info->wout_roi.h, wout_info->display_pitch);
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout0, wout_max_width %d\n", VPPU_WOUT_MAX_WIDTH);
		goto exit;
	}
	if ((wout_info->format == FORMAT_YUV420SP) || (wout_info->format == FORMAT_YVU420SP) ||
		(wout_info->format == FORMAT_YUV422SP) || (wout_info->format == FORMAT_YVU422SP)) {
		if (ALIGN_TO(wout_info->display_pitch, 8) != wout_info->display_pitch) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout0, yuv, display_pitch need align 8.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout0, yuv, wout0(w%d, h%d), display_pitch %d\n", wout_info->wout_roi.w, wout_info->wout_roi.h, wout_info->display_pitch);
			goto exit;
		}
		if (wout_info->wout_fbc_en != 0) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: only support ARGB compress.\n");
			goto exit;
		}
	} else {
		if (wout_info->wout_fbc_en == 1) {
			if (wout_info->wout_roi.w != wout_info->display_pitch) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: must set wout_roi.w = display_pitch when set wout_fbc_en 1.\n");
				d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout0(w%d, h%d), display_pitch %d\n", wout_info->wout_roi.w, wout_info->wout_roi.h, wout_info->display_pitch);
				goto exit;
			}
			if (ALIGN_TO(wout_info->display_pitch, 8) != wout_info->display_pitch) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: cmp, ch0 wout0(w%d, h%d), display_pitch %d\n", wout_info->wout_roi.w, wout_info->wout_roi.h, wout_info->display_pitch);
				goto exit;
			}
		} else {
			if (ALIGN_TO(wout_info->display_pitch, wout_info->format == FORMAT_ARGB8888 ? 2 : 4) != wout_info->display_pitch) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: uncmp, ch0 wout0(w%d, h%d), display_pitch %d\n", wout_info->wout_roi.w, wout_info->wout_roi.h, wout_info->display_pitch);
				goto exit;
			}
		}
	}
	if (wout_info->wout_img0_bypass == 1) {
		if ((wout_info->format != FORMAT_YUV420SP) && (wout_info->format != FORMAT_YVU420SP) &&
			(wout_info->format != FORMAT_YUV422SP) && (wout_info->format != FORMAT_YVU422SP)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: ch0_wout0 img0_bypass %d, wout format %d\n", wout_info->wout_img0_bypass, wout_info->format);
			goto exit;
		}
		if ((wout_info->wout_roi.w != cmd->yuv_layer.img_info.dst_roi.w) ||
			(wout_info->wout_roi.h != cmd->yuv_layer.img_info.dst_roi.h)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: must set img0 dst_wxh = ch0 wout0_wxh when set wout_img0_bypass 1.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: ch0_wout0 dst(w%d, h%d), wout(w%d, h%d)\n", cmd->yuv_layer.img_info.dst_roi.w, cmd->yuv_layer.img_info.dst_roi.h, wout_info->wout_roi.w, wout_info->wout_roi.h);
			goto exit;
		}
	}
	return rtn;

exit:
	rtn = -1;
	return rtn;
}

static int vppu_check_ch0_wout1_cfg(vppu_cmd_t *cmd)
{
	int rtn = 0;
	vppu_wout_info_t *wout_info = NULL;

	if (cmd == NULL) {
		d_printk(DBG_INF_ERR, "vppu_check_ch0_wout1_cfg fail: cmd %p !\n", cmd);
		return -1;
	}
	wout_info = &cmd->ch0_wout1_info;

	d_printk(DBG_INF_DEBUG2, "vppu_check_ch0_wout1_cfg\n");
	if ((wout_info->format == FORMAT_YUV420SP) || (wout_info->format == FORMAT_YVU420SP) ||
		(wout_info->format == FORMAT_YUV422SP) || (wout_info->format == FORMAT_YVU422SP)) {
		if ((wout_info->wout_img_addr == 0) || (wout_info->wout_uv_img_addr == 0) ||
			(((wout_info->wout_img_addr) & (0x7)) != 0) || (((wout_info->wout_uv_img_addr) & (0x7)) != 0)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: image addr need align 8byte.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout1, yuv, wout_img_addr 0x%x, wout_uv_img_addr 0x%x\n", wout_info->wout_img_addr, wout_info->wout_uv_img_addr);
			goto exit;
		}
	} else {
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout1 not support format %d\n", wout_info->format);
		goto exit;
	}
	if ((wout_info->wout_roi.w == 0) || (wout_info->wout_roi.h == 0) || (wout_info->display_pitch == 0)) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout1(w%d, h%d), display_pitch %d\n", wout_info->wout_roi.w, wout_info->wout_roi.h, wout_info->display_pitch);
		goto exit;
	}
	if ((wout_info->wout_roi.w > VPPU_YUVSC1_MAX_WIDTH) || (wout_info->wout_roi.w > wout_info->display_pitch)) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout1(w%d, h%d), display_pitch %d\n", wout_info->wout_roi.w, wout_info->wout_roi.h, wout_info->display_pitch);
		d_printk(DBG_INF_ERR, "ERR vppuparam: sc1_max_width %d\n", VPPU_YUVSC1_MAX_WIDTH);
		goto exit;
	}
	if (ALIGN_TO(wout_info->display_pitch, 8) != wout_info->display_pitch) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout1, yuv, display_pitch need align 8.\n");
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout1, yuv, wout1(w%d, h%d), display_pitch %d\n", wout_info->wout_roi.w, wout_info->wout_roi.h, wout_info->display_pitch);
		goto exit;
	}
	if (wout_info->wout_fbc_en != 0) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: only support ARGB compress.\n");
		goto exit;
	}
	if ((cmd->yuv_layer.img_info.src_roi.w == 0) || (cmd->yuv_layer.img_info.src_roi.h == 0)) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: img0 src(w%d, h%d)\n", cmd->yuv_layer.img_info.src_roi.w, cmd->yuv_layer.img_info.src_roi.h);
		goto exit;
	}
	if (cmd->yuv_layer.img_info.src_roi.w <= wout_info->wout_roi.w) {
		if (cmd->yuv_layer.img_info.img0_deci_en) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: must set img0_deci_en 0 when scalar up.\n");
			goto path1_exit;
		}
		if ((wout_info->wout_roi.w > (cmd->yuv_layer.img_info.src_roi.w * 4)) || (wout_info->wout_roi.h > (cmd->yuv_layer.img_info.src_roi.h * 4))) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: scalar capacity exceeded.\n");
			goto path1_exit;
		}
	} else {
		if ((cmd->yuv_layer.img_info.src_roi.w > (wout_info->wout_roi.w * 4)) || (cmd->yuv_layer.img_info.src_roi.h > (wout_info->wout_roi.h * 4))) {
			if (cmd->yuv_layer.img_info.img0_deci_en) {
				if (cmd->yuv_layer.img_info.img0_deci_en == 0) {
					if ((cmd->yuv_layer.img_info.src_roi.w > (wout_info->wout_roi.w * 8)) || (cmd->yuv_layer.img_info.src_roi.h > (wout_info->wout_roi.h * 8))) {
						d_printk(DBG_INF_ERR, "ERR vppuparam: scalar capacity exceeded.\n");
						goto path1_exit;
					}
				}
				if (cmd->yuv_layer.img_info.img0_deci_en == 1) {
					if (((cmd->yuv_layer.img_info.src_roi.w > (wout_info->wout_roi.w * 16)) || (cmd->yuv_layer.img_info.src_roi.h > (wout_info->wout_roi.h * 16))) ||
						((cmd->yuv_layer.img_info.src_roi.w < (wout_info->wout_roi.w * 8)) && (cmd->yuv_layer.img_info.src_roi.h < (wout_info->wout_roi.h * 8)))) {
						d_printk(DBG_INF_ERR, "ERR vppuparam: scalar capacity exceeded.\n");
						goto path1_exit;
					}
				}
				if (cmd->yuv_layer.img_info.img0_deci_en == 2) {
					if (((cmd->yuv_layer.img_info.src_roi.w > (wout_info->wout_roi.w * 32)) || (cmd->yuv_layer.img_info.src_roi.h > (wout_info->wout_roi.h * 32))) ||
						((cmd->yuv_layer.img_info.src_roi.w < (wout_info->wout_roi.w * 16)) && (cmd->yuv_layer.img_info.src_roi.h < (wout_info->wout_roi.h * 16)))) {
						d_printk(DBG_INF_ERR, "ERR vppuparam: scalar capacity exceeded.\n");
						goto path1_exit;
					}
				}
				if (cmd->yuv_layer.img_info.img0_deci_en == 3) {
					if (((cmd->yuv_layer.img_info.src_roi.w > (wout_info->wout_roi.w * 64)) || (cmd->yuv_layer.img_info.src_roi.h > (wout_info->wout_roi.h * 64))) ||
						((cmd->yuv_layer.img_info.src_roi.w < (wout_info->wout_roi.w * 32)) && (cmd->yuv_layer.img_info.src_roi.h < (wout_info->wout_roi.h * 32)))) {
						d_printk(DBG_INF_ERR, "ERR vppuparam: scalar capacity exceeded.\n");
						goto path1_exit;
					}
				}
			} else {
				d_printk(DBG_INF_ERR, "ERR vppuparam: scalar capacity exceeded.\n");
				goto path1_exit;
			}
		} else {
			if (cmd->yuv_layer.img_info.img0_deci_en) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: Not need set img0_deci_en 1.\n");
				goto path1_exit;
			}
		}
	}
	return rtn;

path1_exit:
	d_printk(DBG_INF_ERR, "ERR vppuparam: img0_deci_en: %d, img0_deci_mode: %d\n", cmd->yuv_layer.img_info.img0_deci_en, cmd->yuv_layer.img_info.img0_deci_mode);
	d_printk(DBG_INF_ERR, "ERR vppuparam: path1 src(w%d, h%d), wout(w%d, h%d)\n",
		cmd->yuv_layer.img_info.src_roi.w, cmd->yuv_layer.img_info.src_roi.h, wout_info->wout_roi.w, wout_info->wout_roi.h);
exit:
	rtn = -1;
	return rtn;
}

static int vppu_check_ch0_wout2_cfg(vppu_cmd_t *cmd)
{
	int rtn = 0;
	vppu_wout_info_t *wout_info = NULL;

	if (cmd == NULL) {
		d_printk(DBG_INF_ERR, "vppu_check_ch0_wout2_cfg fail: cmd %p !\n", cmd);
		return -1;
	}
	wout_info = &cmd->ch0_wout2_info;

	d_printk(DBG_INF_DEBUG2, "vppu_check_ch0_wout2_cfg\n");
	if ((wout_info->format == FORMAT_YUV420SP) || (wout_info->format == FORMAT_YVU420SP) ||
		(wout_info->format == FORMAT_YUV422SP) || (wout_info->format == FORMAT_YVU422SP)) {
		if ((wout_info->wout_img_addr == 0) || (wout_info->wout_uv_img_addr == 0) ||
			(((wout_info->wout_img_addr) & (0x7)) != 0) || (((wout_info->wout_uv_img_addr) & (0x7)) != 0)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: image addr need align 8byte.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout2, yuv, wout_img_addr 0x%x, wout_uv_img_addr 0x%x\n", wout_info->wout_img_addr, wout_info->wout_uv_img_addr);
			goto exit;
		}
	} else {
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout2 not support format %d\n", wout_info->format);
		goto exit;
	}
	if ((wout_info->wout_roi.w == 0) || (wout_info->wout_roi.h == 0) || (wout_info->display_pitch == 0)) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout2(w%d, h%d), display_pitch %d\n", wout_info->wout_roi.w, wout_info->wout_roi.h, wout_info->display_pitch);
		goto exit;
	}
	if ((wout_info->wout_roi.w > VPPU_WOUT_MAX_WIDTH) || (wout_info->wout_roi.w > wout_info->display_pitch)) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout2(w%d, h%d), display_pitch %d\n", wout_info->wout_roi.w, wout_info->wout_roi.h, wout_info->display_pitch);
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout2, wout_max_width %d\n", VPPU_WOUT_MAX_WIDTH);
		goto exit;
	}
	if (ALIGN_TO(wout_info->display_pitch, 8) != wout_info->display_pitch) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout2, yuv, display_pitch need align 8.\n");
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch0 wout2, yuv, wout2(w%d, h%d), display_pitch %d\n", wout_info->wout_roi.w, wout_info->wout_roi.h, wout_info->display_pitch);
		goto exit;
	}
	if (wout_info->wout_fbc_en != 0) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: only support ARGB compress.\n");
		goto exit;
	}
	if ((cmd->yuv_layer.img_info.format == FORMAT_YUV420SP) || (cmd->yuv_layer.img_info.format == FORMAT_YVU420SP)) {
		if ((wout_info->format != FORMAT_YUV420SP) && (wout_info->format != FORMAT_YVU420SP)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: img0 format %d, wout2 format %d\n", cmd->yuv_layer.img_info.format, wout_info->format);
			goto exit;
		}
	}
	if ((cmd->yuv_layer.img_info.src_roi.w == 0) || (cmd->yuv_layer.img_info.src_roi.h == 0)) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: img0 src(w%d, h%d)\n", cmd->yuv_layer.img_info.src_roi.w, cmd->yuv_layer.img_info.src_roi.h);
		goto exit;
	}
	if (cmd->yuv_layer.img_info.img0_deci_en) {
		if (cmd->yuv_layer.img_info.img0_deci_en == 0) {
			if ((cmd->yuv_layer.img_info.src_roi.w != (wout_info->wout_roi.w * 2)) ||
				(cmd->yuv_layer.img_info.src_roi.h != (wout_info->wout_roi.h * 2))) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: The deci size must be the same as the wout size.\n");
				goto path2_exit;
			}
		}
		if (cmd->yuv_layer.img_info.img0_deci_en == 1) {
			if ((cmd->yuv_layer.img_info.src_roi.w != (wout_info->wout_roi.w * 4)) ||
				(cmd->yuv_layer.img_info.src_roi.h != (wout_info->wout_roi.h * 4))) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: The deci size must be the same as the wout size.\n");
				goto path2_exit;
			}
		}
		if (cmd->yuv_layer.img_info.img0_deci_en == 2) {
			if ((cmd->yuv_layer.img_info.src_roi.w != (wout_info->wout_roi.w * 8)) ||
				(cmd->yuv_layer.img_info.src_roi.h != (wout_info->wout_roi.h * 8))) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: The deci size must be the same as the wout size.\n");
				goto path2_exit;
			}
		}
		if (cmd->yuv_layer.img_info.img0_deci_en == 3) {
			if ((cmd->yuv_layer.img_info.src_roi.w != (wout_info->wout_roi.w * 16)) ||
				(cmd->yuv_layer.img_info.src_roi.h != (wout_info->wout_roi.h * 16))) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: The deci size must be the same as the wout size.\n");
				goto path2_exit;
			}
		}
	} else {
		if ((cmd->yuv_layer.img_info.src_roi.w != wout_info->wout_roi.w) ||
			(cmd->yuv_layer.img_info.src_roi.h != wout_info->wout_roi.h)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: The src size must be the same as the wout size.\n");
			goto path2_exit;
		}
	}
	return rtn;

path2_exit:
	d_printk(DBG_INF_ERR, "ERR vppuparam: img0_deci_en: %d, img0_deci_mode: %d\n", cmd->yuv_layer.img_info.img0_deci_en, cmd->yuv_layer.img_info.img0_deci_mode);
	d_printk(DBG_INF_ERR, "ERR vppuparam: path2 src(w%d, h%d), wout(w%d, h%d)\n",
		cmd->yuv_layer.img_info.src_roi.w, cmd->yuv_layer.img_info.src_roi.h, wout_info->wout_roi.w, wout_info->wout_roi.h);
exit:
	rtn = -1;
	return rtn;
}

static int vppu_check_ch1_wout0_cfg(g2d_cmd_t *cmd)
{
	int rtn = 0;
	vppu_wout_info_t *wout_info = NULL;

	if (cmd == NULL) {
		d_printk(DBG_INF_ERR, "vppu_check_ch1_wout0_cfg fail: cmd %p !\n", cmd);
		return -1;
	}
	wout_info = &cmd->ch1_wout0_info;

	d_printk(DBG_INF_DEBUG2, "vppu_check_ch1_wout0_cfg\n");
	if ((wout_info->format == FORMAT_ARGB8888) || (wout_info->format == FORMAT_RGBA8888) ||
		(wout_info->format == FORMAT_ABGR8888) || (wout_info->format == FORMAT_BGRA8888) ||
		(wout_info->format == FORMAT_ARGB4444) || (wout_info->format == FORMAT_GBAR4444) ||
		(wout_info->format == FORMAT_ARGB1555) || (wout_info->format == FORMAT_GBAR1555)) {
		if ((wout_info->wout_img_addr == 0) || (((wout_info->wout_img_addr) & (0x7)) != 0)) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: image addr need align 8byte.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: ch1 wout0, rgb, wout_img_addr 0x%x\n", wout_info->wout_img_addr);
			goto exit;
		}
	} else {
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch1 wout0 not support format %d\n", wout_info->format);
		goto exit;
	}
	if ((wout_info->wout_roi.w == 0) || (wout_info->wout_roi.h == 0) || (wout_info->display_pitch == 0)) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch1 wout0(w%d, h%d), display_pitch %d\n", wout_info->wout_roi.w, wout_info->wout_roi.h, wout_info->display_pitch);
		goto exit;
	}
	if ((wout_info->wout_roi.w > VPPU_WOUT_MAX_WIDTH) || (wout_info->wout_roi.w > wout_info->display_pitch)) {
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch1 wout0(w%d, h%d), display_pitch %d\n", wout_info->wout_roi.w, wout_info->wout_roi.h, wout_info->display_pitch);
		d_printk(DBG_INF_ERR, "ERR vppuparam: ch1 wout0, wout_max_width %d\n", VPPU_WOUT_MAX_WIDTH);
		goto exit;
	}
	if (wout_info->wout_fbc_en == 1) {
		if (wout_info->wout_roi.w != wout_info->display_pitch) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: must set wout_roi.w = display_pitch when set wout_fbc_en 1.\n");
			d_printk(DBG_INF_ERR, "ERR vppuparam: ch1 wout0(w%d, h%d), display_pitch %d\n", wout_info->wout_roi.w, wout_info->wout_roi.h, wout_info->display_pitch);
			goto exit;
		}
		if (ALIGN_TO(wout_info->display_pitch, 8) != wout_info->display_pitch) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: cmp, ch1 wout0(w%d, h%d), display_pitch %d\n", wout_info->wout_roi.w, wout_info->wout_roi.h, wout_info->display_pitch);
			goto exit;
		}
	} else {
		if (ALIGN_TO(wout_info->display_pitch, wout_info->format == FORMAT_ARGB8888 ? 2 : 4) != wout_info->display_pitch) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: uncmp, ch1 wout0(w%d, h%d), display_pitch %d\n", wout_info->wout_roi.w, wout_info->wout_roi.h, wout_info->display_pitch);
			goto exit;
		}
	}
	if (cmd->ch1_rgbsc_info.rgbsc_en) {
		if (cmd->ch1_rgbsc_info.rgbsc_after_blending == 1) {
			if (cmd->ch1_rgbsc_info.rgb_in_w > VPPU_WOUT_MAX_WIDTH) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: ch1 wout_max_width %d\n", VPPU_WOUT_MAX_WIDTH);
				goto rgbsc_exit;
			}
			if (wout_info->wout_roi.w > VPPU_CH1_RGBSC_MAX_WIDTH) {
				d_printk(DBG_INF_ERR, "ERR vppuparam: ch1 rgbsc_max_width %d\n", VPPU_CH1_RGBSC_MAX_WIDTH);
				goto rgbsc_exit;
			}
			if (cmd->workmode.layer1_eb) {
				rtn = vppu_check_roi(&cmd->argb_layer_osd1.img_info.src_roi, cmd->ch1_rgbsc_info.rgb_in_w, cmd->ch1_rgbsc_info.rgb_in_h);
				if (rtn) {
					d_printk(DBG_INF_ERR, "ERR vppuparam: osd1 src_roi(%d, %d, %d, %d)\n",
						cmd->argb_layer_osd1.img_info.src_roi.x, cmd->argb_layer_osd1.img_info.src_roi.y,
						cmd->argb_layer_osd1.img_info.src_roi.w, cmd->argb_layer_osd1.img_info.src_roi.h);
					goto rgbsc_exit;
				}
			}
			if (cmd->workmode.layer2_eb) {
				rtn = vppu_check_roi(&cmd->argb_layer_osd2.img_info.src_roi, cmd->ch1_rgbsc_info.rgb_in_w, cmd->ch1_rgbsc_info.rgb_in_h);
				if (rtn) {
					d_printk(DBG_INF_ERR, "ERR vppuparam: osd2 src_roi(%d, %d, %d, %d)\n",
						cmd->argb_layer_osd2.img_info.src_roi.x, cmd->argb_layer_osd2.img_info.src_roi.y,
						cmd->argb_layer_osd2.img_info.src_roi.w, cmd->argb_layer_osd2.img_info.src_roi.h);
					goto rgbsc_exit;
				}
			}
			if (cmd->ch1_rgbsc_info.rgb_in_w <= wout_info->wout_roi.w) {
				if ((wout_info->wout_roi.w > (cmd->ch1_rgbsc_info.rgb_in_w * 4)) || (wout_info->wout_roi.h > (cmd->ch1_rgbsc_info.rgb_in_h * 4))) {
					d_printk(DBG_INF_ERR, "ERR vppuparam: scalar capacity exceeded.\n");
					goto rgbsc_exit;
				}
			} else {
				if ((cmd->ch1_rgbsc_info.rgb_in_w > (wout_info->wout_roi.w * 4)) || (cmd->ch1_rgbsc_info.rgb_in_h > (wout_info->wout_roi.h * 4))) {
					d_printk(DBG_INF_ERR, "ERR vppuparam: scalar capacity exceeded.\n");
					goto rgbsc_exit;
				}
			}
		}
	}
	if (cmd->ch1_rgbsc_info.filter_level != FILTER_LEVEL_NONE) {
		if (cmd->ch1_rgbsc_info.scalar_mode != SCALAR_MODE_FILTER) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: must set SCALAR_MODE_FILTER when filter_level.\n");
			goto rgbsc_exit;
		}
		if (cmd->ch1_rgbsc_info.rgbsc_en == 0) {
			d_printk(DBG_INF_ERR, "ERR vppuparam: must set rgbsc_en 1 when filter_level.\n");
			goto rgbsc_exit;
		} else {
			if (cmd->ch1_rgbsc_info.rgbsc_after_blending == 0) {
				if (cmd->argb_layer_osd1.img_info.src_roi.w != cmd->argb_layer_osd1.img_info.dst_roi.w) {
					d_printk(DBG_INF_ERR, "ERR vppuparam: Don't scalar when filter_level.\n");
					goto rgbsc_exit;
				}
			} else {
				if (cmd->ch1_rgbsc_info.rgb_in_w != cmd->ch1_wout0_info.wout_roi.w) {
					d_printk(DBG_INF_ERR, "ERR vppuparam: Don't scalar when filter_level.\n");
					goto rgbsc_exit;
				}
			}
		}
	}
	return rtn;

rgbsc_exit:
	d_printk(DBG_INF_ERR, "ERR vppuparam: ch1 rgbsc_en %d, rgbsc_after_blending %d\n", cmd->ch1_rgbsc_info.rgbsc_en, cmd->ch1_rgbsc_info.rgbsc_after_blending);
	d_printk(DBG_INF_ERR, "ERR vppuparam: ch1 scalar_mode %d, filter_level %d\n", cmd->ch1_rgbsc_info.scalar_mode, cmd->ch1_rgbsc_info.filter_level);
	d_printk(DBG_INF_ERR, "ERR vppuparam: ch1 rgbsc_in(w%d, h%d), wout(w%d, h%d)\n",
		cmd->ch1_rgbsc_info.rgb_in_w, cmd->ch1_rgbsc_info.rgb_in_h, wout_info->wout_roi.w, wout_info->wout_roi.h);
exit:
	rtn = -1;
	return rtn;
}

int vppu_check_ch0_cfg_data(vppu_cmd_t *cmd)
{
	int rtn = 0;
	uint8_t img0_en = 0, img1_en = 0, osd0_en = 0;

	if (cmd == NULL) {
		d_printk(DBG_INF_ERR, "vppu_check_ch0_cfg_data fail: cmd %p !\n", cmd);
		return -1;
	}

	if ((cmd->workmode.layer1_eb == 0) && (cmd->workmode.layer2_eb == 0)) {
		d_printk(DBG_INF_ERR, "only background !\n");
	}

	if (cmd->workmode.layer1_eb == 1) {
		d_printk(DBG_INF_DEBUG2, "img0 enable\n");
		img0_en = 1;
	}
	if (cmd->workmode.layer2_eb == 1) {
		if (cmd->workmode.layer2_is_img1 == 1) {
			d_printk(DBG_INF_DEBUG2, "img1 enable\n");
			img1_en = 1;
		}
		if (cmd->workmode.layer2_is_img1 == 0) {
			d_printk(DBG_INF_DEBUG2, "osd0 enable\n");
			osd0_en = 1;
		}
	}

	if (img0_en) {
		d_printk(DBG_INF_DEBUG2, "img0 layer cfg\n");
		rtn = vppu_check_img0_cfg(cmd);
		if (rtn) {
			d_printk(DBG_INF_ERR, "img0 cfg param error\n");
			goto exit;
		}
	}
	if (img1_en) {
		d_printk(DBG_INF_DEBUG2, "img1 layer cfg\n");
		rtn = vppu_check_img1_cfg(cmd);
		if (rtn) {
			d_printk(DBG_INF_ERR, "img1 cfg param error\n");
			goto exit;
		}
	}
	if (osd0_en) {
		d_printk(DBG_INF_DEBUG2, "osd0 layer cfg\n");
		rtn = vppu_check_osd0_cfg(cmd);
		if (rtn) {
			d_printk(DBG_INF_ERR, "osd0 cfg param error\n");
			goto exit;
		}
	}

	d_printk(DBG_INF_DEBUG2, "ch0 wout0 cfg\n");
	rtn = vppu_check_ch0_wout0_cfg(cmd);
	if (rtn) {
		d_printk(DBG_INF_ERR, "ch0 wout0 cfg param error\n");
		goto exit;
	}
	if (cmd->workmode.ch0_wout1_eb) {
		d_printk(DBG_INF_DEBUG2, "ch0 wout1 cfg\n");
		rtn = vppu_check_ch0_wout1_cfg(cmd);
		if (rtn) {
			d_printk(DBG_INF_ERR, "ch0 wout1 cfg param error\n");
			goto exit;
		}
	}
	if (cmd->workmode.ch0_wout2_eb) {
		d_printk(DBG_INF_DEBUG2, "ch0 wout2 cfg\n");
		rtn = vppu_check_ch0_wout2_cfg(cmd);
		if (rtn) {
			d_printk(DBG_INF_ERR, "ch0 wout2 cfg param error\n");
			goto exit;
		}
	}
	return rtn;

exit:
	rtn = -1;
	return rtn;
}

int vppu_check_ch1_cfg_data(g2d_cmd_t *cmd)
{
	int rtn = 0;
	uint8_t osd1_en = 0, osd2_en = 0;

	if (cmd == NULL) {
		d_printk(DBG_INF_ERR, "vppu_check_ch1_cfg_data fail: cmd %p !\n", cmd);
		return -1;
	}

	if ((cmd->workmode.layer1_eb == 0) && (cmd->workmode.layer2_eb == 0)) {
		d_printk(DBG_INF_ERR, "only background !\n");
	}

	if (cmd->workmode.layer1_eb == 1) {
		d_printk(DBG_INF_DEBUG2, "osd1 enable\n");
		osd1_en = 1;
	}
	if (cmd->workmode.layer2_eb == 1) {
		d_printk(DBG_INF_DEBUG2, "osd2 enable\n");
		osd2_en = 1;
	}

	if (osd1_en) {
		d_printk(DBG_INF_DEBUG2, "osd1 layer cfg\n");
		rtn = vppu_check_osd1_cfg(cmd);
		if (rtn) {
			d_printk(DBG_INF_ERR, "osd1 cfg param error\n");
			goto exit;
		}
	}
	if (osd2_en) {
		d_printk(DBG_INF_DEBUG2, "osd2 layer cfg\n");
		rtn = vppu_check_osd2_cfg(cmd);
		if (rtn) {
			d_printk(DBG_INF_ERR, "osd2 cfg param error\n");
			goto exit;
		}
	}

	d_printk(DBG_INF_DEBUG2, "ch1 wout0 cfg\n");
	rtn = vppu_check_ch1_wout0_cfg(cmd);
	if (rtn) {
		d_printk(DBG_INF_ERR, "ch1 wout0 cfg param error\n");
		goto exit;
	}
	return rtn;

exit:
	rtn = -1;
	return rtn;
}

int vppu_set_ch0_param(void *param, uint32_t cmdptr, uint32_t param_type)
{
	int rtn = 0;
	vppu_cmdset_t *cmdset = (vppu_cmdset_t *)param;

	if (cmdset == NULL) {
		d_printk(DBG_INF_ERR, "vppu_set_ch0_param fail: cmdset %p !\n", cmdset);
		return -1;
	}

	d_printk(DBG_INF_DEBUG2, "vppu_set_ch0_param\n");
	if (param_type == 0) {
		vppu_ch0_cfg_register_write(&cmdset->vppucmd);
	} else {
		vppu_ch0_cmd_register_write(&cmdset->vppucmd, cmdptr);
	}

	return rtn;
}

int vppu_set_ch1_param(void *param, uint32_t cmdptr, uint32_t param_type)
{
	int rtn = 0;
	g2d_cmdset_t *cmdset = (g2d_cmdset_t *)param;

	if (cmdset == NULL) {
		d_printk(DBG_INF_ERR, "vppu_set_ch1_param fail: cmdset %p !\n", cmdset);
		return -1;
	}

	d_printk(DBG_INF_DEBUG2, "vppu_set_ch1_param\n");
	if (param_type == 0) {
		vppu_ch1_cfg_register_write(&cmdset->g2dcmd);
	} else {
		vppu_ch1_cmd_register_write(&cmdset->g2dcmd, cmdptr);
	}

	return rtn;
}

int vppu_proc(uint8_t chn_id, uint8_t cmd_num, uint32_t cmdbase)
{
	int rtn = 0;

	if (cmdbase == 0) {
		d_printk(DBG_INF_ERR, "vppu_proc fail: cmdbase 0x%x !\n", cmdbase);
		return -1;
	}

	d_printk(DBG_INF_DEBUG2, "vppu_proc: cmd_num %d, cmdbase 0x%x\n", cmd_num, cmdbase);
	vppu_chn_cfg_write(chn_id, cmd_num);
	vppu_chn_cmd_ptr_write(chn_id, cmdbase);
	vppu_chn_start_write(chn_id);
	d_printk(DBG_INF_DEBUG2, "vppu_proc done\n");

	return rtn;
}

