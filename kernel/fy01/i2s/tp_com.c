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

struct tp_i2c_mgr
{
	struct i2c_adapter *tp_i2c_adapter;
	struct i2c_client *tp_i2c_client;
	struct i2c_board_info *tp_i2c_info;
	uint8_t i2c_addr;
	uint8_t i2c_inited;
};

#define TP28XX_ADDR_A	0x44

static struct i2c_board_info tp_board_info =
{
    I2C_BOARD_INFO("tp_i2c", TP28XX_ADDR_A),
};

struct tp_i2c_mgr g_tp_i2c={0};

int tp_i2c_client_init(void)
{
	if(g_tp_i2c.i2c_inited == 0){
		printk(KERN_CRIT "tp_i2c_client_init\n");
		g_tp_i2c.i2c_addr = TP28XX_ADDR_A;
		g_tp_i2c.tp_i2c_info = &tp_board_info;
	    g_tp_i2c.tp_i2c_adapter = i2c_get_adapter(0);
		if (!g_tp_i2c.tp_i2c_adapter){
			printk(KERN_CRIT "tperr:tp_i2c_adapter failxxxxxxxxxxxxxxxxxxxxxxxxxxx\n");
			return -ENODEV;
		}
	    g_tp_i2c.tp_i2c_client = i2c_new_device(g_tp_i2c.tp_i2c_adapter, g_tp_i2c.tp_i2c_info);
		if(!g_tp_i2c.tp_i2c_client){
			printk(KERN_CRIT "tperr:tp_i2c_client failxxxxxxxxxxxxxxxxxxxxxxxxxxx\n");
	    	i2c_put_adapter(g_tp_i2c.tp_i2c_adapter);
			return -ENODEV;
		}
		g_tp_i2c.tp_i2c_client->addr = g_tp_i2c.i2c_addr;
		g_tp_i2c.i2c_inited = 1;
		printk(KERN_CRIT "tp_i2c_client_init ok\n");
	}
    return 0;
}

void tp_i2c_client_exit(void)
{
    i2c_unregister_device(g_tp_i2c.tp_i2c_client);
}

u8 tp_i2c_read(struct tp_i2c_mgr i2c_mgr,u8 reg_addr)
{
	u8 ret_data = 0x0;
    int ret=0;
	struct i2c_msg msg;
	u8 val[2];
	msg.addr = i2c_mgr.i2c_addr;
	msg.flags = 0;//0 w;1 read
	msg.len = 1;//addr
	msg.buf = val;
	val[0] = reg_addr & 0xff;
	ret = i2c_transfer(i2c_mgr.tp_i2c_adapter, &msg, 1);
	if (ret < 0) {
		printk(KERN_CRIT "tperr:tp_i2c_read:0x%x err\n",reg_addr);
		return 0;
	}

	msg.addr = i2c_mgr.i2c_addr;
	msg.flags = I2C_M_RD;//0 w;1 read
	msg.len = 1;//addr
	msg.buf = val;
	val[0] = reg_addr & 0xff;
	ret = i2c_transfer(i2c_mgr.tp_i2c_adapter, &msg, 1);
	if (ret < 0) {
		printk(KERN_CRIT "tperr:tp_i2c_read:0x%x err\n",reg_addr);
		return 0;
	}
	ret_data = val[0];
	//printf("tp read data:0x%x\n",ret_data);
    return ret_data;
}

//8 bit addr+8 bit value
int tp_i2c_write(struct tp_i2c_mgr i2c_mgr, unsigned char reg_addr, unsigned char value)
{
	int ret=0;
	struct i2c_msg msg;
	u8 val[2];
	msg.addr = i2c_mgr.i2c_addr;
	msg.flags = 0;//0 w;1 read
	msg.len = 2;//addr+value
	msg.buf = val;
	val[0] = reg_addr & 0xff;
	val[1] = value & 0xff;
	ret = i2c_transfer(i2c_mgr.tp_i2c_adapter, &msg, 1);
	if (ret < 0) {
		printk(KERN_CRIT "tperr:tp_i2c_write:0x%x err\n",reg_addr);
		return ret;
	}
	return ret;
}

