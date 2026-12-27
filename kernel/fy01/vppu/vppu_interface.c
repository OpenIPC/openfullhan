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

#include "vppu_common.h"
#include "vppu_drv.h"
#include "vdma_drv.h"

vppu_context_t *g_vppu_context = NULL;

static index_info_t ready_index[JOB_NUM];
static index_info_t mod_index[JOB_NUM];
static index_info_t high_index[JOB_NUM];

uint32_t readreg(uint32_t addr)
{
	return readl((const volatile void *)addr);
}

void writereg(uint32_t addr, uint32_t val)
{
	writel(val, ((volatile void *)addr));
}

static void vppu_get_timestamp(struct timeval *tv)
{
	struct timespec ts;

	ktime_get_ts(&ts);
	tv->tv_sec = ts.tv_sec;
	tv->tv_usec = ts.tv_nsec / 1000;
}

/**************** vppu ioctl interface func ****************/
static int vppu_cmdparam_alloc(vppu_cmd_e cmd, void *param, uint32_t length)
{
	int rtn = VPPU_SUCCESS;
	uint32_t bufsize = 0;
	vppu_cmdparam_t *cmdparam = NULL;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_cmdparam_alloc fail: handle %p, param %p !\n", handle, param);
		rtn = ERR_NULL_PTR;
		goto exit;
	}

	bufsize = sizeof(vppu_cmdparam_t) + length;
	cmdparam = (vppu_cmdparam_t *)kmalloc(bufsize, GFP_KERNEL);
	if (NULL == cmdparam) {
		d_printk(DBG_INF_ERR, "fail to malloc param buffer !\n");
		rtn = ERR_NO_MEM;
		goto exit;
	}
	memset((void *)cmdparam, 0x00, bufsize);
	cmdparam->cmd = cmd;
	cmdparam->param = (void *)((vppu_cmdparam_t *)cmdparam + 1);
	INIT_LIST_HEAD(&(cmdparam->hook));
	d_printk(DBG_INF_DEBUG2, "cmdparam_alloc: cmdparam 0x%x\n", (uint32_t)cmdparam->param);
	memcpy((void *)(cmdparam->param), (void *)param, length);

	spin_lock(&handle->cmdlist_lock);
	list_add_tail(&(cmdparam->hook), &handle->cmd_list);
	spin_unlock(&handle->cmdlist_lock);

exit:
	return rtn;
}

static int8_t vppu_cmd_getindex(uint32_t job_id)
{
	int8_t index = -1;
	int8_t i = 0;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_cmd_getindex fail: handle %p !\n", handle);
		return -1;
	}

	for (i = 0; i < JOB_NUM; i++) {
		if (handle->job_info[i].valid == 1) {
			if (job_id == handle->job_info[i].job_id) {
				index = i;
				break;
			}
		}
	}
	if (index < 0) {
		for (i = 0; i < JOB_NUM; i++) {
			if (handle->job_info[i].valid == 0) {
				index = i;
				break;
			}
		}
	}
	if (index >= 0) {
		if (handle->job_info[index].start_flag == 1) {
			d_printk(DBG_INF_ERR, "INVALID_JOBID ! job_id 0x%x, job_id[%d] 0x%x, job started !\n",
				job_id, index, handle->job_info[index].job_id);
			return -1;
		}
	} else {
		d_printk(DBG_INF_ERR, "vppu_cmd_getindex: getindex fail !, job maxnum %d\n", JOB_NUM);
		return -1;
	}

	return index;
}

static int vppu_cmd_to_list(vppu_cmd_e cmd, void *param)
{
	int rtn = VPPU_SUCCESS;
	uint32_t length = 0;
	uint8_t project = 0;
	int8_t index = -1;
	vppu_cmdset_t *vppu_cmdset = NULL;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_to_list fail: handle %p, vppu_cmdset %p !\n", handle, param);
		rtn = ERR_NULL_PTR;
		goto exit;
	}

	vppu_cmdset = (vppu_cmdset_t *)param;
	index = vppu_cmd_getindex(vppu_cmdset->job_id);
	if ((index < 0) || (index >= JOB_NUM)) {
		d_printk(DBG_INF_ERR, "vppu_cmd_to_list: getindex fail, index %d !\n", index);
		rtn = ERR_INVALID_PARA;
		goto exit;
	}

	handle->job_info[index].project = vppu_cmdset->project;
	handle->job_info[index].job_id = vppu_cmdset->job_id;
	handle->job_info[index].valid = 1;
	d_printk(DBG_INF_DEBUG2, "vppu_cmd_to_list: job_id 0x%x, index %d\n", vppu_cmdset->job_id, index);

	project = vppu_cmdset->project;
	if (project >= PROJECT_NUM) {
		rtn = ERR_INVALID_PARA;
		goto exit;
	}
	if (handle->reset_project[project] == 1) {
		d_printk(DBG_INF_ERR, "vppu_cmd_to_list: Reseting project, Set cmdparam not allowed !\n");
		rtn = ERR_UNSUPPORTED;
		goto exit;
	}

	rtn = vppu_check_ch0_cfg_data(&vppu_cmdset->vppucmd);
	if (rtn) {
		handle->job_info[index].set_failflag = 1;
		d_printk(DBG_INF_ERR, "vppu_cmd_to_list: set cfg data fail !\n");
		//rtn = ERR_INVALID_PARA;
		//goto exit;
	}

	length = sizeof(vppu_cmdset_t);
	rtn = vppu_cmdparam_alloc(cmd, param, length);
	if (rtn) {
		d_printk(DBG_INF_ERR, "vppu_cmd_to_list: cmdparam alloc fail !\n");
		goto exit;
	}

	if (handle->job_info[index].set_failflag == 1) {
		rtn = ERR_INVALID_PARA;
		goto exit;
	}

	//d_printk(DBG_INF_DEBUG2, "vppu_cmd_to_list done\n");
	//complete(&handle->proc_run);

exit:
	return rtn;
}

static int g2d_cmd_to_list(vppu_cmd_e cmd, void *param)
{
	int rtn = VPPU_SUCCESS;
	uint32_t length = 0;
	uint8_t project = 0;
	int8_t index = -1;
	g2d_cmdset_t *g2d_cmdset = NULL;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL)) {
		d_printk(DBG_INF_ERR, "g2d_cmd_to_list fail: handle %p, g2d_cmdset %p !\n", handle, param);
		rtn = ERR_NULL_PTR;
		goto exit;
	}

	g2d_cmdset = (g2d_cmdset_t *)param;
	index = vppu_cmd_getindex(g2d_cmdset->job_id);
	if ((index < 0) || (index >= JOB_NUM)) {
		d_printk(DBG_INF_ERR, "g2d_cmd_to_list: getindex fail, index %d !\n", index);
		rtn = ERR_INVALID_PARA;
		goto exit;
	}

	handle->job_info[index].project = g2d_cmdset->project;
	handle->job_info[index].job_id = g2d_cmdset->job_id;
	handle->job_info[index].valid = 1;
	d_printk(DBG_INF_DEBUG2, "g2d_cmd_to_list: job_id 0x%x, index %d\n", g2d_cmdset->job_id, index);

	project = g2d_cmdset->project;
	if (project >= PROJECT_NUM) {
		rtn = ERR_INVALID_PARA;
		goto exit;
	}
	if (handle->reset_project[project] == 1) {
		d_printk(DBG_INF_ERR, "g2d_cmd_to_list: Reseting project, Set cmdparam not allowed !\n");
		rtn = ERR_UNSUPPORTED;
		goto exit;
	}

	rtn = vppu_check_ch1_cfg_data(&g2d_cmdset->g2dcmd);
	if (rtn) {
		handle->job_info[index].set_failflag = 1;
		d_printk(DBG_INF_ERR, "g2d_cmd_to_list: set cfg data fail !\n");
		//rtn = ERR_INVALID_PARA;
		//goto exit;
	}

	length = sizeof(g2d_cmdset_t);
	rtn = vppu_cmdparam_alloc(cmd, param, length);
	if (rtn) {
		d_printk(DBG_INF_ERR, "g2d_cmd_to_list: cmdparam alloc fail !\n");
		goto exit;
	}

	if (handle->job_info[index].set_failflag == 1) {
		rtn = ERR_INVALID_PARA;
		goto exit;
	}

	//d_printk(DBG_INF_DEBUG2, "g2d_cmd_to_list done\n");
	//complete(&handle->proc_run);

exit:
	return rtn;
}

static int vdma_cmd_to_list(vppu_cmd_e cmd, void *param)
{
	int rtn = VPPU_SUCCESS;
	uint32_t length = 0;
	uint8_t project = 0;
	int8_t index = -1;
	vdma_cmdset_t *vdma_cmdset = NULL;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL)) {
		d_printk(DBG_INF_ERR, "vdma_cmd_to_list fail: handle %p, vdma_cmdset %p !\n", handle, param);
		rtn = ERR_NULL_PTR;
		goto exit;
	}

	vdma_cmdset = (vdma_cmdset_t *)param;
	index = vppu_cmd_getindex(vdma_cmdset->job_id);
	if ((index < 0) || (index >= JOB_NUM)) {
		d_printk(DBG_INF_ERR, "vdma_cmd_to_list: getindex fail, index %d !\n", index);
		rtn = ERR_INVALID_PARA;
		goto exit;
	}

	handle->job_info[index].project = vdma_cmdset->project;
	handle->job_info[index].job_id = vdma_cmdset->job_id;
	handle->job_info[index].valid = 1;
	d_printk(DBG_INF_DEBUG2, "vdma_cmd_to_list: job_id 0x%x, index %d\n", vdma_cmdset->job_id, index);

	project = vdma_cmdset->project;
	if (project >= PROJECT_NUM) {
		rtn = ERR_INVALID_PARA;
		goto exit;
	}
	if (handle->reset_project[project] == 1) {
		d_printk(DBG_INF_ERR, "vdma_cmd_to_list: Reseting project, Set cmdparam not allowed !\n");
		rtn = ERR_UNSUPPORTED;
		goto exit;
	}

	rtn = vdma_check_cfg_data(vdma_cmdset);
	if (rtn) {
		handle->job_info[index].set_failflag = 1;
		d_printk(DBG_INF_ERR, "vdma_cmd_to_list: set cfg data fail !\n");
		//rtn = ERR_INVALID_PARA;
		//goto exit;
	}

	length = sizeof(vdma_cmdset_t);
	rtn = vppu_cmdparam_alloc(cmd, param, length);
	if (rtn) {
		d_printk(DBG_INF_ERR, "vdma_cmd_to_list: cmdparam alloc fail !\n");
		goto exit;
	}

	if (handle->job_info[index].set_failflag == 1) {
		rtn = ERR_INVALID_PARA;
		goto exit;
	}

	//d_printk(DBG_INF_DEBUG2, "vdma_cmd_to_list done\n");
	//complete(&handle->proc_run);

exit:
	return rtn;
}

static int g2d_resize_set_param(g2d_cmdset_t *g2d_cmdset,
	uint16_t src_width, uint16_t dst_width, uint32_t data_addr)
{
	int rtn = VPPU_SUCCESS;
	uint16_t wout_w = 0;
	g2d_cmdset_t g2dset;
	vdma_cmdset_t vdmaset;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (g2d_cmdset == NULL) || (data_addr == 0)) {
		d_printk(DBG_INF_ERR, "g2d_resize_set_param fail: handle %p, g2d_cmdset %p, data_addr 0x%x !\n",
			handle, g2d_cmdset, data_addr);
		rtn = ERR_NULL_PTR;
		goto exit;
	}

	//part0 resize param
	memset((void *)&g2dset, 0x00, sizeof(g2d_cmdset_t));
	memcpy((void *)&g2dset, (void *)g2d_cmdset, sizeof(g2d_cmdset_t));
	g2dset.g2dcmd.argb_layer_osd1.img_info.src_roi.x = g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.src_roi.x +
		g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.src_roi.w / 2 - src_width;
	g2dset.g2dcmd.argb_layer_osd1.img_info.src_roi.w = src_width * 2;
	g2dset.g2dcmd.argb_layer_osd1.img_info.dst_roi.x = g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.x +
		g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w / 2 - dst_width;
	g2dset.g2dcmd.argb_layer_osd1.img_info.dst_roi.w = dst_width * 2;
	d_printk(DBG_INF_DEBUG2, "g2d_resize_set_param: part0 : src_roi.x %d, src_roi.w %d, dst_roi.x %d, dst_roi.w %d, wout_roi.x %d, wout_roi.w %d\n",
		g2dset.g2dcmd.argb_layer_osd1.img_info.src_roi.x, g2dset.g2dcmd.argb_layer_osd1.img_info.src_roi.w,
		g2dset.g2dcmd.argb_layer_osd1.img_info.dst_roi.x, g2dset.g2dcmd.argb_layer_osd1.img_info.dst_roi.w,
		g2dset.g2dcmd.ch1_wout0_info.wout_roi.x, g2dset.g2dcmd.ch1_wout0_info.wout_roi.w);
	rtn = g2d_cmd_to_list(VPPU_CMD_G2D_PROC, (void *)&g2dset);
	if (rtn) {
		d_printk(DBG_INF_ERR, "g2d_resize_set_param: set resize0 param fail !\n");
		goto exit;
	}

	//save data param
	memset((void *)&vdmaset, 0x00, sizeof(vdma_cmdset_t));
	vdmaset.job_id = g2d_cmdset->job_id;
	vdmaset.project = g2d_cmdset->project;
	vdmaset.vdmacmd.workmode = 0;
	vdmaset.vdmacmd.format = g2d_cmdset->g2dcmd.ch1_wout0_info.format;
	vdmaset.vdmacmd.src_size.w = g2d_cmdset->g2dcmd.ch1_wout0_info.wout_roi.w;
	vdmaset.vdmacmd.src_size.h = g2d_cmdset->g2dcmd.ch1_wout0_info.wout_roi.h;
	vdmaset.vdmacmd.src_roi.x = g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.x +
		g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w / 2 - 16;
	vdmaset.vdmacmd.src_roi.y = g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.y;
	vdmaset.vdmacmd.src_roi.w = 32;
	vdmaset.vdmacmd.src_roi.h = g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.h;
	vdmaset.vdmacmd.src_pitch = g2d_cmdset->g2dcmd.ch1_wout0_info.wout_roi.w;
	vdmaset.vdmacmd.dst_size.w = 32;
	vdmaset.vdmacmd.dst_size.h = g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.h;
	vdmaset.vdmacmd.dst_roi.x = 0;
	vdmaset.vdmacmd.dst_roi.y = 0;
	vdmaset.vdmacmd.dst_roi.w = 32;
	vdmaset.vdmacmd.dst_roi.h = g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.h;
	vdmaset.vdmacmd.dst_pitch = 32;
	vdmaset.vdmacmd.srcaddr = g2d_cmdset->g2dcmd.ch1_wout0_info.wout_img_addr;
	vdmaset.vdmacmd.dstaddr = data_addr;
	rtn = vdma_cmd_to_list(VPPU_CMD_DMA_PROC, (void *)&vdmaset);
	if (rtn) {
		d_printk(DBG_INF_ERR, "g2d_resize_set_param: set copy0 param fail !\n");
		goto exit;
	}

	//part1 resize param
	memset((void *)&g2dset, 0x00, sizeof(g2d_cmdset_t));
	memcpy((void *)&g2dset, (void *)g2d_cmdset, sizeof(g2d_cmdset_t));
	g2dset.g2dcmd.argb_layer_osd1.img_info.src_roi.w =
		g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.src_roi.w / 2;
	g2dset.g2dcmd.argb_layer_osd1.img_info.dst_roi.w =
		g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w / 2;
	wout_w = g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.x +
		g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w / 2;
	g2dset.g2dcmd.ch1_wout0_info.wout_roi.w = wout_w;
	if (g2d_cmdset->g2dcmd.workmode.layer2_eb == 1) {
		if (g2d_cmdset->g2dcmd.argb_layer_osd2.img_info.dst_roi.x < wout_w) {
			if ((g2d_cmdset->g2dcmd.argb_layer_osd2.img_info.dst_roi.x + g2d_cmdset->g2dcmd.argb_layer_osd2.img_info.dst_roi.w) > wout_w) {
				g2dset.g2dcmd.argb_layer_osd2.img_info.dst_roi.w = wout_w - g2d_cmdset->g2dcmd.argb_layer_osd2.img_info.dst_roi.x;
			}
		} else {
			g2dset.g2dcmd.workmode.layer2_eb = 0;
		}
		d_printk(DBG_INF_DEBUG2, "g2d_resize_set_param: part1 : layer2_eb %d, dst_roi.x %d, dst_roi.w %d\n",
			g2dset.g2dcmd.workmode.layer2_eb, g2dset.g2dcmd.argb_layer_osd2.img_info.dst_roi.x, g2dset.g2dcmd.argb_layer_osd2.img_info.dst_roi.w);
	}
	d_printk(DBG_INF_DEBUG2, "g2d_resize_set_param: part1 : src_roi.x %d, src_roi.w %d, dst_roi.x %d, dst_roi.w %d, wout_roi.x %d, wout_roi.w %d\n",
		g2dset.g2dcmd.argb_layer_osd1.img_info.src_roi.x, g2dset.g2dcmd.argb_layer_osd1.img_info.src_roi.w,
		g2dset.g2dcmd.argb_layer_osd1.img_info.dst_roi.x, g2dset.g2dcmd.argb_layer_osd1.img_info.dst_roi.w,
		g2dset.g2dcmd.ch1_wout0_info.wout_roi.x, g2dset.g2dcmd.ch1_wout0_info.wout_roi.w);
	rtn = g2d_cmd_to_list(VPPU_CMD_G2D_PROC, (void *)&g2dset);
	if (rtn) {
		d_printk(DBG_INF_ERR, "g2d_resize_set_param: set resize1 param fail !\n");
		goto exit;
	}

	//part2 resize param
	memset((void *)&g2dset, 0x00, sizeof(g2d_cmdset_t));
	memcpy((void *)&g2dset, (void *)g2d_cmdset, sizeof(g2d_cmdset_t));
	g2dset.g2dcmd.argb_layer_osd1.img_info.src_roi.x = g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.src_roi.x +
		g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.src_roi.w / 2;
	g2dset.g2dcmd.argb_layer_osd1.img_info.src_roi.w =
		g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.src_roi.w / 2;
	g2dset.g2dcmd.argb_layer_osd1.img_info.dst_roi.x = 0;
	g2dset.g2dcmd.argb_layer_osd1.img_info.dst_roi.w =
		g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w / 2;
	wout_w = g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.x +
		g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w / 2;
	g2dset.g2dcmd.ch1_wout0_info.wout_roi.x = g2d_cmdset->g2dcmd.ch1_wout0_info.wout_roi.x + wout_w;
	g2dset.g2dcmd.ch1_wout0_info.wout_roi.w = g2d_cmdset->g2dcmd.ch1_wout0_info.wout_roi.w - wout_w;
	if (g2d_cmdset->g2dcmd.workmode.layer2_eb == 1) {
		if (g2d_cmdset->g2dcmd.argb_layer_osd2.img_info.dst_roi.x < wout_w) {
			if ((g2d_cmdset->g2dcmd.argb_layer_osd2.img_info.dst_roi.x + g2d_cmdset->g2dcmd.argb_layer_osd2.img_info.dst_roi.w) > wout_w) {
				g2dset.g2dcmd.argb_layer_osd2.img_info.dst_roi.x = 0;
				g2dset.g2dcmd.argb_layer_osd2.img_info.dst_roi.w =
					(g2d_cmdset->g2dcmd.argb_layer_osd2.img_info.dst_roi.x + g2d_cmdset->g2dcmd.argb_layer_osd2.img_info.dst_roi.w) - wout_w;
			} else {
				g2dset.g2dcmd.workmode.layer2_eb = 0;
			}
		} else {
			g2dset.g2dcmd.argb_layer_osd2.img_info.dst_roi.x = g2d_cmdset->g2dcmd.argb_layer_osd2.img_info.dst_roi.x - wout_w;
		}
		d_printk(DBG_INF_DEBUG2, "g2d_resize_set_param: part2 : layer2_eb %d, dst_roi.x %d, dst_roi.w %d\n",
			g2dset.g2dcmd.workmode.layer2_eb, g2dset.g2dcmd.argb_layer_osd2.img_info.dst_roi.x, g2dset.g2dcmd.argb_layer_osd2.img_info.dst_roi.w);
	}
	d_printk(DBG_INF_DEBUG2, "g2d_resize_set_param: part2 : src_roi.x %d, src_roi.w %d, dst_roi.x %d, dst_roi.w %d, wout_roi.x %d, wout_roi.w %d\n",
		g2dset.g2dcmd.argb_layer_osd1.img_info.src_roi.x, g2dset.g2dcmd.argb_layer_osd1.img_info.src_roi.w,
		g2dset.g2dcmd.argb_layer_osd1.img_info.dst_roi.x, g2dset.g2dcmd.argb_layer_osd1.img_info.dst_roi.w,
		g2dset.g2dcmd.ch1_wout0_info.wout_roi.x, g2dset.g2dcmd.ch1_wout0_info.wout_roi.w);
	rtn = g2d_cmd_to_list(VPPU_CMD_G2D_PROC, (void *)&g2dset);
	if (rtn) {
		d_printk(DBG_INF_ERR, "g2d_resize_set_param: set resize2 param fail !\n");
		goto exit;
	}

	//fix data param
	memset((void *)&vdmaset, 0x00, sizeof(vdma_cmdset_t));
	vdmaset.job_id = g2d_cmdset->job_id;
	vdmaset.project = g2d_cmdset->project;
	vdmaset.vdmacmd.workmode = 0;
	vdmaset.vdmacmd.format = g2d_cmdset->g2dcmd.ch1_wout0_info.format;
	vdmaset.vdmacmd.src_size.w = 32;
	vdmaset.vdmacmd.src_size.h = g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.h;
	vdmaset.vdmacmd.src_roi.x = 0;
	vdmaset.vdmacmd.src_roi.y = 0;
	vdmaset.vdmacmd.src_roi.w = 32;
	vdmaset.vdmacmd.src_roi.h = g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.h;
	vdmaset.vdmacmd.src_pitch = 32;
	vdmaset.vdmacmd.dst_size.w = g2d_cmdset->g2dcmd.ch1_wout0_info.wout_roi.w;
	vdmaset.vdmacmd.dst_size.h = g2d_cmdset->g2dcmd.ch1_wout0_info.wout_roi.h;
	vdmaset.vdmacmd.dst_roi.x = g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.x +
		g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w / 2 - 16;
	vdmaset.vdmacmd.dst_roi.y = g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.y;
	vdmaset.vdmacmd.dst_roi.w = 32;
	vdmaset.vdmacmd.dst_roi.h = g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.h;
	vdmaset.vdmacmd.dst_pitch = g2d_cmdset->g2dcmd.ch1_wout0_info.wout_roi.w;
	vdmaset.vdmacmd.srcaddr = data_addr;
	vdmaset.vdmacmd.dstaddr = g2d_cmdset->g2dcmd.ch1_wout0_info.wout_img_addr;
	rtn = vdma_cmd_to_list(VPPU_CMD_DMA_PROC, (void *)&vdmaset);
	if (rtn) {
		d_printk(DBG_INF_ERR, "g2d_resize_set_param: set copy1 param fail !\n");
		goto exit;
	}

