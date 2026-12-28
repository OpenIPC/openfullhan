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
#include "viu_lld_interface.h"
#include "viu_proc.h"
#include "viu_util.h"

int viu_init(void)
{
	struct viu_dev_mgr *viu_mgr = get_viu_dev_mgr();
	if(viu_mgr == NULL){
		pr_info("[viulld]:viuerr:viu_init not init\n");
		return -1;
	}
	mutex_lock(&viu_mgr->viu_mgr_lock);
	d_inf(D_INF_INFO,"viu_init.initcnt:%d\n",viu_mgr->init_cnt);
	viu_mgr->init_cnt++;
	if(viu_mgr->init_cnt == 1){
		viu_clk_enable(1);
#if VIU_EVB_EN
		viu_set_pinmux_and_ad_clk();
#else
		viu_set_gpio();
#endif
		viu_init_dev_cfg();
	}
	mutex_unlock(&viu_mgr->viu_mgr_lock);
	return 0;
}

int viu_deinit(void)
{
	struct viu_dev_mgr *viu_mgr = get_viu_dev_mgr();
	mutex_lock(&viu_mgr->viu_mgr_lock);
	d_inf(D_INF_INFO,"viu_deinit.initcnt:%d\n",viu_mgr->init_cnt);
	viu_mgr->init_cnt--;
	if(viu_mgr->init_cnt == 0){
		viu_clk_enable(0);
	}
	mutex_unlock(&viu_mgr->viu_mgr_lock);
	return 0;
}

static int viu_lld_set_hld_cb(struct viu_dev_mgr *viu_mgr,viu_lld_hld_cb_t *cb)
{
	viu_mgr->hld_ctx.delivery_buf_cb = cb->delivery_buf_cb;
	viu_mgr->hld_ctx.priv_data = cb->priv_data;
	if(cb->reserved_buf != NULL){
		viu_mgr->buf_mgr.reserved_buf = cb->reserved_buf;
	}
	return 0;
}

static int viu_lld_set_port_info(struct viu_dev_mgr *viu_mgr,viu_lld_port_info *port_info)
{
	viu_cfg_info * master_cfg_info = &viu_mgr->viu_item[VIU_LLD_OPT_MASTER];
	viu_port_info *master_port = NULL;
	viu_cfg_info * slave_cfg_info = &viu_mgr->viu_item[VIU_LLD_OPT_SLAVE];
	viu_port_info *slave_port = NULL;
	if(port_info->port_id != VIU_LLD_PORT0 && port_info->port_id != VIU_LLD_PORT1){
		return -EINVAL;
	}
	master_port = &master_cfg_info->port_info[port_info->port_id];
	slave_port = &slave_cfg_info->port_info[port_info->port_id];

	master_port->port_cap.capen = VIU_LLD_TRUE;
	master_port->port_cap.edgemode = port_info->edge_mode;
	master_port->port_cap.reverseData = port_info->reverseData;
	master_port->port_cfg.modeautodet = VIU_LLD_FALSE;
	if(BT656 == port_info->bt_info)
		master_port->port_cfg.interleavemode = 0;
	else
		master_port->port_cfg.interleavemode = 1;
	if(PORT_OUTMODE_1MUX == port_info->port_outtype){
		d_inf(D_INF_INFO,"PORT_OUTMODE_1MUX,port:%d\n",port_info->port_id);
		master_port->port_cfg.muxmode = 1;
	}else if(PORT_OUTMODE_2MUX == port_info->port_outtype){
		d_inf(D_INF_INFO,"PORT_OUTMODE_2MUX,port:%d\n",port_info->port_id);
		master_port->port_cfg.muxmode = 2;
		master_port->port_cfg.ch2mode = 0;//2 ch pixel interleave auto
	}else if(PORT_OUTMODE_4MUX == port_info->port_outtype){
		d_inf(D_INF_INFO,"PORT_OUTMODE_4MUX,port:%d\n",port_info->port_id);
		master_port->port_cfg.muxmode = 3;
		master_port->port_cfg.ch4mode = 1;//chn id in sav eav
	}
	//viu lite sync port info with viu master
	memcpy(slave_port,master_port,sizeof(viu_port_info));
	return 0;
}

static int viu_lld_set_cmp_info(struct viu_dev_mgr *viu_mgr,viu_lld_cmp_info *cmp_info)
{
	viu_lld_opt_e opt = cmp_info->opt;
	viu_cfg_info * cfg_info = NULL;
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	cfg_info->cmp_en = cmp_info->cmp_en;
	cfg_info->viu_enc.cmpen=cmp_info->cmp_en;
	cfg_info->viu_enc.bytemode = cmp_info->cmp_type;
	return 0;
}