int tp28xx_module_init(void)
{
	u32 i;
	tp_i2c_write(g_tp_i2c,0x40,0x40);

	tp_i2c_write(g_tp_i2c,0x00,0x01);
	tp_i2c_write(g_tp_i2c,0x01,0x02);
	tp_i2c_write(g_tp_i2c,0x02,0x03);
	tp_i2c_write(g_tp_i2c,0x03,0x04);
	tp_i2c_write(g_tp_i2c,0x04,0x05);
	tp_i2c_write(g_tp_i2c,0x05,0x06);
	tp_i2c_write(g_tp_i2c,0x06,0x07);
	tp_i2c_write(g_tp_i2c,0x07,0x08);
	tp_i2c_write(g_tp_i2c,0x08,0x09);
	tp_i2c_write(g_tp_i2c,0x09,0x0A);
	tp_i2c_write(g_tp_i2c,0x0A,0x0B);
	tp_i2c_write(g_tp_i2c,0x0B,0x0C);
	tp_i2c_write(g_tp_i2c,0x0C,0x0D);
	tp_i2c_write(g_tp_i2c,0x0D,0x0E);
	tp_i2c_write(g_tp_i2c,0x0E,0x0F);
	tp_i2c_write(g_tp_i2c,0x0F,0x10);

	tp_i2c_write(g_tp_i2c,0x10,0x00);
	tp_i2c_write(g_tp_i2c,0x11,0x00);
	tp_i2c_write(g_tp_i2c,0x12,0x00);
	tp_i2c_write(g_tp_i2c,0x13,0x00);
	tp_i2c_write(g_tp_i2c,0x14,0x09);
	tp_i2c_write(g_tp_i2c,0x15,0xb5);
	tp_i2c_write(g_tp_i2c,0x16,0x83);
	tp_i2c_write(g_tp_i2c,0x17,0x00);
	tp_i2c_write(g_tp_i2c,0x18,0x21);   //16K
	tp_i2c_write(g_tp_i2c,0x19,0x1f);  //
	tp_i2c_write(g_tp_i2c,0x1A,0x15);
	tp_i2c_write(g_tp_i2c,0x1B,0x01);
	tp_i2c_write(g_tp_i2c,0x1C,0x08);
	tp_i2c_write(g_tp_i2c,0x1D,0x00);
	tp_i2c_write(g_tp_i2c,0x1E,0x04);
	tp_i2c_write(g_tp_i2c,0x1F,0x0F);

	tp_i2c_write(g_tp_i2c,0x20,0x19);
	tp_i2c_write(g_tp_i2c,0x21,0x00);
	tp_i2c_write(g_tp_i2c,0x22,0x00);
	tp_i2c_write(g_tp_i2c,0x23,0x00);
	tp_i2c_write(g_tp_i2c,0x24,0x00);
	tp_i2c_write(g_tp_i2c,0x25,0x00);
	tp_i2c_write(g_tp_i2c,0x26,0x00);
	tp_i2c_write(g_tp_i2c,0x27,0x00);
	tp_i2c_write(g_tp_i2c,0x28,0x00);
	tp_i2c_write(g_tp_i2c,0x29,0x00);
	tp_i2c_write(g_tp_i2c,0x2A,0x00);
	tp_i2c_write(g_tp_i2c,0x2B,0x00);
	tp_i2c_write(g_tp_i2c,0x2C,0x00);
	tp_i2c_write(g_tp_i2c,0x2D,0x00);
	tp_i2c_write(g_tp_i2c,0x2E,0x00);
	tp_i2c_write(g_tp_i2c,0x2F,0x00);

	tp_i2c_write(g_tp_i2c,0x30,0x00);
	tp_i2c_write(g_tp_i2c,0x31,0x00);
	tp_i2c_write(g_tp_i2c,0x32,0x00);
	tp_i2c_write(g_tp_i2c,0x33,0x00);
	tp_i2c_write(g_tp_i2c,0x34,0x55);
	tp_i2c_write(g_tp_i2c,0x35,0x55);
	tp_i2c_write(g_tp_i2c,0x36,0x55);
	tp_i2c_write(g_tp_i2c,0x37,0x20);
	tp_i2c_write(g_tp_i2c,0x38,0x38);
	tp_i2c_write(g_tp_i2c,0x39,0x88);
	tp_i2c_write(g_tp_i2c,0x3A,0x88);
	tp_i2c_write(g_tp_i2c,0x3B,0x08);
	tp_i2c_write(g_tp_i2c,0x3C,0x00);
	tp_i2c_write(g_tp_i2c,0x3D,0x01);
	tp_i2c_write(g_tp_i2c,0x3E,0x00);
	tp_i2c_write(g_tp_i2c,0x3F,0x00);

	tp_i2c_write(g_tp_i2c,0x40,0x40);
	tp_i2c_write(g_tp_i2c,0x41,0x02);
	tp_i2c_write(g_tp_i2c,0x42,0x80);
	tp_i2c_write(g_tp_i2c,0x43,0x02);
	tp_i2c_write(g_tp_i2c,0x44,0x80);
	tp_i2c_write(g_tp_i2c,0x45,0x02);
	tp_i2c_write(g_tp_i2c,0x46,0x80);
	tp_i2c_write(g_tp_i2c,0x47,0x02);
	tp_i2c_write(g_tp_i2c,0x48,0x80);
	tp_i2c_write(g_tp_i2c,0x49,0x02);
	tp_i2c_write(g_tp_i2c,0x4A,0x80);

	for (i=0;i<0xff;i++) {
		printk("reg:%x data:%x \n",i,tp_i2c_read(g_tp_i2c,i));
	}

	return 0;

}

