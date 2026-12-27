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
#include <linux/regmap.h>
#include <linux/mfd/syscon.h>
#include <linux/list.h>
#include <linux/err.h>
#include <linux/interrupt.h>
#include <linux/iommu.h>
#include <linux/device.h>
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
#include <linux/ktime.h>
#include <linux/time.h>
#include <linux/timekeeping.h>
#include <linux/delay.h>
#include <linux/notifier.h>
#include <linux/spinlock.h>
#include <linux/mm.h>
#include <linux/io.h>
#include <asm/mmu.h>
#include <linux/mmu_context.h>
#include <linux/poll.h>
#include <linux/dma/mc_dma64.h>




#include "regs_i2s.h"
#include "gbl_audio.h"
#include "i2s_dma.h"


#ifdef CONFIG_MOLCHIP_DFS
#include "tp_com.h"
#endif

#define I2S_DEBUG		0

#define INVALID_ADDR	0xFFFFFFFF

#define MAX_TEST_BUF_CNT	100
struct i2s_mem_s mix_data[MAX_TEST_BUF_CNT];
struct i2s_mem_s chn_data[MAX_CHN][MAX_TEST_BUF_CNT];


#define DDR_HEAD_ADDR	0x80000000
#define DDR_TAIL_ADDR	0xA0000000

__static__ inline void molchip_write_reg(struct molchip_i2s *i2s, int reg, u32 val)
{
	writel(val, i2s->base + reg);
}

__static__ inline u32 molchip_read_reg(struct molchip_i2s *i2s, int reg)
{
	return readl(i2s->base + reg);
}


irqreturn_t i2s_irq_handler(int irq, void *priv)
{

	return IRQ_HANDLED;
}

__static__ u64 i2s_get_timestamp(void)
{
	u64 timenow;

	timenow = sched_clock();

	do_div(timenow,1000);

	return timenow;
}

__static__ void i2s_time_stamp_state_clear(struct molchip_i2s* i2s)
{
	int i,j;
	unsigned long flags;

	spin_lock_irqsave(&i2s->time_stamp_spinlock,flags);
	i2s->i2s_time_stamp_idx = 0;
	i2s->i2s_user_time_stamp_mixidx = 0;

	for(i=0;i<MAX_CHN;i++){
		i2s->i2s_user_time_stamp_chnidx[i] = 0;
	}

	for(i=0; i<MAX_CHN; i++)
		for(j=0; j<MAX_BUF_CNT; j++){
			i2s->chn_time_stamp[i][j].state = IDLE_STAT;
			i2s->chn_time_stamp[i][j].phy_addr = 0;
			i2s->chn_time_stamp[i][j].pts = 0;
	}

	for(j=0; j<MAX_BUF_CNT; j++){
		i2s->mix_time_stamp[j].state = IDLE_STAT;
		i2s->mix_time_stamp[j].phy_addr = 0;
		i2s->mix_time_stamp[j].pts = 0;
	}
	spin_unlock_irqrestore(&i2s->time_stamp_spinlock,flags);

}

__static__ struct i2s_buf_info* i2s_idle_buf_deque(struct molchip_i2s* i2s,u8 chn_id)
{
	struct i2s_buf_info* bufinfo = NULL;
	unsigned long flags;

	if (CHN_DATA_FORMAT == i2s->i2s_data_format) {
		spin_lock_irqsave(&i2s->chn_buf_list[chn_id].q_spin_lock, flags);

		if (i2s->chn_buf_list[chn_id].idle_buf_cnt) {
			bufinfo = list_first_entry(&i2s->chn_buf_list[chn_id].idle_buf,struct i2s_buf_info,hook);
			list_del_init(&bufinfo->hook);
			i2s->chn_buf_list[chn_id].idle_buf_cnt--;
		}

		spin_unlock_irqrestore(&i2s->chn_buf_list[chn_id].q_spin_lock, flags);

	} else if (MIX_DATA_FORMAT == i2s->i2s_data_format) {
		spin_lock_irqsave(&i2s->mix_buf_list.q_spin_lock,flags);

		if (i2s->mix_buf_list.idle_buf_cnt) {
			bufinfo = list_first_entry(&i2s->mix_buf_list.idle_buf,struct i2s_buf_info,hook);
			list_del_init(&bufinfo->hook);
			i2s->mix_buf_list.idle_buf_cnt--;
		}

		spin_unlock_irqrestore(&i2s->mix_buf_list.q_spin_lock,flags);

	} else {
		dev_err(i2s->dev,"err data format!\n");
	}
	return bufinfo;
}
__static__ int i2s_idle_buf_enque(struct molchip_i2s* i2s,struct i2s_user_chn_buf* chn_buf_s,struct i2s_user_mix_buf* mix_buf_s)
{
	unsigned long flags;
	int rtn=0;
	u32 index=0;
	u32 bufinfo_idx= 0;
	struct i2s_buf_info *i2s_buf_s = NULL;

	if (CHN_DATA_FORMAT == i2s->i2s_data_format) {
		index = i2s->chn_buf_list[chn_buf_s->chn_id].idle_buf_cnt;
		if (index >= MAX_BUF_CNT) {
			dev_err(i2s->dev,"idle:chn-%d cnt-%d\n",chn_buf_s->chn_id,i2s->chn_buf_list[chn_buf_s->chn_id].idle_buf_cnt);
//			panic("too many buffer in idle chn queue!\n");
			rtn = -EAGAIN;
			goto exit;
		}

		for(bufinfo_idx = 0; bufinfo_idx< MAX_BUF_CNT; bufinfo_idx++) {
			if(BUF_IDLE == i2s->chn_info[chn_buf_s->chn_id][bufinfo_idx].state) {
				i2s_buf_s =  &i2s->chn_info[chn_buf_s->chn_id][bufinfo_idx];
				goto chn_idle_valid_buf;
			}
		}

		if(NULL == i2s_buf_s) {
			dev_err(i2s->dev,"no valid buffer in idle chn info!\n");
			rtn = -EAGAIN;
			return rtn;
		}

chn_idle_valid_buf:
		i2s_buf_s->state = BUF_BUSY;
		i2s_buf_s->i2s_buf_item.chn_buf_s.chn_id = chn_buf_s->chn_id;
		i2s_buf_s->i2s_buf_item.chn_buf_s.size = chn_buf_s->size;
#if 0
		i2s_buf_s->i2s_buf_item.chn_buf_s.usr_addr = chn_buf_s->usr_addr;
#else
		if ( (chn_buf_s->usr_addr >= DDR_HEAD_ADDR) && (chn_buf_s->usr_addr < DDR_TAIL_ADDR) ) {
			if(0 != i2s_buf_s->i2s_buf_item.chn_buf_s.size % (i2s->dma_link_buf_size/i2s->i2s_chn_num)) {
				dev_err(i2s->dev,"usr chn buffer not align, size:%x\n",i2s_buf_s->i2s_buf_item.chn_buf_s.size);
				rtn = -EAGAIN;
				goto exit;
			}
			i2s_buf_s->i2s_buf_item.chn_buf_s.phy_addr = chn_buf_s->usr_addr;
			i2s_buf_s->i2s_buf_item.chn_buf_s.usr_addr = (u32)arch_memremap_wb(chn_buf_s->usr_addr,chn_buf_s->size);
			if(0 == i2s_buf_s->i2s_buf_item.chn_buf_s.usr_addr) {
				dev_err(i2s->dev,"phy addr-%x memmap fail\n",chn_buf_s->usr_addr);
				rtn = -EAGAIN;
				goto exit;
			}
			i2s_printk("chn:phyaddr-%x viraddr-%x\n",i2s_buf_s->i2s_buf_item.chn_buf_s.phy_addr,
				i2s_buf_s->i2s_buf_item.chn_buf_s.usr_addr);
		} else {
			dev_err(i2s->dev,"err phy addr:%x\n",chn_buf_s->usr_addr);
			rtn = -EAGAIN;
			goto exit;
		}
#endif

		INIT_LIST_HEAD(&i2s_buf_s->hook);

		spin_lock_irqsave(&i2s->chn_buf_list[chn_buf_s->chn_id].q_spin_lock, flags);
		list_add_tail(&i2s_buf_s->hook, &i2s->chn_buf_list[chn_buf_s->chn_id].idle_buf);
		i2s->chn_buf_list[chn_buf_s->chn_id].idle_buf_cnt++;
		spin_unlock_irqrestore(&i2s->chn_buf_list[chn_buf_s->chn_id].q_spin_lock, flags);

		return 0;

	} else if (MIX_DATA_FORMAT == i2s->i2s_data_format) {
		index = i2s->mix_buf_list.idle_buf_cnt;
		if (index >= MAX_BUF_CNT) {
			dev_err(i2s->dev,"idle:mix cnt-%d\n",i2s->mix_buf_list.idle_buf_cnt);
//			panic("too many buffer in idle mix queue!\n");
			rtn = -EAGAIN;
			goto exit;
		}

		for(bufinfo_idx = 0; bufinfo_idx< MAX_BUF_CNT; bufinfo_idx++) {
			if(BUF_IDLE == i2s->mix_info[bufinfo_idx].state) {
				i2s_buf_s = &i2s->mix_info[bufinfo_idx];
				goto mix_idle_valid_buf;
			}
		}

		if(NULL == i2s_buf_s) {
			dev_err(i2s->dev,"no valid buffer in idle mix info!\n");
			rtn = -EAGAIN;
			return rtn;
		}

mix_idle_valid_buf:
		i2s_buf_s->state = BUF_BUSY;

		i2s_buf_s->i2s_buf_item.mix_buf_s.size = mix_buf_s->size;
#if 0
		i2s_buf_s->i2s_buf_item.mix_buf_s.usr_addr = mix_buf_s->usr_addr;
		i2s_buf_s->i2s_buf_item.mix_buf_s.phy_addr = phy_addr[idx_ptr];
#else
		if ( (mix_buf_s->usr_addr >= DDR_HEAD_ADDR) && (mix_buf_s->usr_addr < DDR_TAIL_ADDR) ) {
			if(0 != i2s_buf_s->i2s_buf_item.mix_buf_s.size % i2s->dma_link_buf_size) {
				dev_err(i2s->dev,"usr mix buffer not align, size:%x\n",i2s_buf_s->i2s_buf_item.mix_buf_s.size);
				rtn = -EAGAIN;
				goto exit;
			}
			i2s_buf_s->i2s_buf_item.mix_buf_s.phy_addr = mix_buf_s->usr_addr;
			i2s_buf_s->i2s_buf_item.mix_buf_s.usr_addr = (u32)arch_memremap_wb(mix_buf_s->usr_addr,mix_buf_s->size);
			if(0 == i2s_buf_s->i2s_buf_item.mix_buf_s.usr_addr) {
				dev_err(i2s->dev,"phy addr-%x memmap fail\n",mix_buf_s->usr_addr);
				rtn = -EAGAIN;
				goto exit;
			}
			i2s_printk("i2s%d mix:phy-%x vir-%x\n",i2s->id,i2s_buf_s->i2s_buf_item.mix_buf_s.phy_addr,
				i2s_buf_s->i2s_buf_item.mix_buf_s.usr_addr);
		} else {
			dev_err(i2s->dev,"err phy addr:%x\n",mix_buf_s->usr_addr);
			rtn = -EAGAIN;
			goto exit;
		}

#endif

		INIT_LIST_HEAD(&i2s_buf_s->hook);

		spin_lock_irqsave(&i2s->mix_buf_list.q_spin_lock, flags);
		list_add_tail(&i2s_buf_s->hook, &i2s->mix_buf_list.idle_buf);
		i2s->mix_buf_list.idle_buf_cnt++;
		spin_unlock_irqrestore(&i2s->mix_buf_list.q_spin_lock, flags);

		return 0;
	} else {
		dev_err(i2s->dev,"err data format!\n");
		rtn = -EAGAIN;
		goto exit;
	}

exit:

	return rtn;
}

