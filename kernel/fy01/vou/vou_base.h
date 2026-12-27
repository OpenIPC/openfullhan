#ifndef _VOU_BASE_H_
#define _VOU_BASE_H_

#include "vou_osal.h"

typedef enum {
	VOU_WBC_SRC_V0 = 0,
	VOU_WBC_SRC_BLENDED_RGB,
	VOU_WBC_SRC_BLENDED_YUV,
} vou_wbc_src_idx_e;

typedef enum {
	VOU_DEV_IDX_DHD = 0,
	VOU_DEV_IDX_DSD = 1,
	VOU_DEV_IDX_NUM,
} vou_dev_idx_e;

typedef enum {
	VOU_SC_IDX_VIDEO = 0,
	VOU_SC_IDX_WBC = 1,
	VOU_SC_IDX_NUM,
} vou_sc_idx_e;

typedef enum {
	VOU_LAYER_V0B00 = 0,
	VOU_LAYER_V0B01,
	VOU_LAYER_V0B02,
	VOU_LAYER_V0B03,
	VOU_LAYER_V0B10,
	VOU_LAYER_V0B11,
	VOU_LAYER_V0B12,
	VOU_LAYER_V0B13,
	VOU_LAYER_V0B20,
	VOU_LAYER_V0B21,
	VOU_LAYER_V0B22,
	VOU_LAYER_V0B23,
	VOU_LAYER_V0B30,
	VOU_LAYER_V0B31,
	VOU_LAYER_V0B32,
	VOU_LAYER_V0B33,
	VOU_LAYER_V0,
	VOU_LAYER_V1,
	VOU_LAYER_OSD,
	VOU_LAYER_HC,
	VOU_LAYER_WBC,
	VOU_LAYER_NUM,
} vou_layer_idx_e;

typedef struct {
	uint16_t x;
	uint16_t y;
	uint16_t w;
	uint16_t h;
} image_roi_t;

typedef struct {
	uint16_t w;
	uint16_t h;
} image_size_t;

typedef struct {
	int16_t x;
	int16_t y;
} image_point_t;

typedef struct {
	uint8_t y;
	uint8_t u;
	uint8_t v;
} image_yuv_t;

typedef struct {
	uint8_t r;
	uint8_t g;
	uint8_t b;
} image_rgb_t;

typedef enum { // from high bits to low bits:
	PIXEL_FORMAT_RGBA8888 = 0,
	PIXEL_FORMAT_ARGB8888,
	PIXEL_FORMAT_ARGB4444,     // argb4444
	PIXEL_FORMAT_ARGB1555,     // argb1555

	PIXEL_FORMAT_ABGR8888,
	PIXEL_FORMAT_BGRA8888,
	PIXEL_FORMAT_ARGB4444_BE,  // GBAR4444
	PIXEL_FORMAT_ARGB1555_BE,  // G3B5 - A1R5G2

	PIXEL_FORMAT_YUV_422SP,
	PIXEL_FORMAT_YVU_422SP,
	PIXEL_FORMAT_YUV_420SP,
	PIXEL_FORMAT_YVU_420SP,

//	PIXEL_FORMAT_JPEG,

	PIXEL_FORMAT_NUM,
} image_pixel_format_e;

typedef enum {
	ARGB_EXTEND_MODE_LSB = 0,
	ARGB_EXTEND_MODE_MSB,
	ARGB_EXTEND_MODE_MSBS,
	ARGB_EXTEND_MODE_0,
} argb_extend_mode_e;

typedef enum {
    VIDEO_FIELD_MODE_FRAME = 0,
    VIDEO_FIELD_MODE_INTERLACED,
    VIDEO_FIELD_MODE_TOP_FIELD,
    VIDEO_FIELD_MODE_BOTTOM_FIELD,
} video_field_mode_e;

typedef struct {
	uint32_t              width;
	uint32_t              height;
	uint32_t              pitch;
	uint32_t              orig_height;
	image_pixel_format_e  format;
	uint8_t               compressed;

	uint32_t              phyAddr[2];
//	void                  *pVirAddr[2];
	uint32_t              headerPhyAddr[2];
//	void                  *pHeaderVirAddr[2];

//	video_field_mode_e    field_mode;
	image_roi_t           roi;

	argb_extend_mode_e    argb_extend_mode;
	uint8_t               argb_pixel_alpha_eb;
	uint8_t               argb_alpha0_mapping;
	uint8_t               argb_alpha1_mapping;
	uint8_t               argb_pixel_alpha_range_255;
	uint8_t               argb_alpha_premultiplied;

//	uint64_t              timestamp;
	uint32_t              uuid;
} image_buffer_t;

#define IMG_UUID_NULL 0

typedef enum {
	HDMI_AUDIO_SAMPLE_RATE_DISABLE = 0,
	HDMI_AUDIO_SAMPLE_RATE_32K,
	HDMI_AUDIO_SAMPLE_RATE_48K,
	HDMI_AUDIO_SAMPLE_RATE_44K1,
} hdmi_audio_sample_rate_e;

typedef enum {
	TEST_MODE_COLOR_BLOCK = 0,
	TEST_MODE_COLOR_BAR = 1,
	TEST_MODE_PURE_COLOR = 2,
	TEST_MODE_CHESS_BOARD = 3,
} test_mode_e;

typedef enum {
	RIM_WIDTH_1PIXEL = 0,
	RIM_WIDTH_2PIXEL = 1,
	RIM_WIDTH_3PIXEL = 2,
	RIM_WIDTH_4PIXEL = 3,
} rim_width_e;

typedef struct {
	rim_width_e width;
	image_yuv_t color[2];
} vou_rim_info_t;

typedef struct {
	image_yuv_t video_yuv;
	image_rgb_t blend_rgb;
} vou_bg_color_t;

typedef struct{
// Y += brightness
    int8_t brightness; // -128~127
// U = (U-128) * uvSatvXContrs / 512 + 128
// V = (V-128) * uvSatvXContrs / 512 + 128
    uint16_t uvSatvXContrs; // 2.9bits
// U = (U-128) * hueCos / 32  - (V-128) * hueSin / 32 + 128
// V = (V-128) * hueCos / 32  - (U-128) * hueSin / 32 + 128
    int8_t hueSin; // -32~32
    int8_t hueCos; // -32~32
// deltaY: Y difference between current pixel and surrounding pixels
// if ( deltaY >= sharpThr[1] )
//     Y = ( Y * 2 + sharpK[1] * deltaY ) / 2
// eles if ( deltaY >= sharpThr[0] )
//     Y = ( Y * 2 + sharpK[0] * deltaY ) / 2
    uint8_t sharpThr[2]; // 0~255
    uint8_t sharpK[2]; // 3.1bits
// Y = yContrastSlope * ( Y - yContrastOffset ) / 16 + yContrastOffset
    int8_t yContrastOffset; // -128~127
    uint8_t yContrastSlope; // 1.4bits
} cm_param_t;

typedef struct {
	uint8_t vga_if_eb;
	uint8_t hdmi_if_eb;
	uint8_t cvbs_if_eb;
} vou_intf_eb_t;

typedef int (*image_release_cb)(vou_dev_idx_e devId, vou_layer_idx_e layerId, uint32_t uuid, void *priv_data);
typedef int (*display_vsync_cb)(vou_dev_idx_e devId, uint32_t updated[VOU_LAYER_NUM], void *priv_data);

#endif
