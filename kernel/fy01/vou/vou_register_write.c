#include "vou_proc.h"
#include "vou_register_define.h"
#include "vou_register_list.h"
#include "vou_register_write.h"
#include "vou_osal.h"

#ifdef REGBUF
#define CEIL 0x1600
#define GROUP 0x20
int8_t regbufidx[CEIL/GROUP];
uint8_t regbufdata[GROUP*22];
uint8_t dsdgcnt, dhdgcnt;

void vou_dev_init_regbufidx(vou_cfg_t *context)
{
	int i;
	int gidx = 0;
	memset(regbufidx, -1, sizeof(regbufidx));
	regbufidx[(DSD_CHN_BASE+HC_BASE_OFFSET)/GROUP] = gidx++;
	regbufidx[(DSD_CHN_BASE+OSD_BASE_OFFSET)/GROUP] = gidx++;
	regbufidx[(DSD_CHN_BASE+IMG0_OFFSET)/GROUP] = gidx++;
	dsdgcnt = gidx;
	regbufidx[(DHD_CHN_BASE+HC_BASE_OFFSET)/GROUP] = gidx++;
	regbufidx[(DHD_CHN_BASE+OSD_BASE_OFFSET)/GROUP] = gidx++;
	regbufidx[(DHD_CHN_BASE+IMG1_OFFSET)/GROUP] = gidx++;
	for ( i = 0; i < 16; i++ ) {
		regbufidx[(DHD_CHN_BASE+IMG0_OFFSET+IMG_BX_CTRL_OFFSET_STEP*i)/GROUP] = gidx++;
	}
	dhdgcnt = gidx;
	ASSERT(gidx==22);
}

void vou_dev_init_regbufdata(vou_cfg_t *context, vou_dev_idx_e devId)
{
	if ( devId == VOU_DEV_IDX_DSD ) {
		memset((uint8_t*)&regbufdata, 0x0, 0x20*dsdgcnt);
	}
	else if ( devId == VOU_DEV_IDX_DHD ) {
		memset((uint8_t*)&regbufdata + 0x20*dsdgcnt, 0x0, 0x20*(dhdgcnt-dsdgcnt));
	}
}
#else
void vou_dev_init_regbufidx(vou_cfg_t *context)
{
}
void vou_dev_init_regbufdata(vou_cfg_t *context, vou_dev_idx_e devId)
{
}
#endif

static void _vou_dev_write_register(vou_cfg_t *context, vou_dev_idx_e devId, uint32_t offset, uint32_t value)
{
	uint32_t chn_base[VOU_DEV_IDX_NUM] = {
		DHD_CHN_BASE,
		DSD_CHN_BASE
	};

#ifdef REGBUF
	uint32_t addr = chn_base[devId] + offset;
	if ( addr < CEIL ) {
		int gidx = regbufidx[addr/GROUP];
		if ( gidx >= 0 ) {
			uint8_t *slot = (uint8_t*)&regbufdata + gidx * GROUP + addr % GROUP;
			if ( *(uint32_t*)slot == value ) {
//				printm("!0x%04x = 0x%08x\n", (uint32_t)addr, value);
				return;
			}
			else {
				*(uint32_t*)slot = value;
			}
		}
	}
#endif

	vou_write_register(&context->regbase, chn_base[devId], offset, value);
}

static uint32_t _vou_dev_read_register(vou_cfg_t *context, vou_dev_idx_e devId, uint32_t offset)
{
	uint32_t chn_base[VOU_DEV_IDX_NUM] = {
		DHD_CHN_BASE,
		DSD_CHN_BASE
	};

	return vou_read_register(&context->regbase, chn_base[devId], offset);
}

vou_yuv_layer_t *_get_yuv_layer(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId)
{
	if ( devId == VOU_DEV_IDX_DHD ) {
		if ( layerId >= VOU_LAYER_V0B00 && layerId < VOU_LAYER_V0 ) {
			return &context->v0hd[layerId/BLKCNT][layerId%BLKCNT];
		}
		if ( layerId == VOU_LAYER_V1 ) {
			return &context->v1hd;
		}
	}
	else {
		if ( layerId == VOU_LAYER_V0 ) {
			return &context->v0sd;
		}
	}
	return NULL;
}

vou_argb_layer_t *_get_argb_layer(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId)
{
	if ( devId == VOU_DEV_IDX_DHD ||
			devId == VOU_DEV_IDX_DSD ) {
		if ( layerId == VOU_LAYER_OSD ) {
			return &context->devcfg[devId].osd;
		}
		else if ( layerId == VOU_LAYER_HC ) {
			return &context->devcfg[devId].hc;
		}
	}
	return NULL;
}

void set_vga_cfg(vou_cfg_t *context)
{
	vou_hdmi_info_t *info = &context->devcfg[VOU_DEV_IDX_DHD].intf_info.hdmi_info;

	// VDAC for VGA
	analog_write_register(&context->regbase, 0x0, 0x4c, 0x03d403d4);
	analog_write_register(&context->regbase, 0x0, 0x50, 0xa39003d4);
	vou_write_register(&context->regbase, HTV_ENC_BASE, HTV_ENC_POL_OFFSET,
			info->hsync_pol << 1 | info->vsync_pol << 2 | info->de_pol);
}

// the monitor's data, read by the controller over I2C (DDC)
int get_hdmi_edid(vou_cfg_t *context, uint8_t *data, int len)
{
	vou_reg_base_t *regs = &context->regbase;
	int ofs, i, ret = 0;

	for ( ofs = 0; ofs < len; ofs += 8 ) {
		hdmi_write_register(regs, 0x0, 0x7e00, 0x50); // slave address
		hdmi_write_register(regs, 0x0, 0x7e07, 0x0);
		hdmi_write_register(regs, 0x0, 0x7e01, ofs);
		hdmi_write_register(regs, 0x0, 0x7e04, 0x4); // read 8 bytes

		for ( i = 0; i < 10 && !(hdmi_read_register(regs, 0x0, 0x105) & 0x2); i++ )
			msleep(10);
		if ( i == 10 ) {
			printe("%s: no answer for block %d\n", __FUNCTION__, ofs / 8);
			ret = -1;
			break;
		}
		hdmi_write_register(regs, 0x0, 0x105, 0x2);
		for ( i = 0; i < 8; i++ )
			data[ofs + i] = hdmi_read_register(regs, 0x0, 0x7e20 + i);
	}
	return ret;
}

