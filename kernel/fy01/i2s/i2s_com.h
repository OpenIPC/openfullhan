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

#ifndef _I2S_COM_H_
#define _I2S_COM_H_

irqreturn_t i2s_irq_handler(int irq, void *priv);

int i2s_soc_init(struct molchip_i2s *i2s);
int i2sdev_open(struct inode *inode, struct file *file);
long i2sdev_ioctl(struct file *file, unsigned int cmd, unsigned long arg);
unsigned int i2s_poll(struct file *file,struct poll_table_struct *wait);

int i2s_create_thread(void *param);
void i2s_stop_thread(void *param);






#endif