__static__ int i2s_flush_bufinfo(struct molchip_i2s* i2s)
{
	u32 i;
	int rtn=-EAGAIN;
	unsigned long flags;
	struct i2s_buf_info* bufinfo=NULL;
	spin_lock_irqsave(&i2s->rxf_spinlock, flags);
	if (CHN_DATA_FORMAT == i2s->i2s_data_format) {
		i2s->usr_buf_size = 0;
		for (i=0; i<i2s->i2s_chn_num; i++) {
			if(i2s->is_flushing)
				bufinfo = NULL;
			else
				bufinfo = i2s_idle_buf_deque(i2s,i);
			if (NULL != bufinfo) {
				i2s->usr_buf_size = bufinfo->i2s_buf_item.chn_buf_s.size;
				i2s->chn_buf_ptr[i] = bufinfo->i2s_buf_item.chn_buf_s.usr_addr;
				i2s->chn_buf_src[i] = i2s->chn_buf_ptr[i];
				i2s->is_need_flush = 0;  //once pop vaild buf, change flush state
				rtn = 0;				//flush valid buffer
			} else {
				i2s->chn_buf_ptr[i] = 0;
				i2s->chn_buf_src[i] = 0;
			}
			i2s->chn_buf_info[i] = bufinfo;
		}
	} else if (MIX_DATA_FORMAT == i2s->i2s_data_format) {
		if(i2s->is_flushing)
			bufinfo = NULL;
		else
			bufinfo = i2s_idle_buf_deque(i2s,0);

		if (NULL != bufinfo) {
			i2s->usr_buf_size = bufinfo->i2s_buf_item.mix_buf_s.size;
			i2s->mix_buf_ptr = bufinfo->i2s_buf_item.mix_buf_s.usr_addr;
#ifdef I2S_DEBUG_MODE
			i2s->test_buf_ptr--;
#endif
			i2s_printk("i2s%d flush mix_ptr:%x\n",i2s->id,i2s->mix_buf_ptr);
			if (TXF_MODE == i2s->i2s_rtx_mode)
				i2s->phy_mix_buf_ptr = bufinfo->i2s_buf_item.mix_buf_s.phy_addr;
			i2s->mix_buf_src = i2s->mix_buf_ptr;
			i2s->is_need_flush = 0;  //once pop vaild buf, change flush state
			rtn = 0;
		} else {
			i2s->mix_buf_ptr = 0;
			i2s->mix_buf_src = 0;
			i2s->usr_buf_size = 0;
		}

		i2s->mix_buf_info = bufinfo;

	}
	spin_unlock_irqrestore(&i2s->rxf_spinlock, flags);

	return rtn;

}
__static__ int i2s_flush_buf_queue(struct molchip_i2s* i2s)
{
	u32 i;
	int rtn=-EAGAIN;
	struct i2s_buf_info* bufinfo=NULL;
	if (CHN_DATA_FORMAT == i2s->i2s_data_format) {
		for (i=0; i<i2s->i2s_chn_num; i++) {
			bufinfo = i2s_idle_buf_deque(i2s,i);
			if (NULL != bufinfo) {
				iounmap((void *)bufinfo->i2s_buf_item.chn_buf_s.usr_addr);
				bufinfo->state = BUF_IDLE;
				rtn = 0;				//flush valid buffer
			}
		}

	} else if (MIX_DATA_FORMAT == i2s->i2s_data_format) {
		bufinfo = i2s_idle_buf_deque(i2s,0);

		if (NULL != bufinfo) {
			iounmap((void *)bufinfo->i2s_buf_item.mix_buf_s.usr_addr);
			bufinfo->state = BUF_IDLE;
			rtn = 0;
		}
	}

	return rtn;

}


__static__ int i2s_unmap_buf_enque(struct molchip_i2s* i2s,struct i2s_buf_info* info)
{
	unsigned long flags;
	int rtn=0;
	u32 index=0;

	if (CHN_DATA_FORMAT == i2s->i2s_data_format) {

		index = i2s->chn_buf_list[info->i2s_buf_item.chn_buf_s.chn_id].unmap_buf_cnt;
		if (index >= MAX_BUF_CNT) {
			dev_err(i2s->dev,"unmap:chn-%d cnt-%d\n",index,info->i2s_buf_item.chn_buf_s.chn_id);
//			panic("too many buffer in unmap chn queue!\n");
			rtn = -EAGAIN;
			goto exit;
		}

		i2s->chn_buf_src[info->i2s_buf_item.chn_buf_s.chn_id] = 0;
		i2s->chn_buf_ptr[info->i2s_buf_item.chn_buf_s.chn_id] = 0;

		INIT_LIST_HEAD(&info->hook);

		spin_lock_irqsave(&i2s->chn_buf_list[info->i2s_buf_item.chn_buf_s.chn_id].unmap_spin_lock, flags);
		list_add_tail(&info->hook, &i2s->chn_buf_list[info->i2s_buf_item.chn_buf_s.chn_id].unmap_buf);
		i2s->chn_buf_list[info->i2s_buf_item.chn_buf_s.chn_id].unmap_buf_cnt++;
		spin_unlock_irqrestore(&i2s->chn_buf_list[info->i2s_buf_item.chn_buf_s.chn_id].unmap_spin_lock, flags);

		return 0;

	} else if (MIX_DATA_FORMAT == i2s->i2s_data_format) {
		index = i2s->mix_buf_list.unmap_buf_cnt;

		if (index >= MAX_BUF_CNT) {
			dev_err(i2s->dev,"unmap: cnt-%d\n",index);
//			panic("too many buffer in unmap mix queue!\n");
			rtn = -EAGAIN;
			goto exit;
		}


		i2s->mix_buf_src = 0;
		i2s->mix_buf_ptr = 0;

		INIT_LIST_HEAD(&info->hook);

		spin_lock_irqsave(&i2s->mix_buf_list.unmap_spin_lock, flags);
		list_add_tail(&info->hook, &i2s->mix_buf_list.unmap_buf);
		i2s->mix_buf_list.unmap_buf_cnt++;
		spin_unlock_irqrestore(&i2s->mix_buf_list.unmap_spin_lock, flags);

		return 0;
	} else {
		dev_err(i2s->dev,"err data format!\n");
		rtn = -EAGAIN;
		goto exit;
	}

exit:
	return rtn;


}
__static__ struct i2s_buf_info* i2s_unmap_buf_deque(struct molchip_i2s* i2s,u8 chn_id)
{
	struct i2s_buf_info* bufinfo = NULL;
	unsigned long flags;

	if (CHN_DATA_FORMAT == i2s->i2s_data_format) {
		spin_lock_irqsave(&i2s->chn_buf_list[chn_id].unmap_spin_lock, flags);

		if (i2s->chn_buf_list[chn_id].unmap_buf_cnt) {
			bufinfo = list_first_entry(&i2s->chn_buf_list[chn_id].unmap_buf,struct i2s_buf_info,hook);
			list_del_init(&bufinfo->hook);
			i2s->chn_buf_list[chn_id].unmap_buf_cnt--;
		}

		spin_unlock_irqrestore(&i2s->chn_buf_list[chn_id].unmap_spin_lock, flags);


	} else if (MIX_DATA_FORMAT == i2s->i2s_data_format) {
		spin_lock_irqsave(&i2s->mix_buf_list.unmap_spin_lock,flags);

		if (i2s->mix_buf_list.unmap_buf_cnt) {
			bufinfo = list_first_entry(&i2s->mix_buf_list.unmap_buf,struct i2s_buf_info,hook);
			list_del_init(&bufinfo->hook);
			i2s->mix_buf_list.unmap_buf_cnt--;
		}

		spin_unlock_irqrestore(&i2s->mix_buf_list.unmap_spin_lock,flags);

	} else {
		dev_err(i2s->dev,"err data format!\n");
	}
	return bufinfo;
}

//used to work around msb mode channel malposition,trac #160
//16/20 channel, channel width 16 bits
//2 channel,channel width 16 bits
void *i2s_chn_2byte_memcpy(void *dest, const void *src, size_t n)
{
	int i;
	int len = n >> 1;
	const u16 *s = src;
	u16 *d = dest;

	for (i = 0; i < len; i+=2) {
		d[i] = s[i+1];
		d[i+1] = s[i];
	}

	return dest;
}

//2 channel,channel width 8 bits
void *i2s_chn_byte_memcpy(void *dest, const void *src, size_t n)
{
	int i;
	const char *s = src;
	char *d = dest;

	for (i = 0; i < n; i+=4) {
		d[i]   = s[i+3];
		d[i+1] = s[i+2];
		d[i+2] = s[i+1];
		d[i+3] = s[i];
	}

	return dest;

}

void volume_signed_gain_calc(struct molchip_i2s* i2s,u8 *pcm_buf)
{
	short int i;
	short int idx;
	short int *buf_ptr;
	short int pcm_val;
	u8* buf = pcm_buf + 2;
	short int size = (short int)(i2s->dma_link_buf_size/i2s->bus_cpy_byte);


	buf_ptr = (short int*)buf;
	pcm_val =(short int)*buf_ptr;

	if(!pcm_val)
		return;

	for(i=0; i < size; i++) {
		buf_ptr = (short int*)buf;
		pcm_val =(short int)*buf_ptr;

		idx = (short int)i2s->i2s_volume_ptr;
		pcm_val = (short int)((idx * pcm_val)/((short int)i2s->i2s_volume_gain));

		*buf_ptr = pcm_val;
		buf += i2s->bus_cpy_byte;
		i2s->i2s_volume_ptr += 1;

		if(i2s->i2s_volume_ptr >= i2s->i2s_volume_gain)
			break;
	}

//	printk("%x %x %x\n",i2s->i2s_volume_ptr,buf,i2s->phy_mix_buf_ptr);

	return;

}



