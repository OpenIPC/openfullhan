#include "vou_osal.h"
#include "vou_proc.h"
#include "vou_register_define.h"
#include "vou_register_write.h"
#include "vou_register_list.h"
#include "vou_interface.h"

#include "vou_cfg_defaults.c"

uint32_t _layerId_to_rdy(vou_layer_idx_e layerId);
uint32_t _layerId_to_eb_rdy(vou_layer_idx_e layerId);
void _vou_soft_reset(vou_cfg_t *context, vou_dev_idx_e devId);
void _vou_clk_down(vou_cfg_t *context);
void _vou_clk_on(vou_cfg_t *context);
void _apply_update_ctrl(vou_cfg_t *context, vou_dev_idx_e devId, uint32_t ctrl, vou_reg_op_type_e optype);
void _apply_dev_cfg(vou_cfg_t *context, vou_dev_idx_e devId, vou_reg_op_type_e optype);
vou_error_type_e _layer_load_buffer(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId, vou_reg_op_type_e optype, image_buffer_t *buffer, bool *keep_sema);
void _update_buffer(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId, image_buffer_t *buffer);
void _load_buffer(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId, vou_reg_op_type_e optype);
void _unload_buffer(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId, vou_reg_op_type_e optype);
vou_error_type_e _wait_for_pending_status(vou_cfg_t *context, vou_dev_idx_e devId, vou_regset_idx_e start, vou_regset_idx_e endplus1);
vou_error_type_e _vou_dev_kickoff(vou_cfg_t *context, vou_dev_idx_e devId, uint8_t eb);
vou_error_type_e _try_device_kickoff(vou_cfg_t *context, vou_dev_idx_e devId, bool eb);
const vou_sync_info_t * _check_vou_sync_info(vou_dev_idx_e devId, uint16_t width, uint16_t height, uint32_t frame_rate, uint8_t progressive );
vou_hdmi_clk_cfg_t *_check_vou_hdmi_reg(uint32_t PixelRate);
vou_error_type_e _check_buffer_against_layer(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId, image_buffer_t *buffer);
vou_error_type_e _check_layer_against_device(vou_dev_idx_e devId, vou_layer_idx_e layerId);
static inline vou_error_type_e _vou_cmd_enable(vou_cfg_t *context);
static inline vou_error_type_e _vou_cmd_disable(vou_cfg_t *context);
static inline vou_error_type_e _vou_cmd_detect_vo_intf(vou_cfg_t *context, vou_intf_detect_t *det);
static inline vou_error_type_e _vou_cmd_toggle_vo_intf(vou_cfg_t *context, vou_intf_eb_t* intf_eb);
static inline vou_error_type_e _vou_cmd_toggle_dev(vou_cfg_t *context, vou_dev_toggle_t *dev_toggle);
static inline vou_error_type_e _vou_cmd_set_rim_info(vou_cfg_t *context, vou_rim_cfg_t *rim);
static inline vou_error_type_e _vou_cmd_get_dev_output_info(vou_cfg_t *context, vou_dev_output_info_t *output);
static inline vou_error_type_e _vou_cmd_set_dev_output_info(vou_cfg_t *context, vou_dev_output_info_t *output);
static inline vou_error_type_e _vou_cmd_set_galpha_info(vou_cfg_t *context, vou_galpha_info_t *galpha);
static inline vou_error_type_e _vou_cmd_set_graymode_info(vou_cfg_t *context, vou_graymode_info_t *gray);
static inline vou_error_type_e _vou_cmd_set_testmode_info(vou_cfg_t *context, vou_testmode_info_t *testmode);
static inline vou_error_type_e _vou_cmd_set_bg_color(vou_cfg_t *context, vou_bg_color_cfg_t *bg);
static inline vou_error_type_e _vou_cmd_get_video_layer_info(vou_cfg_t *context, vou_video_layer_cfg_t *layerParam);
static inline vou_error_type_e _vou_cmd_set_video_layer_info(vou_cfg_t *context, vou_video_layer_cfg_t *layerParam);
static inline vou_error_type_e _vou_cmd_set_video_layer_csc(vou_cfg_t *context, vou_yuv_csc_cfg_t *csc);
static inline vou_error_type_e _vou_cmd_set_gui_layer_info(vou_cfg_t *context, vou_gui_layer_cfg_t *layerParam);
static inline vou_error_type_e _vou_cmd_get_gui_layer_info(vou_cfg_t *context, vou_gui_layer_cfg_t *layerParam);
static inline vou_error_type_e _vou_cmd_set_wbc_info(vou_cfg_t *context, vou_wbc_cfg_t *layerParam);
static inline vou_error_type_e _vou_cmd_display_image(vou_cfg_t *context, vou_display_buffer_t *display_buffer);
static inline vou_error_type_e _vou_cmd_refresh_layer(vou_cfg_t *context, vou_dev_layer_t *dev_layer);
static inline vou_error_type_e _vou_cmd_register_callbacks(vou_cfg_t *context, vou_register_cb_t *cb);
static inline vou_error_type_e _vou_cmd_extra_set_cursor_pos(vou_cfg_t *context, vou_cursor_pos_t *cur);
static inline vou_error_type_e _vou_cmd_extra_set_zoom_info(vou_cfg_t *context, vou_zoom_info_t *zoom);
static inline vou_error_type_e _vou_cmd_set_hdmi_auto_sample_rate(vou_cfg_t *context, vou_hdmi_audio_info_t *audio);
void _vou_dump_context(vou_cfg_t *context);
void _vou_restore_device(vou_cfg_t *context, vou_dev_idx_e devId);
void _vou_restore_dhd(struct work_struct *ptr);
void _vou_restore_dsd(struct work_struct *ptr);

union _vou_update_ctrl_cfg_tag other_rdy = {
	.mBits.other_update_rdy = 1,
};

uint32_t _layerId_to_rdy(vou_layer_idx_e layerId) // rdy bit to update buffer
{
	union _vou_update_ctrl_cfg_tag update = {};

	switch (layerId) {
		case VOU_LAYER_V0B00:
			update.mBits.v0_b00_update_rdy = 1;
			break;
		case VOU_LAYER_V0B01:
			update.mBits.v0_b01_update_rdy = 1;
			break;
		case VOU_LAYER_V0B02:
			update.mBits.v0_b02_update_rdy = 1;
			break;
		case VOU_LAYER_V0B03:
			update.mBits.v0_b03_update_rdy = 1;
			break;
		case VOU_LAYER_V0B10:
			update.mBits.v0_b10_update_rdy = 1;
			break;
		case VOU_LAYER_V0B11:
			update.mBits.v0_b11_update_rdy = 1;
			break;
		case VOU_LAYER_V0B12:
			update.mBits.v0_b12_update_rdy = 1;
			break;
		case VOU_LAYER_V0B13:
			update.mBits.v0_b13_update_rdy = 1;
			break;
		case VOU_LAYER_V0B20:
			update.mBits.v0_b20_update_rdy = 1;
			break;
		case VOU_LAYER_V0B21:
			update.mBits.v0_b21_update_rdy = 1;
			break;
		case VOU_LAYER_V0B22:
			update.mBits.v0_b22_update_rdy = 1;
			break;
		case VOU_LAYER_V0B23:
			update.mBits.v0_b23_update_rdy = 1;
			break;
		case VOU_LAYER_V0B30:
			update.mBits.v0_b30_update_rdy = 1;
			break;
		case VOU_LAYER_V0B31:
			update.mBits.v0_b31_update_rdy = 1;
			break;
		case VOU_LAYER_V0B32:
			update.mBits.v0_b32_update_rdy = 1;
			break;
		case VOU_LAYER_V0B33:
			update.mBits.v0_b33_update_rdy = 1;
			break;
		case VOU_LAYER_V0:
			update.mBits.v0_update_rdy = 1;
			break;
		case VOU_LAYER_V1:
			update.mBits.v1_update_rdy = 1;
			break;
		case VOU_LAYER_OSD:
			update.mBits.osd_update_rdy = 1;
			break;
		case VOU_LAYER_HC:
			update.mBits.hc_update_rdy = 1;
			break;
		case VOU_LAYER_WBC:
			update.mBits.wbc_update_rdy = 1;
			break;
		default:
			break;
	}

	return update.dwValue;
}

uint32_t _layerId_to_eb_rdy(vou_layer_idx_e layerId) // rdy bit to turn on/off layer
{
	union _vou_update_ctrl_cfg_tag update = {};

	switch (layerId) {
		case VOU_LAYER_V0B00:
		case VOU_LAYER_V0B01:
		case VOU_LAYER_V0B02:
		case VOU_LAYER_V0B03:
		case VOU_LAYER_V0B10:
		case VOU_LAYER_V0B11:
		case VOU_LAYER_V0B12:
		case VOU_LAYER_V0B13:
		case VOU_LAYER_V0B20:
		case VOU_LAYER_V0B21:
		case VOU_LAYER_V0B22:
		case VOU_LAYER_V0B23:
		case VOU_LAYER_V0B30:
		case VOU_LAYER_V0B31:
		case VOU_LAYER_V0B32:
		case VOU_LAYER_V0B33:
		case VOU_LAYER_V0:
		case VOU_LAYER_V1:
		case VOU_LAYER_OSD:
		case VOU_LAYER_HC:
			update.mBits.other_update_rdy = 1;
			break;
		case VOU_LAYER_WBC:
			update.mBits.wbc_update_rdy = 1;
			break;
		default:
			update.mBits.other_update_rdy = 1;
			break;
	}

	return update.dwValue;
}

void _vou_soft_reset(vou_cfg_t *context, vou_dev_idx_e devId)
{
	int32_t tmp, bits = 0;
	printm("%s[%d]\n", __FUNCTION__, devId);

	if ( devId == VOU_DEV_IDX_DHD ) {
		bits = BIT(3) | BIT(0);
	}
	else if ( devId == VOU_DEV_IDX_DSD ) {
		bits = BIT(2) | BIT(1);
	}

	tmp = apb_read_register(&context->regbase, APB_BASE, OFFSET_SOFT_RST_CFG);
	tmp |= bits;
	apb_write_register(&context->regbase, APB_BASE, OFFSET_SOFT_RST_CFG, tmp);
	tmp = apb_read_register(&context->regbase, APB_BASE, OFFSET_SOFT_RST_CFG);
	tmp &= ~bits;
	apb_write_register(&context->regbase, APB_BASE, OFFSET_SOFT_RST_CFG, tmp);
	vou_dev_init_regbufdata(context, devId);
}

void _vou_clk_down(vou_cfg_t *context)
{
	int32_t tmp;
	printm("%s\n", __FUNCTION__);
	tmp = apb_read_register(&context->regbase, APB_BASE, OFFSET_CKG_CFG);
	tmp &= ~0x3a5b;
	apb_write_register(&context->regbase, APB_BASE, OFFSET_CKG_CFG, tmp);
}

void _vou_clk_on(vou_cfg_t *context)
{
	int32_t tmp;
	printm("%s\n", __FUNCTION__);
	tmp = apb_read_register(&context->regbase, APB_BASE, OFFSET_CKG_CFG);
	tmp |= 0x3a5b;  // vou clock: 24M/100M/330M/[400M]
	apb_write_register(&context->regbase, APB_BASE, OFFSET_CKG_CFG, tmp);
	topclk_write_register_bit(&context->regbase, 0x200, 0x24, 0x3, 0, 2); // vio sys clock: ddr read rate ( share with viu ) 24M/100M/200M/[333.3M]
}

vou_error_type_e vou_init_context(vou_cfg_t *context)
{
	int i, j;

	IN_D;

	MEMCPY_STRUCT(context->glbcfg, _glb);

	ZERO_FILL_STRUCT(context->devcfg);
	MEMCPY_STRUCT(context->devcfg[VOU_DEV_IDX_DHD].dev_info, _a_dev_info);
	MEMCPY_STRUCT(context->devcfg[VOU_DEV_IDX_DHD].intf_info.clamp_info, _clamp_info);
	MEMCPY_STRUCT(context->devcfg[VOU_DEV_IDX_DHD].intf_info.clip_info, _clip_info);
	context->devcfg[VOU_DEV_IDX_DHD].intf_info.tve_fir_bypass = 1;
	MEMCPY_STRUCT(context->devcfg[VOU_DEV_IDX_DHD].intf_info.hdmi_info, _hdmi_info);
	MEMCPY_STRUCT(context->devcfg[VOU_DEV_IDX_DHD].intf_info.y2r_matrix, _y2r_matrix);
	context->devcfg[VOU_DEV_IDX_DHD].irq_mask = 0x0003fe0c;

	MEMCPY_STRUCT(context->devcfg[VOU_DEV_IDX_DSD].dev_info, _a_dev_info);
	MEMCPY_STRUCT(context->devcfg[VOU_DEV_IDX_DSD].intf_info.clip_info, _dsd_clip_info);
	MEMCPY_STRUCT(context->devcfg[VOU_DEV_IDX_DSD].intf_info.y2r_matrix, _y2r_matrix);
	context->devcfg[VOU_DEV_IDX_DSD].irq_mask = 0x0000060c;

	MEMCPY_STRUCT(context->fetch_sc, _fetch_sc);
	MEMCPY_STRUCT(context->wbc_sc, _wbc_sc);

	ZERO_FILL_STRUCT(context->intf_eb);
	for ( i = 0; i < VOU_DEV_IDX_NUM; i++ ) {
		for ( j = 0; j < VOU_REGSET_IDX_NUM; j++ ) {
			context->regsets[i][j].initialized =
			context->regsets[i][j].pending_wait_shadow =
			context->regsets[i][j].wait_shadow_layer_eb =
			context->regsets[i][j].pending_shadow_update =
			context->regsets[i][j].pending_switch_off = false;
			context->regsets[i][j].arg = 0x0;
		}
	}
	ZERO_FILL_STRUCT(context->device);
	ZERO_FILL_STRUCT(context->layer);
	ZERO_FILL_STRUCT(context->postponed);

	_vou_clk_on(context);

	OUT_D;
	return VOU_ERR_NONE;
}

void _apply_update_ctrl(vou_cfg_t *context, vou_dev_idx_e devId, uint32_t ctrl, vou_reg_op_type_e optype)
{
	if ( optype == VOU_REGOP_TYPE_DELAYED ||
			optype == VOU_REGOP_TYPE_DELAYED_UNLOAD ) {
		context->postponed.rdy[devId] |= ctrl; // called by the device's tasklet only, no need to protect
	}
	else if ( optype == VOU_REGOP_TYPE_IMMEDIATE_LOAD ||
			optype == VOU_REGOP_TYPE_IMMEDIATE_DISABLE ) {
		set_update_ctrl(context, devId, ctrl);
	}
}

// 1. for device frame output info change, changes cause device reset
// 2. for layer info change, there is a temp struct vou_dev_cfg_t devcfg to store the changes from user, therefore only ready register operations needs to be protected by spin lock
// 3. for layer buffer display cmd, updated / loaded indicates whether it is ok to display a new buffer, or give a error return value

// only for rim/bg/chn_cfg update, there are no intermediate stage, as a result, all related register operations are protected by spin lock
// for example, setting one rim info change, and then another change before the next shadow done
void _apply_dev_cfg(vou_cfg_t *context, vou_dev_idx_e devId, vou_reg_op_type_e optype)
{
	bool rim = false, bg = false, chn = false, layer = false, pol = false;

	spin_lock_bh(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].lock);
	if ( context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg & VOU_REGSET_IDX_DEVICE_ARG_RIM ) {
		context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg &= ~VOU_REGSET_IDX_DEVICE_ARG_RIM;
		context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg |= VOU_REGSET_IDX_DEVICE_ARG_RIM << 16;
		MEMCPY_STRUCT(context->devcfg[devId].misc_info.rim_info, context->device[devId].rim_info);
		rim = true;
	}

	if ( context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg & VOU_REGSET_IDX_DEVICE_ARG_BG ) {
		context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg &= ~VOU_REGSET_IDX_DEVICE_ARG_BG;
		context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg |= VOU_REGSET_IDX_DEVICE_ARG_BG << 16;
		bg = true;
		MEMCPY_STRUCT(context->devcfg[devId].misc_info.bg_info, context->device[devId].bg_info);
	}

	if ( context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg & VOU_REGSET_IDX_DEVICE_ARG_CHN ) {
		context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg &= ~VOU_REGSET_IDX_DEVICE_ARG_CHN;
		context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg |= VOU_REGSET_IDX_DEVICE_ARG_CHN << 16;
		context->devcfg[devId].dev_info.img0_on_top         = context->device[devId].img0_on_top;
		context->devcfg[devId].dev_info.gray_mode           = context->device[devId].gray_mode;
		context->devcfg[devId].dev_info.test_mode           = context->device[devId].test_mode;
		context->devcfg[devId].dev_info.test_mode_eb        = context->device[devId].test_mode_eb;
		context->devcfg[devId].misc_info.pattern_info.blk_w = context->device[devId].pattern_info.blk_w;
		context->devcfg[devId].misc_info.pattern_info.blk_h = context->device[devId].pattern_info.blk_h;
		chn = true;
	}

	if ( context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg & VOU_REGSET_IDX_DEVICE_ARG_LAYER ) {
		context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg &= ~VOU_REGSET_IDX_DEVICE_ARG_LAYER;
		context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg |= VOU_REGSET_IDX_DEVICE_ARG_LAYER << 16;
		context->devcfg[devId].dev_info.img0_g_alpha = context->device[devId].img0_g_alpha;
		context->devcfg[devId].dev_info.img1_g_alpha = context->device[devId].img1_g_alpha;
		layer = true;
	}

	if ( context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg & VOU_REGSET_IDX_DEVICE_ARG_POL ) {
		context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg &= ~VOU_REGSET_IDX_DEVICE_ARG_POL;
		context->devcfg[devId].intf_info.hdmi_info.hsync_pol = context->device[devId].out_hsync_pol;
		context->devcfg[devId].intf_info.hdmi_info.vsync_pol = context->device[devId].out_vsync_pol;
		context->devcfg[devId].intf_info.hdmi_info.de_pol    = context->device[devId].out_de_pol;
		pol = devId == VOU_DEV_IDX_DHD && context->glbcfg.hdmi_if_eb;
	}

	context->regsets[devId][VOU_REGSET_IDX_DEVICE].pending_wait_shadow = false;
	spin_unlock_bh(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].lock);

	if ( rim )
		set_rim_info(context, devId);
	if ( bg )
		set_bg_info(context, devId);
	if ( chn )
		set_chn_cfg(context, devId);
	if ( layer )
		set_img_layer_cfg(context, devId);
	if ( pol )
		set_vou_hdmi_cfg(context);

	_apply_update_ctrl(context, devId, other_rdy.dwValue, optype); // called by tasklet only, no need to protect
}