static int viu_lld_set_testmode(struct viu_dev_mgr *viu_mgr,viu_lld_testmode_info *testmode_info)
{
	uint16_t w = testmode_info->w;
	uint16_t h = testmode_info->h;
	int i=0;
	int j=0;
	viu_cfg_info * cfg_info = NULL;
	for(j=0;j<VIU_DEV_CNT;j++){
		cfg_info = &viu_mgr->viu_item[j];
		cfg_info->viu_testmode.testmode_en = testmode_info->testmode_en;
		if(cfg_info->viu_testmode.testmode_en){
			if( w == 1280 || w == 960){
				cfg_info->viu_testmode.picallwidth =  400 + w;
				cfg_info->viu_testmode.picallheigh = 30 + h;
			}else{
				cfg_info->viu_testmode.picallwidth =  2200;
				cfg_info->viu_testmode.picallheigh = 30 + h;
			}
			cfg_info->viu_testmode.picactwidth = w;
			cfg_info->viu_testmode.picactheigh = h;
			for(i=0;i<VIU_CHN_MAX;i++){
				cfg_info->ch_info[i].y_stride = w;
				cfg_info->ch_info[i].c_stride = w;
				cfg_info->ch_info[i].ch_out_w = w;
				cfg_info->ch_info[i].ch_out_h = h;
			}
			d_inf(D_INF_INFO,"testmode enable.%dx%d,stride:%d\n",w,h,w);
		}
	}
	return 0;
}
static int viu_lld_set_sensorinfo(struct viu_dev_mgr *viu_mgr,viu_lld_sensor_info *info)
{
	int i=0;
	int j=0;
	unsigned long map = info->chn_bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	viu_lld_sensor_info *sensor_info = NULL;
	viu_cfg_info * cfg_info = NULL;

	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
		    break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		sensor_info = &viu_mgr->sensor_info[chn_id];
		sensor_info->field_sensor_flag = info->field_sensor_flag;
		sensor_info->sensor_fmt = info->sensor_fmt;
		sensor_info->sensor_fps = info->sensor_fps;
		sensor_info->sensor_size = info->sensor_size;
		sensor_info->half_mode_en = info->half_mode_en;
		d_inf(D_INF_INFO,"ch%d:sensor_info->half_mode_en:%d\n",i,sensor_info->half_mode_en);
		for(j=0;j<VIU_DEV_CNT;j++){
			cfg_info = &viu_mgr->viu_item[j];
			cfg_info->ch_info[chn_id].ch_crop_x = 0;
			cfg_info->ch_info[chn_id].ch_crop_eveny = 0;
			cfg_info->ch_info[chn_id].ch_crop_oddy = 0;
			if(sensor_info->half_mode_en == 0){
				cfg_info->ch_info[chn_id].ch_crop_w = info->sensor_size.w;
				cfg_info->ch_info[chn_id].ch_crop_h = info->sensor_size.h;
			}else{
				cfg_info->ch_info[chn_id].ch_crop_w = info->sensor_size.w/2;
				cfg_info->ch_info[chn_id].ch_crop_h = info->sensor_size.h;
			}
			cfg_info->ch_info[chn_id].field_sensor_flag = info->field_sensor_flag;
		}
	}
	return 0;
}


static int viu_lld_set_chn_block(struct viu_dev_mgr *viu_mgr,viu_lld_chn_block_en *info)
{
	viu_lld_opt_e opt = info->opt;
	viu_cfg_info * cfg_info = NULL;
	int i=0;
	unsigned long map = info->cfg_bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	int j=0;
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
		    break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		for(j=0;j<MAX_BLOCK_NUM;j++){
			//d_inf(D_INF_INFO,"viu%d_ch%d_blk%d,en:%d,startxy(%dx%d)-size(%dx%d)\n",opt,i,j,info->block[j].b_en,info->block[j].b_startx,info->block[j].b_starty,info->block[j].b_w,info->block[j].b_h);
			cfg_info->ch_info[chn_id].ch_output_cfg.blockbypass[j] = !(info->block[j].b_en);
			cfg_info->ch_info[chn_id].ch_block_info_ori[j] = info->block[j];
		}
		if(viu_mgr->portstreamon[chn_id/PORT_MAX_MUX_NUM] == VIU_LLD_TRUE){
			viu_set_block_direct(chn_id,&cfg_info->ch_info[chn_id],opt);
			viu_set_block_bypass(chn_id,&cfg_info->ch_info[chn_id],opt);
		}
	}
	return 0;
}

static int viu_lld_set_ds(struct viu_dev_mgr *viu_mgr,viu_lld_chn_ds_en *info,int enable)
{
	viu_lld_opt_e opt = info->opt;
	viu_cfg_info * cfg_info = NULL;
	int i=0;
	unsigned long map = info->en_bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
		    break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		cfg_info->ch_info[chn_id].ch_output_cfg.downsamplebypass = !enable;
		cfg_info->ch_info[chn_id].ch_downsubsample = enable ? info->ch_downsubsample : 0;
		d_inf(D_INF_INFO,"opt:%d,ch%d:set downsample:%d\n",opt,chn_id,enable);
	}
	return 0;
}

static int viu_lld_set_src_frate(struct viu_dev_mgr *viu_mgr,viu_lld_chn_frmrate *info)
{
	viu_lld_opt_e opt = info->opt;
	viu_cfg_info * cfg_info = NULL;
	int i=0;
	unsigned long map = info->en_bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
		    break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		if(cfg_info->ch_info[chn_id].ch_en){
			d_inf(D_INF_INFO,"viuwrn:viu_lld_set_src_frate:opt%d,ch%d,set after chn streamon\n",opt,chn_id);
		}
		cfg_info->ch_info[chn_id].ch_frame_ctrl.src_frame_rate = info->framerate;
	}
	return 0;
}

static int viu_lld_set_dst_frate(struct viu_dev_mgr *viu_mgr,viu_lld_chn_frmrate *info)
{
	viu_lld_opt_e opt = info->opt;
	viu_cfg_info * cfg_info = NULL;
	int i=0;
	unsigned long map = info->en_bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
		    break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		cfg_info->ch_info[chn_id].ch_frame_ctrl.dst_frame_rate = info->framerate;
		cfg_info->ch_info[chn_id].timework_delay_time = viu_frame_ms(info->framerate);
		if(cfg_info->ch_info[chn_id].ch_en){
			viu_set_dropframe(&cfg_info->ch_info[chn_id],opt,chn_id);
			cfg_info->ch_info[chn_id].mask_dy_update_flag |= VIU_DY_UPDATE_RATE;
		}
	}
	return 0;
}

