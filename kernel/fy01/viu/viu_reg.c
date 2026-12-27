/*
 *  Copyright (C) 2019 MOLCHIP(Shanghai) Co., Ltd.
 *  Author: Jiaxi Mei<rudy.mei@molchip.com>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 */

#include "viu_reg.h"

#define VIU_REG_DUMP 0
#define VIU_REG_CHECK 0

uint32_t viu_reg_read(unsigned int reg)
{
	uint32_t addr = reg;
	return read32(addr);
}

void viu_reg_write(unsigned int reg, uint32_t val)
{

	uint32_t addr = reg;
	uint32_t before = 0;
    //uint32_t after = 0;
#if VIU_REG_DUMP
	d_inf(D_INF_INFO,"addr[0x%x]=0x%x\n",addr,val);
#endif
    before = read32(addr);
    write32(addr, val);
#if VIU_REG_CHECK
	after = read32(addr);
	if ( after != val ) {
	    d_inf(D_INF_INFO,"CONFLICT!!!!!!!!!!addr[0x%x]=0x%x,before=0x%x,after=0x%x\n",addr,val,before,after);
	}
#endif
}

void viu_reg_write_mask(unsigned int reg, uint32_t val, uint32_t mask)
{
	uint32_t v;

	v = viu_reg_read(reg);
	v = (v & ~mask) | (val & mask);
	viu_reg_write(reg, v);
}

void viu_reg_set_bit(unsigned int reg, uint32_t val)
{
	viu_reg_write_mask(reg, val, val);
}

void viu_reg_clear_bit(unsigned int reg, uint32_t val)
{
	viu_reg_write_mask(reg, 0, val);
}


void viu_reg_write_mask_nolog(unsigned int reg, uint32_t val, uint32_t mask)
{
	uint32_t v;

	v = viu_reg_read(reg);
	v = (v & ~mask) | (val & mask);
	write32(reg, v);
}

void viu_reg_set_bit_nolog(unsigned int reg, uint32_t val)
{
	viu_reg_write_mask_nolog(reg, val, val);
}

void viu_reg_clear_bit_nolog(unsigned int reg, uint32_t val)
{
	viu_reg_write_mask_nolog(reg, 0, val);
}

uint32_t viu_write(uint32_t offset,uint32_t value,uint8_t opt)
{
	uint32_t addr_raw = 0;
	struct viu_dts_info *dts_info = get_dts_info();
	uint32_t base_addr = dts_info->viu_base;
	if(opt == VIU_LLD_OPT_SLAVE)
		base_addr = dts_info->viu_lite_base;
	addr_raw = base_addr+offset;
	viu_reg_write(addr_raw,value);
	return 0;
}

uint32_t viu_read(uint32_t offset,uint8_t opt)
{
	uint32_t addr_raw = 0;
	struct viu_dts_info *dts_info = get_dts_info();
	uint32_t base_addr = dts_info->viu_base;
	if(opt == VIU_LLD_OPT_SLAVE)
		base_addr = dts_info->viu_lite_base;
	addr_raw = base_addr+offset;
	//d_inf(D_INF_INFO,"viu_read:%x\n",addr_raw);
	return viu_reg_read(addr_raw);
}

void viu_ch_shadowmode_en(int ch_id,uint8_t opt)
{
	struct viu_dts_info *dts_info = get_dts_info();
	uint32_t base_addr = dts_info->viu_base;
	if(opt == VIU_LLD_OPT_SLAVE)
		base_addr = dts_info->viu_lite_base;
	viu_reg_clear_bit_nolog(base_addr+VIU_MODE_CFG_CH(ch_id),VIU_MODE_CFG_CH_SHOW_MODE_ON);
}

void viu_ch_directmode_en(int ch_id,uint8_t opt)
{
	struct viu_dts_info *dts_info = get_dts_info();
	uint32_t base_addr = dts_info->viu_base;
	if(opt == VIU_LLD_OPT_SLAVE)
		base_addr = dts_info->viu_lite_base;

	viu_reg_set_bit_nolog(base_addr+VIU_MODE_CFG_CH(ch_id),VIU_MODE_CFG_CH_SHOW_MODE_ON);
}

void viu_ch_output_en(viu_cfg_info *cfg_info,int ch_id,uint8_t opt,uint8_t on)
{
	struct viu_dts_info *dts_info = get_dts_info();
	uint32_t base_addr = dts_info->viu_base;
	if(opt == VIU_LLD_OPT_SLAVE)
		base_addr = dts_info->viu_lite_base;
	//d_inf(D_INF_INFO,"viu%d_ch%d_output_en:%d\n",opt,ch_id,on);
	if(on){
		cfg_info->ch_info[ch_id].ch_en = 1;
		viu_reg_set_bit_nolog(base_addr+VIU_OUTPUT_CFG_CH(ch_id), BIT(0)); //chi output enable
	}
	else{
		cfg_info->ch_info[ch_id].ch_en = 0;
		viu_reg_clear_bit_nolog(base_addr+VIU_OUTPUT_CFG_CH(ch_id), BIT(0)); //chi output disable
	}
}


void viu_ch_pkg_mode_en(void)
{
	struct viu_dts_info *dts_info = get_dts_info();

	viu_reg_write(dts_info->viu_base+VIU_PKG_CMD,0x1);
	viu_reg_write(dts_info->viu_lite_base+VIU_PKG_CMD,0x1);
}

static void _viu_pkg_mode_set(uint8_t enable,uint8_t opt)
{
	uint32_t addr = VIU_PKG_CMD;
	viu_pkg_cmd pkg_cmd;
	pkg_cmd.dw=0;
	pkg_cmd.bit.pkgmode=enable;
	viu_write(addr,pkg_cmd.dw,opt);
}