exit:
	return rtn;
}

static int g2d_resize_to_list(void *param)
{
	int rtn = VPPU_SUCCESS;
	g2d_cmdset_t *g2d_cmdset = (g2d_cmdset_t *)param;
	uint16_t src_width = 0;
	uint16_t dst_width = 0;
	uint32_t data_addr = 0;
	uint32_t g2d_resize_base_width = 0;
	uint8_t cnt = 0;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (g2d_cmdset == NULL)) {
		d_printk(DBG_INF_ERR, "g2d_resize_to_list fail: handle %p, g2d_cmdset %p !\n", handle, g2d_cmdset);
		return ERR_NULL_PTR;
	}

	if ((g2d_cmdset->project != 0) ||
		(g2d_cmdset->g2dcmd.ch1_rgbsc_info.rgbsc_en != 1) ||
		(g2d_cmdset->g2dcmd.ch1_rgbsc_info.rgbsc_after_blending != 0) ||
		(g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.osd_fbc_en != 0) ||
		(g2d_cmdset->g2dcmd.ch1_wout0_info.wout_fbc_en != 0) ||
		(g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w <= 2048) ||
		(g2d_cmdset->g2dcmd.ch1_wout0_info.wout_roi.w != g2d_cmdset->g2dcmd.ch1_wout0_info.display_pitch)) {
		d_printk(DBG_INF_ERR, "g2d_resize_to_list: set param fail, project %d, rgbsc_en %d, rgbsc_after_blending %d, osd_fbc_en %d, wout_fbc_en %d !\n",
			g2d_cmdset->project, g2d_cmdset->g2dcmd.ch1_rgbsc_info.rgbsc_en, g2d_cmdset->g2dcmd.ch1_rgbsc_info.rgbsc_after_blending,
			g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.osd_fbc_en, g2d_cmdset->g2dcmd.ch1_wout0_info.wout_fbc_en);
		rtn = ERR_INVALID_PARA;
		goto exit;
	}

	if ((ALIGN_TO(g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.src_roi.w, G2D_RESIZE_ALIGN_BASE) != g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.src_roi.w) ||
		(ALIGN_TO(g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w, G2D_RESIZE_ALIGN_BASE) != g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w)) {
		d_printk(DBG_INF_ERR, "g2d_resize_to_list: src&dst w need align %d !\n", G2D_RESIZE_ALIGN_BASE);
		rtn = ERR_INVALID_PARA;
		goto exit;
	}

	if (g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w >= g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.src_roi.w) {
		g2d_resize_base_width = g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w / (G2D_RESIZE_ALIGN_BASE / 2);
		src_width = g2d_resize_base_width * g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.src_roi.w / g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w;
		dst_width = g2d_resize_base_width;
		if ((g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w * src_width) != (g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.src_roi.w * dst_width)) {
			rtn = ERR_INVALID_PARA;
			goto exit;
		}
	} else {
		g2d_resize_base_width = g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.src_roi.w / (G2D_RESIZE_ALIGN_BASE / 2);
		src_width = g2d_resize_base_width;
		dst_width = g2d_resize_base_width * g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w / g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.src_roi.w;
		if ((g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w * src_width) != (g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.src_roi.w * dst_width)) {
			rtn = ERR_INVALID_PARA;
			goto exit;
		}
	}

	cnt = handle->g2dsc_cnt;
	if (cnt >= JOB_NUM) {
		d_printk(DBG_INF_ERR, "g2d_resize_to_list fail: cnt %d !\n", cnt);
		rtn = ERR_INVALID_PARA;
		goto exit;
	}
	handle->job_id_for_g2dsc[cnt] = g2d_cmdset->job_id;
	handle->bufsize_for_g2dsc[cnt] = 32 * g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.h * 4;
	handle->mem[cnt].vir_addr = dma_alloc_coherent(handle->dev, handle->bufsize_for_g2dsc[cnt], &handle->mem[cnt].phy_addr, GFP_KERNEL);
	if (!handle->mem[cnt].vir_addr) {
		d_printk(DBG_INF_ERR, "g2d_resize_to_list: alloc mem fail !\n");
		rtn = PTR_ERR(handle->mem[cnt].vir_addr);
		goto exit;
	}
	data_addr = (uint32_t)handle->mem[cnt].phy_addr;

	rtn = g2d_resize_set_param(g2d_cmdset, src_width, dst_width, data_addr);
	if (rtn) {
		d_printk(DBG_INF_ERR, "g2d_resize_to_list: set g2d resize param fail !\n");
		goto free_exit;
	}

	handle->g2dsc_cnt++;
	if (handle->g2dsc_cnt >= JOB_NUM) {
		handle->g2dsc_cnt = 0;
	}

	//d_printk(DBG_INF_DEBUG2, "g2d_resize_to_list done\n");

	return rtn;

free_exit:
	if (handle->mem[cnt].vir_addr) {
		dma_free_coherent(handle->dev, handle->bufsize_for_g2dsc[cnt], handle->mem[cnt].vir_addr, handle->mem[cnt].phy_addr);
	}
exit:
	d_printk(DBG_INF_ERR, "g2d_resize_to_list: set param fail, src_roi.x %d, src_roi.w %d, dst_roi.x %d, dst_roi.w %d, wout_roi.x %d, wout_roi.w %d, display_pitch %d\n",
		g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.src_roi.x, g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.src_roi.w,
		g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.x, g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w,
		g2d_cmdset->g2dcmd.ch1_wout0_info.wout_roi.x, g2d_cmdset->g2dcmd.ch1_wout0_info.wout_roi.w, g2d_cmdset->g2dcmd.ch1_wout0_info.display_pitch);
	return rtn;
}

static int g2d_cmd_tolist_cfg(vppu_cmd_e cmd, void *param)
{
	int rtn = VPPU_SUCCESS;
	g2d_cmdset_t *g2d_cmdset = (g2d_cmdset_t *)param;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (g2d_cmdset == NULL)) {
		d_printk(DBG_INF_ERR, "g2d_cmd_tolist_cfg fail: handle %p, g2d_cmdset %p !\n", handle, g2d_cmdset);
		rtn = ERR_NULL_PTR;
		goto exit;
	}

	if ((g2d_cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w > 2048) &&
		((g2d_cmdset->g2dcmd.ch1_rgbsc_info.rgbsc_en == 1) && (g2d_cmdset->g2dcmd.ch1_rgbsc_info.rgbsc_after_blending == 0))) {
		rtn = g2d_resize_to_list(param);
		if (rtn) {
			d_printk(DBG_INF_ERR, "g2d_resize_to_list fail !\n");
			goto exit;
		}
	} else {
		rtn = g2d_cmd_to_list(cmd, param);
		if (rtn) {
			d_printk(DBG_INF_ERR, "g2d_cmd_to_list fail !\n");
			goto exit;
		}
	}

exit:
	return rtn;
}

static int vppu_startproc_to_list(vppu_cmd_e cmd, void *param, int8_t *pindex)
{
	int rtn = VPPU_SUCCESS;
	uint32_t length = 0;
	uint8_t project = 0;
	int8_t index = -1;
	int8_t i = 0;
	vppu_startproc_t *startproc = NULL;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL) || (pindex == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_startproc_to_list fail: handle %p, startproc %p, pindex %p !\n", handle, param, pindex);
		rtn = ERR_NULL_PTR;
		goto exit;
	}

	startproc = (vppu_startproc_t *)param;
	for (i = 0; i < JOB_NUM; i++) {
		if (handle->job_info[i].start_flag == 0) {
			if (startproc->job_id == handle->job_info[i].job_id) {
				index = i;
				break;
			}
		}
	}
	if ((index < 0) || (index >= JOB_NUM)) {
		d_printk(DBG_INF_ERR, "vppu_startproc_to_list: getindex fail, job_id 0x%x, index %d !\n", startproc->job_id, index);
		rtn = ERR_INVALID_PARA;
		goto exit;
	}

	*(int8_t *)pindex = index;
	if ((handle->job_info[index].set_failflag == 1) || (handle->cancel_jobid[index] != 0)) {
		d_printk(DBG_INF_ERR, "vppu_startproc_to_list: job_id 0x%x, set_failflag %d, cancel_jobid 0x%x, please check job !\n",
			startproc->job_id, handle->job_info[index].set_failflag, handle->cancel_jobid[index]);
		rtn = ERR_UNSUPPORTED;
		goto exit;
	}

	project = handle->job_info[index].project;
	if (project >= PROJECT_NUM) {
		rtn = ERR_INVALID_PARA;
		goto exit;
	}
	if (handle->reset_project[project] == 1) {
		d_printk(DBG_INF_ERR, "vppu_startproc_to_list: Reseting project, Startproc not allowed !\n");
		rtn = ERR_UNSUPPORTED;
		goto exit;
	}

	handle->job_info[index].startproc.job_id = startproc->job_id;
	handle->job_info[index].startproc.sync = startproc->sync;
	handle->job_info[index].startproc.block = startproc->block;
	handle->job_info[index].startproc.timeout = startproc->timeout;
	handle->job_info[index].start_flag = 1;
	if (startproc->sync || ((startproc->sync == 0) && (startproc->block == 1))) {
		handle->jobid_for_done[index] = startproc->job_id;
	}
	d_printk(DBG_INF_DEBUG1, "vppu_startproc_to_list: job_id 0x%x, sync %d, block %d, index (%d, 0x%x)\n",
		startproc->job_id, startproc->sync, startproc->block, index, handle->jobid_for_done[index]);

	length = sizeof(vppu_startproc_t);
	rtn = vppu_cmdparam_alloc(cmd, param, length);
	if (rtn) {
		d_printk(DBG_INF_ERR, "vppu_startproc_to_list: cmdparam alloc fail !\n");
		goto exit;
	}

	//d_printk(DBG_INF_DEBUG2, "vppu_startproc_to_list done\n");
	//complete(&handle->proc_run);

exit:
	return rtn;
}

static int vppu_waitdone_to_list(vppu_cmd_e cmd, void *param, int8_t *pindex)
{
	int rtn = VPPU_SUCCESS;
	uint32_t job_id = 0;
	uint32_t length = 0;
	uint8_t project = 0;
	int8_t index = -1;
	int8_t i = 0;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL) || (pindex == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_waitdone_to_list fail: handle %p, input %p, pindex %p !\n", handle, param, pindex);
		rtn = ERR_NULL_PTR;
		goto exit;
	}

	job_id = *(uint32_t *)param;
	for (i = 0; i < JOB_NUM; i++) {
		if (job_id == handle->job_info[i].job_id) {
			index = i;
			break;
		}
	}
	if ((index < 0) || (index >= JOB_NUM)) {
		d_printk(DBG_INF_ERR, "vppu_waitdone_to_list: getindex fail, job_id 0x%x, index %d !\n", job_id, index);
		rtn = ERR_INVALID_PARA;
		goto exit;
	}

	*(int8_t *)pindex = index;
	if (!((handle->job_info[index].startproc.sync == 0) && (handle->job_info[index].startproc.block == 0))) {
		rtn = ERR_INVALID_PARA;
		goto exit;
	}

	project = handle->job_info[index].project;
	if (project >= PROJECT_NUM) {
		rtn = ERR_INVALID_PARA;
		goto exit;
	}
	if (handle->reset_project[project] == 1) {
		d_printk(DBG_INF_ERR, "vppu_waitdone_to_list: Reseting project, Waitdone not allowed !\n");
		rtn = ERR_UNSUPPORTED;
		goto exit;
	}

	handle->jobid_for_done[index] = job_id;
	d_printk(DBG_INF_DEBUG1, "vppu_waitdone_to_list: job_id 0x%x, index (%d, 0x%x)\n", job_id, index, handle->jobid_for_done[index]);

	length = sizeof(uint32_t);
	rtn = vppu_cmdparam_alloc(cmd, param, length);
	if (rtn) {
		d_printk(DBG_INF_ERR, "vppu_waitdone_to_list: cmdparam alloc fail !\n");
		goto exit;
	}

	//d_printk(DBG_INF_DEBUG2, "vppu_waitdone_to_list done\n");
	//complete(&handle->proc_run);