static int viu_lld_set_hsd(struct viu_dev_mgr *viu_mgr,viu_lld_chn_en_cfg *info,int enable)
{
	viu_lld_opt_e opt = info->opt;
	viu_cfg_info * cfg_info = NULL;
	int i=0;
	unsigned long map = info->en_bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
		    break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		cfg_info->ch_info[chn_id].ch_output_cfg.hsden = enable;
		if(enable)
			cfg_info->ch_info[chn_id].ch_scl_num = info->append_value == 4 ? 4 : 2;
	}
	return 0;
}

static int viu_lld_set_vds(struct viu_dev_mgr *viu_mgr,viu_lld_chn_en_cfg *info,int enable)
{
	viu_lld_opt_e opt = info->opt;
	viu_cfg_info * cfg_info = NULL;
	int i=0;
	unsigned long map = info->en_bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
		    break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		cfg_info->ch_info[chn_id].ch_output_cfg.vdsen = enable;
	}
	return 0;
}

static int viu_lld_set_crop(struct viu_dev_mgr *viu_mgr,viu_lld_chn_crop_en *info)
{
	viu_lld_opt_e opt = info->opt;
	viu_cfg_info * cfg_info = NULL;
	int i=0;
	unsigned long map = info->en_bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
		    break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		cfg_info->ch_info[chn_id].ch_crop_x = info->crop_roi.start_x;
		cfg_info->ch_info[chn_id].ch_crop_eveny = info->crop_roi.start_y;
		cfg_info->ch_info[chn_id].ch_crop_oddy = info->crop_roi.start_y;
		cfg_info->ch_info[chn_id].ch_crop_w = info->crop_roi.w;
		cfg_info->ch_info[chn_id].ch_crop_h = info->crop_roi.h;
		d_inf(D_INF_INFO,"%d-%dx%d\n",i,cfg_info->ch_info[chn_id].ch_crop_w,cfg_info->ch_info[chn_id].ch_crop_h);
	}
	return 0;
}
static int viu_lld_set_chn_outfmt(struct viu_dev_mgr *viu_mgr,viu_lld_chn_outfmt *info)
{
	viu_lld_opt_e opt = info->opt;
	viu_cfg_info * cfg_info = NULL;
	int i=0;
	unsigned long map = info->en_bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
		    break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		cfg_info->ch_info[chn_id].ch_output_cfg.ycsampmode = info->outfmt;
	}
	return 0;
}

static int viu_lld_set_mirror(struct viu_dev_mgr *viu_mgr,viu_lld_chn_en_cfg *info,int enable)
{
	viu_lld_opt_e opt = info->opt;
	viu_cfg_info * cfg_info = NULL;
	int i=0;
	unsigned long map = info->en_bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
		    break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		if(cfg_info->ch_info[chn_id].ch_en){
			continue;
			//cfg_info->ch_info[chn_id].mask_dy_update_flag |= VIU_DY_UPDATE_MIRR;
		}
		cfg_info->ch_info[chn_id].mirr_en = enable;
	}
	return 0;
}

static int viu_lld_set_flip(struct viu_dev_mgr *viu_mgr,viu_lld_chn_en_cfg *info,int enable)
{
	viu_lld_opt_e opt = info->opt;
	viu_cfg_info * cfg_info = NULL;
	int i=0;
	unsigned long map = info->en_bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
		    break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		cfg_info->ch_info[chn_id].flip_en = enable;
	}
	return 0;
}

static int viu_lld_get_chn_en(struct viu_dev_mgr *viu_mgr,viu_lld_chn_en_cfg *info)
{
	if(info->opt!=VIU_LLD_OPT_MASTER && info->opt!=VIU_LLD_OPT_SLAVE)
		return -EINVAL;
	info->en_bitmap = viu_mgr->viu_item[info->opt].ch_enable;
	return 0;
}

static int viu_lld_get_ysum(struct viu_dev_mgr *viu_mgr,viu_lld_chn_get_info *info)
{
	viu_lld_opt_e opt = info->opt;
	int i=0;
	unsigned long map = info->bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	memset(info->value,0,sizeof(info->value));
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
		    break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		info->value[chn_id] = viu_read_ch_ysum(chn_id,opt);
	}
#if 0
	for (i = 0; i < VIU_CHN_MAX; i++) {
		d_inf(D_INF_INFO,"%s:viu:%d,%d:value:%d\n",__func__,opt,i,info->value[i]);
	}
#endif
	return 0;
}

static int viu_lld_get_chn_blockinfo(struct viu_dev_mgr *viu_mgr,viu_lld_chn_block_info *info)
{
	viu_lld_opt_e opt = info->opt;
	int i=0;
	viu_cfg_info * cfg_info = NULL;
	unsigned long map = info->bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	int j=0;
	memset(info->block,0,sizeof(info->block));
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
			break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		for(j=0;j<MAX_BLOCK_NUM;j++){
			info->block[chn_id][j] = cfg_info->ch_info[chn_id].ch_block_info_ori[j];
			info->block[chn_id][j].b_en = !cfg_info->ch_info[chn_id].ch_output_cfg.blockbypass[j];
		}
	}
#if 0
	for (i = 0; i < VIU_CHN_MAX; i++) {
		for(j=0;j<MAX_BLOCK_NUM;j++)
		d_inf(D_INF_INFO,"viu%d_ch%d_blk%d,en:%d,startxy(%dx%d)-size(%dx%d)\n",opt,i,j,info->block[i][j].b_en,info->block[i][j].b_startx,info->block[i][j].b_starty,info->block[i][j].b_w,info->block[i][j].b_h);
	}
