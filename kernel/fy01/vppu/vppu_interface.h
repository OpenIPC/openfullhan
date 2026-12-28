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

#ifndef __VPPU_INTERFACE_H__
#define __VPPU_INTERFACE_H__

#include "mc_vppu.h"

#define VPPU_REG_CHECK		0

#define PROJECT_NUM			2

#define JOB_NUM				32
#define PROC_NUM			32

#define G2D_RESIZE_ALIGN_BASE	32 //64, 32, 16, 8

typedef enum {
	ERR_NULL_PTR = 1,
	ERR_INVALID_PARA,
	ERR_JOB_OUTNUM,
	ERR_JOB_TIMEOUT,
	ERR_OPEN_FAILED,
	ERR_INVALID_JOBID,
	ERR_UNSUPPORTED,
	ERR_NO_MEM,
	ERR_TYPE_MAX,
} vppu_errtype_e;

typedef enum {
	PROJECT_TYPE_TDE = 0,//priority low
	PROJECT_TYPE_VGS,//priority high
	PROJECT_TYPE_MAX,
} vppu_project_e;

typedef enum {
	FORMAT_YUV420SP = 0,
	FORMAT_YVU420SP,
	FORMAT_YUV422SP,
	FORMAT_YVU422SP,
	FORMAT_ARGB8888,
	FORMAT_RGBA8888,
	FORMAT_ABGR8888,
	FORMAT_BGRA8888,
	FORMAT_ARGB4444,
	FORMAT_GBAR4444,
	FORMAT_ARGB1555,
	FORMAT_GBAR1555,
	FORMAT_MAX,
} img_format_e;

typedef enum {
	MIRROR_NONE = 0,
	MIRROR_HOR,
	MIRROR_VER,
	MIRROR_BOTH,
	MIRROR_MAX,
} vppu_mirror_e;

typedef enum {
	MATRIX_BT601 = 0,
	MATRIX_BT709,
	MATRIX_BT2020,
	MATRIX_MAX,
} vppu_matrix_e;

typedef enum {
	SCALAR_MODE_FILTER = 0,
	SCALAR_MODE_LINEAR,
	SCALAR_MODE_MINPROX,
	SCALAR_MODE_MAX,
} scalar_mode_e;

typedef enum {
	FILTER_LEVEL_NONE = 0,
	FILTER_LEVEL1,
	FILTER_LEVEL2,
	FILTER_LEVEL3,
	FILTER_LEVEL_MAX,
} filter_level_e;

typedef struct {
	uint16_t x;
	uint16_t y;
} img_point_t;

typedef struct {
	uint16_t w;
	uint16_t h;
} img_size_t;

typedef struct {
	uint16_t x;
	uint16_t y;
	uint16_t w;
	uint16_t h;
} img_roi_t;

typedef struct {
	uint8_t y;
	uint8_t u;
	uint8_t v;
} vppu_yuv_t;

typedef struct {
	uint8_t r;
	uint8_t g;
	uint8_t b;
} vppu_rgb_t;

typedef struct {
	uint8_t valid;
	uint8_t mode;
} vppu_mirror_t;

typedef struct {
	uint8_t valid;
	uint8_t mode;
} vppu_matrix_t;

typedef struct {
	uint8_t valid;
	uint8_t bg_alpha;
	vppu_rgb_t bg_info;
} vppu_background_t;

typedef struct {
	uint8_t rim_en;
	uint8_t rim_color_sel;
	/*Only support set 2pixel & 4pixel when the ch0 wout0 format is YUV type.*/
	uint8_t rim_width;//0: 1pixel; 1: 2pixel; 2: 3pixel; 3: 4pixel;
	vppu_yuv_t color[2];
} vppu_rim_info_t;

typedef struct {
	uint8_t clip_en;
	uint8_t clip_mode;
	uint8_t yrgb_clip_low;
	uint8_t yrgb_clip_high;
	uint8_t uv_clip_low;
	uint8_t uv_clip_high;
} vppu_clip_info_t;