/*
 * layer load image state machine
 * 1. pending start layer, write to inner struct
 *   image_buffer_t* display + vou_layer_t* layer -> vou_argb_layer_t / vou_yuv_layer_t
 *   updated = display
 *   ( if layer is turned off before step #2, stop and release updated buffer )
 * ======shadow done irq======
 * 2. delayed start layer, write to registers
 *   vou_argb_layer_t / vou_yuv_layer_t * -> shadow registers
 *   loaded = updated, updated = NULL
 * ======shadow done irq======
 * 3. shadow registers take places
 *   shadow registers -> hardware
 *   locked = loaded, loaded = NULL
 * ======shadow done irq======
 * 4. immediate load buffer
 *   image_buffer_t* display + vou_layer_t* layer -> vou_argb_layer_t / vou_yuv_layer_t -> shadow registers
 *   loaded = display
 * ======shadow done irq======
 * 5. shadow registers take places
 *   shadow registers -> hardware
 *   release locked buffer, locked = loaded, loaded = NULL
 * ======shadow done irq======
 * 6. pending stop layer, write to inner struct
 *   vou_layer_t* layer -> vou_argb_layer_t / vou_yuv_layer_t
 * ======shadow done irq======
 * 7. delayed stop layer, write to registers
 *   vou_argb_layer_t / vou_yuv_layer_t * -> shadow registers
 * ======shadow done irq======
 * 8. shadow registers take places
 *   shadow registers -> hardware
 *   release locked buffer, locked = NULL
 * ======shadow done irq======
 */

/*
 * wbc load image state machine
 * 1. immediate load buffer
 *   image_buffer_t* display + vou_layer_t* layer -> vou_write_back_layer_t -> shadow registers
 *   loaded = display
 * ======shadow done irq======
 * 2. shadow registers take places
 *   shadow registers -> hardware
 *   locked = loaded, loaded = NULL
 * 3. auto unload wbc buffer
 *   vou_write_back_layer_t* -> shadow registers
 * ======shadow done irq======
 * 4. shadow registers take places
 *   shadow registers -> hardware
 *   release locked buffer, locked = NULL
 * 5. immediate load buffer ...
 * ======shadow done irq======
 */
// layer info related change(called from user, _update_buffer() involved) is protected by context->regsets[devId][layerId].sema.
//   1. must get semaphore before calling this function
//   2. must check if keep_sema is set, do not unlock semaphore
// otherwise(called by tasklet), semaphore is not necessary.
vou_error_type_e _layer_load_buffer(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId, vou_reg_op_type_e optype, image_buffer_t *buffer, bool *keep_sema)
{
	vou_error_type_e ret = VOU_ERR_NONE;
	bool load_buffer = false;
	bool _keep_sema = false;

	dump_layer_d(context, devId, layerId, "%s.s %s %p",
			__FUNCTION__,
			optype == VOU_REGOP_TYPE_DELAYED ? "delayed" :
			(optype == VOU_REGOP_TYPE_DELAYED_UNLOAD ? "wbc-unload" :
			 (optype == VOU_REGOP_TYPE_IMMEDIATE_LOAD ? "load" :
			  ( optype == VOU_REGOP_TYPE_IMMEDIATE_DISABLE ? "disable" : "unknown" ))),
			buffer);

	if ( layerId == VOU_LAYER_WBC ) {
		if ( optype == VOU_REGOP_TYPE_IMMEDIATE_LOAD ) {
			ASSERT(buffer);
			spin_lock_bh(&context->regsets[devId][layerId].lock);
			if ( context->regsets[devId][layerId].pending_shadow_update || // (user)[sema _layer_load_buffer(load) +pending_shadow_update] ~ [spinlock pending_shadow_update handled in tasklet]
					// for wbc layer: send another buffer when previous buffer is in use is not allowd.
					context->layer[devId][layerId].locked || // [spinlock pending_shadow_update handled in tasklet +locked] ~ (unload wbc in tasklet)_layer_load_buffer(disable)
					context->regsets[devId][layerId].pending_switch_off) { // [spinlock _layer_load_buffer(disable) +pending_switch_off] ~ [spinlock pending_switch_off handled in tasklet]
				ret = VOU_ERR_PREV_BUFF_PENDING;
			}
			else { // [spinlock pending_switch_off handled in tasklet] ~ next shadow done irq: user have approximately one frame time to load a new wbc buffer
				_keep_sema = true;
			}
			spin_unlock_bh(&context->regsets[devId][layerId].lock);

			if ( ret == VOU_ERR_NONE ) {
				printd("[%d]{%d}immediate layer load wbc %p!\n", devId, layerId, buffer);
				_update_buffer(context, devId, layerId, buffer);
				_load_buffer(context, devId, layerId, optype);
			}
			else {
				dump_layer_e(context, devId, layerId, "%s layer unstable, load wbc failed %p!", __FUNCTION__, buffer);
			}
		}
		else if ( optype == VOU_REGOP_TYPE_DELAYED_UNLOAD ) { // VOU_REGOP_TYPE_DELAYED_UNLOAD: for wbc only, called by tasklet, no need to protect or set keep_sema
			printd("[%d]wbc unload delayed stop layer %d!\n", devId, layerId);
			ASSERT_DUMP_LAYER(!context->layer[devId][layerId].updated, context, devId, layerId);
			ASSERT_DUMP_LAYER(!context->layer[devId][layerId].loaded, context, devId, layerId);
			ASSERT_DUMP_LAYER(context->layer[devId][layerId].locked, context, devId, layerId);
			_unload_buffer(context, devId, layerId, optype); // _unload_buffer(): for all layers
		}
	}
	else {
		if ( optype == VOU_REGOP_TYPE_IMMEDIATE_LOAD ) { // this func is called in API
			ASSERT(buffer);
			spin_lock_bh(&context->regsets[devId][layerId].lock);
			if ( context->regsets[devId][layerId].pending_wait_shadow || // (user)[sema _layer_load_buffer(load) +pending_wait_shadow] ~ [spinlock pending_wait_shadow handled in tasklet]
					context->regsets[devId][layerId].pending_shadow_update || // (either user or tasklet)[spinlock _layer_load_buffer(load) +pending_shadow_update] ~ [spinlock pending_shadow_update handled in tasklet]
					context->regsets[devId][layerId].pending_switch_off) { // (tasklet)[spinlock _layer_load_buffer(disable) +pending_switch_off] ~ [spinlock pending_switch_off handled in tasklet]
				ret = VOU_ERR_PREV_BUFF_PENDING;
			}
			else {
				if (!context->regsets[devId][layerId].initialized) { // layer not working, update buffer to inner struct first
				}
				else { // layer already working, load image buffer immediately
					load_buffer = true;
				}
				_keep_sema = true;
			}
			spin_unlock_bh(&context->regsets[devId][layerId].lock);

			if ( ret == VOU_ERR_NONE ) {
				_update_buffer(context, devId, layerId, buffer);
				if ( load_buffer ) {
					printd("[%d]{%d}immediate layer load %p!\n", devId, layerId, buffer);
					_load_buffer(context, devId, layerId, optype);
				}
				else {
					printd("[%d]{%d}pending start layer load %p!\n", devId, layerId, buffer);
					spin_lock_bh(&context->regsets[devId][layerId].lock);
					context->regsets[devId][layerId].wait_shadow_layer_eb = true;
					context->regsets[devId][layerId].pending_wait_shadow = true; // must be put after _update_buffer()! set flag after all the stuff done: atomic operation, no need to protect
					spin_unlock_bh(&context->regsets[devId][layerId].lock);
				}
			}
			else {
				dump_layer_e(context, devId, layerId, "%s layer unstable, load failed %p!", __FUNCTION__, buffer);
			}
		}
		else if ( optype == VOU_REGOP_TYPE_IMMEDIATE_DISABLE ) {
			spin_lock_bh(&context->regsets[devId][layerId].lock);
			if ( context->regsets[devId][layerId].pending_wait_shadow || // see above
					context->regsets[devId][layerId].pending_shadow_update ||
					context->regsets[devId][layerId].pending_switch_off) {
				ret = VOU_ERR_PREV_BUFF_PENDING;
			}
			else {
				if (!context->regsets[devId][layerId].initialized) { // layer not working
				}
				else { // layer still working
					context->regsets[devId][layerId].wait_shadow_layer_eb = false;
					context->regsets[devId][layerId].pending_wait_shadow = true;
					_keep_sema = true;
				}
			}
			spin_unlock_bh(&context->regsets[devId][layerId].lock);

			if ( ret == VOU_ERR_NONE &&
					context->regsets[devId][layerId].pending_wait_shadow ) {
				printd("[%d]{%d}pending stop layer!\n", devId, layerId);
			}
			if ( ret != VOU_ERR_NONE ) {
				dump_layer_e(context, devId, layerId, "%s layer unstable, stop failed!", __FUNCTION__);
			}
		}
		else if ( optype == VOU_REGOP_TYPE_DELAYED ) { // called after shadow done irq
			if ( context->regsets[devId][layerId].wait_shadow_layer_eb ) {
				ASSERT_DUMP_LAYER(context->layer[devId][layerId].updated, context, devId, layerId);
				printd("[%d]{%d}delayed start layer load 0x%x!\n", devId, layerId, context->layer[devId][layerId].updated);
				_load_buffer(context, devId, layerId, optype);
			}
			else {
				ASSERT_DUMP_LAYER(!context->layer[devId][layerId].updated, context, devId, layerId);
				printd("[%d]delayed stop layer %d!\n", devId, layerId);
				_unload_buffer(context, devId, layerId, optype);
			}
		}
	}

	dump_layer_d(context, devId, layerId, "%s.e%s", __FUNCTION__, _keep_sema ? " sema keep" : "");
	if ( keep_sema )
		*keep_sema = _keep_sema;

	return ret;
}

void _update_buffer(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId, image_buffer_t *buffer)
{
	vou_layer_t *layer = &context->layer[devId][layerId];
	if ( layerId <= VOU_LAYER_V1 ) {
		vou_yuv_layer_t *img_info = _get_yuv_layer(context, devId, layerId);

		if ( layer->zoom_roi.w > 0 && layer->zoom_roi.h > 0) {
			img_info->src_x = layer->zoom_roi.x;
			img_info->src_y = layer->zoom_roi.y;
			img_info->src_w = layer->zoom_roi.w;
			img_info->src_h = layer->zoom_roi.h;
		}
		else if ( buffer->roi.w > 0 && buffer->roi.h > 0 ) {
			img_info->src_x = buffer->roi.x;
			img_info->src_y = buffer->roi.y;
			img_info->src_w = buffer->roi.w;
			img_info->src_h = buffer->roi.h;
		}
		else {
			img_info->src_x = 0;
			img_info->src_y = 0;
			img_info->src_w = buffer->width;
			img_info->src_h = buffer->height;
		}

		img_info->src_pitch = buffer->pitch;
		img_info->src_orig_height = buffer->orig_height;

		switch ( buffer->format ) {
			case PIXEL_FORMAT_YUV_422SP:
				img_info->format = E_YUV422;
				img_info->uv_order = E_U_FIRST;
				break;
			case PIXEL_FORMAT_YVU_422SP:
				img_info->format = E_YUV422;
				img_info->uv_order = E_V_FIRST;
				break;
			case PIXEL_FORMAT_YUV_420SP:
				img_info->format = E_YUV420;
				img_info->uv_order = E_U_FIRST;
				break;
			case PIXEL_FORMAT_YVU_420SP:
				img_info->format = E_YUV420;
				img_info->uv_order = E_V_FIRST;
				break;
			default:
				break;
		}

		img_info->dst_x = layer->window.x;
		img_info->dst_y = layer->window.y;
		img_info->dst_w = layer->window.w;
		img_info->dst_h = layer->window.h;
		img_info->rim_eb = layer->rim_eb;
		img_info->rim_color_idx = layer->rim_color_idx;
		img_info->compress = buffer->compressed;

		if ( devId == VOU_DEV_IDX_DHD ) {
			if ( img_info->format == E_YUV420 ||
					img_info->src_w != img_info->dst_w ||
					img_info->src_h != img_info->dst_h ) {
				img_info->scalar_eb = 1;
			}
			else {
				img_info->scalar_eb = 0;
			}
		}

		img_info->y_img = buffer->phyAddr[0];
		img_info->uv_img = buffer->phyAddr[1];
		if ( img_info->compress ) {
			img_info->y_ot_img = buffer->headerPhyAddr[0];
			img_info->uv_ot_img = buffer->headerPhyAddr[1];
		}
	}
	else if ( layerId <= VOU_LAYER_HC ) {
		vou_argb_layer_t *img_info = _get_argb_layer(context, devId, layerId);

		img_info->dst_x = layer->window.x;
		img_info->dst_y = layer->window.y;

		if ( layer->zoom_roi.w > 0 && layer->zoom_roi.h > 0) {
			img_info->src_x = layer->zoom_roi.x;
			img_info->src_y = layer->zoom_roi.y;
			img_info->src_w = layer->zoom_roi.w;
			img_info->src_h = layer->zoom_roi.h;
		}
		else if ( buffer->roi.w > 0 && buffer->roi.h > 0 ) {
			img_info->src_x = buffer->roi.x;
			img_info->src_y = buffer->roi.y;
			img_info->src_w = buffer->roi.w;
			img_info->src_h = buffer->roi.h;
		}
		else {
			img_info->src_x = 0;
			img_info->src_y = 0;
			img_info->src_w = buffer->width;
			img_info->src_h = buffer->height;
		}

		if ( layerId == VOU_LAYER_HC ) { // for HC: auto crop if some part of the image is outside the display region
			if ( img_info->dst_x + img_info->src_w > context->device[devId].width )
				img_info->src_w = context->device[devId].width - img_info->dst_x;
			if ( img_info->dst_y + img_info->src_h > context->device[devId].height )
				img_info->src_h = context->device[devId].height - img_info->dst_y;
		}

		img_info->src_pitch = buffer->pitch;
		img_info->src_orig_height = buffer->orig_height;

		switch ( buffer->format ) {
			case PIXEL_FORMAT_RGBA8888:
				img_info->format = E_ARGB8888;
				img_info->alpha_order = E_LSB;
				img_info->byte_order = E_LITTLE_ENDIAN;
				break;
			case PIXEL_FORMAT_ARGB8888:
				img_info->format = E_ARGB8888;
				img_info->alpha_order = E_MSB;
				img_info->byte_order = E_LITTLE_ENDIAN;
				break;
			case PIXEL_FORMAT_ARGB4444:
				img_info->format = E_ARGB4444;
				img_info->byte_order = E_LITTLE_ENDIAN;
				break;
			case PIXEL_FORMAT_ARGB1555:
				img_info->format = E_ARGB1555;
				img_info->byte_order = E_LITTLE_ENDIAN;
				break;
			case PIXEL_FORMAT_ABGR8888:
				img_info->format = E_ARGB8888;
				img_info->alpha_order = E_LSB;
				img_info->byte_order = E_BIG_ENDIAN;
				break;
			case PIXEL_FORMAT_BGRA8888:
				img_info->format = E_ARGB8888;
				img_info->alpha_order = E_MSB;
				img_info->byte_order = E_BIG_ENDIAN;
				break;
			case PIXEL_FORMAT_ARGB4444_BE:
				img_info->format = E_ARGB4444;
				img_info->byte_order = E_BIG_ENDIAN;
				break;
			case PIXEL_FORMAT_ARGB1555_BE:
				img_info->format = E_ARGB1555;
				img_info->byte_order = E_BIG_ENDIAN;
				break;
			default:
				break;
		}

		img_info->dst_x = layer->window.x;
		img_info->dst_y = layer->window.y;
		img_info->compress = buffer->compressed;

		img_info->argb_img = buffer->phyAddr[0];

		img_info->alpha0 = buffer->argb_alpha0_mapping;
		img_info->alpha1 = buffer->argb_alpha1_mapping;
		img_info->extend_mode = buffer->argb_extend_mode;
		img_info->pixel_alpha_eb = buffer->argb_pixel_alpha_eb;
		img_info->pixel_alpha_range_255 = buffer->argb_pixel_alpha_range_255;
		img_info->pixel_alpha_premultiplied = buffer->argb_alpha_premultiplied;

		if ( layerId == VOU_LAYER_OSD ) {
			img_info->glb_alpha = context->devcfg[devId].dev_info.osd_g_alpha;
		}
		else {
			img_info->glb_alpha = context->devcfg[devId].dev_info.hc_g_alpha;
		}
	}
	else if ( layerId == VOU_LAYER_WBC ) {
		int w, h;
		vou_write_back_layer_t *img_info = &context->devcfg[devId].wb_layer;

		switch (layer->src) {
			case VOU_WBC_SRC_V0:
				img_info->wbc_src = E_WBC_SRC_V0;
				break;
			case VOU_WBC_SRC_BLENDED_RGB:
				img_info->wbc_src = E_WBC_SRC_BLENDED_RGB;
				break;
			case VOU_WBC_SRC_BLENDED_YUV:
				img_info->wbc_src = E_WBC_SRC_BLENDED_YUV;
				break;
			default:
				break;
		}

		if ( layer->src == VOU_WBC_SRC_V0 ||
				layer->src == VOU_WBC_SRC_BLENDED_YUV ) {
			switch ( buffer->format ) {
				case PIXEL_FORMAT_YUV_422SP:
					img_info->format = E_YUV422;
					img_info->uv_order = E_U_FIRST;
					break;
				case PIXEL_FORMAT_YVU_422SP:
					img_info->format = E_YUV422;
					img_info->uv_order = E_V_FIRST;
					break;
				case PIXEL_FORMAT_YUV_420SP:
					img_info->format = E_YUV420;
					img_info->uv_order = E_U_FIRST;
					break;
				case PIXEL_FORMAT_YVU_420SP:
					img_info->format = E_YUV420;
					img_info->uv_order = E_V_FIRST;
					break;
				default:
					break;
			}


			if ( layer->window.w == 0 && layer->window.h == 0 ) {
				img_info->wbc_img_crop_eb = 0;
				w = context->devcfg[devId].dev_info.width;
				h = context->devcfg[devId].dev_info.height;
			}
			else { // _vou_cmd_set_wbc_info(): allow valid and non-full region only
				img_info->wbc_img_crop_eb = 1;
				img_info->wbc_crop_x = layer->window.x;
				img_info->wbc_crop_y = layer->window.y;
				w = img_info->wbc_crop_width = layer->window.w;
				h = img_info->wbc_crop_height = layer->window.h;
			}

			if ( w == buffer->width && h == buffer->height ) {
				img_info->wbc_scalar_eb = 0;
			}
			else {
				img_info->wbc_scalar_eb = 1;
				img_info->wbc_scaling_width = buffer->width;
				img_info->wbc_scaling_height = buffer->height;
			}

			img_info->y_img = buffer->phyAddr[0];
			img_info->uv_img = buffer->phyAddr[1];
		}
		else if ( layer->src == VOU_WBC_SRC_BLENDED_RGB ) {
			img_info->y_img = buffer->phyAddr[0];
		}
	}

	context->layer[devId][layerId].updated = buffer->uuid;
	MEMCPY_STRUCT(context->layer[devId][layerId].buffer, *buffer);
}