void volume_gradual_ctl(struct molchip_i2s* i2s, u8 *pcm_buf)
{

	if(i2s->i2s_fix_pop) {

		if(0 == i2s->i2s_volume_gain - i2s->i2s_volume_ptr)
			return;

		if(i2s->pcm_signed_format) {   //non-signed pcm
			//not used
		} else {   //signed pcm
			volume_signed_gain_calc(i2s,pcm_buf);
		}

	}



	return;
}

void mix_to_channel(struct molchip_i2s* i2s,dma_addr_t link_buf)
{
	u32 i=0,j=0;

	for (j = 0;j<i2s->dma_link_buf_size;) {
		for (i=0;i<i2s->i2s_chn_num;i+=2) {
			if (!(i2s->chn_buf_ptr[i+1])) {  //odd channel
				link_buf += i2s->chn_cpy_byte;
				goto even_chn;
			}

			memcpy((void *)(i2s->chn_buf_ptr[i+1]),(void*)link_buf,i2s->chn_cpy_byte);

			link_buf += i2s->chn_cpy_byte;
			i2s->chn_buf_ptr[i+1] += i2s->chn_cpy_byte;

even_chn:
			if (!(i2s->chn_buf_ptr[i])) {     //even channel
				link_buf += i2s->chn_cpy_byte;
				continue;
			}

			memcpy((void *)(i2s->chn_buf_ptr[i]),(void*)link_buf,i2s->chn_cpy_byte);

			link_buf += i2s->chn_cpy_byte;
			i2s->chn_buf_ptr[i] += i2s->chn_cpy_byte;
		}
		j += i2s->bus_cpy_byte;
		if(!(i2s->is_need_flush))  //no need flush then have buffer to store data, so ptr increase
			i2s->cur_buf_size += i2s->chn_cpy_byte;
	}

}

//used to work around msb mode channel malposition,trac #160
void mix_memcpy(struct molchip_i2s* i2s,void *dest, const void *src, size_t n)
{
	if((CHN_NUM_16 == i2s->i2s_chn_num) || (CHN_NUM_20 == i2s->i2s_chn_num)) {
		i2s_chn_2byte_memcpy(dest,src,n);
		volume_gradual_ctl(i2s,(u8 *)dest);
	} else {
		if(CHN_32WIDTH == i2s->i2s_chn_width) {
			memcpy(dest,src,n);
		} else if(CHN_16WIDTH == i2s->i2s_chn_width) {
			i2s_chn_2byte_memcpy(dest,src,n);
		}else {
			i2s_chn_byte_memcpy(dest,src,n);
		}
	}
}

__static__ int chn_rxf_task(struct molchip_i2s* i2s)
{
	u32 i=0;
	int rtn = 0;
	unsigned long flags;
	dma_addr_t link_buf;
	struct device *dev = i2s->dev;
	u32 node = i2s->i2s_node_ptr;
	struct mc_dma_module *dma = i2s->pcm_dma;
	u32 buf_ptr[MAX_CHN];
	if (i2s->is_need_flush) {
		if (!i2s_flush_bufinfo(i2s)) {
			//flush valid buffer, continue to update time stamp
			spin_lock_irqsave(&i2s->time_stamp_spinlock,flags);
			for (i=0;i<i2s->i2s_chn_num;i++) {
				if(NULL != i2s->chn_buf_info[i]){
					i2s->chn_time_stamp[i][i2s->i2s_time_stamp_idx].state = READY_STAT;
					i2s->chn_time_stamp[i][i2s->i2s_time_stamp_idx].phy_addr = i2s->chn_buf_info[i]->i2s_buf_item.chn_buf_s.phy_addr;
					i2s->chn_time_stamp[i][i2s->i2s_time_stamp_idx].pts = i2s_get_timestamp();
				}
			}
			i2s->i2s_time_stamp_idx++;
			if(i2s->i2s_time_stamp_idx >= MAX_BUF_CNT)
				i2s->i2s_time_stamp_idx = 0;
			spin_unlock_irqrestore(&i2s->time_stamp_spinlock,flags);
		}
	}

	for (i=0;i<i2s->i2s_chn_num;i++) {
		buf_ptr[i] = i2s->chn_buf_ptr[i];
	}

#ifdef I2S_DEBUG_TEST
	i2s->record_buf_ctl[node].link_buf_stat = BUF_BUSY;
#endif
	link_buf = i2s->record_buf_ctl[node].link_buf;
	dma_sync_single_for_cpu(dma->rxchan->device->dev, i2s->pcm_dma_buf.phy_addr + node * i2s->dma_link_buf_size,i2s->dma_link_buf_size, DMA_FROM_DEVICE);
#if 0
	for (j = 0;j<i2s->dma_link_buf_size;) {
		for (i=0;i<i2s->i2s_chn_num;i++) {
			if (!(i2s->chn_buf_ptr[i])) {
				link_buf += i2s->chn_cpy_byte;
				continue;
			}
#if 0
			if (copy_to_user((void *)(i2s->chn_buf_ptr[i]),(void*)link_buf,i2s->chn_cpy_byte)) {
				dev_err(dev,"chn err %s %x %x\n",__func__,link_buf,i2s->chn_buf_ptr[i]);
				return;
			}
#else
			memcpy((void *)(i2s->chn_buf_ptr[i]),(void*)link_buf,i2s->chn_cpy_byte);
#endif
			link_buf += i2s->chn_cpy_byte;
			i2s->chn_buf_ptr[i] += i2s->chn_cpy_byte;
		}
			j += i2s->bus_cpy_byte;
			if(!(i2s->is_need_flush))  //no need flush then have buffer to store data, so ptr increase
				i2s->cur_buf_size += i2s->chn_cpy_byte;
	}
#else
	mix_to_channel(i2s,link_buf);
#endif
#ifdef I2S_DEBUG_TEST
	i2s->record_buf_ctl[node].link_buf_stat = BUF_IDLE;
#endif
	for (i = 0; i < i2s->i2s_chn_num; i++){
		if (i2s->chn_buf_src[i]) {
			__cpuc_flush_dcache_area((void *)buf_ptr[i], i2s->i2s_chn_byte);
		}
	}

	if(i2s->is_need_flush)  //if no valid buffer,exit
		goto exit;

	if (i2s->cur_buf_size >= i2s->usr_buf_size) {
		i2s->cur_buf_size = 0;
		i2s->is_need_flush = 1;  //buf full, need pop new buf from queue

		for (i=0;i<i2s->i2s_chn_num;i++) {
			if (NULL != i2s->chn_buf_info[i]) {
//				kfree(i2s->chn_buf_info[i]);
				if(i2s_unmap_buf_enque(i2s,i2s->chn_buf_info[i]))
					dev_err(dev,"unmap enque err!\n");
				i2s->chn_buf_info[i] = NULL;
			}
		}

		i2s->i2s_tasklet_complete = 1;
		complete(&i2s->unmap_proc);
#ifdef I2S_DEBUG_MODE
		i2s->i2s_buf_event += 1;
#endif
//		complete(&i2s->rtx_done);
//		wake_up_interruptible(&i2s->rtx_queue);
	}

exit:
	return rtn;

}

__static__ int mix_rxf_task(struct molchip_i2s *i2s)
{
	int rtn = 0;
	dma_addr_t link_buf;
	unsigned long flags;
	struct device *dev = i2s->dev;
	u32 node = i2s->i2s_node_ptr;
	struct mc_dma_module *dma = i2s->pcm_dma;

	if (i2s->is_need_flush) {
		if (!i2s_flush_bufinfo(i2s)) {
			//flush valid buffer, continue to update time stamp
			spin_lock_irqsave(&i2s->time_stamp_spinlock,flags);
			if(NULL != i2s->mix_buf_info){
				i2s->mix_time_stamp[i2s->i2s_time_stamp_idx].state = READY_STAT;
				i2s->mix_time_stamp[i2s->i2s_time_stamp_idx].phy_addr = i2s->mix_buf_info->i2s_buf_item.mix_buf_s.phy_addr;
				i2s->mix_time_stamp[i2s->i2s_time_stamp_idx].pts = i2s_get_timestamp();
			}

			i2s->i2s_time_stamp_idx++;
			if(i2s->i2s_time_stamp_idx >= MAX_BUF_CNT)
				i2s->i2s_time_stamp_idx = 0;
			spin_unlock_irqrestore(&i2s->time_stamp_spinlock,flags);

		}
	}

	if (!(i2s->mix_buf_ptr)) {
		i2s->record_buf_ctl[node].link_buf_stat = BUF_IDLE;
		i2s->is_need_flush = 1;
		goto exit;
	}
	link_buf = i2s->record_buf_ctl[node].link_buf;
#ifdef I2S_DEBUG_TEST
	i2s->record_buf_ctl[node].link_buf_stat = BUF_BUSY;
#endif
	dma_sync_single_for_cpu(dma->rxchan->device->dev, i2s->pcm_dma_buf.phy_addr + node * i2s->dma_link_buf_size,i2s->dma_link_buf_size, DMA_FROM_DEVICE);
#if 0
	if (copy_to_user((void *)(i2s->mix_buf_ptr),(void*)link_buf,i2s->dma_link_buf_size)) {
		dev_err(dev,"mix err %s %x %x\n",__func__,i2s->mix_buf_ptr,link_buf);
		return;
	}
#else
	mix_memcpy(i2s,(void *)(i2s->mix_buf_ptr),(void*)link_buf,i2s->dma_link_buf_size);
#endif
#ifdef I2S_DEBUG_TEST
	i2s->record_buf_ctl[node].link_buf_stat = BUF_IDLE;
#endif
	i2s->mix_buf_ptr += i2s->dma_link_buf_size;

	i2s->cur_buf_size += i2s->dma_link_buf_size;

	__cpuc_flush_dcache_area((void *)(i2s->mix_buf_ptr - i2s->dma_link_buf_size), i2s->dma_link_buf_size);

	if (i2s->cur_buf_size >= i2s->usr_buf_size) {
		i2s->is_need_flush = 1;
		i2s->cur_buf_size = 0;

		if (i2s->mix_buf_info) {
//			kfree(i2s->mix_buf_info);
			if(i2s_unmap_buf_enque(i2s,i2s->mix_buf_info))
				dev_err(dev,"unmap enque err!\n");

			i2s->mix_buf_info = NULL;
			i2s->i2s_tasklet_complete = 1;
			complete(&i2s->unmap_proc);
		}
#ifdef I2S_DEBUG_MODE
		i2s->i2s_buf_event += 1;
#endif
//		complete(&i2s->rtx_done);
//		wake_up_interruptible(&i2s->rtx_queue);

	}

exit:
	return rtn;


}

