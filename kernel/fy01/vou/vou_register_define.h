#ifndef _VOU_REGISTER_DEFINE_H_
#define _VOU_REGISTER_DEFINE_H_

union _vou_u32_tag {
	struct _vou_u32_map {
		volatile unsigned int u32val				:32;
	}mBits ;
	volatile unsigned int dwValue ;
};

union _vou_chn_u1_tag {
	struct _vou_chn_u1_map {
		volatile unsigned int u1val					:1;
	}mbits;
	volatile unsigned int dwvalue;
};

union _VOU_CHN_INT_STS_tag {
	 struct _VOU_CHN_INT_STS_map {
        volatile unsigned int chn_sof				:1;
		volatile unsigned int chn_eof				:1;
		volatile unsigned int chn_underrun			:1;
		volatile unsigned int reg_update_done		:1;
		volatile unsigned int reserved0				:3;
		volatile unsigned int reg_rdy_update_done	:1;
		volatile unsigned int wbc_done				:1;
		volatile unsigned int wbc_overflow			:1;
		volatile unsigned int osd_fbc_err			:1;
		volatile unsigned int cf10_fbc_err			:1;
		volatile unsigned int tt_slice0_err			:1;
		volatile unsigned int tt_slice1_err			:1;
		volatile unsigned int tt_slice2_err			:1;
		volatile unsigned int tt_slice3_err			:1;
		volatile unsigned int img_state_err			:1;
		volatile unsigned int size_violation		:1;
		volatile unsigned int reserved1				:14;
    }mBits ;
    volatile unsigned int dwValue;
};

union _VOU_VERSION_ID_tag {
	 struct _VOU_VERSION_ID_map {
        volatile unsigned int vou_version_id	:8;
		volatile unsigned int reserved0			:24;
    }mBits ;
    volatile unsigned int dwValue ;
}; 

/*global registers*/
union _VOU_CHN_CK_EB_tag {
	 struct _VOU_CHN_CK_EB_map {
        volatile unsigned int dhd_chn_ck_eb	:1;
		volatile unsigned int dsd_chn_ck_eb	:1;
		volatile unsigned int vga_if_eb		:1;
		volatile unsigned int hdmi_if_eb	:1;
		volatile unsigned int reserved0		:28;
    }mBits ;
    volatile unsigned int dwValue;
}; 

union _VOU_AXI_CFG_tag {
	 struct _VOU_AXI_CFG_map {
        volatile unsigned int rch_outstand_cfg	:2;
		volatile unsigned int wch_outstand_cfg	:2;
		volatile unsigned int reserved0			:4;
		volatile unsigned int rch_stop			:1;
		volatile unsigned int wch_stop			:1;
		volatile unsigned int reserved1			:22;
    }mBits ;
    volatile unsigned int dwValue ;
}; 

union _VOU_AXI_STS_tag {
	 struct _VOU_AXI_STS_map {
        volatile unsigned int axi_busy			:1;
		volatile unsigned int axi_rch_busy		:1;
		volatile unsigned int axi_wch_busy		:1;
		volatile unsigned int reserved0			:29;
    }mBits ;
    volatile unsigned int dwValue ;
}; 

//union _\1_tag {\r  struct _\1_map {\r volatile unsigned int reserved0			:32;\r    }mBits ;\r    volatile unsigned int dwValue ;\r};\r

union _ARQOS_LOW_tag {
		 struct _ARQOS_LOW_map {
				volatile unsigned int qos					:4;
				volatile unsigned int reserved0			:28;
	}mBits ;
	volatile unsigned int dwValue ;
};

union _ARQOS_HIGH_tag {
		 struct _ARQOS_HIGH_map {
				volatile unsigned int qos					:4;
				volatile unsigned int reserved0			:28;
	}mBits ;
	volatile unsigned int dwValue ;
};

union _ARQOS_THR_LOW_tag {
		 struct _ARQOS_THR_LOW_map {
				volatile unsigned int threshold			:11;
				volatile unsigned int reserved0			:21;
	}mBits ;
	volatile unsigned int dwValue ;
};

union _ARQOS_THR_HIGH_tag {
		 struct _ARQOS_THR_HIGH_map {
				volatile unsigned int threshold			:11;
				volatile unsigned int reserved0			:21;
	}mBits ;
	volatile unsigned int dwValue ;
};

union _AWQOS_LOW_tag {
		 struct _AWQOS_LOW_map {
				volatile unsigned int qos					:4;
				volatile unsigned int reserved0			:28;
	}mBits ;
	volatile unsigned int dwValue ;
};