void _load_buffer(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId, vou_reg_op_type_e optype)
{
	bool apply_eb_rdy = false;

	if ( layerId <= VOU_LAYER_V1 ) {
		vou_yuv_layer_t *img_info = _get_yuv_layer(context, devId, layerId);

		set_image_block(context, devId, layerId);

		if ( img_info->cm_pending ) {
			set_image_block_csc(context, devId, layerId);
			img_info->cm_pending = false;
		}

		if ( !context->regsets[devId][layerId].initialized ||
				optype == VOU_REGOP_TYPE_RESTORE ) {
			img_info->blk_eb = 1;
			if ( devId == VOU_DEV_IDX_DHD &&
					layerId <= VOU_LAYER_V0B33 ) { // blk enable
				set_img_layer_cfg(context, devId);
			}

			if ( layerId <= VOU_LAYER_V0 ) { // layer enable ( also for blk )
				context->devcfg[devId].dev_info.img0_eb = 1;
			}
			else {
				context->devcfg[devId].dev_info.img1_eb = 1;
			}
			set_chn_cfg(context, devId);
			apply_eb_rdy = true;
		}
	}
	else if ( layerId <= VOU_LAYER_HC ) {
		set_gui_layer(context, devId, layerId);

		if ( !context->regsets[devId][layerId].initialized ||
				optype == VOU_REGOP_TYPE_RESTORE ) {
			if ( layerId == VOU_LAYER_OSD ) {
				context->devcfg[devId].dev_info.osd_eb = 1;
			}
			else if ( layerId == VOU_LAYER_HC ) {
				context->devcfg[devId].dev_info.hc_eb = 1;
			}
			set_chn_cfg(context, devId);
			apply_eb_rdy = true;
		}
	}
	else if ( layerId == VOU_LAYER_WBC ) {
		vou_write_back_layer_t *img_info = &context->devcfg[devId].wb_layer;

		img_info->wbc_eb = 1;
		set_wbc(context, devId);
	}

	_apply_update_ctrl(context, devId, _layerId_to_rdy(layerId), optype);
	if ( apply_eb_rdy )
		_apply_update_ctrl(context, devId, _layerId_to_eb_rdy(layerId), optype);

	if ( optype == VOU_REGOP_TYPE_IMMEDIATE_LOAD ||
			optype == VOU_REGOP_TYPE_DELAYED ) {
		spin_lock_bh(&context->regsets[devId][layerId].lock);
		context->regsets[devId][layerId].initialized = true;
		context->regsets[devId][layerId].pending_shadow_update = true;
		context->regsets[devId][layerId].pending_wait_shadow = false;
		context->layer[devId][layerId].loaded = context->layer[devId][layerId].updated;
		context->layer[devId][layerId].updated = IMG_UUID_NULL;
		spin_unlock_bh(&context->regsets[devId][layerId].lock);
	}
}

void _unload_buffer(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId, vou_reg_op_type_e optype)
{
	bool apply_eb_rdy = false;
	bool apply_rdy = false;

	ASSERT_DUMP_LAYER(context->regsets[devId][layerId].initialized, context, devId, layerId);
	if ( layerId <= VOU_LAYER_V1 ) {
		vou_yuv_layer_t *img_info = _get_yuv_layer(context, devId, layerId);

		if ( devId == VOU_DEV_IDX_DHD &&
				layerId <= VOU_LAYER_V0B33 ) { // blk disable
			img_info->blk_eb = 0;
			set_img_layer_cfg(context, devId);
			apply_rdy = true;
		}
		else { // layer disable
			if ( layerId == VOU_LAYER_V0 ) { // img0_eb = 0 is only for dsd v0. for dhd, block disable is enough.
				context->devcfg[devId].dev_info.img0_eb = 0;
			}
			else if ( layerId == VOU_LAYER_V1 ) {
				context->devcfg[devId].dev_info.img1_eb = 0;
			}
			set_chn_cfg(context, devId);
			apply_eb_rdy = true;
		}
	}
	else if ( layerId <= VOU_LAYER_HC ) {
		if ( layerId == VOU_LAYER_OSD ) {
			context->devcfg[devId].dev_info.osd_eb = 0;
		}
		else if ( layerId == VOU_LAYER_HC ) {
			context->devcfg[devId].dev_info.hc_eb = 0;
		}
		set_chn_cfg(context, devId);
		apply_eb_rdy = true;
	}
	else if ( layerId == VOU_LAYER_WBC ) {
		vou_write_back_layer_t *img_info = &context->devcfg[devId].wb_layer;
		img_info->wbc_eb = 0;
		set_wbc(context, devId);
		apply_rdy = true;
	}

	if ( apply_rdy )
		_apply_update_ctrl(context, devId, _layerId_to_rdy(layerId), optype);
	if ( apply_eb_rdy )
		_apply_update_ctrl(context, devId, _layerId_to_eb_rdy(layerId), optype);

	if ( optype == VOU_REGOP_TYPE_IMMEDIATE_DISABLE ||
			optype == VOU_REGOP_TYPE_DELAYED ||
			optype == VOU_REGOP_TYPE_DELAYED_UNLOAD ) {
		spin_lock_bh(&context->regsets[devId][layerId].lock);
		context->regsets[devId][layerId].initialized = false;
		context->regsets[devId][layerId].pending_switch_off = true;
		context->regsets[devId][layerId].pending_wait_shadow = false;
		context->layer[devId][layerId].loaded = IMG_UUID_NULL;
		if ( layerId <= VOU_LAYER_V1 )
			_get_yuv_layer(context, devId, layerId)->cm_pending = false;
		spin_unlock_bh(&context->regsets[devId][layerId].lock);
	}
}

vou_error_type_e _wait_for_pending_status(vou_cfg_t *context, vou_dev_idx_e devId, vou_regset_idx_e start, vou_regset_idx_e endplus1)
{
	int i;
	for ( i = start; i < endplus1; i++ ) {
		vou_layer_idx_e layerId = i;
		unsigned long timeout = jiffies + msecs_to_jiffies(VOU_TIMEOUT_MS);
		while ( context->regsets[devId][layerId].pending_wait_shadow ||
				context->regsets[devId][layerId].pending_shadow_update ||
				context->regsets[devId][layerId].pending_switch_off ) {
			msleep(10);
			if (time_after(jiffies, timeout)) {
				dump_layer_e(context, devId, layerId, "timeout after waiting %d ms for pending status", VOU_TIMEOUT_MS);
				return VOU_ERR_TIMEOUT;
			}
		}
	}
	return VOU_ERR_NONE;
}

vou_error_type_e _vou_dev_kickoff(vou_cfg_t *context, vou_dev_idx_e devId, uint8_t eb)
{
	vou_error_type_e ret = VOU_ERR_NONE;

	if ( eb ) {
		printd("[%d]kick off start device!\n", devId);
		set_clk_eb(context);
		if ( devId == VOU_DEV_IDX_DHD ) {
			set_tve_clamp_info(context);
			set_tve_sync_info(context);
			set_tve_fir_cfg(context);
			if ( context->glbcfg.hdmi_if_eb ) {
				set_vou_hdmi_cfg(context); // tve clock: depends on resolution & fps
				set_hdmi_cfg(context, true);
			}
			set_vga_cfg(context);
			set_scalar_coef(context, devId, VOU_SC_IDX_VIDEO);
			set_scalar_coef(context, devId, VOU_SC_IDX_WBC);
		}
		else {
			set_cvbs_video_info(context);
		}

		set_active_info(context, devId);
		set_blank_info(context, devId);

		set_clip_info(context, devId);
		set_y2r_matrix(context, devId);

		set_chn_cfg(context, devId);
		set_irq_mask(context, devId, context->devcfg[devId].irq_mask);

		set_work_ctrl(context, devId, 1, 0);
		set_work_ctrl(context, devId, 0, 1);
		printm("[%d]kick off start device done!\n", devId);
	}
	else {
		unsigned long timeout = jiffies + msecs_to_jiffies(VOU_TIMEOUT_MS);

		set_work_ctrl(context, devId, 0, 0);

		// wait for device stop
		while ( BIT(31) & get_debug1(context, devId) ) {
			msleep(10);
			if (time_after(jiffies, timeout)) {
				printe("[%d]timeout after waiting %d ms for disable device!\n", devId, VOU_TIMEOUT_MS);
				ret = VOU_ERR_TIMEOUT;
				break;
			}
		}

		if ( devId == VOU_DEV_IDX_DHD && context->glbcfg.hdmi_if_eb )
			set_hdmi_cfg(context, false);
		_vou_soft_reset(context, devId);
		printm("[%d]kick off stop device done!\n", devId);
	}

	return ret;
}

vou_error_type_e _try_device_kickoff(vou_cfg_t *context, vou_dev_idx_e devId, bool eb)
{ // protected by context->regsets[devId][VOU_REGSET_IDX_DEVICE].sema
	int i, j;
	vou_error_type_e ret;
	bool keep_sema = false;
	if ( eb ) {
		if ( !context->device[devId].sync_info ||
				!context->device[devId].hdmi_clk_info ) {
			return VOU_ERR_INVALID_SYNC_INFO;
		}
		if ( context->regsets[devId][VOU_REGSET_IDX_DEVICE].initialized ) {
			return VOU_ERR_NONE;
		}

		context->devcfg[devId].dev_info.width = context->device[devId].width;
		context->devcfg[devId].dev_info.height = context->device[devId].height;
		context->devcfg[devId].dev_info.frame_rate = context->device[devId].frame_rate;
		context->devcfg[devId].dev_info.progressive = context->device[devId].progressive;

		context->devcfg[devId].intf_info.blank_info.h_len       = context->device[devId].sync_info->Hlen;
		context->devcfg[devId].intf_info.blank_info.start_b_len = context->device[devId].sync_info->StartBlen;
		context->devcfg[devId].intf_info.blank_info.tv_line     = context->device[devId].sync_info->TVLine;
		context->devcfg[devId].intf_info.blank_info.tb_line_ofs = context->device[devId].sync_info->TBLineOfs;
		context->devcfg[devId].intf_info.blank_info.bv_line     = context->device[devId].sync_info->BVLine;
		context->devcfg[devId].intf_info.blank_info.bb_line_ofs = context->device[devId].sync_info->BBLineOfs;

		context->devcfg[devId].intf_info.RealPixelRate = context->device[devId].hdmi_clk_info->PixelRate;
		context->devcfg[devId].intf_info.hdmireg2 = context->device[devId].hdmi_clk_info->reg2;

		if ( devId == VOU_DEV_IDX_DHD ) {
			context->devcfg[devId].intf_info.tve_sync_info.hsync  = context->device[devId].sync_info->HSyncLength;
			context->devcfg[devId].intf_info.tve_sync_info.vsync0 = context->device[devId].sync_info->VSyncLength0;
			context->devcfg[devId].intf_info.tve_sync_info.vsync1 = 0;

			// the HDMI controller gets the mode's polarity in set_hdmi_cfg()
			context->devcfg[devId].intf_info.hdmi_info.hsync_pol  = context->device[devId].out_hsync_pol;
			context->devcfg[devId].intf_info.hdmi_info.vsync_pol  = context->device[devId].out_vsync_pol;
			context->devcfg[devId].intf_info.hdmi_info.de_pol     = context->device[devId].out_de_pol;
		}
		else {
			if ( context->devcfg[devId].dev_info.width == 720 &&
					context->devcfg[devId].dev_info.height == 576 ) { // PAL
				context->devcfg[devId].intf_info.cvbs_ntsc_mode = 0;
			}
			else if ( context->devcfg[devId].dev_info.width == 720 &&
					context->devcfg[devId].dev_info.height == 480) { // NTSC
				context->devcfg[devId].intf_info.cvbs_ntsc_mode = 1;
			}
		}

		_vou_dev_kickoff(context, devId, true);
		context->regsets[devId][VOU_REGSET_IDX_DEVICE].initialized = true;
	}
	else {
		if ( !context->regsets[devId][VOU_REGSET_IDX_DEVICE].initialized ) {
			return VOU_ERR_NONE;
		}

		for ( i = 0; i < 2; i++ ) { // close layer again to sync through sema
			// stop all layers
			for ( j = VOU_LAYER_V0B00; j < VOU_LAYER_WBC; j++ ) { // WBC can only be turned off by tasklet wbc unload sequence
				vou_layer_idx_e layerId = j;
				vou_layer_t *layer = &context->layer[devId][layerId];
				keep_sema = false;

				down(&context->regsets[devId][layerId].sema);
				if ( layer->eb ) {
					printd("[%d]{%d}%s set off!\n", devId, layerId, __FUNCTION__);
					ret = _layer_load_buffer(context, devId, layerId, VOU_REGOP_TYPE_IMMEDIATE_DISABLE, NULL, &keep_sema);
					if ( ret == VOU_ERR_NONE ) {
						layer->eb = false;
						layer->zoom_roi.w = layer->zoom_roi.h = 0;
					}
				}
				else {
					ret = VOU_ERR_NONE;
				}
				if ( !keep_sema )
					up(&context->regsets[devId][layerId].sema);

				if ( ret < VOU_ERR_NONE )
					return ret;
			}
		}

		ret = _wait_for_pending_status(context, devId, 0, VOU_REGSET_IDX_NUM);
		if ( ret != VOU_ERR_NONE )
			return ret;

		// kick off device
		_vou_dev_kickoff(context, devId, false);
		context->regsets[devId][VOU_REGSET_IDX_DEVICE].initialized = false;
	}

	return VOU_ERR_NONE;
}

const vou_sync_info_t * _check_vou_sync_info(vou_dev_idx_e devId, uint16_t width, uint16_t height, uint32_t frame_rate, uint8_t progressive )
{
	int i, rowCnt;
	const vou_sync_info_t *item, *base;
	if ( devId == VOU_DEV_IDX_DHD ) {
		base = _vou_vga_hdmi_sync_table;
		rowCnt = ARRAY_SIZE(_vou_vga_hdmi_sync_table);
	}
	else {
		base = _vou_cvbs_sync_table;
		rowCnt = ARRAY_SIZE(_vou_cvbs_sync_table);
	}

	for ( i = 0; i < rowCnt; i++ ) {
		item = &base[i];
		if ( item->Hactvie == width &&
				item->Vactive == height &&
				item->FrameRate == frame_rate &&
				item->FrameMode == progressive ) {
			return item;
		}
	}

	return NULL;
}

