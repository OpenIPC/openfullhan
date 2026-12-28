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
#include "vdma_drv.h"

#define VDMA_BEATS_BASE					1//1 2 4 8

typedef struct {
	uint32_t srcaddr;
	uint32_t dstaddr;
	uint32_t llp;
	uint32_t chnctrl;
	uint32_t transfersize;
	uint32_t srcdststride;
	uint32_t cmdptr;
	uint32_t workmode;
	uint32_t filldata;
} vdma_des_t;

static uint32_t vdma_cfg_read(uint16_t offset)
{
	uint32_t base = 0;
	vppu_context_t *cxt = vppu_get_context();

	if (cxt == NULL) {
		d_printk(DBG_INF_ERR, "vdma_cfg_read fail: cxt %p !\n", cxt);
		return 0;
	}
	base = cxt->vdma_apb_cfg_base;

	return readreg((base + offset));
}

static void vdma_cfg_write(uint16_t offset, uint32_t val)
{
	uint32_t base = 0;
	vppu_context_t *cxt = vppu_get_context();

	if (cxt == NULL) {
		d_printk(DBG_INF_ERR, "vdma_cfg_write fail: cxt %p !\n", cxt);
		return;
	}
	base = cxt->vdma_apb_cfg_base;

	#if VPPU_REG_CHECK
	d_printk(DBG_INF_INFO, "VDMA addr[0x%X] = 0x%08X\n", (base + offset), val);
	#endif
	writereg((base + offset), val);
}

uint32_t vdma_int_status(void)
{
	return vdma_cfg_read(VDMA_INT);
}

void vdma_int_clr(void)
{
	vdma_cfg_write(VDMA_TC_INT_CLR, 0xFF);
	vdma_cfg_write(VDMA_ERRWDTABT_INT_CLR, 0xFFFFFF);
}

static void vdma_set_filldata(uint32_t filldata)
{
	vdma_cfg_write(VDMA_WOVALUE, filldata);
}

static void vdma_2d_enable(uint8_t chn_id)
{
	uint32_t val = 0;
	uint16_t offset = 0;

	offset = VDMA_CHN_CTRL + VDMA_CHN_OFFSET * chn_id;
	val = vdma_cfg_read(offset);
	val |= BIT(15) | BIT(14);
	vdma_cfg_write(offset, val);
}

static void vdma_chn_enable(uint8_t chn_id)
{
	uint32_t val = 0;
	uint16_t offset = 0;

	offset = VDMA_CHN_CTRL + VDMA_CHN_OFFSET * chn_id;
	val = vdma_cfg_read(offset);
	val |= BIT(14)|BIT(15)|BIT(16);										// R 8, W 8, set 1
	//val |= BIT(14)|BIT(15)|BIT(16)|BIT(22)|BIT(25);					// R 16, W 16, set 2
	//val |= BIT(14)|BIT(15)|BIT(16)|BIT(23)|BIT(26);					// R 32, W 32, set 4
	//val |= BIT(14)|BIT(15)|BIT(16)|BIT(22)|BIT(23)|BIT(26);			// R 32, W 64, set 4
	//val |= BIT(14)|BIT(15)|BIT(16)|BIT(22)|BIT(23)|BIT(25)|BIT(26);	// R 64, W 64, set 8
	vdma_cfg_write(offset, val);
}

static void vdma_chn_woen(uint8_t chn_id, uint8_t enable)
{
	uint32_t val = 0;
	uint16_t offset = 0;

	offset = VDMA_CHN_CFG + VDMA_CHN_OFFSET * chn_id;
	val = vdma_cfg_read(offset);
	if (enable) {
		val |= BIT(30);
		vdma_cfg_write(offset, val);
	} else {
		val &= ~(BIT(30));
		vdma_cfg_write(offset, val);
	}
}