#endif
	return 0;
}

static int viu_lld_get_chn_src_frate(struct viu_dev_mgr *viu_mgr,viu_lld_chn_get_info *info)
{
	viu_lld_opt_e opt = info->opt;
	int i=0;
	viu_cfg_info * cfg_info = NULL;
	unsigned long map = info->bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	memset(info->value,0,sizeof(info->value));
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
			break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		info->value[chn_id] = cfg_info->ch_info[chn_id].ch_frame_ctrl.src_frame_rate;
	}
#if 0
	for (i = 0; i < VIU_CHN_MAX; i++) {
		d_inf(D_INF_INFO,"%s:viu:%d,%d:value:%d\n",__func__,opt,i,info->value[i]);
	}
#endif
	return 0;
}
static int viu_lld_get_chn_dst_frate(struct viu_dev_mgr *viu_mgr,viu_lld_chn_get_info *info)
{
	viu_lld_opt_e opt = info->opt;
	int i=0;
	viu_cfg_info * cfg_info = NULL;
	unsigned long map = info->bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	memset(info->value,0,sizeof(info->value));
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
			break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		info->value[chn_id] = cfg_info->ch_info[chn_id].ch_frame_ctrl.dst_frame_rate;
	}
#if 0
	for (i = 0; i < VIU_CHN_MAX; i++) {
		d_inf(D_INF_INFO,"%s:viu:%d,%d:value:%d\n",__func__,opt,i,info->value[i]);
	}
#endif
	return 0;
}

static int viu_lld_get_chn_ds_info(struct viu_dev_mgr *viu_mgr,viu_lld_chn_get_info *info)
{
	viu_lld_opt_e opt = info->opt;
	int i=0;
	viu_cfg_info * cfg_info = NULL;
	unsigned long map = info->bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	memset(info->value,0,sizeof(info->value));
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
			break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		//0:off,1:2x,2:4x
		if(!cfg_info->ch_info[chn_id].ch_output_cfg.downsamplebypass)
			info->value[chn_id] = cfg_info->ch_info[chn_id].ch_downsubsample ? 2 : 1;
	}
#if 0
	for (i = 0; i < VIU_CHN_MAX; i++) {
		d_inf(D_INF_INFO,"%s:viu:%d,%d:value:%d\n",__func__,opt,i,info->value[i]);
	}
#endif
	return 0;
}

static int viu_lld_get_chn_hsd_info(struct viu_dev_mgr *viu_mgr,viu_lld_chn_get_info *info)
{
	viu_lld_opt_e opt = info->opt;
	int i=0;
	viu_cfg_info * cfg_info = NULL;
	unsigned long map = info->bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	memset(info->value,0,sizeof(info->value));
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
			break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		//0:off,1:2x,2:4x
		info->value[chn_id] = cfg_info->ch_info[chn_id].ch_output_cfg.hsden;
		if(info->value[chn_id] && cfg_info->ch_info[chn_id].ch_scl_num == 4)
			info->value[chn_id] = 2;
	}
#if 0
	for (i = 0; i < VIU_CHN_MAX; i++) {
		d_inf(D_INF_INFO,"%s:viu:%d,%d:value:%d\n",__func__,opt,i,info->value[i]);
	}
#endif
	return 0;
}

static int viu_lld_get_chn_vds_info(struct viu_dev_mgr *viu_mgr,viu_lld_chn_get_info *info)
{
	viu_lld_opt_e opt = info->opt;
	int i=0;
	viu_cfg_info * cfg_info = NULL;
	unsigned long map = info->bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	memset(info->value,0,sizeof(info->value));
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
			break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		info->value[chn_id] = cfg_info->ch_info[chn_id].ch_output_cfg.vdsen;
	}
#if 0
	for (i = 0; i < VIU_CHN_MAX; i++) {
		d_inf(D_INF_INFO,"%s:viu:%d,%d:value:%d\n",__func__,opt,i,info->value[i]);
	}
#endif
	return 0;
}

static int viu_lld_get_chn_mir_info(struct viu_dev_mgr *viu_mgr,viu_lld_chn_get_info *info)
{
	viu_lld_opt_e opt = info->opt;
	int i=0;
	viu_cfg_info * cfg_info = NULL;
	unsigned long map = info->bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	memset(info->value,0,sizeof(info->value));
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
			break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		info->value[chn_id] = cfg_info->ch_info[chn_id].mirr_en;
	}
#if 0
	for (i = 0; i < VIU_CHN_MAX; i++) {
		d_inf(D_INF_INFO,"%s:viu:%d,%d:value:%d\n",__func__,opt,i,info->value[i]);
	}
#endif
	return 0;
}

static int viu_lld_get_chn_flip_info(struct viu_dev_mgr *viu_mgr,viu_lld_chn_get_info *info)
{
	viu_lld_opt_e opt = info->opt;
	int i=0;
	viu_cfg_info * cfg_info = NULL;
	unsigned long map = info->bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	memset(info->value,0,sizeof(info->value));
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
			break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		info->value[chn_id] = cfg_info->ch_info[chn_id].flip_en;
	}
#if 0
	for (i = 0; i < VIU_CHN_MAX; i++) {
		d_inf(D_INF_INFO,"%s:viu:%d,%d:value:%d\n",__func__,opt,i,info->value[i]);
	}
#endif
	return 0;
}