vou_hdmi_clk_cfg_t *_check_vou_hdmi_reg(uint32_t PixelRate)
{
	int i;
	vou_hdmi_clk_cfg_t *item, *itemNext, *base = _vou_hdmi_clk_cfg_t_table;
	int rowCnt = ARRAY_SIZE(_vou_hdmi_clk_cfg_t_table);

	for ( i = 0; i < rowCnt; i++ ) {
		item = &base[i];
		if ( i == rowCnt - 1 ) { // backup plan: use highest clk rate
			break;
		}
		itemNext = &base[i+1];

		if ( PixelRate <= item->PixelRate ) {
			break;
		}
		else if ( PixelRate >= itemNext->PixelRate ) {
			continue;
		}
		else {
			if ( PixelRate > (item->PixelRate + itemNext->PixelRate) / 2 ) {
				continue;
			}
			else {
				break;
			}
		}
	}
	return item;
}

vou_error_type_e _check_buffer_against_layer(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId, image_buffer_t *buffer)
{
	int i;
	uint32_t x = 0, y = 0, w = 0, h = 0; // buffer region, for display layer it's src; for wbc layer, it's dst
	bool roi_eb = false;
	uint32_t pitchAlign, addrAlign;
	uint32_t wAlign, hAlign, validAddrCnt; // not for RGB formats
	vou_layer_t *layer = &context->layer[devId][layerId];

	if ( layerId != VOU_LAYER_WBC && !layer->eb ) {
		printe("[%d]{%d} layer disabled, reject buffer %p!", devId, layerId, buffer);
		return VOU_ERR_LAYER_DISABLED;
	}

	if ( buffer->compressed ) {
		if ( devId == VOU_DEV_IDX_DSD ||
				( layerId == VOU_LAYER_WBC ||
				  layerId == VOU_LAYER_HC ||
				  layerId == VOU_LAYER_V1 ) ) { // only dhd v0 & dhd osd supports compression
			printe("[%d]{%d} does not support compression!\n", devId, layerId);
			return VOU_ERR_INVALID_BUF_COMPRESSION;
		}
	}

	if ( layer->zoom_roi.w > 0 && layer->zoom_roi.h > 0 ) { // Priority #1: zoom enabled. invalid zoom setting will be rejected.
		if ( layer->zoom_roi.x + layer->zoom_roi.w > buffer->width ||
				layer->zoom_roi.y +layer->zoom_roi.h > buffer->height ) {
			// already checked zoom against layer, now check it against buffer
			printe("[%d]{%d} zoom roi(%u,%u,%u,%u) cannot exceed buffer region(%u,%u)!", devId, layerId,
					layer->zoom_roi.x, layer->zoom_roi.y, layer->zoom_roi.w, layer->zoom_roi.h,
					buffer->width, buffer->height);
			return VOU_ERR_INVALID_BUF_ROI;
		}

		roi_eb = true;
		x = layer->zoom_roi.x;
		y = layer->zoom_roi.y;
		w = layer->zoom_roi.w;
		h = layer->zoom_roi.h;
	}
	else if ( buffer->roi.w && buffer->roi.h ) { // Priority #2: roi enabled
		if ( buffer->roi.x + buffer->roi.w > buffer->width ||
				buffer->roi.y +buffer->roi.h > buffer->height ) {
			printe("[%d]{%d} buffer %p roi(%u,%u,%u,%u) cannot exceed buffer region(%u,%u)!",
					devId, layerId, buffer,
					buffer->roi.x, buffer->roi.y, buffer->roi.w, buffer->roi.h,
					buffer->width, buffer->height);
			return VOU_ERR_INVALID_BUF_ROI;
		}

		if ( layerId > VOU_LAYER_HC ) {
			printe("[%d]{%d} does not support roi for buffer %p!\n", devId, layerId, buffer);
			return VOU_ERR_INVALID_BUF_ROI;
		}
		if ( layerId <= VOU_LAYER_V1 ) {
			if ( buffer->roi.x & 0x1 || buffer->roi.y & 0x1 ||
					buffer->roi.w & 0x1 || buffer->roi.h & 0x1 ) {
				printe("[%d]{%d} yuv buffer %p roi (%d,%d,%d,%d) must be 2 aligned!\n",
						devId, layerId, buffer,
						buffer->roi.x, buffer->roi.y, buffer->roi.w, buffer->roi.h);
				return VOU_ERR_INVALID_BUF_ROI;
			}
		}
		if ( layerId == VOU_LAYER_HC ) {
			if ( buffer->roi.x || buffer->roi.y ) {
				printe("[%d]{%d} HC buffer %p does not support crop x/y (%d,%d,%d,%d)!\n",
						devId, layerId, buffer,
						buffer->roi.x, buffer->roi.y, buffer->roi.w, buffer->roi.h);
				return VOU_ERR_INVALID_BUF_ROI;
			}
		}

		roi_eb = true;
		x = buffer->roi.x;
		y = buffer->roi.y;
		w = buffer->roi.w;
		h = buffer->roi.h;
	}
	else { // Priority #3: buffer region = buffer size
		x = y = 0;
		w = buffer->width;
		h = buffer->height;
	}

	if ( buffer->format == PIXEL_FORMAT_YUV_420SP ||
			buffer->format == PIXEL_FORMAT_YVU_420SP ) {
		if ( buffer->compressed ) {
			addrAlign = pitchAlign = wAlign = 16; // 420SP CF10: pitch & width 16 aligned
			hAlign = 4;
			validAddrCnt = 4;
		}
		else {
			addrAlign = pitchAlign = 8;
			wAlign = 2;
			if ( context->device[devId].progressive ) {
				hAlign = 2;
			}
			else {
				hAlign = 4;
				if ( layer->window.h & ( hAlign-1) ) {
					printe("[%d]{%d} interlaced output + 420sp buffer %p require layer height %u to be %u aligned!\n", devId, layerId,
							buffer, layer->window.h, hAlign);
					return VOU_ERR_INVALID_LAYER_ALIGN;
				}
			}
			validAddrCnt = 2;
		}
	}
	else if ( buffer->format == PIXEL_FORMAT_YUV_422SP ||
			buffer->format == PIXEL_FORMAT_YVU_422SP ) {
		if ( buffer->compressed ) { // 422SP SLICE: does not support crop, has no pitch or orig_height
			addrAlign = 8;
			pitchAlign = 2;
			wAlign = hAlign = 2;
			validAddrCnt = 1;
			if ( x || y || buffer->width != w || buffer->height != h ) {
				printe("[%d]{%d} 422sp slice compressed buffer %p does not support crop (%d,%d,%d,%d)!\n",
						devId, layerId, buffer, x, y, w, h);
				return VOU_ERR_INVALID_BUF_ROI;
			}
		}
		else {
			addrAlign = pitchAlign = 8;
			wAlign = hAlign = 2;
			validAddrCnt = 2;
		}
	}
	else { // RGB formats
		addrAlign = pitchAlign = 8;
		wAlign = hAlign = 1;
		validAddrCnt = 1;
	}

	if ( buffer->pitch & (pitchAlign-1) ) {
		printe("[%d]{%d} buffer %p pitch %u must be %u aligned!\n", devId, layerId,
				buffer, buffer->pitch, pitchAlign);
		return VOU_ERR_INVALID_BUF_ALIGN;
	}

	for ( i = 0; i < validAddrCnt; i++ ) {
		uint32_t addr = 0;
		switch ( i ) {
			case 0:
				addr = buffer->phyAddr[0];
				break;
			case 1:
				addr = buffer->phyAddr[1];
				break;
			case 2:
				addr = buffer->headerPhyAddr[0];
				break;
			case 3:
				addr = buffer->headerPhyAddr[1];
				break;
			default:
				break;
		}
		if ( addr < DDR_START || addr > DDR_END ) {
			printe("[%d]{%d}buffer %p(0x%08x,0x%08x,0x%08x,0x%08x) addr invalid!\n", devId, layerId,
					buffer, buffer->phyAddr[0], buffer->phyAddr[1], buffer->headerPhyAddr[0], buffer->headerPhyAddr[1]);
			return VOU_ERR_INVALID_BUF_ADDR;
		}
		if (addr & (addrAlign-1)) {
			printe("[%d]{%d}buffer %p(0x%08x,0x%08x,0x%08x,0x%08x) addr must be %u aligned!\n", devId, layerId,
					buffer, buffer->phyAddr[0], buffer->phyAddr[1], buffer->headerPhyAddr[0], buffer->headerPhyAddr[1], addrAlign);
			return VOU_ERR_INVALID_BUF_ALIGN;
		}
	}

	if (w & (wAlign-1)) {
		printe("[%d]{%d} buffer %p width(%u) must be %u aligned!\n", devId, layerId, buffer, w, wAlign);
		return VOU_ERR_INVALID_BUF_ALIGN;
	}

	if (h & (hAlign-1)) {
		printe("[%d]{%d} buffer %p height(%u) must be %u aligned!\n", devId, layerId, buffer, h, hAlign);
		return VOU_ERR_INVALID_BUF_ALIGN;
	}


	if ( layerId <= VOU_LAYER_V1 ) {
		switch ( buffer->format ) {
			case PIXEL_FORMAT_YUV_422SP:
			case PIXEL_FORMAT_YVU_422SP:
			case PIXEL_FORMAT_YUV_420SP:
			case PIXEL_FORMAT_YVU_420SP:
				break;
			default:
				return VOU_ERR_INVALID_BUF_FORMAT;
		}

		if ( layerId <= VOU_LAYER_V0B33 ) {
			if ( w > layer->window.w ||
					h > layer->window.h ) {
				printe("[%d]{%d} buffer %p%s size (%u, %u) cannot be larger than layer size(%u,%u)!\n",
						devId, layerId,
						buffer, roi_eb ? " crop" : "", w, h, layer->window.w, layer->window.h );
				return roi_eb ? VOU_ERR_INVALID_BUF_ROI : VOU_ERR_INVALID_BUF_SIZE;
			}

			if ( w * 4 < layer->window.w ||
					h * 4 < layer->window.h ) {
				printe("[%d]{%d} buffer %p%s size (%u, %u) cannot be smaller than 1/4 layer size(%u,%u)!\n",
						devId, layerId,
						buffer, roi_eb ? " crop" : "", w, h, layer->window.w, layer->window.h );
				return roi_eb ? VOU_ERR_INVALID_BUF_ROI : VOU_ERR_INVALID_BUF_SIZE;
			}
		}
		else {
			if ( w != layer->window.w ||
					h != layer->window.h ) {
				printe("[%d]{%d} buffer %p%s size (%u, %u) must be equal to layer size(%u,%u)!\n",
						devId, layerId,
						buffer, roi_eb ? " crop" : "", w, h, layer->window.w, layer->window.h);
				return roi_eb ? VOU_ERR_INVALID_BUF_ROI : VOU_ERR_INVALID_BUF_SIZE;
			}
		}
	}
	else if ( layerId <= VOU_LAYER_HC ) {
		switch ( buffer->format ) {
			case PIXEL_FORMAT_RGBA8888:
			case PIXEL_FORMAT_ARGB8888:
			case PIXEL_FORMAT_ARGB4444:
			case PIXEL_FORMAT_ARGB1555:
			case PIXEL_FORMAT_ABGR8888:
			case PIXEL_FORMAT_BGRA8888:
			case PIXEL_FORMAT_ARGB4444_BE:
			case PIXEL_FORMAT_ARGB1555_BE:
				break;
			default:
				return VOU_ERR_INVALID_BUF_FORMAT;
		}

		if ( w != layer->window.w ||
				h != layer->window.h ) {
			printe("[%d]{%d} buffer %p%s size (%u, %u) must be equal to layer size(%u,%u)!\n",
					devId, layerId,
					buffer, roi_eb ? " crop" : "", w, h, layer->window.w, layer->window.h);
			return roi_eb ? VOU_ERR_INVALID_BUF_ROI : VOU_ERR_INVALID_BUF_SIZE;
		}
	}
	else if ( layerId == VOU_LAYER_WBC ) { // WBC layer may have a layer region (x,y,w,h), and use full frame region if not set
		uint32_t wbcx = 0, wbcy = 0, wbcw = 0, wbch = 0; // wbc region
		if ( layer->src == VOU_WBC_SRC_V0 ||
				layer->src == VOU_WBC_SRC_BLENDED_YUV ) {
			switch ( buffer->format ) {
				case PIXEL_FORMAT_YUV_422SP:
				case PIXEL_FORMAT_YVU_422SP:
				case PIXEL_FORMAT_YUV_420SP:
				case PIXEL_FORMAT_YVU_420SP:
					break;
				default:
					return VOU_ERR_INVALID_BUF_FORMAT;
			}
		}
		else if ( layer->src == VOU_WBC_SRC_BLENDED_RGB ) {
			if ( buffer->format != PIXEL_FORMAT_ABGR8888 ) {
				return VOU_ERR_INVALID_BUF_FORMAT;
			}
		}

		if ( devId == VOU_DEV_IDX_DHD &&
				(layer->src == VOU_WBC_SRC_V0 ||
				 layer->src == VOU_WBC_SRC_BLENDED_YUV) ) { // only dhd v0 & blended yuv support crop & scaling
			if (layer->window.w && layer->window.h) {
				wbcx = layer->window.x;
				wbcy = layer->window.y;
				wbcw = layer->window.w;
				wbch = layer->window.h;
			}
			else { // use frame region if crop size is not set
				wbcx = wbcy = 0;
				wbcw = context->devcfg[devId].dev_info.width;
				wbch = context->devcfg[devId].dev_info.height;
			}

			if ( w > wbcw || h > wbch || w < wbcw / 4 || h < wbch / 4 ) {
				printe("[%d]buffer %p size (%u, %u) cannot be bigger than wbc src size(%u,%u) or smaller than 1/4 of it!\n", devId, buffer, w, h, wbcw, wbch);
				return VOU_ERR_INVALID_BUF_SIZE;
			}
		}
		else {
			wbcx = wbcy = 0;
			wbcw = context->devcfg[devId].dev_info.width;
			wbch = context->devcfg[devId].dev_info.height;

			if ( w != wbcw || h != wbch ) {
				printe("[%d]buffer %p size (%u, %u) must be equal to wbc src size(%u,%u)!\n", devId, buffer, w, h, wbcw, wbch);
				return VOU_ERR_INVALID_BUF_SIZE;
			}
		}
	}

	return 0;
}

vou_error_type_e _check_layer_against_device(vou_dev_idx_e devId, vou_layer_idx_e layerId)
{
	if ( devId == VOU_DEV_IDX_DHD ) {
		switch (layerId) {
			case VOU_LAYER_V0B00:
			case VOU_LAYER_V0B01:
			case VOU_LAYER_V0B02:
			case VOU_LAYER_V0B03:
			case VOU_LAYER_V0B10:
			case VOU_LAYER_V0B11:
			case VOU_LAYER_V0B12:
			case VOU_LAYER_V0B13:
			case VOU_LAYER_V0B20:
			case VOU_LAYER_V0B21:
			case VOU_LAYER_V0B22:
			case VOU_LAYER_V0B23:
			case VOU_LAYER_V0B30:
			case VOU_LAYER_V0B31:
			case VOU_LAYER_V0B32:
			case VOU_LAYER_V0B33:
			case VOU_LAYER_V1:
			case VOU_LAYER_OSD:
			case VOU_LAYER_HC:
			case VOU_LAYER_WBC:
				break;
			default:
				return VOU_ERR_INVALID_LAYER_ID;
				break;
		}
	}
	else if ( devId == VOU_DEV_IDX_DSD ) {
		switch (layerId) {
			case VOU_LAYER_V0:
			case VOU_LAYER_OSD:
			case VOU_LAYER_HC:
			case VOU_LAYER_WBC:
				break;
			default:
				return VOU_ERR_INVALID_LAYER_ID;
				break;
		}
	}
	else {
		return VOU_ERR_INVALID_DEVICE_ID;
	}
	return VOU_ERR_NONE;
}

static inline vou_error_type_e _vou_cmd_enable(vou_cfg_t *context)
{
	vou_error_type_e ret = VOU_ERR_NONE;
	IN_D;
	// CMD Type V:
	// 1. top level infomation
	down(&context->regsets[VOU_DEV_IDX_DHD][VOU_REGSET_IDX_GLOBAL].sema);
	if (context->regsets[VOU_DEV_IDX_DHD][VOU_REGSET_IDX_GLOBAL].initialized) {
		printe("context already enabled!\n");
		ret = VOU_ERR_INVALID_OPERATION;
	}
	else {
		_vou_soft_reset(context, VOU_DEV_IDX_DHD);
		_vou_soft_reset(context, VOU_DEV_IDX_DSD);
		set_global(context);
		context->regsets[VOU_DEV_IDX_DHD][VOU_REGSET_IDX_GLOBAL].initialized = true;
	}
	up(&context->regsets[VOU_DEV_IDX_DHD][VOU_REGSET_IDX_GLOBAL].sema);
	OUT_D;
	return ret;
}

static inline vou_error_type_e _vou_cmd_disable(vou_cfg_t *context)
{
	int i;
	vou_error_type_e ret = VOU_ERR_NONE;
	IN_D;
	// CMD Type V:
	down(&context->regsets[VOU_DEV_IDX_DHD][VOU_REGSET_IDX_GLOBAL].sema);
	if (!context->regsets[VOU_DEV_IDX_DHD][VOU_REGSET_IDX_GLOBAL].initialized) {
		printe("context already disabled!\n");
		ret = VOU_ERR_INVALID_OPERATION;
	}
	else {
		for ( i = VOU_DEV_IDX_DHD; i < VOU_DEV_IDX_NUM; i++ ) {
			vou_dev_idx_e devId = i;
			down(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].sema);
			// always invoked by task, use semaphore to protect it
			ret = _try_device_kickoff(context, devId, false);
			up(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].sema);
			if ( ret != VOU_ERR_NONE )
				break;
		}

		if ( ret == VOU_ERR_NONE )
			context->regsets[VOU_DEV_IDX_DHD][VOU_REGSET_IDX_GLOBAL].initialized = false;
	}
	up(&context->regsets[VOU_DEV_IDX_DHD][VOU_REGSET_IDX_GLOBAL].sema);
	OUT_D;
	return ret;
}