void rxf_tasklet(void* param)
{
	struct molchip_i2s *i2s;
	i2s = (struct molchip_i2s *)param;

#ifdef I2S_DEBUG_TEST
	if (BUF_FULL == i2s->record_buf_ctl[i2s->i2s_node_ptr].link_buf_stat) {
#endif
		if (CHN_DATA_FORMAT == i2s->i2s_data_format)
			chn_rxf_task(i2s);
		else
			mix_rxf_task(i2s);

		i2s->i2s_node_ptr += 1;

		if (i2s->i2s_node_ptr >= MAX_LINK_BUF_NODE)
			i2s->i2s_node_ptr = 0;

#ifdef I2S_DEBUG_TEST
	} else {
		dev_err(i2s->dev,"0-State:%d 1-State:%d 2-State:%d",
			i2s->record_buf_ctl[0].link_buf_stat,
			i2s->record_buf_ctl[1].link_buf_stat,
			i2s->record_buf_ctl[2].link_buf_stat);

		panic("rx tasklet err fifo state,cur node:%d!\n",i2s->i2s_node_ptr);
#endif
		return;
#ifdef I2S_DEBUG_TEST
	}
#endif
}

void txf_tasklet(void* param)
{
	struct molchip_i2s *i2s;
	struct device *dev;
	struct mc_dma_module* dma;
	dma_addr_t link_buf;
	u32 node;
#ifdef I2S_DEBUG_TEST
	u32 i;
#endif

	i2s = (struct molchip_i2s *)param;
	dma = i2s->pcm_dma;
	dev = i2s->dev;
	node = i2s->i2s_node_ptr;
#ifdef I2S_DEBUG_TEST
	if (BUF_BUSY == i2s->playback_buf_ctl[node].link_buf_stat) {
		i2s->playback_buf_ctl[node].link_buf_stat = BUF_IDLE;
	} else {
		panic("tx tasklet err fifo state,node:%d state:%x!\n",node,i2s->playback_buf_ctl[node].link_buf_stat);
		return;
	}
#endif
//	if(i2s->i2s_tasklet_complete)
//		dev_err(dev,"poll not complete!\n");

	i2s->i2s_node_ptr += 1;

	if(i2s->i2s_node_ptr >= MAX_LINK_BUF_NODE)
		i2s->i2s_node_ptr = 0;

#ifdef I2S_DEBUG_TEST
	for (i=0;i<MAX_LINK_BUF_NODE;i++) {
#endif
		node++;

		if (node >= MAX_LINK_BUF_NODE)
			node = 0;

#ifdef I2S_DEBUG_TEST
		if (BUF_IDLE == i2s->playback_buf_ctl[node].link_buf_stat) {
#endif
			link_buf = i2s->playback_buf_ctl[node].link_buf;
			if (i2s->is_need_flush) {
				if (i2s_flush_bufinfo(i2s)) {
					//even though not flush valid buffer, continue to change buffer state
				}
			}
			if (!(i2s->mix_buf_ptr)) {
#ifdef I2S_DEBUG_TEST
				i2s->playback_buf_ctl[node].link_buf_stat = BUF_FULL;
#endif
				if(BUF_DIRTY == i2s->playback_buf_ctl[node].link_buf_dirty) {
					memset((void*)link_buf, 0, i2s->dma_link_buf_size);
					dma_sync_single_for_device(dma->txchan->device->dev, i2s->pcm_dma_buf.phy_addr + node * i2s->dma_link_buf_size, i2s->dma_link_buf_size, DMA_TO_DEVICE);
					i2s->playback_buf_ctl[node].link_buf_dirty = BUF_CLEAN;
				}
				i2s->is_need_flush = 1;
				//no valid buffer means start play again
				i2s->i2s_volume_ptr = 0;
				goto exit;
			}
#if 0//I2S_DEBUG_MODE
			if (copy_from_user((void*)link_buf,(void *)(i2s->mix_buf_ptr),i2s->dma_link_buf_size)) {
				dev_err(dev,"play err %s %x %x\n",__func__,link_buf,i2s->mix_buf_ptr);
				goto exit;
			}
#else
//			dma_sync_single_for_cpu(i2s->pcm_dma->txchan->device->dev, i2s->phy_mix_buf_ptr,i2s->dma_link_buf_size, DMA_FROM_DEVICE);
			__cpuc_flush_dcache_area((void *)(i2s->mix_buf_ptr), i2s->dma_link_buf_size);

			mix_memcpy(i2s,(void*)link_buf,(void *)(i2s->mix_buf_ptr),i2s->dma_link_buf_size);

#endif
			dma_sync_single_for_device(dma->txchan->device->dev, i2s->pcm_dma_buf.phy_addr + node * i2s->dma_link_buf_size, i2s->dma_link_buf_size, DMA_TO_DEVICE);
	//		__cpuc_flush_dcache_area((void *)link_buf, i2s->dma_link_buf_size);
#ifdef I2S_DEBUG_TEST
			i2s->playback_buf_ctl[node].link_buf_stat = BUF_FULL;
#endif

			i2s->mix_buf_ptr += i2s->dma_link_buf_size;
			i2s->phy_mix_buf_ptr += i2s->dma_link_buf_size;
			i2s->cur_buf_size += i2s->dma_link_buf_size;

			i2s->playback_buf_ctl[node].link_buf_dirty = BUF_DIRTY;


			if (i2s->cur_buf_size >= i2s->usr_buf_size) {
				i2s->is_need_flush = 1;
				i2s->cur_buf_size = 0;

				if (i2s->mix_buf_info) {
//					kfree(i2s->mix_buf_info);
					i2s_unmap_buf_enque(i2s,i2s->mix_buf_info);

					i2s->mix_buf_info = NULL;

					i2s->i2s_tasklet_complete = 1;
					complete(&i2s->unmap_proc);
				}
#ifdef I2S_DEBUG_MODE
				i2s->i2s_buf_event += 1;
#endif
//				complete(&i2s->rtx_done);
//				wake_up_interruptible(&i2s->rtx_queue);
#ifdef I2S_DEBUG_TEST
			}

			goto exit;
#endif
		}
#ifdef I2S_DEBUG_TEST
	}

	panic("tx err fifo state!\n");
#endif
exit:

	return;
}

__static__ int i2s_param_init(struct molchip_i2s *i2s)
{
	if (I2S_IDX0 == i2s->id) {
		i2s->i2s_fs_rate = FS_8K;
		i2s->i2s_chn_num = CHN_NUM_16;
		i2s->i2s_chn_width = CHN_16WIDTH;
		i2s->i2s_is_slave = IS_SLAVE;
		i2s->i2s_start = I2S_SUSPEND;
		i2s->i2s_bus_width = i2s->i2s_chn_num * i2s->i2s_chn_width;
		i2s->i2s_rtx_mode = RXF_MODE;
	} else if (I2S_IDX1 == i2s->id) {
		i2s->i2s_fs_rate = FS_8K;
		i2s->i2s_chn_num = CHN_NUM_16;
		i2s->i2s_chn_width = CHN_16WIDTH;
		i2s->i2s_is_slave = IS_SLAVE;
		i2s->i2s_start = I2S_SUSPEND;
		i2s->i2s_bus_width = i2s->i2s_chn_num * i2s->i2s_chn_width;
		i2s->i2s_rtx_mode = TXF_MODE;
	} else if (I2S_IDX2 == i2s->id) {
		i2s->i2s_fs_rate = FS_8K;
		i2s->i2s_chn_num = CHN_NUM_2;
		i2s->i2s_chn_width = CHN_8WIDTH;
		i2s->i2s_is_slave = IS_SLAVE;
		i2s->i2s_start = I2S_SUSPEND;
		i2s->i2s_bus_width = i2s->i2s_chn_num * i2s->i2s_chn_width;
		i2s->i2s_rtx_mode = RXF_MODE;

	} else {
		i2s->i2s_fs_rate = FS_48K;
		i2s->i2s_chn_num = CHN_NUM_2;
		i2s->i2s_chn_width = CHN_32WIDTH;
		i2s->i2s_is_slave = IS_MASTER;
		i2s->i2s_start = I2S_SUSPEND;
		i2s->i2s_bus_width = i2s->i2s_chn_num * i2s->i2s_chn_width;
		i2s->i2s_rtx_mode = TXF_MODE;
	}

	i2s->link_node = MAX_LINK_BUF_NODE;
	i2s->dma_link_buf_size = MAX_LINK_BUF_SIZE;
	i2s->chn_cpy_byte = i2s->i2s_chn_width/8;
	i2s->bus_cpy_byte = i2s->i2s_bus_width/8;

	i2s->is_need_flush = 1;
	i2s->is_flushing = 0;
	i2s->i2s_is_working = I2S_STOP_STATE;

	return 0;
}



__static__ int i2s_set_threashold(struct molchip_i2s *i2s)
{
	if (RXF_MODE == i2s->i2s_rtx_mode) {
		//set rx fifo threashold
		if(CHN_NUM_20 == i2s->i2s_chn_num) {
			molchip_write_reg(i2s, MOLCHIP_IISCTL3, (RX_EMPTY_THREASHOLD << THREASHOLD_OFFSET) | AMD_RX_FULL_THREASHOLD);
		} else {
			molchip_write_reg(i2s, MOLCHIP_IISCTL3, (RX_EMPTY_THREASHOLD << THREASHOLD_OFFSET) | RX_FULL_THREASHOLD);
		}
	}

	if (TXF_MODE == i2s->i2s_rtx_mode) {
		//set tx fifo threashold
		if(CHN_NUM_20 == i2s->i2s_chn_num) {
			molchip_write_reg(i2s, MOLCHIP_IISCTL4, (AMD_TX_EMPTY_THREASHOLD << THREASHOLD_OFFSET) | TX_FULL_THREASHOLD);
		} else {
			molchip_write_reg(i2s, MOLCHIP_IISCTL4, (TX_EMPTY_THREASHOLD << THREASHOLD_OFFSET) | TX_FULL_THREASHOLD);
		}

	}

	return 0;
}

int i2s_soc_init(struct molchip_i2s *i2s)
{
	u32 val=0;

	i2s_param_init(i2s);

	//CTL0 default config
	val = molchip_read_reg(i2s, MOLCHIP_IISCTL0);

	val &= ~(1 << I2S_MASTER_MASK);
	val |= Master(i2s->i2s_is_slave);
	val &= ~(3 << RTxMode_Offset);
	val |= RTXMode(i2s->i2s_rtx_mode);
//	val |= (1 << I2S_MSB_MASK);
	val |= (1 << I2S_SCK_MASK);

	val &= ~(1 << SHRTF_Offset);
	val |= SHRTF(1);
	val &= ~(1 << I2S_DMA_MASK);
	val &= ~(1 << I2S_DUMMY_MASK);

	molchip_write_reg(i2s, MOLCHIP_IISCTL0, val);

	//set threashold
	i2s_set_threashold(i2s);
	//CTL1 default config
	molchip_write_reg(i2s, MOLCHIP_IISCTL1, 0xF11);

	//CTL6 default config
	val = i2s->i2s_bus_width/2;
	molchip_write_reg(i2s, MOLCHIP_IISCTL6, val);

	return 0;

}

