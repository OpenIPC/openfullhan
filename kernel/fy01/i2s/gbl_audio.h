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

#ifndef __MOLCHIP_AUDIO__
#define __MOLCHIP_AUDIO__

#include <linux/dmaengine.h>
#include <linux/cdev.h>
#include <linux/wait.h>
#include <linux/spinlock.h>
#include <linux/interrupt.h>
#include <linux/dma/mc_dma64.h>

#ifdef CONFIG_DEBUG_FS
#define __static__
#else
#define __static__	static
#endif

#define I2S_INFO_LEVEL	1

#ifdef CONFIG_DEBUG_FS
extern int i2s_dbgfs_log;
#endif

#ifdef CONFIG_DEBUG_FS
#define i2s_printk(fmt, ...)         							\
  if (I2S_INFO_LEVEL == i2s_dbgfs_log) {                  		\
    printk(fmt, ##__VA_ARGS__);                      			\
  } else {                  									\
    do{}while(0);												\
  }
#else
#define i2s_printk(fmt, ...)  	do{}while(0)
#endif



#define I2S_MODULE_RESET	0x8

#define I2S0_RST_OFFSET			11
#define I2S1_RST_OFFSET			12
#define I2S2_RST_OFFSET			13
#define I2S3_RST_OFFSET			19

#define I2S_STOP_STATE		0
#define I2S_WORK_STATE		1

#define MAX_LINK_BUF_NODE	3		 /*A/B/C Buffer Nodes*/
#define MAX_LINK_BUF_SIZE	0x6400   	/*A/B/C Buffer Size*/

#define MAX_CHN			20	 /*Max Channle num for AMD mode AD*/

#define MAX_BUF_CNT		64   /*Max Buffer num in queue*/

#define FS_8K 	8000
#define FS_16K 	16000
#define FS_32K 	32000
#define FS_48K 	48000

#define HDMI_TEST_BUF	0x1E0000

/*used for DMA linklist A/B/C buffer*/
struct i2s_buf_ctrl{
	u32	link_buf;
	u8 	link_buf_stat; /*idle,full,busy state*/
	u8  link_buf_dirty; //0-buffer clean 1-buffer dirty
};

struct i2s_chn_buf_item{
	u8 chn_id;
	u32 size;
	u32 usr_addr;
	u32 phy_addr;
};

struct i2s_mix_buf_item{
	u32 size;
	u32 usr_addr;
	u32 phy_addr;
};

struct i2s_user_chn_buf{
	u8 chn_id;
	u32 size;
	u32 usr_addr;
};

struct i2s_user_mix_buf{
	u32 size;
	u32 usr_addr;
};


/*buffer info struct*/
struct i2s_buf_info{
	u8 state;
	union{
		struct i2s_chn_buf_item chn_buf_s;
		struct i2s_mix_buf_item mix_buf_s;
	}i2s_buf_item;
	struct list_head hook;
};

struct i2s_time_stamp{
	u32 state;
	u32 phy_addr;
	u64 pts;
};
struct i2s_mem_s {
	void *vir_addr;
	dma_addr_t phy_addr;
};

struct i2s_buf_queue{
	u8			idle_buf_cnt;
	u8			unmap_buf_cnt;
	spinlock_t q_spin_lock;  /*for idle_buf and busy buf,buf_status*/
	struct list_head	idle_buf;
	spinlock_t unmap_spin_lock;
	struct list_head	unmap_buf;
};

struct molchip_i2s {
	struct device *dev;
	void __iomem *base;
	void __iomem *phy_base;
	struct clk *ap_peri_i2s;
	struct clk *ap_peri_apb_i2s;
	struct clk *ap_sys_clk_top;
	struct regmap *ap_apb_reg;
	int i2s_irq;
	int id;  /*i2s-0,i2s-1,i2s-2,i2s-3*/
	struct mutex i2s_mutex;
	struct cdev i2s_cdev;
	struct tasklet_struct i2s_tasklet;
	struct task_struct *i2s_thread;
	/*hook*/
	struct i2s_buf_queue chn_buf_list[MAX_CHN];
	struct i2s_buf_queue mix_buf_list;


	u32 i2s_main_clk;
	u32 i2s_fs_rate;   /*FS_8K,FS_16K*/
	u8 i2s_chn_num;    /*CHN_NUM*/
	u8 i2s_chn_width;  /*CHN_8WIDTH,CHN_16WIDTH*/
	u8 i2s_is_slave;
	u8 i2s_start;
	u32 i2s_bus_width;
	u8 i2s_clk_div;
	u8 i2s_rtx_mode;    /*RXF_MODE/TXF_MODE used*/
	u8 i2s_data_format;		//0 -- mix 1--every channel
	u8 i2s_is_working;

	u8 i2s_need_resume;
	u8 i2s_tasklet_complete;

	u32 i2s_node_ptr;

	u32 cur_buf_size;
	u32 usr_buf_size;
	u32 is_need_flush;
	u32 is_flushing;
	u32 i2s_chn_byte;
	u32 chn_buf_ptr[MAX_CHN];
	u32 chn_buf_src[MAX_CHN];
	u32 mix_buf_ptr;
	u32 phy_mix_buf_ptr;
	u32 mix_buf_src;
	struct i2s_buf_info chn_info[MAX_CHN][MAX_BUF_CNT];
	struct i2s_buf_info mix_info[MAX_BUF_CNT];

	u32 pcm_signed_format;   //0-- signed format 1-- non-signed format
	u32 i2s_fix_pop;         //0-- no need fix  1-- need fix pop sound issue
	u32 i2s_volume_gain;
	u32 i2s_volume_ptr;

	u32 chn_cpy_byte;
	u32 bus_cpy_byte;

	struct i2s_buf_info* mix_buf_info;
	struct i2s_buf_info* chn_buf_info[MAX_CHN];

	u32 i2s_time_stamp_idx;
	u32 i2s_user_time_stamp_mixidx;
	u32 i2s_user_time_stamp_chnidx[MAX_CHN];
	struct i2s_time_stamp chn_time_stamp[MAX_CHN][MAX_BUF_CNT];
	struct i2s_time_stamp mix_time_stamp[MAX_BUF_CNT];

	struct completion rtx_done;
	struct completion unmap_proc;
	struct spinlock	rxf_spinlock;
	struct spinlock	time_stamp_spinlock;
	wait_queue_head_t rtx_queue;
	//dma engine
//	struct i2s_mem_s record_buf;
//	struct i2s_mem_s play_buf;
	struct i2s_mem_s pcm_dma_buf;


	struct mc_dma_module *pcm_dma;
	int link_node;
	size_t dma_link_buf_size;
	struct i2s_buf_ctrl record_buf_ctl[MAX_LINK_BUF_NODE];
	struct i2s_buf_ctrl playback_buf_ctl[MAX_LINK_BUF_NODE];

	u32 i2s_buf_event;
	u32 test_buf_ptr;
	u32 test_buf_cnt;
	u32 test_buf_size;
	u32 test_buf_cpy;



#ifdef CONFIG_DEBUG_FS
	struct dentry *i2s_debugfs_dir;
#endif
};
struct i2s_info{
	int id;
	u32 i2s_main_clk;
	u32 i2s_fs_rate;
	u8 i2s_chn_num;
	u8 i2s_chn_width;
	u8 i2s_is_slave;
	u8 i2s_start;
	u32 i2s_bus_width;
	u8 i2s_clk_div;
	u8 i2s_rtx_mode;
	u8 i2s_data_format;

	u32 i2s_node_ptr;
	u32 cur_buf_size;
	u32 usr_buf_size;

	u32 is_need_flush;
	u32 chn_buf_ptr[MAX_CHN];
	u32 chn_buf_src[MAX_CHN];
	u32 mix_buf_ptr;
	u32 mix_buf_src;

	u32 chn_cpy_byte;
	u32 bus_cpy_byte;

//	struct i2s_mem_s record_buf;
//	struct i2s_mem_s play_buf;
//	struct i2s_mem_s pcm_dma_buf;

//	struct i2s_buf_ctrl record_buf_ctl[MAX_LINK_BUF_NODE];
//	struct i2s_buf_ctrl playback_buf_ctl[MAX_LINK_BUF_NODE];

#ifdef I2S_DEBUG_MODE    //just for debug
	u32 i2s_buf_event;
	u32 test_buf_ptr;
	u32 test_buf_cnt;
	u32 test_buf_size;

#endif

};


enum{
	I2S_IDX0 = 0,
	I2S_IDX1,
	I2S_IDX2,
	I2S_IDX3
};

enum{
	MIX_DATA_FORMAT = 0,
	CHN_DATA_FORMAT,
};

enum{
	CHN_NUM_1 = 0x1,
	CHN_NUM_2 = 0x2,
	CHN_NUM_4 = 0x4,
	CHN_NUM_8 = 0x8,
	CHN_NUM_16 = 0x10,
	CHN_NUM_20 = 0x14
};

enum{
	CHN_8WIDTH = 8,
	CHN_16WIDTH = 16,
	CHN_32WIDTH = 32,
};

enum{
	IS_MASTER = 0,
	IS_SLAVE,
};

enum{
	I2S_SUSPEND = 0,
	I2S_RESUME,
};
enum{
	I2S_CHN_CMD = 0,
	I2S_CLK_DIV,
};

enum{
	RTX_IDLE = 0,
	RXF_MODE,
	TXF_MODE,
	RTX_MODE,
};

enum{
	BUF_IDLE = 0,    //idle, can be use
	BUF_FULL,		//buffer full, ready to use
	BUF_BUSY,       //user are copying the data from buf
	BUF_INVALID,    //invalid state
};

enum{
	IDLE_STAT = 0,    //idle, can be use
	READY_STAT,		//ready to use
	INVALID_STAT,    //invalid state
};

enum{
	BUF_CLEAN = 0,
	BUF_DIRTY,
};

typedef enum{
	AI2S_SET_FS,             //sample rate
	AI2S_SET_CHN_NUM,        //channel num
	AI2S_SET_CHN_WIDTH,      //bus width of a channel, 8/16 bits
	AI2S_SET_CMD,			//config cmd for bus width or master clk
	AI2S_SET_SLAVE,			//master/slave mode
	AI2S_SET_TXRX_MODE, 	//0: idle 1: record 2 :playback 3:rsvd
	AI2S_START_WORK,			//i2s start work
	AI2S_SET_DATA_FORMAT,		//i2s set mix/channel data format
	AI2S_SOFT_RST,				//i2s module soft reset
	AI2S_ENQUEUE_BUF,			//i2s buffer enque
	AI2S_GET_INFO,			//get i2s driver config info
	AI2S_QUEUE_TEST,		//test enqueue & dequeue
	AI2S_SET_DMA_LINK_SIZE,	//set dma link buffer size
	AI2S_GET_TIME_STAMP,	//get time stamp
	AI2S_SET_VOLUME_CNT,    //set volume cnt to fix pop sound issue
	AI2S_SET_SIGNED_FORMAT, //set signed/non-signed data format


	//test mode command
	AI2S_MEM_ALLOC,			//malloc a big buffer,just for debug
	AI2S_MEM_FREE,			//free a big buffer,just for debug
	AI2S_TEST_BUF_ENQUEUE,		//enque play buffer,just for debug
	AI2S_MEM_CPY,				//data copy,just for debug


}i2s_cmd;

typedef struct{
	u32 param_size;
	union{
		u32 fs_rate;  //8K:8000  16K:16000 32K:32000 48K:48000
		u32 dma_link_size; //config dma link buffer size
		u32 volume_level;   //set volume cnt
		u8 chn_num;   // 2,4,8,16,20 channel
		u8 chn_width; // 8/16/32 bits
		u8 is_slave;   //0: Master  1: Slave
		u8 set_param; // 0: mix channnel bits 1: sck, only for master
		u8 cur_chn; // channel to record
		u8 i2s_start; // 0: stop  1: start
		u8 i2s_rxt_mode;  //1:rx 2:tx
		u8 i2s_data_format; //0:mix  1:channel
	}param;
}i2s_parameter;

typedef struct{
	u32 chn_id;
	struct i2s_time_stamp pts_info;
}audio_time_stamp;

#ifdef CONFIG_DEBUG_FS
u32 i2s_get_hdmi_base(void);
#endif

#endif