void set_hdmi_cfg(vou_cfg_t *context, bool eb)
{
	uint8_t tmp;
	vou_intf_info_t *intf_info = &context->devcfg[VOU_DEV_IDX_DHD].intf_info;
	const vou_sync_info_t *sync_info = context->device[VOU_DEV_IDX_DHD].sync_info;

	if ( !eb ) { // the PHY stays in reset
		hdmi_write_register(&context->regbase, 0x0, 0x4005, 0x1);
		return;
	}
	if ( !sync_info )
		return;

	//reset hdmi controller
	tmp = 0xb | hdmi_read_register(&context->regbase, 0x0, 0x4002);
	hdmi_write_register(&context->regbase, 0x0, 0x4002, tmp);
	tmp = (~0xb) & hdmi_read_register(&context->regbase, 0x0, 0x4002);
	hdmi_write_register(&context->regbase, 0x0, 0x4002, tmp);

	topapb_write_register_bit(&context->regbase, 0x0, 0x6c, intf_info->hdmireg2 + 0x40000, 0, 20);
	udelay(1);
	topapb_write_register_bit(&context->regbase, 0x0, 0x6c, intf_info->hdmireg2, 0, 20);

	// DE is active high, and the output is HDMI, not DVI
	hdmi_write_register(&context->regbase, 0x0, 0x1000, 0x18 | (sync_info->Vpol<<6) | (sync_info->Hpol<<5));
	hdmi_write_register(&context->regbase, 0x0, 0x1001, sync_info->Hactvie & 0xFF);
	hdmi_write_register(&context->regbase, 0x0, 0x1002, (sync_info->Hactvie & 0xF00)>>8);
	hdmi_write_register(&context->regbase, 0x0, 0x1003, sync_info->Hblank & 0xFF);
	hdmi_write_register(&context->regbase, 0x0, 0x1004, (sync_info->Hblank & 0x300)>>8);
	hdmi_write_register(&context->regbase, 0x0, 0x1005, sync_info->Vactive & 0xFF);
	hdmi_write_register(&context->regbase, 0x0, 0x1006, (sync_info->Vactive & 0x700)>>8);
	hdmi_write_register(&context->regbase, 0x0, 0x1007, sync_info->Vblank & 0xFF);
	hdmi_write_register(&context->regbase, 0x0, 0x1008, sync_info->Hfront & 0xFF);
	hdmi_write_register(&context->regbase, 0x0, 0x1009, (sync_info->Hfront & 0x700)>>8);
	hdmi_write_register(&context->regbase, 0x0, 0x100a, sync_info->Hsync & 0xFF);
	hdmi_write_register(&context->regbase, 0x0, 0x100b, (sync_info->Hsync & 0x100)>>8);
	hdmi_write_register(&context->regbase, 0x0, 0x100c, sync_info->Vfront & 0xFF);
	hdmi_write_register(&context->regbase, 0x0, 0x100d, sync_info->Vsync & 0xFF);
	hdmi_write_register(&context->regbase, 0x0, 0x1011, 0xC);
	hdmi_write_register(&context->regbase, 0x0, 0x1012, 0x20);

	if ( sync_info->Vactive > 1000 ) {
		hdmi_write_register(&context->regbase, 0x0, 0x1013, 0x51);
		hdmi_write_register(&context->regbase, 0x0, 0x1014, 0x0);
		hdmi_write_register(&context->regbase, 0x0, 0x1015, 0x0);
		hdmi_write_register(&context->regbase, 0x0, 0x1016, 0x3f);
	}
	else {
		hdmi_write_register(&context->regbase, 0x0, 0x1013, 0x21);
		hdmi_write_register(&context->regbase, 0x0, 0x1014, 0xff);
		hdmi_write_register(&context->regbase, 0x0, 0x1015, 0x15);
		hdmi_write_register(&context->regbase, 0x0, 0x1016, 0x0);
	}

	// reset HDMI PHY
	hdmi_write_register(&context->regbase, 0x0, 0x4005, 0x1);
	hdmi_write_register(&context->regbase, 0x0, 0x4005, 0x0);

	if (intf_info->RealPixelRate > 148500000 ) { //when clk freq > 148.5MHz
		analog_write_register(&context->regbase, 0x0, 0x78, 0x001f000f);
		analog_write_register(&context->regbase, 0x0, 0x7c, 0x001f001f);
	}
	else { //when clk freq <= 148.5MHz
		analog_write_register(&context->regbase, 0x0, 0x78, 0x000c000c);
		analog_write_register(&context->regbase, 0x0, 0x7c, 0x000c000c);
	}
}

void set_clk_eb(vou_cfg_t *context)
{
	union _VOU_CHN_CK_EB_tag clk = {};

	clk.mBits.dhd_chn_ck_eb = context->glbcfg.dhd_chn_ck_eb;
	clk.mBits.dsd_chn_ck_eb = context->glbcfg.dsd_chn_ck_eb;
	clk.mBits.vga_if_eb = context->glbcfg.vga_if_eb;
	clk.mBits.hdmi_if_eb = context->glbcfg.hdmi_if_eb;
	vou_write_register(&context->regbase, GLOBAL_BASE, VOU_CHN_CK_EB_OFFSET, clk.dwValue);
}