int tp28xx_20chn_module_init(void)
{
	u32 i;
	tp_i2c_write(g_tp_i2c,0x40,0x40);

	tp_i2c_write(g_tp_i2c,0x00,0x01);
	tp_i2c_write(g_tp_i2c,0x01,0x02);
	tp_i2c_write(g_tp_i2c,0x02,0x03);
	tp_i2c_write(g_tp_i2c,0x03,0x04);
	tp_i2c_write(g_tp_i2c,0x04,0x05);
	tp_i2c_write(g_tp_i2c,0x05,0x06);
	tp_i2c_write(g_tp_i2c,0x06,0x07);
	tp_i2c_write(g_tp_i2c,0x07,0x08);
	tp_i2c_write(g_tp_i2c,0x08,0x09);
	tp_i2c_write(g_tp_i2c,0x09,0x0A);
	tp_i2c_write(g_tp_i2c,0x0A,0x0B);
	tp_i2c_write(g_tp_i2c,0x0B,0x0C);
	tp_i2c_write(g_tp_i2c,0x0C,0x0D);
	tp_i2c_write(g_tp_i2c,0x0D,0x0E);
	tp_i2c_write(g_tp_i2c,0x0E,0x0F);
	tp_i2c_write(g_tp_i2c,0x0F,0x10);

	tp_i2c_write(g_tp_i2c,0x10,0x11);
	tp_i2c_write(g_tp_i2c,0x11,0x12);
	tp_i2c_write(g_tp_i2c,0x12,0x13);
	tp_i2c_write(g_tp_i2c,0x13,0x14);
	tp_i2c_write(g_tp_i2c,0x14,0x09);
	tp_i2c_write(g_tp_i2c,0x15,0xb5);
	tp_i2c_write(g_tp_i2c,0x16,0x83);
	tp_i2c_write(g_tp_i2c,0x17,0x00);
	tp_i2c_write(g_tp_i2c,0x18,0x31);	//AMD 16K
	tp_i2c_write(g_tp_i2c,0x19,0x1f);  //
	tp_i2c_write(g_tp_i2c,0x1A,0x15);
	tp_i2c_write(g_tp_i2c,0x1B,0x01);
	tp_i2c_write(g_tp_i2c,0x1C,0x08);
	tp_i2c_write(g_tp_i2c,0x1D,0x00);
	tp_i2c_write(g_tp_i2c,0x1E,0x04);
	tp_i2c_write(g_tp_i2c,0x1F,0x0F);

	tp_i2c_write(g_tp_i2c,0x20,0x19);
	tp_i2c_write(g_tp_i2c,0x21,0x00);
	tp_i2c_write(g_tp_i2c,0x22,0x00);
	tp_i2c_write(g_tp_i2c,0x23,0x00);
	tp_i2c_write(g_tp_i2c,0x24,0x00);
	tp_i2c_write(g_tp_i2c,0x25,0x00);
	tp_i2c_write(g_tp_i2c,0x26,0x00);
	tp_i2c_write(g_tp_i2c,0x27,0x00);
	tp_i2c_write(g_tp_i2c,0x28,0x00);
	tp_i2c_write(g_tp_i2c,0x29,0x00);
	tp_i2c_write(g_tp_i2c,0x2A,0x00);
	tp_i2c_write(g_tp_i2c,0x2B,0x00);
	tp_i2c_write(g_tp_i2c,0x2C,0x00);
	tp_i2c_write(g_tp_i2c,0x2D,0x00);
	tp_i2c_write(g_tp_i2c,0x2E,0x00);
	tp_i2c_write(g_tp_i2c,0x2F,0x00);

	tp_i2c_write(g_tp_i2c,0x30,0x00);
	tp_i2c_write(g_tp_i2c,0x31,0x00);
	tp_i2c_write(g_tp_i2c,0x32,0x00);
	tp_i2c_write(g_tp_i2c,0x33,0x00);
	tp_i2c_write(g_tp_i2c,0x34,0x55);
	tp_i2c_write(g_tp_i2c,0x35,0x55);
	tp_i2c_write(g_tp_i2c,0x36,0x55);
	tp_i2c_write(g_tp_i2c,0x37,0x20);
	tp_i2c_write(g_tp_i2c,0x38,0x38);
	tp_i2c_write(g_tp_i2c,0x39,0x88);
	tp_i2c_write(g_tp_i2c,0x3A,0x88);
	tp_i2c_write(g_tp_i2c,0x3B,0x08);
	tp_i2c_write(g_tp_i2c,0x3C,0x00);
	tp_i2c_write(g_tp_i2c,0x3D,0x01);
	tp_i2c_write(g_tp_i2c,0x3E,0x00);
	tp_i2c_write(g_tp_i2c,0x3F,0x00);

	tp_i2c_write(g_tp_i2c,0x40,0x40);
	tp_i2c_write(g_tp_i2c,0x41,0x02);
	tp_i2c_write(g_tp_i2c,0x42,0x80);
	tp_i2c_write(g_tp_i2c,0x43,0x02);
	tp_i2c_write(g_tp_i2c,0x44,0x80);
	tp_i2c_write(g_tp_i2c,0x45,0x02);
	tp_i2c_write(g_tp_i2c,0x46,0x80);
	tp_i2c_write(g_tp_i2c,0x47,0x02);
	tp_i2c_write(g_tp_i2c,0x48,0x80);
	tp_i2c_write(g_tp_i2c,0x49,0x02);
	tp_i2c_write(g_tp_i2c,0x4A,0x80);

	for (i=0;i<0xff;i++) {
		printk("reg:%x data:%x \n",i,tp_i2c_read(g_tp_i2c,i));
	}

	return 0;

}

void sample_code(void)
{
	printk(KERN_INFO "***enter %s***\n",__func__);
	tp_i2c_client_init();
	tp28xx_module_init();
}
void sample_20chn_code(void)
{
	printk(KERN_INFO "***enter %s***\n",__func__);
	tp_i2c_client_init();
	tp28xx_20chn_module_init();
}