typedef struct {
	uint8_t valid;
	uint8_t huesinvalue;
	uint8_t sighuesin;
	uint8_t huecosvalue;
	uint8_t sighuecos;
	uint8_t sharpthr[2];
	uint8_t sharpk[2];
	uint8_t contrastslope;
	int8_t contrastoffset;
	int8_t brightness;
	uint16_t satvxcontrs;
} vppu_cm_info_t;

typedef struct {
	int16_t hor_y[16][8];
	int16_t hor_c[16][4];
	int16_t vert_y[16][4];
	int16_t vert_c[16][4];
} vppu_scaling_coef_t;

typedef struct {
	uint8_t format;
	/*is cmp type*/
	uint8_t img0_fbc_en;
	img_size_t img_size;
	img_roi_t src_roi;
	uint16_t src_pitch;
	img_roi_t dst_roi;
	/*Set img0_scalar_en 1 when set deci_en 1.*/
	uint8_t img0_deci_en;
	uint8_t img0_deci_mode;
	/*Set img0_scalar_en 1 when hor_scalar or ver_scalar operation.*/
	/*Set img0_scalar_en 1 when the format is YUV420.*/
	uint8_t img0_scalar_en;
	uint8_t scalar0_mode;
	uint8_t scalar1_mode;
	uint8_t glb_alpha;
	/*uint8_t uv_order;*/
	vppu_rim_info_t img0_rim_info;
	vppu_cm_info_t img0_cm_info;
} vppu_yuv_info_t;

typedef struct {
	vppu_yuv_info_t img_info;
	uint32_t y_img_addr;
	uint32_t uv_img_addr;
	/*img0 yuv420 cf10*/
	uint32_t y_ot_img_addr;
	/*img0 yuv420 cf10*/
	uint32_t uv_ot_img_addr;
} vppu_yuv_layer_t;

typedef struct {
	uint8_t format;
	/*is cmp type*/
	uint8_t osd_fbc_en;
	img_size_t img_size;
	img_roi_t src_roi;
	uint16_t src_pitch;
	img_roi_t dst_roi;
	/*Only argb8888 no compressed.*/
	/*uint8_t alpha_order;*/
	/*uint8_t byte_order;*/
	uint8_t glb_alpha;
	uint8_t extend_mode;
	uint8_t alpha0;
	uint8_t alpha1;
	uint8_t premultiplied;
	uint8_t pixel_alpha_en;
	uint8_t pixel_alpha_range;
} vppu_argb_info_t;

typedef struct {
	vppu_argb_info_t img_info;
	uint32_t argb_img_addr;
} vppu_argb_layer_t;

typedef struct {
	uint8_t format;
	/*Only ARGB format.*/
	uint8_t wout_fbc_en;
	img_roi_t wout_roi;
	uint16_t display_pitch;
	/*must wout_blk_size = img_des_size when set wout_img0_bypass 1.*/
	uint8_t wout_img0_bypass;
	/*uint8_t wout_endian;*/
	/*Only argb8888 no compressed when the format is ARGB type.*/
	/*uint8_t alphauv_order;*/
	uint8_t argb1555_thr_state;
	uint8_t argb1555_threshold;
	uint8_t argb1555_compare_mode;
	vppu_matrix_t r2y_matrix_sel;
	vppu_clip_info_t r2y_clip_info;
	vppu_mirror_t mirror_mode;
	uint32_t wout_img_addr;
	uint32_t wout_uv_img_addr;
} vppu_wout_info_t;

typedef struct {
	uint8_t rgbsc_en;
	/*must set rgbsc_after_blending = 0 when the rgbsc_en = 0*/
	uint8_t rgbsc_after_blending;
	/*only rgbsc_after_blending 1*/
	uint16_t rgb_in_w;
	/*only rgbsc_after_blending 1*/
	uint16_t rgb_in_h;
	uint8_t scalar_mode;
	uint8_t filter_level;
	uint8_t sccoef_valid;
	vppu_scaling_coef_t scalercoef;
} vppu_rgbsc_info_t;