void set_global(vou_cfg_t *context)
{
	union _VOU_AXI_CFG_tag axi_cfg = {};

	union _ARQOS_LOW_tag      arqos_low      = {};
	union _ARQOS_HIGH_tag     arqos_high     = {};
	union _ARQOS_THR_LOW_tag  arqos_thr_low  = {};
	union _ARQOS_THR_HIGH_tag arqos_thr_high = {};
	union _AWQOS_LOW_tag      awqos_low      = {};
	union _AWQOS_HIGH_tag     awqos_high     = {};
	union _AWQOS_THR_LOW_tag  awqos_thr_low  = {};
	union _AWQOS_THR_HIGH_tag awqos_thr_high = {};

	uint32_t arqos = qos_read_register(&context->regbase, 0x0, 0x0);
	uint32_t awqos = qos_read_register(&context->regbase, 0x0, 0x4);

	axi_cfg.mBits.rch_outstand_cfg = context->glbcfg.rch_outstand_cfg;
	axi_cfg.mBits.wch_outstand_cfg = context->glbcfg.wch_outstand_cfg;
	axi_cfg.mBits.rch_stop = context->glbcfg.rch_stop;
	axi_cfg.mBits.wch_stop = context->glbcfg.wch_stop;
	vou_write_register(&context->regbase, GLOBAL_BASE, VOU_AXI_CFG_OFFSET, axi_cfg.dwValue);

	arqos_low.mBits.qos            = context->glbcfg.arqos_low;
	arqos_high.mBits.qos           = context->glbcfg.arqos_high;
	arqos_thr_low.mBits.threshold  = context->glbcfg.arqos_thr_low;
	arqos_thr_high.mBits.threshold = context->glbcfg.arqos_thr_high;
	awqos_low.mBits.qos            = context->glbcfg.awqos_low;
	awqos_high.mBits.qos           = context->glbcfg.awqos_high;
	awqos_thr_low.mBits.threshold  = context->glbcfg.awqos_thr_low;
	awqos_thr_high.mBits.threshold = context->glbcfg.awqos_thr_high;

	if ( arqos && arqos^0xFFFFFFFF && awqos && awqos^0xFFFFFFFF ) {
		arqos_low.mBits.qos            = ( arqos >> 26 ) & 0xF;
		arqos_high.mBits.qos           = ( arqos >> 22 ) & 0xF;
		arqos_thr_low.mBits.threshold  = ( arqos >> 11 ) & 0x7FF;
		arqos_thr_high.mBits.threshold = arqos & 0x7FF;
		awqos_low.mBits.qos            = ( awqos >> 24 ) & 0xF;
		awqos_high.mBits.qos           = ( awqos >> 20 ) & 0xF;
		awqos_thr_low.mBits.threshold  = ( awqos >> 10 ) & 0x3FF;
		awqos_thr_high.mBits.threshold = awqos & 0x3FF;
	}

// 0x8 << 26 + 0xa << 22 + 0x300 << 11 + 0x600
// 0x7 << 24 + 0xa << 20 + 0x80 << 10 + 0x100
//	printk("qos:%x/%x\n", arqos, awqos);
//	printk("split.qos:%x/%x/%x/%x/%x/%x/%x/%x\n", arqos_low.mBits.qos            , arqos_high.mBits.qos           , arqos_thr_low.mBits.threshold  , arqos_thr_high.mBits.threshold , awqos_low.mBits.qos            , awqos_high.mBits.qos           , awqos_thr_low.mBits.threshold  , awqos_thr_high.mBits.threshold );

	vou_write_register(&context->regbase, GLOBAL_BASE, ARQOS_LOW_OFFSET, arqos_low.dwValue);
	vou_write_register(&context->regbase, GLOBAL_BASE, ARQOS_HIGH_OFFSET, arqos_high.dwValue);
	vou_write_register(&context->regbase, GLOBAL_BASE, ARQOS_THR_LOW_OFFSET, arqos_thr_low.dwValue);
	vou_write_register(&context->regbase, GLOBAL_BASE, ARQOS_THR_HIGH_OFFSET, arqos_thr_high.dwValue);
	vou_write_register(&context->regbase, GLOBAL_BASE, AWQOS_LOW_OFFSET, awqos_low.dwValue);
	vou_write_register(&context->regbase, GLOBAL_BASE, AWQOS_HIGH_OFFSET, awqos_high.dwValue);
	vou_write_register(&context->regbase, GLOBAL_BASE, AWQOS_THR_LOW_OFFSET, awqos_thr_low.dwValue);
	vou_write_register(&context->regbase, GLOBAL_BASE, AWQOS_THR_HIGH_OFFSET, awqos_thr_high.dwValue);
}

void set_work_ctrl(vou_cfg_t *context, vou_dev_idx_e devId, uint8_t force, uint8_t eb)
{
	union _vou_work_ctrl_cfg_tag work_ctrl = {};
	work_ctrl.mBits.force_update_mode = force;
	work_ctrl.mBits.force_update = force;
	work_ctrl.mBits.CHN_work_eb = eb;
	work_ctrl.mBits.v0_path_clr_eb = 1;
	_vou_dev_write_register(context, devId, CHN_WORK_CTRL_OFFSET, work_ctrl.dwValue);
}

void set_update_ctrl(vou_cfg_t *context, vou_dev_idx_e devId, uint32_t ctrl)
{
	_vou_dev_write_register(context, devId, UPDATE_CTRL_OFFSET, ctrl);
}

uint32_t get_update_ctrl(vou_cfg_t *context, vou_dev_idx_e devId)
{
	return _vou_dev_read_register(context, devId, UPDATE_CTRL_OFFSET);
}

uint32_t get_debug1(vou_cfg_t *context, vou_dev_idx_e devId)
{
	return _vou_dev_read_register(context, devId, VOU_DEBUG1_STATE);
}

void set_irq_mask(vou_cfg_t *context, vou_dev_idx_e devId, uint32_t mask)
{
	_vou_dev_write_register(context, devId, CHN_INT_MASK_OFFSET, mask);
}

void set_tve_clamp_info(vou_cfg_t *context)
{
	tve_clamp_info_t *clamp_info = &context->devcfg[VOU_DEV_IDX_DHD].intf_info.clamp_info;
	union _vou_clamp_range_tag range = {};
	union _vou_clamp_offset_tag offset = {};

	range.mBits.level_low = clamp_info->yrgb_black_level;
	range.mBits.level_high = clamp_info->yrgb_white_level;
	range.mBits.blank_level = clamp_info->yrgb_blank_level;
	vou_write_register(&context->regbase, HTV_ENC_BASE, TVE_CLAMP_INFO0_OFFSET, range.dwValue);

	range.mBits.level_low = clamp_info->cbcr_peak_level_low;
	range.mBits.level_high = clamp_info->cbcr_peak_level_high;
	range.mBits.blank_level = clamp_info->cbcr_blank_level;
	vou_write_register(&context->regbase, HTV_ENC_BASE, TVE_CLAMP_INFO1_OFFSET, range.dwValue);

	offset.mBits.ofs0 = clamp_info->yrgb_ofs0;
	offset.mBits.ofs1 = clamp_info->yrgb_ofs1;
	vou_write_register(&context->regbase, HTV_ENC_BASE, TVE_CLAMP_INFO2_OFFSET, offset.dwValue);

	offset.mBits.ofs0 = clamp_info->cbcr_ofs0;
	offset.mBits.ofs1 = clamp_info->cbcr_ofs1;
	vou_write_register(&context->regbase, HTV_ENC_BASE, TVE_CLAMP_INFO3_OFFSET, offset.dwValue);
}