static inline vou_error_type_e _vou_cmd_detect_vo_intf(vou_cfg_t *context, vou_intf_detect_t *det) // unimplemented
{
	// CMD Type V:
	det->cvbs_if_detected = true;
	det->hdmi_if_detected = true;
	det->vga_if_detected = true;
	return VOU_ERR_NONE;
}

static inline vou_error_type_e _vou_cmd_toggle_vo_intf(vou_cfg_t *context, vou_intf_eb_t* intf_eb) // unimplemented
{
	// CMD Type V:
	context->intf_eb = *intf_eb;
	return VOU_ERR_NONE;
}

static inline vou_error_type_e _vou_cmd_toggle_dev(vou_cfg_t *context, vou_dev_toggle_t *dev_toggle)
{
	// CMD Type IV:
	// 1. device level infomation
	vou_error_type_e ret = VOU_ERR_NONE;
	vou_dev_idx_e devId = dev_toggle->devId;
	printm("[%d]%s=%d\n", dev_toggle->devId, __FUNCTION__, dev_toggle->eb);

	down(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].sema);
	ret = _try_device_kickoff(context, devId, dev_toggle->eb);
	up(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].sema);
	OUT_D;
	return ret;
}

static inline vou_error_type_e _vou_cmd_set_rim_info(vou_cfg_t *context, vou_rim_cfg_t *rim)
{
	vou_dev_idx_e devId = rim->devId;
	IN_D;

	// CMD Type I:
	// 1. VOU_CMD_TOGGLE_DEV applies rim info when kick off, if VOU_CMD_SET_RIM_INFO is not set, default value will be used
	// 2. VOU_CMD_SET_RIM_INFO can be changed after kick off, and changes will be written to hardware after next shadow done
	spin_lock_bh(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].lock);
	// set to hardware by tasklet, use spin lock to protect it
	context->devcfg[devId].misc_info.rim_info.width = rim->rim_info.width;
	MEMCPY_STRUCT(context->device[devId].rim_info, rim->rim_info);
	context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg |= VOU_REGSET_IDX_DEVICE_ARG_RIM;

	context->regsets[devId][VOU_REGSET_IDX_DEVICE].pending_wait_shadow = true;
	spin_unlock_bh(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].lock);

	OUT_D;
	return VOU_ERR_NONE;
}

static inline vou_error_type_e _vou_cmd_get_dev_output_info(vou_cfg_t *context, vou_dev_output_info_t *output)
{
	vou_dev_idx_e devId = output->devId;

	// CMD Type IV:
	down(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].sema);
	output->output_info.width        = context->devcfg[devId].dev_info.width;
	output->output_info.height       = context->devcfg[devId].dev_info.height;
	output->output_info.frame_rate   = context->devcfg[devId].dev_info.frame_rate;
	output->output_info.progressive = context->devcfg[devId].dev_info.progressive;
	up(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].sema);
	return VOU_ERR_NONE;
}

static inline vou_error_type_e _vou_cmd_set_dev_output_info(vou_cfg_t *context, vou_dev_output_info_t *output)
{
	vou_error_type_e ret = VOU_ERR_NONE;
	vou_dev_idx_e devId = output->devId;
	const vou_sync_info_t *sync_info;
	const vou_hdmi_clk_cfg_t *hdmi_clk_info;

	sync_info = _check_vou_sync_info(devId,
			output->output_info.width,
			output->output_info.height,
			output->output_info.frame_rate,
			output->output_info.progressive);
	if ( !sync_info ) {
		printe("invalid output info %d/%d/%d/%d!\n",
				output->output_info.width,
				output->output_info.height,
				output->output_info.frame_rate,
				output->output_info.progressive);
		return VOU_ERR_INVALID_SYNC_INFO;
	}
	hdmi_clk_info = _check_vou_hdmi_reg(sync_info->PixelRate);

	printm("[%d]%s[%dx%d/%d/%d]%dkHz -> %dkHz\n", output->devId, __FUNCTION__,
			sync_info->Hactvie,
			sync_info->Vactive,
			sync_info->FrameMode,
			sync_info->FrameRate,
			sync_info->PixelRate / 1000,
			hdmi_clk_info->PixelRate / 1000);

	// CMD Type IV:
	down(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].sema);
	if ( context->regsets[devId][VOU_REGSET_IDX_DEVICE].initialized &&
			(context->device[devId].width != output->output_info.width ||
			 context->device[devId].height != output->output_info.height ||
			 context->device[devId].frame_rate != output->output_info.frame_rate ||
			 context->device[devId].progressive != output->output_info.progressive) ){
		printe("[%d]cannot switch output info from %d/%d/%d/%d to %d/%d/%d/%d while device is still working!\n", devId,
				context->device[devId].width,
				context->device[devId].height,
				context->device[devId].frame_rate,
				context->device[devId].progressive,
				output->output_info.width,
				output->output_info.height,
				output->output_info.frame_rate,
				output->output_info.progressive);
		ret = VOU_ERR_INVALID_OPERATION;
	}
	else {
		context->device[devId].width        = output->output_info.width;
		context->device[devId].height       = output->output_info.height;
		context->device[devId].frame_rate   = output->output_info.frame_rate;
		context->device[devId].progressive  = output->output_info.progressive;
		context->device[devId].sync_info = sync_info;
		context->device[devId].hdmi_clk_info = hdmi_clk_info;
		if ( devId == VOU_DEV_IDX_DHD ) {
			if ( context->device[devId].width > 1920 ||
					!context->device[devId].progressive)
				context->glbcfg.vga_if_eb = false;
			else
				context->glbcfg.vga_if_eb = true;
		}
	}
	up(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].sema);
	OUT_D;
	return ret;
}

static inline vou_error_type_e _vou_cmd_set_galpha_info(vou_cfg_t *context, vou_galpha_info_t *galpha)
{
	vou_dev_idx_e devId = galpha->devId;
	vou_dev_info_t *dev_info = &context->devcfg[devId].dev_info;
	IN_D;

	if ( galpha->img0_g_alpha > 128 ||
			galpha->img1_g_alpha > 128 ||
			galpha->hc_g_alpha > 128 ||
			galpha->osd_g_alpha > 128 ) {
		return VOU_ERR_INVALID_PARAM;
	}
	// CMD Type I:
	if ( devId == VOU_DEV_IDX_DHD ) {
		spin_lock_bh(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].lock);
		context->device[devId].img0_on_top  = galpha->img0_on_top;
		context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg |= VOU_REGSET_IDX_DEVICE_ARG_CHN;

		context->device[devId].img0_g_alpha = galpha->img0_g_alpha;
		context->device[devId].img1_g_alpha = galpha->img1_g_alpha;
		context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg |= VOU_REGSET_IDX_DEVICE_ARG_LAYER;

		context->regsets[devId][VOU_REGSET_IDX_DEVICE].pending_wait_shadow = true;
		spin_unlock_bh(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].lock);
	}

	dev_info->hc_g_alpha = galpha->hc_g_alpha; // need refresh, atomic operation, one variable with one rdy bit, no need to protect
	dev_info->osd_g_alpha = galpha->osd_g_alpha;
	OUT_D;
	return VOU_ERR_NONE;
}

static inline vou_error_type_e _vou_cmd_set_graymode_info(vou_cfg_t *context, vou_graymode_info_t *gray)
{
	vou_dev_idx_e devId = gray->devId;
	IN_D;

	// CMD Type I:
	spin_lock_bh(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].lock);
	context->device[devId].gray_mode = gray->gray_mode_eb;
	context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg |= VOU_REGSET_IDX_DEVICE_ARG_CHN;

	context->regsets[devId][VOU_REGSET_IDX_DEVICE].pending_wait_shadow = true;
	spin_unlock_bh(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].lock);
	OUT_D;
	return VOU_ERR_NONE;
}

static inline vou_error_type_e _vou_cmd_set_testmode_info(vou_cfg_t *context, vou_testmode_info_t *testmode)
{
	vou_dev_idx_e devId = testmode->devId;
	IN_D;

	// CMD Type I:
	spin_lock_bh(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].lock);

	context->device[devId].test_mode    = testmode->test_mode;
	context->device[devId].test_mode_eb = testmode->test_mode_eb;
	context->device[devId].pattern_info.blk_w = testmode->blk_w - 1;
	context->device[devId].pattern_info.blk_h = testmode->blk_h - 1;
	context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg |= VOU_REGSET_IDX_DEVICE_ARG_CHN;

	context->regsets[devId][VOU_REGSET_IDX_DEVICE].pending_wait_shadow = true;
	spin_unlock_bh(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].lock);
	OUT_D;
	return VOU_ERR_NONE;
}

static inline vou_error_type_e _vou_cmd_set_bg_color(vou_cfg_t *context, vou_bg_color_cfg_t *bg)
{
	vou_dev_idx_e devId = bg->devId;
	IN_D;

	// CMD Type I:
	// can be set before kick off, and it will be applied after the first shadow done irq after kick off
	spin_lock_bh(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].lock);
	MEMCPY_STRUCT(context->device[devId].bg_info.video_yuv, bg->video_yuv);
	MEMCPY_STRUCT(context->device[devId].bg_info.blend_rgb, bg->blend_rgb);
	context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg |= VOU_REGSET_IDX_DEVICE_ARG_BG;

	context->regsets[devId][VOU_REGSET_IDX_DEVICE].pending_wait_shadow = true;
	// 1. if context->regsets[devId][VOU_REGSET_IDX_DEVICE].pending_wait_shadow,
	//   at least one of the param ( rim/ bg/ chn/ layer ) is set,
	//   and user can never unset it, so it is ok for tasklet to check it outside spinlock,
	//   while unsetting it must be put in spinlock
	// 2. if context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg & VOU_REGSET_IDX_DEVICE_ARG_BG,
	//   bg param is ready by now
	spin_unlock_bh(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].lock);
	OUT_D;
	return VOU_ERR_NONE;
}

static inline vou_error_type_e _vou_cmd_get_video_layer_info(vou_cfg_t *context, vou_video_layer_cfg_t *layerParam)
{
	vou_error_type_e ret = VOU_ERR_NONE;
	vou_dev_idx_e devId = layerParam->devId;
	vou_layer_idx_e layerId = layerParam->layerId;
	ret = _check_layer_against_device(devId, layerId);
	if ( ret )
		return ret;

	// CMD Type II:
	down(&context->regsets[devId][layerId].sema);
	layerParam->eb = context->layer[devId][layerId].eb;
	MEMCPY_STRUCT(layerParam->window, context->layer[devId][layerId].window);
	layerParam->rim_eb = context->layer[devId][layerId].rim_eb;
	layerParam->rim_color_idx = context->layer[devId][layerId].rim_color_idx;
	up(&context->regsets[devId][layerId].sema);
	return VOU_ERR_NONE;
}

static inline vou_error_type_e _vou_cmd_set_video_layer_info(vou_cfg_t *context, vou_video_layer_cfg_t *layerParam)
{
	vou_error_type_e ret = VOU_ERR_NONE;
	vou_dev_idx_e devId = layerParam->devId;
	vou_layer_idx_e layerId = layerParam->layerId;
	bool keep_sema = false;
	ret = _check_layer_against_device(devId, layerId);
	if ( ret )
		return ret;

	// CMD Type II:
	// 1. VOU_CMD_TOGGLE_DEV does not apply VOU_CMD_SET_VIDEO_LAYER_INFO
	// 2. VOU_CMD_SET_VIDEO_LAYER_INFO can be changed after kick off, and changes(layer turn on/off) will be written to hardware after next shadow done
	// 3. VOU_CMD_SET_VIDEO_LAYER_INFO can be changed after layer turned on, and changes will be written to hardware immediately
	down(&context->regsets[devId][layerId].sema);

	if ( layerParam->eb ) {
		if ( (layerParam->window.w & 0x1) || (layerParam->window.h & 0x1) ||
				layerParam->window.w < 16 || layerParam->window.h < 16 ) {
			printe("[%d]{%d} video layer size (%u,%u) must be at least 16 and 2 aligned!",
					devId, layerId, layerParam->window.w, layerParam->window.h);
			ret = VOU_ERR_INVALID_LAYER_ALIGN;
		}
		if ( (layerParam->window.x & 0x1) || (layerParam->window.y & 0x1) ) {
			printe("[%d]{%d} video layer start pos (%u,%u) must be 2 aligned!",
					devId, layerId, layerParam->window.x, layerParam->window.y);
			ret = VOU_ERR_INVALID_LAYER_ALIGN;
		}
		if ( layerParam->window.x + layerParam->window.w > context->devcfg[devId].dev_info.width ||
				layerParam->window.y + layerParam->window.h > context->devcfg[devId].dev_info.height ) {
			printe("[%d]{%d} video layer region(%u,%u,%u,%u) cannot exceed frame region(%u,%u)!",
					devId, layerId, layerParam->window.x, layerParam->window.y, layerParam->window.w, layerParam->window.h,
					context->devcfg[devId].dev_info.width, context->devcfg[devId].dev_info.height);
			ret = VOU_ERR_INVALID_LAYER_REGION;
		}

		if ( devId == VOU_DEV_IDX_DHD && layerId <= VOU_LAYER_V0B33 ) {
			int i, j;
			int newi = layerId / 4, newj = layerId % 4;
			image_roi_t *win;
			image_roi_t *newwin = &layerParam->window;
			for ( i = 0; i < 4; i++ ) {
				if ( ret != VOU_ERR_NONE )
					break;

				for ( j = 0; j < 4; j++ ) {
					if ( i == newi && j == newj )
						continue;
					if ( !context->layer[devId][i*4+j].eb )
						continue;
					win = &context->layer[devId][i*4+j].window;
					if ( win->y > newwin->y + newwin->h - 1 ) // if this layer is lacated below the new layer
						continue;
					if ( win->y + win->h - 1 < newwin->y ) // if this layer is lacated above the new layer
						continue;
					if ( j < newj ) { // if this layer has smaller j index
						if ( !(win->x + win->w - 1 < newwin->x) ) { // then it should be located on the left
							printe("[%d]{%d}%s layer (%d,%d) region(%u,%u,%u,%u) should be put to the right of layer (%d,%d) region(%u,%u,%u,%u)!\n",
									devId, layerId, __FUNCTION__,
									newi, newj, newwin->x, newwin->y, newwin->w, newwin->h,
									i, j, win->x, win->y, win->w, win->h);
							ret = VOU_ERR_INVALID_LAYER_REGION;
							break;
						}
					}
					else if ( j > newj ) { // if this layer has bigger j index
						if ( !(win->x > newwin->x + newwin->w - 1) ) { // then it should be located on the right
							printe("[%d]{%d}%s layer (%d,%d) region(%u,%u,%u,%u) should be put to the left of layer (%d,%d) region(%u,%u,%u,%u)!\n",
									devId, layerId, __FUNCTION__,
									newi, newj, newwin->x, newwin->y, newwin->w, newwin->h,
									i, j, win->x, win->y, win->w, win->h);
							ret = VOU_ERR_INVALID_LAYER_REGION;
							break;
						}
					}
					else { // should not put two layers has the them j index in the same row
						printe("[%d]{%d}%s layer (%d,%d) region(%u,%u,%u,%u) should not be put in the same row with layer (%d,%d) region(%u,%u,%u,%u)!\n",
								devId, layerId, __FUNCTION__,
								newi, newj, newwin->x, newwin->y, newwin->w, newwin->h,
								i, j, win->x, win->y, win->w, win->h);
						ret = VOU_ERR_INVALID_LAYER_REGION;
						break;
					}
				}
			}
		}

		if ( ret == VOU_ERR_NONE ) {
			context->layer[devId][layerId].eb = true;
			printm("[%d]{%d}%s set region(%u,%u,%u,%u)!\n", devId, layerId, __FUNCTION__,
					layerParam->window.x, layerParam->window.y, layerParam->window.w, layerParam->window.h);
			spin_lock_bh(&context->regsets[devId][layerId].lock);
			context->layer[devId][layerId].window = layerParam->window;
			context->layer[devId][layerId].rim_eb = layerParam->rim_eb;
			context->layer[devId][layerId].rim_color_idx = layerParam->rim_color_idx;
			spin_unlock_bh(&context->regsets[devId][layerId].lock);
		}
	}
	else {
		printm("[%d]{%d}%s set off!\n", devId, layerId, __FUNCTION__);
		ret = _layer_load_buffer(context, devId, layerId, VOU_REGOP_TYPE_IMMEDIATE_DISABLE, NULL, &keep_sema);
		if ( ret == VOU_ERR_NONE ) {
			context->layer[devId][layerId].eb = false;
			context->layer[devId][layerId].zoom_roi.w = context->layer[devId][layerId].zoom_roi.h = 0;
		}
	}

	if ( !keep_sema )
		up(&context->regsets[devId][layerId].sema);
	OUT_D;
	return ret;
}