void viu_irq_reg_set(viu_int_info intinfo,uint8_t opt)
{
	uint32_t addr = VIU_INT_MASK0;
	struct viu_dts_info *dts_info = get_dts_info();
	uint32_t base_addr = dts_info->viu_base;
	if(opt == VIU_LLD_OPT_SLAVE)
		base_addr = dts_info->viu_lite_base;

	write32(base_addr+addr,~intinfo.int_enable0);

	addr = VIU_INT_MASK1;
	write32(base_addr+addr,~intinfo.int_enable1);

	addr = VIU_INT_MASK2;
	write32(base_addr+addr,~intinfo.int_enable2);

	addr = VIU_INT_MASK3;
	write32(base_addr+addr,~intinfo.int_enable3);

	addr = VIU_INT_ENABLE0;
	write32(base_addr+addr,intinfo.int_enable0);

	addr = VIU_INT_ENABLE1;
	write32(base_addr+addr,intinfo.int_enable1);

	addr = VIU_INT_ENABLE2;
	write32(base_addr+addr,intinfo.int_enable2);

	addr = VIU_INT_ENABLE3;
	write32(base_addr+addr,intinfo.int_enable3);
	return;
}

static void _viu_clk_reg_set(uint32_t       clk_enable,uint8_t opt)
{
	uint32_t addr = VIU_CLK_ENABLE;
	viu_write(addr,clk_enable,opt);
}

static void _viu_ch_disable_set(uint8_t opt)
{
	uint32_t addr = VIU_CH_ENABLE;
	viu_write(addr,0,opt);
}

static void _viu_ch_enable_set(uint32_t        ch_enable,uint8_t opt)
{
	uint32_t addr = VIU_CH_ENABLE;
	viu_write(addr,ch_enable,opt);
}

static void _viu_user_set(viu_testmode_info * viu_testmode,uint8_t opt)
{
	uint32_t addr = VIU_USER0;
	viu_user0 user0;
	viu_user1 user1;
	viu_user2 user2;

	user0.bit.testmode_en = viu_testmode->testmode_en;
	viu_write(addr,user0.dw,opt);

	addr = VIU_USER1;
	user1.bit.picallwidth = viu_testmode->picallwidth>0?viu_testmode->picallwidth-1:0;
	user1.bit.picallheigh = viu_testmode->picallheigh>0?viu_testmode->picallheigh-1:0;
	//user1.bit.picallwidth = viu_testmode->picallwidth;
	//user1.bit.picallheigh = viu_testmode->picallheigh;
	viu_write(addr,user1.dw,opt);

	addr = VIU_USER2;
	user2.bit.picactwidth = viu_testmode->picactwidth>0?viu_testmode->picactwidth-1:0;
	user2.bit.picactheigh = viu_testmode->picactheigh>0?viu_testmode->picactheigh-1:0;
	viu_write(addr,user2.dw,opt);
}

static void _viu_port_cap_set(int port_id,viu_portcap_info* info,uint8_t opt)
{
	uint32_t addr = VIU_PORT0_CAP;
	viu_port_cap port_cap;
	port_cap.dw = 0;
	if(opt == VIU_LLD_OPT_SLAVE){
		//d_inf(D_INF_INFO,"_viu_port_cap_set no need set in viu lite\n");
		return;
	}
	if(port_id == 1)
	{
		addr = VIU_PORT1_CAP;
	}
	port_cap.bit.capen = 0;//info->capen;//always is 0.enable port use viu_set_stream_port
	port_cap.bit.edgemode = 0;//info->edgemode;//always is single mode.if double mode,use viu_port_dll_proc
	port_cap.bit.dllclksel = info->dllclksel;
	port_cap.bit.dllclkgate = info->dllclkgate;
	port_cap.bit.dllbypass = info->dllbypass;
	port_cap.bit.dataclksel = info->dataclksel;
	port_cap.bit.dataclkgate = info->dataclkgate;
	port_cap.bit.reverseData = info->reverseData;
	viu_write(addr,port_cap.dw,opt);
}

static void _viu_dll_set(int id,viu_dll_info *port_dll,uint8_t opt)
{
	uint32_t addr = 0;
	viu_dll_in_ctrl dll_ctrl;
	viu_dll_in_data_clk_delay dll_info;
	if(opt == VIU_LLD_OPT_SLAVE){
		//d_inf(D_INF_INFO,"_viu_dll_set no need set in viu lite\n");
		return;
	}

	dll_ctrl.dw = 0;
	dll_info.dw = 0;
	dll_ctrl.bit.param_dll_start_point = port_dll->param_dll_start_point;
	dll_ctrl.bit.phase_dll_start_point = port_dll->phase_dll_start_point;
	dll_ctrl.bit.param_dll_bypass_mode = port_dll->param_dll_bypass_mode;
	dll_ctrl.bit.dll_rst_n = port_dll->dll_rst_n;
	dll_ctrl.bit.resync_dll = port_dll->resync_dll;
	dll_ctrl.bit.lp_ls_phy_en_n = port_dll->lp_ls_phy_en_n;
	dll_info.bit.data_clk_delay = port_dll->data_clk_delay;
	if(id == 0)
	{
		addr = VIU_DLL0_IN_CTRL;
		viu_write(addr,dll_ctrl.dw,opt);
		addr = VIU_DLL0_IN_INFO;
		viu_write(addr,dll_info.dw,opt);
	}else{
		addr = VIU_DLL1_IN_CTRL;
		viu_write(addr,dll_ctrl.dw,opt);
		addr = VIU_DLL1_IN_INFO;
		viu_write(addr,dll_info.dw,opt);
	}
}

static void _viu_port_cfg_set(viu_portcfg_info *port0,viu_portcfg_info *port1,uint8_t opt)
{
	uint32_t addr = VIU_PORT_CFG;
	viu_port_cfg cfg;
	cfg.dw=0;

	cfg.bit.modeautodet_p0 = port0->modeautodet;
	cfg.bit.interleavemode_p0 = port0->interleavemode;
	cfg.bit.muxmode_p0 = port0->muxmode;
	cfg.bit.ch2mode_p0 = port0->ch2mode;
	cfg.bit.ch4mode_p0 = port0->ch4mode;

	cfg.bit.modeautodet_p1 = port1->modeautodet;
	cfg.bit.interleavemode_p1 = port1->interleavemode;
	cfg.bit.muxmode_p1 = port1->muxmode;
	cfg.bit.ch2mode_p1 = port1->ch2mode;
	cfg.bit.ch4mode_p1 = port1->ch4mode;

	viu_write(addr,cfg.dw,opt);
}