void set_tve_sync_info(vou_cfg_t *context)
{
	tve_sync_t *info = &context->devcfg[VOU_DEV_IDX_DHD].intf_info.tve_sync_info;
	vou_write_register(&context->regbase, HTV_ENC_BASE, TVE_HSYNC_INFO_OFFSET, info->hsync);
	vou_write_register(&context->regbase, HTV_ENC_BASE, TVE_VSYNC_INFO0_OFFSET, info->vsync0);
	vou_write_register(&context->regbase, HTV_ENC_BASE, TVE_VSYNC_INFO1_OFFSET, info->vsync1);
}

void set_tve_fir_cfg(vou_cfg_t *context)
{
	uint8_t bypass = context->devcfg[VOU_DEV_IDX_DHD].intf_info.tve_fir_bypass;
	vou_write_register(&context->regbase, HTV_ENC_BASE, TVE_FIR_CFG_OFFSET, bypass);
}

void set_cvbs_video_info(vou_cfg_t *context)
{
	bool ntsc = context->devcfg[VOU_DEV_IDX_DSD].intf_info.cvbs_ntsc_mode;
	union _cvbs_video_format_tag format = {};
	union _cvbs_video_input_tag input = {};
	union _cvbs_video_output_tag output = {};

	format.mBits.black0ire = 1;
	if ( ntsc ) {
		format.mBits.tvf = 0;
	}
	else {
		format.mBits.tvf = 2;
	}

	input.mBits.field_mode = 0;
	input.mBits.vinf = 1; // BT656

	cvbs_write_register(&context->regbase, CVBS_BASE, CVBS_VIDEO_FORMAT_CTRL_OFFSET, format.dwValue);
	cvbs_write_register(&context->regbase, CVBS_BASE, CVBS_VIDEO_INPUT_CTRL_OFFSET, input.dwValue);
	cvbs_write_register(&context->regbase, CVBS_BASE, CVBS_VIDEO_OUTPUT_CTRL_OFFSET, output.dwValue);
}

void set_chn_cfg(vou_cfg_t *context, vou_dev_idx_e devId)
{
	vou_dev_cfg_t *info = &context->devcfg[devId];
	union _vou_chn_cfg_tag param = {};

	if ( info->dev_info.test_mode_eb ) {
		set_test_pattern_info(context, devId);
	}

	param.mBits.Chn_out_type = info->dev_info.progressive;
	param.mBits.Gray_mode = info->dev_info.gray_mode;
	param.mBits.Test_mode_eb = info->dev_info.test_mode_eb;
	param.mBits.Test_mode = info->dev_info.test_mode;
	if ( !info->dev_info.test_mode_eb ) {
		param.mBits.Img0_layer_eb = info->dev_info.img0_eb;
		param.mBits.OSD_layer_eb = info->dev_info.osd_eb;
		param.mBits.HC_layer_eb = info->dev_info.hc_eb;
		if (VOU_DEV_IDX_DHD == devId) {
			param.mBits.Img1_layer_eb = info->dev_info.img1_eb;
			param.mBits.Layer_sel = info->dev_info.img0_on_top;
		}
	}

	_vou_dev_write_register(context, devId, CHN_CFG_OFFSET, param.dwValue);
}

void set_img_layer_cfg(vou_cfg_t *context, vou_dev_idx_e devId)
{
	union _vou_img_layer_cfg_tag param = {};
	if (VOU_DEV_IDX_DSD == devId)
		return;
	param.mBits.IMG0_Galpha = context->devcfg[devId].dev_info.img0_g_alpha;
	param.mBits.IMG1_Galpha = context->devcfg[devId].dev_info.img1_g_alpha;
	param.mBits.v0_b00_eb = _get_yuv_layer(context, devId, VOU_LAYER_V0B00)->blk_eb;
	param.mBits.v0_b01_eb = _get_yuv_layer(context, devId, VOU_LAYER_V0B01)->blk_eb;
	param.mBits.v0_b02_eb = _get_yuv_layer(context, devId, VOU_LAYER_V0B02)->blk_eb;
	param.mBits.v0_b03_eb = _get_yuv_layer(context, devId, VOU_LAYER_V0B03)->blk_eb;
	param.mBits.v0_b04_eb = _get_yuv_layer(context, devId, VOU_LAYER_V0B10)->blk_eb;
	param.mBits.v0_b05_eb = _get_yuv_layer(context, devId, VOU_LAYER_V0B11)->blk_eb;
	param.mBits.v0_b06_eb = _get_yuv_layer(context, devId, VOU_LAYER_V0B12)->blk_eb;
	param.mBits.v0_b07_eb = _get_yuv_layer(context, devId, VOU_LAYER_V0B13)->blk_eb;
	param.mBits.v0_b08_eb = _get_yuv_layer(context, devId, VOU_LAYER_V0B20)->blk_eb;
	param.mBits.v0_b09_eb = _get_yuv_layer(context, devId, VOU_LAYER_V0B21)->blk_eb;
	param.mBits.v0_b10_eb = _get_yuv_layer(context, devId, VOU_LAYER_V0B22)->blk_eb;
	param.mBits.v0_b11_eb = _get_yuv_layer(context, devId, VOU_LAYER_V0B23)->blk_eb;
	param.mBits.v0_b12_eb = _get_yuv_layer(context, devId, VOU_LAYER_V0B30)->blk_eb;
	param.mBits.v0_b13_eb = _get_yuv_layer(context, devId, VOU_LAYER_V0B31)->blk_eb;
	param.mBits.v0_b14_eb = _get_yuv_layer(context, devId, VOU_LAYER_V0B32)->blk_eb;
	param.mBits.v0_b15_eb = _get_yuv_layer(context, devId, VOU_LAYER_V0B33)->blk_eb;
	_vou_dev_write_register(context, devId, IMG_LAYER_CFG_OFFSET, param.dwValue);
}