__static__ void i2s_get_info(struct i2s_info *info,struct molchip_i2s* i2s)
{
	u32 i;
	info->id = i2s->id;
	info->i2s_main_clk = i2s->i2s_main_clk;
	info->i2s_fs_rate = i2s->i2s_fs_rate;
	info->i2s_chn_num = i2s->i2s_chn_num;
	info->i2s_chn_width = i2s->i2s_chn_width;
	info->i2s_is_slave = i2s->i2s_is_slave;
	info->i2s_start = i2s->i2s_start;
	info->i2s_bus_width = i2s->i2s_bus_width;
	info->i2s_clk_div = i2s->i2s_clk_div;
	info->i2s_rtx_mode = i2s->i2s_rtx_mode;
	info->i2s_data_format = i2s->i2s_data_format;
	info->i2s_node_ptr = i2s->i2s_node_ptr;
	info->cur_buf_size = i2s->cur_buf_size;
	info->usr_buf_size = i2s->usr_buf_size;
	info->is_need_flush = i2s->is_need_flush;

	for (i=0;i<i2s->i2s_chn_num;i++) {
		info->chn_buf_ptr[i] = i2s->chn_buf_ptr[i];
		info->chn_buf_src[i] = i2s->chn_buf_src[i];
	}
	info->mix_buf_ptr = i2s->mix_buf_ptr;
	info->mix_buf_src = i2s->mix_buf_src;
	info->chn_cpy_byte = i2s->chn_cpy_byte;
	info->bus_cpy_byte = i2s->bus_cpy_byte;

//	memcpy(&info->pcm_dma_buf,&i2s->pcm_dma_buf,sizeof(struct i2s_mem_s));
//	memcpy(&info->pcm_dma_buf,&i2s->pcm_dma_buf,sizeof(struct i2s_mem_s));

/*	for (i=0;i<MAX_LINK_BUF_NODE;i++) {
		memcpy(&info->record_buf_ctl[i],&i2s->record_buf_ctl[i],sizeof(struct i2s_buf_ctrl));
		memcpy(&info->playback_buf_ctl[i],&i2s->playback_buf_ctl[i],sizeof(struct i2s_buf_ctrl));
	}*/

#ifdef I2S_DEBUG_MODE    //just for debug
	info->i2s_buf_event = i2s->i2s_buf_event;
#endif

}

__static__ int i2s_set_fs_rate(struct molchip_i2s* i2s,u32 fs_rate)
{
	i2s->i2s_fs_rate = fs_rate;

	return 0;

}

__static__ int i2s_set_chn_num(struct molchip_i2s* i2s,u8 chn_num)
{
	i2s->i2s_chn_num = chn_num;

	i2s->i2s_bus_width = i2s->i2s_chn_num * i2s->i2s_chn_width;

	i2s->chn_cpy_byte = i2s->i2s_chn_width/8;
	i2s->bus_cpy_byte = i2s->i2s_bus_width/8;

	i2s->i2s_chn_byte = i2s->dma_link_buf_size / (i2s->i2s_chn_num);

	i2s_set_threashold(i2s);

	i2s_dma_config(i2s);


	return 0;
}

__static__ int i2s_set_dma_link_size(struct molchip_i2s* i2s, u32 dma_size)
{
	u32 i = 0;
	int rtn = 0;
	if(dma_size > MAX_LINK_BUF_SIZE) {
		rtn = -ENOMEM;
		dev_err(i2s->dev,"dma size-%x not support!\n",dma_size);
		goto exit;
	}

	i2s->dma_link_buf_size = dma_size;

	i2s->i2s_chn_byte = i2s->dma_link_buf_size / (i2s->i2s_chn_num);

	i2s_printk("--------i2s-%d record node sts--------\n",i2s->id);
	for (i = 0; i < MAX_LINK_BUF_NODE; i++) {
		i2s->record_buf_ctl[i].link_buf = (u32)((u8*)(i2s->pcm_dma_buf.vir_addr) + i * dma_size);
		i2s->record_buf_ctl[i].link_buf_stat = BUF_IDLE;
		i2s_printk("node-%d: vir=%x phy=%x link_buf=%x\n",i,(u32)i2s->pcm_dma_buf.vir_addr + i * dma_size,
					i2s->pcm_dma_buf.phy_addr + i * dma_size, i2s->record_buf_ctl[i].link_buf);
	}

	i2s_printk("--------i2s-%d playback node sts--------\n",i2s->id);
	for (i = 0;i < MAX_LINK_BUF_NODE; i++) {
		i2s->playback_buf_ctl[i].link_buf = (u32)((u8*)(i2s->pcm_dma_buf.vir_addr) + i * i2s->dma_link_buf_size);
		i2s->playback_buf_ctl[i].link_buf_stat = BUF_IDLE;
		i2s_printk("node-%d: vir=%x phy=%x link_buf=%x\n",i,(u32)i2s->pcm_dma_buf.vir_addr + i * dma_size,
					i2s->pcm_dma_buf.phy_addr + i * i2s->dma_link_buf_size,i2s->playback_buf_ctl[i].link_buf);
	}

exit:
	return rtn;

}
__static__ int i2s_set_volume_gain(struct molchip_i2s* i2s, u32 volume_cnt)
{
	int rtn = 0;
	u32 mask=0x7FFF;

	i2s->i2s_fix_pop = 1;

	i2s->i2s_volume_ptr = 0;
	i2s->i2s_volume_gain = volume_cnt & mask;

	return rtn;

}

__static__ int i2s_set_chn_width(struct molchip_i2s* i2s,u8 chn_width)
{
	i2s->i2s_chn_width = chn_width;

	i2s->i2s_bus_width = i2s->i2s_chn_num * i2s->i2s_chn_width;

	i2s->chn_cpy_byte = i2s->i2s_chn_width/8;
	i2s->bus_cpy_byte = i2s->i2s_bus_width/8;

	return 0;

}

__static__ int i2s_set_slave_mode(struct molchip_i2s* i2s,u8 is_slave)
{
	u32 val=0;

	i2s->i2s_is_slave = is_slave;

	val = molchip_read_reg(i2s,MOLCHIP_IISCTL0);

	val &= ~(1 << I2S_MASTER_MASK);

	val |= Master(i2s->i2s_is_slave);

	molchip_write_reg(i2s,MOLCHIP_IISCTL0,val);

	if(IS_SLAVE == i2s->i2s_is_slave)
		molchip_write_reg(i2s,MOLCHIP_IISCTL5,0);  //clk gate disable

	return 0;

}

__static__ int i2s_set_cmd_mode(struct molchip_i2s* i2s,u8 cmd_mode)
{
	u32 val = 0;
	int rtn=0;
	struct device *dev;
	dev = i2s->dev;

	if (I2S_CHN_CMD == cmd_mode) {
		i2s->i2s_bus_width = i2s->i2s_chn_num * i2s->i2s_chn_width;

		val = i2s->i2s_bus_width/2;

		molchip_write_reg(i2s,MOLCHIP_IISCTL6,val);
	} else if (I2S_CLK_DIV == cmd_mode) {
		if (IS_MASTER == i2s->i2s_is_slave) {
			i2s->i2s_clk_div = i2s->i2s_main_clk/(i2s->i2s_bus_width  * i2s->i2s_fs_rate) - 1;
			molchip_write_reg(i2s,MOLCHIP_IISCLKDIV,i2s->i2s_clk_div);
			if(I2S_IDX3 == i2s->id) {
				val = molchip_read_reg(i2s, MOLCHIP_IISCTL0);
				val &= ~(1 << I2S_MSB_MASK);
				molchip_write_reg(i2s,MOLCHIP_IISCTL0,val);
				molchip_write_reg(i2s,MOLCHIP_IISCLKDIV,0xF);
				molchip_write_reg(i2s,MOLCHIP_IISCTL2,0);
				molchip_write_reg(i2s,MOLCHIP_IISCTL5,0x10);
				if(FS_48K == i2s->i2s_fs_rate)
					molchip_write_reg(i2s,MOLCHIP_IISCLKML,0x1800);
				else
					molchip_write_reg(i2s,MOLCHIP_IISCLKML,0x1000);
				molchip_write_reg(i2s,MOLCHIP_IISCLKMH,0x0);
				molchip_write_reg(i2s,MOLCHIP_IISCLKNL,0x86A0);
				molchip_write_reg(i2s,MOLCHIP_IISCLKNH,0x1);
			}
		} else {
			dev_err(dev,"slave mode,no need set clk\n");
			rtn = -EAGAIN;
		}

	} else {
		dev_err(dev,"Invalid paramter CMD:%d\n",cmd_mode);
		rtn = -EAGAIN;
	}

	return rtn;

}