static void vdma_chn_desdata(uint8_t chn_id, vdma_des_t *desdata, uint8_t is_2d)
{
	uint16_t offset = 0;

	if (desdata == NULL) {
		d_printk(DBG_INF_ERR, "vdma_chn_desdata fail: desdata %p !\n", desdata);
		return;
	}

	d_printk(DBG_INF_DEBUG2, "vdma_chn_desdata: chn_id %d\n", chn_id);
	d_printk(DBG_INF_DEBUG2, "vdma_chn_desdata: srcaddr 0x%x, dstaddr 0x%x\n", desdata->srcaddr, desdata->dstaddr);
	d_printk(DBG_INF_DEBUG2, "vdma_chn_desdata: llp 0x%x\n", desdata->llp);
	d_printk(DBG_INF_DEBUG2, "vdma_chn_desdata: transfersize 0x%x, srcdststride 0x%x\n", desdata->transfersize, desdata->srcdststride);
	offset = VDMA_CHN_SRCADDR + VDMA_CHN_OFFSET * chn_id;
	vdma_cfg_write(offset, desdata->srcaddr);
	offset = VDMA_CHN_DSTADDR + VDMA_CHN_OFFSET * chn_id;
	vdma_cfg_write(offset, desdata->dstaddr);
	offset = VDMA_CHN_LLP + VDMA_CHN_OFFSET * chn_id;
	vdma_cfg_write(offset, desdata->llp);
	if (is_2d) {
		offset = VDMA_CHN_TRANSFER_SIZE + VDMA_CHN_OFFSET * chn_id;
		vdma_cfg_write(offset, desdata->transfersize);
		offset = VDMA_CHN_SRCDST_STRIDE + VDMA_CHN_OFFSET * chn_id;
		vdma_cfg_write(offset, desdata->srcdststride);
	} else {
		offset = VDMA_CHN_TRANSFER_SIZE + VDMA_CHN_OFFSET * chn_id;
		vdma_cfg_write(offset, desdata->transfersize);
	}
}

int vdma_module_reset(void)
{
	int rtn = 0;
	vppu_context_t *cxt = vppu_get_context();

	if (cxt == NULL) {
		d_printk(DBG_INF_ERR, "vdma_module_reset fail: cxt %p !\n", cxt);
		return -1;
	}

	rtn = regmap_update_bits(cxt->vpu_apb_reg, VDMA_MODULE_RESET, (1 << 1), (1 << 1));
	if (rtn) {
		d_printk(DBG_INF_ERR, "vdma module reset fail !\n");
		goto exit;
	}
	rtn = regmap_update_bits(cxt->vpu_apb_reg, VDMA_MODULE_RESET, (1 << 1), ~(1 << 1));
	if (rtn) {
		d_printk(DBG_INF_ERR, "vdma module reset fail !\n");
		goto exit;
	}

exit:
	return rtn;
}

int vdma_clk_down(void)
{
	int rtn = 0;
	vppu_context_t *cxt = vppu_get_context();

	if (cxt == NULL) {
		d_printk(DBG_INF_ERR, "vdma_clk_down fail: cxt %p !\n", cxt);
		return -1;
	}

	clk_disable_unprepare(cxt->vpu_apb_vdma);
	clk_disable_unprepare(cxt->vpu_axi_vdma);

	return rtn;
}

int vdma_clk_on(void)
{
	int rtn = 0;
	vppu_context_t *cxt = vppu_get_context();

	if (cxt == NULL) {
		d_printk(DBG_INF_ERR, "vdma_clk_on fail: cxt %p !\n", cxt);
		return -1;
	}

	/*AXI clk & APB cfg enable*/
	rtn = clk_prepare_enable(cxt->vpu_apb_vdma);
	if (rtn) {
		d_printk(DBG_INF_ERR, "vdma apb clk_prepare_enable fail !\n");
		goto exit;
	}
	rtn = clk_prepare_enable(cxt->vpu_axi_vdma);
	if (rtn) {
		d_printk(DBG_INF_ERR, "vdma axi clk_prepare_enable fail !\n");
		goto exit;
	}

	vdma_module_reset();

exit:
	return rtn;
}

static int vdma_check_roi(img_roi_t *roi, img_size_t *size)
{
	int rtn = 0;

	if ((roi == NULL) || (size == NULL)) {
		d_printk(DBG_INF_ERR, "vdma_check_roi fail: roi %p, size %p !\n", roi, size);
		return -1;
	}

	if ((roi->x > size->w) || (roi->y > size->h)) {
		goto exit;
	}
	if (((roi->x + roi->w) > size->w) || ((roi->y + roi->h) > size->h)) {
		goto exit;
	}
	return rtn;

exit:
	d_printk(DBG_INF_ERR, "ERR vdmaparam: roi(%d, %d, %d, %d), size(%d, %d)\n",
		roi->x, roi->y, roi->w, roi->h, size->w, size->h);
	rtn = -1;
	return rtn;
}