void set_bg_info(vou_cfg_t *context, vou_dev_idx_e devId)
{
	vou_bg_color_t *info = &context->devcfg[devId].misc_info.bg_info;
	union _vou_bg_info_yuv_tag yuv = {};
	union _vou_bg_info_rgb_tag rgb = {};

	yuv.mBits.BackgroundY = info->video_yuv.y;
	yuv.mBits.BackgroundCb = info->video_yuv.u;
	yuv.mBits.BackgroundCr = info->video_yuv.v;
	_vou_dev_write_register(context, devId, BG_INFO_YUV_OFFSET, yuv.dwValue);

	if ( devId == VOU_DEV_IDX_DHD ) {
		rgb.mBits.BackgroundR = info->blend_rgb.r;
		rgb.mBits.BackgroundG = info->blend_rgb.g;
		rgb.mBits.BackgroundB = info->blend_rgb.b;
		_vou_dev_write_register(context, devId, BG_INFO_RGB_OFFSET, rgb.dwValue);
	}
}

void set_active_info(vou_cfg_t *context, vou_dev_idx_e devId)
{

	vou_dev_info_t *info = &context->devcfg[devId].dev_info;
	union _vou_active_info_tag param = {};

	param.mBits.Alen = info->width;
	param.mBits.Aline = info->height;
	_vou_dev_write_register(context, devId, ACTIVE_INFO_OFFSET, param.dwValue);
}

void set_blank_info(vou_cfg_t *context, vou_dev_idx_e devId)
{
	vou_blanking_info_t *blank_info = &context->devcfg[devId].intf_info.blank_info;
	union _vou_hblank_info_tag hblank = {};
	union _vou_tfblank_info_tag tfblank = {};
	union _vou_bfblank_info_tag bfblank = {};

	hblank.mBits.Hlen = blank_info->h_len;
	hblank.mBits.StartBLen= blank_info->start_b_len;
	_vou_dev_write_register(context, devId, HBLANK_INFO_OFFSET, hblank.dwValue);

	tfblank.mBits.TVLine = blank_info->tv_line;
	tfblank.mBits.TBLineOfs= blank_info->tb_line_ofs;
	_vou_dev_write_register(context, devId, TF_BLANK_INFO_OFFSET, tfblank.dwValue);

	bfblank.mBits.BVLine = blank_info->bv_line;
	bfblank.mBits.BBLineOfs= blank_info->bb_line_ofs;
	_vou_dev_write_register(context, devId, BF_BLANK_INFO_OFFSET, bfblank.dwValue);
}

void set_clip_info(vou_cfg_t *context, vou_dev_idx_e devId)
{
	vou_clip_info_t *info = &context->devcfg[devId].intf_info.clip_info;
	union _vou_clip_info_tag param = {};

	param.mBits.YRGBClipLow = info->yrgb_clip_low;
	param.mBits.YRGBClipHigh= info->yrgb_clip_high;
	param.mBits.CbCrClipLow = info->uv_clip_low;
	param.mBits.CbCrClipHigh= info->uv_clip_high;
	_vou_dev_write_register(context, devId, CLIP_INFO_OFFSET, param.dwValue);
}

void set_y2r_matrix(vou_cfg_t *context, vou_dev_idx_e devId)
{
	y2r_matrix_t *matrix = &context->devcfg[devId].intf_info.y2r_matrix;
	union _vou_CSC_MATRIX_COEFF_tag coeff0 = {};
	union _vou_CSC_MATRIX_COEFF_tag coeff1 = {};
	union _vou_CSC_MATRIX_COEFF_tag coeff2 = {};
	union _vou_CSC_OFFSET_tag offset = {};

	coeff0.mBits.GY = matrix->coef[0][0] & 0x3ff;
	coeff0.mBits.BCb = matrix->coef[0][1] & 0x3ff;
	coeff0.mBits.RCr = matrix->coef[0][2] & 0x3ff;

	coeff1.mBits.GY = matrix->coef[1][0] & 0x3ff;
	coeff1.mBits.BCb = matrix->coef[1][1] & 0x3ff;
	coeff1.mBits.RCr = matrix->coef[1][2] & 0x3ff;

	coeff2.mBits.GY = matrix->coef[2][0] & 0x3ff;
	coeff2.mBits.BCb = matrix->coef[2][1] & 0x3ff;
	coeff2.mBits.RCr = matrix->coef[2][2] & 0x3ff;

	offset.mBits.GYOfs = matrix->offset[0] & 0x3ff;
	offset.mBits.BcbOfs = matrix->offset[1] & 0x3ff;
	offset.mBits.RcrOfs = matrix->offset[2] & 0x3ff;

	_vou_dev_write_register(context, devId, CSC_MATRIX_COEFF0_OFFSET, coeff0.dwValue);
	_vou_dev_write_register(context, devId, CSC_MATRIX_COEFF1_OFFSET, coeff1.dwValue);
	_vou_dev_write_register(context, devId, CSC_MATRIX_COEFF2_OFFSET, coeff2.dwValue);
	_vou_dev_write_register(context, devId, CSC_MATRIX_OFFSET_OFFSET, offset.dwValue);
}