__static__ int i2s_set_txf_mode(struct molchip_i2s* i2s, u8 txf_mode)
{
	u32 val = 0;
	int rtn=0;
	u32 i;
	dma_addr_t link_buf;
	struct mc_dma_module* dma;
	u32 node;
	u32 len;
	dma = i2s->pcm_dma;


	node = i2s->i2s_node_ptr;

	if (txf_mode != i2s->i2s_rtx_mode ){
		i2s->i2s_rtx_mode = txf_mode;
		rtn = i2s_dma_config(i2s);
		if(rtn)
			goto exit;
	} else {
		i2s->i2s_rtx_mode = txf_mode;
	}

	if (TXF_MODE == i2s->i2s_rtx_mode) {
		for(i = 0; i< 2; i++) {
#ifdef I2S_DEBUG_TEST
			if (BUF_IDLE == i2s->playback_buf_ctl[node].link_buf_stat) {
#endif
				link_buf = i2s->playback_buf_ctl[node].link_buf;
				if (i2s->is_need_flush) {
					if (i2s_flush_bufinfo(i2s)) {  //if not flush valid buffer,should warning
						dev_info(i2s->dev,"warning,%s empty data,node-%d\n",__func__,node);
#ifdef I2S_DEBUG_TEST
						i2s->playback_buf_ctl[node].link_buf_stat = BUF_FULL;
#endif
						node++;
						continue;
					}
				}

				dev_info(i2s->dev,"phy addr:%x vir addr:%x\n",i2s->phy_mix_buf_ptr,i2s->mix_buf_ptr);
		//		dma_sync_single_for_cpu(i2s->pcm_dma->txchan->device->dev, i2s->phy_mix_buf_ptr,i2s->dma_link_buf_size, DMA_FROM_DEVICE);
				__cpuc_flush_dcache_area((void *)(i2s->mix_buf_ptr), i2s->dma_link_buf_size);

			len = i2s->usr_buf_size - i2s->cur_buf_size;
			if(len >= i2s->dma_link_buf_size) {
				mix_memcpy(i2s,(void*)link_buf,(void *)(i2s->mix_buf_ptr),i2s->dma_link_buf_size);
				i2s->playback_buf_ctl[node].link_buf_dirty = BUF_DIRTY;
			} else {
				dev_err(i2s->dev,"tx mode too small len-%x\n",len);
			}
			dma_sync_single_for_device(dma->txchan->device->dev, i2s->pcm_dma_buf.phy_addr,i2s->dma_link_buf_size, DMA_TO_DEVICE);
			i2s_printk("rtx_addr:%x vir:%x\n",dma->rtx_addr,link_buf);
			i2s->mix_buf_ptr += i2s->dma_link_buf_size;
			i2s->phy_mix_buf_ptr += i2s->dma_link_buf_size;
			i2s->cur_buf_size += i2s->dma_link_buf_size;

				if (i2s->cur_buf_size >= i2s->usr_buf_size) {
					i2s->is_need_flush = 1;
					i2s->cur_buf_size = 0;

					if (i2s->mix_buf_info) {
//						kfree(i2s->mix_buf_info);
						i2s_unmap_buf_enque(i2s,i2s->mix_buf_info);
						i2s->mix_buf_info = NULL;
						complete(&i2s->unmap_proc);
					}
				}

				dev_info(i2s->dev,"node-%d state-%d\n",node,i2s->playback_buf_ctl[node].link_buf_stat);

				node++;
#ifdef I2S_DEBUG_TEST
			}
#endif

		}
	}

	val = molchip_read_reg(i2s,MOLCHIP_IISCTL0);
	val &= ~(3 << RTxMode_Offset);
	val |= RTXMode(i2s->i2s_rtx_mode);

	molchip_write_reg(i2s,MOLCHIP_IISCTL0,val);

exit:
	return rtn;

}

__static__ int i2s_set_start_mode(struct molchip_i2s* i2s,u8 is_start)
{
	u32 val = 0;
	int rtn=0;


	if (is_start ==I2S_RESUME) {
		i2s_printk("i2s-%d start!\n",i2s->id);
		i2s->i2s_is_working = I2S_WORK_STATE;
        if(1 == i2s->i2s_need_resume) {
			if (RXF_MODE == i2s->i2s_rtx_mode) {
				dmaengine_resume(i2s->pcm_dma->rxchan);
            }
            else if (TXF_MODE == i2s->i2s_rtx_mode) {
              dmaengine_resume(i2s->pcm_dma->txchan);
            }

        }


	}

	i2s->i2s_start = is_start;

	if (IS_SLAVE == i2s->i2s_is_slave) {

		if (RXF_MODE == i2s->i2s_rtx_mode) {
			val = molchip_read_reg(i2s,MOLCHIP_IISCTL1);
			val &= ~(1 << SLV_RX_MASK);
			val |= SLV_RX_EN(i2s->i2s_start);
			molchip_write_reg(i2s,MOLCHIP_IISCTL1,val);
		} else if (TXF_MODE == i2s->i2s_rtx_mode) {
			val = molchip_read_reg(i2s,MOLCHIP_IISCTL1);
			val &= ~(1 << SLV_TX_MASK);
			val |= SLV_TX_EN(i2s->i2s_start);
			molchip_write_reg(i2s,MOLCHIP_IISCTL1,val);
		} else {
			dev_err(i2s->dev,"error txf mode,mod=%d\n",i2s->i2s_rtx_mode);
			rtn = -EAGAIN;
			goto exit;
		}

	}

	val = molchip_read_reg(i2s,MOLCHIP_IISCTL0);
	val &= ~(1 << I2S_DMA_MASK);
	val |= DMA_EN(i2s->i2s_start);

	molchip_write_reg(i2s,MOLCHIP_IISCTL0,val);

	if (is_start ==I2S_SUSPEND) {
		if (RXF_MODE == i2s->i2s_rtx_mode) {
			dmaengine_pause(i2s->pcm_dma->rxchan);
        } else if (TXF_MODE == i2s->i2s_rtx_mode) {
           dmaengine_pause(i2s->pcm_dma->txchan);
        }
        i2s->i2s_need_resume = 1;
		i2s->i2s_is_working = I2S_STOP_STATE;

		i2s_printk("i2s-%d stop!\n",i2s->id);
	}

exit:
	return rtn;

}

__static__ int i2s_set_data_format(struct molchip_i2s* i2s,u8 data_format)
{
	i2s->i2s_data_format = data_format;

	return 0;
}

__static__ int i2s_soc_reload(struct molchip_i2s *i2s)
{
	u32 i=0;
	int node=0;
	dma_addr_t link_buf;

	i2s_set_slave_mode(i2s,i2s->i2s_is_slave);

	i2s_set_cmd_mode(i2s,I2S_CHN_CMD);

	if (IS_MASTER == i2s->i2s_is_slave)
		i2s_set_cmd_mode(i2s,I2S_CLK_DIV);

	i2s->cur_buf_size = 0;
	i2s->is_need_flush = 1;
	i2s->i2s_volume_ptr = 0;

	if (CHN_DATA_FORMAT == i2s->i2s_data_format) {
		for(i = 0; i < i2s->i2s_chn_num; i++) {
			if(i2s->chn_buf_src[i]) {
				if(i2s_unmap_buf_enque(i2s,i2s->chn_buf_info[i]))
					dev_err(i2s->dev, "unmap enque err!\n");
			}
		}
		complete(&i2s->unmap_proc);

	} else if (MIX_DATA_FORMAT == i2s->i2s_data_format) {
		if(i2s->mix_buf_src) {
			if(i2s_unmap_buf_enque(i2s,i2s->mix_buf_info))
				dev_err(i2s->dev, "unmap enque err!\n");
		}

		complete(&i2s->unmap_proc);
	}

	//clean play buffer
	for(node = 0; node < MAX_LINK_BUF_NODE; node ++) {
		link_buf = i2s->playback_buf_ctl[node].link_buf;

		if(BUF_DIRTY == i2s->playback_buf_ctl[node].link_buf_dirty) {
			memset((void*)link_buf, 0, i2s->dma_link_buf_size);
			dma_sync_single_for_device(i2s->pcm_dma->txchan->device->dev, i2s->pcm_dma_buf.phy_addr + node * i2s->dma_link_buf_size, i2s->dma_link_buf_size, DMA_TO_DEVICE);
			i2s->playback_buf_ctl[node].link_buf_dirty = BUF_CLEAN;
		}
	}


	return 0;

}


__static__ int i2s_set_soft_rst(struct molchip_i2s* i2s)
{
	int rtn=0;

	if (I2S_IDX0 == i2s->id) {
		rtn = regmap_update_bits(i2s->ap_apb_reg, I2S_MODULE_RESET,
			(1 << I2S0_RST_OFFSET), (1 << I2S0_RST_OFFSET));
		if (rtn) {
			dev_err(i2s->dev,"i2s0 reset fail !\n");
			goto exit;
		}
		rtn = regmap_update_bits(i2s->ap_apb_reg, I2S_MODULE_RESET,
			(1 << I2S0_RST_OFFSET), ~(1 << I2S0_RST_OFFSET));
		if (rtn) {
			dev_err(i2s->dev,"i2s0 reset fail !\n");
			goto exit;
		}
	} else if (I2S_IDX1 == i2s->id) {
		rtn = regmap_update_bits(i2s->ap_apb_reg, I2S_MODULE_RESET,
			(1 << I2S1_RST_OFFSET), (1 << I2S1_RST_OFFSET));
		if (rtn) {
			dev_err(i2s->dev,"i2s1 reset fail !\n");
			goto exit;
		}
		rtn = regmap_update_bits(i2s->ap_apb_reg, I2S_MODULE_RESET,
			(1 << I2S1_RST_OFFSET), ~(1 << I2S1_RST_OFFSET));
		if (rtn) {
			dev_err(i2s->dev,"i2s1 reset fail !\n");
			goto exit;
		}
	} else if (I2S_IDX2 == i2s->id) {
		rtn = regmap_update_bits(i2s->ap_apb_reg, I2S_MODULE_RESET,
			(1 << I2S2_RST_OFFSET), (1 << I2S2_RST_OFFSET));
		if (rtn) {
			dev_err(i2s->dev,"i2s2 reset fail !\n");
			goto exit;
		}
		rtn = regmap_update_bits(i2s->ap_apb_reg, I2S_MODULE_RESET,
			(1 << I2S2_RST_OFFSET), ~(1 << I2S2_RST_OFFSET));
		if (rtn) {
			dev_err(i2s->dev,"i2s2 reset fail !\n");
			goto exit;
		}

	} else if (I2S_IDX3 == i2s->id) {
		rtn = regmap_update_bits(i2s->ap_apb_reg, I2S_MODULE_RESET,
			(1 << I2S3_RST_OFFSET), (1 << I2S3_RST_OFFSET));
		if (rtn) {
			dev_err(i2s->dev,"i2s3 reset fail !\n");
			goto exit;
		}
		rtn = regmap_update_bits(i2s->ap_apb_reg, I2S_MODULE_RESET,
			(1 << I2S3_RST_OFFSET), ~(1 << I2S3_RST_OFFSET));
		if (rtn) {
			dev_err(i2s->dev,"i2s3 reset fail !\n");
			goto exit;
		}

	} else {
		dev_err(i2s->dev,"err i2s num!\n");
		rtn = -EAGAIN;
		goto exit;
	}

exit:
	return rtn;

}