static inline vou_error_type_e _vou_cmd_set_video_layer_csc(vou_cfg_t *context, vou_yuv_csc_cfg_t *csc)
{
	vou_error_type_e ret = VOU_ERR_NONE;
	vou_dev_idx_e devId = csc->devId;
	vou_layer_idx_e layerId = csc->layerId;
	vou_yuv_layer_t *layer;
	IN_D;
	ret = _check_layer_against_device(devId, layerId);
	if ( ret )
		return ret;

	// CMD Type III:
	if ( devId == VOU_DEV_IDX_DHD ) {
		if ( layerId == VOU_LAYER_V0 || layerId > VOU_LAYER_V1 ) {
			return VOU_ERR_INVALID_LAYER_ID;
		}
	}
	else if ( devId == VOU_DEV_IDX_DSD ) {
		if ( layerId != VOU_LAYER_V0 ) {
			return VOU_ERR_INVALID_LAYER_ID;
		}
	}

	if ( csc->eb ) {
		if ( csc->cm_param.sharpK[0] > csc->cm_param.sharpK[1] ||
				csc->cm_param.sharpThr[0] > csc->cm_param.sharpThr[1] ) {
			printe("[%d]invalid csc param!\n", devId);
			return VOU_ERR_INVALID_PARAM;
		}
	}

	layer = _get_yuv_layer(context, devId, layerId);
	spin_lock_bh(&context->regsets[devId][layerId].lock);
	if ( csc->eb ) {
		layer->cm_info = csc->cm_param;
		layer->cm_pending = true;
	}
	else {
		layer->cm_info = _cm_default;
		layer->cm_pending = true;
	}
	spin_unlock_bh(&context->regsets[devId][layerId].lock);
	OUT_D;
	return VOU_ERR_NONE;
}

static inline vou_error_type_e _vou_cmd_set_gui_layer_info(vou_cfg_t *context, vou_gui_layer_cfg_t *layerParam)
{
	vou_error_type_e ret = VOU_ERR_NONE;
	vou_dev_idx_e devId = layerParam->devId;
	vou_layer_idx_e layerId = layerParam->layerId;
	bool keep_sema = false;
	ret = _check_layer_against_device(devId, layerId);
	if ( ret )
		return ret;

	// CMD Type II:
	down(&context->regsets[devId][layerId].sema);
	// OSD/HC layer: no need to check alignment requirements for x/y/w/h
	// NOTICE: DSD HW disregards BIT0 of OSD/HC layer x/y/w/h

	if ( layerParam->eb ) {
		if ( layerParam->window.x + layerParam->window.w > context->devcfg[devId].dev_info.width ||
				layerParam->window.y + layerParam->window.h > context->devcfg[devId].dev_info.height ) {
			printe("[%d]{%d} gui layer region(%u,%u,%u,%u) cannot exceed frame region(%u,%u)!",
					devId, layerId, layerParam->window.x, layerParam->window.y, layerParam->window.w, layerParam->window.h,
					context->devcfg[devId].dev_info.width, context->devcfg[devId].dev_info.height);
			ret = VOU_ERR_INVALID_LAYER_REGION;
		}

		if ( layerId == VOU_LAYER_HC &&
				(layerParam->window.w > HC_SIZE || layerParam->window.h > HC_SIZE) ) {
			printe("[%d]{%d} hc layer size(%u,%u) cannot exceed layer limitation(%u,%u)!",
					devId, layerId, layerParam->window.w, layerParam->window.h, HC_SIZE, HC_SIZE);
			ret = VOU_ERR_INVALID_LAYER_REGION;
		}

		if ( ret == VOU_ERR_NONE ) {
			context->layer[devId][layerId].eb = true;
			printm("[%d]{%d}%s set region(%u,%u,%u,%u)!\n", devId, layerId, __FUNCTION__,
					layerParam->window.x, layerParam->window.y, layerParam->window.w, layerParam->window.h);
			spin_lock_bh(&context->regsets[devId][layerId].lock);
			MEMCPY_STRUCT(context->layer[devId][layerId].window, layerParam->window);
			if ( context->layer[devId][layerId].window.w != context->layer[devId][layerId].zoom_roi.w ||
					context->layer[devId][layerId].window.h != context->layer[devId][layerId].zoom_roi.h ) {
				context->layer[devId][layerId].zoom_roi.w = context->layer[devId][layerId].zoom_roi.h = 0;
			}
			spin_unlock_bh(&context->regsets[devId][layerId].lock);
		}
	}
	else {
		printm("[%d]{%d}%s set off!\n", devId, layerId, __FUNCTION__);
		ret = _layer_load_buffer(context, devId, layerId, VOU_REGOP_TYPE_IMMEDIATE_DISABLE, NULL, &keep_sema);
		if ( ret == VOU_ERR_NONE ) {
			context->layer[devId][layerId].eb = false;
			context->layer[devId][layerId].zoom_roi.w = context->layer[devId][layerId].zoom_roi.h = 0;
		}
	}

	if ( !keep_sema )
		up(&context->regsets[devId][layerId].sema);
	OUT_D;
	return ret;
}

static inline vou_error_type_e _vou_cmd_get_gui_layer_info(vou_cfg_t *context, vou_gui_layer_cfg_t *layerParam)
{
	vou_error_type_e ret = VOU_ERR_NONE;
	vou_dev_idx_e devId = layerParam->devId;
	vou_layer_idx_e layerId = layerParam->layerId;
	ret = _check_layer_against_device(devId, layerId);
	if ( ret )
		return ret;

	// CMD Type II:
	down(&context->regsets[devId][layerId].sema);
	layerParam->eb = context->layer[devId][layerId].eb;
	MEMCPY_STRUCT(layerParam->window, context->layer[devId][layerId].window);
	up(&context->regsets[devId][layerId].sema);
	return VOU_ERR_NONE;
}

static inline vou_error_type_e _vou_cmd_set_wbc_info(vou_cfg_t *context, vou_wbc_cfg_t *layerParam)
{ // width can be zero
	vou_error_type_e ret = VOU_ERR_NONE;
	vou_dev_idx_e devId = layerParam->devId;
	vou_layer_idx_e layerId = VOU_LAYER_WBC;
	bool has_region, valid_region = false;
	IN_D;
	ret = _check_layer_against_device(devId, layerId);
	if ( ret )
		return ret;

	// CMD Type II:
	down(&context->regsets[devId][layerId].sema);

	if ( ( layerParam->window.x == 0 &&
				layerParam->window.y == 0 &&
				layerParam->window.w == 0 &&
				layerParam->window.h == 0 ) ||
			( layerParam->window.x == 0 &&
			  layerParam->window.y == 0 &&
			  layerParam->window.w == context->devcfg[devId].dev_info.width &&
			  layerParam->window.h == context->devcfg[devId].dev_info.height ) ) {
		has_region = false;
	}
	else {
		has_region = true;
	}

	if ( devId == VOU_DEV_IDX_DHD &&
			( layerParam->src == VOU_WBC_SRC_V0 ||
			  layerParam->src == VOU_WBC_SRC_BLENDED_YUV ) ) {
		if ( has_region ) {
			if ( (layerParam->window.w & 0x3) || (layerParam->window.h & 0x3) ||
					layerParam->window.w < 16 || layerParam->window.h < 16 ) {
				printe("[%d]{%d} wbc src = %d size (%u,%u) must be at least 16 and 4 aligned!",
						devId, layerId, layerParam->src, layerParam->window.w, layerParam->window.h);
				ret = VOU_ERR_INVALID_LAYER_ALIGN;
			}
			if ( (layerParam->window.x & 0x1) || (layerParam->window.y & 0x1) ) {
				printe("[%d]{%d} wbc src = %d start pos (%u,%u) must be 2 aligned!",
						devId, layerId, layerParam->src, layerParam->window.x, layerParam->window.y);
				ret = VOU_ERR_INVALID_LAYER_ALIGN;
			}
			if ( layerParam->window.x + layerParam->window.w > context->devcfg[devId].dev_info.width ||
					layerParam->window.y + layerParam->window.h > context->devcfg[devId].dev_info.height ) {
				printe("[%d]{%d} wbc src = %d region(%u,%u,%u,%u) cannot exceed frame region(%u,%u)!",
						devId, layerId, layerParam->src, layerParam->window.x, layerParam->window.y, layerParam->window.w, layerParam->window.h,
						context->devcfg[devId].dev_info.width, context->devcfg[devId].dev_info.height);
				ret = VOU_ERR_INVALID_LAYER_REGION;
			}

			if ( ret == VOU_ERR_NONE ) {
				valid_region = true;
			}
		}
	}
	else {
		if ( has_region ) {
			printe("[%d]{%d} wbc src = %d does not support region!",
					devId, layerId, layerParam->src);
			ret = VOU_ERR_INVALID_LAYER_REGION;
		}
	}

	if ( ret == VOU_ERR_NONE ) {
		if ( devId == VOU_DEV_IDX_DHD ) {
			if ( layerParam->src != VOU_WBC_SRC_V0 &&
					layerParam->src != VOU_WBC_SRC_BLENDED_RGB &&
					layerParam->src != VOU_WBC_SRC_BLENDED_YUV ) {
				ret = VOU_ERR_INVALID_WBC_SRC;
			}
		}
		else if ( devId == VOU_DEV_IDX_DSD ) {
			if ( layerParam->src != VOU_WBC_SRC_BLENDED_YUV ) {
				ret = VOU_ERR_INVALID_WBC_SRC;
			}
		}
	}

	if ( ret == VOU_ERR_NONE ) {
		if ( valid_region ) {
			printm("[%d]{%d}%s set src = %d region(%u,%u,%u,%u)!\n", devId, layerId, __FUNCTION__,
					layerParam->src,
					layerParam->window.x, layerParam->window.y,
					layerParam->window.w, layerParam->window.h);
		}
		else {
			printm("[%d]{%d}%s set src = %d with full frame region!\n", devId, layerId, __FUNCTION__,
					layerParam->src);
		}
		spin_lock_bh(&context->regsets[devId][layerId].lock);
		if ( valid_region ) // allow valid and non-full region only
			MEMCPY_STRUCT(context->layer[devId][layerId].window, layerParam->window);
		else
			ZERO_FILL_STRUCT(context->layer[devId][layerId].window);
		MEMCPY_STRUCT(context->layer[devId][layerId].src, layerParam->src);
		spin_unlock_bh(&context->regsets[devId][layerId].lock);
	}

	up(&context->regsets[devId][layerId].sema);
	OUT_D;
	return ret;
}

static inline vou_error_type_e _vou_cmd_display_image(vou_cfg_t *context, vou_display_buffer_t *display_buffer)
{
	vou_error_type_e ret = VOU_ERR_NONE;
	vou_dev_idx_e devId = display_buffer->devId;
	vou_layer_idx_e layerId = display_buffer->layerId;
	image_buffer_t *buffer = display_buffer->buffer;
	bool keep_sema = false;

	if ( !buffer )
		return VOU_ERR_INVALID_BUF_PTR;
	if ( IMG_UUID_NULL == buffer->uuid )
		return VOU_ERR_INVALID_BUF_UUID;

	printd("[%d]{%d}%s %p(0x%08x,0x%08x)\n", display_buffer->devId, display_buffer->layerId,
			__FUNCTION__, buffer, buffer->phyAddr[0], buffer->phyAddr[1]);
	ret = _check_layer_against_device(devId, layerId);
	if ( ret )
		return ret;

	// CMD Type II:
	down(&context->regsets[devId][layerId].sema);
	ret = _check_buffer_against_layer(context, devId, layerId, buffer);

	if ( ret == VOU_ERR_NONE ) {
		ret = _layer_load_buffer(context, devId, layerId, VOU_REGOP_TYPE_IMMEDIATE_LOAD, buffer, &keep_sema);
	}

	if ( !keep_sema )
		up(&context->regsets[devId][layerId].sema);
	OUT_D;
	return ret;
}

static inline vou_error_type_e _vou_cmd_refresh_layer(vou_cfg_t *context, vou_dev_layer_t *dev_layer)
{
	vou_error_type_e ret = VOU_ERR_NONE;
	vou_dev_idx_e devId = dev_layer->devId;
	vou_layer_idx_e layerId = dev_layer->layerId;
	vou_layer_t *layer = &context->layer[devId][layerId];
	bool keep_sema = false;
	printd("%s[%d]{%d}\n", __FUNCTION__, dev_layer->devId, dev_layer->layerId);
	// check points I: those params that will never change
	ret = _check_layer_against_device(devId, layerId);
	if ( ret )
		return ret;

	if ( layerId == VOU_LAYER_WBC )
		return VOU_ERR_INVALID_LAYER_ID;

	// CMD Type II:
	down(&context->regsets[devId][layerId].sema);

	spin_lock_bh(&context->regsets[devId][layerId].lock);
	if ( !context->regsets[devId][layerId].initialized ) {
		dump_layer_e(context, devId, layerId, "%s layer disabled, cannot refresh", __FUNCTION__);
		ret = VOU_ERR_LAYER_DISABLED;
	}
	else if ( context->regsets[devId][layerId].pending_wait_shadow || // see above
			context->regsets[devId][layerId].pending_shadow_update ||
			context->regsets[devId][layerId].pending_switch_off) {
		dump_layer_e(context, devId, layerId, "%s layer unstable, cannot refresh", __FUNCTION__);
		ret = VOU_ERR_PREV_BUFF_PENDING;
	}
	spin_unlock_bh(&context->regsets[devId][layerId].lock);

	// check points II: those params that only changed by commands
	if ( ret == VOU_ERR_NONE ) {
		ret = _check_buffer_against_layer(context, devId, layerId, &layer->buffer); // layer->buffer will not be changed inisde semaphore
	}

	if ( ret == VOU_ERR_NONE ) {
		// check points III: (inside _layer_load_buffer()) those params that may be changed by tasklet
		ret = _layer_load_buffer(context, devId, layerId, VOU_REGOP_TYPE_IMMEDIATE_LOAD, &layer->buffer, &keep_sema);
	}
	if ( !keep_sema )
		up(&context->regsets[devId][layerId].sema);
	OUT_D;
	return ret;
}

static inline vou_error_type_e _vou_cmd_register_callbacks(vou_cfg_t *context, vou_register_cb_t *cb)
{
	context->postponed.release_cb = cb->release_cb;
	context->postponed.vsync_cb = cb->vsync_cb;
	context->postponed.priv_data = cb->priv_data;
	IN_D;
	return VOU_ERR_NONE;
}

static inline vou_error_type_e _vou_cmd_extra_set_cursor_pos(vou_cfg_t *context, vou_cursor_pos_t *cur)
{
	vou_error_type_e ret = VOU_ERR_NONE;
	vou_dev_idx_e devId = cur->devId;
	vou_layer_idx_e layerId = VOU_LAYER_HC;
	vou_layer_t *layer = &context->layer[devId][layerId];
	bool keep_sema = false;
	IN_D;
	ret = _check_layer_against_device(devId, layerId);
	if ( ret )
		return ret;

	// CMD Type II:
	down(&context->regsets[devId][layerId].sema);

	// auto correct position
	// allow user to move HC image partly out of region
	if ( cur->position.x < 0 )
		cur->position.x = 0;
	if ( cur->position.x >= context->devcfg[devId].dev_info.width )
		cur->position.x = context->devcfg[devId].dev_info.width - 2;
	if ( cur->position.y < 0 )
		cur->position.y = 0;
	if ( cur->position.y >= context->devcfg[devId].dev_info.height )
		cur->position.y = context->devcfg[devId].dev_info.height - 2;

	spin_lock_bh(&context->regsets[devId][layerId].lock);
	if ( !context->regsets[devId][layerId].initialized ) {
		printe("[%d]{%d}%s layer disabled, cannot set pos!\n", devId, layerId, __FUNCTION__);
		ret = VOU_ERR_LAYER_DISABLED;
	}
	else if ( context->regsets[devId][layerId].pending_wait_shadow || // see above
			context->regsets[devId][layerId].pending_shadow_update ||
			context->regsets[devId][layerId].pending_switch_off) {
		dump_layer_e(context, devId, layerId, "%s layer unstable, cannot refresh", __FUNCTION__);
		ret = VOU_ERR_PREV_BUFF_PENDING;
	}
	else {
		// skipped all those region check stuff
		layer->window.x = cur->position.x;
		layer->window.y = cur->position.y;
	}
	spin_unlock_bh(&context->regsets[devId][layerId].lock);

	if ( ret == VOU_ERR_NONE ) {
		printd("[%d]{%d}%s set pos(%u,%u)!\n", devId, layerId, __FUNCTION__, layer->window.x, layer->window.y);
		ret = _layer_load_buffer(context, devId, layerId, VOU_REGOP_TYPE_IMMEDIATE_LOAD, &layer->buffer, &keep_sema);
	}

	if ( !keep_sema )
		up(&context->regsets[devId][layerId].sema);
	OUT_D;
	return ret;
}