static int viu_lld_get_chn_outfmt_info(struct viu_dev_mgr *viu_mgr,viu_lld_chn_get_info *info)
{
	viu_lld_opt_e opt = info->opt;
	int i=0;
	viu_cfg_info * cfg_info = NULL;
	unsigned long map = info->bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	memset(info->value,0,sizeof(info->value));
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
			break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		info->value[chn_id] = cfg_info->ch_info[chn_id].ch_output_cfg.ycsampmode;
	}
#if 0
	for (i = 0; i < VIU_CHN_MAX; i++) {
		d_inf(D_INF_INFO,"%s:viu:%d,%d:value:%d\n",__func__,opt,i,info->value[i]);
	}
#endif
	return 0;
}

static int viu_lld_get_chn_dig_info(struct viu_dev_mgr *viu_mgr,viu_lld_chn_get_info *info)
{
	viu_lld_opt_e opt = info->opt;
	int i=0;
	viu_cfg_info * cfg_info = NULL;
	unsigned long map = info->bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	memset(info->value,0,sizeof(info->value));
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
			break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		info->value[chn_id] = cfg_info->ch_info[chn_id].chn_dig_sta;
	}
#if 0
	for (i = 0; i < VIU_CHN_MAX; i++) {
		d_inf(D_INF_INFO,"%s:viu:%d,%d:value:%d\n",__func__,opt,i,info->value[i]);
	}
#endif
	return 0;
}

static int viu_lld_get_chn_dig_stat(struct viu_dev_mgr *viu_mgr,viu_lld_chn_dig_stat *info)
{
	viu_lld_opt_e opt = info->opt;
	viu_ch_info *ch_info = NULL;
	int i=0;

	memset(info->stat,0,sizeof(info->stat));
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
		return -EINVAL;

	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(!(info->bitmap & BIT(i)))
			continue;
		ch_info = &viu_mgr->viu_item[opt].ch_info[i];
		info->stat[i].lineovf_cnt = ch_info->ch_lineovf_cnt;
		info->stat[i].fieldovf_cnt = ch_info->ch_fieldovf_cnt;
		info->stat[i].lostint_cnt = ch_info->ch_lostint_cnt;
		info->stat[i].lostsync_cnt = ch_info->ch_lostsync_cnt;
		info->stat[i].overflow_cnt = viu_mgr->overflow_cnt;
	}
	return 0;
}

static int viu_lld_set_port_delay(struct viu_dev_mgr *viu_mgr,viu_lld_port_delay *info)
{
	if((unsigned int)info->port_id >= MAX_PORT_NUM)
		return -EINVAL;
	viu_mgr->viu_item[VIU_LLD_OPT_MASTER].port_info[info->port_id].port_dll.data_clk_delay = info->delay;
	viu_mgr->viu_item[VIU_LLD_OPT_SLAVE].port_info[info->port_id].port_dll.data_clk_delay = info->delay;
	return 0;
}

static int viu_lld_get_port_delay(struct viu_dev_mgr *viu_mgr,viu_lld_port_delay *info)
{
	if((unsigned int)info->port_id >= MAX_PORT_NUM)
		return -EINVAL;
	info->delay = viu_mgr->viu_item[VIU_LLD_OPT_MASTER].port_info[info->port_id].port_dll.data_clk_delay;
	return 0;
}

static int viu_lld_get_chn_crop_info(struct viu_dev_mgr *viu_mgr,viu_lld_chn_crop_info *info)
{
	viu_lld_opt_e opt = info->opt;
	int i=0;
	viu_cfg_info * cfg_info = NULL;
	unsigned long map = info->bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	memset(info->crop_roi,0,sizeof(info->crop_roi));
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
			break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		info->crop_roi[chn_id].start_x = cfg_info->ch_info[chn_id].ch_crop_x;
		info->crop_roi[chn_id].start_y = cfg_info->ch_info[chn_id].ch_crop_eveny;
		info->crop_roi[chn_id].w = cfg_info->ch_info[chn_id].ch_crop_w;
		info->crop_roi[chn_id].h = cfg_info->ch_info[chn_id].ch_crop_h;
	}
	return 0;
}

static int viu_lld_get_port_info(struct viu_dev_mgr *viu_mgr,viu_lld_port_info *port_info)
{
	viu_cfg_info * master_cfg_info = &viu_mgr->viu_item[VIU_LLD_OPT_MASTER];
	viu_port_info *master_port = NULL;
	if(port_info->port_id != VIU_LLD_PORT0 && port_info->port_id != VIU_LLD_PORT1){
		return -EINVAL;
	}
	master_port = &master_cfg_info->port_info[port_info->port_id];

	port_info->edge_mode = master_port->port_cap.edgemode;
	port_info->reverseData = master_port->port_cap.reverseData;
	if(master_port->port_cfg.interleavemode == 0)
		port_info->bt_info = BT656;
	else
		port_info->bt_info = BT1120_INTERLEAVE;

	if(master_port->port_cfg.muxmode == 1){
		port_info->port_outtype = PORT_OUTMODE_1MUX;
	}else if(master_port->port_cfg.muxmode == 2){
		port_info->port_outtype = PORT_OUTMODE_2MUX;
	}else if(master_port->port_cfg.muxmode == 3){
		port_info->port_outtype = PORT_OUTMODE_4MUX;
	}

	return 0;
}

static int viu_lld_get_cmp_info(struct viu_dev_mgr *viu_mgr,viu_lld_cmp_info *cmp_info)
{
	viu_lld_opt_e opt = cmp_info->opt;
	viu_cfg_info * cfg_info = NULL;
	if(opt!=VIU_LLD_OPT_MASTER && opt!=VIU_LLD_OPT_SLAVE)
	{
		return -EINVAL;
	}
	cfg_info = &viu_mgr->viu_item[opt];
	cmp_info->cmp_en = cfg_info->cmp_en;
	cmp_info->cmp_type = cfg_info->viu_enc.bytemode;
	return 0;
}