static int vdma_check_copy(vdma_cmdset_t *param)
{
	int rtn = 0;

	if (param == NULL) {
		d_printk(DBG_INF_ERR, "vdma_check_copy fail: param %p !\n", param);
		goto exit;
	}

	if ((param->vdmacmd.format == FORMAT_YUV420SP) || (param->vdmacmd.format == FORMAT_YVU420SP) ||
		(param->vdmacmd.format == FORMAT_YUV422SP) || (param->vdmacmd.format == FORMAT_YVU422SP)) {
		if ((param->vdmacmd.srcaddr == 0) || (param->vdmacmd.uv_srcaddr == 0) ||
			(param->vdmacmd.dstaddr == 0) || (param->vdmacmd.uv_dstaddr == 0) ||
			(((param->vdmacmd.srcaddr) & (0x1)) != 0) || (((param->vdmacmd.uv_srcaddr) & (0x1)) != 0) ||
			(((param->vdmacmd.dstaddr) & (0x1)) != 0) || (((param->vdmacmd.uv_dstaddr) & (0x1)) != 0)) {
			d_printk(DBG_INF_ERR, "ERR copyparam: srcaddr 0x%x, uv_srcaddr 0x%x\n", param->vdmacmd.srcaddr, param->vdmacmd.uv_srcaddr);
			d_printk(DBG_INF_ERR, "ERR copyparam: dstaddr 0x%x, uv_dstaddr 0x%x\n", param->vdmacmd.dstaddr, param->vdmacmd.uv_dstaddr);
			goto exit;
		}
	} else {
		if ((param->vdmacmd.srcaddr == 0) || (param->vdmacmd.dstaddr == 0) ||
			(((param->vdmacmd.srcaddr) & (0x1)) != 0) || (((param->vdmacmd.dstaddr) & (0x1)) != 0)) {
			d_printk(DBG_INF_ERR, "ERR copyparam: srcaddr 0x%x, dstaddr 0x%x\n", param->vdmacmd.srcaddr, param->vdmacmd.dstaddr);
			goto exit;
		}
	}
	if ((param->vdmacmd.src_size.w == 0) || (param->vdmacmd.src_size.h == 0) ||
		(param->vdmacmd.src_roi.w == 0) || (param->vdmacmd.src_roi.h == 0) ||
		(param->vdmacmd.dst_size.w == 0) || (param->vdmacmd.dst_size.h == 0) ||
		(param->vdmacmd.dst_roi.w == 0) || (param->vdmacmd.dst_roi.h == 0) ||
		(param->vdmacmd.src_pitch == 0) || (param->vdmacmd.dst_pitch == 0)) {
		d_printk(DBG_INF_ERR, "ERR copyparam: src_size(w%d, h%d), src_roi(w%d, h%d), src_pitch %d\n",
			param->vdmacmd.src_size.w, param->vdmacmd.src_size.h, param->vdmacmd.src_roi.w, param->vdmacmd.src_roi.h, param->vdmacmd.src_pitch);
		d_printk(DBG_INF_ERR, "ERR copyparam: dst_size(w%d, h%d), dst_roi(w%d, h%d), dst_pitch %d\n",
			param->vdmacmd.dst_size.w, param->vdmacmd.dst_size.h, param->vdmacmd.dst_roi.w, param->vdmacmd.dst_roi.h, param->vdmacmd.dst_pitch);
		goto exit;
	}
	rtn = vdma_check_roi(&param->vdmacmd.src_roi, &param->vdmacmd.src_size);
	if (rtn) {
		d_printk(DBG_INF_ERR, "ERR copyparam: src param error !\n");
		goto exit;
	}
	rtn = vdma_check_roi(&param->vdmacmd.dst_roi, &param->vdmacmd.dst_size);
	if (rtn) {
		d_printk(DBG_INF_ERR, "ERR copyparam: dst param error !\n");
		goto exit;
	}
	if ((param->vdmacmd.src_size.w > param->vdmacmd.src_pitch) ||
		(param->vdmacmd.dst_size.w > param->vdmacmd.dst_pitch)) {
		d_printk(DBG_INF_ERR, "ERR copyparam: src_size.w %d, src_pitch %d\n", param->vdmacmd.src_size.w, param->vdmacmd.src_pitch);
		d_printk(DBG_INF_ERR, "ERR copyparam: dst_size.w %d, dst_pitch %d\n", param->vdmacmd.dst_size.w, param->vdmacmd.dst_pitch);
		goto exit;
	}
	if ((param->vdmacmd.src_roi.w != param->vdmacmd.dst_roi.w) ||
		(param->vdmacmd.src_roi.h != param->vdmacmd.dst_roi.h)) {
		d_printk(DBG_INF_ERR, "ERR copyparam: src_roi.w %d, src_roi.h %d\n", param->vdmacmd.src_roi.w, param->vdmacmd.src_roi.h);
		d_printk(DBG_INF_ERR, "ERR copyparam: dst_roi.w %d, dst_roi.h %d\n", param->vdmacmd.dst_roi.w, param->vdmacmd.dst_roi.h);
		goto exit;
	}
	return rtn;

exit:
	rtn = -1;
	return rtn;
}