void set_rim_info(vou_cfg_t *context, vou_dev_idx_e devId)
{
	vou_rim_info_t *info = &context->devcfg[devId].misc_info.rim_info;
	union _vou_IMG_RIM_COLOR_tag rim_color = {};
	union _vou_IMG_RIM_WIDTH_tag rim_width = {};

	//only CHN_DHD support rim
	if (VOU_DEV_IDX_DSD == devId)
		return;

	rim_width.mBits.IMG_RIM_WIDTH = info->width;
	_vou_dev_write_register(context, devId, IMG_RIM_WIDTH_OFFSET, rim_width.dwValue);

	rim_color.mBits.IMG_RIM_C_Y = info->color[0].y;
	rim_color.mBits.IMG_RIM_C_Cr = info->color[0].u;
	rim_color.mBits.IMG_RIM_C_Cb = info->color[0].v;
	_vou_dev_write_register(context, devId, IMG_RIM_COLOR0_OFFSET, rim_color.dwValue);

	rim_color.mBits.IMG_RIM_C_Y = info->color[1].y;
	rim_color.mBits.IMG_RIM_C_Cr = info->color[1].u;
	rim_color.mBits.IMG_RIM_C_Cb = info->color[1].v;
	_vou_dev_write_register(context, devId, IMG_RIM_COLOR1_OFFSET, rim_color.dwValue);
}

void set_test_pattern_info(vou_cfg_t *context, vou_dev_idx_e devId)
{
	pattern_info_t *info = &context->devcfg[devId].misc_info.pattern_info;
	union _vou_chess_info_tag param = {};

	param.mBits.BlockWidth = info->blk_w;
	param.mBits.BlockHeight= info->blk_h;
	_vou_dev_write_register(context, devId, CHESS_INFO_OFFSET, param.dwValue);

	if ( info->color_eb ) {
		_vou_dev_write_register(context, devId, COLOR_BAR_INFO0_OFFSET, info->color[0]);
		_vou_dev_write_register(context, devId, COLOR_BAR_INFO1_OFFSET, info->color[1]);
		_vou_dev_write_register(context, devId, COLOR_BAR_INFO2_OFFSET, info->color[2]);
		_vou_dev_write_register(context, devId, COLOR_BAR_INFO3_OFFSET, info->color[3]);
		_vou_dev_write_register(context, devId, COLOR_BAR_INFO4_OFFSET, info->color[4]);
		_vou_dev_write_register(context, devId, COLOR_BAR_INFO5_OFFSET, info->color[5]);
		_vou_dev_write_register(context, devId, COLOR_BAR_INFO6_OFFSET, info->color[6]);
		_vou_dev_write_register(context, devId, COLOR_BAR_INFO7_OFFSET, info->color[7]);
	}
}

void set_image_block(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId)
{
	vou_yuv_layer_t *img_info = _get_yuv_layer(context, devId, layerId);
	union _vou_IMG_BX_CTRL_tag ctrl = {};
	union _vou_IMG_BX_START_tag start = {};
	union _vou_IMG_BX_SIZE_tag size = {};
	union _vou_IMG0_BX_PITCH_tag pitch = {};
	union _vou_u32_tag addr = {};

	uint32_t base_addr;

	if ( layerId == VOU_LAYER_V0 )
		base_addr = IMG0_OFFSET;
	else if ( layerId == VOU_LAYER_V1 )
		base_addr = IMG1_OFFSET;
	else
		base_addr = IMG0_OFFSET + IMG_BX_CTRL_OFFSET_STEP * layerId;

	ctrl.mBits.format = img_info->format;
	ctrl.mBits.fbc_mode = img_info->compress;
	ctrl.mBits.uv_order = img_info->uv_order;
	if (VOU_DEV_IDX_DHD == devId &&
			layerId <= VOU_LAYER_V0B33 ) {
		ctrl.mBits.rim_en = img_info->rim_eb;
		ctrl.mBits.rim_color_idx = img_info->rim_color_idx;
		ctrl.mBits.scalor_en = img_info->scalar_eb;
	}
	_vou_dev_write_register(context, devId, base_addr + IMG_BX_CTRL_OFFSET, ctrl.dwValue);

	if (VOU_DEV_IDX_DHD == devId &&
			layerId <= VOU_LAYER_V0B33 ) {
		start.mBits.x = img_info->src_x;
		start.mBits.y = img_info->src_y;
		_vou_dev_write_register(context, devId, base_addr + IMG_BX_SRC_START_OFFSET, start.dwValue);
	}

	size.mBits.width = img_info->src_w;
	size.mBits.height = img_info->src_h;
	_vou_dev_write_register(context, devId, base_addr + IMG_BX_SRC_SIZE_OFFSET, size.dwValue);

	pitch.mBits.pitch = img_info->src_pitch;
	if(img_info->compress == 1)
		pitch.mBits.src_orig_height = img_info->src_orig_height;
	_vou_dev_write_register(context, devId, base_addr + IMG_BX_SRC_PITCH_OFFSET, pitch.dwValue);

	addr.mBits.u32val = img_info->y_img;
	_vou_dev_write_register(context, devId, base_addr + IMG_BX_Y_BASE_ADDR_OFFSET, addr.dwValue);

	addr.mBits.u32val = img_info->uv_img;
	_vou_dev_write_register(context, devId, base_addr + IMG_BX_C_BASE_ADDR_OFFSET, addr.dwValue);

	start.mBits.x = img_info->dst_x;
	start.mBits.y = img_info->dst_y;
	_vou_dev_write_register(context, devId, base_addr + IMG_BX_DES_START_OFFSET, start.dwValue);

	if (VOU_DEV_IDX_DHD == devId &&
			layerId <= VOU_LAYER_V0B33 ) {
		addr.mBits.u32val = img_info->y_ot_img;
		_vou_dev_write_register(context, devId, base_addr + IMG_BX_Y_OT_ADDR_OFFSET, addr.dwValue);

		addr.mBits.u32val = img_info->uv_ot_img;
		_vou_dev_write_register(context, devId, base_addr + IMG_BX_C_OT_ADDR_OFFSET, addr.dwValue);
		size.mBits.width = img_info->dst_w;
		size.mBits.height = img_info->dst_h;
#if 0
		static unsigned long timeout = 0UL;
		if ( !timeout ) {
			timeout = jiffies + msecs_to_jiffies(10000);
		}
		else if (time_after(jiffies, timeout)) {
			size.mBits.width = 4;
			size.mBits.height = 4;
			printe("[%d]{%d}trigger err!\n", devId, layerId);
			timeout = jiffies + msecs_to_jiffies(get_random_u32()%20000 + 10000);
		}
#endif
		_vou_dev_write_register(context, devId, base_addr + IMG_BX_DES_SIZE_OFFSET, size.dwValue);
	}
}