static int viu_lld_get_sensorinfo(struct viu_dev_mgr *viu_mgr,viu_lld_sensor_get_info *info)
{
	int i=0;
	unsigned long map = info->bitmap;
	uint8_t chn_id = 0;
	uint8_t bit = 0;
	memset(info->sensor,0,sizeof(info->sensor));
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
		    break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		info->sensor[chn_id] = viu_mgr->sensor_info[chn_id];
	}
	return 0;
}

int viu_cmd(viu_lld_cmd_e cmd, void *arg)
{
	struct viu_dev_mgr *viu_mgr = get_viu_dev_mgr();
	viu_lld_stream_info *tmparg = NULL;
	int port_id=0;
	int ret = 0;

	if(viu_mgr == NULL)
		return -ENODEV;
	if(cmd!=VIU_CMD_ENQUEUE_BUF){
		mutex_lock(&viu_mgr->viu_mgr_lock);
	}
	switch ( cmd ) {
		case VIU_CMD_SET_CFGDATA_HLD_CB://viu_lld_hld_cb_t ;set High level buf finish cb
			ret = viu_lld_set_hld_cb(viu_mgr,(viu_lld_hld_cb_t *)arg);
			break;
		case VIU_CMD_SET_CFGDATA_PORT_INFO://viu_lld_port_info
			ret = viu_lld_set_port_info(viu_mgr,(viu_lld_port_info *)arg);
			break;
		case VIU_CMD_SET_CFGDATA_PORT_OPEN://int,means:portid
			port_id = * (int *)arg;
			d_inf(D_INF_INFO,"VIU_CMD_SET_CFGDATA_PORT_OPEN:%d\n",port_id);
			if((unsigned int)port_id >= MAX_PORT_NUM){
				ret = -EINVAL;
				break;
			}
			viu_mgr->port_on_ctl[port_id]=1;
			break;
		case VIU_CMD_SET_CFGDATA_PORT_CLOSE://int,means:portid
			port_id = * (int *)arg;
			d_inf(D_INF_INFO,"VIU_CMD_SET_CFGDATA_PORT_CLOSE:%d\n",port_id);
			if((unsigned int)port_id >= MAX_PORT_NUM){
				ret = -EINVAL;
				break;
			}
			viu_mgr->port_on_ctl[port_id]=0;
			viu_dev_close_port(port_id);
			break;
		case VIU_CMD_SET_CFGDATA_CMP_INFO://viu_lld_cmp_info
			ret = viu_lld_set_cmp_info(viu_mgr,(viu_lld_cmp_info *)arg);
			break;
		case VIU_CMD_SET_CFGDATA_TESTMODE_EN://viu_lld_testmode_info
			ret = viu_lld_set_testmode(viu_mgr,(viu_lld_testmode_info *)arg );
			break;
		case VIU_CMD_SET_CFGDATA_VIU_CTL_AD://unsigned char,1:means viu driver set ad video ctrl
			viu_mgr->ad_type = * (unsigned char *)arg;
			if(viu_mgr->ad_type>0){
				viu_mgr->viu_ctl_ad_flag = VIU_LLD_TRUE;
			}
			break;
		case VIU_CMD_SET_CFGDATA_SENSOR_INFO://viu_lld_sensor_info
			ret = viu_lld_set_sensorinfo(viu_mgr,(viu_lld_sensor_info *)arg);
			break;
		case VIU_CMD_SET_CHN_BLOCK_EN://viu_lld_chn_block_en
			ret = viu_lld_set_chn_block(viu_mgr,(viu_lld_chn_block_en *)arg);
			break;
		case VIU_CMD_SET_CHN_SCR_FRMRATE://viu_lld_chn_frmrate
			ret = viu_lld_set_src_frate(viu_mgr,(viu_lld_chn_frmrate *)arg);
			break;
		case VIU_CMD_SET_CHN_DST_FRMRATE://viu_lld_chn_frmrate
			ret = viu_lld_set_dst_frate(viu_mgr,(viu_lld_chn_frmrate *)arg);
			break;
		case VIU_CMD_SET_CHN_DS_EN://viu_lld_chn_ds_en
			ret = viu_lld_set_ds(viu_mgr,(viu_lld_chn_ds_en *)arg,1);
			break;
		case VIU_CMD_SET_CHN_DS_DISABLE://viu_lld_chn_ds_en
			ret = viu_lld_set_ds(viu_mgr,(viu_lld_chn_ds_en *)arg,0);
			break;
		case VIU_CMD_SET_CHN_HSD_EN://viu_lld_chn_en_cfg
			ret = viu_lld_set_hsd(viu_mgr,(viu_lld_chn_en_cfg *)arg,1);
			break;
		case VIU_CMD_SET_CHN_HSD_DISABLE://viu_lld_chn_en_cfg
			ret = viu_lld_set_hsd(viu_mgr,(viu_lld_chn_en_cfg *)arg,0);
			break;
		case VIU_CMD_SET_CHN_VDS_EN://viu_lld_chn_en_cfg
			ret = viu_lld_set_vds(viu_mgr,(viu_lld_chn_en_cfg *)arg,1);
			break;
		case VIU_CMD_SET_CHN_VDS_DISABLE://viu_lld_chn_en_cfg
			ret = viu_lld_set_vds(viu_mgr,(viu_lld_chn_en_cfg *)arg,0);
			break;
		case VIU_CMD_SET_PORT_DELAY://viu_lld_port_delay
			ret = viu_lld_set_port_delay(viu_mgr,(viu_lld_port_delay *)arg);
			break;
		case VIU_CMD_GET_PORT_DELAY://viu_lld_port_delay
			ret = viu_lld_get_port_delay(viu_mgr,(viu_lld_port_delay *)arg);
			break;
		case VIU_CMD_GET_CHN_DIG_STAT://viu_lld_chn_dig_stat
			ret = viu_lld_get_chn_dig_stat(viu_mgr,(viu_lld_chn_dig_stat *)arg);
			break;
		case VIU_CMD_SET_CHN_CROP_EN://viu_lld_chn_crop_en
			ret = viu_lld_set_crop(viu_mgr,(viu_lld_chn_crop_en *)arg);
			break;
		case VIU_CMD_SET_CHN_MIRROR_EN://viu_lld_chn_en_cfg
			ret = viu_lld_set_mirror(viu_mgr,(viu_lld_chn_en_cfg *)arg,1);
			break;
		case VIU_CMD_SET_CHN_FLIP_EN://viu_lld_chn_en_cfg
			ret = viu_lld_set_flip(viu_mgr,(viu_lld_chn_en_cfg *)arg,1);
			break;
		case VIU_CMD_SET_CHN_MIRROR_DISABLE://viu_lld_chn_en_cfg
			ret = viu_lld_set_mirror(viu_mgr,(viu_lld_chn_en_cfg *)arg,0);
			break;
		case VIU_CMD_SET_CHN_FLIP_DISABLE://viu_lld_chn_en_cfg
			ret = viu_lld_set_flip(viu_mgr,(viu_lld_chn_en_cfg *)arg,0);
			break;
		case VIU_CMD_SET_CHN_OUT_FMT://viu_lld_chn_outfmt
			ret = viu_lld_set_chn_outfmt(viu_mgr,(viu_lld_chn_outfmt *)arg);
			break;
		case VIU_CMD_SET_STREAM_ON://stream on device according to cfg
			ret = viu_dev_stream_on((viu_lld_stream_info *)arg);
			break;
		case VIU_CMD_SET_STREAM_OFF://stream off device
			ret = viu_dev_stream_off((viu_lld_stream_info *)arg);
			break;
		case VIU_CMD_ENQUEUE_BUF://viu_lld_buf_info,enqueue buf to lld;
			//use Individual chn buf queue lock
			ret = viu_buf_enqueue((viu_lld_buf_info *)arg,&viu_mgr->buf_mgr);
			break;
		case VIU_CMD_GET_CHN_EN://get lld chn status
			ret = viu_lld_get_chn_en(viu_mgr,(viu_lld_chn_en_cfg *)arg);
			break;
		case VIU_CMD_GET_CHN_YSUM://get ch y sum value
			ret = viu_lld_get_ysum(viu_mgr,(viu_lld_chn_get_info *)arg);
			break;
		case VIU_CMD_GET_CHN_BLOCK_INFO://get ch block info
			ret = viu_lld_get_chn_blockinfo(viu_mgr,(viu_lld_chn_block_info *)arg);
			break;
		case VIU_CMD_GET_CHN_SCR_FRMRATE:
			ret = viu_lld_get_chn_src_frate(viu_mgr,(viu_lld_chn_get_info *)arg);
			break;
		case VIU_CMD_GET_CHN_DST_FRMRATE:
			ret = viu_lld_get_chn_dst_frate(viu_mgr,(viu_lld_chn_get_info *)arg);
			break;
		case VIU_CMD_GET_CHN_DS_INFO:
			ret = viu_lld_get_chn_ds_info(viu_mgr,(viu_lld_chn_get_info *)arg);
			break;
		case VIU_CMD_GET_CHN_HSD_INFO:
			ret = viu_lld_get_chn_hsd_info(viu_mgr,(viu_lld_chn_get_info *)arg);
			break;
		case VIU_CMD_GET_CHN_VDS_INFO:
			ret = viu_lld_get_chn_vds_info(viu_mgr,(viu_lld_chn_get_info *)arg);
			break;
		case VIU_CMD_GET_CHN_CROP_INFO://viu_lld_chn_crop_info
			ret = viu_lld_get_chn_crop_info(viu_mgr,(viu_lld_chn_crop_info *)arg);
			break;
		case VIU_CMD_GET_CHN_MIRROR_INFO:
			ret = viu_lld_get_chn_mir_info(viu_mgr,(viu_lld_chn_get_info *)arg);
			break;
		case VIU_CMD_GET_CHN_FLIP_INFO:
			ret = viu_lld_get_chn_flip_info(viu_mgr,(viu_lld_chn_get_info *)arg);
			break;
		case VIU_CMD_GET_CHN_OUT_FMT_INFO:
			ret = viu_lld_get_chn_outfmt_info(viu_mgr,(viu_lld_chn_get_info *)arg);
			break;
		case VIU_CMD_GET_CFGDATA_PORT_INFO:
			ret = viu_lld_get_port_info(viu_mgr,(viu_lld_port_info *)arg);
			break;
		case VIU_CMD_GET_CFGDATA_CMP_INFO:
			ret = viu_lld_get_cmp_info(viu_mgr,(viu_lld_cmp_info *)arg);
			break;
		case VIU_CMD_GET_CFGDATA_SENSOR_INFO:
			ret = viu_lld_get_sensorinfo(viu_mgr,(viu_lld_sensor_get_info *)arg);
			break;
		case VIU_CMD_GET_CHN_DIAGNOSE:
			ret = viu_lld_get_chn_dig_info(viu_mgr,(viu_lld_chn_get_info *)arg);
			break;
		case VIU_CMD_SOFT_RESET://for soft reset viu
			viu_lld_soft_reset();
			break;
		case VIU_CMD_HARD_RESET://for hard reset viu
			viu_lld_soft_reset();
			break;
		case VIU_CMD_DUMP_LLD_CTX:
			viu_lld_dump_mgr(NULL);
			break;
		case VIU_CMD_DUMP_LLD_REG:
			viu_lld_dump_reg();
			break;
		case VIU_CMD_SET_CHN_DIS_IRQ:
			tmparg = (viu_lld_stream_info *)arg;
			tmparg->dis_irq_mode_en = 1;
			ret = viu_dev_chn_dis_irq((viu_lld_stream_info *)arg);
			break;
		case VIU_CMD_SET_CHN_EN_IRQ:
			tmparg = (viu_lld_stream_info *)arg;
			tmparg->dis_irq_mode_en = 1;
			ret = viu_dev_chn_en_irq((viu_lld_stream_info *)arg);
			break;
		default:
			d_inf(D_INF_INFO,"viu error cmd:%d\n",cmd);
			ret = -ENOIOCTLCMD;
			break;
	}
	if(cmd!=VIU_CMD_ENQUEUE_BUF){
		mutex_unlock(&viu_mgr->viu_mgr_lock);
	}
	return ret;
}