typedef struct {
	/*ch0: img0; ch1: osd1*/
	uint8_t layer1_eb;
	/*ch0: img1 or osd0; ch1: osd2*/
	uint8_t layer2_eb;
	/*Only ch0*/
	uint8_t layer2_is_img1;
	/*Only ch0, must set ch0_wout0.*/
	/*must set img0_scalar_en 1 when ch0 wout1 enable*/
	uint8_t ch0_wout1_eb;
	/*Only ch0, must set ch0_wout0.*/
	uint8_t ch0_wout2_eb;
} vppu_workmode_t;

typedef struct {
	vppu_workmode_t workmode;
	vppu_background_t ch0_bk_info;
	vppu_yuv_layer_t yuv_layer;
	vppu_yuv_layer_t yuv1_layer;
	vppu_matrix_t y2r_matrix_sel;
	vppu_argb_layer_t argb_layer_osd0;
	vppu_wout_info_t ch0_wout0_info;
	vppu_wout_info_t ch0_wout1_info;
	vppu_wout_info_t ch0_wout2_info;
	/*img0's filter; without it one of the driver's tables, by scalar0_mode*/
	uint8_t sccoef0_valid;
	vppu_scaling_coef_t scalercoef0;
} vppu_cmd_t;

typedef struct {
	uint8_t project;
	uint32_t job_id;
	vppu_cmd_t vppucmd;
} vppu_cmdset_t;

typedef struct {
	vppu_workmode_t workmode;
	vppu_background_t ch1_bk_info;
	vppu_argb_layer_t argb_layer_osd1;
	vppu_argb_layer_t argb_layer_osd2;
	vppu_wout_info_t ch1_wout0_info;
	vppu_rgbsc_info_t ch1_rgbsc_info;
} g2d_cmd_t;

typedef struct {
	uint8_t project;
	uint32_t job_id;
	g2d_cmd_t g2dcmd;
} g2d_cmdset_t;

typedef struct {
	/*0 copy; 1 fill*/
	uint8_t workmode;
	uint8_t format;
	img_size_t src_size;
	img_roi_t src_roi;
	uint16_t src_pitch;
	img_size_t dst_size;
	img_roi_t dst_roi;
	uint16_t dst_pitch;
	/*fill_data: yuv: y[23:16]; uv[15:0];*/
	/*fill_data: argb8888: [31:0]; argb4444/argb1555: [15:0];*/
	uint32_t fill_data;
	uint32_t srcaddr;
	uint32_t uv_srcaddr;
	uint32_t dstaddr;
	uint32_t uv_dstaddr;
} vdma_cmd_t;

typedef struct {
	uint8_t project;
	uint32_t job_id;
	vdma_cmd_t vdmacmd;
} vdma_cmdset_t;

/*
 * A job is made by the first command added to it, runs its commands one after
 * the other, and ends with vppu_job_run() or vppu_job_cancel(). These return 0
 * or one of vppu_errtype_e.
 */
int vppu_job_add_ch0(const vppu_cmdset_t *cmdset);
int vppu_job_add_ch1(const g2d_cmdset_t *cmdset);
int vppu_job_add_vdma(const vdma_cmdset_t *cmdset);
/*Waits for the job's end. hw_time: us that the last command took*/
int vppu_job_run(uint32_t job_id, uint64_t *hw_time);
int vppu_job_cancel(uint32_t job_id);
int vppu_job_wait_all(uint8_t project);

/*A job that belongs to an open file is cancelled when that closes*/
void vppu_job_set_owner(uint32_t job_id, const void *owner);
void vppu_job_cancel_owner(const void *owner);
bool vppu_job_exists(uint32_t job_id);

struct platform_device;
int vppu_init(struct platform_device *pdev);
void vppu_deinit(void);

#endif /* __VPPU_INTERFACE_H__ */