void set_image_block_csc(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId)
{
	cm_param_t *cm_info = &_get_yuv_layer(context, devId, layerId)->cm_info;
	union _vou_IMG_BX_CM_PARA0_tag param0 = {};
	union _vou_IMG_BX_CM_PARA1_tag param1 = {};
	union _vou_IMG_BX_CM_PARA2_tag param2 = {};
	union _vou_IMG_BX_CM_PARA3_tag param3 = {};

	uint32_t base_addr;

	if ( layerId == VOU_LAYER_V0 )
		base_addr = IMG0_OFFSET;
	else if ( layerId == VOU_LAYER_V1 )
		base_addr = IMG1_OFFSET;
	else
		base_addr = IMG0_OFFSET + IMG_BX_CTRL_OFFSET_STEP * layerId;

	param0.mBits.brightness = cm_info->brightness;
	param0.mBits.satvxcontrs = cm_info->uvSatvXContrs;
	_vou_dev_write_register(context, devId, base_addr + IMG_BX_CM_PARA0_OFFSET, param0.dwValue);

	if ( cm_info->hueSin < 0 ) {
		param1.mBits.huesinvalue = -cm_info->hueSin;
		param1.mBits.sighuesin = 1;
	}
	else {
		param1.mBits.huesinvalue = cm_info->hueSin;
		param1.mBits.sighuesin = 0;
	}
	if ( cm_info->hueCos < 0 ) {
		param1.mBits.huecosvalue = -cm_info->hueCos;
		param1.mBits.sighuecos = 1;
	}
	else {
		param1.mBits.huecosvalue = cm_info->hueCos;
		param1.mBits.sighuecos = 0;
	}
	_vou_dev_write_register(context, devId, base_addr + IMG_BX_CM_PARA1_OFFSET, param1.dwValue);

	param2.mBits.shth0 = cm_info->sharpThr[0];
	param2.mBits.shth1 = cm_info->sharpThr[1];
	param2.mBits.k0 = cm_info->sharpK[0];
	param2.mBits.k1 = cm_info->sharpK[1];
	_vou_dev_write_register(context, devId, base_addr + IMG_BX_CM_PARA2_OFFSET, param2.dwValue);

	param3.mBits.controffset = cm_info->yContrastOffset;
	param3.mBits.contrslope = cm_info->yContrastSlope;
	_vou_dev_write_register(context, devId, base_addr + IMG_BX_CM_PARA3_OFFSET, param3.dwValue);
}


void set_gui_layer(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId)
{
	union _vou_OSD_CTRL_tag osd_ctrl = {};
	union _vou_OSD_ALPHA_PARA_tag osd_alpha_para = {};
	union _vou_OSD_SRC_START_tag src_start = {};
	union _vou_OSD_SRC_SIZE_tag size = {};
	union _vou_OSD_SRC_PITCH_tag pitch = {};
	union _vou_u32_tag addr = {};
	union _vou_OSD_DES_START_tag des_start = {};

	uint32_t base_addr;

	vou_argb_layer_t *cfg = _get_argb_layer(context, devId, layerId);
	if ( layerId == VOU_LAYER_OSD )
		base_addr = OSD_BASE_OFFSET;
	else if ( layerId == VOU_LAYER_HC )
		base_addr = HC_BASE_OFFSET;

	osd_ctrl.mBits.OSD_in_format = cfg->format;
	osd_ctrl.mBits.OSD_fbc_eb = (VOU_DEV_IDX_DSD != devId && layerId != VOU_LAYER_HC) ? cfg->compress : 0;
	osd_ctrl.mBits.OSD_extend_mode = cfg->extend_mode;
	osd_ctrl.mBits.OSD_byte_order = cfg->byte_order;
	osd_ctrl.mBits.OSD_alpha_order = (cfg->format == E_ARGB8888) ? cfg->alpha_order : 0;
	_vou_dev_write_register(context, devId, base_addr + GUI_CTRL_OFFSET, osd_ctrl.dwValue);

	osd_alpha_para.mBits.OSD_palpha_en = cfg->pixel_alpha_eb;
	osd_alpha_para.mBits.OSD_Pre_multi_en = cfg->pixel_alpha_premultiplied;
	osd_alpha_para.mBits.OSD_Palpha_range = cfg->pixel_alpha_range_255;
	osd_alpha_para.mBits.OSD_Galpha = cfg->glb_alpha;
	osd_alpha_para.mBits.OSD_alpha_v0 = cfg->alpha0;
	osd_alpha_para.mBits.OSD_alpha_v1 = cfg->alpha1;
	_vou_dev_write_register(context, devId, base_addr + GUI_ALPHA_PARA_OFFSET, osd_alpha_para.dwValue);

	if (VOU_DEV_IDX_DSD != devId && layerId != VOU_LAYER_HC) {
		src_start.mBits.OSD_src_st_x = cfg->src_x;
		src_start.mBits.OSD_src_st_y = cfg->src_y;
		_vou_dev_write_register(context, devId, base_addr + GUI_SRC_START_OFFSET, src_start.dwValue);
	}

	size.mBits.OSD_src_width = cfg->src_w;
	size.mBits.OSD_src_height = cfg->src_h;
	_vou_dev_write_register(context, devId, base_addr + GUI_SRC_SIZE_OFFSET, size.dwValue); // osd 13bits, hc: 10bits

	pitch.mBits.OSD_src_pitch = cfg->src_pitch;
	if ( osd_ctrl.mBits.OSD_fbc_eb )
		pitch.mBits.src_orig_height = cfg->src_orig_height;
	_vou_dev_write_register(context, devId, base_addr + GUI_SRC_PITCH_OFFSET, pitch.dwValue); // osd 13bits, hc: 10bits;

	addr.mBits.u32val = cfg->argb_img;
	_vou_dev_write_register(context, devId, base_addr + GUI_BASE_ADDR_OFFSET, addr.dwValue);

	des_start.mBits.OSD_des_st_x = cfg->dst_x;
	des_start.mBits.OSD_des_st_y = cfg->dst_y;
	_vou_dev_write_register(context, devId, base_addr + GUI_DES_START_OFFSET, des_start.dwValue);
}