__static__ int i2s_unmap_proc(struct molchip_i2s* i2s)
{
	u32 i;
	int rtn = 0;
	struct i2s_buf_info* bufinfo = NULL;

	if (CHN_DATA_FORMAT == i2s->i2s_data_format) {
		for (i=0;i<i2s->i2s_chn_num;i++) {
			bufinfo = i2s_unmap_buf_deque(i2s,i);
			if (NULL != bufinfo) {
				i2s_printk("i2s%d unmap ch-%d : %x\n",i2s->id,i,bufinfo->i2s_buf_item.chn_buf_s.usr_addr);
				iounmap((void *)bufinfo->i2s_buf_item.chn_buf_s.usr_addr);
				bufinfo->state = BUF_IDLE;
			}
	   }

	} else if (MIX_DATA_FORMAT == i2s->i2s_data_format) {
		bufinfo = i2s_unmap_buf_deque(i2s,0);
		if (NULL != bufinfo) {
			i2s_printk("i2s%d unmap:%x\n",i2s->id,bufinfo->i2s_buf_item.mix_buf_s.usr_addr);
			iounmap((void *)bufinfo->i2s_buf_item.mix_buf_s.usr_addr);
			bufinfo->state = BUF_IDLE;
		}
	} else {
		dev_err(i2s->dev,"err data format!\n");
		rtn = -EAGAIN;
		goto exit;
	}

	if(i2s->i2s_tasklet_complete)
		wake_up_interruptible(&i2s->rtx_queue);

exit:
	return rtn;
}
__static__ int i2s_thread_loop(void *param)
{
	int rtn = 0;
	struct molchip_i2s* i2s = (struct molchip_i2s *)param;

	while (1) {
//		i2s_printk("========i2s_thread_loop\n");
		if (wait_for_completion_interruptible(&i2s->unmap_proc) == 0) {
			i2s_unmap_proc(i2s);

		} else {
			dev_info(i2s->dev,"i2s thread exit !\n");
			break;
		}
	}

	return rtn;
}

int i2s_create_thread(void *param)
{
	int rtn = 0;
	char thread_name[20];
	struct molchip_i2s* i2s = (struct molchip_i2s *)param;

	memset((void *)thread_name, 0x00, sizeof(thread_name));
	sprintf(thread_name, "i2s_thread");
	i2s->i2s_thread = kthread_run(i2s_thread_loop, param, thread_name);
	if (IS_ERR(i2s->i2s_thread)) {
		dev_err(i2s->dev,"fail to create i2s_thread !!\n");
		rtn = -EAGAIN;
		goto exit;
	}

	return rtn;

exit:
	return rtn;
}

void i2s_stop_thread(void *param)
{

}

int i2sdev_open(struct inode *inode, struct file *file)
{
	struct molchip_i2s* i2s;

	i2s = container_of(inode->i_cdev,struct molchip_i2s,i2s_cdev);

	file->private_data = i2s;


	return 0;

}

long i2sdev_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct device *dev;
	struct molchip_i2s* i2s;
	i2s_parameter i2s_param;
	audio_time_stamp audio_stamp;
	struct i2s_info i2s_info_r;
	struct i2s_user_chn_buf chn_buf_s;
	struct i2s_user_mix_buf mix_buf_s;

	u32 j;
	u32 chn_id,idx;
	int rtn=0;
	unsigned long flags;


	i2s = (struct molchip_i2s*)file->private_data;

	dev = i2s->dev;

	i2s_printk("enter %s, cmd:%x id:%d\n",__func__,cmd,i2s->id);

	if(I2S_WORK_STATE == i2s->i2s_is_working) {
		if ((cmd != AI2S_ENQUEUE_BUF) && (cmd != AI2S_START_WORK) && (cmd != AI2S_GET_INFO) && (cmd != AI2S_QUEUE_TEST) && (cmd != AI2S_GET_TIME_STAMP)){
			dev_err(dev,"not allowed cmd-%d before i2s stop!\n",cmd);
			rtn = -EAGAIN;
			return rtn;
		}
	}

//	if (cmd!=AI2S_ENQUEUE_BUF) {
		mutex_lock(&i2s->i2s_mutex);