static inline vou_error_type_e _vou_cmd_extra_set_zoom_info(vou_cfg_t *context, vou_zoom_info_t *zoom)
{
	vou_error_type_e ret = VOU_ERR_NONE;
	vou_dev_idx_e devId = zoom->devId;
	vou_layer_idx_e layerId = zoom->layerId;
	vou_layer_t *layer;
	IN_D;
	ret = _check_layer_against_device(devId, layerId);
	if ( ret )
		return ret;
	layer = &context->layer[devId][layerId];

	if ( layerId > VOU_LAYER_HC ) {
		printe("[%d]{%d} does not support zoom crop!\n", devId, layerId);
		return VOU_ERR_INVALID_LAYER_ID;
	}

	// CMD Type III:
	// 1. VOU_CMD_TOGGLE_DEV does not apply VOU_CMD_EXTRA_SET_ZOOM_INFO
	// 2. VOU_CMD_EXTRA_SET_ZOOM_INFO can be changed after kick off, and changes will be written to hardware after next layer load buffer, no matter layer is turned on or not
	down(&context->regsets[devId][layerId].sema);

	if ( layerId <= VOU_LAYER_V0B33 ) {
		if ( zoom->roi.w > layer->window.w ||
				zoom->roi.h > layer->window.h ) {
			printe("[%d]{%d} zoom crop roi (%d,%d) cannot be larger than layer size(%d,%d)!\n",
					devId, layerId,
					zoom->roi.w, zoom->roi.h, layer->window.w, layer->window.h );
			ret = VOU_ERR_INVALID_ZOOM_SIZE;
		}

		if ( (zoom->roi.w > 0 && zoom->roi.w * 4 < layer->window.w) ||
				(zoom->roi.h > 0 && zoom->roi.h * 4 < layer->window.h) ) {
			printe("[%d]{%d} zoom crop size (%d,%d) cannot be smaller than 1/4 layer size(%d,%d)!\n",
					devId, layerId,
					zoom->roi.w, zoom->roi.h, layer->window.w/4, layer->window.h/4 );
			ret = VOU_ERR_INVALID_ZOOM_SIZE;
		}
	}
	else {
		if ( zoom->roi.w != layer->window.w ||
				zoom->roi.h != layer->window.h ) {
			printe("[%d]{%d} zoom crop size (%d,%d) must be equal to layer size(%u,%u)!\n",
					devId, layerId,
					zoom->roi.w, zoom->roi.h, layer->window.w, layer->window.h );
			ret = VOU_ERR_INVALID_ZOOM_SIZE;
		}
	}

	if ( layerId <= VOU_LAYER_V1 ) {
		if ( zoom->roi.x & 0x1 || zoom->roi.y & 0x1 ||
				zoom->roi.w & 0x1 || zoom->roi.h & 0x1 ) {
			printe("[%d]{%d} zoom crop pos (%d,%d,%d,%d) must be 2 aligned!\n",
					devId, layerId,
					zoom->roi.x, zoom->roi.y, zoom->roi.w, zoom->roi.h);
			ret = VOU_ERR_INVALID_ZOOM_SIZE;
		}
	}

	if ( layerId == VOU_LAYER_HC ) {
		if ( zoom->roi.x || zoom->roi.y ) {
			printe("[%d]{%d} HC does not support crop x/y (%d,%d,%d,%d)!\n",
					devId, layerId,
					zoom->roi.x, zoom->roi.y, zoom->roi.w, zoom->roi.h);
			ret = VOU_ERR_INVALID_ZOOM_SIZE;
		}
	}

	if ( ret == VOU_ERR_NONE ) {
		// update buffer is alway done by vou_cmd, use semaphore to protect it
		MEMCPY_STRUCT(layer->zoom_roi, zoom->roi);
	}

	up(&context->regsets[devId][layerId].sema);
	OUT_D;
	return ret;
}

static inline vou_error_type_e _vou_cmd_set_hdmi_auto_sample_rate(vou_cfg_t *context, vou_hdmi_audio_info_t *audio)
{
	vou_error_type_e ret = VOU_ERR_NONE;
	vou_dev_idx_e devId = VOU_DEV_IDX_DHD;
	vou_hdmi_audio_cfg_t *item, *base;
	int i, cnt;
	uint8_t tmp;

	IN_D;
	down(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].sema);
	if ( context->regsets[devId][VOU_REGSET_IDX_DEVICE].initialized ) {
		switch ( audio->rate ) {
			case HDMI_AUDIO_SAMPLE_RATE_32K:
				base = _vou_hdmi_audio_cfg_t_table_32k;
				cnt = ARRAY_SIZE(_vou_hdmi_audio_cfg_t_table_32k);
				break;
			case HDMI_AUDIO_SAMPLE_RATE_48K:
				base = _vou_hdmi_audio_cfg_t_table_48k;
				cnt = ARRAY_SIZE(_vou_hdmi_audio_cfg_t_table_48k);
				break;
			case HDMI_AUDIO_SAMPLE_RATE_44K1:
				base = _vou_hdmi_audio_cfg_t_table_48k;
				cnt = ARRAY_SIZE(_vou_hdmi_audio_cfg_t_table_48k);
				break;
			default:
				base = NULL;
				cnt = 0;
				break;
		}

		if ( cnt ) {
			for ( i = 0; i < cnt; i++ ) {
				item = &base[i];
				tmp = item->value;
				// N = 0x1880 instead of 0x1800 is all that 44.1 kHz needs
				if ( audio->rate == HDMI_AUDIO_SAMPLE_RATE_44K1 && item->offset == 0x3200 )
					tmp = 0x80;
				hdmi_write_register(&context->regbase, 0x0, item->offset, tmp);
			}

			tmp = (~0x60) & hdmi_read_register(&context->regbase, 0x0, 0x1000);
			hdmi_write_register(&context->regbase, 0x0, 0x1000, tmp);
		}
	}
	else {
		ret = VOU_ERR_DEVICE_DISABLED;
	}
	up(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].sema);
	return ret;
}

static inline vou_error_type_e _vou_cmd_set_custom_sync_info(vou_cfg_t *context, vou_custom_sync_t *arg)
{
	vou_error_type_e ret = VOU_ERR_NONE;
	vou_dev_idx_e devId = arg->devId;
	vou_device_t *device;

	if ( devId >= VOU_DEV_IDX_NUM )
		return VOU_ERR_INVALID_DEVICE_ID;
	device = &context->device[devId];

	// CMD Type IV:
	down(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].sema);
	if ( context->regsets[devId][VOU_REGSET_IDX_DEVICE].initialized ) {
		if ( device->sync_info != &device->custom_sync_info ||
				memcmp(&device->custom_sync_info, &arg->sync, sizeof(arg->sync)) ) {
			printe("[%d]cannot switch output info while device is still working!\n", devId);
			ret = VOU_ERR_INVALID_OPERATION;
		}
	}
	else {
		device->custom_sync_info = arg->sync;
		device->sync_info = &device->custom_sync_info;
		device->hdmi_clk_info = _check_vou_hdmi_reg(arg->sync.PixelRate);
		device->width = arg->sync.Hactvie;
		device->height = arg->sync.Vactive;
		device->frame_rate = arg->sync.FrameRate;
		device->progressive = arg->sync.FrameMode;
		if ( devId == VOU_DEV_IDX_DHD )
			context->glbcfg.vga_if_eb = device->width <= 1920 && device->progressive;
	}
	up(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].sema);
	return ret;
}

static inline vou_error_type_e _vou_cmd_hdmi_vo_control(vou_cfg_t *context, vou_hdmi_ctrl_t *arg)
{
	vou_regset_status_t *regset = &context->regsets[VOU_DEV_IDX_DHD][VOU_REGSET_IDX_DEVICE];

	if ( arg->devId != VOU_DEV_IDX_DHD )
		return VOU_ERR_INVALID_DEVICE_ID;

	down(&regset->sema);
	if ( regset->initialized )
		set_hdmi_cfg(context, arg->eb);
	up(&regset->sema);
	return VOU_ERR_NONE;
}

static inline vou_error_type_e _vou_cmd_set_y2r_matrix(vou_cfg_t *context, vou_y2r_cfg_t *arg)
{
	vou_dev_idx_e devId = arg->devId;

	if ( devId >= VOU_DEV_IDX_NUM )
		return VOU_ERR_INVALID_DEVICE_ID;

	down(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].sema);
	context->devcfg[devId].intf_info.y2r_matrix = arg->eb ? arg->matrix : _y2r_matrix;
	set_y2r_matrix(context, devId);
	up(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].sema);
	return VOU_ERR_NONE;
}

static inline vou_error_type_e _vou_cmd_get_y2r_matrix(vou_cfg_t *context, vou_y2r_cfg_t *arg)
{
	vou_dev_idx_e devId = arg->devId;

	if ( devId >= VOU_DEV_IDX_NUM )
		return VOU_ERR_INVALID_DEVICE_ID;

	down(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].sema);
	arg->matrix = context->devcfg[devId].intf_info.y2r_matrix;
	up(&context->regsets[devId][VOU_REGSET_IDX_DEVICE].sema);
	return VOU_ERR_NONE;
}

static inline vou_error_type_e _vou_cmd_get_hdmi_edid(vou_cfg_t *context, vou_hdmi_edid_t *arg)
{
	int ret;

	if ( arg->devId != VOU_DEV_IDX_DHD )
		return VOU_ERR_INVALID_DEVICE_ID;

	down(&context->regsets[VOU_DEV_IDX_DHD][VOU_REGSET_IDX_DEVICE].sema);
	ret = get_hdmi_edid(context, arg->data, sizeof(arg->data));
	up(&context->regsets[VOU_DEV_IDX_DHD][VOU_REGSET_IDX_DEVICE].sema);
	return ret ? VOU_ERR_TIMEOUT : VOU_ERR_NONE;
}

static inline vou_error_type_e _vou_cmd_set_hdmi_pol(vou_cfg_t *context, vou_hdmi_pol_t *arg)
{
	vou_regset_status_t *regset = &context->regsets[VOU_DEV_IDX_DHD][VOU_REGSET_IDX_DEVICE];
	vou_device_t *device = &context->device[VOU_DEV_IDX_DHD];

	if ( arg->devId != VOU_DEV_IDX_DHD )
		return VOU_ERR_INVALID_DEVICE_ID;

	// CMD Type I:
	spin_lock_bh(&regset->lock);
	device->out_hsync_pol = arg->hsync;
	device->out_vsync_pol = arg->vsync;
	device->out_de_pol = arg->de;
	regset->arg |= VOU_REGSET_IDX_DEVICE_ARG_POL;
	regset->pending_wait_shadow = true;
	spin_unlock_bh(&regset->lock);
	return VOU_ERR_NONE;
}

vou_error_type_e vou_cmd_context(vou_cfg_t *context, vou_cmd_e cmd, void *arg)
{
	vou_error_type_e ret = VOU_ERR_NONE;

	printd("%s=%d\n", __FUNCTION__, cmd);
	switch ( cmd ) {
		case VOU_CMD_ENABLE:
			// CMD Type V:
			// 1. top level infomation
			ret = _vou_cmd_enable(context);
			break;
		case VOU_CMD_DISABLE:
			// CMD Type V:
			ret = _vou_cmd_disable(context);
			break;
		case VOU_CMD_DETECT_VO_INTF:
			// CMD Type V:
			ret = _vou_cmd_detect_vo_intf(context, (vou_intf_detect_t*)arg);
			break;
		case VOU_CMD_TOGGLE_VO_INTF:
			// CMD Type V:
			ret = _vou_cmd_toggle_vo_intf(context, (vou_intf_eb_t*)arg);
			break;
		case VOU_CMD_TOGGLE_DEV:
			// CMD Type IV:
			// 1. device level infomation
			ret = _vou_cmd_toggle_dev(context, (vou_dev_toggle_t*)arg);
			break;
		case VOU_CMD_SET_RIM_INFO:
			// CMD Type I:
			// 1. VOU_CMD_TOGGLE_DEV applies rim info when kick off, if VOU_CMD_SET_RIM_INFO is not set, default value will be used
			// 2. VOU_CMD_SET_RIM_INFO can be changed after kick off, and changes will be written to hardware after next shadow done
			ret = _vou_cmd_set_rim_info(context, (vou_rim_cfg_t*)arg);
			break;
		case VOU_CMD_GET_DEV_OUTPUT_INFO:
			// CMD Type IV:
			ret = _vou_cmd_get_dev_output_info(context, (vou_dev_output_info_t*)arg);
			break;
		case VOU_CMD_SET_DEV_OUTPUT_INFO:
			// CMD Type IV:
			ret = _vou_cmd_set_dev_output_info(context, (vou_dev_output_info_t*)arg);
			break;
		case VOU_CMD_SET_GALPHA_INFO:
			// CMD Type I:
			ret = _vou_cmd_set_galpha_info(context, (vou_galpha_info_t*)arg);
			break;
		case VOU_CMD_SET_GRAYMODE_INFO:
			// CMD Type I:
			ret = _vou_cmd_set_graymode_info(context, (vou_graymode_info_t*)arg);
			break;
		case VOU_CMD_SET_TESTMODE_INFO:
			// CMD Type I:
			ret = _vou_cmd_set_testmode_info(context, (vou_testmode_info_t*)arg);
			break;
		case VOU_CMD_SET_BG_COLOR:
			// CMD Type I:
			ret = _vou_cmd_set_bg_color(context, (vou_bg_color_cfg_t*)arg);
			break;
		case VOU_CMD_GET_VIDEO_LAYER_INFO:
			// CMD Type II:
			ret = _vou_cmd_get_video_layer_info(context, (vou_video_layer_cfg_t*)arg);
			break;
		case VOU_CMD_SET_VIDEO_LAYER_INFO:
			// CMD Type II:
			// 1. VOU_CMD_TOGGLE_DEV does not apply VOU_CMD_SET_VIDEO_LAYER_INFO
			// 2. VOU_CMD_SET_VIDEO_LAYER_INFO can be changed after kick off, and changes(layer turn on/off) will be written to hardware after next shadow done
			// 3. VOU_CMD_SET_VIDEO_LAYER_INFO can be changed after layer turned on, and changes will be written to hardware immediately
			ret = _vou_cmd_set_video_layer_info(context, (vou_video_layer_cfg_t*)arg);
			break;
		case VOU_CMD_SET_VIDEO_LAYER_CSC:
			// CMD Type III:
			ret = _vou_cmd_set_video_layer_csc(context, (vou_yuv_csc_cfg_t*)arg);
			break;
		case VOU_CMD_SET_GUI_LAYER_INFO:
			// CMD Type II:
			ret = _vou_cmd_set_gui_layer_info(context, (vou_gui_layer_cfg_t*)arg);
			break;
		case VOU_CMD_GET_GUI_LAYER_INFO:
			// CMD Type II:
			ret = _vou_cmd_get_gui_layer_info(context, (vou_gui_layer_cfg_t*)arg);
			break;
		case VOU_CMD_SET_WBC_INFO:
			// CMD Type II:
			ret = _vou_cmd_set_wbc_info(context, (vou_wbc_cfg_t*)arg);
			break;
		case VOU_CMD_DISPLAY_IMAGE:
			// CMD Type II:
			ret = _vou_cmd_display_image(context, (vou_display_buffer_t*)arg);
			break;
		case VOU_CMD_REFRESH_LAYER:
			// CMD Type II:
			ret = _vou_cmd_refresh_layer(context, (vou_dev_layer_t*)arg);
			break;
		case VOU_CMD_REGISTER_CALLBACKS:
			ret = _vou_cmd_register_callbacks(context, (vou_register_cb_t*)arg);
			break;
		case VOU_CMD_EXTRA_SET_CURSOR_POS:
			// CMD Type II:
			ret = _vou_cmd_extra_set_cursor_pos(context, (vou_cursor_pos_t*)arg);
			break;
		case VOU_CMD_EXTRA_SET_ZOOM_INFO:
			// CMD Type III:
			// 1. VOU_CMD_TOGGLE_DEV does not apply VOU_CMD_EXTRA_SET_ZOOM_INFO
			// 2. VOU_CMD_EXTRA_SET_ZOOM_INFO can be changed after kick off, and changes will be written to hardware after next layer load buffer, no matter layer is turned on or not
			ret = _vou_cmd_extra_set_zoom_info(context, (vou_zoom_info_t*)arg);
			break;
		case VOU_CMD_SET_HDMI_AUTO_SAMPLE_RATE:
			ret = _vou_cmd_set_hdmi_auto_sample_rate(context, (vou_hdmi_audio_info_t*)arg);
			break;
		case VOU_CMD_SET_CUSTOM_SYNC_INFO:
			// CMD Type IV:
			ret = _vou_cmd_set_custom_sync_info(context, (vou_custom_sync_t*)arg);
			break;
		case VOU_CMD_HDMI_VO_CONTROL:
			ret = _vou_cmd_hdmi_vo_control(context, (vou_hdmi_ctrl_t*)arg);
			break;
		case VOU_CMD_SET_Y2R_MATRIX:
			ret = _vou_cmd_set_y2r_matrix(context, (vou_y2r_cfg_t*)arg);
			break;
		case VOU_CMD_GET_Y2R_MATRIX:
			ret = _vou_cmd_get_y2r_matrix(context, (vou_y2r_cfg_t*)arg);
			break;
		case VOU_CMD_GET_HDMI_EDID:
			ret = _vou_cmd_get_hdmi_edid(context, (vou_hdmi_edid_t*)arg);
			break;
		case VOU_CMD_SET_HDMI_POL:
			// CMD Type I:
			ret = _vou_cmd_set_hdmi_pol(context, (vou_hdmi_pol_t*)arg);
			break;
		default:
			ret = VOU_ERR_INVALID_PARAM;
			break;
	}

	OUT_D;
	return ret;
}