union _AWQOS_HIGH_tag {
		 struct _AWQOS_HIGH_map {
				volatile unsigned int qos					:4;
				volatile unsigned int reserved0			:28;
	}mBits ;
	volatile unsigned int dwValue ;
};

union _AWQOS_THR_LOW_tag {
		 struct _AWQOS_THR_LOW_map {
				volatile unsigned int threshold			:11;
				volatile unsigned int reserved0			:21;
	}mBits ;
	volatile unsigned int dwValue ;
};

union _AWQOS_THR_HIGH_tag {
		 struct _AWQOS_THR_HIGH_map {
				volatile unsigned int threshold			:11;
				volatile unsigned int reserved0			:21;
	}mBits ;
	volatile unsigned int dwValue ;
};

union _vou_chn_cfg_tag {
    struct _vou_chn_cfg_map {
        volatile unsigned int Chn_out_type		:1;
        volatile unsigned int Test_mode_eb		:1;
        volatile unsigned int Gray_mode 		:1;
		volatile unsigned int Img0_layer_eb		:1;
        volatile unsigned int OSD_layer_eb		:1;
        volatile unsigned int HC_layer_eb		:1;
        volatile unsigned int Img1_layer_eb		:1;
		volatile unsigned int reserved			:1;
        volatile unsigned int Test_mode			:2;
        volatile unsigned int Layer_sel			:1;
        volatile unsigned int reserved0			:21;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_img_layer_cfg_tag {
    struct _vou_img_layer_map {
        volatile unsigned int v0_b00_eb			:1;
        volatile unsigned int v0_b01_eb			:1;
        volatile unsigned int v0_b02_eb			:1;
        volatile unsigned int v0_b03_eb			:1;
        volatile unsigned int v0_b04_eb			:1;
        volatile unsigned int v0_b05_eb			:1;
        volatile unsigned int v0_b06_eb			:1;
        volatile unsigned int v0_b07_eb			:1;
        volatile unsigned int v0_b08_eb			:1;
        volatile unsigned int v0_b09_eb			:1;
        volatile unsigned int v0_b10_eb			:1;
        volatile unsigned int v0_b11_eb			:1;
        volatile unsigned int v0_b12_eb			:1;
        volatile unsigned int v0_b13_eb			:1;
        volatile unsigned int v0_b14_eb			:1;
        volatile unsigned int v0_b15_eb			:1;
        volatile unsigned int IMG1_Galpha		:8;
        volatile unsigned int IMG0_Galpha		:8;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_update_ctrl_cfg_tag {
    struct _vou_update_ctrl_map {
		volatile unsigned int resverd0			:3;
		volatile unsigned int all_update_rdy	:1;
        volatile unsigned int v0_update_rdy		:1;
        volatile unsigned int osd_update_rdy	:1;
		volatile unsigned int v1_update_rdy		:1;
		volatile unsigned int resverd1			:1;
        volatile unsigned int hc_update_rdy		:1;
        volatile unsigned int tve_update_rdy	:1;
		volatile unsigned int wbc_update_rdy	:1;
        volatile unsigned int other_update_rdy	:1;
		volatile unsigned int reserved2			:4;
        volatile unsigned int v0_b00_update_rdy	:1;
        volatile unsigned int v0_b01_update_rdy	:1;
        volatile unsigned int v0_b02_update_rdy	:1;
        volatile unsigned int v0_b03_update_rdy	:1;
        volatile unsigned int v0_b10_update_rdy	:1;
        volatile unsigned int v0_b11_update_rdy	:1;
        volatile unsigned int v0_b12_update_rdy	:1;
        volatile unsigned int v0_b13_update_rdy	:1;
        volatile unsigned int v0_b20_update_rdy	:1;
        volatile unsigned int v0_b21_update_rdy	:1;
        volatile unsigned int v0_b22_update_rdy	:1;
        volatile unsigned int v0_b23_update_rdy	:1;
        volatile unsigned int v0_b30_update_rdy	:1;
        volatile unsigned int v0_b31_update_rdy	:1;
        volatile unsigned int v0_b32_update_rdy	:1;
        volatile unsigned int v0_b33_update_rdy	:1;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_work_ctrl_cfg_tag {
    struct _vou_work_ctrl_map {
        volatile unsigned int CHN_work_eb		:1;
		volatile unsigned int reserved0			:7;
        volatile unsigned int force_update_mode	:1;
        volatile unsigned int force_update		:1;
        volatile unsigned int all_update_mode	:1;
        volatile unsigned int v0_path_clr_eb	:1;
		volatile unsigned int reserved1			:20;
    }mBits ;
    volatile unsigned int dwValue ;
};

/*for CHN_INT_STS/CHN_INIT_MASK/CHN_INT_CLR*/
union _vou_chn_int_tag {
    struct _vou_chn_int_map {
        volatile unsigned int chn_int			:10;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_bg_info_yuv_tag {
    struct _vou_bg_info_yuv_map {
        volatile unsigned int BackgroundY		:8;
        volatile unsigned int BackgroundCb		:8;
        volatile unsigned int BackgroundCr		:8;
		volatile unsigned int Reserved0			:8;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_bg_info_rgb_tag {
    struct _vou_bg_info_rgb_map {
        volatile unsigned int BackgroundR		:8;
        volatile unsigned int BackgroundG		:8;
        volatile unsigned int BackgroundB		:8;
        volatile unsigned int BackgroundA		:8;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_active_info_tag {
    struct _vou_active_info_map {
        volatile unsigned int Alen		:13;
        volatile unsigned int Reserved0	:3;
        volatile unsigned int Aline		:12;
		volatile unsigned int Reserved1	:4;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_hblank_info_tag {
    struct _vou_hblank_info_map {
        volatile unsigned int Hlen		:13;
        volatile unsigned int Reserved0	:3;
        volatile unsigned int StartBLen	:12;
		volatile unsigned int Reserved1	:4;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_tfblank_info_tag {
    struct _vou_tfblank_info_map {
        volatile unsigned int TVLine	:12;
        volatile unsigned int Reserved0	:4;
        volatile unsigned int TBLineOfs	:12;
		volatile unsigned int Reserved1	:4;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_bfblank_info_tag {
    struct _vou_bfblank_info_map {
        volatile unsigned int BVLine	:12;
        volatile unsigned int Reserved0	:4;
        volatile unsigned int BBLineOfs	:12;
		volatile unsigned int Reserved1	:4;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_clip_info_tag {
    struct _vou_clip_info_map {
        volatile unsigned int YRGBClipLow	:8;
        volatile unsigned int YRGBClipHigh	:8;
        volatile unsigned int CbCrClipLow	:8;
		volatile unsigned int CbCrClipHigh	:8;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_chess_info_tag {
    struct _vou_chess_info_map {
        volatile unsigned int BlockWidth	:11;
        volatile unsigned int Reserved0		:5;
        volatile unsigned int BlockHeight	:11;
		volatile unsigned int CbCrClipHigh	:5;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_CSC_MATRIX_COEFF_tag {
    struct _vou_CSC_MATRIX_COEFF_map {
        volatile unsigned int GY		:10;
        volatile unsigned int BCb		:10;
        volatile unsigned int RCr		:10;
		volatile unsigned int Reserved	:2;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_CSC_OFFSET_tag {
    struct _vou_CSC_OFFSET_map {
        volatile unsigned int GYOfs		:10;
        volatile unsigned int BcbOfs	:10;
        volatile unsigned int RcrOfs	:10;
		volatile unsigned int Reserved	:2;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_IMG_RIM_WIDTH_tag {
    struct _vou_IMG_RIM_WIDTH_map {
        volatile unsigned int IMG_RIM_WIDTH	:2;
		volatile unsigned int Reserved0		:30;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_IMG_RIM_COLOR_tag {
	 struct _vou_IMG_RIM_COLOR_map {
        volatile unsigned int IMG_RIM_C_Y	:8;
        volatile unsigned int IMG_RIM_C_Cb	:8;
        volatile unsigned int IMG_RIM_C_Cr	:8;
		volatile unsigned int Reserved0		:8;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_WBC_CFG_tag {
	 struct _vou_WBC_CFG_map {
        volatile unsigned int Wbc_chn_eb			:1;
        volatile unsigned int Wbc_src_sel			:2; // 00:video0 yuv 01:blended ARGB8888 10:reserved 11:blended YUV
        volatile unsigned int reserved0				:1;
        volatile unsigned int Wbc_IMG_UV_order		:1;
        volatile unsigned int Wbc_img_Scaler_en		:1;
		volatile unsigned int Wbc_img_crop_eb		:1;
		volatile unsigned int Wbc_img_format		:1;
		volatile unsigned int reserved1				:24;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_WBC_CROP_SRC_START_tag {
	 struct _vou_WBC_CROP_SRC_START_map {
        volatile unsigned int WBC_Crop_src_st_x	:12;
        volatile unsigned int Reserved0			:4;
        volatile unsigned int WBC_Crop_src_st_y	:12;
        volatile unsigned int Reserved1			:4;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_WBC_CROP_DES_SIZE_tag {
	 struct _vou_WBC_CROP_DES_SIZE_map {
        volatile unsigned int WBC_crop_des_width	:13;
        volatile unsigned int Reserved0				:3;
        volatile unsigned int WBC_crop_des_height 	:12;
        volatile unsigned int Reserved1				:4;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_WBC_SCALER_DES_SIZE_tag {
	 struct _vou_WBC_SCALER_DES_SIZE_map {
        volatile unsigned int WBC_scaler_des_width	:12;
        volatile unsigned int Reserved0				:4;
        volatile unsigned int WBC_scaler_des_height	:11;  //needs to check why 11bits
        volatile unsigned int Reserved1				:5;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_HDMI_CFG_tag {
	 struct _vou_HDMI_CFG_map {
        volatile unsigned int HDMI_src			:1;
        volatile unsigned int HDMI_HSYNC_POL	:1;
        volatile unsigned int HDMI_VSYNC_POL	:1; 
		volatile unsigned int HDMI_DE_pol		:1;
		volatile unsigned int HDMI_vtotal_even	:1;
		volatile unsigned int Csc_matrix_sel	:2;
		volatile unsigned int clip_eb			:1;
		volatile unsigned int clip_mode			:1;
		volatile unsigned int uv_order 			:1;
        volatile unsigned int Reserved0			:22;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_OSD_CTRL_tag {
	 struct _vou_OSD_CTRL_map {
        volatile unsigned int OSD_in_format		:2;
        volatile unsigned int OSD_fbc_eb		:1;
        volatile unsigned int OSD_alpha_order	:1;
        volatile unsigned int OSD_byte_order	:1;
		volatile unsigned int reserved0			:2;
        volatile unsigned int OSD_extend_mode	:2;
		volatile unsigned int reserved1			:23;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_OSD_ALPHA_PARA_tag {
	 struct _vou_OSD_ALPHA_PARA_map {
        volatile unsigned int OSD_palpha_en		:1;
        volatile unsigned int OSD_Pre_multi_en	:1;
        volatile unsigned int OSD_Palpha_range	:1;
        volatile unsigned int Reserved			:5;	
        volatile unsigned int OSD_Galpha		:8;
        volatile unsigned int OSD_alpha_v0		:8;
        volatile unsigned int OSD_alpha_v1		:8;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_OSD_SRC_START_tag {
	 struct _vou_OSD_SRC_START_map {
        volatile unsigned int OSD_src_st_x		:12;
        volatile unsigned int reserved0			:4;
        volatile unsigned int OSD_src_st_y		:12;
        volatile unsigned int reserved1			:4;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_OSD_SRC_SIZE_tag {
	 struct _vou_OSD_SRC_SIZE_map {
        volatile unsigned int OSD_src_width		:13;
        volatile unsigned int reserved0			:3;
        volatile unsigned int OSD_src_height	:12;
        volatile unsigned int reserved1			:4;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_OSD_SRC_PITCH_tag {
	 struct _vou_OSD_SRC_PITCH_map {
        volatile unsigned int OSD_src_pitch		:13;
		volatile unsigned int reserved	:3;
		volatile unsigned int src_orig_height	:12;//just for cmp case
		volatile unsigned int reserved2 :4;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_OSD_DES_START_tag {
	 struct _vou_OSD_DES_START_map {
        volatile unsigned int OSD_des_st_x		:12;
        volatile unsigned int reserved0			:4;
        volatile unsigned int OSD_des_st_y		:12;
        volatile unsigned int reserved1			:4;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_IMG_BX_CTRL_tag {
	 struct _vou_IMG_BX_CTRL_map {
       volatile unsigned int format			:1;
       volatile unsigned int fbc_mode		:1;
       volatile unsigned int uv_order 		:1;
       volatile unsigned int reserved0		:1;
       volatile unsigned int rim_en			:1;
       volatile unsigned int rim_color_idx	:1;
       volatile unsigned int scalor_en		:1;
       volatile unsigned int reserved1		:25;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_IMG_BX_START_tag {
	 struct _vou_IMG_BX_START_map {
       volatile unsigned int x				:12;
       volatile unsigned int reserved0		:4;
       volatile unsigned int y				:12;
       volatile unsigned int reserved1		:4;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_IMG_BX_SIZE_tag {
	 struct _vou_IMG_BX_SIZE_map {
       volatile unsigned int width			:13;
       volatile unsigned int reserved0		:3;
       volatile unsigned int height			:12;
       volatile unsigned int reserved1		:4;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_IMG0_BX_PITCH_tag {
	 struct _vou_IMG_BX_PITCH_map {
       volatile unsigned int pitch			:13;
		volatile unsigned int reserved	:3;
		volatile unsigned int src_orig_height	:12;//just for cmp case
		volatile unsigned int reserved2 :4;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_IMG_BX_CM_PARA0_tag {
	 struct _vou_IMG_BX_CM_PARA0_map {
       volatile unsigned int brightness		:8;
       volatile unsigned int satvxcontrs	:11;
       volatile unsigned int reserved0		:13; 
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_IMG_BX_CM_PARA1_tag {
	 struct _vou_IMG_BX_CM_PARA1_map {
       volatile unsigned int huesinvalue	:6;
       volatile unsigned int sighuesin		:1;
       volatile unsigned int reserved0		:1;
       volatile unsigned int huecosvalue	:6;
       volatile unsigned int sighuecos		:1;
	   volatile unsigned int reserved1		:17;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_IMG_BX_CM_PARA2_tag {
	 struct _vou_IMG_BX_CM_PARA2_map {
       volatile unsigned int shth0			:8;
       volatile unsigned int shth1			:8;
       volatile unsigned int k0				:4;
       volatile unsigned int k1				:4;
	   volatile unsigned int reserved0		:8;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_IMG_BX_CM_PARA3_tag {
	 struct _vou_IMG_BX_CM_PARA3_map {
       volatile unsigned int controffset	:8;
       volatile unsigned int reserved0		:8;
       volatile unsigned int contrslope		:5;
       volatile unsigned int reserved1 		:11;
    }mBits ;
    volatile unsigned int dwValue ;
};

union _vou_SC_COEF_tag {
	 struct _vou_SC_COEF_map {
       volatile unsigned int coef0			:9;
       volatile unsigned int coef1			:9;
       volatile unsigned int reserved0 		:14;
    }mBits ;
    volatile unsigned int dwValue ;
};

//CLAMP_INFO0 and CLAMP_INFO1
union _vou_clamp_range_tag {
	struct _vou_clamp_range_map {
		volatile unsigned int level_low		:10;
		volatile unsigned int level_high	:10;
		volatile unsigned int blank_level	:10;
		volatile unsigned int reserved0		:2;
	}mBits;
	volatile unsigned int dwValue;
};

//CLAMP_INFO2 and CLAMP_INFO3
union _vou_clamp_offset_tag {
	struct _vou_clamp_offset_map {
		volatile unsigned int ofs0			:8;
		volatile unsigned int reserved0		:8;
		volatile unsigned int ofs1			:10;
		volatile unsigned int reserved1		:6;
	}mBits;
	volatile unsigned int dwValue;
};

union _cvbs_video_format_tag {
	struct _cvbs_video_format_map {
		volatile unsigned int tvf			:2;
		volatile unsigned int black0ire		:1;
		volatile unsigned int vin_range		:1;
		volatile unsigned int reserved0		:1;
		volatile unsigned int nonitl		:1;
		volatile unsigned int subc			:1;
		volatile unsigned int nonitl_263	:1;
		volatile unsigned int reserved1		:24;
	}mBits;
	volatile unsigned int dwValue;
};

union _cvbs_video_input_tag {
	struct _cvbs_video_input_map {
		volatile unsigned int field_mode	:1;
		volatile unsigned int vinf			:2;
		volatile unsigned int vs_p			:1;
		volatile unsigned int hs_p			:1;
		volatile unsigned int vin_d			:2;
		volatile unsigned int reserved0		:25;
	}mBits;
	volatile unsigned int dwValue;
};

union _cvbs_video_output_tag {
	struct _cvbs_video_output_map {
		volatile unsigned int y_d			:3;
		volatile unsigned int no_c			:1;
		volatile unsigned int black			:1;
		volatile unsigned int blue			:1;
		volatile unsigned int vof			:1;
		volatile unsigned int reserved0		:25;
	}mBits;
	volatile unsigned int dwValue;
};

union _cvbs_power_down_tag {
	struct _cvbs_power_down_map {
		volatile unsigned int dacc_pd		:1;
		volatile unsigned int dacy_pd		:1;
		volatile unsigned int dacv_pd		:1;
		volatile unsigned int dac_clk_p		:1;
		volatile unsigned int clki_p		:1;
		volatile unsigned int reserved0		:27;
	}mBits;
	volatile unsigned int dwValue;
};

union _cvbs_soft_reset_tag {
	struct _cvbs_soft_reset_map {
		volatile unsigned int sreset		:1;
		volatile unsigned int reserved0		:31;
	}mBits;
	volatile unsigned int dwValue;
};

#endif
