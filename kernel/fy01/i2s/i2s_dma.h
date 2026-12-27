/*
 * Copyright (C) 2019 MOLCHIP(Shanghai) Co., Ltd.
 * Author: Junbao Zhang<junbao.zhang@molchip.com>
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

#ifndef _I2S_DMA_H_
#define _I2S_DMA_H_



int i2s_dma_config(struct molchip_i2s *i2s);

int i2s_linklist(struct molchip_i2s *i2s);


void i2s_free_dma_mem(struct molchip_i2s *i2s);
int i2s_alloc_mem(struct molchip_i2s *i2s);


#endif