exit:
	return rtn;
}

static int vppu_cancel_to_list(vppu_cmd_e cmd, void *param, int8_t *pindex)
{
	int rtn = VPPU_SUCCESS;
	uint32_t job_id = 0;
	uint32_t length = 0;
	int8_t index = -1;
	int8_t i = 0;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL) || (pindex == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_cancel_to_list fail: handle %p, input %p, pindex %p !\n", handle, param, pindex);
		rtn = ERR_NULL_PTR;
		goto exit;
	}

	job_id = *(uint32_t *)param;
	for (i = 0; i < JOB_NUM; i++) {
		if (job_id == handle->job_info[i].job_id) {
			index = i;
			break;
		}
	}
	if ((index < 0) || (index >= JOB_NUM)) {
		//d_printk(DBG_INF_ERR, "vppu_cancel_to_list: getindex fail, job_id 0x%x, index %d !\n", job_id, index);
		rtn = ERR_INVALID_PARA;
		goto exit;
	}

	*(int8_t *)pindex = index;
	d_printk(DBG_INF_DEBUG1, "vppu_cancel_to_list: job_id 0x%x, index %d\n", job_id, index);

	if (handle->job_info[index].start_flag == 1) {
		if (handle->timeout_jobid[index] == 0) {
			d_printk(DBG_INF_ERR, "vppu_cancel_to_list: Can not cancel_job !, job_id 0x%x, job started !\n", job_id);
			rtn = ERR_UNSUPPORTED;
			goto exit;
		}
	}

	length = sizeof(uint32_t);
	rtn = vppu_cmdparam_alloc(cmd, param, length);
	if (rtn) {
		d_printk(DBG_INF_ERR, "vppu_cancel_to_list: cmdparam alloc fail !\n");
		goto exit;
	}

	//d_printk(DBG_INF_DEBUG2, "vppu_cancel_to_list done\n");
	//complete(&handle->proc_run);

exit:
	return rtn;
}

static int vppu_waitall_to_list(vppu_cmd_e cmd, void *param)
{
	int rtn = VPPU_SUCCESS;
	uint8_t project = 0;
	uint32_t length = 0;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_waitall_to_list fail: handle %p, input %p !\n", handle, param);
		rtn = ERR_NULL_PTR;
		goto exit;
	}

	project = *(uint8_t *)param;
	d_printk(DBG_INF_DEBUG1, "vppu_waitall_to_list: project %d\n", project);

	if (project >= PROJECT_NUM) {
		rtn = ERR_INVALID_PARA;
		goto exit;
	}

	if (handle->waitall_project[project] == 1) {
		d_printk(DBG_INF_ERR, "vppu_waitall_to_list: waitall_project[%d] %d, please check !!\n",
			project, handle->waitall_project[project]);
		rtn = ERR_UNSUPPORTED;
		goto exit;
	}

	length = sizeof(uint32_t);
	rtn = vppu_cmdparam_alloc(cmd, param, length);
	if (rtn) {
		d_printk(DBG_INF_ERR, "vppu_waitall_to_list: cmdparam alloc fail !\n");
		goto exit;
	}

	//d_printk(DBG_INF_DEBUG2, "vppu_waitall_to_list done\n");
	//complete(&handle->proc_run);

exit:
	return rtn;
}

static int vppu_reset_to_list(vppu_cmd_e cmd, void *param)
{
	int rtn = VPPU_SUCCESS;
	uint8_t project = 0;
	uint32_t length = 0;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_reset_to_list fail: handle %p, input %p !\n", handle, param);
		rtn = ERR_NULL_PTR;
		goto exit;
	}

	project = *(uint8_t *)param;
	d_printk(DBG_INF_DEBUG1, "vppu_reset_to_list: project %d\n", project);

	if (project >= PROJECT_NUM) {
		rtn = ERR_INVALID_PARA;
		goto exit;
	}

	if (handle->reset_project[project] == 1) {
		d_printk(DBG_INF_ERR, "vppu_reset_to_list: reset_project[%d] %d, please check !!\n",
			project, handle->reset_project[project]);
		rtn = ERR_UNSUPPORTED;
		goto exit;
	}

	length = sizeof(uint32_t);
	rtn = vppu_cmdparam_alloc(cmd, param, length);
	if (rtn) {
		d_printk(DBG_INF_ERR, "vppu_reset_to_list: cmdparam alloc fail !\n");
		goto exit;
	}

	//d_printk(DBG_INF_DEBUG2, "vppu_reset_to_list done\n");
	//complete(&handle->proc_run);

exit:
	return rtn;
}

static int vppu_start_proc(void *param, int8_t *pindex)
{
	int rtn = VPPU_SUCCESS;
	uint32_t val = 0;
	int8_t index = -1;
	vppu_startproc_t *startproc = (vppu_startproc_t *)param;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (startproc == NULL) || (pindex == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_start_proc fail: handle %p, startproc %p, pindex %p !\n", handle, startproc, pindex);
		return ERR_NULL_PTR;
	}

	index = *(int8_t *)pindex;
	if ((index < 0) || (index >= JOB_NUM)) {
		d_printk(DBG_INF_ERR, "vppu_start_proc fail: index %d !\n", index);
		return ERR_INVALID_PARA;
	}
	mutex_unlock(&handle->vppu_mutex);
	complete(&handle->proc_run);
	if (startproc->sync) {
		complete(&handle->proc_run);
		val = wait_for_completion_timeout(&handle->job_done[index], msecs_to_jiffies(10 * 1000));//10s
		if (val == 0) {
			atomic_set(&handle->restart_flag, 1);
			d_printk(DBG_INF_DEBUG1, "========vppu_start_proc: job_id 0x%x, index %d, need restart!\n", startproc->job_id, index);
			complete(&handle->proc_run);
			if (wait_for_completion_interruptible(&handle->job_done[index]) == 0) {
				mutex_lock(&handle->vppu_mutex);
				d_printk(DBG_INF_DEBUG1, "========vppu_start_proc: job_id 0x%x, index %d, irq_done\n", startproc->job_id, index);
				memset((void *)&handle->job_info[index], 0x00, sizeof(vppu_jobinfo_t));
				mutex_unlock(&handle->vppu_mutex);
			}
		}
		if (val > 0) {
			mutex_lock(&handle->vppu_mutex);
			d_printk(DBG_INF_DEBUG1, "========vppu_start_proc: job_id 0x%x, index %d, irq_done\n", startproc->job_id, index);
			memset((void *)&handle->job_info[index], 0x00, sizeof(vppu_jobinfo_t));
			mutex_unlock(&handle->vppu_mutex);
		}
	} else {
		complete(&handle->proc_run);
		if (startproc->block == 1) {
			val = wait_for_completion_timeout(&handle->job_done[index], msecs_to_jiffies(startproc->timeout));
			if (val == 0) {
				handle->timeout_jobid[index] = startproc->job_id;
				atomic_inc(&handle->timeout_cnt);
				d_printk(DBG_INF_ERR, "========vppu_start_proc: job_id 0x%x, timeout %d ms, index %d\n", startproc->job_id, startproc->timeout, index);
				rtn = ERR_JOB_TIMEOUT;
				complete(&handle->proc_run);
			}
			if (val > 0) {
				mutex_lock(&handle->vppu_mutex);
				d_printk(DBG_INF_DEBUG1, "========vppu_start_proc: job_id 0x%x, index %d, irq_done\n", startproc->job_id, index);
				memset((void *)&handle->job_info[index], 0x00, sizeof(vppu_jobinfo_t));
				mutex_unlock(&handle->vppu_mutex);
			}
		}
	}
	//d_printk(DBG_INF_DEBUG2, "========vppu_start_proc: done\n");

	return rtn;
}

static int vppu_wait_for_done(int8_t *pindex)
{
	int rtn = VPPU_SUCCESS;
	uint32_t val = 0;
	uint32_t job_id = 0;
	int8_t index = -1;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (pindex == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_wait_for_done fail: handle %p, pindex %p !\n", handle, pindex);
		return ERR_NULL_PTR;
	}

	index = *(int8_t *)pindex;
	if ((index < 0) || (index >= JOB_NUM)) {
		d_printk(DBG_INF_ERR, "vppu_wait_for_done fail: index %d !\n", index);
		return ERR_INVALID_PARA;
	}
	job_id = handle->job_info[index].startproc.job_id;
	mutex_unlock(&handle->vppu_mutex);
	complete(&handle->proc_run);
	if ((handle->job_info[index].startproc.sync == 0) && (handle->job_info[index].startproc.block == 0)) {
		val = wait_for_completion_timeout(&handle->job_done[index], msecs_to_jiffies(10 * 1000));//10s
		if (val == 0) {
			atomic_set(&handle->restart_flag, 1);
			d_printk(DBG_INF_DEBUG1, "========vppu_wait_for_done: job_id 0x%x, index %d, need restart!\n", job_id, index);
			complete(&handle->proc_run);
			if (wait_for_completion_interruptible(&handle->job_done[index]) == 0) {
				mutex_lock(&handle->vppu_mutex);
				d_printk(DBG_INF_DEBUG1, "========vppu_wait_for_done: job_id 0x%x, index %d, irq_done\n", job_id, index);
				memset((void *)&handle->job_info[index], 0x00, sizeof(vppu_jobinfo_t));
				mutex_unlock(&handle->vppu_mutex);
			}
		}
		if (val > 0) {
			mutex_lock(&handle->vppu_mutex);
			d_printk(DBG_INF_DEBUG1, "========vppu_wait_for_done: job_id 0x%x, index %d, irq_done\n", job_id, index);
			memset((void *)&handle->job_info[index], 0x00, sizeof(vppu_jobinfo_t));
			mutex_unlock(&handle->vppu_mutex);
		}
	}
	//d_printk(DBG_INF_DEBUG2, "========vppu_wait_for_done: done\n");

	return rtn;
}

static int vppu_cancel_job(void *param, int8_t *pindex)
{
	int rtn = VPPU_SUCCESS;
	uint32_t val = 0;
	uint32_t job_id = 0;
	int8_t index = -1;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL) || (pindex == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_cancel_job fail: handle %p, param %p, pindex %p !\n", handle, param, pindex);
		return ERR_NULL_PTR;
	}

	index = *(int8_t *)pindex;
	if ((index < 0) || (index >= JOB_NUM)) {
		d_printk(DBG_INF_ERR, "vppu_cancel_job fail: index %d !\n", index);
		return ERR_INVALID_PARA;
	}
	job_id = *(uint32_t *)param;
	handle->cancel_jobid[index] = job_id;
	mutex_unlock(&handle->vppu_mutex);
	complete(&handle->proc_run);
	val = wait_for_completion_timeout(&handle->cancel_done[index], msecs_to_jiffies(10 * 1000));//10s
	if (val == 0) {
		atomic_set(&handle->restart_flag, 1);
		d_printk(DBG_INF_DEBUG1, "========vppu_cancel_job: job_id 0x%x, index %d, need restart!\n", job_id, index);
		complete(&handle->proc_run);
		if (wait_for_completion_interruptible(&handle->cancel_done[index]) == 0) {
			mutex_lock(&handle->vppu_mutex);
			d_printk(DBG_INF_DEBUG1, "========vppu_cancel_job: job_id 0x%x, index %d, done\n", job_id, index);
			memset((void *)&handle->job_info[index], 0x00, sizeof(vppu_jobinfo_t));
			mutex_unlock(&handle->vppu_mutex);
		}
	}
	if (val > 0) {
		mutex_lock(&handle->vppu_mutex);
		d_printk(DBG_INF_DEBUG1, "========vppu_cancel_job: job_id 0x%x, index %d, done\n", job_id, index);
		memset((void *)&handle->job_info[index], 0x00, sizeof(vppu_jobinfo_t));
		mutex_unlock(&handle->vppu_mutex);
	}

	return rtn;
}

static int vppu_wait_all_done(void *param)
{
	int rtn = VPPU_SUCCESS;
	uint8_t project = 0;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_wait_all_done fail: handle %p, param %p !\n", handle, param);
		return ERR_NULL_PTR;
	}

	project = *(uint8_t *)param;
	if (project >= PROJECT_NUM) {
		d_printk(DBG_INF_ERR, "vppu_wait_all_done fail: project %d !\n", project);
		return ERR_INVALID_PARA;
	}
	handle->waitall_project[project] = 1;
	mutex_unlock(&handle->vppu_mutex);
	complete(&handle->proc_run);
	if (wait_for_completion_interruptible(&handle->all_done[project]) == 0) {
		mutex_lock(&handle->vppu_mutex);
		d_printk(DBG_INF_DEBUG1, "========vppu_wait_all_done: project %d, all done\n", project);
		mutex_unlock(&handle->vppu_mutex);
	}

	return rtn;
}

static int vppu_reset_proc(void *param)
{
	int rtn = VPPU_SUCCESS;
	uint8_t project = 0;
	uint8_t i = 0;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_reset_proc fail: handle %p, param %p !\n", handle, param);
		return ERR_NULL_PTR;
	}

	project = *(uint8_t *)param;
	if (project >= PROJECT_NUM) {
		d_printk(DBG_INF_ERR, "vppu_reset_proc fail: project %d !\n", project);
		return ERR_INVALID_PARA;
	}
	handle->reset_project[project] = 1;
	mutex_unlock(&handle->vppu_mutex);
	complete(&handle->proc_run);
	if (wait_for_completion_interruptible(&handle->reset_done[project]) == 0) {
		mutex_lock(&handle->vppu_mutex);
		d_printk(DBG_INF_DEBUG1, "========vppu_reset_proc: project %d, done\n", project);
		for (i = 0; i < JOB_NUM; i++) {
			if (handle->job_info[i].project == project) {
				memset((void *)&handle->job_info[i], 0x00, sizeof(vppu_jobinfo_t));
			}
		}
		mutex_unlock(&handle->vppu_mutex);
	}

	return rtn;
}

/**************** vppu run config func ****************/
static void vppu_cmdparam_free(int8_t job_index, uint8_t proc_num)
{
	void *cmdpaptr = NULL;
	uint8_t modtype = 0;
	uint8_t cmd_num = 0;
	uint8_t i = 0, j = 0;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_cmdparam_free fail: handle %p !\n", handle);
		return;
	}

	if ((job_index < 0) || (job_index >= JOB_NUM) || (proc_num > PROC_NUM)) {
		d_printk(DBG_INF_ERR, "vppu_cmdparam_free fail: job_index %d, proc_num %d !\n", job_index, proc_num);
		return;
	}
	for (i = 0; i < proc_num; i++) {
		modtype = handle->jobset[job_index].procset[i].modtype;
		if ((modtype == MODULE_VPPU_CH0) || (modtype == MODULE_VPPU_CH1)) {
			cmd_num = handle->jobset[job_index].procset[i].cmd_num;
			if (cmd_num > CMD_NUM) {
				d_printk(DBG_INF_ERR, "vppu_cmdparam_free fail: cmd_num %d !\n", cmd_num);
				return;
			}
			for (j = 0; j < cmd_num; j++) {
				cmdpaptr = (void *)handle->jobset[job_index].procset[i].cmdpaptr[j];
				if (NULL != cmdpaptr) {
					kfree(cmdpaptr);
					cmdpaptr = NULL;
				}
			}
		}
		if (modtype == MODULE_VDMA) {
			cmdpaptr = (void *)handle->jobset[job_index].procset[i].cmdpaptr[0];
			if (NULL != cmdpaptr) {
				kfree(cmdpaptr);
				cmdpaptr = NULL;
			}
		}
	}
}

static int8_t vppu_cfg_getindex(uint32_t job_id)
{
	int8_t job_index = -1;
	int8_t i = 0;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_cfg_getindex fail: handle %p !\n", handle);
		return -1;
	}

	for (i = 0; i < JOB_NUM; i++) {
		if (handle->jobset[i].job_status == JOB_STATUS_PREPARING) {
			if (job_id == handle->jobset[i].job_id) {
				job_index = i;
				break;
			}
		}
	}
	if (job_index < 0) {
		for (i = 0; i < JOB_NUM; i++) {
			if ((handle->jobset[i].job_status == JOB_STATUS_IDLE) ||
				(handle->jobset[i].job_status == JOB_STATUS_DONE)) {
				job_index = i;
				break;
			}
		}
	}

	return job_index;
}

