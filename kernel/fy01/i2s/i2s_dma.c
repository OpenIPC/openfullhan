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

#include <linux/dma-mapping.h>
#include <linux/dmaengine.h>
#include <linux/slab.h>
#include <linux/wait.h>
#include <linux/dma/mc_dma64.h>
#include "gbl_audio.h"

extern void rxf_tasklet(void* param);
extern void txf_tasklet(void* param);

#ifdef I2S_DEBUG_TEST
static void dma_rxf_complete(void *param)
{
	struct molchip_i2s *i2s;
	struct mc_dma_chan *mcc;
	struct dma_chan *chan;
	u32 node;

	i2s = (struct molchip_i2s *)param;


	if (RXF_MODE == i2s->i2s_rtx_mode) {
		chan = i2s->pcm_dma->rxchan;

		mcc = to_mc_dma_chan(chan);

//		node = (mcc->buf_done - i2s->phy_record_buf)/i2s->link_buf_size;
		node = mcc->bd_index;

		if (node > MAX_LINK_BUF_NODE) {
			panic("rx err node!\n");
			return;
		}

		if (BUF_IDLE != i2s->record_buf_ctl[node].link_buf_stat) {
			panic("rx irq err fifo state,node:%d state:%x!\n",
				node,i2s->record_buf_ctl[node].link_buf_stat);
			return;
		}

		i2s->record_buf_ctl[node].link_buf_stat = BUF_FULL;

		node++;  //check whether next buffer idle

		if (MAX_LINK_BUF_NODE == node)
			node = 0;

		if (BUF_IDLE != i2s->record_buf_ctl[node].link_buf_stat) {
			panic("rx irq err fifo state,node:%d state:%x!\n",
						node,i2s->record_buf_ctl[node].link_buf_stat);
			return;
		}


//		tasklet_schedule(&i2s->i2s_tasklet);
	} else {
		panic("error RX-TX %d mode!\n",i2s->i2s_rtx_mode);
	}
	return;
}

static void dma_txf_complete(void *param)
{
	struct molchip_i2s *i2s;
	struct mc_dma_chan *mcc;
	struct dma_chan *chan;
	int node;


	i2s = (struct molchip_i2s *)param;

	if (TXF_MODE == i2s->i2s_rtx_mode) {
		chan = i2s->pcm_dma->txchan;

		mcc = to_mc_dma_chan(chan);
//		node = (mcc->buf_done - i2s->phy_playback_buf)/i2s->link_buf_size;

		node = mcc->bd_index;

		if (node > i2s->link_node) {
			panic("tx err node!\n");
			return;
		}

		if (BUF_FULL == i2s->playback_buf_ctl[node].link_buf_stat) {
			i2s->playback_buf_ctl[node].link_buf_stat = BUF_BUSY;

		} else {
			panic("tx err fifo state,node:%d state:%x!\n",node,i2s->playback_buf_ctl[node].link_buf_stat);
			return;
		}

		node++;

		if (MAX_LINK_BUF_NODE == node)
			node = 0;

		if (BUF_FULL != i2s->playback_buf_ctl[node].link_buf_stat) {
			panic("tx err fifo state,node:%d state:%x!\n",node,i2s->playback_buf_ctl[node].link_buf_stat);
			return;
		}

//		tasklet_schedule(&i2s->i2s_tasklet);

	}

}
#endif
void i2s_free_dma_mem(struct molchip_i2s *i2s)
{
	if (i2s->pcm_dma_buf.vir_addr) {
		kfree(i2s->pcm_dma_buf.vir_addr);
		i2s->pcm_dma_buf.vir_addr = NULL;
	}
}


int i2s_alloc_mem(struct molchip_i2s *i2s)
{
	int rtn = 0;
	i2s->pcm_dma_buf.vir_addr = kcalloc(MAX_LINK_BUF_NODE,MAX_LINK_BUF_SIZE,GFP_KERNEL);

	if (!i2s->pcm_dma_buf.vir_addr) {
		dev_err(i2s->dev,"fail to alloc record buf!\n");
		rtn = -ENOMEM;
		goto exit;
	}

	i2s->pcm_dma_buf.phy_addr = virt_to_phys(i2s->pcm_dma_buf.vir_addr);

exit:
	return rtn;

}

__static__ int i2s_linklist(struct molchip_i2s *i2s)
{
	struct mc_cyclic_desc *desc;
	size_t size;
	enum dma_ctrl_flags flags;
	struct mc_dma_module* dma = NULL;

	dma = i2s->pcm_dma;
	size = i2s->link_node * i2s->dma_link_buf_size;
	flags = DMA_PREP_INTERRUPT;

	i2s_printk("enter ***%s***\n",__func__);

	if (RXF_MODE == i2s->i2s_rtx_mode) {

		desc = dmaengine_prep_dma_cyclic(dma->rxchan,i2s->pcm_dma_buf.phy_addr,size,i2s->dma_link_buf_size,DMA_DEV_TO_MEM,flags);


		desc->period_callback = rxf_tasklet;

		dma->rtx_addr = i2s->pcm_dma_buf.phy_addr;

		desc->period_callback_param = i2s;
//		dma_sync_single_for_device(dma->rxchan->device->dev, dma->rtx_addr,
//					i2s->link_buf_size,DMA_FROM_DEVICE);
		if(!i2s->i2s_need_resume)
			dma_async_issue_pending(dma->rxchan);
		else
			dma_chan_cyclic_desc_set(dma->rxchan);

//		tasklet_init(&i2s->i2s_tasklet,rxf_tasklet,(unsigned long)i2s);

	} else if (TXF_MODE == i2s->i2s_rtx_mode) {

		desc = dmaengine_prep_dma_cyclic(dma->txchan,i2s->pcm_dma_buf.phy_addr,size,i2s->dma_link_buf_size,DMA_MEM_TO_DEV,flags);

		desc->period_callback = txf_tasklet;

		dma->rtx_addr = i2s->pcm_dma_buf.phy_addr;

		desc->period_callback_param = i2s;
//		dma_sync_single_for_device(dma->txchan->device->dev, dma->rtx_addr,
//					i2s->link_buf_size,DMA_FROM_DEVICE);
		
		if(!i2s->i2s_need_resume)
			dma_async_issue_pending(dma->txchan);
		else
			dma_chan_cyclic_desc_set(dma->txchan);

//		tasklet_init(&i2s->i2s_tasklet,txf_tasklet,(unsigned long)i2s);
	}else{
		panic("error RTX mode!\n");
		return -ENOMEM;
	}

	if (dma->rtx_err) {
		dma->rtx_err = 0;
		/*TODO something necessary*/
	}

	return 0;
}