void viu_ch_addr_cfg(int ch_id,viu_ch_info	*ch_info,uint8_t opt,uint32_t y_addr,uint32_t c_addr)
{
	struct viu_dts_info *dts_info = get_dts_info();
	uint32_t base_addr = dts_info->viu_base;
	if(opt == VIU_LLD_OPT_SLAVE)
		base_addr = dts_info->viu_lite_base;
	write32(base_addr+VIU_EC0_Y0_ADDR+ch_id*4,y_addr);
	write32(base_addr+VIU_EC0_C0_ADDR+ch_id*4,c_addr);
}

void viu_ch_addr_stride_cfg(int ch_id,viu_ch_info	*ch_info,uint8_t opt,uint32_t y_addr,uint32_t c_addr)
{
	struct viu_dts_info *dts_info = get_dts_info();
	uint32_t base_addr = dts_info->viu_base;
	if(opt == VIU_LLD_OPT_SLAVE)
		base_addr = dts_info->viu_lite_base;
	write32(base_addr+VIU_EC0_Y0_ADDR+ch_id*4,y_addr);
	write32(base_addr+VIU_EC0_C0_ADDR+ch_id*4,c_addr);
	write32(base_addr+VIU_EC0_STRIDE0+ch_id*4,ch_info->c_stride<<16|ch_info->y_stride);
}

void viu_ch_addr_cfg_nolog(int ch_id,viu_ch_info *ch_info,uint8_t opt,viu_chn_shadow_info *shadow_info)
{
	uint32_t y_addr = shadow_info->addr_y;
	uint32_t c_addr = shadow_info->addr_c;
	uint16_t y_stride = shadow_info->y_stride;
	uint16_t c_stride = shadow_info->c_stride;
	struct viu_dts_info *dts_info = get_dts_info();
	uint32_t base_addr = dts_info->viu_base;
	if(opt == VIU_LLD_OPT_SLAVE)
		base_addr = dts_info->viu_lite_base;

	write32(base_addr+VIU_EC0_Y0_ADDR+ch_id*4,y_addr);
	write32(base_addr+VIU_EC0_C0_ADDR+ch_id*4,c_addr);
	write32(base_addr+VIU_EC0_STRIDE0+ch_id*4,c_stride<<16|y_stride);
	//d_inf(D_INF_INFO,"y-uv:%x-%x,stride:%d-%d\n",y_addr,c_addr,y_stride,c_stride);
	if(shadow_info->vds_opt){
		if(shadow_info->vds_en){ 
			viu_reg_set_bit_nolog(base_addr+VIU_OUTPUT_CFG_CH(ch_id),BIT(15));
		}else{
			viu_reg_clear_bit_nolog(base_addr+VIU_OUTPUT_CFG_CH(ch_id),BIT(15));
		}
	}
	if(shadow_info->hsd_opt){
		if(shadow_info->hsd_en){
			viu_reg_set_bit_nolog(base_addr+VIU_OUTPUT_CFG_CH(ch_id),BIT(5));
		}else{
			viu_reg_clear_bit_nolog(base_addr+VIU_OUTPUT_CFG_CH(ch_id),BIT(5));
		}
	}
}

static void _viu_ch_framectl_cfg(int ch_id,viu_ch_info	*ch_info,uint8_t opt)
{
	uint32_t addr = 0;
	viu_ch_frame_ctrl frame_ctl;
	frame_ctl.dw=0;

	frame_ctl.bit.masklen = ch_info->ch_frame_ctrl.masklen>0?ch_info->ch_frame_ctrl.masklen-1:0;
	frame_ctl.bit.enhrcven = ch_info->ch_frame_ctrl.enhrcven;

	frame_ctl.bit.outmodetable = ch_info->ch_frame_ctrl.outmodetable;
	frame_ctl.bit.hdstable = ch_info->ch_frame_ctrl.hdstable;
	frame_ctl.bit.vdstable = ch_info->ch_frame_ctrl.vdstable;
	frame_ctl.bit.samptable = ch_info->ch_frame_ctrl.samptable;
	addr = VIU_FRAME_CTRL_CH(ch_id);
	viu_write(addr,frame_ctl.dw,opt);

	addr = VIU_RCV_MASK0_CH(ch_id);
	viu_write(addr,ch_info->ch_rcv_mask0,opt);

	addr = VIU_RCV_MASK1_CH(ch_id);
	viu_write(addr,ch_info->ch_rcv_mask1,opt);
}
static void _viu_ch_crop_cfg(int ch_id,viu_ch_info	*ch_info,uint8_t opt)
{
	uint32_t addr = 0;
	viu_ch_crop_x crop_x;
	viu_ch_crop_ypos crop_y;
	viu_ch_crop_heigh crop_h;
	crop_x.dw=0;
	crop_y.dw=0;
	crop_h.dw=0;

	crop_x.bit.startx = ch_info->ch_crop_x;
	crop_x.bit.width = ch_info->ch_crop_w>0?ch_info->ch_crop_w-1:0;
	addr = VIU_CROP_X_CH(ch_id);
	viu_write(addr,crop_x.dw,opt);

	crop_y.bit.startoddy = ch_info->ch_crop_oddy;
	crop_y.bit.starteveny = ch_info->ch_crop_eveny;
	addr = VIU_CROP_YPOS_CH(ch_id);
	viu_write(addr,crop_y.dw,opt);

	crop_h.bit.heigh = ch_info->ch_crop_h>0?ch_info->ch_crop_h-1:0;
	addr = VIU_CROP_HEIGH_CH(ch_id);
	viu_write(addr,crop_h.dw,opt);
}

