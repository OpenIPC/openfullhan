// SPDX-License-Identifier: GPL-2.0
/*
 * Addresses come from user space, and the hardware has no IOMMU: let a command
 * go to it only if all that it reads and writes is media memory.
 *
 * This looks at the final commands, so nothing on the way can go around it.
 * vppu.ko has no such check.
 */

#include "media-mem.h"
#include "vppu_mpp.h"

static u32 media_room(u32 phys)
{
	unsigned long offset;
	fyl_mmb_t *mmb = fyl_mmb_getby_phys_2(phys, &offset);

	return mmb && offset < mmb->length ? mmb->length - offset : 0;
}

static bool plane_ok(const char *what, u32 phys, u32 pitch, u32 x, u32 y, u32 w, u32 h, u32 bpp)
{
	u32 room = media_room(phys);
	u64 end;

	if (!w || !h)
		return true;
	end = (u64)(y + h - 1) * pitch * bpp + (x + w) * bpp;
	if (end <= room)
		return true;
	vppu_err("%s: 0x%x + 0x%llx is not media memory\n", what, phys, end);
	return false;
}

static u32 rgb_bpp(u8 format)
{
	return format >= FORMAT_ARGB4444 ? 2 : 4;
}

static bool is_yuv(u8 format)
{
	return format <= FORMAT_YVU422SP;
}

static bool yuv_ok(const char *what, u8 format, u32 y_phys, u32 uv_phys, u32 pitch,
		   const img_roi_t *roi)
{
	u32 y = roi->y, h = roi->h;

	if (!plane_ok(what, y_phys, pitch, roi->x, y, roi->w, h, 1))
		return false;
	if (format <= FORMAT_YVU420SP) {
		h = DIV_ROUND_UP(y + h, 2) - y / 2;
		y /= 2;
	}
	return plane_ok(what, uv_phys, pitch, ALIGN_DOWN(roi->x, 2), y,
			ALIGN(roi->x + roi->w, 2) - ALIGN_DOWN(roi->x, 2), h, 1);
}

static bool yuv_layer_ok(const char *what, const vppu_yuv_layer_t *l)
{
	const vppu_yuv_info_t *img = &l->img_info;

	/* How long a compressed picture is, only its content tells */
	if (img->img0_fbc_en)
		return media_room(l->y_img_addr) && media_room(l->uv_img_addr) &&
		       (img->format > FORMAT_YVU420SP ||
			(media_room(l->y_ot_img_addr) && media_room(l->uv_ot_img_addr)));
	return yuv_ok(what, img->format, l->y_img_addr, l->uv_img_addr, img->src_pitch,
		      &img->src_roi);
}

static bool rgb_layer_ok(const char *what, const vppu_argb_layer_t *l)
{
	const vppu_argb_info_t *img = &l->img_info;

	if (img->osd_fbc_en)
		return media_room(l->argb_img_addr);
	return plane_ok(what, l->argb_img_addr, img->src_pitch, img->src_roi.x, img->src_roi.y,
			img->src_roi.w, img->src_roi.h, rgb_bpp(img->format));
}

static bool wout_ok(const char *what, const vppu_wout_info_t *o)
{
	if (is_yuv(o->format))
		return yuv_ok(what, o->format, o->wout_img_addr, o->wout_uv_img_addr,
			      o->display_pitch, &o->wout_roi);
	/* A picture that does not get smaller is written uncompressed */
	return plane_ok(what, o->wout_img_addr, o->display_pitch, o->wout_roi.x, o->wout_roi.y,
			o->wout_roi.w, o->wout_roi.h, rgb_bpp(o->format));
}

bool vppu_ch0_room_ok(const vppu_cmd_t *cmd)
{
	const vppu_workmode_t *mode = &cmd->workmode;

	if (mode->layer1_eb && !yuv_layer_ok("img0", &cmd->yuv_layer))
		return false;
	if (mode->layer2_eb && mode->layer2_is_img1 && !yuv_layer_ok("img1", &cmd->yuv1_layer))
		return false;
	if (mode->layer2_eb && !mode->layer2_is_img1 &&
	    !rgb_layer_ok("osd0", &cmd->argb_layer_osd0))
		return false;
	return wout_ok("wout0", &cmd->ch0_wout0_info) &&
	       (!mode->ch0_wout1_eb || wout_ok("wout1", &cmd->ch0_wout1_info)) &&
	       (!mode->ch0_wout2_eb || wout_ok("wout2", &cmd->ch0_wout2_info));
}

bool vppu_ch1_room_ok(const g2d_cmd_t *cmd)
{
	return (!cmd->workmode.layer1_eb || rgb_layer_ok("osd1", &cmd->argb_layer_osd1)) &&
	       (!cmd->workmode.layer2_eb || rgb_layer_ok("osd2", &cmd->argb_layer_osd2)) &&
	       wout_ok("ch1 wout0", &cmd->ch1_wout0_info);
}

static bool copy_side_ok(const char *what, u8 format, u32 phys, u32 uv_phys, u32 pitch,
			 const img_roi_t *roi)
{
	if (is_yuv(format))
		return yuv_ok(what, format, phys, uv_phys, pitch, roi);
	return plane_ok(what, phys, pitch, roi->x, roi->y, roi->w, roi->h, rgb_bpp(format));
}

bool vppu_vdma_room_ok(const vdma_cmd_t *cmd)
{
	if (cmd->workmode == 0 && !copy_side_ok("copy from", cmd->format, cmd->srcaddr,
						cmd->uv_srcaddr, cmd->src_pitch, &cmd->src_roi))
		return false;
	return copy_side_ok("copy to", cmd->format, cmd->dstaddr, cmd->uv_dstaddr,
			    cmd->dst_pitch, &cmd->dst_roi);
}