int i2s_dma_config(struct molchip_i2s *i2s)
{
	int 		ret;
	struct device *dev;
	struct mc_dma_module *dma = NULL;

	dma_cap_mask_t		mask;

	dev = i2s->dev;

	i2s_printk("enter ***%s***\n",__func__);

	dma = i2s->pcm_dma;


	if (RXF_MODE == i2s->i2s_rtx_mode) {
		dma->rtxconf.direction	= DMA_DEV_TO_MEM;
		dma->rtxconf.dst_addr_width = DMA_AHB_SIZE_4_BYTE;

		dma->rtxconf.src_addr		= (phys_addr_t)(i2s->phy_base + 0x0000);
		dma->rtxconf.src_addr_width 	= DMA_AHB_SIZE_4_BYTE;
		dma->rtxconf.handshake		= HARDWARE_HANDSHAKE;
		if(CHN_NUM_20 == i2s->i2s_chn_num) {
			dma->rtxconf.fragmentlen		= 0x78;//tx 1/4 fifo
		} else {
			dma->rtxconf.fragmentlen		= 0x80;//tx 1/4 fifo
		}

		if (I2S_IDX0 == i2s->id) {
			dma->rtxconf.slave_id = DMA_I2S0_RX_REQ_ID;
		} else if (I2S_IDX1 == i2s->id) {
			dma->rtxconf.slave_id = DMA_I2S1_RX_REQ_ID;
		} else if (I2S_IDX2 == i2s->id) {
			dma->rtxconf.slave_id = DMA_I2S2_RX_REQ_ID;
		} else {
			dma->rtxconf.slave_id = DMA_I2S3_RX_REQ_ID;
		}

		i2s_printk("src_addr:%x \n",dma->rtxconf.src_addr);

	} else if (TXF_MODE == i2s->i2s_rtx_mode)
	{
		dma->rtxconf.direction	= DMA_MEM_TO_DEV;
		dma->rtxconf.dst_addr_width = DMA_AHB_SIZE_4_BYTE;
		dma->rtxconf.dst_addr = (phys_addr_t)(i2s->phy_base + 0x0000);

		dma->rtxconf.src_addr_width 	= DMA_AHB_SIZE_4_BYTE;
		dma->rtxconf.handshake		= HARDWARE_HANDSHAKE;
		if(CHN_NUM_20 == i2s->i2s_chn_num) {
			dma->rtxconf.fragmentlen		= 0x78;//tx 1/4 fifo
		} else {
			dma->rtxconf.fragmentlen		= 0x80;//tx 1/4 fifo
		}

		if (I2S_IDX0 == i2s->id) {
			dma->rtxconf.slave_id = DMA_I2S0_TX_REQ_ID;
		} else if (I2S_IDX1 == i2s->id){
			dma->rtxconf.slave_id = DMA_I2S1_TX_REQ_ID;
		} else if (I2S_IDX2 == i2s->id){
			dma->rtxconf.slave_id = DMA_I2S2_TX_REQ_ID;
		} else {
			dma->rtxconf.slave_id = DMA_I2S3_TX_REQ_ID;
		}

		i2s_printk("dst_addr:%x \n",dma->rtxconf.dst_addr);
	}


	dma_cap_zero(mask);
	dma_cap_set(DMA_CYCLIC, mask);

	if (RXF_MODE == i2s->i2s_rtx_mode) {
		/* Get a channel for RX */
		if (dma->rxchan)
			dma_cyclic_free(dma->rxchan);
		if (!dma->rxchan) {
			dma->rxchan = dma_request_channel(mask,NULL,NULL);
			if (!dma->rxchan) {
				dev_err(i2s->dev,"failed to get dma channel\n");
				ret = -ENODEV;
				goto exit;
			}
		}
		dmaengine_slave_config(dma->rxchan,&dma->rtxconf);

	} else {
		/* Get a channel for TX */
		if (dma->txchan)
			dma_cyclic_free(dma->txchan);
		if (!dma->txchan) {
			dma->txchan = dma_request_channel(mask,NULL,NULL);
			if (!dma->txchan) {
				dev_err(i2s->dev,"failed to get dma channel\n");
				ret = -ENODEV;
				goto exit;
			}
		}
		dmaengine_slave_config(dma->txchan,&dma->rtxconf);

	}


	ret = i2s_linklist(i2s);

exit:
	return ret;
}