static void _viu_ch_sc_cfg(int ch_id,viu_ch_info	*ch_info,uint8_t opt)
{
	uint32_t addr = 0;
	viu_ch_scl_size scl_size;
	scl_size.dw=0;

	addr = VIU_SCL_XPHASE_CH(ch_id);
	viu_write(addr,ch_info->ch_scl_xphase,opt);

	addr = VIU_SCL_XRATIO_CH(ch_id);
	viu_write(addr,ch_info->ch_scl_xratio,opt);

	scl_size.bit.scloutwidth = ch_info->ch_scl_w-1;
	addr = VIU_SCL_SIZE_CH(ch_id);
	viu_write(addr,scl_size.dw,opt);
}

static void _viu_ch_cfg(int ch_id,viu_ch_info	*ch_info,uint8_t opt)
{
	uint32_t addr = 0;
	viu_ch_mode_cfg mode;
	viu_ch_mod_num mod_num;
	viu_ch_input_cfg input_cfg;
	viu_ch_output_cfg output_cfg;
	viu_ch_field_thd field_thd;

	mode.dw = 0;
	mod_num.dw = 0;
	input_cfg.dw = 0;
	output_cfg.dw = 0;
	field_thd.dw=0;

	_viu_ch_framectl_cfg(ch_id,ch_info,opt);
	_viu_ch_crop_cfg(ch_id,ch_info,opt);
	_viu_ch_sc_cfg(ch_id,ch_info,opt);

	mode.bit.force_sync = ch_info->ch_mode_cfg.force_sync;
	mode.bit.force_interlace = ch_info->ch_mode_cfg.force_interlace;
	mode.bit.mode_det_en = ch_info->ch_mode_cfg.mode_det_en;
	mode.bit.size_det_en = ch_info->ch_mode_cfg.size_det_en;
	mode.bit.mode_check = ch_info->ch_mode_cfg.mode_check;
	mode.bit.size_check = ch_info->ch_mode_cfg.size_check;
	mode.bit.av_verify = ch_info->ch_mode_cfg.av_verify;
	mode.bit.av_det_en = ch_info->ch_mode_cfg.av_det_en;
	mode.bit.immed_regup = ch_info->ch_mode_cfg.immed_regup;
	addr = VIU_MODE_CFG_CH(ch_id);
	viu_write(addr,mode.dw,opt);

	mod_num.dw = ch_info->ch_mod_num>0?ch_info->ch_mod_num-1:0;
	addr = VIU_MOD_NUM_CH(ch_id);
	viu_write(addr,mod_num.dw,opt);

	input_cfg.bit.in_width = ch_info->ch_input_cfg.in_width_depth;
	input_cfg.bit.in_mode = ch_info->ch_input_cfg.in_mode;
	input_cfg.bit.sync_mode = ch_info->ch_input_cfg.sync_mode;
	input_cfg.bit.hs_pol = ch_info->ch_input_cfg.hs_pol;
	input_cfg.bit.vs_pol = ch_info->ch_input_cfg.vs_pol;
	input_cfg.bit.fld_pol = ch_info->ch_input_cfg.fld_pol;
	input_cfg.bit.interleaveseq = ch_info->ch_input_cfg.interleaveseq;
	input_cfg.bit.intlostsyncen = ch_info->ch_input_cfg.intlostsyncen;
	addr = VIU_INPUT_CFG_CH(ch_id);
	viu_write(addr,input_cfg.dw,opt);

	output_cfg.bit.ch_out_en = ch_info->ch_output_cfg.ch_out_en;
	output_cfg.bit.ch_out_mode = ch_info->ch_output_cfg.ch_out_mode;
	output_cfg.bit.bot_first = ch_info->ch_output_cfg.bot_first;
	output_cfg.bit.line_crop_en = 1;//ch_info->ch_output_cfg.line_crop_en;
	output_cfg.bit.col_crop_en = 1;//ch_info->ch_output_cfg.col_crop_en;
	output_cfg.bit.hsden = ch_info->ch_output_cfg.hsden;
	output_cfg.bit.vdsen = ch_info->ch_output_cfg.vdsen;
	output_cfg.bit.ycsampmode = ch_info->ch_output_cfg.ycsampmode;
	output_cfg.bit.activethdmode = ch_info->ch_output_cfg.activethdmode;
	output_cfg.bit.activelinemode = ch_info->ch_output_cfg.activelinemode;
	output_cfg.bit.downsamplebypass = ch_info->ch_output_cfg.downsamplebypass;
	output_cfg.bit.block0bypass = ch_info->ch_output_cfg.blockbypass[0];
	output_cfg.bit.block1bypass = ch_info->ch_output_cfg.blockbypass[1];
	output_cfg.bit.block2bypass = ch_info->ch_output_cfg.blockbypass[2];
	output_cfg.bit.block3bypass = ch_info->ch_output_cfg.blockbypass[3];
	addr = VIU_OUTPUT_CFG_CH(ch_id);
	viu_write(addr,output_cfg.dw,opt);

	//field_thd.bit.oddthd = ch_info->ch_oddthd;
	//field_thd.bit.eveehd = ch_info->ch_eveehd;
	//addr = VIU_FIELD_THD_CH(ch_id);
	//viu_write(addr,field_thd.dw,opt);

	addr = VIU_DS_CH(ch_id);
	viu_write(addr,ch_info->ch_downsubsample,opt);
}