static int vdma_check_fill(vdma_cmdset_t *param)
{
	int rtn = 0;

	if (param == NULL) {
		d_printk(DBG_INF_ERR, "vdma_check_fill fail: param %p !\n", param);
		goto exit;
	}

	if ((param->vdmacmd.format == FORMAT_YUV420SP) || (param->vdmacmd.format == FORMAT_YVU420SP) ||
		(param->vdmacmd.format == FORMAT_YUV422SP) || (param->vdmacmd.format == FORMAT_YVU422SP)) {
		if ((param->vdmacmd.dstaddr == 0) || (param->vdmacmd.uv_dstaddr == 0) ||
			(((param->vdmacmd.dstaddr) & (0x1)) != 0) || (((param->vdmacmd.uv_dstaddr) & (0x1)) != 0)) {
			d_printk(DBG_INF_ERR, "ERR fillparam: dstaddr 0x%x, uv_dstaddr 0x%x\n", param->vdmacmd.dstaddr, param->vdmacmd.uv_dstaddr);
			goto exit;
		}
	} else {
		if ((param->vdmacmd.dstaddr == 0) || (((param->vdmacmd.dstaddr) & (0x1)) != 0)) {
			d_printk(DBG_INF_ERR, "ERR fillparam: dstaddr 0x%x\n", param->vdmacmd.dstaddr);
			goto exit;
		}
	}
	if ((param->vdmacmd.dst_size.w == 0) || (param->vdmacmd.dst_size.h == 0) ||
		(param->vdmacmd.dst_roi.w == 0) || (param->vdmacmd.dst_roi.h == 0) ||
		(param->vdmacmd.dst_pitch == 0)) {
		d_printk(DBG_INF_ERR, "ERR fillparam: dst_size(w%d, h%d), dst_roi(w%d, h%d), dst_pitch %d\n",
			param->vdmacmd.dst_size.w, param->vdmacmd.dst_size.h, param->vdmacmd.dst_roi.w, param->vdmacmd.dst_roi.h, param->vdmacmd.dst_pitch);
		goto exit;
	}
	rtn = vdma_check_roi(&param->vdmacmd.dst_roi, &param->vdmacmd.dst_size);
	if (rtn) {
		d_printk(DBG_INF_ERR, "ERR fillparam: dst param error !\n");
		goto exit;
	}
	if (param->vdmacmd.dst_size.w > param->vdmacmd.dst_pitch) {
		d_printk(DBG_INF_ERR, "ERR fillparam: dst_size.w %d, dst_pitch %d\n", param->vdmacmd.dst_size.w, param->vdmacmd.dst_pitch);
		goto exit;
	}
	return rtn;

exit:
	rtn = -1;
	return rtn;
}

int vdma_check_cfg_data(vdma_cmdset_t *param)
{
	int rtn = 0;
	vdma_cmdset_t *vdmaparam = (vdma_cmdset_t *)param;

	if (vdmaparam == NULL) {
		d_printk(DBG_INF_ERR, "vdma_check_cfg_data fail: vdmaparam %p !\n", vdmaparam);
		goto exit;
	}

	if (vdmaparam->vdmacmd.workmode == 0) {
		rtn = vdma_check_copy(vdmaparam);
		if (rtn) {
			d_printk(DBG_INF_ERR, "vdma_check_cfg_data: copy param error !\n");
			goto exit;
		}
	} else if (vdmaparam->vdmacmd.workmode == 1) {
		rtn = vdma_check_fill(vdmaparam);
		if (rtn) {
			d_printk(DBG_INF_ERR, "vdma_check_cfg_data: fill param error !\n");
			goto exit;
		}
	} else {
		d_printk(DBG_INF_ERR, "vdma_check_cfg_data: Not support workmode %d !\n", vdmaparam->vdmacmd.workmode);
	}
	return rtn;

exit:
	rtn = -1;
	return rtn;
}

