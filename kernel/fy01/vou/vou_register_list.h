#ifndef _REGISTER_LIST_H_
#define _REGISTER_LIST_H_

#define GLOBAL_BASE				0x00000000
#define DSD_CHN_BASE				0x00000400
#define DHD_CHN_BASE				0x00001000
#define HTV_ENC_BASE				0x00001F00
#define HTV_ENC_POL_OFFSET			0x10	// bit 0: DE, 1: HSYNC, 2: VSYNC

/*VOU global register offset*/
#define VOU_VERSION_ID_OFFSET			0x00
#define VOU_CHN_CK_EB_OFFSET			0x04	//VOU_CHN_CK_EB_OFFSET
#define DHD_WCHN_CLR_OFFSET				0x08
#define VOU_AXI_CFG_OFFSET				0x10
#define VOU_AXI_STS_OFFSET				0x18

#define ARQOS_LOW_OFFSET				0x20
#define ARQOS_HIGH_OFFSET				0x24
#define ARQOS_THR_LOW_OFFSET			0x28
#define ARQOS_THR_HIGH_OFFSET			0x2c
#define AWQOS_LOW_OFFSET				0x30
#define AWQOS_HIGH_OFFSET				0x34
#define AWQOS_THR_LOW_OFFSET			0x38
#define AWQOS_THR_HIGH_OFFSET			0x3c

/*VOU channel register offset*/
#define CHN_CFG_OFFSET       			0x00
#define IMG_LAYER_CFG_OFFSET 			0x04
#define UPDATE_CTRL_OFFSET   			0x08
#define CHN_WORK_CTRL_OFFSET     		0x0C

#define CHN_INT_STS_OFFSET   			0x10
#define CHN_INT_MASK_OFFSET  			0x14
#define CHN_INT_CLR_OFFSET  			0x18
#define CHN_INT_RAW_OFFSET 				0x1C

#define BG_INFO_YUV_OFFSET   			0x20
#define ACTIVE_INFO_OFFSET   			0x24
#define HBLANK_INFO_OFFSET   			0x28
#define TF_BLANK_INFO_OFFSET 			0x2C
#define BF_BLANK_INFO_OFFSET 			0x30

#define CLIP_INFO_OFFSET     			0x34
#define CHESS_INFO_OFFSET    			0x38
#define BG_INFO_RGB_OFFSET   			0x3C

/* 0x40 ~ 0x5C: color bar information*/
#define COLOR_BAR_INFO0_OFFSET			0x40
#define COLOR_BAR_INFO1_OFFSET			0x44
#define COLOR_BAR_INFO2_OFFSET			0x48
#define COLOR_BAR_INFO3_OFFSET			0x4c
#define COLOR_BAR_INFO4_OFFSET			0x50
#define COLOR_BAR_INFO5_OFFSET			0x54
#define COLOR_BAR_INFO6_OFFSET			0x58
#define COLOR_BAR_INFO7_OFFSET			0x5c

#define CSC_MATRIX_COEFF0_OFFSET		0x60
#define CSC_MATRIX_COEFF1_OFFSET		0x64
#define CSC_MATRIX_COEFF2_OFFSET		0x68
#define CSC_MATRIX_OFFSET_OFFSET		0x6C

#define IMG_RIM_WIDTH_OFFSET      		0x80
#define IMG_RIM_COLOR0_OFFSET     		0x84
#define IMG_RIM_COLOR1_OFFSET     		0x88

#define WBC_CFG_OFFSET               	0x90
#define WBC_Y_BASE_ADDR_OFFSET       	0x94
#define WBC_UV_BASE_ADDR_OFFSET     	0x98
#define WBC_CROP_SRC_START_OFFSET 		0x9c
#define WBC_CROP_DES_SIZE_OFFSET     	0xa0
#define WBC_SCALER_DES_SIZE_OFFSET		0xa4

#define HDMI_CFG_OFFSET					0xB0