void _viu_ch_block_cfg(int ch_id,viu_ch_info	*ch_info,uint8_t opt)
{
	uint32_t addr = 0;
	viu_ch_block_start start;
	viu_ch_block_size size;
	viu_ch_block_color color;
	start.dw=0;
	size.dw=0;
	color.dw=0;
	start.bit.startx = ch_info->ch_block_info[0].b_startx;
	start.bit.starty = ch_info->ch_block_info[0].b_starty;
	size.bit.width =ch_info->ch_block_info[0].b_w>0?ch_info->ch_block_info[0].b_w-1:0;
	size.bit.heigh = ch_info->ch_block_info[0].b_h>0?ch_info->ch_block_info[0].b_h-1:0;
	color.bit.y = ch_info->ch_block_info[0].b_color_y;
	color.bit.cb = ch_info->ch_block_info[0].b_color_u;
	color.bit.cr = ch_info->ch_block_info[0].b_color_v;
	addr = VIU_BLOCK0_START_CH(ch_id);
	viu_write(addr,start.dw,opt);
	addr = VIU_BLOCK0_SIZE_CH(ch_id);
	viu_write(addr,size.dw,opt);
	addr = VIU_BLOCK0_COLOR_CH(ch_id);
	viu_write(addr,color.dw,opt);

	start.dw=0;
	size.dw=0;
	color.dw=0;
	start.bit.startx = ch_info->ch_block_info[1].b_startx;
	start.bit.starty = ch_info->ch_block_info[1].b_starty;
	size.bit.width =ch_info->ch_block_info[1].b_w>0?ch_info->ch_block_info[1].b_w-1:0;
	size.bit.heigh = ch_info->ch_block_info[1].b_h>0?ch_info->ch_block_info[1].b_h-1:0;
	color.bit.y = ch_info->ch_block_info[1].b_color_y;
	color.bit.cb = ch_info->ch_block_info[1].b_color_u;
	color.bit.cr = ch_info->ch_block_info[1].b_color_v;
	addr = VIU_BLOCK1_START_CH(ch_id);
	viu_write(addr,start.dw,opt);
	addr = VIU_BLOCK1_SIZE_CH(ch_id);
	viu_write(addr,size.dw,opt);
	addr = VIU_BLOCK1_COLOR_CH(ch_id);
	viu_write(addr,color.dw,opt);

	start.dw=0;
	size.dw=0;
	color.dw=0;
	start.bit.startx = ch_info->ch_block_info[2].b_startx;
	start.bit.starty = ch_info->ch_block_info[2].b_starty;
	size.bit.width =ch_info->ch_block_info[2].b_w>0?ch_info->ch_block_info[2].b_w-1:0;
	size.bit.heigh = ch_info->ch_block_info[2].b_h>0?ch_info->ch_block_info[2].b_h-1:0;
	color.bit.y = ch_info->ch_block_info[2].b_color_y;
	color.bit.cb = ch_info->ch_block_info[2].b_color_u;
	color.bit.cr = ch_info->ch_block_info[2].b_color_v;
	addr = VIU_BLOCK2_START_CH(ch_id);
	viu_write(addr,start.dw,opt);
	addr = VIU_BLOCK2_SIZE_CH(ch_id);
	viu_write(addr,size.dw,opt);
	addr = VIU_BLOCK2_COLOR_CH(ch_id);
	viu_write(addr,color.dw,opt);

	start.dw=0;
	size.dw=0;
	color.dw=0;
	start.bit.startx = ch_info->ch_block_info[3].b_startx;
	start.bit.starty = ch_info->ch_block_info[3].b_starty;
	size.bit.width =ch_info->ch_block_info[3].b_w>0?ch_info->ch_block_info[3].b_w-1:0;
	size.bit.heigh = ch_info->ch_block_info[3].b_h>0?ch_info->ch_block_info[3].b_h-1:0;
	color.bit.y = ch_info->ch_block_info[3].b_color_y;
	color.bit.cb = ch_info->ch_block_info[3].b_color_u;
	color.bit.cr = ch_info->ch_block_info[3].b_color_v;
	addr = VIU_BLOCK3_START_CH(ch_id);
	viu_write(addr,start.dw,opt);
	addr = VIU_BLOCK3_SIZE_CH(ch_id);
	viu_write(addr,size.dw,opt);
	addr = VIU_BLOCK3_COLOR_CH(ch_id);
	viu_write(addr,color.dw,opt);
}

static void _viu_enc_cfg(viu_enc_info	*viu_enc,uint8_t opt)
{
	uint32_t addr = 0;
	viu_ec_1d_gld gld;
	viu_ec_1d_rc_cfg0 cfg0;
	viu_ec_1d_rc_cfg1 cfg1;
	viu_ec_1d_rc_cfg2 cfg2;
	viu_ec_1d_rc_cfg3 cfg3;
	viu_ec_1d_rc_cfg4 cfg4;
	gld.dw = 0;
	cfg0.dw = 0;
	cfg1.dw = 0;
	cfg2.dw = 0;
	cfg3.dw = 0;
	cfg4.dw = 0;

	gld.bit.cmpen = viu_enc->cmpen;
	gld.bit.onlyy = viu_enc->onlyy;
	gld.bit.bytemode = viu_enc->bytemode;
	addr = VIU_EC0_1D_GLD_INFO;
	viu_write(addr,gld.dw,opt);

	cfg0.bit.bitsdiffthr0 = viu_enc->bitsdiffthr0;
	addr = VIU_EC0_1D_RC_CFG0;
	viu_write(addr,cfg0.dw,opt);

	cfg1.bit.bitsdiffthr1 = viu_enc->bitsdiffthr1;
	cfg1.bit.bitsdiffthr2 = viu_enc->bitsdiffthr2;
	addr = VIU_EC0_1D_RC_CFG1;
	viu_write(addr,cfg1.dw,opt);
	
	cfg2.bit.rawbitpnt = viu_enc->rawbitpnt;
	cfg2.bit.smththr = viu_enc->smththr;
	cfg2.bit.stillthr = viu_enc->stillthr;
	addr = VIU_EC0_1D_RC_CFG2;
	viu_write(addr,cfg2.dw,opt);

	cfg3.bit.smthpixnumthr = viu_enc->smthpixnumthr;
	cfg3.bit.stillpixnumthr = viu_enc->stillpixnumthr;
	cfg3.bit.smthpixnumblkthr = viu_enc->smthpixnumblkthr;
	cfg3.bit.graydiffthr = viu_enc->graydiffthr;
	addr = VIU_EC0_1D_RC_CFG3;
	viu_write(addr,cfg3.dw,opt);

	cfg4.bit.graypixnumthr = viu_enc->graypixnumthr;
	addr = VIU_EC0_1D_RC_CFG4;
	viu_write(addr,cfg4.dw,opt);
}