///////////LLD local test start/////////////////////////////////////
#if 1
void viu_sample(uint32_t test_flag    ){
	viu_lld_chn_frmrate info;
	info.opt = VIU_LLD_OPT_MASTER;
	info.en_bitmap = BIT(0);//+BIT(1)+BIT(2)+BIT(3);
	info.framerate = 10;
	if(test_flag == VIU_TEST_CASE_FIELD){
		info.framerate = 1;
		viu_cmd(VIU_CMD_SET_CHN_DST_FRMRATE,&info);
	}
	if(test_flag == VIU_TEST_CASE_FRAME){
		info.framerate = 30;
		viu_cmd(VIU_CMD_SET_CHN_DST_FRMRATE,&info);
	}
	return;
}
#endif
#if 0
void viu_sample(uint32_t test_flag    ){
	viu_lld_chn_en_cfg info;
	info.opt = VIU_LLD_OPT_MASTER;
	info.en_bitmap = BIT(0)+BIT(1)+BIT(2)+BIT(3);
	if(test_flag == VIU_TEST_CASE_FIELD){
		info.opt = VIU_LLD_OPT_MASTER;
		viu_cmd(VIU_CMD_SET_CHN_MIRROR_EN,&info);
		info.opt = VIU_LLD_OPT_SLAVE;
		viu_cmd(VIU_CMD_SET_CHN_MIRROR_EN,&info);
	}
	if(test_flag == VIU_TEST_CASE_FRAME){
		info.opt = VIU_LLD_OPT_MASTER;
		viu_cmd(VIU_CMD_SET_CHN_MIRROR_DISABLE,&info);
		info.opt = VIU_LLD_OPT_SLAVE;
		viu_cmd(VIU_CMD_SET_CHN_MIRROR_DISABLE,&info);
	}
	return;
}
#endif

