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
#ifdef CONFIG_DEBUG_FS
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/kthread.h>
#include <linux/module.h>
#include <linux/clk.h>
#include <linux/interrupt.h>
#include <linux/iommu.h>
#include <linux/device.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>
#include <linux/miscdevice.h>
#include <linux/firmware.h>
#include <linux/kobject.h>
#include <linux/fs.h>
#include <linux/sysfs.h>
#include <linux/proc_fs.h>
#include <linux/debugfs.h>
#include <linux/seq_file.h>
#include <linux/cdev.h>
#include <linux/uaccess.h>
#include <linux/sched.h>
#include <linux/sizes.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#include <linux/of_platform.h>
#include <linux/of_reserved_mem.h>
#include <linux/types.h>
#include <linux/platform_device.h>
#include <linux/delay.h>

#include "gbl_audio.h"


static inline void molchip_write32_reg(u32 base, u32 reg, u32 val)
{
	writel(val, (void*)(base + reg));
}

static inline u32 molchip_read32_reg(u32 base, u32 reg)
{
	return readl((void*)(base + reg));
}

static inline void molchip_write8_reg(u32 base, u32 reg, u32 val)
{
	writeb(val, (void*)(base + reg));
}

static inline u32 molchip_read8_reg(u32 base, u32 reg)
{
	return readb((void*)(base + reg));
}

//phy addr base = 0x34200000
int hdmi_module_init(u32 base)
{
	u32 v1;
	molchip_write8_reg(base,0x4005,0x01);
	molchip_write8_reg(base,0x4005,0x00);
	molchip_write8_reg(base,0x4006,0xFF);
	molchip_write8_reg(base,0x0200,0x01);
	molchip_write8_reg(base,0x0801,0x40);
	molchip_write8_reg(base,0x0804,0x24);
	molchip_write8_reg(base,0x1000,0x9c);
	molchip_write8_reg(base,0x1001,0x80);
	molchip_write8_reg(base,0x1002,0x02);
	molchip_write8_reg(base,0x1003,0xA0);
	molchip_write8_reg(base,0x1004,0x00);
	molchip_write8_reg(base,0x1005,0xE0);
	molchip_write8_reg(base,0x1006,0x01);
	molchip_write8_reg(base,0x1007,0x2D);
	molchip_write8_reg(base,0x1008,0x10);
	molchip_write8_reg(base,0x1009,0x00);
	molchip_write8_reg(base,0x100A,0x60);
	molchip_write8_reg(base,0x100B,0x00);
	molchip_write8_reg(base,0x100C,0x0A);
	molchip_write8_reg(base,0x100D,0x02);
	molchip_write8_reg(base,0x1011,0x0C);
	molchip_write8_reg(base,0x1012,0x20);
	molchip_write8_reg(base,0x1013,0x0A);
	molchip_write8_reg(base,0x1014,0xAA);
	molchip_write8_reg(base,0x1015,0x15);
	molchip_write8_reg(base,0x1016,0x3F);

	molchip_write8_reg(base,0x3100,0x21);
	molchip_write8_reg(base,0x3202,0x00);
	molchip_write8_reg(base,0x3205,0x00);
	molchip_write8_reg(base,0x3204,0x69);
	molchip_write8_reg(base,0x3203,0x78);
	molchip_write8_reg(base,0x3202,0x00);
	molchip_write8_reg(base,0x3201,0x18);
	molchip_write8_reg(base,0x3200,0x00);
	molchip_write8_reg(base,0x3207,0x11);
	molchip_write8_reg(base,0x1025,0x10);
	molchip_write8_reg(base,0x1026,0x00);
	molchip_write8_reg(base,0x1026,0x00);
	molchip_write8_reg(base,0x1027,0x00);
	molchip_write8_reg(base,0x1028,0x4A);
	molchip_write8_reg(base,0x1063,0x00);
	molchip_write8_reg(base,0x1065,0x00);
	molchip_write8_reg(base,0x1066,0xA0);
	molchip_write8_reg(base,0x1067,0x01);
	molchip_write8_reg(base,0x1068,0xFF);
	molchip_write8_reg(base,0x1069,0x04);
	molchip_write8_reg(base,0x106A,0x20);
	molchip_write8_reg(base,0x106B,0x12);
	molchip_write8_reg(base,0x106C,0x02);
	molchip_write8_reg(base,0x106D,0x02);
	molchip_write8_reg(base,0x106E,0x22);
	molchip_write8_reg(base,0x106F,0x08);
	molchip_write8_reg(base,0x10E3,0x1F);

	molchip_write8_reg(base,0x3100,0xA1);
	molchip_write8_reg(base,0x3202,0x00);
	molchip_write8_reg(base,0x3205,0x00);
	molchip_write8_reg(base,0x3204,0x69);
	molchip_write8_reg(base,0x3203,0x78);
	molchip_write8_reg(base,0x3202,0x00);
	molchip_write8_reg(base,0x3207,0x11);
	molchip_write8_reg(base,0x3201,0x18);
	molchip_write8_reg(base,0x3200,0x00);

	molchip_write8_reg(base,0x3101,0x10);
	molchip_write8_reg(base,0x3206,0x04);

	v1 = molchip_read8_reg(base,0x1000);
	v1 &= ~(1 << 5);
	v1 &= ~(1 << 6);
	molchip_write8_reg(base,0x1000,v1);

	return 0;

}

void hdmi_sample_code(void)
{
	hdmi_module_init(i2s_get_hdmi_base());
}

#endif