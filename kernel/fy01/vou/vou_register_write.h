#ifndef _VOU_REGISTER_WRITE_H_
#define _VOU_REGISTER_WRITE_H_

#include "vou_proc.h"

#ifdef __cplusplus
extern "C" {
#endif

void vou_dev_init_regbufidx(vou_cfg_t *context);
void vou_dev_init_regbufdata(vou_cfg_t *context, vou_dev_idx_e devId);
void set_clk_eb(vou_cfg_t *context);
void set_global(vou_cfg_t *context);
void set_work_ctrl(vou_cfg_t *context, vou_dev_idx_e devId, uint8_t force, uint8_t eb);
void set_update_ctrl(vou_cfg_t *context, vou_dev_idx_e devId, uint32_t ctrl);
uint32_t get_update_ctrl(vou_cfg_t *context, vou_dev_idx_e devId);
uint32_t get_debug1(vou_cfg_t *context, vou_dev_idx_e devId);
void set_irq_mask(vou_cfg_t *context, vou_dev_idx_e devId, uint32_t mask);
void set_tve_clamp_info(vou_cfg_t *context);
void set_tve_sync_info(vou_cfg_t *context);
void set_tve_fir_cfg(vou_cfg_t *context);
void set_cvbs_video_info(vou_cfg_t *context);
void set_chn_cfg(vou_cfg_t *context, vou_dev_idx_e devId);
void set_img_layer_cfg(vou_cfg_t *context, vou_dev_idx_e devId);
void set_bg_info(vou_cfg_t *context, vou_dev_idx_e devId);
void set_active_info(vou_cfg_t *context, vou_dev_idx_e devId);
void set_blank_info(vou_cfg_t *context, vou_dev_idx_e devId);
void set_clip_info(vou_cfg_t *context, vou_dev_idx_e devId);
void set_y2r_matrix(vou_cfg_t *context, vou_dev_idx_e devId);
void set_rim_info(vou_cfg_t *context, vou_dev_idx_e devId);
void set_test_pattern_info(vou_cfg_t *context, vou_dev_idx_e devId);
void set_image_block(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId);
void set_image_block_csc(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId);
void set_gui_layer(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId);
void set_vou_hdmi_cfg(vou_cfg_t *context);
void set_hdmi_cfg(vou_cfg_t *context, bool eb);
void set_vga_cfg(vou_cfg_t *context);
int get_hdmi_edid(vou_cfg_t *context, uint8_t *data, int len);
uint32_t set_wbc(vou_cfg_t *context, vou_dev_idx_e devId);
void set_scalar_coef(vou_cfg_t *context, vou_dev_idx_e devId, vou_sc_idx_e sidx);
vou_yuv_layer_t *_get_yuv_layer(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId);
vou_argb_layer_t *_get_argb_layer(vou_cfg_t *context, vou_dev_idx_e devId, vou_layer_idx_e layerId);

#ifdef __cplusplus
}
#endif

#endif