/* 0x100 ~ 0x100 + 0x1C: HC ctrl registers*/
#define HC_BASE_OFFSET               	0x100
#define OSD_BASE_OFFSET              	0x120
/* 0x120 ~ 0x120 + 0x1C: OSD ctrl register*/
#define GUI_CTRL_OFFSET              	0x000
#define GUI_ALPHA_PARA_OFFSET        	0x004
#define GUI_SRC_START_OFFSET         	0x008
#define GUI_SRC_SIZE_OFFSET          	0x00C
#define GUI_SRC_PITCH_OFFSET        	0x010
#define GUI_BASE_ADDR_OFFSET         	0x014
#define GUI_DES_START_OFFSET         	0x018

/* 0x140 ~ 0x140 + 0x2C: video imageV1 ctrl registers*/
#define IMG1_OFFSET         			0x140
/* 0x200 ~ 0x200 + 0x3FC: video imageV0 ctrl registers*/
#define IMG0_OFFSET						0x200

/*offset based on IMG0_OFFSET or IMG1_OFFSET*/
#define IMG_BX_CTRL_OFFSET            	0x00
#define IMG_BX_SRC_START_OFFSET       	0x04
#define IMG_BX_SRC_SIZE_OFFSET        	0x08
#define IMG_BX_SRC_PITCH_OFFSET       	0x0C
#define IMG_BX_Y_BASE_ADDR_OFFSET     	0x10
#define IMG_BX_C_BASE_ADDR_OFFSET    	0x14
#define IMG_BX_DES_START_OFFSET       	0x18
#define IMG_BX_DES_SIZE_OFFSET        	0x1C
#define IMG_BX_CM_PARA0_OFFSET        	0x20
#define IMG_BX_CM_PARA1_OFFSET        	0x24
#define IMG_BX_CM_PARA2_OFFSET        	0x28
#define IMG_BX_CM_PARA3_OFFSET        	0x2C
#define IMG_BX_Y_OT_ADDR_OFFSET        	0x30
#define IMG_BX_C_OT_ADDR_OFFSET        	0x34
#define IMG_BX_CTRL_OFFSET_STEP        	0x40


#define FETCH_SC_COEFF_H_Y_TAB_OFFSET   0x600
#define FETCH_SC_COEFF_H_C_TAB_OFFSET   0x700
#define FETCH_SC_COEFF_V_Y_TAB_OFFSET   0x800

#define WBC_SC_COEFF_H_Y_TAB_OFFSET     0xA00
#define WBC_SC_COEFF_H_C_TAB_OFFSET     0xB00
#define WBC_SC_COEFF_V_Y_TAB_OFFSET     0xC00

#define TVE_CLAMP_INFO0_OFFSET			0x0		
#define TVE_CLAMP_INFO1_OFFSET			0x4
#define TVE_CLAMP_INFO2_OFFSET			0x8
#define TVE_CLAMP_INFO3_OFFSET			0xc
#define TVE_SYNC_CFG_OFFSET				0x10
#define TVE_HSYNC_INFO_OFFSET			0x14
#define TVE_VSYNC_INFO0_OFFSET			0x18	
#define TVE_VSYNC_INFO1_OFFSET			0x1c
#define TVE_FIR_CFG_OFFSET				0x4c	
#define DAC_CFG_OFFSET					0x50	

#define VOU_DEBUG1_STATE				0x184

#define CVBS_BASE					0X00000000

#define CVBS_VIDEO_FORMAT_CTRL_OFFSET	0x00
#define CVBS_VIDEO_INPUT_CTRL_OFFSET	0x04
#define CVBS_VIDEO_OUTPUT_CTRL_OFFSET	0x08
#define CVBS_POWER_DOWN_CTRL_OFFSET		0x0C
#define CVBS_SOFT_RESET_CTRL_OFFSET		0x10

#define APB_BASE					0X00000000

#define OFFSET_CKG_CFG 0x0
#define OFFSET_SOFT_RST_CFG 0x14

#endif