void viu_mirr_enc_bypass_cfg(viu_cfg_info *info,uint8_t opt)
{
	uint32_t addr = 0;
	uint32_t value = 0xffff;
	int i=0;
	addr = VIU_EC0_CFG_BYPASS;

	if(info->cmp_en){
		value &=0xff00;
		for(i=0;i<VIU_CHN_MAX;i++){
			if(info->ch_info[i].field_sensor_flag){
				value |= BIT(i);
			}
		}
	}
	for(i=0;i<VIU_CHN_MAX;i++){
		if(info->ch_info[i].mirr_en){
			value &= (~(BIT(i)<<8));
		}
	}
	viu_write(addr,value,opt);
}

static void _viu_stride_cfg(int ch_id,viu_ch_info *ch_info,uint8_t opt)
{
	uint32_t addr = 0;
	viu_ec_stride stride;
	stride.dw = 0;
	stride.bit.ystride = ch_info->y_stride;
	stride.bit.cstride = ch_info->c_stride;
	addr = VIU_EC0_STRIDE(ch_id);
	viu_write(addr,stride.dw,opt);
}
void viu_disable_all_reg(uint8_t opt)
{	
	int i=0;
	struct viu_dts_info *dts_info = get_dts_info();
	uint32_t base_addr = dts_info->viu_base;
	if(opt == VIU_LLD_OPT_SLAVE)
		base_addr = dts_info->viu_lite_base;

	d_inf(D_INF_INFO,"viu%d_disable_all_reg\n",opt);
	viu_reg_write(base_addr+VIU_CH_ENABLE, 0x0); //ch disable
	viu_reg_write(base_addr+VIU_CLK_ENABLE, 0xff); //clk enable to make reg can set
	viu_reg_clear_bit(base_addr+VIU_PORT0_CAP, BIT(0)); //port 0 cap disable
	viu_reg_clear_bit(base_addr+VIU_PORT1_CAP, BIT(0)); //port 1 cap disable
	for(i=0;i<VIU_CHN_MAX;i++)
	{
		viu_reg_clear_bit(base_addr+VIU_OUTPUT_CFG_CH(i), BIT(0)); //chi output disable
	}
}

static void viu_ch_disable(int ch_id,uint8_t opt)
{
	struct viu_dts_info *dts_info = get_dts_info();
	if(opt == VIU_LLD_OPT_MASTER){
		viu_reg_clear_bit_nolog(dts_info->viu_base+VIU_CH_ENABLE,BIT(ch_id));
	}
	else{
		viu_reg_clear_bit_nolog(dts_info->viu_lite_base+VIU_CH_ENABLE,BIT(ch_id));
	}
}


int viu_set_stream_port(viu_cfg_info * cfg_info,uint8_t opt,uint8_t port_id,uint8_t on)
{
	uint32_t offset_addr = VIU_PORT0_CAP;
	struct viu_dts_info *dts_info = get_dts_info();
	uint32_t base_addr = dts_info->viu_base;
	if(opt == VIU_LLD_OPT_SLAVE)
		base_addr = dts_info->viu_lite_base;
	if(port_id == VIU_LLD_PORT1)
		offset_addr = VIU_PORT1_CAP;
	if(on){
		cfg_info->port_info[port_id].port_cap.capen = 1;
		viu_reg_set_bit(base_addr+offset_addr,BIT(0));
	}
	else{
		cfg_info->port_info[port_id].port_cap.capen = 0;
		viu_reg_clear_bit(base_addr+offset_addr,BIT(0));
	}

	return 0;
}

int viu_force_streamoff_chn(viu_cfg_info * cfg_info,uint8_t opt,uint32_t chnopt_bitmap)
{
	int i=0;
	viu_ch_info *ch_info=NULL;
	for(i=0;i<VIU_CHN_MAX;i++){
		if(chnopt_bitmap & BIT(i)){
			ch_info = &cfg_info->ch_info[i];
			viu_ch_directmode_en(i,opt);
			viu_ch_output_en(cfg_info,i,opt,0);
			ch_info->ch_stop_state = VIUSTOP_EOF_END_STOP;
			viu_ch_disable(i,opt);
			d_inf(D_INF_INFO,"viu%d_chn%d,force stop chn\n",opt,i);
		}
	}
	
	return 0;
}

int viu_set_chn_disirqmode(viu_cfg_info * cfg_info,uint8_t opt,uint32_t chnopt_bitmap,uint8_t on)
{
	int i=0;
	viu_ch_info *ch_info=NULL;
	for(i=0;i<VIU_CHN_MAX;i++){
		if(chnopt_bitmap & BIT(i)){
			ch_info = &cfg_info->ch_info[i];
			ch_info->dis_irq = on;
		}
	}
	return 0;
}

int viu_set_stream_chn(viu_cfg_info * cfg_info,uint8_t opt,uint32_t chnopt_bitmap,uint8_t on)
{
	int i=0;
	viu_ch_info *ch_info=NULL;

	if(on){
		for(i=0;i<VIU_CHN_MAX;i++){
			if(chnopt_bitmap & BIT(i)){
				viu_ch_output_en(cfg_info,i,opt,1);
				viu_ch_shadowmode_en(i,opt);
			}
		}
		_viu_ch_enable_set(cfg_info->ch_enable,opt);
	}else{
		for(i=0;i<VIU_CHN_MAX;i++){
			if(chnopt_bitmap & BIT(i)){
				ch_info = &cfg_info->ch_info[i];
				if(ch_info->ch_en){
					ch_info->ch_stop_state = VIUSTOP_START_STOP;
					d_inf(D_INF_INFO,"viu%d_chn%d,stopstate:%s-->%s\n",opt,i,"NO_STOP","START_STOP");
				}else{
					ch_info->ch_stop_state = VIUSTOP_EOF_END_STOP;
					d_inf(D_INF_INFO,"viu%d_chn%d,channel alreay stop stopstate:%s\n",opt,i,"END_STOP");
				}
			}
		}
	}
	return 0;
}