static void vppu_cfg_ctrl(void *param)
{
	int8_t job_index = -1;
	int8_t proc_index = -1;
	uint8_t cmd_id = 0;
	uint8_t proc_num = 0;
	vppu_cmdparam_t *cmdparam = NULL;
	vppu_cmdset_t *vppu_cmdset = NULL;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_cfg_ctrl fail: handle %p, param %p !\n", handle, param);
		return;
	}
	cmdparam = (vppu_cmdparam_t *)param;
	vppu_cmdset = (vppu_cmdset_t *)cmdparam->param;

	d_printk(DBG_INF_DEBUG2, "vppu_cfg_ctrl: job_id 0x%x\n", vppu_cmdset->job_id);
	job_index = vppu_cfg_getindex(vppu_cmdset->job_id);
	if ((job_index < 0) || (job_index >= JOB_NUM)) {
		d_printk(DBG_INF_ERR, "vppu_cfg_ctrl: job maxnum %d, job_index %d, please check !\n", JOB_NUM, job_index);
		return;
	}
	d_printk(DBG_INF_DEBUG2, "vppu_cfg_ctrl: job_index %d\n", job_index);

	handle->jobset[job_index].job_id = vppu_cmdset->job_id;
	proc_num = handle->jobset[job_index].proc_num;
	if (handle->jobset[job_index].last_mod == MODULE_NONE) {
		cmd_id = 0;
	} else {
		proc_index = (int8_t)(proc_num - 1);
		if ((proc_index < PROC_NUM) && (proc_index >= 0))
			cmd_id = handle->jobset[job_index].procset[proc_index].cmd_id;
	}

	if ((handle->jobset[job_index].last_mod == MODULE_VPPU_CH0) && (cmd_id < (CMD_NUM - 1))) {
		cmd_id++;
	} else {
		proc_num++;
		proc_index = (int8_t)(proc_num - 1);
		cmd_id = 0;
	}
	if ((proc_num > PROC_NUM) || (proc_index < 0) || (proc_index >= PROC_NUM)) {
		d_printk(DBG_INF_ERR, "vppu_cfg_ctrl: proc maxnum %d, proc_index %d, please check !\n", PROC_NUM, proc_index);
		return;
	}
	d_printk(DBG_INF_DEBUG2, "vppu_cfg_ctrl: proc_index %d, last_mod %d\n", proc_index, handle->jobset[job_index].last_mod);
	handle->jobset[job_index].procset[proc_index].modtype = MODULE_VPPU_CH0;
	handle->jobset[job_index].procset[proc_index].cmdpaptr[cmd_id] = (uint32_t)param;
	handle->jobset[job_index].procset[proc_index].cmdptr[cmd_id] = (uint32_t)cmdparam->param;
	d_printk(DBG_INF_DEBUG2, "vppu_cfg_ctrl: ch0 cmdptr[%d] 0x%x\n", cmd_id, handle->jobset[job_index].procset[proc_index].cmdptr[cmd_id]);
	handle->jobset[job_index].procset[proc_index].cmd_id = cmd_id;
	handle->jobset[job_index].procset[proc_index].cmd_num = cmd_id + 1;
	d_printk(DBG_INF_DEBUG2, "vppu_cfg_ctrl: cmd_num %d\n", cmd_id + 1);
	handle->jobset[job_index].proc_num = proc_num;
	handle->jobset[job_index].last_mod = MODULE_VPPU_CH0;

	handle->jobset[job_index].project = vppu_cmdset->project;
	handle->jobset[job_index].job_status = JOB_STATUS_PREPARING;
}

static void g2d_cfg_ctrl(void *param)
{
	int8_t job_index = -1;
	int8_t proc_index = -1;
	uint8_t cmd_id = 0;
	uint8_t proc_num = 0;
	vppu_cmdparam_t *cmdparam = NULL;
	g2d_cmdset_t *g2d_cmdset = NULL;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL)) {
		d_printk(DBG_INF_ERR, "g2d_cfg_ctrl fail: handle %p, param %p !\n", handle, param);
		return;
	}
	cmdparam = (vppu_cmdparam_t *)param;
	g2d_cmdset = (g2d_cmdset_t *)cmdparam->param;

	d_printk(DBG_INF_DEBUG2, "g2d_cfg_ctrl: job_id 0x%x\n", g2d_cmdset->job_id);
	job_index = vppu_cfg_getindex(g2d_cmdset->job_id);
	if ((job_index < 0) || (job_index >= JOB_NUM)) {
		d_printk(DBG_INF_ERR, "g2d_cfg_ctrl: job maxnum %d, job_index %d, please check !\n", JOB_NUM, job_index);
		return;
	}
	d_printk(DBG_INF_DEBUG2, "g2d_cfg_ctrl: job_index %d\n", job_index);

	handle->jobset[job_index].job_id = g2d_cmdset->job_id;
	proc_num = handle->jobset[job_index].proc_num;
	if (handle->jobset[job_index].last_mod == MODULE_NONE) {
		cmd_id = 0;
	} else {
		proc_index = (int8_t)(proc_num - 1);
		if ((proc_index < PROC_NUM) && (proc_index >= 0))
			cmd_id = handle->jobset[job_index].procset[proc_index].cmd_id;
	}

	if ((handle->jobset[job_index].last_mod == MODULE_VPPU_CH1) && (cmd_id < (CMD_NUM - 1))) {
		cmd_id++;
	} else {
		proc_num++;
		proc_index = (int8_t)(proc_num - 1);
		cmd_id = 0;
	}
	if ((proc_num > PROC_NUM) || (proc_index < 0) || (proc_index >= PROC_NUM)) {
		d_printk(DBG_INF_ERR, "g2d_cfg_ctrl: proc maxnum %d, proc_index %d, please check !\n", PROC_NUM, proc_index);
		return;
	}
	d_printk(DBG_INF_DEBUG2, "g2d_cfg_ctrl: proc_index %d, last_mod %d\n", proc_index, handle->jobset[job_index].last_mod);
	handle->jobset[job_index].procset[proc_index].modtype = MODULE_VPPU_CH1;
	handle->jobset[job_index].procset[proc_index].cmdpaptr[cmd_id] = (uint32_t)param;
	handle->jobset[job_index].procset[proc_index].cmdptr[cmd_id] = (uint32_t)cmdparam->param;
	d_printk(DBG_INF_DEBUG2, "g2d_cfg_ctrl: ch1 cmdptr[%d] 0x%x\n", cmd_id, handle->jobset[job_index].procset[proc_index].cmdptr[cmd_id]);
	handle->jobset[job_index].procset[proc_index].cmd_id = cmd_id;
	handle->jobset[job_index].procset[proc_index].cmd_num = cmd_id + 1;
	d_printk(DBG_INF_DEBUG2, "g2d_cfg_ctrl: cmd_num %d\n", cmd_id + 1);
	handle->jobset[job_index].proc_num = proc_num;
	handle->jobset[job_index].last_mod = MODULE_VPPU_CH1;

	handle->jobset[job_index].project = g2d_cmdset->project;
	handle->jobset[job_index].job_status = JOB_STATUS_PREPARING;
}

static void vdma_cfg_ctrl(void *param)
{
	int8_t job_index = -1;
	int8_t proc_index = -1;
	uint8_t proc_num = 0;
	vppu_cmdparam_t *cmdparam = NULL;
	vdma_cmdset_t *vdma_cmdset = NULL;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL)) {
		d_printk(DBG_INF_ERR, "vdma_cfg_ctrl fail: handle %p, param %p !\n", handle, param);
		return;
	}
	cmdparam = (vppu_cmdparam_t *)param;
	vdma_cmdset = (vdma_cmdset_t *)cmdparam->param;

	d_printk(DBG_INF_DEBUG2, "vdma_cfg_ctrl: job_id 0x%x\n", vdma_cmdset->job_id);
	job_index = vppu_cfg_getindex(vdma_cmdset->job_id);
	if ((job_index < 0) || (job_index >= JOB_NUM)) {
		d_printk(DBG_INF_ERR, "vdma_cfg_ctrl: job maxnum %d, job_index %d, please check !\n", JOB_NUM, job_index);
		return;
	}
	d_printk(DBG_INF_DEBUG2, "vdma_cfg_ctrl: job_index %d\n", job_index);

	handle->jobset[job_index].job_id = vdma_cmdset->job_id;

	proc_num = handle->jobset[job_index].proc_num;
	proc_num++;
	proc_index = (int8_t)(proc_num - 1);
	if ((proc_num > PROC_NUM) || (proc_index < 0) || (proc_index >= PROC_NUM)) {
		d_printk(DBG_INF_ERR, "vdma_cfg_ctrl: proc maxnum %d, proc_index %d, please check !\n", PROC_NUM, proc_index);
		return;
	}
	d_printk(DBG_INF_DEBUG2, "vdma_cfg_ctrl: proc_index %d, last_mod %d\n", proc_index, handle->jobset[job_index].last_mod);
	handle->jobset[job_index].procset[proc_index].modtype = MODULE_VDMA;
	handle->jobset[job_index].procset[proc_index].cmdpaptr[0] = (uint32_t)param;
	handle->jobset[job_index].procset[proc_index].cmdptr[0] = (uint32_t)cmdparam->param;
	handle->jobset[job_index].procset[proc_index].is_uv = 0;
	d_printk(DBG_INF_DEBUG2, "vdma_cfg_ctrl: cmdptr 0x%x\n", handle->jobset[job_index].procset[proc_index].cmdptr[0]);
	handle->jobset[job_index].proc_num = proc_num;
	handle->jobset[job_index].last_mod = MODULE_VDMA;
	if ((vdma_cmdset->vdmacmd.format == FORMAT_YUV420SP) || (vdma_cmdset->vdmacmd.format == FORMAT_YVU420SP) ||
		(vdma_cmdset->vdmacmd.format == FORMAT_YUV422SP) || (vdma_cmdset->vdmacmd.format == FORMAT_YVU422SP)) {
		d_printk(DBG_INF_DEBUG2, "vdma_cfg_ctrl: uv data config\n");
		handle->jobset[job_index].procset[proc_index].cmdpaptr[0] = 0;
		proc_num = handle->jobset[job_index].proc_num;
		proc_num++;
		proc_index = (int8_t)(proc_num - 1);
		if ((proc_num > PROC_NUM) || (proc_index < 0) || (proc_index >= PROC_NUM)) {
			d_printk(DBG_INF_ERR, "vdma_cfg_ctrl: proc maxnum %d, proc_index %d, please check !\n", PROC_NUM, proc_index);
			return;
		}
		d_printk(DBG_INF_DEBUG2, "vdma_cfg_ctrl: proc_index %d, last_mod %d\n", proc_index, handle->jobset[job_index].last_mod);
		handle->jobset[job_index].procset[proc_index].modtype = MODULE_VDMA;
		handle->jobset[job_index].procset[proc_index].cmdpaptr[0] = (uint32_t)param;
		handle->jobset[job_index].procset[proc_index].cmdptr[0] = (uint32_t)cmdparam->param;
		handle->jobset[job_index].procset[proc_index].is_uv = 1;
		d_printk(DBG_INF_DEBUG2, "vdma_cfg_ctrl: cmdptr 0x%x\n", handle->jobset[job_index].procset[proc_index].cmdptr[0]);
		handle->jobset[job_index].proc_num = proc_num;
		handle->jobset[job_index].last_mod = MODULE_VDMA;
	}

	handle->jobset[job_index].project = vdma_cmdset->project;
	handle->jobset[job_index].job_status = JOB_STATUS_PREPARING;
}

static void vppu_start_ctrl(void *param)
{
	int8_t job_index = -1;
	int8_t i = 0;
	uint8_t proc_num = 0;
	struct timeval timestamp;
	vppu_startproc_t *startproc = NULL;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_start_ctrl fail: handle %p, param %p !\n", handle, param);
		return;
	}
	startproc = (vppu_startproc_t *)param;

	d_printk(DBG_INF_DEBUG2, "vppu_start_ctrl\n");

	for (i = 0; i < JOB_NUM; i++) {
		if (handle->jobset[i].job_status == JOB_STATUS_PREPARING) {
			if (startproc->job_id == handle->jobset[i].job_id) {
				job_index = i;
				break;
			}
		}
	}
	if ((job_index < 0) || (job_index >= JOB_NUM)) {
		d_printk(DBG_INF_ERR, "vppu_start_ctrl: please check job_id 0x%x !\n", startproc->job_id);
		return;
	}
	d_printk(DBG_INF_DEBUG2, "========vppu_start_ctrl: job_id 0x%x, job_index %d\n", startproc->job_id, job_index);

	if (startproc->project) {
		handle->jobset[job_index].job_priority = PRIORITY_HIGH;
	} else {
		handle->jobset[job_index].job_priority = PRIORITY_LOW;
	}
	vppu_get_timestamp(&timestamp);
	d_printk(DBG_INF_DEBUG2, "vppu_start_ctrl: tv_sec %lld, tv_usec %lld\n", (uint64_t)(timestamp.tv_sec), (uint64_t)(timestamp.tv_usec));
	handle->jobset[job_index].timestamp = (uint64_t)(timestamp.tv_sec) * 1000000 + (uint64_t)(timestamp.tv_usec);
	d_printk(DBG_INF_DEBUG2, "========vppu_start_ctrl: timestamp %lld\n", handle->jobset[job_index].timestamp);

	proc_num = handle->jobset[job_index].proc_num;
	d_printk(DBG_INF_DEBUG2, "vppu_start_ctrl: proc_num %d\n", proc_num);
	if (proc_num > PROC_NUM) {
		d_printk(DBG_INF_ERR, "vppu_start_ctrl fail: proc_num %d\n", proc_num);
		return;
	}
	for (i = 0; i < proc_num; i++) {
		handle->jobset[job_index].procset[i].proc_status = PROC_STATUS_READY;
	}
	handle->jobset[job_index].job_status = JOB_STATUS_READY;

	if (startproc->sync || ((startproc->sync == 0) && (startproc->block == 1))) {
		handle->jobid_for_startproc[job_index] = startproc->job_id;
		d_printk(DBG_INF_DEBUG2, "========vppu_start_ctrl: jobid_for_startproc[%d] 0x%x\n",
			job_index, handle->jobid_for_startproc[job_index]);
	}
	handle->jobset[job_index].start_flag = 1;
}

static void vppu_waitdone_ctrl(void *param)
{
	uint32_t job_id = 0;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_waitdone_ctrl fail: handle %p, param %p !\n", handle, param);
		return;
	}

	job_id = *(uint32_t *)param;
	d_printk(DBG_INF_DEBUG2, "vppu_waitdone_ctrl: jobid 0x%x\n", job_id);
}

static void vppu_cancel_ctrl(void *param)
{
	uint32_t job_id = 0;
	uint8_t proc_num = 0;
	int8_t job_index = -1;
	int8_t i = 0;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_cancel_ctrl fail: handle %p, param %p !\n", handle, param);
		return;
	}

	d_printk(DBG_INF_DEBUG2, "vppu_cancel_ctrl\n");

	job_id = *(uint32_t *)param;
	for (i = 0; i < JOB_NUM; i++) {
		if (job_id == handle->jobset[i].job_id) {
			job_index = i;
			break;
		}
	}
	if ((job_index < 0) || (job_index >= JOB_NUM)) {
		d_printk(DBG_INF_ERR, "vppu_cancel_ctrl: please check job_id 0x%x, job_index %d !\n", job_id, job_index);
		return;
	}
	d_printk(DBG_INF_DEBUG2, "========vppu_cancel_ctrl: job_id 0x%x, job_index %d\n", job_id, job_index);

	if (handle->jobset[job_index].job_status == JOB_STATUS_PREPARING) {
		proc_num = handle->jobset[job_index].proc_num;
		vppu_cmdparam_free(job_index, proc_num);

		memset((void *)&handle->jobset[job_index], 0x00, sizeof(vppu_jobset_t));
		for (i = 0; i < JOB_NUM; i++) {
			if (job_id == handle->cancel_jobid[i]) {
				handle->cancel_jobid[i] = 0;
				complete(&handle->cancel_done[i]);
			}
		}
	}
}

static void vppu_waitall_ctrl(void *param)
{
	uint8_t project = 0;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_waitall_ctrl fail: handle %p, param %p !\n", handle, param);
		return;
	}

	project = *(uint8_t *)param;
	d_printk(DBG_INF_DEBUG2, "vppu_waitall_ctrl: project %d\n", project);
}

static void vppu_reset_ctrl(void *param)
{
	uint8_t project = 0;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_reset_ctrl fail: handle %p, param %p !\n", handle, param);
		return;
	}

	project = *(uint8_t *)param;
	d_printk(DBG_INF_DEBUG2, "vppu_reset_ctrl: project %d\n", project);
}

static void vppu_cmdlist_del(void *param)
{
	vppu_cmdparam_t *cmdparam = NULL;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (param == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_cmdlist_del fail: handle %p, param %p !\n", handle, param);
		return;
	}
	cmdparam = (vppu_cmdparam_t *)param;

	spin_lock(&handle->cmdlist_lock);
	list_del_init(&(cmdparam->hook));
	spin_unlock(&handle->cmdlist_lock);
}