//	}

	switch (cmd) {
	case AI2S_SET_FS:
		if (copy_from_user((void *)&i2s_param, (void *)arg, sizeof(i2s_parameter))) {
			dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
			rtn = -EAGAIN;
			goto exit;
		}

		rtn = i2s_set_fs_rate(i2s,i2s_param.param.fs_rate);

		break;
	case AI2S_SET_CHN_NUM:
		if (copy_from_user((void *)&i2s_param, (void *)arg, sizeof(i2s_parameter))) {
			dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
			rtn = -EAGAIN;
			goto exit;
		}

		if (i2s_param.param.chn_num > MAX_CHN) {
			dev_err(dev,"error channel num, chn = %d\n", i2s_param.param.chn_num);
			rtn = -EAGAIN;
			goto exit;
		}

		rtn = i2s_set_chn_num(i2s,i2s_param.param.chn_num);

		break;
	case AI2S_SET_CHN_WIDTH:
		if (copy_from_user((void *)&i2s_param, (void *)arg, sizeof(i2s_parameter))) {
			dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
			rtn = -EAGAIN;
			goto exit;
		}

		rtn = i2s_set_chn_width(i2s,i2s_param.param.chn_width);

		break;
	case AI2S_SET_SLAVE:
		if (copy_from_user((void *)&i2s_param, (void *)arg, sizeof(i2s_parameter))) {
			dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
			rtn = -EAGAIN;
			goto exit;
		}

		if (!((i2s_param.param.is_slave == IS_MASTER) ||
			(i2s_param.param.is_slave == IS_SLAVE))) {
			dev_err(dev,"error master/slave mode, mode = %d\n",
				i2s_param.param.is_slave);
			rtn = -EAGAIN;
			goto exit;
		}

		rtn = i2s_set_slave_mode(i2s,i2s_param.param.is_slave);

		break;
	case AI2S_SET_CMD:
		if (copy_from_user((void *)&i2s_param, (void *)arg, sizeof(i2s_parameter))) {
			dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
			rtn = -EAGAIN;
			goto exit;
		}

		if (!((i2s_param.param.set_param == I2S_CHN_CMD) || (i2s_param.param.set_param == I2S_CLK_DIV))) {
			dev_err(dev,"error master/slave mode, mode = %d\n", i2s_param.param.is_slave);
			rtn = -EAGAIN;
			goto exit;
		}

		rtn = i2s_set_cmd_mode(i2s,i2s_param.param.set_param);

		break;
	case AI2S_SET_TXRX_MODE:
		if (copy_from_user((void *)&i2s_param, (void *)arg, sizeof(i2s_parameter))) {
			dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
			rtn = -EAGAIN;
			goto exit;
		}

		if (!((i2s_param.param.i2s_rxt_mode == RXF_MODE) ||
			(i2s_param.param.i2s_rxt_mode ==TXF_MODE))) {
			dev_err(dev,"error transfer mode, mode = %d\n", i2s_param.param.i2s_rxt_mode);
			rtn = -EAGAIN;
			goto exit;
		}

		rtn = i2s_set_txf_mode(i2s, i2s_param.param.i2s_rxt_mode);


		break;


	case AI2S_START_WORK:
		if (copy_from_user((void *)&i2s_param, (void *)arg, sizeof(i2s_parameter))) {
			dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
			rtn = -EAGAIN;
			goto exit;
		}

		rtn = i2s_set_start_mode(i2s,i2s_param.param.i2s_start);

		break;
	case AI2S_SET_DATA_FORMAT:
			if (copy_from_user((void *)&i2s_param, (void *)arg, sizeof(i2s_parameter))) {
				dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
				rtn = -EAGAIN;
				goto exit;
			}

			if (!((i2s_param.param.i2s_data_format == MIX_DATA_FORMAT) ||
					(i2s_param.param.i2s_data_format == CHN_DATA_FORMAT))) {
				dev_err(dev,"error data format mode, mode = %d\n",
						i2s_param.param.i2s_data_format);
				rtn = -EAGAIN;
				goto exit;
			}

			rtn = i2s_set_data_format(i2s,i2s_param.param.i2s_data_format);

			break;
	case AI2S_SOFT_RST:

		rtn = i2s_set_soft_rst(i2s);

		if (rtn) {
			dev_err(i2s->dev,"i2s-%d rst fail!\n",i2s->id);
			goto exit;
		}

		i2s_soc_init(i2s);

		i2s_soc_reload(i2s);
		break;
	case AI2S_ENQUEUE_BUF:
		if (CHN_DATA_FORMAT == i2s->i2s_data_format) {
			if (copy_from_user((void *)&chn_buf_s, (void *)arg, sizeof(chn_buf_s))) {
				dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
				rtn = -EAGAIN;
				goto exit;
			}

			if (chn_buf_s.chn_id > i2s->i2s_chn_num) {
				dev_err(dev,"error chn id = %d\n",chn_buf_s.chn_id);
				rtn = -EAGAIN;
				goto exit;
			}

			if (i2s_idle_buf_enque(i2s,&chn_buf_s,NULL)) {
				rtn = -EAGAIN;
				goto exit;
			}
		} else if (MIX_DATA_FORMAT == i2s->i2s_data_format) {
			if (copy_from_user((void *)&mix_buf_s, (void *)arg, sizeof(mix_buf_s))) {
				dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
				rtn = -EAGAIN;
				goto exit;
			}

			if (i2s_idle_buf_enque(i2s,NULL,&mix_buf_s)) {
				rtn = -EAGAIN;
				goto exit;
			}
		}

		break;
	case AI2S_GET_INFO:
		i2s_get_info(&i2s_info_r,i2s);
		if (copy_to_user((void *)arg,(void *)&i2s_info_r,sizeof(i2s_info_r))) {
			dev_err(dev,"copy_to_user fail, cmd = %d\n", cmd);
			rtn = -EAGAIN;
			goto exit;
		}

		break;
	case AI2S_SET_DMA_LINK_SIZE:
		if (copy_from_user((void *)&i2s_param, (void *)arg, sizeof(i2s_parameter))) {
			dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
			rtn = -EAGAIN;
			goto exit;
		}

		if(i2s_param.param.dma_link_size > MAX_LINK_BUF_SIZE) {
			dev_err(dev,"dma buffer size-%x over limit!\n", i2s_param.param.dma_link_size);
			rtn = -EAGAIN;
			goto exit;
		}

		rtn = i2s_set_dma_link_size(i2s,i2s_param.param.dma_link_size);

		break;
	case AI2S_SET_VOLUME_CNT:
		if (copy_from_user((void *)&i2s_param, (void *)arg, sizeof(i2s_parameter))) {
			dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
			rtn = -EAGAIN;
			goto exit;
		}

		rtn = i2s_set_volume_gain(i2s,i2s_param.param.volume_level);
		break;

	case AI2S_QUEUE_TEST:
		spin_lock_irqsave(&i2s->rxf_spinlock, flags);
		i2s->is_flushing = 1;
		spin_unlock_irqrestore(&i2s->rxf_spinlock, flags);

		for (j=0; j<MAX_BUF_CNT; j++) {
			rtn = i2s_flush_buf_queue(i2s);

			if(rtn) {
				rtn = 0;
				break;
			}

		}
		spin_lock_irqsave(&i2s->rxf_spinlock, flags);
		i2s->is_flushing = 0;
		spin_unlock_irqrestore(&i2s->rxf_spinlock, flags);

		//clear time stamp state
		i2s_time_stamp_state_clear(i2s);


		break;
	case AI2S_GET_TIME_STAMP:
		if (copy_from_user((void *)&audio_stamp, (void *)arg, sizeof(audio_stamp))) {
			dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
			rtn = -EAGAIN;
			goto exit;
		}

		if (CHN_DATA_FORMAT == i2s->i2s_data_format) {
			if(audio_stamp.chn_id > i2s->i2s_chn_num){
				dev_err(dev,"err chn_id %d %d \n", audio_stamp.chn_id,i2s->i2s_chn_num);
				rtn = -EAGAIN;
				goto exit;
			}

			spin_lock_irqsave(&i2s->time_stamp_spinlock,flags);
			chn_id = audio_stamp.chn_id;
			idx = i2s->i2s_user_time_stamp_chnidx[chn_id];
			audio_stamp.pts_info.state = i2s->chn_time_stamp[chn_id][idx].state;
			audio_stamp.pts_info.phy_addr = i2s->chn_time_stamp[chn_id][idx].phy_addr;
			audio_stamp.pts_info.pts = i2s->chn_time_stamp[chn_id][idx].pts;
			if (copy_to_user((void *)arg,(void *)&audio_stamp,sizeof(audio_stamp))){
				dev_err(dev,"copy_to_user fail, cmd = %d\n", cmd);
				rtn = -EAGAIN;
				goto cmd_exit;
			}

			i2s->chn_time_stamp[chn_id][idx].state = IDLE_STAT;
			i2s->chn_time_stamp[chn_id][idx].phy_addr = INVALID_ADDR;
			i2s->chn_time_stamp[chn_id][idx].pts = 0ULL;
			i2s->i2s_user_time_stamp_chnidx[chn_id]++;

			if(i2s->i2s_user_time_stamp_chnidx[chn_id] >= MAX_BUF_CNT)
				i2s->i2s_user_time_stamp_chnidx[chn_id] = 0;

		} else if (MIX_DATA_FORMAT == i2s->i2s_data_format) {
			spin_lock_irqsave(&i2s->time_stamp_spinlock,flags);
			idx = i2s->i2s_user_time_stamp_mixidx;

			audio_stamp.pts_info.state = i2s->mix_time_stamp[idx].state;
			audio_stamp.pts_info.phy_addr = i2s->mix_time_stamp[idx].phy_addr;
			audio_stamp.pts_info.pts = i2s->mix_time_stamp[idx].pts;

			if (copy_to_user((void *)arg,(void *)&audio_stamp,sizeof(audio_stamp))){
				dev_err(dev,"copy_to_user fail, cmd = %d\n", cmd);
				rtn = -EAGAIN;
				goto cmd_exit;
			}

			i2s->mix_time_stamp[idx].state = IDLE_STAT;
			i2s->mix_time_stamp[idx].phy_addr = INVALID_ADDR;
			i2s->mix_time_stamp[idx].pts = 0ULL;

			i2s->i2s_user_time_stamp_mixidx++;

			if(i2s->i2s_user_time_stamp_mixidx >= MAX_BUF_CNT)
				i2s->i2s_user_time_stamp_mixidx = 0;
		} else {
			dev_err(dev,"err data format, fromat = %d  cmd = %d\n", i2s->i2s_data_format,cmd);
			rtn = -EAGAIN;
			goto exit;
		}
cmd_exit:
		spin_unlock_irqrestore(&i2s->time_stamp_spinlock,flags);

		break;
//	case AI2S_SET_DMA:
//		rtn = i2s_dma_config(i2s);
//		break;
#if(I2S_DEBUG == 1)
	case AI2S_MEM_ALLOC:
		if (CHN_DATA_FORMAT == i2s->i2s_data_format) {
			if (copy_from_user((void *)&chn_buf_s, (void *)arg, sizeof(chn_buf_s))) {
				dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
				rtn = -EAGAIN;
				goto exit;
			}

			if ((chn_buf_s.chn_id > i2s->i2s_chn_num) || (chn_buf_s.size > HDMI_TEST_BUF)) {
				dev_err(dev,"malloc error chn id = %d  size = %d\n",chn_buf_s.chn_id,chn_buf_s.size);
				rtn = -EAGAIN;
				goto exit;
			}

			for(j=0;j<i2s->i2s_chn_num;j++) {
				chn_data[j][i2s->test_buf_cnt].vir_addr = kmalloc(chn_buf_s.size,GFP_KERNEL);
				if (!chn_data[j][i2s->test_buf_cnt].vir_addr) {
					dev_err(dev, "alloc mem fail !\n");
					rtn = -EAGAIN;
					goto chn_exit;
				}
				chn_data[j][i2s->test_buf_cnt].phy_addr = virt_to_phys(chn_data[j][i2s->test_buf_cnt].vir_addr);
			}

			i2s->test_buf_cnt++;

		} else if (MIX_DATA_FORMAT == i2s->i2s_data_format) {
			if (copy_from_user((void *)&mix_buf_s, (void *)arg, sizeof(mix_buf_s))) {
				dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
				rtn = -EAGAIN;
				goto exit;
			}

			if(mix_buf_s.size > HDMI_TEST_BUF){
				dev_err(dev,"mix buf size = %d\n",mix_buf_s.size);
				rtn = -EAGAIN;
				goto exit;
			}
				
			mix_data[i2s->test_buf_cnt].vir_addr = kmalloc(mix_buf_s.size,GFP_KERNEL);
			if (!mix_data[i2s->test_buf_cnt].vir_addr) {
				dev_err(dev, "alloc mem fail !\n");
				rtn = -EAGAIN;
				goto exit;
			}

			mix_data[i2s->test_buf_cnt].phy_addr = virt_to_phys(mix_data[i2s->test_buf_cnt].vir_addr);

			i2s_printk("alloc vir mem :%x phy mem :%x\n",(u32)mix_data[i2s->test_buf_cnt].vir_addr,mix_data[i2s->test_buf_cnt].phy_addr);

			i2s->test_buf_cnt++;


		}

	break;
		
chn_exit:
	for(j=j+1;j > 0;j--){
		if(chn_data[j-1][i2s->test_buf_cnt].vir_addr) {
			kfree(chn_data[j-1][i2s->test_buf_cnt].vir_addr);
			chn_data[j-1][i2s->test_buf_cnt].vir_addr = NULL;
		}
	}
	break;


	case AI2S_MEM_FREE:
		if (CHN_DATA_FORMAT == i2s->i2s_data_format) {
			while(i2s->test_buf_cnt) {
				for(j=0;j<i2s->i2s_chn_num;j++) {
					i2s_printk("free vir mem :%x phy mem :%x\n",(u32)chn_data[j][i2s->test_buf_cnt].vir_addr,chn_data[j][i2s->test_buf_cnt].phy_addr);
					if(chn_data[j][i2s->test_buf_cnt].vir_addr) {
						kfree(chn_data[j][i2s->test_buf_cnt].vir_addr);
						chn_data[j][i2s->test_buf_cnt].vir_addr = NULL;
					}
				}
				i2s->test_buf_cnt--;
			}



		} else if (MIX_DATA_FORMAT == i2s->i2s_data_format) {

			while(i2s->test_buf_cnt) {
				i2s_printk("free vir mem :%x phy mem :%x\n",(u32)mix_data[i2s->test_buf_cnt].vir_addr,mix_data[i2s->test_buf_cnt].phy_addr);
				if(mix_data[i2s->test_buf_cnt].vir_addr) {
					kfree(mix_data[i2s->test_buf_cnt].vir_addr);
					mix_data[i2s->test_buf_cnt].vir_addr = NULL;
				}

				i2s->test_buf_cnt--;

			}

		}

	break;
	case AI2S_TEST_BUF_ENQUEUE:
		if (CHN_DATA_FORMAT == i2s->i2s_data_format) {
			if (copy_from_user((void *)&chn_buf_s, (void *)arg, sizeof(chn_buf_s))) {
				dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
				rtn = -EAGAIN;
				goto exit;
			}
			for(j=0;j<4;j++) {
				chn_buf_s.chn_id = j;
				chn_buf_s.usr_addr = chn_data[chn_buf_s.chn_id][i2s->test_buf_ptr].phy_addr;
				i2s_printk("chn test chn_id-%x addr-%x enque\n",chn_buf_s.chn_id,chn_buf_s.usr_addr);
				i2s_idle_buf_enque(i2s,&chn_buf_s,NULL);
			}
			i2s->test_buf_ptr++;

		}else if(MIX_DATA_FORMAT == i2s->i2s_data_format) {
			if (copy_from_user((void *)&mix_buf_s, (void *)arg, sizeof(mix_buf_s))) {
				dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
				rtn = -EAGAIN;
				goto exit;
			}
			mix_buf_s.usr_addr = (u32)mix_data[i2s->test_buf_ptr].phy_addr;
			i2s_printk("mix test addr-%x enque\n",mix_buf_s.usr_addr);
			i2s_idle_buf_enque(i2s,NULL,&mix_buf_s);
			i2s->test_buf_ptr++;
		}

	break;
	case AI2S_MEM_CPY:
		dev_info(dev,"arg:%x\n",(u32)arg);
		if (copy_from_user(mix_data[i2s->test_buf_cpy].vir_addr, (void *)arg, HDMI_TEST_BUF)) {
			dev_err(dev,"copy_from_user fail, cmd = %d\n", cmd);
			rtn = -EAGAIN;
			goto exit;
		}

		__cpuc_flush_dcache_area(mix_data[i2s->test_buf_cpy].vir_addr, HDMI_TEST_BUF);

		i2s->test_buf_cpy++;

	break;
#endif
	default:
		break;

	}

exit:
//	if (cmd!=AI2S_ENQUEUE_BUF) {
		mutex_unlock(&i2s->i2s_mutex);
//	}

	return rtn;
}
unsigned int i2s_poll(struct file *file,struct poll_table_struct *wait)
{
	unsigned int mask=0;

	struct molchip_i2s* i2s;

	i2s = (struct molchip_i2s*)file->private_data;

#if 0
	if (wait_for_completion_interruptible(&i2s->rtx_done) == 0) {
		if (RXF_MODE == i2s->i2s_rtx_mode) {
			mask |= POLLIN | POLLRDNORM;
		}

		if (TXF_MODE == i2s->i2s_rtx_mode) {
			mask |= POLLOUT | POLLWRNORM;
		}
	}
#else
	poll_wait(file, &i2s->rtx_queue, wait);

	if (RXF_MODE == i2s->i2s_rtx_mode) {
		if(i2s->i2s_tasklet_complete) {
			mask |= POLLIN | POLLRDNORM;
			i2s->i2s_tasklet_complete = 0;
		}
	}

	if (TXF_MODE == i2s->i2s_rtx_mode) {
		if(i2s->i2s_tasklet_complete) {
			mask |= POLLOUT | POLLWRNORM;
			i2s->i2s_tasklet_complete = 0;
		}
	}

#endif

	return mask;

}