void viu_wait_stream_stop(viu_cfg_info * cfg_info,uint8_t opt,uint32_t chnopt_bitmap,int waitcnt)
{
	int i=0;
	int wait_cnt = 0;
	viu_ch_info *ch_info=NULL;

	for(i=0;i<VIU_CHN_MAX;i++){
		if(chnopt_bitmap & BIT(i)){
			ch_info = &cfg_info->ch_info[i];
			if(ch_info->dis_irq){
				continue;
			}
			while (ch_info->ch_stop_state != VIUSTOP_EOF_END_STOP) {
			    msleep(8);
			    if (wait_cnt++ > waitcnt) {
			        d_inf(D_INF_INFO,"viu%d_chn%d,waiting stop timeout\n",opt,i);
					viu_ch_directmode_en(i,opt);
					viu_ch_output_en(cfg_info,i,opt,0);
			        break;
			    }
			}
			viu_ch_disable(i,opt);
		}
	}
	d_inf(D_INF_INFO,"viu%d stopstate:wait_stream_stop finish\n",opt);
}
void viu_set_glb_cfg_to_reg(viu_cfg_info *info,uint8_t opt)
{
	_viu_pkg_mode_set(0,opt);
	//_viu_dmu_priopity_set(info->dmu_priority);
	_viu_user_set(&info->viu_testmode,opt);
	_viu_ch_disable_set(opt);
	if(info->cmp_en){
		_viu_enc_cfg(&info->viu_enc,opt);
		viu_eco_clear(opt);
	}
	_viu_clk_reg_set(info->clk_enable,opt);
	return;
}

static int viu_port_dll_proc(uint8_t port_id,uint32_t delay)
{
	struct viu_dts_info *dts_info = get_dts_info();
	uint32_t base_addr = dts_info->viu_base;
	uint32_t offset_port_cap = VIU_PORT0_CAP;
	uint32_t offset_dll_ctl = VIU_DLL0_IN_CTRL;
	uint32_t offset_dll_info = VIU_DLL0_IN_INFO;
	uint32_t offset_dll_status = VIU_DLL0_OUT_STATUS;
	uint32_t dll_status=0;

	int wait_cnt = 0;

	if(port_id == VIU_LLD_PORT1){
		offset_port_cap = VIU_PORT1_CAP;
		offset_dll_ctl = VIU_DLL1_IN_CTRL;
		offset_dll_info = VIU_DLL1_IN_INFO;
		offset_dll_status = VIU_DLL1_OUT_STATUS;
	}
	d_inf(D_INF_INFO,"viu_port_dll_proc:port%d,delay:%d\n",port_id,delay);
	//dll cfg step
	//1 dataclkgate=0，dllbypass=0：VIU reg PORT0_CAP (0x58) bit24-->0, bit16-->0
	viu_reg_clear_bit(base_addr+offset_port_cap,BIT(24)+BIT(16));//port0 cap
	
	//2 VIU reg dll0_in_ctrl 0x68, cfg to 0x0, then cfg to 0x4204
	viu_reg_write(base_addr+offset_dll_ctl, 0x0);//dll0 in ctrl
	viu_reg_write(base_addr+offset_dll_ctl, 0x4204);//dll0 in ctrl

	//3 sel dll refclk from Dataclkin(from AD)
	viu_reg_clear_bit(base_addr+offset_port_cap,BIT(8));//port0 cap

	//4 dllclkgate=1, VIU reg PORT0_CAP (0x58) bit12-->1,SEL EDGEMODE TO double mode
	viu_reg_set_bit(base_addr+offset_port_cap,BIT(12)+BIT(4));//port0 cap
	
	//5,set data clk delay:REG[0x78]=0x30. Note:not stable region:[65-108],[197-240]
	viu_reg_write(base_addr+offset_dll_info, 42);//dll0 in ctrl

	//6 VIU reg dll0_in_ctrl 0x68, cfg to 0x5204
	viu_reg_write(base_addr+offset_dll_ctl, 0x5204);//dll0 in ctrl

	//7 wait dll lock interrupt, or VIU reg DLL0_OUT_STATUS 0x88 bit0 = 1
	dll_status = viu_reg_read(base_addr+offset_dll_status);
	while ((dll_status&BIT(0)) == 0) {
	    msleep(10);
	    if (wait_cnt++ > 50) {
	        d_inf(D_INF_ERR,"port%d,can not lock\n",port_id);
	        return -1;
	    }
		dll_status = viu_reg_read(base_addr+offset_dll_status);
	}
	d_inf(D_INF_INFO,"viu_port_dll_proc:port%d,dll locked.status:0x%x\n",port_id,dll_status);
	//8 resync dll VIU reg dll0_in_ctrl 0x68, cfg to 0x7204, then cfg to 0x5205
	viu_reg_write(base_addr+offset_dll_ctl, 0x7204);//dll0 in ctrl
	viu_reg_write(base_addr+offset_dll_ctl, 0x5205);//dll0 in ctrl
	mdelay(1);
	//9 dataclkgate=1：VIU reg PORT0_CAP (0x58) bit24-->1
	viu_reg_set_bit(base_addr+offset_port_cap,BIT(24));//port0 cap

	return 0;
}