static void vppu_run_proc_cfg(void)
{
	vppu_cmdparam_t *cmdparam = NULL;
	vppu_cmdparam_t *tmp = NULL;
	uint8_t i = 0;
	uint8_t cnt = 0;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_run_proc_cfg fail: handle %p !\n", handle);
		return;
	}

	d_printk(DBG_INF_DEBUG2, "======== vppu_run_proc_cfg ========\n");

	list_for_each_entry_safe(cmdparam, tmp, &handle->cmd_list, hook)
	{
		if (cnt >= JOB_NUM) {
			cnt = 0;
			d_printk(DBG_INF_ERR, "vppu_run_proc_cfg fail, cnt greater than maximum !\n");
		}
		if (cmdparam->cmd == VPPU_CMD_IMG_PROC) {
			vppu_cfg_ctrl(cmdparam);
			vppu_cmdlist_del(cmdparam);
		}
		if (cmdparam->cmd == VPPU_CMD_G2D_PROC) {
			g2d_cfg_ctrl(cmdparam);
			vppu_cmdlist_del(cmdparam);
		}
		if (cmdparam->cmd == VPPU_CMD_DMA_PROC) {
			vdma_cfg_ctrl(cmdparam);
			vppu_cmdlist_del(cmdparam);
		}
		if (cmdparam->cmd == VPPU_CMD_START_PROC) {
			vppu_start_ctrl(cmdparam->param);
			if (cnt < JOB_NUM)
				handle->cmdparam_ptr[cnt] = (void *)cmdparam;
			cnt++;
			vppu_cmdlist_del(cmdparam);
		}
		if (cmdparam->cmd == VPPU_CMD_WAIT_FOR_DONE) {
			vppu_waitdone_ctrl(cmdparam->param);
			if (cnt < JOB_NUM)
				handle->cmdparam_ptr[cnt] = (void *)cmdparam;
			cnt++;
			vppu_cmdlist_del(cmdparam);
		}
		if (cmdparam->cmd == VPPU_CMD_CANCEL_JOB) {
			vppu_cancel_ctrl(cmdparam->param);
			if (cnt < JOB_NUM)
				handle->cmdparam_ptr[cnt] = (void *)cmdparam;
			cnt++;
			vppu_cmdlist_del(cmdparam);
		}
		if (cmdparam->cmd == VPPU_CMD_WAIT_ALL_DONE) {
			vppu_waitall_ctrl(cmdparam->param);
			if (cnt < JOB_NUM)
				handle->cmdparam_ptr[cnt] = (void *)cmdparam;
			cnt++;
			vppu_cmdlist_del(cmdparam);
		}
		if (cmdparam->cmd == VPPU_CMD_RESET) {
			vppu_reset_ctrl(cmdparam->param);
			if (cnt < JOB_NUM)
				handle->cmdparam_ptr[cnt] = (void *)cmdparam;
			cnt++;
			vppu_cmdlist_del(cmdparam);
		}
	}

	for (i = 0; i < JOB_NUM; i++) {
		if (NULL != handle->cmdparam_ptr[i]) {
			kfree(handle->cmdparam_ptr[i]);
			handle->cmdparam_ptr[i] = NULL;
		}
	}

}

static void vppu_run_jobdone_ctrl(void)
{
	uint8_t proc_num = 0;
	uint8_t count = 0;
	int8_t i = 0, j = 0;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_run_jobdone_ctrl fail: handle %p !\n", handle);
		return;
	}

	for (i = 0; i < JOB_NUM; i++) {
		if (handle->jobset[i].job_status == JOB_STATUS_RUNNING) {
			proc_num = handle->jobset[i].proc_num;
			count = 0;
			if (proc_num > PROC_NUM) {
				d_printk(DBG_INF_ERR, "vppu_run_jobdone_ctrl fail: proc_num %d\n", proc_num);
				return;
			}
			for (j = 0; j < proc_num; j++) {
				if (handle->jobset[i].procset[j].proc_status == PROC_STATUS_DONE) {
					count++;
				}
			}
			d_printk(DBG_INF_DEBUG1, "========vppu_run_jobdone_ctrl: job_id 0x%x, job_index %d, start_flag %d, proc_num %d, count %d\n",
				handle->jobset[i].job_id, i, handle->jobset[i].start_flag, proc_num, count);
			if ((handle->jobset[i].start_flag == 1) && (proc_num == count)) {
				handle->jobset[i].job_status = JOB_STATUS_DONE;
				vppu_cmdparam_free(i, proc_num);
				d_printk(DBG_INF_DEBUG1, "========vppu_run_jobdone_ctrl: jobid_for_startproc 0x%x, job_id 0x%x, job_status %d\n",
					handle->jobid_for_startproc[i], handle->jobset[i].job_id, handle->jobset[i].job_status);
				if (handle->jobid_for_startproc[i] == handle->jobset[i].job_id) {
					d_printk(DBG_INF_DEBUG1, "========vppu_run_jobdone_ctrl: startproc, job_done, 0x%x !\n", handle->jobid_for_startproc[i]);
					for (j = 0; j < JOB_NUM; j++) {
						if (handle->jobid_for_startproc[i] == handle->jobid_for_done[j]) {
							d_printk(DBG_INF_DEBUG1, "========vppu_run_jobdone_ctrl: complete, job_done, 0x%x !\n", handle->jobid_for_done[j]);
							if (handle->jobid_for_done[j] != handle->timeout_jobid[j]) {
								handle->jobid_for_done[j] = 0;
								complete(&handle->job_done[j]);

								handle->jobid_for_startproc[i] = 0;
								memset((void *)&handle->jobset[i], 0x00, sizeof(vppu_jobset_t));
							} else {
								d_printk(DBG_INF_DEBUG2, "========vppu_run_jobdone_ctrl: timeout_jobid 0x%x\n", handle->timeout_jobid[j]);
							}
						}
					}
				} else {
					handle->jobid_for_waitdone[handle->waitdone_cnt] = handle->jobset[i].job_id;
					handle->waitdone_cnt++;
					if (handle->waitdone_cnt >= JOB_NUM) {
						handle->waitdone_cnt = 0;
					}
					memset((void *)&handle->jobset[i], 0x00, sizeof(vppu_jobset_t));
				}
				for (j = 0; j < JOB_NUM; j++) {
					if (handle->job_id_for_g2dsc[j] == handle->jobset[i].job_id) {
						if (handle->mem[j].vir_addr) {
							dma_free_coherent(handle->dev, handle->bufsize_for_g2dsc[j], handle->mem[j].vir_addr, handle->mem[j].phy_addr);
						}
					}
				}
			}
		}
	}

}

static void vppu_run_waitdone_ctrl(void)
{
	uint8_t i = 0, j = 0;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_run_waitdone_ctrl fail: handle %p !\n", handle);
		return;
	}

	for (i = 0; i < JOB_NUM; i++) {
		if (handle->jobid_for_waitdone[i] != 0) {
			for (j = 0; j < JOB_NUM; j++) {
				d_printk(DBG_INF_DEBUG1, "========vppu_run_waitdone_ctrl: jobid_for_waitdone[%d] 0x%x, jobid_for_done[%d] 0x%x\n",
					i, handle->jobid_for_waitdone[i], j, handle->jobid_for_done[j]);
				if (handle->jobid_for_waitdone[i] == handle->jobid_for_done[j]) {
					d_printk(DBG_INF_DEBUG1, "========vppu_run_waitdone_ctrl: waitdone, job_done !\n");
					handle->jobid_for_waitdone[i] = 0;
					handle->jobid_for_done[j] = 0;
					complete(&handle->job_done[j]);
				}
			}
		}
	}

}

static void vppu_run_canceljob_ctrl(void)
{
	uint8_t i = 0, j = 0;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_run_canceljob_ctrl fail: handle %p !\n", handle);
		return;
	}

	if (atomic_read(&handle->timeout_cnt) == 0) {
		return;
	} else {
		d_printk(DBG_INF_DEBUG2, "========vppu_run_canceljob_ctrl: timeout_cnt %d\n", atomic_read(&handle->timeout_cnt));
	}

	for (i = 0; i < JOB_NUM; i++) {
		if ((handle->cancel_jobid[i] != 0) &&
			(handle->cancel_jobid[i] == handle->timeout_jobid[i])) {
			for (j = 0; j < JOB_NUM; j++) {
				if (handle->jobid_for_startproc[j] == handle->cancel_jobid[i]) {
					d_printk(DBG_INF_DEBUG2, "========vppu_run_canceljob_ctrl: cancel_jobid[%d] 0x%x, job_status[%d] %d\n",
						i, handle->cancel_jobid[i], j, handle->jobset[j].job_status);
					if (handle->jobset[j].job_status == JOB_STATUS_DONE) {
						handle->jobid_for_startproc[j] = 0;
						memset((void *)&handle->jobset[j], 0x00, sizeof(vppu_jobset_t));

						handle->jobid_for_done[i] = 0;
						handle->timeout_jobid[i] = 0;
						handle->cancel_jobid[i] = 0;
						complete(&handle->cancel_done[i]);
						atomic_dec(&handle->timeout_cnt);
					}
				}
			}
		}
	}

}

static void vppu_run_waitproj_ctrl(void)
{
	uint8_t count = 0;
	uint8_t i = 0, j = 0;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_run_waitproj_ctrl fail: handle %p !\n", handle);
		return;
	}

	for (i = 0; i < PROJECT_NUM; i++) {
		count = 0;
		if (handle->waitall_project[i] == 1) {
			for (j = 0; j < JOB_NUM; j++) {
				if (handle->jobset[j].project == i) {
					if ((handle->jobset[j].job_status == JOB_STATUS_PREPARING) ||
						(handle->jobset[j].job_status == JOB_STATUS_READY) ||
						(handle->jobset[j].job_status == JOB_STATUS_RUNNING)) {
						count++;
					}
				}
			}
			if (count == 0) {
				d_printk(DBG_INF_DEBUG2, "======== Project %d, Completion of All jobs ! ========\n", i);
				handle->waitall_project[i] = 0;
				complete(&handle->all_done[i]);
			}
		}
	}

}

static void vppu_run_rstproj_ctrl(void)
{
	uint8_t count = 0;
	uint8_t proc_num = 0;
	int8_t i = 0, j = 0;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_run_rstproj_ctrl fail: handle %p !\n", handle);
		return;
	}

	for (i = 0; i < PROJECT_NUM; i++) {
		count = 0;
		if (handle->reset_project[i] == 1) {
			for (j = 0; j < JOB_NUM; j++) {
				if (handle->jobset[j].project == i) {
					if (handle->jobset[j].job_status == JOB_STATUS_PREPARING) {
						proc_num = handle->jobset[j].proc_num;
						vppu_cmdparam_free(j, proc_num);
						memset((void *)&handle->jobset[j], 0x00, sizeof(vppu_jobset_t));
					}
					if (handle->jobset[j].job_status != JOB_STATUS_IDLE) {
						count++;
					}
				}
			}
			if (count == 0) {
				d_printk(DBG_INF_DEBUG2, "======== Reset project %d jobs ! ========\n", i);
				handle->start_run = 0;
				handle->reset_project[i] = 0;
				complete(&handle->reset_done[i]);
			}
		}
	}

}

static void vppu_run_ch0_restart(void)
{
	uint32_t cmdptr = 0;
	uint8_t cmd_num = 0;
	uint8_t run_start = 0;
	int8_t job_index = -1;
	int8_t proc_index = -1;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_run_ch0_restart fail: handle %p !\n", handle);
		return;
	}

	spin_lock_bh(&handle->vppu_ch0_lock);
	if (handle->vppu_ch0_work_status == 1) {
		run_start = 1;
		job_index = handle->vppu_ch0_run_index.job_index;
		proc_index = handle->vppu_ch0_run_index.proc_index;
		if ((job_index < 0) || (job_index >= JOB_NUM) ||
			(proc_index < 0) || (proc_index >= PROC_NUM)) {
			d_printk(DBG_INF_ERR, "vppu_run_ch0_restart fail: job_index %d, proc_index %d\n", job_index, proc_index);
			run_start = 0;
			goto exit;
		}
		if ((handle->jobset[job_index].job_status != JOB_STATUS_RUNNING) ||
			(handle->jobset[job_index].procset[proc_index].proc_status != PROC_STATUS_RUNNING)) {
			d_printk(DBG_INF_ERR, "vppu_run_ch0_restart fail: job_status %d, proc_status %d\n",
				handle->jobset[job_index].job_status, handle->jobset[job_index].procset[proc_index].proc_status);
			run_start = 0;
			goto exit;
		}
	}
	spin_unlock_bh(&handle->vppu_ch0_lock);
	if (run_start == 1) {
		//udelay(100);
		handle->jobset[job_index].job_status = JOB_STATUS_RUNNING;
		handle->jobset[job_index].procset[proc_index].proc_status = PROC_STATUS_RUNNING;
		cmdptr = handle->jobset[job_index].procset[proc_index].cmdptr[0];
		cmd_num = handle->jobset[job_index].procset[proc_index].cmd_num;
		vppu_set_ch0_param((void *)cmdptr, 0, 0);
		vppu_proc(0, cmd_num, handle->vppu_ch0_baseaddr);
	}
	return;

exit:
	spin_unlock_bh(&handle->vppu_ch0_lock);
	return;
}

static void vppu_run_ch1_restart(void)
{
	uint32_t cmdptr = 0;
	uint8_t cmd_num = 0;
	uint8_t run_start = 0;
	int8_t job_index = -1;
	int8_t proc_index = -1;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_run_ch1_restart fail: handle %p !\n", handle);
		return;
	}

	spin_lock_bh(&handle->vppu_ch1_lock);
	if (handle->vppu_ch1_work_status == 1) {
		run_start = 1;
		job_index = handle->vppu_ch1_run_index.job_index;
		proc_index = handle->vppu_ch1_run_index.proc_index;
		if ((job_index < 0) || (job_index >= JOB_NUM) ||
			(proc_index < 0) || (proc_index >= PROC_NUM)) {
			d_printk(DBG_INF_ERR, "vppu_run_ch1_restart fail: job_index %d, proc_index %d\n", job_index, proc_index);
			run_start = 0;
			goto exit;
		}
		if ((handle->jobset[job_index].job_status != JOB_STATUS_RUNNING) ||
			(handle->jobset[job_index].procset[proc_index].proc_status != PROC_STATUS_RUNNING)) {
			d_printk(DBG_INF_ERR, "vppu_run_ch1_restart fail: job_status %d, proc_status %d\n",
				handle->jobset[job_index].job_status, handle->jobset[job_index].procset[proc_index].proc_status);
			run_start = 0;
			goto exit;
		}
	}
	spin_unlock_bh(&handle->vppu_ch1_lock);
	if (run_start == 1) {
		//udelay(100);
		handle->jobset[job_index].job_status = JOB_STATUS_RUNNING;
		handle->jobset[job_index].procset[proc_index].proc_status = PROC_STATUS_RUNNING;
		cmdptr = handle->jobset[job_index].procset[proc_index].cmdptr[0];
		cmd_num = handle->jobset[job_index].procset[proc_index].cmd_num;
		vppu_set_ch1_param((void *)cmdptr, 0, 0);
		vppu_proc(1, cmd_num, handle->vppu_ch1_baseaddr);
	}
	return;

exit:
	spin_unlock_bh(&handle->vppu_ch1_lock);
	return;
}

static void vppu_run_restart_ctrl(void)
{
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_run_restart_ctrl fail: handle %p !\n", handle);
		return;
	}

	if (atomic_read(&handle->restart_flag) == 1) {
		vppu_reset();
		mdelay(1);
		vppu_run_ch0_restart();
		vppu_run_ch1_restart();
		atomic_set(&handle->restart_flag, 0);
	}
}

static void vppu_run_proc_pre(void)
{
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_run_proc_pre fail: handle %p !\n", handle);
		return;
	}

	vppu_run_restart_ctrl();
	vppu_run_jobdone_ctrl();
	vppu_run_waitdone_ctrl();
	vppu_run_canceljob_ctrl();
	vppu_run_waitproj_ctrl();
	vppu_run_rstproj_ctrl();
}

static void vppu_job_priority_ctrl(void)
{
	uint8_t i = 0;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_job_priority_ctrl fail: handle %p !\n", handle);
		return;
	}

	for (i = 0; i < JOB_NUM; i++) {
		if ((handle->jobset[i].job_status == JOB_STATUS_READY) ||
			(handle->jobset[i].job_status == JOB_STATUS_RUNNING)) {
			if (handle->jobset[i].job_priority < PRIORITY_HIGH) {
				handle->jobset[i].job_priority += PRIORITY_OFFSET;
			}
		}
	}
}

static void vppu_getindex_ready(uint8_t *ready_cnt)
{
	uint8_t ready_cnt_tmp = 0;
	uint8_t proc_num = 0;
	uint8_t job_status = 0;
	int8_t i = 0, j = 0;
	vppu_context_t *handle = vppu_get_context();

	for (i = 0; i < JOB_NUM; i++) {
		job_status = handle->jobset[i].job_status;
		if ((job_status == JOB_STATUS_READY) || (job_status == JOB_STATUS_RUNNING)) {
			proc_num = handle->jobset[i].proc_num;
			if (proc_num > PROC_NUM) {
				d_printk(DBG_INF_ERR, "vppu_getindex_ready fail: proc_num %d\n", proc_num);
				return;
			}
			for (j = 0; j < proc_num; j++) {
				if (handle->jobset[i].procset[j].proc_status == PROC_STATUS_READY) {
					if (ready_cnt_tmp >= JOB_NUM) {
						d_printk(DBG_INF_ERR, "vppu_getindex_ready fail: ready_cnt %d\n", ready_cnt_tmp);
						return;
					}
					ready_index[ready_cnt_tmp].job_index = i;
					ready_index[ready_cnt_tmp].proc_index = j;
					ready_cnt_tmp++;
					break;
				}
			}
		}
	}
	*ready_cnt = ready_cnt_tmp;
	d_printk(DBG_INF_DEBUG2, "vppu_getindex_ready: ready_cnt %d\n", ready_cnt_tmp);

}