static int vdma_yuv_copy(vdma_cmdset_t *copy, uint32_t cmdptr, uint8_t is_uv)
{
	int rtn = 0;
	vdma_des_t des_data;

	if ((copy == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vdma_yuv_copy fail: copy %p, cmdptr 0x%x !\n", copy, cmdptr);
		return -1;
	}

	memset((void *)&des_data, 0x00, sizeof(des_data));

	if ((copy->vdmacmd.format == FORMAT_YUV420SP) || (copy->vdmacmd.format == FORMAT_YVU420SP)) {
		if (is_uv == 0) {/* Y */
			des_data.srcaddr = copy->vdmacmd.srcaddr + (copy->vdmacmd.src_pitch * copy->vdmacmd.src_roi.y + copy->vdmacmd.src_roi.x);
			des_data.dstaddr = copy->vdmacmd.dstaddr + (copy->vdmacmd.dst_pitch * copy->vdmacmd.dst_roi.y + copy->vdmacmd.dst_roi.x);
			des_data.llp = 0;
			des_data.chnctrl = BIT(15) | BIT(14);
			des_data.transfersize = (copy->vdmacmd.src_roi.h << 16) | (copy->vdmacmd.src_roi.w / VDMA_BEATS_BASE);
			des_data.srcdststride = (copy->vdmacmd.dst_pitch << 16) | copy->vdmacmd.src_pitch;
			des_data.cmdptr = cmdptr;
			des_data.workmode = copy->vdmacmd.workmode;
			memcpy((void *)cmdptr, (void *)&des_data, sizeof(des_data));
		}
		if (is_uv == 1) {/* UV */
			des_data.srcaddr = copy->vdmacmd.uv_srcaddr + (copy->vdmacmd.src_pitch * copy->vdmacmd.src_roi.y / 2 + copy->vdmacmd.src_roi.x);
			des_data.dstaddr = copy->vdmacmd.uv_dstaddr + (copy->vdmacmd.dst_pitch * copy->vdmacmd.dst_roi.y / 2 + copy->vdmacmd.dst_roi.x);
			des_data.llp = 0;
			des_data.chnctrl = BIT(15) | BIT(14);
			des_data.transfersize = ((copy->vdmacmd.src_roi.h / 2) << 16) | (copy->vdmacmd.src_roi.w / VDMA_BEATS_BASE);
			des_data.srcdststride = (copy->vdmacmd.dst_pitch << 16) | copy->vdmacmd.src_pitch;
			des_data.cmdptr = cmdptr;
			des_data.workmode = copy->vdmacmd.workmode;
			memcpy((void *)cmdptr, (void *)&des_data, sizeof(des_data));
		}
	} else {
		if (is_uv == 0) {/* Y */
			des_data.srcaddr = copy->vdmacmd.srcaddr + (copy->vdmacmd.src_pitch * copy->vdmacmd.src_roi.y + copy->vdmacmd.src_roi.x);
			des_data.dstaddr = copy->vdmacmd.dstaddr + (copy->vdmacmd.dst_pitch * copy->vdmacmd.dst_roi.y + copy->vdmacmd.dst_roi.x);
			des_data.llp = 0;
			des_data.chnctrl = BIT(15) | BIT(14);
			des_data.transfersize = (copy->vdmacmd.src_roi.h << 16) | (copy->vdmacmd.src_roi.w / VDMA_BEATS_BASE);
			des_data.srcdststride = (copy->vdmacmd.dst_pitch << 16) | copy->vdmacmd.src_pitch;
			des_data.cmdptr = cmdptr;
			des_data.workmode = copy->vdmacmd.workmode;
			memcpy((void *)cmdptr, (void *)&des_data, sizeof(des_data));
		}
		if (is_uv == 1) {/* UV */
			des_data.srcaddr = copy->vdmacmd.uv_srcaddr + (copy->vdmacmd.src_pitch * copy->vdmacmd.src_roi.y + copy->vdmacmd.src_roi.x);
			des_data.dstaddr = copy->vdmacmd.uv_dstaddr + (copy->vdmacmd.dst_pitch * copy->vdmacmd.dst_roi.y + copy->vdmacmd.dst_roi.x);
			des_data.llp = 0;
			des_data.chnctrl = BIT(15) | BIT(14);
			des_data.transfersize = (copy->vdmacmd.src_roi.h << 16) | (copy->vdmacmd.src_roi.w / VDMA_BEATS_BASE);
			des_data.srcdststride = (copy->vdmacmd.dst_pitch << 16) | copy->vdmacmd.src_pitch;
			des_data.cmdptr = cmdptr;
			des_data.workmode = copy->vdmacmd.workmode;
			memcpy((void *)cmdptr, (void *)&des_data, sizeof(des_data));
		}
	}

	return rtn;
}

static int vdma_argb_copy(vdma_cmdset_t *copy, uint32_t cmdptr)
{
	int rtn = 0;
	vdma_des_t des_data;

	if ((copy == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vdma_argb_copy fail: copy %p, cmdptr 0x%x !\n", copy, cmdptr);
		return -1;
	}

	memset((void *)&des_data, 0x00, sizeof(des_data));

	if ((copy->vdmacmd.format == FORMAT_ARGB8888) || (copy->vdmacmd.format == FORMAT_RGBA8888) ||
		(copy->vdmacmd.format == FORMAT_ABGR8888) || (copy->vdmacmd.format == FORMAT_BGRA8888)) {
		des_data.srcaddr = copy->vdmacmd.srcaddr + (copy->vdmacmd.src_pitch * copy->vdmacmd.src_roi.y + copy->vdmacmd.src_roi.x) * 4;
		des_data.dstaddr = copy->vdmacmd.dstaddr + (copy->vdmacmd.dst_pitch * copy->vdmacmd.dst_roi.y + copy->vdmacmd.dst_roi.x) * 4;
		des_data.llp = 0;
		des_data.chnctrl = BIT(15) | BIT(14);
		des_data.transfersize = (copy->vdmacmd.src_roi.h << 16) | ((copy->vdmacmd.src_roi.w * 4) / VDMA_BEATS_BASE);
		des_data.srcdststride = ((copy->vdmacmd.dst_pitch * 4) << 16) | (copy->vdmacmd.src_pitch * 4);
		des_data.cmdptr = cmdptr;
		des_data.workmode = copy->vdmacmd.workmode;
		memcpy((void *)cmdptr, (void *)&des_data, sizeof(des_data));
	} else {
		des_data.srcaddr = copy->vdmacmd.srcaddr + (copy->vdmacmd.src_pitch * copy->vdmacmd.src_roi.y + copy->vdmacmd.src_roi.x) * 2;
		des_data.dstaddr = copy->vdmacmd.dstaddr + (copy->vdmacmd.dst_pitch * copy->vdmacmd.dst_roi.y + copy->vdmacmd.dst_roi.x) * 2;
		des_data.llp = 0;
		des_data.chnctrl = BIT(15) | BIT(14);
		des_data.transfersize = (copy->vdmacmd.src_roi.h << 16) | ((copy->vdmacmd.src_roi.w * 2) / VDMA_BEATS_BASE);
		des_data.srcdststride = ((copy->vdmacmd.dst_pitch * 2) << 16) | (copy->vdmacmd.src_pitch * 2);
		des_data.cmdptr = cmdptr;
		des_data.workmode = copy->vdmacmd.workmode;
		memcpy((void *)cmdptr, (void *)&des_data, sizeof(des_data));
	}

	return rtn;
}

static int vdma_yuv_fill(vdma_cmdset_t *fill, uint32_t cmdptr, uint8_t is_uv)
{
	int rtn = 0;
	uint8_t y_val = 0;
	uint16_t uv_val = 0;
	vdma_des_t des_data;

	if ((fill == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vdma_yuv_fill fail: fill %p, cmdptr 0x%x !\n", fill, cmdptr);
		return -1;
	}

	memset((void *)&des_data, 0x00, sizeof(des_data));

	if ((fill->vdmacmd.format == FORMAT_YUV420SP) || (fill->vdmacmd.format == FORMAT_YVU420SP)) {
		if (is_uv == 0) {/* Y */
			des_data.dstaddr = fill->vdmacmd.dstaddr + (fill->vdmacmd.dst_pitch * fill->vdmacmd.dst_roi.y + fill->vdmacmd.dst_roi.x);
			des_data.llp = 0;
			des_data.chnctrl = BIT(15) | BIT(14);
			des_data.transfersize = (fill->vdmacmd.dst_roi.h << 16) | (fill->vdmacmd.dst_roi.w / VDMA_BEATS_BASE);
			des_data.srcdststride = fill->vdmacmd.dst_pitch << 16;
			des_data.cmdptr = cmdptr;
			des_data.workmode = fill->vdmacmd.workmode;
			y_val = (fill->vdmacmd.fill_data >> 16) & 0xFF;
			des_data.filldata = (y_val << 24) | (y_val << 16) | (y_val << 8) | y_val;
			memcpy((void *)cmdptr, (void *)&des_data, sizeof(des_data));
		}
		if (is_uv == 1) {/* UV */
			des_data.dstaddr = fill->vdmacmd.uv_dstaddr + (fill->vdmacmd.dst_pitch * fill->vdmacmd.dst_roi.y / 2 + fill->vdmacmd.dst_roi.x);
			des_data.llp = 0;
			des_data.chnctrl = BIT(15) | BIT(14);
			des_data.transfersize = ((fill->vdmacmd.dst_roi.h / 2) << 16) | (fill->vdmacmd.dst_roi.w / VDMA_BEATS_BASE);
			des_data.srcdststride = fill->vdmacmd.dst_pitch << 16;
			des_data.cmdptr = cmdptr;
			des_data.workmode = fill->vdmacmd.workmode;
			uv_val = fill->vdmacmd.fill_data & 0xFFFF;
			des_data.filldata = (uv_val << 16) | uv_val;
			memcpy((void *)cmdptr, (void *)&des_data, sizeof(des_data));
		}
	} else {
		if (is_uv == 0) {/* Y */
			des_data.dstaddr = fill->vdmacmd.dstaddr + (fill->vdmacmd.dst_pitch * fill->vdmacmd.dst_roi.y + fill->vdmacmd.dst_roi.x);
			des_data.llp = 0;
			des_data.chnctrl = BIT(15) | BIT(14);
			des_data.transfersize = (fill->vdmacmd.dst_roi.h << 16) | (fill->vdmacmd.dst_roi.w / VDMA_BEATS_BASE);
			des_data.srcdststride = fill->vdmacmd.dst_pitch << 16;
			des_data.cmdptr = cmdptr;
			des_data.workmode = fill->vdmacmd.workmode;
			y_val = (fill->vdmacmd.fill_data >> 16) & 0xFF;
			des_data.filldata = (y_val << 24) | (y_val << 16) | (y_val << 8) | y_val;
			memcpy((void *)cmdptr, (void *)&des_data, sizeof(des_data));
		}
		if (is_uv == 1) {/* UV */
			des_data.dstaddr = fill->vdmacmd.uv_dstaddr + (fill->vdmacmd.dst_pitch * fill->vdmacmd.dst_roi.y + fill->vdmacmd.dst_roi.x);
			des_data.llp = 0;
			des_data.chnctrl = BIT(15) | BIT(14);
			des_data.transfersize = (fill->vdmacmd.dst_roi.h << 16) | (fill->vdmacmd.dst_roi.w / VDMA_BEATS_BASE);
			des_data.srcdststride = fill->vdmacmd.dst_pitch << 16;
			des_data.cmdptr = cmdptr;
			des_data.workmode = fill->vdmacmd.workmode;
			uv_val = fill->vdmacmd.fill_data & 0xFFFF;
			des_data.filldata = (uv_val << 16) | uv_val;
			memcpy((void *)cmdptr, (void *)&des_data, sizeof(des_data));
		}
	}

	return rtn;
}

static int vdma_argb_fill(vdma_cmdset_t *fill, uint32_t cmdptr)
{
	int rtn = 0;
	vdma_des_t des_data;

	if ((fill == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vdma_argb_fill fail: fill %p, cmdptr 0x%x !\n", fill, cmdptr);
		return -1;
	}

	memset((void *)&des_data, 0x00, sizeof(des_data));

	if ((fill->vdmacmd.format == FORMAT_ARGB8888) || (fill->vdmacmd.format == FORMAT_RGBA8888) ||
		(fill->vdmacmd.format == FORMAT_ABGR8888) || (fill->vdmacmd.format == FORMAT_BGRA8888)) {
		des_data.dstaddr = fill->vdmacmd.dstaddr + (fill->vdmacmd.dst_pitch * fill->vdmacmd.dst_roi.y + fill->vdmacmd.dst_roi.x) * 4;
		des_data.llp = 0;
		des_data.chnctrl = BIT(15) | BIT(14);
		des_data.transfersize = (fill->vdmacmd.dst_roi.h << 16) | ((fill->vdmacmd.dst_roi.w * 4) / VDMA_BEATS_BASE);
		des_data.srcdststride = (fill->vdmacmd.dst_pitch * 4) << 16;
		des_data.cmdptr = cmdptr;
		des_data.workmode = fill->vdmacmd.workmode;
		des_data.filldata = fill->vdmacmd.fill_data;
		memcpy((void *)cmdptr, (void *)&des_data, sizeof(des_data));
	} else {
		des_data.dstaddr = fill->vdmacmd.dstaddr + (fill->vdmacmd.dst_pitch * fill->vdmacmd.dst_roi.y + fill->vdmacmd.dst_roi.x) * 2;
		des_data.llp = 0;
		des_data.chnctrl = BIT(15) | BIT(14);
		des_data.transfersize = (fill->vdmacmd.dst_roi.h << 16) | ((fill->vdmacmd.dst_roi.w * 2) / VDMA_BEATS_BASE);
		des_data.srcdststride = (fill->vdmacmd.dst_pitch * 2) << 16;
		des_data.cmdptr = cmdptr;
		des_data.workmode = fill->vdmacmd.workmode;
		des_data.filldata = (fill->vdmacmd.fill_data << 16) | fill->vdmacmd.fill_data;
		memcpy((void *)cmdptr, (void *)&des_data, sizeof(des_data));
	}

	return rtn;
}

static int vdma_set_copy(void *param, uint32_t cmdptr, uint8_t is_uv)
{
	int rtn = 0;
	vdma_cmdset_t *copy = (vdma_cmdset_t *)param;

	if ((copy == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vdma_set_copy fail: copy %p, cmdptr 0x%x !\n", copy, cmdptr);
		return -1;
	}

	if ((copy->vdmacmd.format == FORMAT_YUV420SP) || (copy->vdmacmd.format == FORMAT_YVU420SP) ||
		(copy->vdmacmd.format == FORMAT_YUV422SP) || (copy->vdmacmd.format == FORMAT_YVU422SP)) {
		d_printk(DBG_INF_DEBUG2, "vdma_set_copy: format %d, cmdptr 0x%x, is_uv %d\n", copy->vdmacmd.format, cmdptr, is_uv);
		rtn = vdma_yuv_copy(copy, cmdptr, is_uv);
		if (rtn) {
			d_printk(DBG_INF_ERR, "vdma_yuv_copy fail !\n");
			goto exit;
		}
	} else {
		d_printk(DBG_INF_DEBUG2, "vdma_set_copy: format %d, cmdptr 0x%x\n", copy->vdmacmd.format, cmdptr);
		rtn = vdma_argb_copy(copy, cmdptr);
		if (rtn) {
			d_printk(DBG_INF_ERR, "vdma_argb_copy fail !\n");
			goto exit;
		}
	}

exit:
	return rtn;
}

static int vdma_set_fill(void *param, uint32_t cmdptr, uint8_t is_uv)
{
	int rtn = 0;
	vdma_cmdset_t *fill = (vdma_cmdset_t *)param;

	if ((fill == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vdma_set_fill fail: fill %p, cmdptr 0x%x !\n", fill, cmdptr);
		return -1;
	}

	if ((fill->vdmacmd.format == FORMAT_YUV420SP) || (fill->vdmacmd.format == FORMAT_YVU420SP) ||
		(fill->vdmacmd.format == FORMAT_YUV422SP) || (fill->vdmacmd.format == FORMAT_YVU422SP)) {
		d_printk(DBG_INF_DEBUG2, "vdma_set_fill: format %d, cmdptr 0x%x, is_uv %d\n", fill->vdmacmd.format, cmdptr, is_uv);
		rtn = vdma_yuv_fill(fill, cmdptr, is_uv);
		if (rtn) {
			d_printk(DBG_INF_ERR, "vdma_yuv_fill fail !\n");
			goto exit;
		}
	} else {
		d_printk(DBG_INF_DEBUG2, "vdma_set_fill: format %d, cmdptr 0x%x\n", fill->vdmacmd.format, cmdptr);
		rtn = vdma_argb_fill(fill, cmdptr);
		if (rtn) {
			d_printk(DBG_INF_ERR, "vdma_argb_fill fail !\n");
			goto exit;
		}
	}

exit:
	return rtn;
}

int vdma_set_param(void *param, uint32_t cmdptr, uint8_t is_uv)
{
	int rtn = 0;
	vdma_cmdset_t *vdmaparam = (vdma_cmdset_t *)param;

	if ((vdmaparam == NULL) || (cmdptr == 0)) {
		d_printk(DBG_INF_ERR, "vdma_set_param fail: vdmaparam %p, cmdptr 0x%x !\n", vdmaparam, cmdptr);
		return -1;
	}

	d_printk(DBG_INF_DEBUG2, "vdma_set_param: workmode %d\n", vdmaparam->vdmacmd.workmode);
	if (vdmaparam->vdmacmd.workmode != 0) {
		rtn = vdma_set_fill(param, cmdptr, is_uv);
		if (rtn) {
			d_printk(DBG_INF_ERR, "vdma_set_fill fail !\n");
			goto exit;
		}
	} else {
		rtn = vdma_set_copy(param, cmdptr, is_uv);
		if (rtn) {
			d_printk(DBG_INF_ERR, "vdma_set_copy fail !\n");
			goto exit;
		}
	}

exit:
	return rtn;
}

int vdma_proc(uint32_t cmdptr)
{
	int rtn = 0;
	uint8_t chn_id = 0;/*ch0*/
	vdma_des_t *des_data = (vdma_des_t *)cmdptr;

	if (des_data == NULL) {
		d_printk(DBG_INF_ERR, "vdma_proc fail: des_data %p !\n", des_data);
		return -1;
	}

	d_printk(DBG_INF_DEBUG2, "vdma_proc: workmode %d\n", des_data->workmode);
	//vdma_module_reset();
	if (des_data->workmode != 0) {
		d_printk(DBG_INF_DEBUG2, "vdma_proc: filldata 0x%x\n", des_data->filldata);
		vdma_chn_woen(chn_id, 1);
		vdma_set_filldata(des_data->filldata);
	} else {
		vdma_chn_woen(chn_id, 0);
		vdma_set_filldata(0);
	}
	vdma_2d_enable(chn_id);
	vdma_chn_desdata(chn_id, des_data, 1);
	vdma_chn_enable(chn_id);
	d_printk(DBG_INF_DEBUG2, "vdma_proc: done !\n");

	return rtn;
}