void viu_set_port_cfg_to_reg(viu_cfg_info *info,uint8_t opt,uint8_t port_id)
{
	_viu_dll_set(port_id,&info->port_info[port_id].port_dll,opt);

	_viu_port_cap_set(port_id,&info->port_info[port_id].port_cap,opt);

	_viu_port_cfg_set(&info->port_info[0].port_cfg,&info->port_info[1].port_cfg,opt);
	
	if(!viu_testmode_is_en(info) && opt == VIU_LLD_OPT_MASTER && info->port_info[port_id].port_cap.edgemode == CLK_EDGE_DOUBLE){
		viu_port_dll_proc(port_id,info->port_info[port_id].port_dll.data_clk_delay);
	}
}

void viu_set_chn_cfg_to_reg(viu_cfg_info *info,uint8_t opt,uint32_t chnopt_bitmap)
{
	int i=0;
	for(i=0;i<VIU_CHN_MAX;i++)
	{
		if(chnopt_bitmap & BIT(i)){
			d_inf(D_INF_INFO,"viu%d set chn%d\n",opt,i);
			viu_ch_output_en(info,i,opt,0);
			viu_ch_directmode_en(i,opt);
			_viu_ch_cfg(i,&info->ch_info[i],opt);
			_viu_ch_block_cfg(i,&info->ch_info[i],opt);
			_viu_stride_cfg(i,&info->ch_info[i],opt);
		}
	}
	viu_mirr_enc_bypass_cfg(info,opt);
}


void viu_read_cur_pkg_reg(int ch_id,uint8_t opt)
{
	uint32_t addr = viu_read(VIU_PKG0_ADDR_CUR+4*ch_id,opt);
	d_inf(D_INF_INFO,"ch%d,cur_pkgaddr:%x\n",ch_id,addr);
}
int viu_read_detect_high(int ch_id,uint8_t opt,uint16_t cfg_h,uint8_t field_flag)
{
	uint32_t heigh = viu_read(VIU_HEIGH_CH(ch_id),opt);
	uint16_t frame_high = (heigh&0x0000ffff)+1;
	uint16_t EvenHeigh = ((heigh>>16)&0x0000ffff)+1;
	if(field_flag){
		if(cfg_h < frame_high || cfg_h<EvenHeigh){
			d_inf(D_INF_INFO,"viu%d_ch%d,cfg_h:%d,EvenHeigh:%d,oddh:%d\n",opt,ch_id,cfg_h,EvenHeigh,frame_high);
			return 1;
		}
	}else{
		if(cfg_h < frame_high){
			d_inf(D_INF_INFO,"viu%d_ch%d,cfg_h:%d,frame_high:%d\n",opt,ch_id,cfg_h,frame_high);
			return 1;
		}
	}
	return 0;
}

void viu_read_ch_info(int ch_id,uint8_t opt)
{
	uint32_t width = viu_read(VIU_WIDTH_CH(ch_id),opt);
	uint32_t heigh = viu_read(VIU_HEIGH_CH(ch_id),opt);
	uint32_t piccnt = viu_read(VIU_PIC_CNT_CH(ch_id),opt);
	uint32_t ysum = viu_read(VIU_Y_SUM_CH(ch_id),opt);
	uint32_t debugsize = viu_read(VIU_DEBUG_SIZE_CH(ch_id),opt);
	uint32_t port_status = viu_read(VIU_PORT_STATUS,opt);
	viu_ch_status status;
	status.dw = viu_read(VIU_STATUS_CH(ch_id),opt);
	//d_inf(D_INF_INFO,"ptsidx:%d,mengbanidx:%d\n",status.bit.ptsidx,status.bit.spridx);
	d_inf(D_INF_INFO,"port_status:%x,ch%d_status:0x%08x,w:0x%08x,h:0x%08x,piccnt:0x%08x,ysum:0x%08x,debugsize:0x%08x\n",port_status,
			ch_id,status.dw,width,heigh,piccnt,ysum,debugsize);
}
void viu_get_pts_maskidx(int ch_id,uint8_t opt,uint8_t *ptsidx,uint8_t *maskidx,uint8_t *field_e_o_flag)
{
	viu_ch_status status;
	status.dw = viu_read(VIU_STATUS_CH(ch_id),opt);
	*ptsidx = status.bit.ptsidx;
	*maskidx = status.bit.spridx;
	*field_e_o_flag = status.bit.fldcur;
}

uint32_t viu_get_ch_piccnt(int ch_id,uint8_t opt)
{
	uint32_t cnt;
	cnt = viu_read(VIU_PIC_CNT_CH(ch_id),opt);
	//d_inf(D_INF_INFO,"viu%d,ch%d:piccnt%d\n",opt,ch_id,cnt);
	return cnt;
}

/*
n=0~11,通道0记录连续4帧（场）PTS信息：
PTS0_0，PTS0_1，MetaData0,//采用64bit PTS，_0代表低32bit，_1代表高32bit
 PTS1_0，PTS1_1，MetaData1,
 PTS2_0，PTS2_1，MetaData2,
 PTS3_0，PTS3_1，MetaData3,
*/
void viu_read_ch_pts(uint8_t ch_id,uint8_t opt,uint8_t pts_id,uint32_t *pts_h,uint32_t *pts_l,uint32_t *matadata)
{
	int reg_offset=12*4*ch_id;
	if(pts_id>3){
		d_inf(D_INF_ERR,"viu%d_chn%d ptsid err:%d\n",opt,ch_id,pts_id);
	}
	*pts_l = viu_read(VIU_CH_PTS+reg_offset+pts_id*12,opt);
	*pts_h = viu_read(VIU_CH_PTS+reg_offset+pts_id*12+4,opt);
	*matadata = viu_read(VIU_CH_PTS+reg_offset+pts_id*12+8,opt);
	//d_inf(D_INF_INFO,"viu%d_chn%d:PTS_low:0x%08x,PTS_high:0x%08x,matadata:0x%08x\n",opt,ch_id,*pts_l,*pts_h,*matadata);
}
void viu_eco_clear(uint8_t opt)
{
	uint32_t addr = VIU_EC0_CLEAR;
	viu_write(addr,0x1,opt);
}

