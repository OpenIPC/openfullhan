/*
 * Copyright (C) 2019 MOLCHIP(Shanghai) Co., Ltd.
 * Author: Jun Bao Zhang<junbao.zhang@molchip.com>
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
#ifndef __TP28XX_H__
#define __TP28XX_H__


struct mc_ad_ctl {
	struct device *dev;
	struct cdev tp28xx_cdev;


};

typedef enum{
	AD_TEST_MODE,             //just for test

}ad_cmd;


int tp28xx_open(struct inode *inode, struct file *file);
long tp28xx_ioctl(struct file *file, unsigned int cmd, unsigned long arg);


#endif