static void vppu_getindex_module(uint32_t modtype, uint8_t *mod_cnt, uint8_t ready_cnt)
{
	int8_t job_index = -1;
	int8_t proc_index = -1;
	uint8_t i = 0;
	uint8_t mod_cnt_tmp = 0;
	vppu_context_t *handle = vppu_get_context();

	if (ready_cnt > JOB_NUM) {
		d_printk(DBG_INF_ERR, "vppu_getindex_module fail: ready_cnt %d\n", ready_cnt);
		return;
	}
	for (i = 0; i < ready_cnt; i++) {
		job_index = ready_index[i].job_index;
		proc_index = ready_index[i].proc_index;
		if ((job_index < 0) || (job_index >= JOB_NUM) ||
			(proc_index < 0) || (proc_index >= PROC_NUM)) {
			d_printk(DBG_INF_ERR, "vppu_getindex_module fail: job_index %d, proc_index %d\n", job_index, proc_index);
			return;
		}
		if (handle->jobset[job_index].procset[proc_index].modtype == modtype) {
			if (mod_cnt_tmp >= JOB_NUM) {
				d_printk(DBG_INF_ERR, "vppu_getindex_module fail: mod_cnt %d\n", mod_cnt_tmp);
				return;
			}
			mod_index[mod_cnt_tmp].job_index = job_index;
			mod_index[mod_cnt_tmp].proc_index = proc_index;
			mod_cnt_tmp++;
		}
	}
	*mod_cnt = mod_cnt_tmp;
	d_printk(DBG_INF_DEBUG2, "vppu_getindex_module: mod_cnt %d\n", mod_cnt_tmp);

}

static void vppu_getindex_needrun(uint8_t mod_cnt, int8_t *pjob_index, int8_t *pproc_index)
{
	int8_t job_index = -1;
	int8_t proc_index = -1;
	uint8_t high_cnt = 0;
	uint8_t i = 0;
	uint64_t timestamp = 0;
	vppu_context_t *handle = vppu_get_context();

	if (mod_cnt > JOB_NUM) {
		d_printk(DBG_INF_ERR, "vppu_getindex_needrun fail: mod_cnt %d\n", mod_cnt);
		return;
	}
	for (i = 0; i < mod_cnt; i++) {
		job_index = mod_index[i].job_index;
		proc_index = mod_index[i].proc_index;
		if ((job_index < 0) || (job_index >= JOB_NUM) ||
			(proc_index < 0) || (proc_index >= PROC_NUM)) {
			d_printk(DBG_INF_ERR, "vppu_getindex_needrun fail: job_index %d, proc_index %d\n", job_index, proc_index);
			return;
		}
		if (handle->jobset[job_index].job_priority == PRIORITY_HIGH) {
			if (high_cnt >= JOB_NUM) {
				d_printk(DBG_INF_ERR, "vppu_getindex_needrun fail: high_cnt %d\n", high_cnt);
				return;
			}
			high_index[high_cnt].job_index = job_index;
			high_index[high_cnt].proc_index = proc_index;
			high_cnt++;
		}
	}
	d_printk(DBG_INF_DEBUG2, "vppu_getindex_needrun: high_cnt %d\n", high_cnt);
	if (high_cnt != 0) {
		job_index = high_index[0].job_index;
		proc_index = high_index[0].proc_index;
		if ((job_index < 0) || (job_index >= JOB_NUM) ||
			(proc_index < 0) || (proc_index >= PROC_NUM)) {
			d_printk(DBG_INF_ERR, "vppu_getindex_needrun fail: job_index %d, proc_index %d\n", job_index, proc_index);
			return;
		}
		timestamp = handle->jobset[job_index].timestamp;
		if (high_cnt > JOB_NUM) {
			d_printk(DBG_INF_ERR, "vppu_getindex_needrun fail: high_cnt %d\n", high_cnt);
			return;
		}
		for (i = 0; i < high_cnt; i++) {
			if ((job_index < 0) || (job_index >= JOB_NUM) ||
				(proc_index < 0) || (proc_index >= PROC_NUM)) {
				d_printk(DBG_INF_ERR, "vppu_getindex_needrun fail: job_index %d, proc_index %d\n", job_index, proc_index);
				return;
			}
			if (handle->jobset[job_index].timestamp <= timestamp) {
				timestamp = handle->jobset[job_index].timestamp;
				job_index = high_index[i].job_index;
				proc_index = high_index[i].proc_index;
			}
		}
	} else {
		job_index = mod_index[0].job_index;
		proc_index = mod_index[0].proc_index;
		if ((job_index < 0) || (job_index >= JOB_NUM) ||
			(proc_index < 0) || (proc_index >= PROC_NUM)) {
			d_printk(DBG_INF_ERR, "vppu_getindex_needrun fail: job_index %d, proc_index %d\n", job_index, proc_index);
			return;
		}
		timestamp = handle->jobset[job_index].timestamp;
		for (i = 0; i < mod_cnt; i++) {
			if ((job_index < 0) || (job_index >= JOB_NUM) ||
				(proc_index < 0) || (proc_index >= PROC_NUM)) {
				d_printk(DBG_INF_ERR, "vppu_getindex_needrun fail: job_index %d, proc_index %d\n", job_index, proc_index);
				return;
			}
			if (handle->jobset[job_index].timestamp <= timestamp) {
				timestamp = handle->jobset[job_index].timestamp;
				job_index = mod_index[i].job_index;
				proc_index = mod_index[i].proc_index;
			}
		}
	}
	*(int8_t *)pjob_index = job_index;
	*(int8_t *)pproc_index = proc_index;
	d_printk(DBG_INF_DEBUG2, "========vppu_getindex_needrun: job_index %d, proc_index %d\n", job_index, proc_index);

}

static void vppu_run_getindex(uint32_t modtype, int8_t *pjob_index, int8_t *pproc_index)
{
	uint8_t ready_cnt = 0;
	uint8_t mod_cnt = 0;

	if ((pjob_index == NULL) || (pproc_index == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_run_getindex fail: pjob_index %p, pproc_index %p !\n",
			pjob_index, pproc_index);
		return;
	}

	d_printk(DBG_INF_DEBUG2, "vppu_run_getindex\n");
	*(int8_t *)pjob_index = -1;
	*(int8_t *)pproc_index = -1;

	vppu_getindex_ready(&ready_cnt);
	if (ready_cnt == 0) {
		return;
	}
	vppu_getindex_module(modtype, &mod_cnt, ready_cnt);
	if (mod_cnt == 0) {
		return;
	}
	vppu_getindex_needrun(mod_cnt, pjob_index, pproc_index);

	//complete(&handle->proc_run);
}

static void vppu_ch0_set_buffer(uint8_t *need_run)
{
	uint32_t baseaddr = 0;
	uint32_t cmdptr = 0;
	uint8_t cmd_num = 0;
	uint8_t module_ch0_set = 0;
	uint8_t i = 0;
	int8_t job_index = -1;
	int8_t proc_index = -1;
	int8_t cur_job_index = -1;
	int8_t cur_proc_index = -1;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (need_run == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_ch0_set_buffer fail: handle %p, need_run %p !\n", handle, need_run);
		return;
	}

	//d_printk(DBG_INF_DEBUG2, "vppu_ch0_set_buffer !\n");
	vppu_run_getindex(MODULE_VPPU_CH0, &job_index, &proc_index);
	spin_lock_bh(&handle->vppu_ch0_lock);
	if ((job_index >= 0) && (job_index < JOB_NUM) &&
		(proc_index >= 0) && (proc_index < PROC_NUM)) {
		module_ch0_set = 1;
		cur_job_index = handle->vppu_ch0_info_cur.job_index;
		cur_proc_index = handle->vppu_ch0_info_cur.proc_index;
		if ((cur_job_index == job_index) && (cur_proc_index == proc_index)) {
			if (handle->jobset[job_index].procset[proc_index].setpara_flag == 1) {
				module_ch0_set = 0;
			}
		}
		if (module_ch0_set == 1) {
			handle->vppu_ch0_info_cur.job_index = job_index;
			handle->vppu_ch0_info_cur.proc_index = proc_index;
			if (handle->vppu_ch0_baseaddr == handle->baseaddr.ch0addr0_phy) {
				handle->vppu_ch0_info_cur.baseaddr_vir = handle->baseaddr.ch0addr1_vir;
				handle->vppu_ch0_info_cur.baseaddr_phy = handle->baseaddr.ch0addr1_phy;
			} else {
				handle->vppu_ch0_info_cur.baseaddr_vir = handle->baseaddr.ch0addr0_vir;
				handle->vppu_ch0_info_cur.baseaddr_phy = handle->baseaddr.ch0addr0_phy;
			}
			handle->vppu_ch0_ready_start = 0;
		}
		*need_run = 1;
	}
	spin_unlock_bh(&handle->vppu_ch0_lock);
	if (module_ch0_set == 1) {
		if ((job_index < 0) || (job_index >= JOB_NUM) ||
			(proc_index < 0) || (proc_index >= PROC_NUM)) {
			d_printk(DBG_INF_ERR, "#### vppu_ch0_set_buffer fail: job_index %d, proc_index %d\n", job_index, proc_index);
			return;
		}
		d_printk(DBG_INF_DEBUG1, "========vppu_ch0_set_buffer: job_id 0x%x, job_index %d, proc_index %d, baseaddr 0x%x\n",
			handle->jobset[job_index].job_id, job_index, proc_index, handle->vppu_ch0_info_cur.baseaddr_phy);
		cmd_num = handle->jobset[job_index].procset[proc_index].cmd_num;
		if (cmd_num > CMD_NUM) {
			d_printk(DBG_INF_ERR, "vppu_ch0_set_buffer fail: cmd_num %d\n", cmd_num);
			return;
		}
		for (i = 0; i < cmd_num; i++) {
			cmdptr = handle->jobset[job_index].procset[proc_index].cmdptr[i];
			baseaddr = handle->vppu_ch0_info_cur.baseaddr_vir + i * VPPU_CMD_CHN0_CMDOFFSET;
			vppu_set_ch0_param((void *)cmdptr, baseaddr, 1);
		}
		handle->jobset[job_index].procset[proc_index].setpara_flag = 1;
		handle->vppu_ch0_ready_start = 1;
	}

}

static void vppu_ch1_set_buffer(uint8_t *need_run)
{
	uint32_t baseaddr = 0;
	uint32_t cmdptr = 0;
	uint8_t cmd_num = 0;
	uint8_t module_ch1_set = 0;
	uint8_t i = 0;
	int8_t job_index = -1;
	int8_t proc_index = -1;
	int8_t cur_job_index = -1;
	int8_t cur_proc_index = -1;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (need_run == NULL)) {
		d_printk(DBG_INF_ERR, "vppu_ch1_set_buffer fail: handle %p, need_run %p !\n", handle, need_run);
		return;
	}

	//d_printk(DBG_INF_DEBUG2, "vppu_ch1_set_buffer !\n");
	vppu_run_getindex(MODULE_VPPU_CH1, &job_index, &proc_index);
	spin_lock_bh(&handle->vppu_ch1_lock);
	if ((job_index >= 0) && (job_index < JOB_NUM) &&
		(proc_index >= 0) && (proc_index < PROC_NUM)) {
		module_ch1_set = 1;
		cur_job_index = handle->vppu_ch1_info_cur.job_index;
		cur_proc_index = handle->vppu_ch1_info_cur.proc_index;
		if ((cur_job_index == job_index) && (cur_proc_index == proc_index)) {
			if (handle->jobset[job_index].procset[proc_index].setpara_flag == 1) {
				module_ch1_set = 0;
			}
		}
		if (module_ch1_set == 1) {
			handle->vppu_ch1_info_cur.job_index = job_index;
			handle->vppu_ch1_info_cur.proc_index = proc_index;
			if (handle->vppu_ch1_baseaddr == handle->baseaddr.ch1addr0_phy) {
				handle->vppu_ch1_info_cur.baseaddr_vir = handle->baseaddr.ch1addr1_vir;
				handle->vppu_ch1_info_cur.baseaddr_phy = handle->baseaddr.ch1addr1_phy;
			} else {
				handle->vppu_ch1_info_cur.baseaddr_vir = handle->baseaddr.ch1addr0_vir;
				handle->vppu_ch1_info_cur.baseaddr_phy = handle->baseaddr.ch1addr0_phy;
			}
			handle->vppu_ch1_ready_start = 0;
		}
		*need_run = 1;
	}
	spin_unlock_bh(&handle->vppu_ch1_lock);
	if (module_ch1_set == 1) {
		if ((job_index < 0) || (job_index >= JOB_NUM) ||
			(proc_index < 0) || (proc_index >= PROC_NUM)) {
			d_printk(DBG_INF_ERR, "#### vppu_ch1_set_buffer fail: job_index %d, proc_index %d\n", job_index, proc_index);
			return;
		}
		d_printk(DBG_INF_DEBUG1, "========vppu_ch1_set_buffer: job_id 0x%x, job_index %d, proc_index %d, baseaddr 0x%x\n",
			handle->jobset[job_index].job_id, job_index, proc_index, handle->vppu_ch1_info_cur.baseaddr_phy);
		cmd_num = handle->jobset[job_index].procset[proc_index].cmd_num;
		if (cmd_num > CMD_NUM) {
			d_printk(DBG_INF_ERR, "vppu_ch1_set_buffer fail: cmd_num %d\n", cmd_num);
			return;
		}
		for (i = 0; i < cmd_num; i++) {
			cmdptr = handle->jobset[job_index].procset[proc_index].cmdptr[i];
			baseaddr = handle->vppu_ch1_info_cur.baseaddr_vir + i * VPPU_CMD_CHN1_CMDOFFSET;
			vppu_set_ch1_param((void *)cmdptr, baseaddr, 1);
		}
		handle->jobset[job_index].procset[proc_index].setpara_flag = 1;
		handle->vppu_ch1_ready_start = 1;
	}

}

static void vdma_set_buffer(uint8_t *need_run)
{
	uint32_t cmdptr = 0;
	uint8_t is_uv = 0;
	uint8_t module_vdma_set = 0;
	int8_t job_index = -1;
	int8_t proc_index = -1;
	int8_t cur_job_index = -1;
	int8_t cur_proc_index = -1;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (need_run == NULL)) {
		d_printk(DBG_INF_ERR, "vdma_set_buffer fail: handle %p, need_run %p !\n", handle, need_run);
		return;
	}

	//d_printk(DBG_INF_DEBUG2, "vdma_set_buffer !\n");
	vppu_run_getindex(MODULE_VDMA, &job_index, &proc_index);
	spin_lock_bh(&handle->vdma_lock);
	if ((job_index >= 0) && (job_index < JOB_NUM) &&
		(proc_index >= 0) && (proc_index < PROC_NUM)) {
		module_vdma_set = 1;
		cur_job_index = handle->vdma_info_cur.job_index;
		cur_proc_index = handle->vdma_info_cur.proc_index;
		if ((cur_job_index == job_index) && (cur_proc_index == proc_index)) {
			if (handle->jobset[job_index].procset[proc_index].setpara_flag == 1) {
				module_vdma_set = 0;
			}
		}
		if (module_vdma_set == 1) {
			handle->vdma_info_cur.job_index = job_index;
			handle->vdma_info_cur.proc_index = proc_index;
			if (handle->vdma_baseaddr == handle->baseaddr.vdmaaddr0) {
				handle->vdma_info_cur.baseaddr_vir = handle->baseaddr.vdmaaddr1;
			} else {
				handle->vdma_info_cur.baseaddr_vir = handle->baseaddr.vdmaaddr0;
			}
			handle->vdma_ready_start = 0;
		}
		*need_run = 1;
	}
	spin_unlock_bh(&handle->vdma_lock);
	if (module_vdma_set == 1) {
		if ((job_index < 0) || (job_index >= JOB_NUM) ||
			(proc_index < 0) || (proc_index >= PROC_NUM)) {
			d_printk(DBG_INF_ERR, "#### vdma_set_buffer fail: job_index %d, proc_index %d\n", job_index, proc_index);
			return;
		}
		d_printk(DBG_INF_DEBUG1, "========vdma_set_buffer: job_id 0x%x, job_index %d, proc_index %d, baseaddr_vir 0x%x\n",
			handle->jobset[job_index].job_id, job_index, proc_index, handle->vdma_info_cur.baseaddr_vir);
		cmdptr = handle->jobset[job_index].procset[proc_index].cmdptr[0];
		is_uv = handle->jobset[job_index].procset[proc_index].is_uv;
		vdma_set_param((void *)cmdptr, handle->vdma_info_cur.baseaddr_vir, is_uv);
		handle->jobset[job_index].procset[proc_index].setpara_flag = 1;
		handle->vdma_ready_start = 1;
	}

}

