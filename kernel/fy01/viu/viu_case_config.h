#include "viu_reg.h"

viu_ch_info viu_master_def_ch0 = {
	.ch_mode_cfg = {
		.force_sync=0,// 1:force sync;0: close force sync
		.force_interlace=0,//1:interlace.0:frame
		.mode_det_en=1,// 1:interlacemode detect.0:disable detect
		.size_det_en=1,// 1:pic size detect.0:disable detect
		.mode_check=1,// 1:mode失同步检查
		.size_check=1,//1:size 失同步检查
		.av_verify=0,//1:sav eav check,0:disable check
		.av_det_en=0,//1:视频有效监测
		.immed_regup=1,//0:shadowmode;1:direct mode
	},
	.ch_mod_num = 2,
	.ch_input_cfg = {
		.in_width_depth=0,//0:8bit(bt656),1:16bit(bt1120)
		.in_mode=0,//0:yuv422 1plane,1:y only
		.sync_mode=0,//0:内同步，由sav/eav同步.1:外同步，外部有同步信号
		.hs_pol=0,//h sync 极性
		.vs_pol=0,//v sync 极性
		.fld_pol=0,//场标识极性
		.interleaveseq=0,//0:uyvy,1:yuyv
		.intlostsyncen=1,//失同步中断使能，只有force_sync=0有效
	},
	.ch_output_cfg = {
		.ch_out_en=0,//1:enable out.0:disable out
		.ch_out_mode=0,//1:frame,0:interlace
		.bot_first=0,//0:顶场在前;1:底场在前
		.line_crop_en=1,//h crop enable
		.col_crop_en=1,//v crop enable
		.hsden=0,//h downscalar enable
		.vdsen=0,//v downsample enable
		.ycsampmode=T_VIU_OUT_YUV420,//0:420(2p),1:422 2p,2:y only,3:off
		.activethdmode=1,
		.activelinemode=1,
		.downsamplebypass=1,//1:bypass 2x4xds
		.blockbypass[0]=1,//1:bypass block
		.blockbypass[1]=1,
		.blockbypass[2]=1,
		.blockbypass[3]=1,
	},
	.ch_frame_ctrl = {
		.dropframe_en=0,//1:丢帧使能，和enhrcven互斥
		.enhrcven=0,//1:选择接收使能
		.en_vds_flag=1,
		.en_hsd_flag=1,
	},
	.ch_sync_drop_cnt=VIU_SYNC_DROP_NUM,
	.ch_rcv_mask0=0xffffffff,
	.ch_rcv_mask1=0xffffffff,
	.ch_downsubsample=0,//0 2x,1 4x
	.ch_crop_x=0,
	.ch_crop_eveny=0,
	.ch_crop_oddy=0,
	.ch_crop_w=SENSOR_W,
	.ch_crop_h=SENSOR_H,
	.ch_scl_num=2,//2:2x,4:4x
	.ch_scl_mode=T_SC_2TAP_MODE,
	.ch_block_info_ori[0]={
		.b_startx = 100,
		.b_starty = 8,
		.b_w = 80,
		.b_h = 40,
		.b_color_y = 72,//red
		.b_color_u = 64,
		.b_color_v = 255,
	},
	.ch_block_info_ori[1]={
		.b_startx = 300,
		.b_starty = 8,
		.b_w = 80,
		.b_h = 40,
		.b_color_y = 100,//green
		.b_color_u = 25,
		.b_color_v = 0,
	},
	.ch_block_info_ori[2]={
		.b_startx = 100,
		.b_starty = 100,
		.b_w = 80,
		.b_h = 40,
		.b_color_y = 27,//blue
		.b_color_u = 255,
		.b_color_v = 100,
	},
	.ch_block_info_ori[3]={
		.b_startx = 300,
		.b_starty = 100,
		.b_w = 80,
		.b_h = 40,
		.b_color_y = 150,//gray
		.b_color_u = 128,
		.b_color_v = 128,
	},
};

viu_port_info viu_master_def_port = {
	.port_cap = {
		.capen = 0,
		.edgemode = 1,//0:single edge,1:double edge
		.dllclksel= 1,
		.dllclkgate= 0,
		.dllbypass= 1,
		.dataclksel= 1,
		.dataclkgate= 1,
	},
	.port_cfg = {
		.modeautodet=0,//0:port软件配置，1:硬件自动检测
		.interleavemode=0,//0:bt656,1:bt1120
		.muxmode=3,//0:f标记，1:no-mux,2:2mux,3:4mux
		.ch2mode=0,//0:2-ch pixel interlace auto,1:2835,2:2816/2864/5158;3:force sep disable channel id detect.
		.ch4mode=1,//0:2-ch pixel interlace auto,1,channel id in sav/eav;2:channel id in blanking;3:force sep disable channel id detect.
	},
	.port_dll = {
		.param_dll_start_point=0x04,
		.phase_dll_start_point=0x2,
		.param_dll_bypass_mode=0,
		.dll_rst_n=0,
		.resync_dll=0,
		.lp_ls_phy_en_n=1,
		.data_clk_delay=0x1a,
	}
};

viu_testmode_info viu_master_def_testmode = {
	.testmode_en = 0,
	.picactwidth = SENSOR_W,
	.picactheigh = SENSOR_H,
	.picallwidth = (400 + SENSOR_W),
	.picallheigh = (30 + SENSOR_H),
};

viu_enc_info viu_def_enc = {
	.cmpen = 1,//cmp enable
	.onlyy = 0,
	.bytemode = T_1DCMP_128BYTE,//0:256-->128byte,1:256-->160 byte,2:256-->192 byte
	.bitsdiffthr0 = 0x80,
	.bitsdiffthr1 = 0x60,
	.bitsdiffthr2 = 0x40,
	.rawbitpnt = 0x2,
	.smththr = 0x4,
	.stillthr = 0x2,
	.smthpixnumthr = 0x5,
	.stillpixnumthr = 0x4,
	.smthpixnumblkthr = 0x6,
	.graydiffthr = 0x4,
	.graypixnumthr = 0x4,
};
