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

#ifndef __JPEG_API_H__
#define __JPEG_API_H__

#include "jpeg_interface.h"

int JPEG_Init(void);
int JPEG_Enc(struct EncParam *Enc_Param, uint32_t *JPG_Size);
int JPEG_Dec_GetImgInfo(struct DecParam *Dec_Param, struct ImgInfo *img_info);
int JPEG_Unalign16_Dec_GetImgInfo(struct DecParam *Dec_Param, struct ImgInfo *img_info);
int JPEG_Dec(struct DecParam *Dec_Param);
int JPEG_Unalign16_Dec(struct DecParam *Dec_Param);
int JPEG_Deinit(void);

#endif /* __JPEG_API_H__ */