static void vppu_set_to_buffer(void)
{
	uint8_t count = 0;
	uint8_t i = 0;
	uint8_t need_run = 0;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_set_to_buffer fail: handle %p !\n", handle);
		return;
	}

	//d_printk(DBG_INF_DEBUG2, "vppu_set_to_buffer !\n");
	vppu_ch0_set_buffer(&need_run);
	vppu_ch1_set_buffer(&need_run);
	vdma_set_buffer(&need_run);

	//d_printk(DBG_INF_DEBUG2, "vppu_set_to_buffer: is need_run %d !\n", need_run);
	if (need_run == 0) {
		for (i = 0; i < JOB_NUM; i++) {
			if ((handle->jobset[i].job_status == JOB_STATUS_PREPARING) ||
				(handle->jobset[i].job_status == JOB_STATUS_READY) ||
				(handle->jobset[i].job_status == JOB_STATUS_RUNNING)) {
				count++;
			}
		}
		if (count == 0) {
			handle->start_run = 0;
			d_printk(DBG_INF_DEBUG2, "======== No jobs were found to be processed ! ========\n");
		}
	}
}

static void vppu_ch0_proc_start(void)
{
	uint32_t baseaddr = 0;
	uint32_t cmdptr = 0;
	uint8_t cmd_num = 0;
	uint8_t run_start = 0;
	int8_t job_index = -1;
	int8_t proc_index = -1;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_ch0_proc_start fail: handle %p !\n", handle);
		return;
	}

	spin_lock_bh(&handle->vppu_ch0_lock);
	job_index = handle->vppu_ch0_info_cur.job_index;
	proc_index = handle->vppu_ch0_info_cur.proc_index;
	if ((job_index < 0) || (job_index >= JOB_NUM) ||
		(proc_index < 0) || (proc_index >= PROC_NUM)) {
		d_printk(DBG_INF_ERR, "vppu_ch0_proc_start fail: job_index %d, proc_index %d\n", job_index, proc_index);
		goto exit;
	}
	baseaddr = handle->vppu_ch0_info_cur.baseaddr_phy;
	if ((handle->vppu_ch0_ready_start == 1) && (handle->vppu_ch0_work_status == 0)) {
		run_start = 1;
		if (proc_index > 0) {
			if (handle->jobset[job_index].procset[proc_index - 1].proc_status == PROC_STATUS_RUNNING) {
				run_start = 0;
			}
		}
		if (run_start == 1) {
			handle->vppu_ch0_ready_start = 0;
			handle->vppu_ch0_work_status = 1;
			handle->vppu_ch0_baseaddr = baseaddr;
		}
	}
	spin_unlock_bh(&handle->vppu_ch0_lock);
	d_printk(DBG_INF_DEBUG1, "========vppu_ch0_proc_start: job_id 0x%x, job_index %d, proc_index %d, baseaddr 0x%x, ch0_ready %d, ch0_work %d, run_start %d\n",
		handle->jobset[job_index].job_id, job_index, proc_index, baseaddr, handle->vppu_ch0_ready_start, handle->vppu_ch0_work_status, run_start);
	if (run_start == 1) {
		udelay(100);
		handle->vppu_ch0_run_index.job_index = job_index;
		handle->vppu_ch0_run_index.proc_index = proc_index;
		handle->jobset[job_index].job_status = JOB_STATUS_RUNNING;
		handle->jobset[job_index].procset[proc_index].proc_status = PROC_STATUS_RUNNING;
		cmdptr = handle->jobset[job_index].procset[proc_index].cmdptr[0];
		cmd_num = handle->jobset[job_index].procset[proc_index].cmd_num;
		vppu_set_ch0_param((void *)cmdptr, 0, 0);
		vppu_proc(0, cmd_num, baseaddr);
	}
	return;

exit:
	spin_unlock_bh(&handle->vppu_ch0_lock);
	return;
}

static void vppu_ch1_proc_start(void)
{
	uint32_t baseaddr = 0;
	uint32_t cmdptr = 0;
	uint8_t cmd_num = 0;
	uint8_t run_start = 0;
	int8_t job_index = -1;
	int8_t proc_index = -1;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_ch1_proc_start fail: handle %p !\n", handle);
		return;
	}

	spin_lock_bh(&handle->vppu_ch1_lock);
	job_index = handle->vppu_ch1_info_cur.job_index;
	proc_index = handle->vppu_ch1_info_cur.proc_index;
	if ((job_index < 0) || (job_index >= JOB_NUM) ||
		(proc_index < 0) || (proc_index >= PROC_NUM)) {
		d_printk(DBG_INF_ERR, "vppu_ch1_proc_start fail: job_index %d, proc_index %d\n", job_index, proc_index);
		goto exit;
	}
	baseaddr = handle->vppu_ch1_info_cur.baseaddr_phy;
	if ((handle->vppu_ch1_ready_start == 1) && (handle->vppu_ch1_work_status == 0)) {
		run_start = 1;
		if (proc_index > 0) {
			if (handle->jobset[job_index].procset[proc_index - 1].proc_status == PROC_STATUS_RUNNING) {
				run_start = 0;
			}
		}
		if (run_start == 1) {
			handle->vppu_ch1_ready_start = 0;
			handle->vppu_ch1_work_status = 1;
			handle->vppu_ch1_baseaddr = baseaddr;
		}
	}
	spin_unlock_bh(&handle->vppu_ch1_lock);
	d_printk(DBG_INF_DEBUG1, "========vppu_ch1_proc_start: job_id 0x%x, job_index %d, proc_index %d, baseaddr 0x%x, ch1_ready %d, ch1_work %d, run_start %d\n",
		handle->jobset[job_index].job_id, job_index, proc_index, baseaddr, handle->vppu_ch1_ready_start, handle->vppu_ch1_work_status, run_start);
	if (run_start == 1) {
		//udelay(100);
		handle->vppu_ch1_run_index.job_index = job_index;
		handle->vppu_ch1_run_index.proc_index = proc_index;
		handle->jobset[job_index].job_status = JOB_STATUS_RUNNING;
		handle->jobset[job_index].procset[proc_index].proc_status = PROC_STATUS_RUNNING;
		cmdptr = handle->jobset[job_index].procset[proc_index].cmdptr[0];
		cmd_num = handle->jobset[job_index].procset[proc_index].cmd_num;
		vppu_set_ch1_param((void *)cmdptr, 0, 0);
		vppu_proc(1, cmd_num, baseaddr);
	}
	return;

exit:
	spin_unlock_bh(&handle->vppu_ch1_lock);
	return;
}

static void vdma_proc_start(void)
{
	uint32_t baseaddr = 0;
	uint8_t run_start = 0;
	int8_t job_index = -1;
	int8_t proc_index = -1;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vdma_proc_start fail: handle %p !\n", handle);
		return;
	}

	spin_lock_bh(&handle->vdma_lock);
	job_index = handle->vdma_info_cur.job_index;
	proc_index = handle->vdma_info_cur.proc_index;
	if ((job_index < 0) || (job_index >= JOB_NUM) ||
		(proc_index < 0) || (proc_index >= PROC_NUM)) {
		d_printk(DBG_INF_ERR, "vdma_proc_start fail: job_index %d, proc_index %d\n", job_index, proc_index);
		goto exit;
	}
	baseaddr = handle->vdma_info_cur.baseaddr_vir;
	if ((handle->vdma_ready_start == 1) && (handle->vdma_work_status == 0)) {
		run_start = 1;
		if (proc_index > 0) {
			if (handle->jobset[job_index].procset[proc_index - 1].proc_status == PROC_STATUS_RUNNING) {
				run_start = 0;
			}
		}
		if (run_start == 1) {
			handle->vdma_ready_start = 0;
			handle->vdma_work_status = 1;
			handle->vdma_baseaddr = baseaddr;
		}
	}
	spin_unlock_bh(&handle->vdma_lock);
	d_printk(DBG_INF_DEBUG1, "========vdma_proc_start: job_id 0x%x, job_index %d, proc_index %d, baseaddr 0x%x, vdma_ready %d, vdma_work %d, run_start %d\n",
		handle->jobset[job_index].job_id, job_index, proc_index, baseaddr, handle->vdma_ready_start, handle->vdma_work_status, run_start);
	if (run_start == 1) {
		//udelay(100);
		handle->vdma_run_index.job_index = job_index;
		handle->vdma_run_index.proc_index = proc_index;
		handle->jobset[job_index].job_status = JOB_STATUS_RUNNING;
		handle->jobset[job_index].procset[proc_index].proc_status = PROC_STATUS_RUNNING;
		vdma_proc(baseaddr);
	}
	return;

exit:
	spin_unlock_bh(&handle->vdma_lock);
	return;
}

static void vppu_run_proc_start(void)
{
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_run_proc_start fail: handle %p !\n", handle);
		return;
	}

	if (handle->start_run == 0) {
		d_printk(DBG_INF_DEBUG2, "========vppu_run_proc_start: start_run %d\n", handle->start_run);
		vppu_set_to_buffer();
		handle->start_run = 1;
	}

	if (handle->vppu_ch0_ready_start == 1)
		vppu_ch0_proc_start();
	if (handle->vppu_ch1_ready_start == 1)
		vppu_ch1_proc_start();
	if (handle->vdma_ready_start == 1)
		vdma_proc_start();

	vppu_set_to_buffer();
}

static void vppu_run_proc(void)
{
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		d_printk(DBG_INF_ERR, "vppu_run_proc fail: handle %p !\n", handle);
		return;
	}

	vppu_run_proc_cfg();
	vppu_run_proc_pre();
	vppu_run_proc_start();
}

static int vppu_baseaddr_init(void)
{
	int rtn = VPPU_SUCCESS;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		printk("vppu_baseaddr_init fail: handle %p !\n", handle);
		return -1;
	}
	if ((!handle->phyaddr) || (!handle->viraddr)) {
		printk("vppu_baseaddr_init fail: phyaddr 0x%x, viraddr 0x%x !\n", handle->phyaddr, handle->viraddr);
		return -1;
	}

	handle->baseaddr.ch0addr0_vir = handle->viraddr;
	handle->baseaddr.ch0addr0_phy = handle->phyaddr;
	handle->baseaddr.ch0addr1_vir = handle->viraddr + VPPU_CMD_CHN0_CMDOFFSET * CMD_NUM;
	handle->baseaddr.ch0addr1_phy = handle->phyaddr + VPPU_CMD_CHN0_CMDOFFSET * CMD_NUM;
	printk("vppu_baseaddr_init: ch0addr0_vir 0x%x, ch0addr0_phy 0x%x, ch0addr1_vir 0x%x, ch0addr1_phy 0x%x\n",
		handle->baseaddr.ch0addr0_vir, handle->baseaddr.ch0addr0_phy, handle->baseaddr.ch0addr1_vir, handle->baseaddr.ch0addr1_phy);

	handle->baseaddr.ch1addr0_vir = handle->viraddr + VPPU_CMD_CHN0_CMDOFFSET * CMD_NUM * 2;
	handle->baseaddr.ch1addr0_phy = handle->phyaddr + VPPU_CMD_CHN0_CMDOFFSET * CMD_NUM * 2;
	handle->baseaddr.ch1addr1_vir = handle->viraddr + VPPU_CMD_CHN0_CMDOFFSET * CMD_NUM * 2
		+ VPPU_CMD_CHN1_CMDOFFSET * CMD_NUM;
	handle->baseaddr.ch1addr1_phy = handle->phyaddr + VPPU_CMD_CHN0_CMDOFFSET * CMD_NUM * 2
		+ VPPU_CMD_CHN1_CMDOFFSET * CMD_NUM;
	printk("vppu_baseaddr_init: ch1addr0_vir 0x%x, ch1addr0_phy 0x%x, ch1addr1_vir 0x%x, ch1addr1_phy 0x%x\n",
		handle->baseaddr.ch1addr0_vir, handle->baseaddr.ch1addr0_phy, handle->baseaddr.ch1addr1_vir, handle->baseaddr.ch1addr1_phy);

	handle->baseaddr.vdmaaddr0 = handle->viraddr + VPPU_CMD_CHN0_CMDOFFSET * CMD_NUM * 2
		+ VPPU_CMD_CHN1_CMDOFFSET * CMD_NUM * 2;
	handle->baseaddr.vdmaaddr1 = handle->viraddr + VPPU_CMD_CHN0_CMDOFFSET * CMD_NUM * 2
		+ VPPU_CMD_CHN1_CMDOFFSET * CMD_NUM * 2 + VDMA_MEM_OFFSET * 2;
	printk("vppu_baseaddr_init: vdmaaddr0 0x%x, vdmaaddr1 0x%x\n", handle->baseaddr.vdmaaddr0, handle->baseaddr.vdmaaddr1);

	return rtn;
}

/**************** vppu system func ****************/
static void vppu_ch0_tasklet(unsigned long data)
{
	uint32_t baseaddr = 0;
	uint32_t cmdptr = 0;
	uint8_t cmd_num = 0;
	uint8_t run_start = 0;
	int8_t job_index = -1;
	int8_t proc_index = -1;
	index_info_t run_index = {-1, -1};
	vppu_tasklet_info_t *tasklet_info = (vppu_tasklet_info_t *)data;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (tasklet_info == NULL)) {
		printk("vppu_ch0_tasklet fail: handle %p, tasklet_info %p !\n", handle, tasklet_info);
		return;
	}

	spin_lock_bh(&handle->vppu_ch0_lock);
	handle->vppu_ch0_work_status = 0;
	run_index.job_index = handle->vppu_ch0_run_index.job_index;
	run_index.proc_index = handle->vppu_ch0_run_index.proc_index;
	if ((run_index.job_index >= 0) && (run_index.job_index < JOB_NUM) &&
		(run_index.proc_index >= 0) && (run_index.proc_index < PROC_NUM))
		handle->jobset[run_index.job_index].procset[run_index.proc_index].proc_status = PROC_STATUS_DONE;
	job_index = handle->vppu_ch0_info_cur.job_index;
	proc_index = handle->vppu_ch0_info_cur.proc_index;
	if ((job_index < 0) || (job_index >= JOB_NUM) ||
		(proc_index < 0) || (proc_index >= PROC_NUM)) {
		d_printk(DBG_INF_ERR, "vppu_ch0_tasklet fail: job_index %d, proc_index %d\n", job_index, proc_index);
		goto exit;
	}
	baseaddr = handle->vppu_ch0_info_cur.baseaddr_phy;
	if (0/*handle->vppu_ch0_ready_start == 1*/) {
		run_start = 1;
		if (proc_index > 0) {
			if (handle->jobset[job_index].procset[proc_index - 1].proc_status == PROC_STATUS_RUNNING) {
				run_start = 0;
			}
		}
		if (run_start == 1) {
			handle->vppu_ch0_ready_start = 0;
			handle->vppu_ch0_work_status = 1;
			handle->vppu_ch0_baseaddr = baseaddr;
		}
	}
	spin_unlock_bh(&handle->vppu_ch0_lock);
	d_printk(DBG_INF_DEBUG1, "========vppu_ch0_tasklet: run_index[%d, %d], cur_index[%d, %d], baseaddr 0x%x, ch0_ready %d, ch0_work %d, run_start %d\n",
		run_index.job_index, run_index.proc_index, job_index, proc_index, baseaddr, handle->vppu_ch0_ready_start, handle->vppu_ch0_work_status, run_start);
	if (run_start == 1) {
		handle->vppu_ch0_run_index.job_index = job_index;
		handle->vppu_ch0_run_index.proc_index = proc_index;
		handle->jobset[job_index].job_status = JOB_STATUS_RUNNING;
		handle->jobset[job_index].procset[proc_index].proc_status = PROC_STATUS_RUNNING;
		cmdptr = handle->jobset[job_index].procset[proc_index].cmdptr[0];
		cmd_num = handle->jobset[job_index].procset[proc_index].cmd_num;
		vppu_set_ch0_param((void *)cmdptr, 0, 0);
		vppu_proc(0, cmd_num, baseaddr);
	}
	vppu_job_priority_ctrl();
	complete(&handle->proc_run);
	return;

exit:
	complete(&handle->proc_run);
	spin_unlock_bh(&handle->vppu_ch0_lock);
	return;
}