void set_vou_hdmi_cfg(vou_cfg_t *context)
{
	vou_hdmi_info_t *cfg = &context->devcfg[VOU_DEV_IDX_DHD].intf_info.hdmi_info;
	union _vou_HDMI_CFG_tag hdmi = {};

	hdmi.mBits.HDMI_src = cfg->hdmi_src;
	hdmi.mBits.HDMI_HSYNC_POL = cfg->hsync_pol;
	hdmi.mBits.HDMI_VSYNC_POL = cfg->vsync_pol;
	hdmi.mBits.HDMI_DE_pol = cfg->de_pol;
	hdmi.mBits.HDMI_vtotal_even = cfg->vtotal_even;
	hdmi.mBits.clip_eb = cfg->clip_eb;
	hdmi.mBits.Csc_matrix_sel = cfg->r2y_matrix_sel;
	hdmi.mBits.clip_mode = cfg->clip_mode;
	hdmi.mBits.uv_order = cfg->hdmi_uv_order;
	_vou_dev_write_register(context, VOU_DEV_IDX_DHD, HDMI_CFG_OFFSET, hdmi.dwValue);
}

uint32_t set_wbc(vou_cfg_t *context, vou_dev_idx_e devId)
{
	vou_write_back_layer_t *cfg = &context->devcfg[devId].wb_layer;
	union _vou_WBC_CFG_tag wbc_cfg = {};
	union _vou_WBC_CROP_SRC_START_tag crop_start = {};
	union _vou_WBC_CROP_DES_SIZE_tag des_size = {};
	union _vou_WBC_SCALER_DES_SIZE_tag scaler_size = {};
	union _vou_u32_tag addr = {};


	wbc_cfg.mBits.Wbc_chn_eb = cfg->wbc_eb;
	if ( cfg->wbc_eb ) {
		if (devId == VOU_DEV_IDX_DSD ) {
			wbc_cfg.mBits.Wbc_src_sel = 3;
		}
		else {
			wbc_cfg.mBits.Wbc_src_sel = cfg->wbc_src;
		}

		wbc_cfg.mBits.Wbc_IMG_UV_order = cfg->uv_order;
		wbc_cfg.mBits.Wbc_img_Scaler_en = cfg->wbc_scalar_eb;
		wbc_cfg.mBits.Wbc_img_crop_eb = cfg->wbc_img_crop_eb;
		wbc_cfg.mBits.Wbc_img_format = cfg->format;
		_vou_dev_write_register(context, devId, WBC_CFG_OFFSET, wbc_cfg.dwValue);

		addr.mBits.u32val = cfg->y_img;
		_vou_dev_write_register(context, devId, WBC_Y_BASE_ADDR_OFFSET, addr.dwValue);

		addr.mBits.u32val = cfg->uv_img;
		_vou_dev_write_register(context, devId, WBC_UV_BASE_ADDR_OFFSET, addr.dwValue);

		crop_start.mBits.WBC_Crop_src_st_x = cfg->wbc_crop_x;
		crop_start.mBits.WBC_Crop_src_st_y = cfg->wbc_crop_y;
		_vou_dev_write_register(context, devId, WBC_CROP_SRC_START_OFFSET, crop_start.dwValue);

		des_size.mBits.WBC_crop_des_width = cfg->wbc_crop_width;
		des_size.mBits.WBC_crop_des_height = cfg->wbc_crop_height;
		_vou_dev_write_register(context, devId, WBC_CROP_DES_SIZE_OFFSET, des_size.dwValue);

		scaler_size.mBits.WBC_scaler_des_width = cfg->wbc_scaling_width;
		scaler_size.mBits.WBC_scaler_des_height = cfg->wbc_scaling_height;
		_vou_dev_write_register(context, devId, WBC_SCALER_DES_SIZE_OFFSET, scaler_size.dwValue);
	}
	else {
		_vou_dev_write_register(context, devId, WBC_CFG_OFFSET, wbc_cfg.dwValue);
	}

	return 0;
}

void set_scalar_coef(vou_cfg_t *context, vou_dev_idx_e devId, vou_sc_idx_e sidx)
{
	vou_scaling_coef_t *sc = (VOU_SC_IDX_VIDEO == sidx) ? &context->fetch_sc : &context->wbc_sc;
	union _vou_SC_COEF_tag sc_coef = {};
	uint32_t offset, slot;
	uint32_t i = 0;
	uint32_t j = 0;

	//set h_y table
	slot = 0;
	offset = (VOU_SC_IDX_VIDEO == sidx) ? FETCH_SC_COEFF_H_Y_TAB_OFFSET : WBC_SC_COEFF_H_Y_TAB_OFFSET;
	for (i=0; i<16; i++) {
		for (j=0; j<4; j++) {
			sc_coef.mBits.coef0 = sc->hor_y[i][j*2];
			sc_coef.mBits.coef1 = sc->hor_y[i][j*2+1];
			_vou_dev_write_register(context, devId, offset + slot, sc_coef.dwValue);
			slot += 4;
		}
	}

	//set h_c table
	slot = 0;
	offset = (VOU_SC_IDX_VIDEO == sidx) ? FETCH_SC_COEFF_H_C_TAB_OFFSET : WBC_SC_COEFF_H_C_TAB_OFFSET;
	for (i=0; i<16; i++) {
		for (j=0; j<2; j++) {
			sc_coef.mBits.coef0 = sc->hor_c[i][j*2];
			sc_coef.mBits.coef1 = sc->hor_c[i][j*2+1];
			_vou_dev_write_register(context, devId, offset + slot, sc_coef.dwValue);
			slot += 4;
		}
	}

	//set v_y table
	slot = 0;
	offset = (VOU_SC_IDX_VIDEO == sidx) ? FETCH_SC_COEFF_V_Y_TAB_OFFSET: WBC_SC_COEFF_V_Y_TAB_OFFSET;
	for (i=0; i<16; i++) {
		for (j=0; j<2; j++) {
			sc_coef.mBits.coef0 = sc->vert[i][j*2];
			sc_coef.mBits.coef1 = sc->vert[i][j*2+1];
			_vou_dev_write_register(context, devId, offset + slot, sc_coef.dwValue);
			slot += 4;
		}
	}

}