#if 0
void viu_sample(uint32_t test_flag    ){
	viu_lld_stream_info stream_info;
	stream_info.master_chnopt_bitmap = BIT(0)+BIT(1)+BIT(2)+BIT(3);
	stream_info.slave_chnopt_bitmap = BIT(0)+BIT(1)+BIT(2)+BIT(3);
	stream_info.dis_irq_mode_en=1;
	if(test_flag == VIU_TEST_CASE_FIELD)
		viu_cmd(VIU_CMD_SET_STREAM_ON,&stream_info);
	else
		viu_cmd(VIU_CMD_SET_STREAM_OFF,&stream_info);
	return;
}
#endif

#if 0
void viu_sample(uint32_t test_flag    ){
	viu_lld_chn_en_cfg info;
	info.opt = VIU_LLD_OPT_MASTER;
	info.en_bitmap = BIT(0)+BIT(1)+BIT(2)+BIT(3);
	if(test_flag == VIU_TEST_CASE_FIELD){
		info.opt = VIU_LLD_OPT_MASTER;
		viu_cmd(VIU_CMD_SET_CHN_FLIP_EN,&info);
		info.opt = VIU_LLD_OPT_SLAVE;
		viu_cmd(VIU_CMD_SET_CHN_FLIP_EN,&info);
	}
	if(test_flag == VIU_TEST_CASE_FRAME){
		info.opt = VIU_LLD_OPT_MASTER;
		viu_cmd(VIU_CMD_SET_CHN_FLIP_DISABLE,&info);
		info.opt = VIU_LLD_OPT_SLAVE;
		viu_cmd(VIU_CMD_SET_CHN_FLIP_DISABLE,&info);
	}
	return;
}
#endif

#if 0
extern int tp28xx_tmp_test_3(int caseid);
void viu_sample(uint32_t test_flag    ){
	if(test_flag == VIU_TEST_CASE_FIELD){
		tp28xx_tmp_test_3(0);
	}
	if(test_flag == VIU_TEST_CASE_FRAME){
		tp28xx_tmp_test_3(1);
	}
	return;
}
#endif


EXPORT_SYMBOL(viu_init);
EXPORT_SYMBOL(viu_deinit);
EXPORT_SYMBOL(viu_cmd);