static void vppu_ch1_tasklet(unsigned long data)
{
	uint32_t baseaddr = 0;
	uint32_t cmdptr = 0;
	uint8_t cmd_num = 0;
	uint8_t run_start = 0;
	int8_t job_index = -1;
	int8_t proc_index = -1;
	index_info_t run_index = {-1, -1};
	vppu_tasklet_info_t *tasklet_info = (vppu_tasklet_info_t *)data;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (tasklet_info == NULL)) {
		printk("vppu_ch1_tasklet fail: handle %p, tasklet_info %p !\n", handle, tasklet_info);
		return;
	}

	spin_lock_bh(&handle->vppu_ch1_lock);
	handle->vppu_ch1_work_status = 0;
	run_index.job_index = handle->vppu_ch1_run_index.job_index;
	run_index.proc_index = handle->vppu_ch1_run_index.proc_index;
	if ((run_index.job_index >= 0) && (run_index.job_index < JOB_NUM) &&
		(run_index.proc_index >= 0) && (run_index.proc_index < PROC_NUM))
		handle->jobset[run_index.job_index].procset[run_index.proc_index].proc_status = PROC_STATUS_DONE;
	job_index = handle->vppu_ch1_info_cur.job_index;
	proc_index = handle->vppu_ch1_info_cur.proc_index;
	if ((job_index < 0) || (job_index >= JOB_NUM) ||
		(proc_index < 0) || (proc_index >= PROC_NUM)) {
		d_printk(DBG_INF_ERR, "vppu_ch1_tasklet fail: job_index %d, proc_index %d\n", job_index, proc_index);
		goto exit;
	}
	baseaddr = handle->vppu_ch1_info_cur.baseaddr_phy;
	if (0/*handle->vppu_ch1_ready_start == 1*/) {
		run_start = 1;
		if (proc_index > 0) {
			if (handle->jobset[job_index].procset[proc_index - 1].proc_status == PROC_STATUS_RUNNING) {
				run_start = 0;
			}
		}
		if (run_start == 1) {
			handle->vppu_ch1_ready_start = 0;
			handle->vppu_ch1_work_status = 1;
			handle->vppu_ch1_baseaddr = baseaddr;
		}
	}
	spin_unlock_bh(&handle->vppu_ch1_lock);
	d_printk(DBG_INF_DEBUG1, "========vppu_ch1_tasklet: run_index[%d, %d], cur_index[%d, %d], baseaddr 0x%x, ch1_ready %d, ch1_work %d, run_start %d\n",
		run_index.job_index, run_index.proc_index, job_index, proc_index, baseaddr, handle->vppu_ch1_ready_start, handle->vppu_ch1_work_status, run_start);
	if (run_start == 1) {
		handle->vppu_ch1_run_index.job_index = job_index;
		handle->vppu_ch1_run_index.proc_index = proc_index;
		handle->jobset[job_index].job_status = JOB_STATUS_RUNNING;
		handle->jobset[job_index].procset[proc_index].proc_status = PROC_STATUS_RUNNING;
		cmdptr = handle->jobset[job_index].procset[proc_index].cmdptr[0];
		cmd_num = handle->jobset[job_index].procset[proc_index].cmd_num;
		vppu_set_ch1_param((void *)cmdptr, 0, 0);
		vppu_proc(1, cmd_num, baseaddr);
	}
	vppu_job_priority_ctrl();
	complete(&handle->proc_run);
	return;

exit:
	complete(&handle->proc_run);
	spin_unlock_bh(&handle->vppu_ch1_lock);
	return;
}

static void vdma_tasklet(unsigned long data)
{
	uint32_t baseaddr = 0;
	uint8_t run_start = 0;
	int8_t job_index = -1;
	int8_t proc_index = -1;
	index_info_t run_index = {-1, -1};
	vppu_tasklet_info_t *tasklet_info = (vppu_tasklet_info_t *)data;
	vppu_context_t *handle = vppu_get_context();

	if ((handle == NULL) || (tasklet_info == NULL)) {
		printk("vdma_tasklet fail: handle %p, tasklet_info %p !\n", handle, tasklet_info);
		return;
	}

	spin_lock_bh(&handle->vdma_lock);
	handle->vdma_work_status = 0;
	run_index.job_index = handle->vdma_run_index.job_index;
	run_index.proc_index = handle->vdma_run_index.proc_index;
	if ((run_index.job_index >= 0) && (run_index.job_index < JOB_NUM) &&
		(run_index.proc_index >= 0) && (run_index.proc_index < PROC_NUM))
		handle->jobset[run_index.job_index].procset[run_index.proc_index].proc_status = PROC_STATUS_DONE;
	job_index = handle->vdma_info_cur.job_index;
	proc_index = handle->vdma_info_cur.proc_index;
	if ((job_index < 0) || (job_index >= JOB_NUM) ||
		(proc_index < 0) || (proc_index >= PROC_NUM)) {
		d_printk(DBG_INF_ERR, "vdma_tasklet fail: job_index %d, proc_index %d\n", job_index, proc_index);
		goto exit;
	}
	baseaddr = handle->vdma_info_cur.baseaddr_vir;
	if (0/*handle->vdma_ready_start == 1*/) {
		run_start = 1;
		if (proc_index > 0) {
			if (handle->jobset[job_index].procset[proc_index - 1].proc_status == PROC_STATUS_RUNNING) {
				run_start = 0;
			}
		}
		if (run_start == 1) {
			handle->vdma_ready_start = 0;
			handle->vdma_work_status = 1;
			handle->vdma_baseaddr = baseaddr;
		}
	}
	spin_unlock_bh(&handle->vdma_lock);
	d_printk(DBG_INF_DEBUG1, "========vdma_tasklet: run_index[%d, %d], cur_index[%d, %d], baseaddr 0x%x, vdma_ready %d, vdma_work %d, run_start %d\n",
		run_index.job_index, run_index.proc_index, job_index, proc_index, baseaddr, handle->vdma_ready_start, handle->vdma_work_status, run_start);
	if (run_start == 1) {
		handle->vdma_run_index.job_index = job_index;
		handle->vdma_run_index.proc_index = proc_index;
		handle->jobset[job_index].job_status = JOB_STATUS_RUNNING;
		handle->jobset[job_index].procset[proc_index].proc_status = PROC_STATUS_RUNNING;
		vdma_proc(baseaddr);
	}
	vppu_job_priority_ctrl();
	complete(&handle->proc_run);
	return;

exit:
	complete(&handle->proc_run);
	spin_unlock_bh(&handle->vdma_lock);
	return;
}

static void vppu_init_tasklet(void)
{
	vppu_tasklet_info_t *tasklet = NULL;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		printk("vppu_init_tasklet fail: handle %p !\n", handle);
		return;
	}

	tasklet = &handle->vppu_tasklet;
	if (tasklet->tasklet_inited == 0) {
		tasklet->tasklet_inited = 1;
		tasklet_init(&tasklet->tasklet[0], vppu_ch0_tasklet, (unsigned long)tasklet);
		tasklet_init(&tasklet->tasklet[1], vppu_ch1_tasklet, (unsigned long)tasklet);
		tasklet_init(&tasklet->tasklet[2], vdma_tasklet, (unsigned long)tasklet);
	}
}

static void vppu_remove_tasklet(void)
{
	vppu_tasklet_info_t *tasklet = NULL;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		printk("vppu_remove_tasklet fail: handle %p !\n", handle);
		return;
	}

	tasklet = &handle->vppu_tasklet;
	if (tasklet->tasklet_inited == 1) {
		tasklet->tasklet_inited = 0;
		tasklet_kill(&tasklet->tasklet[0]);
		tasklet_kill(&tasklet->tasklet[1]);
		tasklet_kill(&tasklet->tasklet[2]);
	}
}

irqreturn_t vppu_ch0_irq_handler(int irq, void *priv)
{
	int irqs = 0;
	uint8_t chn_id = 0;
	vppu_context_t *handle = vppu_get_context();

	irqs = vppu_int_status(chn_id);
	if (irqs & 0xE) {
		printk("vppu_ch0_irq_handler fail: irqs 0x%x !\n", irqs);
	}
	vppu_int_clr(chn_id);

	if (handle != NULL) {
		tasklet_schedule(&handle->vppu_tasklet.tasklet[0]);
	}

	return IRQ_HANDLED;
}

irqreturn_t vppu_ch1_irq_handler(int irq, void *priv)
{
	int irqs = 0;
	uint8_t chn_id = 1;
	vppu_context_t *handle = vppu_get_context();

	irqs = vppu_int_status(chn_id);
	if (irqs & 0x6) {
		printk("vppu_ch1_irq_handler fail: irqs 0x%x !\n", irqs);
	}
	vppu_int_clr(chn_id);

	if (handle != NULL) {
		tasklet_schedule(&handle->vppu_tasklet.tasklet[1]);
	}

	return IRQ_HANDLED;
}

irqreturn_t vdma_irq_handler(int irq, void *priv)
{
	int irqs = 0;
	vppu_context_t *handle = vppu_get_context();

	irqs = vdma_int_status();
	vdma_int_clr();

	if (handle != NULL) {
		tasklet_schedule(&handle->vppu_tasklet.tasklet[2]);
	}

	return IRQ_HANDLED;
}

static int vppu_thread_loop(void *param)
{
	int rtn = 0;
	vppu_context_t *handle = (vppu_context_t *)param;

	if (handle == NULL) {
		printk("vppu_thread_loop fail: handle %p !\n", handle);
		return -1;
	}

	while (1) {
		//printk("======== vppu_thread_loop ========\n");
		if (wait_for_completion_interruptible(&handle->proc_run) == 0) {
			vppu_run_proc();
			if (handle->is_thread_stop) {
				printk("vppu thread loop stop\n");
				break;
			}
		}
	}
	handle->is_thread_stop = 0;

	return rtn;
}

static int vppu_create_thread(void)
{
	int rtn = VPPU_SUCCESS;
	char thread_name[20];
	vppu_context_t *handle = vppu_get_context();
	struct sched_param param;

	if (handle == NULL) {
		printk("vppu_create_thread fail: handle %p !\n", handle);
		return ERR_NULL_PTR;
	}

	memset((void *)thread_name, 0x00, sizeof(thread_name));
	handle->is_thread_stop = 0;
	sprintf(thread_name, "vppu_thread");
	handle->vppu_thread = kthread_run(vppu_thread_loop, handle, thread_name);
	if (IS_ERR(handle->vppu_thread)) {
		printk("fail to create vppu_thread !!\n");
		rtn = ERR_OPEN_FAILED;
		goto exit;
	}

	param.sched_priority = 75;
	sched_setscheduler(handle->vppu_thread, SCHED_RR, &param);

exit:
	return rtn;
}

static void vppu_stop_thread(void)
{
	int cnt = 0;
	uint8_t i = 0;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		printk("vppu_stop_thread fail: handle %p !\n", handle);
		return;
	}

	if (handle->vppu_thread) {
		for (i = 0; i < PROJECT_NUM; i++) {
			handle->reset_project[i] = 1;
		}
		handle->is_thread_stop = 1;
		complete(&handle->proc_run);
		if (handle->is_thread_stop != 0) {
			while (cnt < 500) {
				cnt++;
				if (handle->is_thread_stop == 0)
					break;
				msleep(1);
			}
		}
		handle->vppu_thread = NULL;
	}
}

/**************** vppu ioctl interface ****************/
void *vppu_create_handle(void)
{
	vppu_context_t *handle = NULL;

	handle = (vppu_context_t *)kmalloc(sizeof(*handle), GFP_KERNEL);
	if (NULL == handle) {
		printk("fail to malloc vppu_context !\n");
		return NULL;
	}
	printk("vppu_create_handle: ==== %p (0x%x) ====\n", handle, sizeof(*handle));
	memset((void *)handle, 0x00, sizeof(*handle));

	return (void *)handle;
}

void vppu_destroy_handle(void)
{
	vppu_context_t *handle = vppu_get_context();

	printk("vppu_destroy_handle\n");
	if (NULL != handle) {
		kfree(handle);
		handle = NULL;
	}
}

void vppu_set_context(vppu_context_t *vppu_context)
{
	g_vppu_context = vppu_context;
	printk("vppu_set_context: vppu_context %p !\n", vppu_context);
}

vppu_context_t *vppu_get_context(void)
{
	return (vppu_context_t *)g_vppu_context;
}

int vppu_init(void)
{
	int rtn = VPPU_SUCCESS;
	uint8_t i = 0;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		printk("vppu_init fail: handle %p !\n", handle);
		rtn = ERR_NULL_PTR;
		return rtn;
	}

	printk("vppu_init: init_cnt %d\n", handle->init_cnt);
	mutex_lock(&handle->vppu_mutex);
	handle->init_cnt++;
	if (handle->init_cnt == 1) {
		spin_lock_init(&handle->cmdlist_lock);
		spin_lock_init(&handle->vppu_ch0_lock);
		spin_lock_init(&handle->vppu_ch1_lock);
		spin_lock_init(&handle->vdma_lock);

		init_completion(&handle->proc_run);
		for (i = 0; i < JOB_NUM; i++) {
			init_completion(&handle->job_done[i]);
			init_completion(&handle->cancel_done[i]);
		}
		for (i = 0; i < PROJECT_NUM; i++) {
			init_completion(&handle->all_done[i]);
			init_completion(&handle->reset_done[i]);
		}

		INIT_LIST_HEAD(&handle->cmd_list);
		atomic_set(&handle->timeout_cnt, 0);
		atomic_set(&handle->restart_flag, 0);

		vppu_init_tasklet();

		rtn = vppu_baseaddr_init();
		if (rtn) {
			printk("fail to vppu_baseaddr_init !\n");
			rtn = ERR_NULL_PTR;
			goto exit;
		}

		rtn = vppu_create_thread();
		if (unlikely(rtn != 0)) {
			printk("fail to create vppu_thread !\n");
			vppu_stop_thread();
			rtn = ERR_OPEN_FAILED;
			goto exit;
		}

		vppu_clk_on();
		vdma_clk_on();
	}
	mutex_unlock(&handle->vppu_mutex);
	return rtn;

exit:
	mutex_unlock(&handle->vppu_mutex);
	return rtn;
}
EXPORT_SYMBOL(vppu_init);

int vppu_ioctl(vppu_cmd_e cmd, void *input, void *output)
{
	int rtn = VPPU_SUCCESS;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		printk("vppu_ioctl fail: handle %p !\n", handle);
		rtn = ERR_NULL_PTR;
		return rtn;
	}

	//printk("vppu_ioctl: cmd %d\n", cmd);
	switch (cmd) {
	case VPPU_CMD_IMG_PROC: {
		mutex_lock(&handle->vppu_mutex);
		rtn = vppu_cmd_to_list(cmd, input);
		if (rtn) {
			printk("vppu set param fail !\n");
			goto exit;
		}
		mutex_unlock(&handle->vppu_mutex);
		break;
	}
	case VPPU_CMD_G2D_PROC: {
		mutex_lock(&handle->vppu_mutex);
		rtn = g2d_cmd_tolist_cfg(cmd, input);
		if (rtn) {
			printk("g2d set param fail !\n");
			goto exit;
		}
		mutex_unlock(&handle->vppu_mutex);
		break;
	}
	case VPPU_CMD_DMA_PROC: {
		mutex_lock(&handle->vppu_mutex);
		rtn = vdma_cmd_to_list(cmd, input);
		if (rtn) {
			printk("vdma set param fail !\n");
			goto exit;
		}
		mutex_unlock(&handle->vppu_mutex);
		break;
	}
	case VPPU_CMD_START_PROC: {
		int8_t start_index = -1;
		mutex_lock(&handle->vppu_mutex);
		rtn = vppu_startproc_to_list(cmd, input, &start_index);
		if (rtn) {
			goto exit;
		}
		rtn = vppu_start_proc(input, &start_index);
		if (rtn) {
			goto cmd_exit;
		}
		break;
	}
	case VPPU_CMD_WAIT_FOR_DONE: {
		int8_t wait_index = -1;
		mutex_lock(&handle->vppu_mutex);
		rtn = vppu_waitdone_to_list(cmd, input, &wait_index);
		if (rtn) {
			goto exit;
		}
		rtn = vppu_wait_for_done(&wait_index);
		if (rtn) {
			goto cmd_exit;
		}
		break;
	}
	case VPPU_CMD_CANCEL_JOB: {
		int8_t cancel_index = -1;
		mutex_lock(&handle->vppu_mutex);
		rtn = vppu_cancel_to_list(cmd, input, &cancel_index);
		if (rtn) {
			goto exit;
		}
		rtn = vppu_cancel_job(input, &cancel_index);
		if (rtn) {
			goto cmd_exit;
		}
		break;
	}
	case VPPU_CMD_WAIT_ALL_DONE: {
		mutex_lock(&handle->vppu_mutex);
		rtn = vppu_waitall_to_list(cmd, input);
		if (rtn) {
			goto exit;
		}
		rtn = vppu_wait_all_done(input);
		if (rtn) {
			goto cmd_exit;
		}
		break;
	}
	case VPPU_CMD_RESET: {
		mutex_lock(&handle->vppu_mutex);
		rtn = vppu_reset_to_list(cmd, input);
		if (rtn) {
			goto exit;
		}
		rtn = vppu_reset_proc(input);
		if (rtn) {
			goto cmd_exit;
		}
		break;
	}
	default:
		printk("Not support vppu_cmd %d\n", cmd);
		break;
	}
	return rtn;

exit:
	mutex_unlock(&handle->vppu_mutex);
cmd_exit:
	return rtn;
}
EXPORT_SYMBOL(vppu_ioctl);

int vppu_deinit(void)
{
	int rtn = VPPU_SUCCESS;
	vppu_context_t *handle = vppu_get_context();

	if (handle == NULL) {
		printk("vppu_deinit fail: handle %p !\n", handle);
		rtn = ERR_NULL_PTR;
		goto exit;
	}

	printk("vppu_deinit: init_cnt %d\n", handle->init_cnt);
	mutex_lock(&handle->vppu_mutex);
	handle->init_cnt--;
	if (handle->init_cnt == 0) {
		vppu_remove_tasklet();
		vppu_stop_thread();
		vppu_clk_down();
		vdma_clk_down();
	}
	mutex_unlock(&handle->vppu_mutex);

exit:
	return rtn;
}
EXPORT_SYMBOL(vppu_deinit);