void _vou_dump_context(vou_cfg_t *context)
{
	int i, j, k;
	vou_dev_idx_e devId;
	vou_layer_idx_e layerId;
	char buf[64];

	typedef struct {
		uint32_t start;
		uint32_t end;
	} dump_info_t;

	dump_info_t dump_info[3] = {
		{.start = 0x0,    .end = 0x40},
		{.start = 0x400,  .end = 0x640},
		{.start = 0x1000, .end = 0x1600},
	};

	printm("-----------------------dump registers------------------------\n");
	printm(" vou clk        = 0x%08x\n",
			apb_read_register(&context->regbase, APB_BASE, OFFSET_CKG_CFG));
	printm(" vio sys clk    = 0x%08x\n",
			topclk_read_register(&context->regbase, 0x200, 0x24));
	printm(" tve output clk = 0x%08x\n",
			topapb_read_register(&context->regbase, 0x0, 0x6c));
	for ( i = 0; i < ARRAY_SIZE(dump_info); i++ ) {
		printm("\n");
		for ( j = dump_info[i].start; j < dump_info[i].end; j += 0x10 ) {
			buf[0] = '\0';
			sprintf(buf + strlen(buf), "0x%04x: ", j);
			for ( k = 0; k < 0x10; k += 0x4 ) {
				sprintf(buf + strlen(buf), "0x%08x ", vou_read_register(&context->regbase, 0x0, j + k));
			}
			printm("%s\n", buf);
		}
	}
	printm("---------------------------end dump--------------------------\n");

	printm("-------------------------dump struct-------------------------\n");
	for ( i = 0; i < VOU_DEV_IDX_NUM; i++ ) {
		devId = i;
		printm("[%d]dump output info (%d,%d,%d,%d)\n",
				devId, context->device[devId].width,
				context->device[devId].height,
				context->device[devId].progressive,
				context->device[devId].frame_rate);
		for ( j = 0; j < VOU_LAYER_NUM; j++ ) {
			layerId = j;
			if ( VOU_ERR_NONE == _check_layer_against_device(devId, layerId) ) {
				dump_layer_m(context, devId, layerId, "dump layer win(%d,%d,%d,%d) zoom(%d,%d,%d,%d)",
						context->layer[devId][layerId].window.x,
						context->layer[devId][layerId].window.y,
						context->layer[devId][layerId].window.w,
						context->layer[devId][layerId].window.h,
						context->layer[devId][layerId].zoom_roi.x,
						context->layer[devId][layerId].zoom_roi.y,
						context->layer[devId][layerId].zoom_roi.w,
						context->layer[devId][layerId].zoom_roi.h);
			}
		}
	}
	printm("---------------------------end dump--------------------------\n");
}

vou_error_type_e vou_deinit_context(vou_cfg_t *context)
{
	IN_D;

	printd("DDR = [0x%08x,0x%08x]\n", DDR_START, DDR_END);
	printd("const = %d\n", sizeof(_cm_default) + sizeof(_glb) + sizeof(_a_dev_info) + sizeof(_clamp_info) + sizeof(_clip_info) + sizeof(_hdmi_info) + sizeof(_y2r_matrix) + sizeof(_dsd_clip_info) + sizeof(_fetch_sc) + sizeof(_wbc_sc) + sizeof(_vou_vga_hdmi_sync_table) + sizeof(_vou_cvbs_sync_table) + sizeof(_vou_hdmi_clk_cfg_t_table));
	printd("sizeof(_cm_default) = %d\n", sizeof(_cm_default));
	printd("sizeof(_glb) = %d\n", sizeof(_glb));
	printd("sizeof(_a_dev_info) = %d\n", sizeof(_a_dev_info));
	printd("sizeof(_clamp_info) = %d\n", sizeof(_clamp_info));
	printd("sizeof(_clip_info) = %d\n", sizeof(_clip_info));
	printd("sizeof(_hdmi_info) = %d\n", sizeof(_hdmi_info));
	printd("sizeof(_y2r_matrix) = %d\n", sizeof(_y2r_matrix));
	printd("sizeof(_dsd_clip_info) = %d\n", sizeof(_dsd_clip_info));
	printd("sizeof(_fetch_sc) = %d\n", sizeof(_fetch_sc));
	printd("sizeof(_wbc_sc) = %d\n", sizeof(_wbc_sc));
	printd("sizeof(_vou_vga_hdmi_sync_table) = %d\n", sizeof(_vou_vga_hdmi_sync_table));
	printd("sizeof(_vou_cvbs_sync_table) = %d\n", sizeof(_vou_cvbs_sync_table));
	printd("sizeof(_vou_hdmi_clk_cfg_t_table) = %d\n", sizeof(_vou_hdmi_clk_cfg_t_table));

	printd("sizeof(vou_cfg_t) = %d\n", sizeof(vou_cfg_t));
	printd("sizeof(glbcfg)) = %d\n", sizeof(context->glbcfg));
	printd("sizeof(devcfg)) = %d\n", sizeof(context->devcfg));
	printd("    sizeof(vou_yuv_layer_t)) = %d * 18 * 2\n", sizeof(vou_yuv_layer_t));
	printd("    sizeof(vou_yuv_layer_t)) = %d * 2 * 2\n", sizeof(vou_argb_layer_t));
	printd("sizeof(fetch_sc)) = %d\n", sizeof(context->fetch_sc));
	printd("sizeof(wbc_sc)) = %d\n", sizeof(context->wbc_sc));
	printd("sizeof(intf_eb)) = %d\n", sizeof(context->intf_eb));
	printd("sizeof(regsets)) = %d\n", sizeof(context->regsets));
	printd("    sizeof(vou_regset_status_t)) = %d * 27 * 2\n", sizeof(vou_regset_status_t));
	printd("sizeof(device)) = %d\n", sizeof(context->device));
	printd("sizeof(layer)) = %d\n", sizeof(context->layer));
	printd("sizeof(postponed)) = %d\n", sizeof(context->postponed));

	_vou_clk_down(context);
	OUT_D;
	return VOU_ERR_NONE;
}

// 1. clear irq mask ( by irq handler )
// 2. block api calls
// 3. wait for all pending ops
// 4. turn off work ctrl & wait for debug1 to stop & stop & reset ( by kickoff disable)
// 5. kick off with chn_cfg & layers
void _vou_restore_device(vou_cfg_t *context, vou_dev_idx_e devId)
{
	int i;

	for ( i = VOU_REGSET_IDX_NUM - 1; i >= 0; i-- ) {
		if ( down_timeout(&context->regsets[devId][i].sema, 10 * msecs_to_jiffies(VOU_TIMEOUT_MS)) ) {
			printe("[%d]{%d}%s lock lld interface time out!\n", devId, i, __FUNCTION__);
			goto out;
		}
		// the user may have stopped the device since
		if ( i == VOU_REGSET_IDX_DEVICE && !context->regsets[devId][i].initialized ) {
			i--;
			goto out;
		}
	}

	_vou_dump_context(context);

	printe("[%d]%s try to wait for pending!\n", devId, __FUNCTION__);
	if ( _wait_for_pending_status(context, devId, 0, VOU_REGSET_IDX_NUM) )
		goto out;
	printe("[%d]%s wait for pending done!\n", devId, __FUNCTION__);

	// kick off disable
	_vou_dev_kickoff(context, devId, false);
	context->regsets[devId][VOU_REGSET_IDX_DEVICE].initialized = false;

	// layers
	for ( i = 0; i < VOU_LAYER_WBC; i++ ) {
		vou_layer_idx_e layerId = i;
		if ( context->regsets[devId][layerId].initialized ) {
			_load_buffer(context, devId, layerId, VOU_REGOP_TYPE_RESTORE);
		}
	}

	// rim/bg/chn/layer
	if ( context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg ) {
		context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg |= (context->regsets[devId][VOU_REGSET_IDX_DEVICE].arg >> 16);
		_apply_dev_cfg(context, devId, VOU_REGOP_TYPE_RESTORE);
	}

	// kick off enable with all layers & dev cfg
	_vou_dev_kickoff(context, devId, true);
	context->regsets[devId][VOU_REGSET_IDX_DEVICE].initialized = true;

	i = -1;
out:
	// i is the last one that is not locked
	while ( ++i < VOU_REGSET_IDX_NUM )
		up(&context->regsets[devId][i].sema);
	printe("[%d]%s unlock lld interface done!\n", devId, __FUNCTION__);
}

void _vou_restore_dhd(struct work_struct *ptr)
{
	vou_cfg_t *context = container_of(ptr, vou_cfg_t, restore_dhd);
	_vou_restore_device(context, VOU_DEV_IDX_DHD);
}

void _vou_restore_dsd(struct work_struct *ptr)
{
	vou_cfg_t *context = container_of(ptr, vou_cfg_t, restore_dsd);
	_vou_restore_device(context, VOU_DEV_IDX_DSD);
}

int irq_err_handler(vou_cfg_t *context, vou_dev_idx_e devId, uint32_t irqBits)
{
	union _VOU_CHN_INT_STS_tag sts = {};
	sts.dwValue = irqBits;

	printx("[%d]vou_err_irq[0x%08x]!\n", devId, irqBits);

#define CHECK_ERR_IRQ(sts, err)                                         \
	do {                                                            \
		if (sts.mBits.err) {                                    \
			printx("[%d]%s!\n", devId, #err);               \
		}                                                       \
	} while(0)

	CHECK_ERR_IRQ(sts, chn_underrun);
	CHECK_ERR_IRQ(sts, wbc_overflow);
	CHECK_ERR_IRQ(sts, osd_fbc_err);
	CHECK_ERR_IRQ(sts, cf10_fbc_err);
	CHECK_ERR_IRQ(sts, tt_slice0_err);
	CHECK_ERR_IRQ(sts, tt_slice1_err);
	CHECK_ERR_IRQ(sts, tt_slice2_err);
	CHECK_ERR_IRQ(sts, tt_slice3_err);
	CHECK_ERR_IRQ(sts, img_state_err);
	CHECK_ERR_IRQ(sts, size_violation);

	if ( vo_hw_error(devId, irqBits) )
		vou_restart_context(context, devId);

	return 0;
}

void vou_restart_context(vou_cfg_t *context, vou_dev_idx_e devId)
{
	if ( devId == VOU_DEV_IDX_DHD )
		schedule_work(&context->restore_dhd);
	else if ( devId == VOU_DEV_IDX_DSD )
		schedule_work(&context->restore_dsd);
}

/* swap out buffers by handle software flag: pending_shadow_update/pending_switch_off
 * 1. tasklet gets spinlock just before user task: pending_flag_check fails.
 *                                                                                 [            (spin lock)             ]
 *                                                                                 [config_regs - rdy_bit - pending_flag](user task)
 *     shadow_update(hardware) - [pending_flag_check - rdy_bit_check - swap_buffer](tasklet)
 * 2. shadow_update comes before rdy_bit, tasklet waits on spinlock because user task has it: rdy_bit_check fails.
 *                            [config_regs - rdy_bit - pending_flag](user task)
 *     shadow_update(hardware)                                     - [pending_flag_check - rdy_bit_check - swap_buffer](tasklet)
 * 3. shadow_update comes after rdy_bit, tasklet waits on spinlock because user task has it: success, do swap_buffer
 * 4. shadow_update comes after rdy_bit, tasklet gets spinlock after user task drops it: success, do swap_buffer
 *     [config_regs - rdy_bit - pending_flag](user task)
 *                            shadow_update - [pending_flag_check - rdy_bit_check - swap_buffer](tasklet)
 * CORNER CASE:
 * VOU_LAYER_V0, VOU_LAYER_V1, VOU_LAYER_OSD, VOU_LAYER_HC share the same eb_rdy_bit
 * VOU_LAYER_V0B00 ~ VOU_LAYER_V0B33 has 2 levels of rdy bits: other_update_rdy, v0_b00_update_rdy ~ v0_b33_update_rdy
 * when handing pending_switch_off, eb_rdy_bit of those related layers may affect other layers, which defers buffer swap out
 */

int irq_shadow_done_handler(vou_cfg_t *context, vou_dev_idx_e devId)
{
	int i;
	int regsetId, layerId;
	uint32_t release_locked;
	bool unload_wbc = false;
	bool release_sema;

	uint32_t rdy = get_update_ctrl(context, devId); // we assume that update ctrl bits will not be changed during current frame time after previous shadow done irq

	ZERO_FILL_POINTER(&context->postponed.vsync_update_buffer[devId]);
	for ( i = 0; i < VOU_LAYER_NUM; i++ ) { // layer regset: pending_shadow_update/pending_switch_off: handle swapped out buffers
		layerId = i;
		release_sema = false;
		release_locked = IMG_UUID_NULL;
		spin_lock_bh(&context->regsets[devId][layerId].lock);
		if ( context->regsets[devId][layerId].pending_shadow_update &&
				!(_layerId_to_rdy(layerId) & rdy ) ) { // rdy bit cleared by hw
			context->regsets[devId][layerId].pending_shadow_update = false;
			if ( layerId == VOU_LAYER_WBC ) {
				unload_wbc = true;
			}
			else {
				release_sema = true;
			}

			if ( context->layer[devId][layerId].locked &&
					context->layer[devId][layerId].locked != context->layer[devId][layerId].loaded) {
				release_locked = context->layer[devId][layerId].locked;
			}
			context->layer[devId][layerId].locked = context->layer[devId][layerId].loaded;
			context->layer[devId][layerId].loaded = IMG_UUID_NULL;

			printd("[%d]{%d}%s buffer locked 0x%x/0x%x/0x%x!\n", devId, layerId, __FUNCTION__,
					context->layer[devId][layerId].updated,
					context->layer[devId][layerId].loaded,
					context->layer[devId][layerId].locked);
			context->postponed.vsync_update_buffer[devId][layerId] = context->layer[devId][layerId].locked;
		}

		if ( context->regsets[devId][layerId].pending_switch_off &&
				!((_layerId_to_rdy(layerId) | _layerId_to_eb_rdy(layerId)) & rdy ) ) { // rdy bit cleared by hw
			context->regsets[devId][layerId].pending_switch_off = false;
			release_sema = true;

			release_locked = context->layer[devId][layerId].locked;
			context->layer[devId][layerId].locked = IMG_UUID_NULL;

			printd("[%d]{%d}%s buffer released 0x%x/0x%x/0x%x!\n", devId, layerId, __FUNCTION__,
					context->layer[devId][layerId].updated,
					context->layer[devId][layerId].loaded,
					context->layer[devId][layerId].locked);
		}
		spin_unlock_bh(&context->regsets[devId][layerId].lock);

		if ( context->postponed.release_cb ) {
			if ( release_locked ) {
				context->postponed.release_cb(devId, layerId, release_locked, context->postponed.priv_data);
				printd("[%d]{%d}%s buffer 0x%x send back to user!\n", devId, layerId, __FUNCTION__, release_locked);
			}
		}

		if ( release_sema) {
			up(&context->regsets[devId][layerId].sema);
			printd("[%d]{%d}%s sema release!\n", devId, layerId, __FUNCTION__);
		}
	}

	if ( context->postponed.vsync_cb ) {
		context->postponed.vsync_cb(devId, context->postponed.vsync_update_buffer[devId], context->postponed.priv_data);
	}

	if ( unload_wbc ) {
		_layer_load_buffer(context, devId, VOU_LAYER_WBC, VOU_REGOP_TYPE_DELAYED_UNLOAD, NULL, NULL);
	}

	for ( i = 0; i < VOU_REGSET_IDX_NUM; i++ ) { // all regset: pending_wait_shadow: delayed register updates
		regsetId = i;
		if ( context->regsets[devId][regsetId].pending_wait_shadow ) {
			switch ( regsetId ) {
				case VOU_LAYER_V0B00:
				case VOU_LAYER_V0B01:
				case VOU_LAYER_V0B02:
				case VOU_LAYER_V0B03:
				case VOU_LAYER_V0B10:
				case VOU_LAYER_V0B11:
				case VOU_LAYER_V0B12:
				case VOU_LAYER_V0B13:
				case VOU_LAYER_V0B20:
				case VOU_LAYER_V0B21:
				case VOU_LAYER_V0B22:
				case VOU_LAYER_V0B23:
				case VOU_LAYER_V0B30:
				case VOU_LAYER_V0B31:
				case VOU_LAYER_V0B32:
				case VOU_LAYER_V0B33:
				case VOU_LAYER_V0:
				case VOU_LAYER_V1:
				case VOU_LAYER_OSD:
				case VOU_LAYER_HC:
					_layer_load_buffer(context, devId, regsetId, VOU_REGOP_TYPE_DELAYED, NULL, NULL); // will check pending_wait_shadow again inside this function call
					break;
				case VOU_REGSET_IDX_DEVICE:
					_apply_dev_cfg(context, devId, VOU_REGOP_TYPE_DELAYED);
					break;
				default:
					break;
			}
		}
	}

	if (context->postponed.rdy[devId]) {
		printd("delay rdy = 0x%x\n", context->postponed.rdy[devId]);
		set_update_ctrl(context, devId, context->postponed.rdy[devId]);
		context->postponed.rdy[devId] = 0x0;
	}

	return 0;
}

vou_error_type_e vou_one_time_prepare(vou_cfg_t *context)
{
	int i, j;

	IN_D;
	vou_dev_init_regbufidx(context);

	for ( i = 0; i < VOU_DEV_IDX_NUM; i++ ) {
		for ( j = 0; j < VOU_REGSET_IDX_NUM; j++ ) {
			sema_init(&context->regsets[i][j].sema, 1);
			spin_lock_init(&context->regsets[i][j].lock);
		}
	}
	INIT_WORK(&context->restore_dhd, _vou_restore_dhd);
	INIT_WORK(&context->restore_dsd, _vou_restore_dsd);

	OUT_D;
	return VOU_ERR_NONE;
}

vou_error_type_e vou_one_time_destroy(vou_cfg_t *context)
{
	IN_D;

	cancel_work_sync(&context->restore_dhd);
	cancel_work_sync(&context->restore_dsd);

	OUT_D;
	return VOU_ERR_NONE;
}
