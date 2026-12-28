/*
 *  Copyright (C) 2019 MOLCHIP(Shanghai) Co., Ltd.
 *  Author: Jiaxi Mei<rudy.mei@molchip.com>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 */


#include "viu_case_config.h"
#include "viu_reg.h"
#include <linux/workqueue.h>
#include <linux/timer.h>
#include <linux/time.h>
#if VIU_USE_HRTIMER
#include <linux/hrtimer.h>
#endif
int viu_irq_dbg_en=0;
static uint32_t lostsynccnt;
static uint32_t capovercnt;
static uint32_t lostintcnt;
struct viu_dev_mgr *g_viu_mgr=NULL;

void set_viu_mgr(struct viu_dev_mgr *viu_mgr)
{
	g_viu_mgr = viu_mgr;
}
struct viu_dev_mgr *get_viu_dev_mgr(void)
{
	return g_viu_mgr;
}
/*
 * Give a buffer (NULL: none came) to the layer above. It must not call
 * viu_cmd(), except to enqueue.
 */
static void viu_deliver(struct viu_dev_mgr *viu_mgr,viu_lld_buf_info *buf,viu_lld_cb_info info)
{
	if(viu_mgr->hld_ctx.delivery_buf_cb)
		viu_mgr->hld_ctx.delivery_buf_cb(buf,info,viu_mgr->hld_ctx.priv_data);
}

void viu_proc_clear_cnt(void)
{
	lostsynccnt = 0;
	capovercnt = 0;
	lostintcnt = 0;
}

struct viu_dts_info *get_dts_info(void)
{
	return &g_viu_mgr->viu_sys_info;
}

static void upd_fakeirq_buf_handle(struct work_struct *work)
{
	uint8_t opt=0;
	uint8_t chn=0;
	struct viu_chn_disirq_work *viu_work = container_of(work, struct viu_chn_disirq_work, disirq_work.work);
	struct viu_dev_mgr *viu_mgr = viu_work->viu_mgr;
	viu_cfg_info *cfg_info = NULL;
	viu_ch_info *chn_info = NULL;
	opt = viu_work->opt;
	chn = viu_work->chn_id;
	cfg_info = &viu_mgr->viu_item[opt];
	chn_info = &cfg_info->ch_info[chn];
	if(chn_info->dis_irq){
		viu_lld_buf_info ret_buf_info={0};
		viu_lld_cb_info lld_cb_info;
		//d_inf(D_INF_INFO,"opt:%d,chn_id:%d,timer update\n",opt,chn);
		lld_cb_info.viu_id = opt;
		lld_cb_info.chn_id = chn;
		ret_buf_info.opt=opt;
		ret_buf_info.chn_id = chn;
		ret_buf_info.buf_idx = 0;
		ret_buf_info.buf_type = LLD_INVALID_TIMER_TRIGGER_BUF;
		ret_buf_info.buf.frmae_id = chn_info->ch_eof_cnt;
		ret_buf_info.frame_type = VIU_LLD_FRAME;
		if(chn_info->field_sensor_flag){
			ret_buf_info.buf.frmae_id = chn_info->ch_eof_cnt/2;
			ret_buf_info.frame_type = chn_info->ch_eof_cnt%2 == 0?VIU_LLD_FIELD_TOP :VIU_LLD_FIELD_BOTTOM;
			//d_inf(D_INF_INFO,"viuirq:eof:opt:%d,chn_id:%d,frameid:%d,frame_type:%d,yadd:0x%x\n",opt,chn_id,ret_buf_info.buf.frmae_id,ret_buf_info.frame_type,ret_buf_info.buf.phyAddr[0]);
		}
		viu_deliver(viu_mgr,&ret_buf_info,lld_cb_info);
		chn_info->ch_eof_cnt++;
		schedule_delayed_work(&viu_work->disirq_work, msecs_to_jiffies(chn_info->timework_delay_time));
	}

}

static int viu_init_disirq_work(struct viu_dev_mgr *viu_mgr)
{
	uint8_t opt=0;
	uint8_t chn=0;
	struct viu_chn_disirq_works  *viu_work = &g_viu_mgr->viu_disirq_work;
	viu_work->viu_mgr = viu_mgr;
	if(viu_work->inited == 0){
		viu_work->inited  = 1;
		for(opt=0;opt<VIU_DEV_CNT;opt++){
			for(chn=0;chn<VIU_CHN_MAX;chn++){
				viu_work->disirq_work[opt][chn].chn_id=chn;
				viu_work->disirq_work[opt][chn].opt=opt;
				viu_work->disirq_work[opt][chn].viu_mgr = viu_mgr;
				INIT_DELAYED_WORK(&viu_work->disirq_work[opt][chn].disirq_work,upd_fakeirq_buf_handle);
			}
		}
	}
	return 0;
}
static void dig_work_update_last_info(uint8_t opt,uint8_t chn,
		struct viu_diagnose_work *viu_work,viu_ch_info *chn_info)
{
	viu_work->last_info[opt][chn].ch_sof_cnt = chn_info->ch_sof_cnt;
	viu_work->last_info[opt][chn].ch_eof_cnt = chn_info->ch_eof_cnt;
	viu_work->last_info[opt][chn].ch_lineovf_cnt = chn_info->ch_lineovf_cnt;
	viu_work->last_info[opt][chn].ch_fieldovf_cnt = chn_info->ch_fieldovf_cnt;
}
static void dig_work_handle(struct work_struct *work)
{
	uint8_t opt=0;
	uint8_t chn=0;
	struct viu_diagnose_work *viu_work = container_of(work, struct viu_diagnose_work, dig_work.work);
	struct viu_dev_mgr *viu_mgr = viu_work->viu_mgr;
	viu_cfg_info *cfg_info = NULL;
	viu_ch_info *chn_info = NULL;
	//d_inf(D_INF_INFO,"dig_work_handle\n");
	for(opt=0;opt<VIU_DEV_CNT;opt++){
		for(chn=0;chn<VIU_CHN_MAX;chn++){
			cfg_info = &viu_mgr->viu_item[opt];
			chn_info = &cfg_info->ch_info[chn];
			if(chn_info->ch_en){
				if(viu_work->last_info[opt][chn].inited == 0){
					viu_work->last_info[opt][chn].inited = 1;
				}else{
					int sofdiff = chn_info->ch_sof_cnt - viu_work->last_info[opt][chn].ch_sof_cnt;
					int eofdiff = chn_info->ch_eof_cnt - viu_work->last_info[opt][chn].ch_eof_cnt;
					if(sofdiff<viu_work->sof_cnt_th || eofdiff<viu_work->eof_cnt_th){
						chn_info->chn_dig_sta |= VIUCHN_INT_LOSE;
						chn_info->ch_lostint_cnt++;
						lostintcnt++;
						d_inf(D_INF_INFO,"opt%d_viu%d VIUCHN_INT_LOSE\n",opt,chn);
					}else{
						chn_info->chn_dig_sta &= (~VIUCHN_INT_LOSE);
					}
				}
				dig_work_update_last_info(opt,chn,viu_work,chn_info);
			}else{
				viu_work->last_info[opt][chn].inited = 0;
			}
		}
	}
	if(viu_work->enable)
		schedule_delayed_work(&viu_work->dig_work, msecs_to_jiffies(viu_work->delay_time_ms));
}
static void viu_dig_work_enable(struct viu_dev_mgr *viu_mgr)
{
	if(viu_mgr->dig_work.enable == 0){
		viu_mgr->dig_work.enable = 1;
		memset(&viu_mgr->dig_work.last_info[0][0],0,
					sizeof(struct viu_dig_lasttime_info)*VIU_DEV_CNT*VIU_CHN_MAX);
		schedule_delayed_work(&viu_mgr->dig_work.dig_work, msecs_to_jiffies(viu_mgr->dig_work.delay_time_ms));
	}
}
void viu_dig_work_disable(struct viu_dev_mgr *viu_mgr)
{
	viu_mgr->dig_work.enable = 0;
	cancel_delayed_work_sync(&viu_mgr->dig_work.dig_work);
}
static int viu_init_dig_work(struct viu_dev_mgr *viu_mgr)
{
	struct viu_diagnose_work  *dig_work = &viu_mgr->dig_work;
	dig_work->viu_mgr = viu_mgr;
	if(dig_work->inited == 0){
		dig_work->inited  = 1;
		dig_work->enable = 0;
		dig_work->delay_time_ms = 1000;
		dig_work->sof_cnt_th = 8;
		dig_work->eof_cnt_th = 4;
		dig_work->lineovf_cnt_th = 200;
		dig_work->fieldovf_cnt_th = 4;
		dig_work->lostsync_cnt_th = 4;
		INIT_DELAYED_WORK(&dig_work->dig_work,dig_work_handle);
	}
	return 0;
}

static void viu_tasklet_triger(struct viu_tasklet_info  *viu_tasklet,uint32_t irqs_3,uint8_t opt)
{
	unsigned long irq_flags;

	spin_lock_irqsave(&viu_tasklet->lock[opt], irq_flags);
	viu_tasklet->irqs_3[opt] |= irqs_3;
	spin_unlock_irqrestore(&viu_tasklet->lock[opt], irq_flags);

	tasklet_hi_schedule(&viu_tasklet->tasklet[opt]);
}
void viu_irq3_handler(uint32_t irqs_3,uint8_t opt);
static void viu_tasklet_hdl(struct viu_tasklet_info  *viu_tasklet,uint8_t opt)
{
	u32 irqs_3;
	unsigned long irq_flags;

	spin_lock_irqsave(&viu_tasklet->lock[opt], irq_flags);
	irqs_3 = viu_tasklet->irqs_3[opt];
	viu_tasklet->irqs_3[opt] = 0;
	spin_unlock_irqrestore(&viu_tasklet->lock[opt], irq_flags);

	viu_irq3_handler(irqs_3,opt);
}
static void viu_master_tasklet_hdl(unsigned long data)
{
	struct viu_tasklet_info  *viu_tasklet = (struct viu_tasklet_info *)data;
	viu_tasklet_hdl(viu_tasklet,VIU_LLD_OPT_MASTER);
}
static void viu_slave_tasklet_hdl(unsigned long data)
{
	struct viu_tasklet_info  *viu_tasklet = (struct viu_tasklet_info *)data;
	viu_tasklet_hdl(viu_tasklet,VIU_LLD_OPT_SLAVE);
}
#if VIU_USE_HRTIMER
void viu_disirq_tasklet_hdl(unsigned long data);
#endif
int viu_init_tasklet(void)
{
	int i=0;
	struct viu_tasklet_info  *viu_tasklet = &g_viu_mgr->viu_tasklet;
#if VIU_USE_HRTIMER
	struct viu_disirq_tasklet_info  *disirq_tasklet = &g_viu_mgr->disirq_tasklet;
#endif
	if(viu_tasklet->tasklet_inited == 0){
		viu_tasklet->tasklet_inited  = 1;
		for(i=0;i<VIU_DEV_CNT;i++){
			spin_lock_init(&viu_tasklet->lock[i]);
			if(i == VIU_LLD_OPT_MASTER)
				tasklet_init(&viu_tasklet->tasklet[i], viu_master_tasklet_hdl, (unsigned long)(&g_viu_mgr->viu_tasklet));
			else
				tasklet_init(&viu_tasklet->tasklet[i], viu_slave_tasklet_hdl, (unsigned long)(&g_viu_mgr->viu_tasklet));
			viu_tasklet->irqs_3[i]=0;
		}
	}
#if VIU_USE_HRTIMER
	if(disirq_tasklet->tasklet_inited == 0){
		disirq_tasklet->tasklet_inited  = 1;
		spin_lock_init(&disirq_tasklet->lock);
		tasklet_init(&disirq_tasklet->tasklet, viu_disirq_tasklet_hdl, (unsigned long)(&g_viu_mgr->disirq_tasklet));
		disirq_tasklet->master_chn_bitmap=0;
		disirq_tasklet->slave_chn_bitmap=0;
	}
#endif
	return 0;
}

int viu_rm_tasklet(void)
{
	int i=0;
	struct viu_tasklet_info  *viu_tasklet = &g_viu_mgr->viu_tasklet;
#if VIU_USE_HRTIMER
	struct viu_disirq_tasklet_info  *disirq_tasklet = &g_viu_mgr->disirq_tasklet;
#endif
	if(viu_tasklet->tasklet_inited == 1){
		viu_tasklet->tasklet_inited  = 0;
		for(i=0;i<VIU_DEV_CNT;i++){
			tasklet_kill(&viu_tasklet->tasklet[i]);
			viu_tasklet->irqs_3[i]=0;
		}
	}
#if VIU_USE_HRTIMER
	if(disirq_tasklet->tasklet_inited == 1){
		disirq_tasklet->tasklet_inited  = 0;
		tasklet_kill(&disirq_tasklet->tasklet);
		disirq_tasklet->master_chn_bitmap = 0;
		disirq_tasklet->slave_chn_bitmap = 0;
	}
#endif
	return 0;
}

static viu_cfg_info * get_cfg_info(uint8_t opt){
	struct viu_dev_mgr *viu_mgr = get_viu_dev_mgr();
	if(opt == VIU_LLD_OPT_MASTER)
		return &viu_mgr->viu_item[VIU_LLD_OPT_MASTER];
	else
		return &viu_mgr->viu_item[VIU_LLD_OPT_SLAVE];
}

//////////////viu buf mgr////////////////////////////////////

static int viu_init_buf_mgr(struct viu_dev_mgr *viu_mgr)
{
	int i=0;
	int j=0;
	struct viu_buf_queue *buf_queue =  NULL;
	struct viu_qbuf_buffer_info *buf_item = NULL;
	viu_mgr->buf_mgr.viu_mgr = viu_mgr;
	//viu master chn bqs
	for(i=0;i<VIU_CHN_MAX;i++){
		buf_queue=&viu_mgr->buf_mgr.viu_master_bq[i];
		buf_queue->buf_mgr = &viu_mgr->buf_mgr;
		buf_queue->opt = VIU_LLD_OPT_MASTER;
		mutex_init(&buf_queue->queue_lock);
		spin_lock_init(&buf_queue->q_spin_lock);
		INIT_LIST_HEAD(&buf_queue->idle_buf);
		INIT_LIST_HEAD(&buf_queue->busy_buf);
		buf_queue->busy_buf_cnt = 0;
		buf_queue->idle_buf_cnt= 0;
		buf_queue->enqueue_cnt = 0;
		for(j=0;j<VIU_QUEUE_BUF_MAX;j++){
			buf_item = &buf_queue->buf_q[j];
			buf_item->array_id = j;
			buf_item->buf_status = VIU_BUFSTS_INITED;
			INIT_LIST_HEAD(&buf_item->hook);
			buf_item->parqueue = buf_queue;
		}
		for(j=0;j<VIU_FAKE_BUF_MAX;j++){
			buf_item = &buf_queue->fake_buf[j];
			buf_item->array_id=0xff;
			buf_item->buf_status = VIU_BUFSTS_INITED;
			INIT_LIST_HEAD(&buf_item->hook);
			buf_item->parqueue = buf_queue;
		}
	}

	//viu slave chn bqs
	for(i=0;i<VIU_CHN_MAX;i++){
		buf_queue=&viu_mgr->buf_mgr.viu_slave_bq[i];
		buf_queue->buf_mgr = &viu_mgr->buf_mgr;
		buf_queue->opt = VIU_LLD_OPT_SLAVE;
		mutex_init(&buf_queue->queue_lock);
		spin_lock_init(&buf_queue->q_spin_lock);
		INIT_LIST_HEAD(&buf_queue->idle_buf);
		INIT_LIST_HEAD(&buf_queue->busy_buf);
		buf_queue->busy_buf_cnt = 0;
		buf_queue->idle_buf_cnt= 0;
		buf_queue->enqueue_cnt = 0;
		for(j=0;j<VIU_QUEUE_BUF_MAX;j++){
			buf_item = &buf_queue->buf_q[j];
			buf_item->array_id = j;
			buf_item->buf_status = VIU_BUFSTS_INITED;
			buf_item->buf_idx = 0;
			INIT_LIST_HEAD(&buf_item->hook);
			buf_item->parqueue = buf_queue;
		}
		for(j=0;j<VIU_FAKE_BUF_MAX;j++){
			buf_item = &buf_queue->fake_buf[j];
			buf_item->array_id=0xff;
			buf_item->buf_status = VIU_BUFSTS_INITED;
			INIT_LIST_HEAD(&buf_item->hook);
			buf_item->parqueue = buf_queue;
		}
	}
	return 0;
}

struct viu_buf_queue *get_chn_bq_by_opt(struct viu_buf_mgr *buf_mgr,viu_lld_chnid_e chn_id,viu_lld_opt_e opt)
{
	if(chn_id>=VIU_CHN_MAX)
		return NULL;
	if(opt == VIU_LLD_OPT_MASTER){
		return &buf_mgr->viu_master_bq[chn_id];
	}
	else if(opt == VIU_LLD_OPT_SLAVE){
		return &buf_mgr->viu_slave_bq[chn_id];
	}
	else
		return NULL;
}

static struct viu_qbuf_buffer_info *viu_get_idle_from_array(struct viu_buf_mgr *buf_mgr,viu_lld_chnid_e chn_id,viu_lld_opt_e opt)
{
	int i=0;
	struct viu_qbuf_buffer_info* bufinfo = NULL;
	struct viu_buf_queue *buf_queue = get_chn_bq_by_opt(buf_mgr,chn_id,opt);
	for(i=0;i<VIU_QUEUE_BUF_MAX;i++){
		bufinfo = &buf_queue->buf_q[i];
		if(bufinfo->buf_status == VIU_BUFSTS_INITED){
			memset(&bufinfo->buf,0,sizeof(viu_lld_buf_item));
			bufinfo->buf_idx = 0;
			INIT_LIST_HEAD(&bufinfo->hook);
			return bufinfo;
		}
	}
	return NULL;
}

static struct viu_qbuf_buffer_info *viu_get_fake_from_array(struct viu_buf_mgr *buf_mgr,viu_lld_chnid_e chn_id,viu_lld_opt_e opt)
{
	int i=0;
	struct viu_qbuf_buffer_info* bufinfo = NULL;
	struct viu_buf_queue *buf_queue = get_chn_bq_by_opt(buf_mgr,chn_id,opt);
	for(i=0;i<VIU_FAKE_BUF_MAX;i++){
		bufinfo = &buf_queue->fake_buf[i];
		if(bufinfo->buf_status == VIU_BUFSTS_INITED){
			memset(&bufinfo->buf,0,sizeof(viu_lld_buf_item));
			bufinfo->buf_idx = 0xff;
			INIT_LIST_HEAD(&bufinfo->hook);
			bufinfo->buf_status = VIU_BUFSTS_FAKE;
			bufinfo->buf.phyAddr[0] = (uint32_t)buf_mgr->reserved_buf;
			bufinfo->buf.phyAddr[1] = (uint32_t)buf_mgr->reserved_buf;

			return bufinfo;
		}
	}
	return NULL;
}

int viu_buf_enqueue(viu_lld_buf_info       *info,struct viu_buf_mgr *buf_mgr)
{
	unsigned long flags;
	viu_lld_chnid_e chn_id = info->chn_id;
    viu_lld_opt_e opt = info->opt;
	struct viu_qbuf_buffer_info* bufinfo = NULL;
	struct viu_buf_queue *buf_queue = get_chn_bq_by_opt(buf_mgr,chn_id,opt);
	viu_ch_info *chn_info = NULL;
	int ret = 0;

	if(buf_queue == NULL)
		return -EINVAL;
	chn_info = &buf_mgr->viu_mgr->viu_item[opt].ch_info[chn_id];

	spin_lock_irqsave(&buf_queue->q_spin_lock, flags);
	bufinfo = viu_get_idle_from_array(buf_mgr,chn_id,opt);
	if(bufinfo == NULL){
		ret = -ENOBUFS;
		goto EXIT;
	}
	//d_inf(D_INF_INFO,"viu_buf_enqueue:viu%d-chn%d-bufarrayid%d,y:0x%x\n",opt,chn_id,bufinfo->array_id,info->buf.phyAddr[0]);
	
	bufinfo->buf = info->buf;
	bufinfo->buf_idx = info->buf_idx;
	list_add_tail(&bufinfo->hook, &buf_queue->idle_buf);
	buf_queue->idle_buf_cnt++;
	bufinfo->buf_status = VIU_BUFSTS_IDLE;
	if(chn_info->field_sensor_flag){
		if(buf_queue->enqueue_cnt == 0){
			bufinfo->frame_type = VIU_LLD_FIELD_TOP;
		}else{
			if(buf_queue->enqueue_cnt%2 == 0){
				bufinfo->frame_type = VIU_LLD_FIELD_TOP;
			}else{
				bufinfo->frame_type = VIU_LLD_FIELD_BOTTOM;
				if(bufinfo->buf_idx != buf_queue->enqueue_latest_buf_info.buf_idx)
				{
					d_inf(D_INF_ERR,"viu%d,ch%d:field mode:enqueue not match,cur_bottom_buf_idx:%d,top_buf_idx:%d\n",opt,chn_id,
						bufinfo->buf_idx,buf_queue->enqueue_latest_buf_info.buf_idx);
				}
				if(bufinfo->buf.phyAddr[1] != buf_queue->enqueue_latest_buf_info.buf.phyAddr[1])
				{
					d_inf(D_INF_ERR,"viu%d,ch%d:field mode:enqueue not match,cur_bottom_uvaddr:0x%x,top_buf_uvaddr:0x%x\n",opt,chn_id,
						bufinfo->buf.phyAddr[1],buf_queue->enqueue_latest_buf_info.buf.phyAddr[1]);
				}
			}
		}
		memcpy(&buf_queue->enqueue_latest_buf_info,bufinfo,sizeof(struct viu_qbuf_buffer_info));
		buf_queue->enqueue_cnt++;
	}
EXIT:
	spin_unlock_irqrestore(&buf_queue->q_spin_lock, flags);

	return ret;
}

static struct viu_qbuf_buffer_info  *viu_get_idle_buffer(struct viu_buf_mgr *buf_mgr,viu_lld_chnid_e chn_id,viu_lld_opt_e opt)
{
	struct viu_qbuf_buffer_info* bufinfo = NULL;
	struct viu_buf_queue *buf_queue = get_chn_bq_by_opt(buf_mgr,chn_id,opt);
	struct viu_qbuf_buffer_info  * ret_buf = NULL;
	unsigned long flags;
	
	if(buf_queue == NULL){
		return NULL;
	}
	spin_lock_irqsave(&buf_queue->q_spin_lock, flags);

	if (buf_queue->idle_buf_cnt) {
		bufinfo = list_first_entry(&buf_queue->idle_buf,
			struct viu_qbuf_buffer_info, hook);
		list_del_init(&bufinfo->hook);
		buf_queue->idle_buf_cnt--;
		ret_buf = bufinfo;
	}

	spin_unlock_irqrestore(&buf_queue->q_spin_lock, flags);
	return ret_buf;
}

static struct viu_qbuf_buffer_info  *viu_get_field_idle_buffer(struct viu_buf_mgr *buf_mgr,
		viu_lld_chnid_e chn_id,viu_lld_opt_e opt,viu_lld_frame_type_e need_frame_type)
{
	struct viu_qbuf_buffer_info* bufinfo = NULL;
	struct viu_buf_queue *buf_queue = get_chn_bq_by_opt(buf_mgr,chn_id,opt);
	struct viu_qbuf_buffer_info  * ret_buf = NULL;
	unsigned long flags;
	
	if(buf_queue == NULL){
		return NULL;
	}
	spin_lock_irqsave(&buf_queue->q_spin_lock, flags);

	if (buf_queue->idle_buf_cnt) {
		bufinfo = list_first_entry(&buf_queue->idle_buf,
			struct viu_qbuf_buffer_info, hook);
		if(bufinfo->frame_type != need_frame_type){
			d_inf(D_INF_INFO,"viu%d,ch%d:field mode:get idle not match,wait next\n",opt,chn_id);
			spin_unlock_irqrestore(&buf_queue->q_spin_lock, flags);
			return NULL;
		}
		list_del_init(&bufinfo->hook);
		buf_queue->idle_buf_cnt--;
		ret_buf = bufinfo;
	}

	spin_unlock_irqrestore(&buf_queue->q_spin_lock, flags);
	return ret_buf;
}

static struct viu_qbuf_buffer_info  *viu_get_busy_buffer(struct viu_buf_mgr *buf_mgr,viu_lld_chnid_e chn_id,viu_lld_opt_e opt)
{
	struct viu_qbuf_buffer_info* bufinfo = NULL;
	struct viu_buf_queue *buf_queue = get_chn_bq_by_opt(buf_mgr,chn_id,opt);
	unsigned long flags;

	spin_lock_irqsave(&buf_queue->q_spin_lock, flags);

	if (buf_queue->busy_buf_cnt) {
		bufinfo = list_first_entry(&buf_queue->busy_buf,
			struct viu_qbuf_buffer_info, hook);
		list_del_init(&bufinfo->hook);
		buf_queue->busy_buf_cnt--;
	}

	spin_unlock_irqrestore(&buf_queue->q_spin_lock, flags);
	return bufinfo;
}

static struct viu_qbuf_buffer_info *viu_get_busy_buffer_by_pos
(struct viu_buf_mgr *buf_mgr,viu_lld_chnid_e chn_id,uint8_t pos,viu_lld_opt_e opt)
{
	struct viu_qbuf_buffer_info* bufinfo = NULL;
	struct viu_buf_queue *buf_queue = get_chn_bq_by_opt(buf_mgr,chn_id,opt);
	unsigned long flags;

	if (!buf_queue)
		return NULL;
	spin_lock_irqsave(&buf_queue->q_spin_lock, flags);
	if (pos < buf_queue->busy_buf_cnt) {
		list_for_each_entry(bufinfo, &buf_queue->busy_buf, hook) {
			if (pos <= 0)
				break;
			pos--;
		}
	}
	spin_unlock_irqrestore(&buf_queue->q_spin_lock, flags);
	return bufinfo;
}

static int viu_put_busy_buffer(struct viu_buf_mgr *buf_mgr,struct viu_qbuf_buffer_info* bufinfo,viu_lld_chnid_e chn_id,viu_lld_opt_e opt)
{
	unsigned long flags;
	struct viu_buf_queue *buf_queue = get_chn_bq_by_opt(buf_mgr,chn_id,opt);

	if (bufinfo == NULL || !list_empty(&bufinfo->hook)){
		d_inf(D_INF_ERR,"opt:%d,chn_id:%d,viu_put_busy_buffer fail\n",opt,chn_id);
		return -EPERM;
	}
	spin_lock_irqsave(&buf_queue->q_spin_lock, flags);
	list_add_tail(&bufinfo->hook, &buf_queue->busy_buf);
	buf_queue->busy_buf_cnt++;
	spin_unlock_irqrestore(&buf_queue->q_spin_lock, flags);
	return 0;
}

static void viu_shake_busy_buffer_toidle(struct viu_buf_mgr *buf_mgr,viu_lld_chnid_e chn_id,viu_lld_opt_e opt)
{
	struct viu_qbuf_buffer_info* buf = NULL;
	struct viu_buf_queue *buf_queue = get_chn_bq_by_opt(buf_mgr,chn_id,opt);
	unsigned long flags;
	d_inf(D_INF_INFO, "opt:%d,chn:%d,shake busy to idle in.busy:%d,idle:%d",opt,chn_id,buf_queue->busy_buf_cnt,buf_queue->idle_buf_cnt);
	if(buf_queue->busy_buf_cnt == 0)
		return;
	spin_lock_irqsave(&buf_queue->q_spin_lock, flags);
	while (buf_queue->busy_buf_cnt){
		buf = list_first_entry(&buf_queue->busy_buf,
			struct viu_qbuf_buffer_info, hook);
		list_del_init(&buf->hook);
		buf_queue->busy_buf_cnt--;
		if(buf->buf_status == VIU_BUFSTS_BUSY){
			list_add(&buf->hook, &buf_queue->idle_buf);
			buf_queue->idle_buf_cnt++;
			buf->buf_status = VIU_BUFSTS_IDLE;
		}else if(buf->buf_status == VIU_BUFSTS_FAKE) {
			buf->buf_status = VIU_BUFSTS_INITED;
		}else{
			d_inf(D_INF_INFO,"viuerr:opt:%d,chn_id:%d:shake busy err buf status:%d\n",opt,chn_id,buf->buf_status);
			buf->buf_status = VIU_BUFSTS_INITED;
		}
	}
	spin_unlock_irqrestore(&buf_queue->q_spin_lock, flags);
	d_inf(D_INF_INFO, "opt:%d,chn:%d,shake busy to idle out.busy:%d,idle:%d",opt,chn_id,buf_queue->busy_buf_cnt,buf_queue->idle_buf_cnt);
	return;
}

static int viu_streamon_fill_buf(struct viu_buf_mgr *buf_mgr,viu_lld_chnid_e chn_id,viu_lld_opt_e opt)
{
	struct viu_qbuf_buffer_info *buf_info = NULL;
	//struct viu_buf_queue *buf_queue = get_chn_bq_by_opt(buf_mgr,chn_id,opt);
	viu_cfg_info *cfg_info = &buf_mgr->viu_mgr->viu_item[opt];
	viu_ch_info *chn_info = &cfg_info->ch_info[chn_id];
	uint32_t y_addr = 0;
	uint32_t c_addr = 0;
#if 0
	if(buf_queue->idle_buf_cnt<VIU_ENQ_BUF_MIN_NUM){
		d_inf(D_INF_ERR,"stream on chn need at least %dbufs.opt:%d,chn_id:%d.idlecnt:%d\n",VIU_ENQ_BUF_MIN_NUM,opt,chn_id,buf_queue->idle_buf_cnt);
		return -1;
	}
#endif
	if(chn_info->ch_sync_drop_cnt>0){
		buf_info = viu_get_fake_from_array(buf_mgr,chn_id,opt);
		chn_info->ch_sync_drop_cnt--;
	}else{
		buf_info = viu_get_idle_buffer(buf_mgr,chn_id,opt);
		if(buf_info == NULL){
			d_inf(D_INF_ERR,"stream on use reserved buf.opt:%d,chn_id:%d\n",opt,chn_id);
			buf_info = viu_get_fake_from_array(buf_mgr,chn_id,opt);
		}
	}
	if(buf_info){
		viu_chn_shadow_info shadow_info;
		memset(&shadow_info,0,sizeof(viu_chn_shadow_info));
		y_addr = buf_info->buf.phyAddr[0];
		c_addr = buf_info->buf.phyAddr[1];
		//d_inf(D_INF_INFO,"viu_streamon_fill_buf:opt:%d,chn_id:%d,buf_idx:%d,y:0x%x-c:0x%x.sync:%d\n",opt,chn_id,buf_info->array_id,y_addr,c_addr,chn_info->ch_sync_state);
		viu_put_busy_buffer(buf_mgr,buf_info,chn_id,opt);
		//for first frame
		viu_gen_shadow_data(cfg_info,chn_id,y_addr,c_addr,VIU_FIELD_ODD,&shadow_info,0);
		viu_ch_addr_cfg_nolog(chn_id,chn_info,opt,&shadow_info);
		if(buf_info->buf_status != VIU_BUFSTS_FAKE)
			buf_info->buf_status = VIU_BUFSTS_BUSY;
	}
	return 0;
}
static struct viu_qbuf_buffer_info *viu_dma_sof_frame_buf_get(struct viu_dev_mgr *viu_mgr,viu_lld_chnid_e chn_id,viu_lld_opt_e opt)
{
	struct viu_buf_mgr *buf_mgr = &viu_mgr->buf_mgr;
	struct viu_buf_queue *buf_queue = get_chn_bq_by_opt(buf_mgr,chn_id,opt);
	viu_cfg_info *cfg_info = &buf_mgr->viu_mgr->viu_item[opt];
	viu_ch_info *chn_info = &cfg_info->ch_info[chn_id];
	struct viu_qbuf_buffer_info *buf_info = NULL;
	if(chn_info->ch_sync_drop_cnt>0){
		chn_info->ch_sync_drop_cnt--;
		buf_info = viu_get_fake_from_array(buf_mgr,chn_id,opt);
		viu_put_busy_buffer(buf_mgr,buf_info,chn_id,opt);
	}else{
		buf_info = viu_get_busy_buffer_by_pos(buf_mgr, chn_id,1,opt);
		if (!buf_info) {
			buf_info = viu_get_idle_buffer(buf_mgr,chn_id,opt);
			if (!buf_info) {
				buf_info = viu_get_fake_from_array(buf_mgr,chn_id,opt);
				//d_inf(D_INF_INFO,"opt:%d,chn_id:%d:use fake buf. idle:%d, busy:%d\n",opt,chn_id,buf_queue->idle_buf_cnt, buf_queue->busy_buf_cnt);
			}
			if(!buf_info){
				d_inf(D_INF_ERR,"opt:%d,chn_id:%d:can not buf(idle+fake). idle:%d, busy:%d\n",opt,chn_id,buf_queue->idle_buf_cnt, buf_queue->busy_buf_cnt);
				return NULL;
			}else{
				viu_put_busy_buffer(buf_mgr,buf_info,chn_id,opt);
			}
		}else{
			if(chn_info->ch_usebusy1_cnt%100 == 0){
				d_inf(D_INF_INFO,"viuwrn:opt:%d,chn_id:%d:get buf from busy 1 pos. idle:%d, busy:%d\n",opt,chn_id,buf_queue->idle_buf_cnt, buf_queue->busy_buf_cnt);
			}
			chn_info->ch_usebusy1_cnt++;
		}
	}
	return buf_info;
}

static struct viu_qbuf_buffer_info *viu_dma_sof_field_buf_get(
	struct viu_dev_mgr *viu_mgr,viu_lld_chnid_e chn_id,viu_lld_opt_e opt,
	viu_lld_frame_type_e need_frame_type)
{
	struct viu_buf_mgr *buf_mgr = &viu_mgr->buf_mgr;
	struct viu_buf_queue *buf_queue = get_chn_bq_by_opt(buf_mgr,chn_id,opt);
	viu_cfg_info *cfg_info = &buf_mgr->viu_mgr->viu_item[opt];
	viu_ch_info *chn_info = &cfg_info->ch_info[chn_id];
	struct viu_qbuf_buffer_info *buf_info = NULL;
	if(chn_info->ch_sync_drop_cnt>0){
		chn_info->ch_sync_drop_cnt--;
		buf_info = viu_get_fake_from_array(buf_mgr,chn_id,opt);
		viu_put_busy_buffer(buf_mgr,buf_info,chn_id,opt);
	}else{
		buf_info = viu_get_busy_buffer_by_pos(buf_mgr, chn_id,1,opt);
		if (!buf_info) {
			buf_info = viu_get_field_idle_buffer(buf_mgr,chn_id,opt,need_frame_type);
			if (!buf_info) {
				buf_info = viu_get_fake_from_array(buf_mgr,chn_id,opt);
				//d_inf(D_INF_INFO,"opt:%d,chn_id:%d:use fake buf. idle:%d, busy:%d\n",opt,chn_id,buf_queue->idle_buf_cnt, buf_queue->busy_buf_cnt);
			}
			if(!buf_info){
				d_inf(D_INF_ERR,"opt:%d,chn_id:%d:can not buf(idle+fake). idle:%d, busy:%d\n",opt,chn_id,buf_queue->idle_buf_cnt, buf_queue->busy_buf_cnt);
				return NULL;
			}else{
				viu_put_busy_buffer(buf_mgr,buf_info,chn_id,opt);
			}
		}else{
			d_inf(D_INF_INFO,"viuwrn:opt:%d,chn_id:%d:get buf from busy 1 pos. idle:%d, busy:%d\n",opt,chn_id,buf_queue->idle_buf_cnt, buf_queue->busy_buf_cnt);
			chn_info->ch_usebusy1_cnt++;
		}
	}
	return buf_info;
}

static inline void viu_dma_sof_hdl(struct viu_dev_mgr *viu_mgr,viu_lld_chnid_e chn_id,viu_lld_opt_e opt)
{
	struct viu_buf_mgr *buf_mgr = &viu_mgr->buf_mgr;
	struct viu_qbuf_buffer_info *buf_info = NULL;
	//struct viu_buf_queue *buf_queue = get_chn_bq_by_opt(buf_mgr,chn_id,opt);
	viu_cfg_info *cfg_info = &buf_mgr->viu_mgr->viu_item[opt];
	viu_ch_info *chn_info = &cfg_info->ch_info[chn_id];
	uint32_t y_addr = 0;
	uint32_t c_addr = 0;
	uint8_t cur_mengban_idx=0;
	uint8_t cur_pts_idx =0;
	uint8_t cur_field_e_o_flag =VIU_FIELD_EVE;//0:eve field,1:odd field
	uint32_t reserved_addr = (uint32_t)buf_mgr->reserved_buf;
	viu_chn_shadow_info shadow_info;
	memset(&shadow_info,0,sizeof(viu_chn_shadow_info));

	viu_get_pts_maskidx(chn_id,opt,&cur_pts_idx,&cur_mengban_idx,&cur_field_e_o_flag);
	//d_inf(D_INF_INFO,"viu%d_ch%d,ptsidx:%d,maskidx:%d\n",opt,chn_id,cur_pts_idx,cur_mengban_idx);
	chn_info->cur_pts_idx = cur_pts_idx;
	if(chn_info->ch_en == 0){
		//d_inf(D_INF_INFO,"viu:opt:%d,chn_id:%d is disabled\n",opt,chn_id);
		if(chn_info->ch_stop_state == VIUSTOP_SOF_START_STOP)
		{
			chn_info->ch_stop_state=VIUSTOP_EOF_END_STOP;
			viu_ch_directmode_en(chn_id,opt);
			//d_inf(D_INF_INFO,"viu%d_chn%d,stopstate:%s-->%s\n",opt,chn_id,"SOF_START_STOP","EOF_END_STOP");
		}
		return;
	}

	//viu_read_detect_high(chn_id,opt,chn_info->ch_crop_h,chn_info->field_sensor_flag);
	if(chn_info->ch_stop_state == VIUSTOP_START_STOP)
	{
		viu_ch_output_en(cfg_info,chn_id,opt,0);
		chn_info->ch_stop_state=VIUSTOP_SOF_START_STOP;
		viu_gen_shadow_data(cfg_info,chn_id,reserved_addr,reserved_addr,cur_field_e_o_flag,&shadow_info,1);
		viu_ch_addr_cfg_nolog(chn_id,chn_info,opt,&shadow_info);
		//d_inf(D_INF_INFO,"viu%d_chn%d,stopstate:%s-->%s\n",opt,chn_id,"START_STOP","SOF_START_STOP");
		if(chn_info->ch_frame_ctrl.dropframe_en && !viu_curframe_notdrop(chn_info,cur_mengban_idx))
		{
			chn_info->ch_stop_state = VIUSTOP_EOF_END_STOP;
			//d_inf(D_INF_INFO,"viu%d_chn%d,stopstate:curdrop%s-->%s\n",opt,chn_id,"SOF_START_STOP","EOF_END_STOP");
			return;
		}
		//return;//no need set buf more
	}
	if(chn_info->mask_dy_update_flag & VIU_DY_UPDATE_MIRR)
	{
		viu_mirr_enc_bypass_cfg(cfg_info,opt);
		chn_info->mask_dy_update_flag  &= ~(VIU_DY_UPDATE_MIRR);
	}

	if(chn_info->ch_frame_ctrl.dropframe_en){
		if(!viu_nextframe_notdrop(chn_info,cur_mengban_idx,cur_field_e_o_flag))
		{
			//d_inf(D_INF_INFO,"viu%d_chn%d,nextframe drop\n",opt,chn_id);
			viu_gen_shadow_data(cfg_info,chn_id,reserved_addr,reserved_addr,cur_field_e_o_flag,&shadow_info,1);
			viu_ch_addr_cfg_nolog(chn_id,chn_info,opt,&shadow_info);
			if(chn_info->ch_sync_drop_cnt>0){
				chn_info->ch_sync_drop_cnt--;
			}
			return;
		}
	}
	if(chn_info->field_sensor_flag){
		if(cur_field_e_o_flag == VIU_FIELD_EVE)
			buf_info = viu_dma_sof_field_buf_get(viu_mgr,chn_id,opt,VIU_LLD_FIELD_BOTTOM);
		else
			buf_info = viu_dma_sof_field_buf_get(viu_mgr,chn_id,opt,VIU_LLD_FIELD_TOP);
	}
	else
		buf_info = viu_dma_sof_frame_buf_get(viu_mgr,chn_id,opt);
	if(buf_info)
	{ /* buf ready */
		y_addr = buf_info->buf.phyAddr[0];
		c_addr = buf_info->buf.phyAddr[1];
		//d_inf(D_INF_INFO,"viuirq:sof:opt:%d,chn_id:%d,buf_idx:%d,y:0x%x-c:0x%x\n",opt,chn_id,buf_info->array_id,y_addr,c_addr);
		viu_gen_shadow_data(cfg_info,chn_id,y_addr,c_addr,cur_field_e_o_flag,&shadow_info,0);
		viu_ch_addr_cfg_nolog(chn_id,chn_info,opt,&shadow_info);
		if(buf_info->buf_status != VIU_BUFSTS_FAKE)
			buf_info->buf_status = VIU_BUFSTS_BUSY;
		chn_info->ch_sof_set_buf_cnt++;
		if((chn_info->mask_dy_update_flag & VIU_DY_UPDATE_RATE) && chn_info->ch_frame_ctrl.dropframe_en)
		{
			if(chn_info->field_sensor_flag){
				if(cur_field_e_o_flag == VIU_FIELD_ODD){
					viu_write(VIU_RCV_MASK0_CH(chn_id),chn_info->ch_rcv_mask0,opt);
					viu_write(VIU_RCV_MASK1_CH(chn_id),chn_info->ch_rcv_mask1,opt);
					chn_info->mask_dy_update_flag &= ~(VIU_DY_UPDATE_RATE);
					d_inf(D_INF_INFO,"viu%d_ch%d,maskidx:%d,update mask\n",opt,chn_id,cur_mengban_idx);
				}
			}else{
				viu_write(VIU_RCV_MASK0_CH(chn_id),chn_info->ch_rcv_mask0,opt);
				viu_write(VIU_RCV_MASK1_CH(chn_id),chn_info->ch_rcv_mask1,opt);
				chn_info->mask_dy_update_flag  &= ~(VIU_DY_UPDATE_RATE);
				d_inf(D_INF_INFO,"viu%d_ch%d,maskidx:%d,update mask\n",opt,chn_id,cur_mengban_idx);
			}
		}
	}
	return;
}

static inline void viu_dma_eof_hdl(struct viu_dev_mgr *viu_mgr,viu_lld_chnid_e chn_id,viu_lld_opt_e opt)
{
	struct viu_buf_mgr *buf_mgr = &viu_mgr->buf_mgr;
	struct viu_qbuf_buffer_info *buf_info = NULL;
	struct viu_buf_queue *buf_queue = get_chn_bq_by_opt(buf_mgr,chn_id,opt);
	viu_cfg_info *cfg_info = &buf_mgr->viu_mgr->viu_item[opt];
	viu_ch_info *chn_info = &cfg_info->ch_info[chn_id];

	if(chn_info->ch_sof_set_buf_cnt >=1){
		buf_info = viu_get_busy_buffer(buf_mgr,chn_id,opt);
		chn_info->ch_sof_set_buf_cnt--;
		if (buf_info == NULL) {
			d_inf(D_INF_INFO,"viuerr:opt:%d,chn_id:%d:no buffer in eof. idle:%d, busy:%d\n",opt,chn_id,buf_queue->idle_buf_cnt, buf_queue->busy_buf_cnt);
		}
	}else{
		//d_inf(D_INF_INFO,"viuwrn:opt:%d,chn_id:%d:eof not match sof. idle:%d, busy:%d\n",opt,chn_id,buf_queue->idle_buf_cnt, buf_queue->busy_buf_cnt);
	}
	if(buf_info)
	{
		viu_lld_buf_info ret_buf_info={0};
		viu_lld_cb_info lld_cb_info;
		uint32_t pts_h = 0;
		uint32_t pts_l = 0;
		uint32_t matadata = 0;
		lld_cb_info.viu_id = opt;
		lld_cb_info.chn_id = chn_id;
		ret_buf_info.opt=opt;
		ret_buf_info.chn_id = chn_id;
		ret_buf_info.buf_idx = buf_info->buf_idx;
		ret_buf_info.buf_type = LLD_VALID_BUF;
		ret_buf_info.buf = buf_info->buf;
		ret_buf_info.buf.frmae_id = chn_info->ch_eof_cnt;
		ret_buf_info.frame_type = VIU_LLD_FRAME;
		if(chn_info->field_sensor_flag){
			ret_buf_info.buf.frmae_id = chn_info->ch_eof_cnt/2;
			ret_buf_info.frame_type = buf_info->frame_type;
			//d_inf(D_INF_INFO,"viuirq:eof:opt:%d,chn_id:%d,frameid:%d,frame_type:%d,yadd:0x%x\n",opt,chn_id,ret_buf_info.buf.frmae_id,ret_buf_info.frame_type,ret_buf_info.buf.phyAddr[0]);
		}
		viu_read_ch_pts(chn_id,opt,chn_info->cur_pts_idx,&pts_h,&pts_l,&matadata);
		ret_buf_info.buf.timestamp = ((uint64_t)pts_h<<32)|((uint64_t)pts_l&0x00000000ffffffffLL);
		//d_inf(D_INF_INFO,"viuirq:eof:opt:%d,chn_id:%d,buf_idx:%d,y:0x%x-c:0x%x.pts:0x%016llx\n",opt,chn_id,buf_info->array_id,buf_info->buf.phyAddr[0],buf_info->buf.phyAddr[1],ret_buf_info.buf.timestamp);
		if(buf_info->buf_status == VIU_BUFSTS_BUSY){
			viu_deliver(viu_mgr,&ret_buf_info,lld_cb_info);
			chn_info->ch_eof_cnt++;
			buf_info->buf_status = VIU_BUFSTS_INITED;
		}else if(buf_info->buf_status == VIU_BUFSTS_FAKE) {
			viu_deliver(viu_mgr,NULL,lld_cb_info);
			buf_info->buf_status = VIU_BUFSTS_INITED;
			//d_inf(D_INF_INFO,"viuirq:opt:%d,chn_id:%d:VIU_BUFSTS_FAKE,addr:0x%x-0x%x.\n",opt,chn_id,buf_info->buf.phyAddr[0],buf_info->buf.phyAddr[1]);
		}else{
			d_inf(D_INF_INFO,"viuerr:opt:%d,chn_id:%d:err buf status:%d\n",opt,chn_id,buf_info->buf_status);
		}
	}
	return;
}

///////////////////viu buf mgr end/////////////////////////////////

static void viu_irq0_handler(uint32_t irqs_0,uint8_t opt)
{
	int i=0;
	viu_cfg_info * info = get_cfg_info(opt);
	viu_ch_info* ch_info = NULL;

	for(i=0;i<VIU_CHN_MAX;i++){
		//VIU_INT_INTLOSTSYNC_CH0
		if ( irqs_0 & BIT(i+16) ) {
			ch_info = &info->ch_info[i];
			ch_info->ch_sync_state = VIU_CH_NOSYNC;
			ch_info->ch_sync_drop_cnt = VIU_SYNC_DROP_NUM;
			ch_info->ch_lostsync_cnt++;
			lostsynccnt++;
			d_inf(D_INF_INFO,"VIU%d_LOSTSYNC_CH%dxxxxxxxx,cnt:%d\n",opt,i,ch_info->ch_lostsync_cnt);
			//viu_read_ch_info(i,opt);
		}
		//VIU_INT_INTSYNC_CH0
		if ( irqs_0 & BIT(i+0) ) {
			ch_info = &info->ch_info[i];
			ch_info->ch_sync_state = VIU_CH_SYNC;
			d_inf(D_INF_INFO,"VIU%d_SYNC_CH%d=========\n",opt,i);
			//viu_read_ch_info(i,opt);
		}
	}
	return;
}

static void viu_irq1_handler(uint32_t irqs_1,uint8_t opt)
{
	int i=0;
	struct viu_dev_mgr *viu_mgr=get_viu_dev_mgr();
	for(i=0;i<VIU_CHN_MAX;i++){
		//VIU_INT_INTSYNC_CH0
		if ( irqs_1 & BIT(i+0) ) {
			if(viu_irq_dbg_en)
				d_inf(D_INF_INFO,"VIU%d_PICMOD_CH%d=========\n",opt,i);
		}
	}

	if ( irqs_1 & VIU_INT_INTOUTBUFOVER ) {
		d_inf(D_INF_ERR,"VIU%d_OUTBUFOVERxxxxxxxx\n",opt);
		viu_mgr->overflow_cnt++;
		if(viu_mgr->overflow_work_status != VIU_WORK_STATUS_WORK_START){
			viu_mgr->overflow_work_status = VIU_WORK_STATUS_WORK_START;
			schedule_work(&viu_mgr->overflow_recovery_work);
		}
	}
	if ( irqs_1 & VIU_INT_INTDLLLOCK0 ) {
		d_inf(D_INF_INFO,"VIU%d_DLLLOCK0=========\n",opt);
	}
	if ( irqs_1 & VIU_INT_INTDLLLOCK1 ) {
		d_inf(D_INF_INFO,"VIU%d_DLLLOCK1=========\n",opt);
	}
	if ( irqs_1 & VIU_INT_INTCAPOVER0 ) {
		capovercnt++;
		d_inf(D_INF_ERR,"VIU%d_CAPOVER0xxxxxxxx\n",opt);
	}
	if ( irqs_1 & VIU_INT_INTCAPOVER1 ) {
		capovercnt++;
		d_inf(D_INF_ERR,"VIU%d_CAPOVER1xxxxxxxx\n",opt);
	}
	return;
}


static void viu_irq2_handler(uint32_t irqs_2,uint8_t opt)
{
	int i=0;
	viu_cfg_info * info = get_cfg_info(opt);
	viu_ch_info* ch_info = NULL;

	for(i=0;i<VIU_CHN_MAX;i++){
		ch_info = &info->ch_info[i];
		//VIU_INT_INTLINEOVF_CH0
		if ( irqs_2 & BIT(i+0)) {
			if(ch_info->ch_lineovf_cnt%9000 == 0)
				d_inf(D_INF_INFO,"VIU%d_LINEOVF_CH%dxxxxxxxx\n",opt,i);
			ch_info->ch_lineovf_cnt++;
		}
		//VIU_INT_INTFIELDOVF_CH0
		if ( irqs_2 & BIT(i+16)) {
			if(ch_info->ch_fieldovf_cnt%100 == 0){
				d_inf(D_INF_INFO,"VIU%d_FIELDOVF_CH%dxxxxxxxx\n",opt,i);
			}
			ch_info->ch_fieldovf_cnt++;
		}
	}
	return;
}

void viu_irq3_handler(uint32_t irqs_3,uint8_t opt)
{
	struct viu_dev_mgr *viu_mgr=get_viu_dev_mgr();
	viu_cfg_info * info = get_cfg_info(opt);
	viu_ch_info* ch_info = NULL;
	int i=0;
	//struct timeval t_start;
	//struct timeval t_end;
	for(i=0;i<VIU_CHN_MAX;i++){
		//VIU_INT_INTSOF_CH0
		if ( irqs_3 &  BIT(i+0) ) {
			//viu_get_timestamp(&t_start);
			ch_info = &info->ch_info[i];
			if(ch_info->ch_sof_cnt>0)
				viu_dma_eof_hdl(viu_mgr,i,opt);
			if(/*ch_info->ch_sof_cnt%100 == */0)
				d_inf(D_INF_INFO,"VIU%d_SOF_CH%d=========:%d\n",opt,i,ch_info->ch_sof_cnt);
			viu_dma_sof_hdl(viu_mgr,i,opt);
			ch_info->ch_sof_cnt++;
			//viu_get_timestamp(&t_end);
			//d_inf(D_INF_INFO,"VIU%d_SOF_CH%d=========:%ldus\n",opt,i,((t_end.tv_sec-t_start.tv_sec)*1000000+(t_end.tv_usec-t_start.tv_usec)));
		}
	}
	return;
}
irqreturn_t viu_irq_handler(int irq, void *priv)
{
	uint32_t irqs_0 = 0;
	uint32_t irqs_1 = 0;
	uint32_t irqs_2 = 0;
	uint32_t irqs_3 = 0;
	struct viu_dev_mgr *viu_mgr=get_viu_dev_mgr();
	struct viu_dts_info *dts_info = get_dts_info();

	irqs_0 = viu_reg_read(dts_info->viu_base+VIU_INT_STA0);
	irqs_1 = viu_reg_read(dts_info->viu_base+VIU_INT_STA1);
	irqs_2 = viu_reg_read(dts_info->viu_base+VIU_INT_STA2);
	irqs_3 = viu_reg_read(dts_info->viu_base+VIU_INT_STA3);

	write32(dts_info->viu_base+VIU_INT_STA0,irqs_0);
	write32(dts_info->viu_base+VIU_INT_STA1,irqs_1);
	write32(dts_info->viu_base+VIU_INT_STA2,irqs_2);
	write32(dts_info->viu_base+VIU_INT_STA3,irqs_3);
	
	viu_irq0_handler(irqs_0,VIU_LLD_OPT_MASTER);
	viu_irq1_handler(irqs_1,VIU_LLD_OPT_MASTER);
	viu_irq2_handler(irqs_2,VIU_LLD_OPT_MASTER);
	//viu_irq3_handler(irqs_3,VIU_LLD_OPT_MASTER);
	viu_tasklet_triger(&viu_mgr->viu_tasklet,irqs_3,VIU_LLD_OPT_MASTER);
	return IRQ_HANDLED;
}

irqreturn_t viu_irq_lite_handler(int irq, void *priv)
{
	struct viu_dev_mgr *viu_mgr=get_viu_dev_mgr();
	struct viu_dts_info *dts_info = get_dts_info();

	uint32_t irqs_0 = viu_reg_read(dts_info->viu_lite_base+VIU_INT_STA0);
	uint32_t irqs_1 = viu_reg_read(dts_info->viu_lite_base+VIU_INT_STA1);
	uint32_t irqs_2 = viu_reg_read(dts_info->viu_lite_base+VIU_INT_STA2);
	uint32_t irqs_3 = viu_reg_read(dts_info->viu_lite_base+VIU_INT_STA3);

	write32(dts_info->viu_lite_base+VIU_INT_STA0,irqs_0);
	write32(dts_info->viu_lite_base+VIU_INT_STA1,irqs_1);
	write32(dts_info->viu_lite_base+VIU_INT_STA2,irqs_2);
	write32(dts_info->viu_lite_base+VIU_INT_STA3,irqs_3);
	
	viu_irq0_handler(irqs_0,VIU_LLD_OPT_SLAVE);
	viu_irq1_handler(irqs_1,VIU_LLD_OPT_SLAVE);
	viu_irq2_handler(irqs_2,VIU_LLD_OPT_SLAVE);
	//viu_irq3_handler(irqs_3,VIU_LLD_OPT_SLAVE);
	viu_tasklet_triger(&viu_mgr->viu_tasklet,irqs_3,VIU_LLD_OPT_SLAVE);

	return IRQ_HANDLED;
}

void enable_viu_irq_handler(int enable)
{
	viu_int_info int_enable;
	d_inf(D_INF_INFO,"enable_viu_irq_handler in:%d\n",enable);
	if(enable == 1){
	int_enable.int_enable0 = (VIT_INT_INTSYNC_ALL|VIT_INT_INTLOSTSYNC_ALL);
	int_enable.int_enable1 = (VIU_INT_INTOUTBUFOVER|VIU_INT_INTDLLLOCK0|VIU_INT_INTDLLLOCK1|VIU_INT_INTCAPOVER0|VIU_INT_INTCAPOVER1);
	int_enable.int_enable2 = (VIU_INT_INTLINEOVF_ALL|VIT_INT_INTFIELDOVF_ALL);
	int_enable.int_enable3 = (VIU_INT_INTSOF_ALL);
	}else{
	int_enable.int_enable0 = 0;
	int_enable.int_enable1 = 0;
	int_enable.int_enable2 = 0;
	int_enable.int_enable3 = 0;
	}
	viu_irq_reg_set(int_enable,VIU_LLD_OPT_MASTER);
	viu_irq_reg_set(int_enable,VIU_LLD_OPT_SLAVE);
	
	d_inf(D_INF_INFO,"enable_viu_irq_handler out\n");
}


#define OFFSET_CKG_CFG 0x0
#define OFFSET_MODULE_SOFT_RESET 0X14

void viu_soft_release_reset(void)
{
	struct viu_dts_info *dts_info = get_dts_info();
	viu_reg_clear_bit(dts_info->vioaph_base+OFFSET_MODULE_SOFT_RESET,BIT(5));
}

void viu_soft_reset(void)
{
	struct viu_dts_info *dts_info = get_dts_info();
	viu_reg_set_bit(dts_info->vioaph_base+OFFSET_MODULE_SOFT_RESET,BIT(5));
}

static void viu_wbuf_arrange(struct viu_dev_mgr *viu_mgr,uint8_t cmp_en,uint8_t wout_fmt,uint8_t opt)
{
	uint8_t pos0 = 0x50;//ec write buf
	uint8_t pos1 = 0xa0;//y write buf
	uint8_t pos2 = 0xff;//c write buf
	uint32_t w_dmu_wbuf = 0;
	int field_sensor_num=0;
	struct viu_dts_info *dts_info = get_dts_info();
	int i=0;
	for(i=0;i<VIU_CHN_MAX;i++){
		if(viu_mgr->sensor_info[i].field_sensor_flag == 1)
			field_sensor_num++;
	}
	d_inf(D_INF_INFO,"total field sensor:%d\n",field_sensor_num);
	if(cmp_en){
		//field sensor not use cmp.use 1(yuv422):2(1dcmp)
		//pos0 = 0xaa;
		//pos1 = 0xd4;
		//pos2 = 0xff;
		//use 2(yuv422):1(1dcmp)
		//pos0 = 0x55;
		//pos1 = 0xaa;
		//pos2 = 0xff;
		//use 2(yuv422):1(1dcmp)
		pos0 = 0x7f;
		pos1 = 0xbe;
		pos2 = 0xff;
		//pos0 = 0xfd;
		//pos1 = 0xfe;
		//pos2 = 0xff;
		
	}else{
		if(wout_fmt == T_VIU_OUT_YUV420 || wout_fmt == T_VIU_OUT_YONLY){
			pos0 = 0x01;
			pos1 = 0xaa;
			pos2 = 0xff;
		}else{
			//T_VIU_OUT_YUV422
			pos0 = 0x01;
			pos1 = 0x80;
			pos2 = 0xff;
		}
	}
	w_dmu_wbuf = pos0|(pos1<<8)|(pos2<<16);
	d_inf(D_INF_INFO,"viu_wbuf_arrange:viu%d:set internal buf arrange:0x%x\n",opt,w_dmu_wbuf);
	if(opt == VIU_LLD_OPT_MASTER)
		viu_reg_write(dts_info->viu_base+VIU_DMU_WBUF_CFG0,w_dmu_wbuf);
	else
		viu_reg_write(dts_info->viu_lite_base+VIU_DMU_WBUF_CFG0,w_dmu_wbuf);
}

void viu_set_pinmux_and_ad_clk(void)
{
	struct viu_dts_info *dts_info = get_dts_info();
#if 0
	uint32_t base_addr_pinmux = dts_info->top_pin_base;
	//set pinmux to function 0
	viu_reg_write(base_addr_pinmux+0xB4,0x0);//G2A_PAD4	   I2C0_SDA B	   
	viu_reg_write(base_addr_pinmux+0xB8,0x0);//G2A_PAD5	   I2C0_SCL B
/*	   
	viu_reg_write(base_addr_pinmux+0xBC,0x0);//G2A_PAD6	   GPIO3_1	B	   
	viu_reg_write(base_addr_pinmux+0xC0,0x0);//G2A_PAD7	   GPIO3_2	B	   
	viu_reg_write(base_addr_pinmux+0xC4,0x0);//G2A_PAD8	   GPIO3_3	B	   
	viu_reg_write(base_addr_pinmux+0xC8,0x0);//G2A_PAD9	   I2S1_BCLK_TX B  
	viu_reg_write(base_addr_pinmux+0xCC,0x0);//G2A_PAD10	   I2S1_WS_TX	B	 
	viu_reg_write(base_addr_pinmux+0xD0,0x0);//G2A_PAD11	   I2S1_SD_TX	B
		 
	viu_reg_write(base_addr_pinmux+0xD4,0x0);//G2_PAD0 	   I2S0_BCLK_RX B  
	viu_reg_write(base_addr_pinmux+0xD8,0x0);//G2_PAD1 	   I2S0_WS_RX	B	 
	viu_reg_write(base_addr_pinmux+0xDC,0x0);//G2_PAD2 	   I2S0_SD_RX	B
*/	 
	viu_reg_write(base_addr_pinmux+0xE0,0x0);//G2_PAD3 	   VI0_CLK	I	   
	viu_reg_write(base_addr_pinmux+0xE4,0x0);//G2_PAD4 	   VI0_DAT7 I	   
	viu_reg_write(base_addr_pinmux+0xE8,0x0);//G2_PAD5 	   VI0_DAT6 I	   
	viu_reg_write(base_addr_pinmux+0xEC,0x0);//G2_PAD6 	   VI0_DAT5 I	   
	viu_reg_write(base_addr_pinmux+0xF0,0x0);//G2_PAD7 	   VI0_DAT4 I	   
	viu_reg_write(base_addr_pinmux+0xF4,0x0);//G2_PAD8 	   VI0_DAT3 I	   
	viu_reg_write(base_addr_pinmux+0xF8,0x0);//G2_PAD9 	   VI0_DAT2 I	   
	viu_reg_write(base_addr_pinmux+0xFC,0x0);//G2_PAD10	   VI0_DAT1 I	   
	viu_reg_write(base_addr_pinmux+0x100,0x0);//G2_PAD11	   VI0_DAT0 I	   
	viu_reg_write(base_addr_pinmux+0x104,0x0);//G2_PAD12	   VI_ADC_REFCLK0	O

	viu_reg_write(base_addr_pinmux+0x108,0x0);//G2_PAD13	   VI1_CLK	I	   
	viu_reg_write(base_addr_pinmux+0x10C,0x0);//G2_PAD14	   VI1_DAT7 I	   
	viu_reg_write(base_addr_pinmux+0x110,0x0);//G2_PAD15	   VI1_DAT6 I	   
	viu_reg_write(base_addr_pinmux+0x114,0x0);//G2_PAD16	   VI1_DAT5 I	   
	viu_reg_write(base_addr_pinmux+0x118,0x0);//G2_PAD17	   VI1_DAT4 I	   
	viu_reg_write(base_addr_pinmux+0x11C,0x0);//G2_PAD18	   VI1_DAT3 I	   
	viu_reg_write(base_addr_pinmux+0x120,0x0);//G2_PAD19	   VI1_DAT2 I	   
	viu_reg_write(base_addr_pinmux+0x124,0x0);//G2_PAD20	   VI1_DAT1 I	   
	viu_reg_write(base_addr_pinmux+0x128,0x0);//G2_PAD21	   VI1_DAT0 I	   
	viu_reg_write(base_addr_pinmux+0x12C,0x0);//G2_PAD22	   VI_ADC_REFCLK1	O

	//vio pin reg enhance VI_ADC_REFCLK0/VI_ADC_REFCLK1
	viu_reg_write(dts_info->vio_pin_base+0x30,0x20000);
	viu_reg_write(dts_info->vio_pin_base+0x58,0x20000);
	//i2c gpio down/up mode; VIO Pin reg
	viu_reg_write(dts_info->vpu_pin_base+0x10,0x30000+BIT(0)+BIT(1));//SCL bit2=1 down;bit01:01 up1.8k,10 up4.7k,11 up20k
	viu_reg_write(dts_info->vpu_pin_base+0x14,0x30000+BIT(0)+BIT(1));//SDL bit2=1 down;bit01:01 up1.8k,10 up4.7k,11 up20k
#endif
	viu_reg_set_bit(dts_info->cen_glb_apb_base+0x18,BIT(0)+BIT(1));//glb apb open CKG_VI_ADC_REF0_EN,CKG_VI_ADC_REF1_EN
	viu_reg_write(dts_info->viuclksel_base+0x240,0x1);//sel CKG_VI_ADC_REF0 27m
	viu_reg_write(dts_info->viuclksel_base+0x244,0x1);//sel CKG_VI_ADC_REF1 27m
}
static void viu_qos_set(void)
{
	uint8_t w_low_qos=15;//0-15
	uint8_t w_high_qos=15;
	uint16_t w_low_th=32;//0-2048
	uint16_t w_high_th=256;
	uint32_t w_qos_th_v = w_low_th|(w_low_qos<<12)|(w_high_th<<16)|(w_high_qos<<28);
	uint32_t lite_w_qos_th_v = (w_low_th/4)|(w_low_qos<<10)|((w_high_th/4)<<16)|(w_high_qos<<26);
	//uint32_t lite_w_qos_th_v = (w_low_th)|(w_low_qos<<10)|((w_high_th)<<16)|(w_high_qos<<26);
	struct viu_dts_info *dts_info = get_dts_info();
	uint32_t cfg_w_qos_th_v = viu_reg_read(dts_info->viu_qos_base+0xb4);
	uint32_t cfg_lite_w_qos_th_v = viu_reg_read(dts_info->viu_qos_base+0xb0);
	cfg_lite_w_qos_th_v = cfg_lite_w_qos_th_v>>2;
	if((cfg_w_qos_th_v != 0x0) && (cfg_w_qos_th_v != 0xffffffff)){
		w_qos_th_v = cfg_w_qos_th_v;
		lite_w_qos_th_v = cfg_lite_w_qos_th_v;
	}
	viu_reg_write(dts_info->viu_base+VIU_WBUF_QOS_TH,w_qos_th_v);
	viu_reg_write(dts_info->viu_lite_base+VIU_WBUF_QOS_TH,lite_w_qos_th_v);
	d_inf(D_INF_INFO,"viu_wrqos:viu:0x%x,viulite:0x%x\n",w_qos_th_v,lite_w_qos_th_v);
}
void viu_clk_enable(int enable)
{
	struct viu_dts_info *dts_info = get_dts_info();
	if(enable == 1){
		//release viu lite gate
		viu_reg_set_bit(dts_info->vioaph_base+0x20,BIT(0));
		viu_reg_set_bit(dts_info->vioaph_base+OFFSET_CKG_CFG,BIT(5)+BIT(7)+BIT(8)+BIT(2));//BIT2 ckg_dll_ref_en
		//set clock
		viu_reg_set_bit(dts_info->viuclksel_base+0x0224,BIT(0)+BIT(1));//0x28100224 bit[0-1];0:24m;1:100m;2:200m;3:333m
		viu_soft_release_reset();
	}else{
		//viu_reg_clear_bit(dts_info->vioaph_base+OFFSET_CKG_CFG,BIT(5)+BIT(7)+BIT(8));
	}
}
void viu_set_gpio(void)
{
	struct viu_dts_info *dts_info = get_dts_info();

	//set gpio0 bit5 bit6,下降沿数据采样
	viu_reg_write(dts_info->gpio0_base+4,0x60);//mask
	viu_reg_write(dts_info->gpio0_base+8,0x60);//dir
	viu_reg_write(dts_info->gpio0_base,0x60);//value
}

uint16_t viu_get_stride_byEc(uint16_t w,uint16_t ec_en,uint16_t ec_mode);

static void viu_set_stride_byEc(viu_ch_info *ch_info,uint16_t w,uint16_t ec_en,uint16_t ec_mode)
{
	uint16_t stride = viu_get_stride_byEc(w,ec_en,ec_mode);

	ch_info->y_stride = stride;
	ch_info->c_stride = stride;
}

uint16_t viu_get_stride_byEc(uint16_t w,uint16_t ec_en,uint16_t ec_mode)
{
	uint16_t stride = w;
	uint16_t rest = 0;
	if(ec_en){
		//up to 32 pixels past a block of 128 take 64 bytes
		if((w & 0x7f) >= 1 && (w & 0x7f) <= 32){
			rest = 0x40;
			w &= ~0x7f;
		}
		w = ALIGN_TO(w,128);
		if(ec_mode == T_1DCMP_128BYTE){
			stride = w*128/128;
		}
		else if(ec_mode == T_1DCMP_160BYTE){
			stride = w*160/128;
		}
		else{
			stride = w*192/128;
		}
		stride += rest;
	}
	return stride;
}

static uint16_t viu_get_mirror_minus(uint16_t w,uint16_t ec_en,uint16_t ec_mode)
{
	uint16_t coef = 128;
	if(w%128 == 0){
		coef=128;
	}else{
		coef = w%128;
	}
	if(ec_en){
		if(ec_mode == T_1DCMP_128BYTE){
			coef = 128*128/128;
		}
		else if(ec_mode == T_1DCMP_160BYTE){
			coef = 128*160/128;
		}
		else{
			coef = 128*192/128;
		}
	}
	return coef;
}

static void viu_set_sc(viu_ch_info *ch_info,uint16_t src_w,uint16_t sc_ratio)
{
	uint32_t sc_ratio_regvalue=0;
	uint32_t sc_phase_regvalue=0;
	uint32_t scoef=0;
	uint16_t outw=0;
	//4 taps only do 2x
	if(sc_ratio >= 3)
		ch_info->ch_scl_mode = T_SC_2TAP_MODE;

	if(ch_info->ch_scl_mode == T_SC_2TAP_MODE){
#if 0
		//auto coef
		outw = src_w/sc_ratio;
		sc_ratio_regvalue = (sc_ratio<<22)|(0x400000/outw); 
#else
		//hardcode coef
		outw = src_w/sc_ratio;
		scoef=1024*0.5;
		sc_ratio_regvalue = (1<<31)|(sc_ratio<<22)|(scoef<<12); 
#endif
	}
	else{
		sc_ratio=2;//T_SC_4TAP_MODE Just support sc down 2x
		outw = src_w/sc_ratio;
		sc_phase_regvalue = BIT(31);
		sc_ratio_regvalue = 21<<24|107<<16|107<<8|21;
	}
	ch_info->ch_scl_xphase = sc_phase_regvalue;
	ch_info->ch_scl_xratio = sc_ratio_regvalue;
	ch_info->ch_scl_w = outw;
	return;
}
/*note:for two reasons,should better make first frame not drop
reason1:on screen more faster
reason2:drop frame process cnt logic base on first frame is not drop.
*/
#if 0
void viu_set_dropframe(viu_ch_info *ch_info)
{
	uint8_t src_frame_rate;
	uint8_t dst_frame_rate;
	uint8_t ratio=0;
	src_frame_rate = ch_info->ch_frame_ctrl.src_frame_rate;
	dst_frame_rate = ch_info->ch_frame_ctrl.dst_frame_rate;
	ch_info->ch_rcv_mask1 = 0xffffffff;
	ratio = dst_frame_rate*100/src_frame_rate;
	if(ratio<24){
		//drop 3/4
		ch_info->ch_frame_ctrl.masklen = 4;
		ch_info->ch_rcv_mask0 = 0xfffffff1;
		if(ch_info->field_sensor_flag){
			ch_info->ch_rcv_mask1 = 0xfffffff1;
		}
	}else if(ratio>=24 && ratio <=35){
		//drop 2/3
		ch_info->ch_frame_ctrl.masklen = 3;
		ch_info->ch_rcv_mask0 = 0xfffffff9;
		if(ch_info->field_sensor_flag){
			ch_info->ch_rcv_mask1 = 0xfffffff9;
		}
	}else if(ratio>35 && ratio <=50){
		//drop 1/2
		ch_info->ch_frame_ctrl.masklen = 2;
		ch_info->ch_rcv_mask0 = 0xfffffffd;
		if(ch_info->field_sensor_flag){
			ch_info->ch_rcv_mask1 = 0xfffffffd;
		}
	}else if(ratio>50 && ratio <=67){
		//drop 1/3
		ch_info->ch_frame_ctrl.masklen = 3;
		ch_info->ch_rcv_mask0 = 0xfffffffd;
		if(ch_info->field_sensor_flag){
			ch_info->ch_rcv_mask1 = 0xfffffffd;
		}
	}else{
		//drop 1/4
		ch_info->ch_frame_ctrl.masklen = 4;
		ch_info->ch_rcv_mask0 = 0xfffffffd;
		if(ch_info->field_sensor_flag){
			ch_info->ch_rcv_mask1 = 0xfffffffd;
		}
	}
	return;
}
#else
void viu_set_dropframe(viu_ch_info *ch_info,int opt,int chn_id)
{
	uint8_t src_frame_rate;
	uint8_t dst_frame_rate;
	int i=0;
	uint32_t tmp=0;
	uint8_t step=0;
	uint8_t gap=0;
	uint8_t add_base=0;
	uint8_t add_base_mod=0;
	uint8_t set_bits_cnt=0;
	uint8_t enhance_bits=0;

	src_frame_rate = ch_info->ch_frame_ctrl.src_frame_rate;
	dst_frame_rate = ch_info->ch_frame_ctrl.dst_frame_rate;
	ch_info->ch_rcv_mask0 = 0xffffffff;
	ch_info->ch_rcv_mask1 = 0xffffffff;
	if(dst_frame_rate>src_frame_rate)
	{
		d_inf(D_INF_ERR,"dst_frame_rate:%d>src_frame_rate:%d\n",dst_frame_rate,src_frame_rate);
		return;
	}
	if(src_frame_rate<=30){
		//do nothing
	}else if(src_frame_rate>30 && src_frame_rate<=60){
		src_frame_rate = src_frame_rate/2;
		dst_frame_rate = dst_frame_rate/2;
	}else if(src_frame_rate>60 && src_frame_rate<=90){
		src_frame_rate = src_frame_rate/3;
		dst_frame_rate = dst_frame_rate/3;
	}else if(src_frame_rate>90 && src_frame_rate<=120){
		src_frame_rate = src_frame_rate/4;
		dst_frame_rate = dst_frame_rate/4;
	}else if(src_frame_rate>120 && src_frame_rate<=150){
		src_frame_rate = src_frame_rate/5;
		dst_frame_rate = dst_frame_rate/5;
	}else{
		d_inf(D_INF_ERR,"src_frame_rate:%d toooo large\n",src_frame_rate);
		return;
	}
	ch_info->ch_frame_ctrl.masklen = src_frame_rate;
	if(dst_frame_rate == src_frame_rate)
	{
		goto EXIT;
	}
	step = dst_frame_rate ? src_frame_rate/dst_frame_rate : 0;
	gap = src_frame_rate-(step*dst_frame_rate);
	if(gap>0)
		add_base_mod = dst_frame_rate/gap;
	for(i=0;i<ch_info->ch_frame_ctrl.masklen;i++){
		tmp |= BIT(i);
		//d_inf(D_INF_INFO,"tmp:0x%x\n",tmp);
	}
	ch_info->ch_rcv_mask0 = 0xffffffff & (~tmp);
	ch_info->ch_rcv_mask0 |=BIT(0);
	set_bits_cnt++;
	for(i=1;i<dst_frame_rate;i++){
		int tmp_setbit = 0;
		if(add_base_mod>0 && i%add_base_mod == 0)
			add_base+=1;
		tmp_setbit = step*i+add_base;
		ch_info->ch_rcv_mask0 |= BIT(tmp_setbit);
		if(tmp_setbit<ch_info->ch_frame_ctrl.masklen)
			set_bits_cnt++;
		//d_inf(D_INF_INFO,"%d,step:%d,gap:%d,add_base_mod:%d,mask:0x%x\n",set_bits_cnt,step,gap,add_base_mod,ch_info->ch_rcv_mask0);
	}
	if(set_bits_cnt<dst_frame_rate){
		enhance_bits= dst_frame_rate-set_bits_cnt;
		//d_inf(D_INF_INFO,"enhance_bits:%d\n",enhance_bits);
		for(i=4;i<ch_info->ch_frame_ctrl.masklen;){
			if(enhance_bits<=0)
				break;
			if((ch_info->ch_rcv_mask0&BIT(i)) == 0)
			{
				ch_info->ch_rcv_mask0 |=BIT(i);
				enhance_bits--;
				i+=4;
			}else{
				i++;
			}
		}
	}
	if(ch_info->field_sensor_flag){
		ch_info->ch_rcv_mask1 = ch_info->ch_rcv_mask0;
	}
EXIT:
	d_inf(D_INF_INFO,"viu%d,ch%d,dropframe_en.srcfrate:%d,dstfrate:%d.mask0:0x%x,mask1:0x%x,len:%d\n",opt,chn_id,
		ch_info->ch_frame_ctrl.src_frame_rate,ch_info->ch_frame_ctrl.dst_frame_rate,ch_info->ch_rcv_mask0,
		ch_info->ch_rcv_mask1,ch_info->ch_frame_ctrl.masklen);
	return;
}
#endif

int viu_nextframe_notdrop(viu_ch_info *ch_info,uint8_t cur_mengban_idx,uint8_t cur_field_e_o_flag)
{
	uint8_t mengban_len = ch_info->ch_frame_ctrl.masklen;
	uint8_t next_idx = 0;
	uint32_t mask_base=0;
	if(ch_info->ch_frame_ctrl.dropframe_en == 0)
		return 1;
	if(ch_info->field_sensor_flag){
		if(cur_field_e_o_flag == VIU_FIELD_EVE){
			next_idx = cur_mengban_idx;
			mask_base = ch_info->ch_rcv_mask1;
		}else{
			next_idx = cur_mengban_idx+1;
			if(next_idx == mengban_len)
				next_idx = 0;
			mask_base = ch_info->ch_rcv_mask0;
		}
	}else{
		next_idx = cur_mengban_idx+1;
		if(next_idx == mengban_len)
			next_idx = 0;
		mask_base = ch_info->ch_rcv_mask0;
	}
	//d_inf(D_INF_INFO,"cur_mengban_idx:%d,next_idx:%d\n",cur_mengban_idx,next_idx);
	if((mask_base & BIT(next_idx)) == 0)
		return 0;
	else
		return 1;
}

int viu_curframe_notdrop(viu_ch_info *ch_info,uint8_t cur_mengban_idx)
{
	if(ch_info->ch_frame_ctrl.dropframe_en == 0)
		return 1;
	if((ch_info->ch_rcv_mask0 & BIT(cur_mengban_idx)) == 0)
		return 0;
	else
		return 1;
}
void viu_fix_block_para_in_vdsen(viu_ch_info *ch_info)
{
	int i=0;
	memcpy(ch_info->ch_block_info, ch_info->ch_block_info_ori, MAX_BLOCK_NUM*sizeof(viu_lld_ch_block_info));
	if(ch_info->ch_output_cfg.vdsen){
		for(i=0;i<MAX_BLOCK_NUM;i++){
			ch_info->ch_block_info[i].b_starty =  ch_info->ch_block_info_ori[i].b_starty*2;
			ch_info->ch_block_info[i].b_h =  ch_info->ch_block_info_ori[i].b_h*2;
		}
	}
	if(ch_info->ch_output_cfg.downsamplebypass == 0){
		for(i=0;i<MAX_BLOCK_NUM;i++){
			ch_info->ch_block_info[i].b_startx /= ch_info->ch_downsubsample == 1 ? 4 : 2;
			ch_info->ch_block_info[i].b_w /= ch_info->ch_downsubsample == 1 ? 4 : 2;
		}
	}
	if(ch_info->field_sensor_flag){
		for(i=0;i<MAX_BLOCK_NUM;i++){
			ch_info->ch_block_info[i].b_starty /=2;
			ch_info->ch_block_info[i].b_h /=2;
		}
	}
}

void viu_set_block_direct(int ch_id,viu_ch_info	*ch_info,uint8_t opt)
{
	viu_fix_block_para_in_vdsen(ch_info);
	_viu_ch_block_cfg(ch_id,ch_info,opt);
}
void viu_set_block_bypass(int ch_id,viu_ch_info	*ch_info,uint8_t opt)
{
	uint32_t offset = VIU_OUTPUT_CFG_CH(ch_id);
	int i=0;
	struct viu_dts_info *dts_info = get_dts_info();
	uint32_t base_addr = dts_info->viu_base;
	if(opt == VIU_LLD_OPT_SLAVE)
		base_addr = dts_info->viu_lite_base;

	for(i=0;i<MAX_BLOCK_NUM;i++){
		if(ch_info->ch_output_cfg.blockbypass[i])
			viu_reg_set_bit(base_addr+offset,BIT(i+11));
		else
			viu_reg_clear_bit(base_addr+offset,BIT(i+11));
	}
}
static void viu_init_chn_stream(viu_cfg_info * cfg_info,uint8_t opt,uint32_t chnopt_bitmap,uint8_t enable)
{
	uint8_t i=0;
	uint8_t ec_enable=0;
	uint8_t ec_mode=0;
	uint8_t ds_en=0;
	uint8_t ch_downsubsample=0;
	uint8_t hsd_en=0;
	uint8_t scl_num = 0;
	uint8_t vds_en=0;
	uint16_t out_w=0;
	uint16_t out_h=0;
	viu_ch_info *ch_info=NULL;
	ec_enable = cfg_info->cmp_en;
	ec_mode = cfg_info->viu_enc.bytemode;

	if(enable){
		for(i=0;i<VIU_CHN_MAX;i++){
			if(chnopt_bitmap & BIT(i)){
				ch_info = &cfg_info->ch_info[i];
				ch_info->ch_mode_cfg.force_interlace = 0;
				if(ch_info->field_sensor_flag){
					ec_enable=0;
					ch_info->ch_mode_cfg.force_interlace = 1;
				}
				ch_info->ch_en = 0;
				ch_info->ch_sync_drop_cnt = VIU_SYNC_DROP_NUM;
				ch_info->ch_sof_set_buf_cnt = 0;
				ch_info->ch_sof_cnt = 0;
				ch_info->ch_eof_cnt = 0;
				ch_info->ch_lineovf_cnt = 0;
				ch_info->ch_fieldovf_cnt = 0;
				ch_info->ch_usebusy1_cnt = 0;
				ch_info->ch_lostint_cnt = 0;
				ch_info->ch_lostsync_cnt = 0;
				ch_info->mask_dy_update_flag = 0;
				ch_info->ch_stop_state = VIUSTOP_NOSTOP;
				ch_info->ch_sync_state = VIU_CH_NOSYNC;
				ds_en = (ch_info->ch_output_cfg.downsamplebypass == 1)? 0:1;
				ch_downsubsample = 1<<(ch_info->ch_downsubsample +1);
				hsd_en = ch_info->ch_output_cfg.hsden;
				scl_num = ch_info->ch_scl_num;
				vds_en = ch_info->ch_output_cfg.vdsen;
				out_w = ch_info->ch_crop_w;
				out_h = ch_info->ch_crop_h;
				if(ds_en){
					out_w = out_w/ch_downsubsample;
				}
				viu_set_sc(ch_info,out_w,scl_num);
				if(hsd_en){
					out_w = out_w/scl_num;
				}
				memcpy(ch_info->ch_block_info, ch_info->ch_block_info_ori, MAX_BLOCK_NUM*sizeof(viu_lld_ch_block_info));
				if(vds_en){
					out_h = out_h/2;
				}
				viu_fix_block_para_in_vdsen(ch_info);
				ch_info->ch_out_w = out_w;
				ch_info->ch_out_h = out_h;
				viu_set_stride_byEc(ch_info,out_w,ec_enable,ec_mode);
				ch_info->mirr_minus_coef = viu_get_mirror_minus(out_w,ec_enable,ec_mode);
				if(ec_enable){
					//ec need yuv422 output
					ch_info->ch_output_cfg.ycsampmode = T_VIU_OUT_YUV422;
				}
				//always open drop en for supporting Dynamic setting fps
				ch_info->ch_frame_ctrl.dropframe_en = 1;//viu_is_open_dropframe(ch_info);
				d_inf(D_INF_INFO,"%s,ch%d_cropwxh:%dx%d;outwxh:%dx%d,hds:%d-%d,hsd:%d-%d,vds:%d,stride:%d,ec:%d-%d,drop_en:%d,mirr:%d,flip:%d\n",opt==VIU_LLD_OPT_MASTER?"Master":"Lite",i,ch_info->ch_crop_w,ch_info->ch_crop_h,
						out_w,out_h,ds_en,ch_downsubsample,hsd_en,scl_num,vds_en,ch_info->y_stride,ec_enable,ec_mode,ch_info->ch_frame_ctrl.dropframe_en,ch_info->mirr_en,ch_info->flip_en);
				if(ch_info->ch_frame_ctrl.dropframe_en){
					viu_set_dropframe(ch_info,opt,i);
				}
			}
		}
	}else{

	}
	return;
}
void viu_gen_shadow_data(viu_cfg_info* cfg_info,uint8_t chn_id,uint32_t in_yaddr,
	uint32_t in_uvaddr,uint8_t cur_field_e_o_flag,viu_chn_shadow_info *shadow_info,uint8_t reserved_flag)
{
	uint32_t y = in_yaddr;
	uint32_t uv = in_uvaddr;
	int16_t y_stride = 0;
	int16_t c_stride = 0;
	int16_t y_stride_formirr = 0;
	int16_t c_stride_formirr = 0;

	viu_ch_info *ch_info=&cfg_info->ch_info[chn_id];
	//uint8_t ec_en = cfg_info->cmp_en;
	//uint8_t ec_mode = cfg_info->viu_enc.bytemode;
	uint8_t mirr_minus_coef = ch_info->mirr_minus_coef;
	uint8_t fmt=ch_info->ch_output_cfg.ycsampmode;
	uint16_t w=ch_info->ch_out_w;
	uint16_t h=ch_info->ch_out_h;

	y_stride = ch_info->y_stride;
	c_stride = ch_info->c_stride;
	y_stride_formirr = ch_info->y_stride;
	c_stride_formirr = ch_info->c_stride; 
#if VIU_DEINT_USE_MA3
	if(ch_info->field_sensor_flag){
		if(ch_info->mirr_en){
			y_stride = ALIGN(ch_info->y_stride,128);
			c_stride = ALIGN(ch_info->c_stride,128);
		}else{
			y_stride = ch_info->y_stride;
			c_stride = ch_info->c_stride;
		}
		if(reserved_flag == 0){
			c_stride = c_stride*2;
			//y_stride = y_stride*2;
		}else{
			y_stride = y_stride/2;
			c_stride = c_stride/2;
		}

		if(cur_field_e_o_flag == VIU_FIELD_EVE){
			//set next field is VIU_FIELD_ODD
			if(ch_info->mirr_en){
				//y = y+ALIGN(ch_info->y_stride,128);
				uv = uv+ALIGN(ch_info->c_stride,128);
			}else{
				//y = y+(ch_info->y_stride);
				uv = uv+(ch_info->c_stride);
			}
		}
	}
#endif
	if(ch_info->flip_en && ch_info->mirr_en){
		if(fmt==T_VIU_OUT_YUV420){
			y = y+y_stride*h-y_stride+y_stride-mirr_minus_coef;
			uv = uv+c_stride*h/2-c_stride+c_stride-mirr_minus_coef;
		}else{
			y = y+y_stride*h-y_stride+y_stride-mirr_minus_coef;
			uv = uv+c_stride*h-c_stride+c_stride-mirr_minus_coef;
		}
	}else if(ch_info->flip_en){
		if(fmt==T_VIU_OUT_YUV420){
			y= y+y_stride*h-y_stride;
			uv = uv+c_stride*h/2-c_stride;
		}else{
			y = y+y_stride*h-y_stride;
			uv = uv+c_stride*h-c_stride;
		}
	}else if(ch_info->mirr_en){
		y = y+y_stride_formirr-mirr_minus_coef;
		uv = uv+c_stride_formirr-mirr_minus_coef;
	}


	if(ch_info->flip_en){
		y_stride = -y_stride;
		c_stride = -c_stride;
	}
	//d_inf(D_INF_INFO,"flip:%d,mirror:%d:%x,%x,stride:%d\n",ch_info->flip_en,ch_info->mirr_en,y,uv,stride);

	shadow_info->addr_y = y;
	shadow_info->addr_c = uv;
	shadow_info->y_stride = y_stride;
	shadow_info->c_stride = c_stride;
	shadow_info->w = w;
	shadow_info->h = h;
}

int viu_testmode_is_en(viu_cfg_info *cfg_info)
{
	return cfg_info->viu_testmode.testmode_en;
}

int viu_init_dev_cfg(void)
{
	int i=0;
	struct viu_dev_mgr *viu_mgr = get_viu_dev_mgr();

	viu_cfg_info * master_cfg_info = &viu_mgr->viu_item[VIU_LLD_OPT_MASTER];
	viu_cfg_info * slave_cfg_info = &viu_mgr->viu_item[VIU_LLD_OPT_SLAVE];
	memset(viu_mgr->viu_item,0,sizeof(viu_cfg_info)*VIU_DEV_CNT);
	memset(&viu_mgr->buf_mgr,0,sizeof(struct viu_buf_mgr));
	viu_mgr->viu_ctl_ad_flag=0;
	viu_mgr->ad_type=0;
	memset(&viu_mgr->hld_ctx,0,sizeof(viu_lld_hld_cb_t));
	memset(&viu_mgr->sensor_info[0],0,sizeof(viu_lld_sensor_info)*VIU_CHN_MAX);
	viu_mgr->ad_on[0]=0;
	viu_mgr->ad_on[1]=0;
	viu_mgr->portstreamon[0]=0;
	viu_mgr->portstreamon[1]=0;
	//viu_mgr_lock init in probe
	//mutex_init(&viu_mgr->viu_mgr_lock);
	//init buf mgr
	viu_init_buf_mgr(viu_mgr);
	viu_init_disirq_work(viu_mgr);
	viu_init_dig_work(viu_mgr);
	viu_mgr->overflow_cnt = 0;
	viu_mgr->overflow_work_status = VIU_WORK_STATUS_IDLE;
	//init master and slave viu_cfg_info
	memcpy(&master_cfg_info->viu_testmode,&viu_master_def_testmode,sizeof(viu_testmode_info));
	master_cfg_info->cmp_en = 0;
	master_cfg_info->ch_enable = 0;
	master_cfg_info->clk_enable = 0xff;
	memcpy(&master_cfg_info->port_info[0],&viu_master_def_port,sizeof(viu_port_info));
	memcpy(&master_cfg_info->port_info[1],&viu_master_def_port,sizeof(viu_port_info));
	memcpy(slave_cfg_info, master_cfg_info, sizeof(viu_cfg_info));
	master_cfg_info->opt = VIU_LLD_OPT_MASTER;
	master_cfg_info->viu_enc = viu_def_enc;
	for(i=0;i<VIU_CHN_MAX;i++){
		master_cfg_info->ch_info[i] = viu_master_def_ch0;
	}
	master_cfg_info->port_info[1] = master_cfg_info->port_info[0];

	slave_cfg_info->opt = VIU_LLD_OPT_SLAVE;
	slave_cfg_info->viu_enc = viu_def_enc;
	for(i=0;i<VIU_CHN_MAX;i++){
		slave_cfg_info->ch_info[i] = viu_master_def_ch0;
	}
	slave_cfg_info->port_info[1] = slave_cfg_info->port_info[0];

	return 0;
}

static int viu_reset_viu_mgr_2default(void)
{
	int i=0;
	struct viu_dev_mgr *viu_mgr = get_viu_dev_mgr();
	viu_cfg_info * master_cfg_info = &viu_mgr->viu_item[VIU_LLD_OPT_MASTER];
	viu_cfg_info * slave_cfg_info = &viu_mgr->viu_item[VIU_LLD_OPT_SLAVE];

	d_inf(D_INF_INFO,"viu_reset_viu_mgr_2default\n");

	//init master and slave viu_cfg_info
	memcpy(&master_cfg_info->viu_testmode,&viu_master_def_testmode,sizeof(viu_testmode_info));
	master_cfg_info->cmp_en = 0;
	master_cfg_info->ch_enable = 0;
	master_cfg_info->clk_enable = 0xff;
	memcpy(&master_cfg_info->port_info[0],&viu_master_def_port,sizeof(viu_port_info));
	memcpy(&master_cfg_info->port_info[1],&viu_master_def_port,sizeof(viu_port_info));
	memcpy(slave_cfg_info, master_cfg_info, sizeof(viu_cfg_info));

	master_cfg_info->opt = VIU_LLD_OPT_MASTER;
	master_cfg_info->viu_enc = viu_def_enc;
	for(i=0;i<VIU_CHN_MAX;i++){
		master_cfg_info->ch_info[i] = viu_master_def_ch0;
	}
	master_cfg_info->port_info[1] = master_cfg_info->port_info[0];

	slave_cfg_info->opt = VIU_LLD_OPT_SLAVE;
	slave_cfg_info->viu_enc = viu_def_enc;
	for(i=0;i<VIU_CHN_MAX;i++){
		slave_cfg_info->ch_info[i] = viu_master_def_ch0;
	}
	slave_cfg_info->port_info[1] = slave_cfg_info->port_info[0];

	viu_mgr->viu_ctl_ad_flag = 0;
	viu_mgr->portstreamon[0]=0;
	viu_mgr->portstreamon[1]=0;
	viu_mgr->ad_on[0]=0;
	viu_mgr->ad_on[1]=0;
	memset(&viu_mgr->sensor_info[0],0,sizeof(viu_lld_sensor_info)*VIU_CHN_MAX);
	return 0;
}	

static int viu_reset_chninfo_bq_2default(struct viu_buf_mgr * buf_mgr,viu_cfg_info * cfg_info,uint8_t opt,uint32_t chnopt_bitmap)
{
	int i=0;int j=0;
	viu_ch_info *ch_info = NULL;
	struct viu_buf_queue *buf_queue =  NULL;
	struct viu_qbuf_buffer_info *buf_item = NULL;

	for(i=0;i<VIU_CHN_MAX;i++)
	{
		if(chnopt_bitmap & BIT(i)){
			ch_info = &cfg_info->ch_info[i];
			memset(ch_info,0,sizeof(viu_ch_info));
			if(opt == VIU_LLD_OPT_MASTER){
				cfg_info->ch_info[i] = viu_master_def_ch0;
				buf_queue=&buf_mgr->viu_master_bq[i];
				buf_queue->buf_mgr = buf_mgr;
				buf_queue->opt = VIU_LLD_OPT_MASTER;
				INIT_LIST_HEAD(&buf_queue->idle_buf);
				INIT_LIST_HEAD(&buf_queue->busy_buf);
				buf_queue->busy_buf_cnt = 0;
				buf_queue->idle_buf_cnt= 0;
				buf_queue->enqueue_cnt = 0;
				for(j=0;j<VIU_QUEUE_BUF_MAX;j++){
					buf_item = &buf_queue->buf_q[j];
					memset(buf_item,0,sizeof(struct viu_qbuf_buffer_info));
					buf_item->array_id = j;
					buf_item->buf_status = VIU_BUFSTS_INITED;
					INIT_LIST_HEAD(&buf_item->hook);
					buf_item->parqueue = buf_queue;
				}
				for(j=0;j<VIU_FAKE_BUF_MAX;j++){
					buf_item = &buf_queue->fake_buf[j];
					memset(buf_item,0,sizeof(struct viu_qbuf_buffer_info));
					buf_item->array_id=0xff;
					buf_item->buf_status = VIU_BUFSTS_INITED;
					INIT_LIST_HEAD(&buf_item->hook);
					buf_item->parqueue = buf_queue;
				}
			}else{
				cfg_info->ch_info[i] = viu_master_def_ch0;
				buf_queue=&buf_mgr->viu_slave_bq[i];
				buf_queue->buf_mgr = buf_mgr;
				buf_queue->opt = VIU_LLD_OPT_SLAVE;
				INIT_LIST_HEAD(&buf_queue->idle_buf);
				INIT_LIST_HEAD(&buf_queue->busy_buf);
				buf_queue->busy_buf_cnt = 0;
				buf_queue->idle_buf_cnt= 0;
				buf_queue->enqueue_cnt = 0;
				for(j=0;j<VIU_QUEUE_BUF_MAX;j++){
					buf_item = &buf_queue->buf_q[j];
					memset(buf_item,0,sizeof(struct viu_qbuf_buffer_info));
					buf_item->array_id = j;
					buf_item->buf_status = VIU_BUFSTS_INITED;
					INIT_LIST_HEAD(&buf_item->hook);
					buf_item->parqueue = buf_queue;
				}
				for(j=0;j<VIU_FAKE_BUF_MAX;j++){
					buf_item = &buf_queue->fake_buf[j];
					memset(buf_item,0,sizeof(struct viu_qbuf_buffer_info));
					buf_item->array_id=0xff;
					buf_item->buf_status = VIU_BUFSTS_INITED;
					INIT_LIST_HEAD(&buf_item->hook);
					buf_item->parqueue = buf_queue;
				}
			}
		}
	}
	return 0;
}

static int viu_reset_bq_2default(struct viu_buf_mgr * buf_mgr,viu_cfg_info * cfg_info,uint8_t opt,uint32_t chnopt_bitmap)
{
	int i=0;int j=0;
	struct viu_buf_queue *buf_queue =  NULL;
	struct viu_qbuf_buffer_info *buf_item = NULL;

	for(i=0;i<VIU_CHN_MAX;i++)
	{
		if(chnopt_bitmap & BIT(i)){;
			if(opt == VIU_LLD_OPT_MASTER){
				buf_queue=&buf_mgr->viu_master_bq[i];
				buf_queue->buf_mgr = buf_mgr;
				buf_queue->opt = VIU_LLD_OPT_MASTER;
				INIT_LIST_HEAD(&buf_queue->idle_buf);
				INIT_LIST_HEAD(&buf_queue->busy_buf);
				buf_queue->busy_buf_cnt = 0;
				buf_queue->idle_buf_cnt= 0;
				buf_queue->enqueue_cnt = 0;
				for(j=0;j<VIU_QUEUE_BUF_MAX;j++){
					buf_item = &buf_queue->buf_q[j];
					memset(buf_item,0,sizeof(struct viu_qbuf_buffer_info));
					buf_item->array_id = j;
					buf_item->buf_status = VIU_BUFSTS_INITED;
					INIT_LIST_HEAD(&buf_item->hook);
					buf_item->parqueue = buf_queue;
				}
				for(j=0;j<VIU_FAKE_BUF_MAX;j++){
					buf_item = &buf_queue->fake_buf[j];
					memset(buf_item,0,sizeof(struct viu_qbuf_buffer_info));
					buf_item->array_id=0xff;
					buf_item->buf_status = VIU_BUFSTS_INITED;
					INIT_LIST_HEAD(&buf_item->hook);
					buf_item->parqueue = buf_queue;
				}
			}else{
				buf_queue=&buf_mgr->viu_slave_bq[i];
				buf_queue->buf_mgr = buf_mgr;
				buf_queue->opt = VIU_LLD_OPT_SLAVE;
				INIT_LIST_HEAD(&buf_queue->idle_buf);
				INIT_LIST_HEAD(&buf_queue->busy_buf);
				buf_queue->busy_buf_cnt = 0;
				buf_queue->idle_buf_cnt= 0;
				buf_queue->enqueue_cnt = 0;
				for(j=0;j<VIU_QUEUE_BUF_MAX;j++){
					buf_item = &buf_queue->buf_q[j];
					memset(buf_item,0,sizeof(struct viu_qbuf_buffer_info));
					buf_item->array_id = j;
					buf_item->buf_status = VIU_BUFSTS_INITED;
					INIT_LIST_HEAD(&buf_item->hook);
					buf_item->parqueue = buf_queue;
				}
				for(j=0;j<VIU_FAKE_BUF_MAX;j++){
					buf_item = &buf_queue->fake_buf[j];
					memset(buf_item,0,sizeof(struct viu_qbuf_buffer_info));
					buf_item->array_id=0xff;
					buf_item->buf_status = VIU_BUFSTS_INITED;
					INIT_LIST_HEAD(&buf_item->hook);
					buf_item->parqueue = buf_queue;
				}
			}
		}
	}
	return 0;
}


/*
 * The tasklets move buffers between the same queues, and an interrupt that
 * came before the channel stopped can still run one: keep them out while the
 * queues are flushed and set up again.
 */
static void viu_hold_tasklets(struct viu_dev_mgr *viu_mgr)
{
	int i;

	for(i=0;i<VIU_DEV_CNT;i++)
		tasklet_disable(&viu_mgr->viu_tasklet.tasklet[i]);
}

static void viu_release_tasklets(struct viu_dev_mgr *viu_mgr)
{
	int i;

	for(i=0;i<VIU_DEV_CNT;i++)
		tasklet_enable(&viu_mgr->viu_tasklet.tasklet[i]);
}

static int viu_flush_bufq(struct viu_buf_mgr * buf_mgr,viu_cfg_info * cfg_info,uint8_t opt,uint32_t chnopt_bitmap)
{
	int i=0;int j=0;
	struct viu_buf_queue *buf_queue =  NULL;
	struct viu_qbuf_buffer_info *buf_item = NULL;
	struct viu_dev_mgr *viu_mgr= buf_mgr->viu_mgr;

	for(i=0;i<VIU_CHN_MAX;i++)
	{
		if(chnopt_bitmap & BIT(i)){
			if(opt == VIU_LLD_OPT_MASTER)
				buf_queue=&buf_mgr->viu_master_bq[i];
			else
				buf_queue=&buf_mgr->viu_slave_bq[i];
			for(j=0;j<VIU_QUEUE_BUF_MAX;j++){
				buf_item = &buf_queue->buf_q[j];
				if(buf_item->buf_status == VIU_BUFSTS_IDLE || buf_item->buf_status == VIU_BUFSTS_BUSY){
					viu_lld_buf_info ret_buf_info={0};
					viu_lld_cb_info lld_cb_info;
					lld_cb_info.viu_id = opt;
					lld_cb_info.chn_id = i;
					ret_buf_info.opt=opt;
					ret_buf_info.chn_id = i;
					ret_buf_info.buf_idx = buf_item->buf_idx;
					ret_buf_info.buf_type = LLD_INVALID_BUF;//flush buf
					ret_buf_info.buf = buf_item->buf;
					ret_buf_info.buf.frmae_id = 0;
					viu_deliver(viu_mgr,&ret_buf_info,lld_cb_info);
					buf_item->buf_status = VIU_BUFSTS_INITED;
				}
			}
		}
	}
	return 0;
}
#if VIU_USE_HRTIMER
static void viu_disirq_send_cb(uint8_t opt,uint8_t chn,viu_ch_info *chn_info)
{
	struct viu_dev_mgr *viu_mgr =get_viu_dev_mgr();
	viu_lld_buf_info ret_buf_info={0};
	viu_lld_cb_info lld_cb_info;
	//d_inf(D_INF_INFO,"opt:%d,chn_id:%d,viu_disirq_send_cb\n",opt,chn);
	lld_cb_info.viu_id = opt;
	lld_cb_info.chn_id = chn;
	ret_buf_info.opt=opt;
	ret_buf_info.chn_id = chn;
	ret_buf_info.buf_idx = 0;
	ret_buf_info.buf_type = LLD_INVALID_TIMER_TRIGGER_BUF;
	ret_buf_info.buf.frmae_id = chn_info->ch_eof_cnt;
	ret_buf_info.frame_type = VIU_LLD_FRAME;
	if(chn_info->field_sensor_flag){
	ret_buf_info.buf.frmae_id = chn_info->ch_eof_cnt/2;
	ret_buf_info.frame_type = chn_info->ch_eof_cnt%2 == 0?VIU_LLD_FIELD_TOP :VIU_LLD_FIELD_BOTTOM;
	//d_inf(D_INF_INFO,"viuirq:eof:opt:%d,chn_id:%d,frameid:%d,frame_type:%d,yadd:0x%x\n",opt,chn_id,ret_buf_info.buf.frmae_id,ret_buf_info.frame_type,ret_buf_info.buf.phyAddr[0]);
	}
	viu_deliver(viu_mgr,&ret_buf_info,lld_cb_info);
	chn_info->ch_eof_cnt++;
}
void viu_disirq_tasklet_hdl(unsigned long data)
{
	struct viu_disirq_tasklet_info  *disirq_tasklet = (struct viu_disirq_tasklet_info *)data;
	unsigned long irq_flags;
	unsigned long master_bitmap=0;
	unsigned long slave_bitmap=0;
	struct viu_dev_mgr *viu_mgr =get_viu_dev_mgr();
	viu_cfg_info * cfg_info = NULL;
	viu_ch_info *chn_info = NULL;

	int i=0;
	unsigned long map = 0;
	uint8_t chn_id = 0;
	uint8_t bit = 0;

	spin_lock_irqsave(&disirq_tasklet->lock, irq_flags);
	master_bitmap = disirq_tasklet->master_chn_bitmap;
	disirq_tasklet->master_chn_bitmap = 0;
	slave_bitmap = disirq_tasklet->slave_chn_bitmap;
	disirq_tasklet->slave_chn_bitmap = 0;
	spin_unlock_irqrestore(&disirq_tasklet->lock, irq_flags);

	map=master_bitmap;
	cfg_info = &viu_mgr->viu_item[VIU_LLD_OPT_MASTER];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
		    break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		chn_info = &cfg_info->ch_info[chn_id];
		viu_disirq_send_cb(VIU_LLD_OPT_MASTER,chn_id,chn_info);
	}

	map=slave_bitmap;
	cfg_info = &viu_mgr->viu_item[VIU_LLD_OPT_SLAVE];
	for (i = 0; i < VIU_CHN_MAX; i++) {
		if(map == 0)
		    break;
		bit = find_first_bit(&map, BITS_PER_LONG);
		map &= ~(1 << bit);
		chn_id = bit;
		chn_info = &cfg_info->ch_info[chn_id];
		viu_disirq_send_cb(VIU_LLD_OPT_SLAVE,chn_id,chn_info);
	}
}

static enum hrtimer_restart hrtimer_fakeirq_buf_handle(struct hrtimer *timer)
{
	struct viu_chn_hr_timer *viu_hrtimer = container_of(timer, struct viu_chn_hr_timer, hr_timer);
	uint8_t opt=viu_hrtimer->opt;
	uint8_t chn=viu_hrtimer->chn_id;
	struct viu_dev_mgr *viu_mgr =get_viu_dev_mgr();
	struct viu_disirq_tasklet_info	*disirq_tasklet = &viu_mgr->disirq_tasklet;
	viu_cfg_info *cfg_info = NULL;
	viu_ch_info *chn_info = NULL;
	cfg_info = &viu_mgr->viu_item[opt];
	chn_info = &cfg_info->ch_info[chn];
	if(chn_info->dis_irq){
		unsigned long irq_flags;
		spin_lock_irqsave(&disirq_tasklet->lock, irq_flags);
		if(opt == VIU_LLD_OPT_MASTER)
			disirq_tasklet->master_chn_bitmap |= BIT(chn);
		else
			disirq_tasklet->slave_chn_bitmap |= BIT(chn);
		spin_unlock_irqrestore(&disirq_tasklet->lock, irq_flags);

		tasklet_hi_schedule(&disirq_tasklet->tasklet);
		hrtimer_forward_now(timer, ktime_set(chn_info->timework_delay_time / 1000,(chn_info->timework_delay_time % 1000) * 1000000));
		return HRTIMER_RESTART;
	}

	return HRTIMER_NORESTART;
}  
#endif

/* The channels' dis_irq must be 0, or the handler starts its timer again */
static void viu_cancel_disirq_timer(struct viu_dev_mgr *viu_mgr,uint8_t opt,uint32_t chnopt_bitmap)
{
	struct viu_chn_hr_timer *t;
	int i;

	for(i=0;i<VIU_CHN_MAX;i++){
		t = &viu_mgr->viu_disirq_work.viu_hr_timer[opt][i];
		if((chnopt_bitmap & BIT(i)) && t->ht_timer_inited)
			hrtimer_cancel(&t->hr_timer);
	}
}

/* For the end of the driver: no timer and no work after this */
void viu_stop_timers(struct viu_dev_mgr *viu_mgr)
{
	int opt;

	for(opt=0;opt<VIU_DEV_CNT;opt++){
		viu_set_chn_disirqmode(&viu_mgr->viu_item[opt],opt,0xff,0);
		viu_cancel_disirq_timer(viu_mgr,opt,0xff);
	}
	if(viu_mgr->dig_work.inited)
		viu_dig_work_disable(viu_mgr);
}

static int viu_start_disirq_work(struct viu_dev_mgr * viu_mgr,viu_cfg_info * cfg_info,uint8_t opt,uint32_t chnopt_bitmap)
{
	int i=0;
	viu_ch_info *ch_info = NULL;
	int fps=0;
	for(i=0;i<VIU_CHN_MAX;i++)
	{
		if(chnopt_bitmap & BIT(i)){
			ch_info = &cfg_info->ch_info[i];
			fps=ch_info->ch_frame_ctrl.dst_frame_rate;
			ch_info->timework_delay_time = viu_frame_ms(fps);
#if VIU_USE_HRTIMER
			d_inf(D_INF_INFO,"opt%d_ch%d start hrtimer:%dms,fps:%d\n",opt,i,ch_info->timework_delay_time,fps);
			if(viu_mgr->viu_disirq_work.viu_hr_timer[opt][i].ht_timer_inited == 0){
				viu_mgr->viu_disirq_work.viu_hr_timer[opt][i].ht_timer_inited = 1;
				viu_mgr->viu_disirq_work.viu_hr_timer[opt][i].opt = opt;
				viu_mgr->viu_disirq_work.viu_hr_timer[opt][i].chn_id = i;
				hrtimer_setup(&viu_mgr->viu_disirq_work.viu_hr_timer[opt][i].hr_timer,
					      hrtimer_fakeirq_buf_handle, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
			}
		    hrtimer_start(&viu_mgr->viu_disirq_work.viu_hr_timer[opt][i].hr_timer,
							ktime_set(ch_info->timework_delay_time / 1000,
							(ch_info->timework_delay_time % 1000) * 1000000),HRTIMER_MODE_REL);
#else	
			d_inf(D_INF_INFO,"opt%d_ch%d start normal timer:%dms,fps:%d\n",opt,i,ch_info->timework_delay_time,fps);
			schedule_delayed_work(&viu_mgr->viu_disirq_work.disirq_work[opt][i].disirq_work, msecs_to_jiffies(ch_info->timework_delay_time));
#endif
		}
	}
	return 0;

}
static int viu_max_sensor_w(struct viu_dev_mgr *viu_mgr,int port_id)
{
	int i=0;
	int sensor_w = viu_mgr->sensor_info[port_id*4].sensor_size.w;
	for(i=port_id*4;i<port_id*4+4;i++){
		//d_inf(D_INF_INFO,"size:%d\n",viu_mgr->sensor_info[i].sensor_size.w);
		if(sensor_w < viu_mgr->sensor_info[i].sensor_size.w)
			sensor_w = viu_mgr->sensor_info[i].sensor_size.w;
	}
	return sensor_w;
}

#if 0 /*def CONFIG_VIDEO_MOLCHIP_TP28XX*/
extern int mc_tp2828_module_init(int mux_num,int fps_mode,int port_id,int is_dll_mode,viu_lld_sensor_info sensor_info[VIU_CHN_MAX]);
#else
#endif

static int viu_ad_stream_on(struct viu_dev_mgr *viu_mgr,int port_id)
{
	viu_cfg_info * master_cfg_info = &viu_mgr->viu_item[VIU_LLD_OPT_MASTER];
	int fps_mode = viu_mgr->sensor_info[port_id*4].sensor_fps;
	int sensor_w = viu_max_sensor_w(viu_mgr,port_id);
	int mux_num = NVP1MUX;
	d_inf(D_INF_INFO,"viu_ad_stream_on:port:%d.maxsize:%d\n",port_id,sensor_w);
	if(master_cfg_info->port_info[port_id].port_cfg.muxmode == 1)
	{
		if(sensor_w<1280) mux_num=NVP1MUX_SD;
		else if(sensor_w>=1280 && sensor_w<1920) mux_num=NVP1MUX;
		else if(sensor_w>=1920) mux_num=NVP1MUX_FHD;
		else{
			d_inf(D_INF_ERR,"port sensor info err:sensor %d,mux:%d\n",sensor_w,master_cfg_info->port_info[port_id].port_cfg.muxmode );
			return -1;
		}
	}
	else if(master_cfg_info->port_info[port_id].port_cfg.muxmode == 2)
	{
		if(sensor_w<1280) mux_num=NVP2MUX_SD;
		else if(sensor_w>=1280 && sensor_w<1920) mux_num=NVP2MUX;
		else if(sensor_w>=1920) mux_num=NVP2MUX_FHD;
		else{
			d_inf(D_INF_ERR,"port sensor info err:sensor %d,mux:%d\n",sensor_w,master_cfg_info->port_info[port_id].port_cfg.muxmode );
			return -1;
		}
	}
	else if(master_cfg_info->port_info[port_id].port_cfg.muxmode == 3)
	{
		if(sensor_w<1280) mux_num=NVP4MUX_SD;
		else if(sensor_w>=1280 && sensor_w<1920) mux_num=NVP4MUX;
		else if(sensor_w>=1920) mux_num=NVP4MUX_FHD;
		else{
			d_inf(D_INF_ERR,"port sensor info err:sensor %d,mux:%d\n",sensor_w,master_cfg_info->port_info[port_id].port_cfg.muxmode );
			return -1;
		}
	}
	if(viu_mgr->ad_type == AD_NEXTCHIP){
		pr_info("[viulld]viuerr:not support nextchip");
	}
	if(viu_mgr->ad_type == AD_TP2828){
		if(master_cfg_info->port_info[port_id].port_cap.capen == 1){
	#if 0 /*def CONFIG_VIDEO_MOLCHIP_TP28XX*/
			mc_tp2828_module_init(mux_num,fps_mode,port_id,master_cfg_info->port_info[port_id].port_cap.edgemode,viu_mgr->sensor_info);
	#else
			tp2828_module_init(mux_num,fps_mode,port_id,master_cfg_info->port_info[port_id].port_cap.edgemode,viu_mgr->sensor_info);
	#endif
		}
	}
	return 0;
}

static int viu_chn_already_streamon(viu_cfg_info *viu_info,uint32_t chnopt_bitmap)
{
	int i=0;
	viu_ch_info *ch_info = NULL;
	for(i=0;i<VIU_CHN_MAX;i++){
		if(chnopt_bitmap & BIT(i)){
			ch_info = &viu_info->ch_info[i];
			if(ch_info->ch_en){
				d_inf(D_INF_INFO,"viu%d,chn%d,already stream on\n",viu_info->opt,i);
				return 1;
			}
		}
	}
	return 0;
}

static int viu_chn_already_streamoff(viu_cfg_info *viu_info,uint32_t chnopt_bitmap)
{
	int i=0;
	viu_ch_info *ch_info = NULL;
	for(i=0;i<VIU_CHN_MAX;i++){
		if(chnopt_bitmap & BIT(i)){
			ch_info = &viu_info->ch_info[i];
			if(!ch_info->ch_en){
				d_inf(D_INF_INFO,"viu%d,chn%d,already stream off\n",viu_info->opt,i);
				return 1;
			}
		}
	}
	return 0;
}
static int viu_have_port0_chn(uint32_t chnopt_bitmap)
{
	if(chnopt_bitmap&0x0f)
		return 1;
	else
		return 0;
}
static int viu_have_port1_chn(uint32_t chnopt_bitmap)
{
	if(chnopt_bitmap&0xf0)
		return 1;
	else
		return 0;
}
static int viu_port0_allchn_closed(uint32_t chnopt_bitmap)
{
	if((chnopt_bitmap&0x0f) == 0)
		return 1;
	else
		return 0;
}
static int viu_port1_allchn_closed(uint32_t chnopt_bitmap)
{
	if((chnopt_bitmap&0xf0) == 0)
		return 1;
	else
		return 0;
}

/*call scenario: channel stream on in real data*/
int viu_dev_chn_dis_irq(viu_lld_stream_info * stream_info)
{
	//todo:safe stream off.need make sure all channel buf not used by hw.
	viu_cfg_info * master_cfg_info = get_cfg_info(VIU_LLD_OPT_MASTER);
	viu_cfg_info * slave_cfg_info = get_cfg_info(VIU_LLD_OPT_SLAVE);
	struct viu_dev_mgr *viu_mgr = get_viu_dev_mgr();
	char stop_irq_mode = stream_info->dis_irq_mode_en;
	d_inf(D_INF_INFO,"viu_dev_chn_dis_irq:dis_irqmode:%d,master:0x%x,slave:0x%x.portstream:%d-%d\n",stop_irq_mode,stream_info->master_chnopt_bitmap,stream_info->slave_chnopt_bitmap,viu_mgr->portstreamon[0],viu_mgr->portstreamon[1]);
	
	if(viu_chn_already_streamoff(master_cfg_info,stream_info->master_chnopt_bitmap)||
				viu_chn_already_streamoff(slave_cfg_info,stream_info->slave_chnopt_bitmap)){
		//viu_lld_dump_mgr();
	}

	master_cfg_info->ch_enable &= ~stream_info->master_chnopt_bitmap;
	slave_cfg_info->ch_enable &= ~stream_info->slave_chnopt_bitmap;
	if(stop_irq_mode == 1)
	{
		viu_set_chn_disirqmode(slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap,1);
		viu_set_chn_disirqmode(master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap,1);
		viu_force_streamoff_chn(slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap);
		viu_force_streamoff_chn(master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap);
		//flush buf to HLD
		viu_hold_tasklets(viu_mgr);
		viu_flush_bufq(&viu_mgr->buf_mgr,slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap);
		viu_flush_bufq(&viu_mgr->buf_mgr,master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap);
		//reset bq
		viu_reset_bq_2default(&viu_mgr->buf_mgr,slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap);
		viu_reset_bq_2default(&viu_mgr->buf_mgr,master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap);
		viu_release_tasklets(viu_mgr);
		//start timer
		viu_start_disirq_work(viu_mgr,slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap);
		viu_start_disirq_work(viu_mgr,master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap);
	}
	return 0;
}

int viu_dev_chn_en_irq(viu_lld_stream_info * stream_info)
{
	viu_cfg_info * master_cfg_info = get_cfg_info(VIU_LLD_OPT_MASTER);
	viu_cfg_info * slave_cfg_info = get_cfg_info(VIU_LLD_OPT_SLAVE);
	struct viu_dev_mgr *viu_mgr = get_viu_dev_mgr();
	int i=0;
	int ret=0;
	d_inf(D_INF_INFO,"viu_dev_chn_en_irq:master:0x%x,slave:0x%x.portstream:%d-%d\n",stream_info->master_chnopt_bitmap,stream_info->slave_chnopt_bitmap,viu_mgr->portstreamon[0],viu_mgr->portstreamon[1]);
	viu_set_chn_disirqmode(slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap,0);
	viu_set_chn_disirqmode(master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap,0);
	viu_cancel_disirq_timer(viu_mgr,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap);
	viu_cancel_disirq_timer(viu_mgr,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap);
	viu_init_chn_stream(master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap,1);
	viu_init_chn_stream(slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap,1);
	viu_set_chn_cfg_to_reg(master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap);
	viu_set_chn_cfg_to_reg(slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap);
	for(i=0;i<VIU_CHN_MAX;i++){
		if(stream_info->master_chnopt_bitmap & BIT(i)){
			ret =viu_streamon_fill_buf(&viu_mgr->buf_mgr,i,VIU_LLD_OPT_MASTER);
			if(ret<0){
				return -1;
			}
		}
		if(stream_info->slave_chnopt_bitmap & BIT(i)){
			ret =viu_streamon_fill_buf(&viu_mgr->buf_mgr,i,VIU_LLD_OPT_SLAVE);
			if(ret<0){
				return -1;
			}
		}
	}
	master_cfg_info->ch_enable |= stream_info->master_chnopt_bitmap;
	slave_cfg_info->ch_enable |= stream_info->slave_chnopt_bitmap;
	viu_set_stream_chn(slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap,1);
	viu_set_stream_chn(master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap,1);
	return 0;
}

int viu_dev_stream_on(viu_lld_stream_info * stream_info)
{
	viu_cfg_info * master_cfg_info = get_cfg_info(VIU_LLD_OPT_MASTER);
	viu_cfg_info * slave_cfg_info = get_cfg_info(VIU_LLD_OPT_SLAVE);
	struct viu_dev_mgr *viu_mgr = get_viu_dev_mgr();
	int i=0;
	int ret=0;
	char stop_irq_mode = stream_info->dis_irq_mode_en;
	ktime_t t_start;

	d_inf(D_INF_INFO,"viu_dev_stream_on:dis_irqmode:%d,master:0x%x,slave:0x%x.portstream:%d-%d.runingchn:0x%x-0x%x\n",
		stop_irq_mode,stream_info->master_chnopt_bitmap,stream_info->slave_chnopt_bitmap,
		viu_mgr->portstreamon[0],viu_mgr->portstreamon[1],master_cfg_info->ch_enable,slave_cfg_info->ch_enable);
	if(stop_irq_mode == 1)
	{
		/*stream on in no bt656 data inject*/
		//viu_force_streamoff_chn(slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap);
		//viu_force_streamoff_chn(master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap);
		viu_set_chn_disirqmode(slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap,1);
		viu_set_chn_disirqmode(master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap,1);
		//start timer
		viu_start_disirq_work(viu_mgr,slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap);
		viu_start_disirq_work(viu_mgr,master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap);
		return 0;
	}
	if(viu_chn_already_streamon(master_cfg_info,stream_info->master_chnopt_bitmap)||
		viu_chn_already_streamon(slave_cfg_info,stream_info->slave_chnopt_bitmap))
		return -EBUSY;
	/*disable disirqmode*/
	viu_set_chn_disirqmode(slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap,0);
	viu_set_chn_disirqmode(master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap,0);
	viu_cancel_disirq_timer(viu_mgr,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap);
	viu_cancel_disirq_timer(viu_mgr,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap);
	if(!viu_testmode_is_en(master_cfg_info) && viu_mgr->viu_ctl_ad_flag == VIU_LLD_TRUE){
		if((viu_mgr->port_on_ctl[0] == 1 )&&viu_have_port0_chn(stream_info->master_chnopt_bitmap) && viu_mgr->ad_on[VIU_LLD_PORT0] == VIU_LLD_FALSE){
			viu_ad_stream_on(viu_mgr,VIU_LLD_PORT0);
			viu_mgr->ad_on[VIU_LLD_PORT0] = VIU_LLD_TRUE;
		}
		if((viu_mgr->port_on_ctl[1] == 1 )&&viu_have_port1_chn(stream_info->master_chnopt_bitmap) && viu_mgr->ad_on[VIU_LLD_PORT1] == VIU_LLD_FALSE){
			viu_ad_stream_on(viu_mgr,VIU_LLD_PORT1);
			viu_mgr->ad_on[VIU_LLD_PORT1] = VIU_LLD_TRUE;
		}
	}
	t_start = ktime_get();
	if(viu_mgr->portstreamon[0] == VIU_LLD_FALSE && viu_mgr->portstreamon[1] == VIU_LLD_FALSE ){
		d_inf(D_INF_INFO,"viu_dev_stream_on:init irq.\n");
		//open irq
		enable_viu_irq_handler(1);
		viu_qos_set();
		viu_wbuf_arrange(viu_mgr,master_cfg_info->cmp_en,T_VIU_OUT_YUV420,VIU_LLD_OPT_MASTER);
		viu_wbuf_arrange(viu_mgr,slave_cfg_info->cmp_en,T_VIU_OUT_YUV420,VIU_LLD_OPT_SLAVE);
		viu_disable_all_reg(VIU_LLD_OPT_MASTER);
		viu_disable_all_reg(VIU_LLD_OPT_SLAVE);
		viu_set_glb_cfg_to_reg(master_cfg_info,VIU_LLD_OPT_MASTER);
		viu_set_glb_cfg_to_reg(slave_cfg_info,VIU_LLD_OPT_SLAVE);
		viu_dig_work_enable(viu_mgr);
	}
	//stream on channel
	//already stream on port,just stream on channel

	viu_init_chn_stream(master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap,1);
	viu_init_chn_stream(slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap,1);
	viu_set_chn_cfg_to_reg(master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap);
	viu_set_chn_cfg_to_reg(slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap);
	for(i=0;i<VIU_CHN_MAX;i++){
		if(stream_info->master_chnopt_bitmap & BIT(i)){
			ret =viu_streamon_fill_buf(&viu_mgr->buf_mgr,i,VIU_LLD_OPT_MASTER);
			if(ret<0){
				return -1;
			}
		}
		if(stream_info->slave_chnopt_bitmap & BIT(i)){
			ret =viu_streamon_fill_buf(&viu_mgr->buf_mgr,i,VIU_LLD_OPT_SLAVE);
			if(ret<0){
				return -1;
			}
		}
	}
	master_cfg_info->ch_enable |= stream_info->master_chnopt_bitmap;
	slave_cfg_info->ch_enable |= stream_info->slave_chnopt_bitmap;
	viu_set_stream_chn(slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap,1);
	viu_set_stream_chn(master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap,1);
	//stream on port
	if(viu_have_port0_chn(stream_info->master_chnopt_bitmap) && viu_mgr->portstreamon[0] == VIU_LLD_FALSE)
	{
		d_inf(D_INF_INFO,"viu_dev_stream_on:cfg port0\n");
		viu_set_port_cfg_to_reg(slave_cfg_info,VIU_LLD_OPT_SLAVE,VIU_LLD_PORT0);
		viu_set_port_cfg_to_reg(master_cfg_info,VIU_LLD_OPT_MASTER,VIU_LLD_PORT0);
		viu_set_stream_port(slave_cfg_info,VIU_LLD_OPT_SLAVE,VIU_LLD_PORT0,1);
		viu_set_stream_port(master_cfg_info,VIU_LLD_OPT_MASTER,VIU_LLD_PORT0,1);
		viu_mgr->portstreamon[0] = VIU_LLD_TRUE;

	}
	if(viu_have_port1_chn(stream_info->master_chnopt_bitmap) && viu_mgr->portstreamon[1] == VIU_LLD_FALSE)
	{
		d_inf(D_INF_INFO,"viu_dev_stream_on:cfg port1\n");
		viu_set_port_cfg_to_reg(slave_cfg_info,VIU_LLD_OPT_SLAVE,VIU_LLD_PORT1);
		viu_set_port_cfg_to_reg(master_cfg_info,VIU_LLD_OPT_MASTER,VIU_LLD_PORT1);
		viu_set_stream_port(slave_cfg_info,VIU_LLD_OPT_SLAVE,VIU_LLD_PORT1,1);
		viu_set_stream_port(master_cfg_info,VIU_LLD_OPT_MASTER,VIU_LLD_PORT1,1);
		viu_mgr->portstreamon[1] = VIU_LLD_TRUE;

	}
	d_inf(D_INF_INFO,"viu_dev_stream_on cost:%lldus\n",ktime_us_delta(ktime_get(), t_start));
	return 0;
}

int viu_dev_stream_off(viu_lld_stream_info * stream_info)
{
	//todo:safe stream off.need make sure all channel buf not used by hw.
	viu_cfg_info * master_cfg_info = get_cfg_info(VIU_LLD_OPT_MASTER);
	viu_cfg_info * slave_cfg_info = get_cfg_info(VIU_LLD_OPT_SLAVE);
	struct viu_dev_mgr *viu_mgr = get_viu_dev_mgr();
	char stop_irq_mode = stream_info->dis_irq_mode_en;
	int waitcnt=10;
	ktime_t t_start;
	t_start = ktime_get();
	d_inf(D_INF_INFO,"viu_dev_stream_off:dis_irqmode:%d,master:0x%x,slave:0x%x.portstream:%d-%d,runingchn:0x%x-0x%x\n",
			stop_irq_mode,stream_info->master_chnopt_bitmap,stream_info->slave_chnopt_bitmap,
			viu_mgr->portstreamon[0],viu_mgr->portstreamon[1],master_cfg_info->ch_enable,slave_cfg_info->ch_enable);

	if(stop_irq_mode == 1)
	{
		/*stream off in no bt656 data inject*/
		viu_set_chn_disirqmode(slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap,0);
		viu_set_chn_disirqmode(master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap,0);
		viu_cancel_disirq_timer(viu_mgr,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap);
		viu_cancel_disirq_timer(viu_mgr,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap);
		return 0;
	}

	master_cfg_info->ch_enable &= ~stream_info->master_chnopt_bitmap;
	slave_cfg_info->ch_enable &= ~stream_info->slave_chnopt_bitmap;

	if(viu_chn_already_streamoff(master_cfg_info,stream_info->master_chnopt_bitmap)){
		//viu_lld_dump_mgr();
	}else{
		viu_set_stream_chn(slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap,0);
		viu_set_stream_chn(master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap,0);
		viu_wait_stream_stop(slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap,waitcnt);
		viu_wait_stream_stop(master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap,waitcnt);
	}
	if(stop_irq_mode == VIU_CMD_STREAMOFF_MODE)
		return 0;

	//the channels' settings, and with them dis_irq, are cleared below
	viu_set_chn_disirqmode(slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap,0);
	viu_set_chn_disirqmode(master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap,0);
	viu_cancel_disirq_timer(viu_mgr,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap);
	viu_cancel_disirq_timer(viu_mgr,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap);

	viu_hold_tasklets(viu_mgr);
	//flush buf to HLD
	viu_flush_bufq(&viu_mgr->buf_mgr,slave_cfg_info,VIU_LLD_OPT_SLAVE,stream_info->slave_chnopt_bitmap);
	viu_flush_bufq(&viu_mgr->buf_mgr,master_cfg_info,VIU_LLD_OPT_MASTER,stream_info->master_chnopt_bitmap);

	//reset channel and bq
	viu_reset_chninfo_bq_2default(&viu_mgr->buf_mgr,slave_cfg_info,VIU_LLD_OPT_SLAVE,
				stream_info->slave_chnopt_bitmap);
	viu_reset_chninfo_bq_2default(&viu_mgr->buf_mgr,master_cfg_info,VIU_LLD_OPT_MASTER,
				stream_info->master_chnopt_bitmap);

	if(viu_mgr->portstreamon[0] == VIU_LLD_TRUE && viu_port0_allchn_closed(master_cfg_info->ch_enable)){
		d_inf(D_INF_INFO,"auto close port0\n");
		viu_set_stream_port(slave_cfg_info,VIU_LLD_OPT_SLAVE,VIU_LLD_PORT0,0);
		viu_set_stream_port(master_cfg_info,VIU_LLD_OPT_MASTER,VIU_LLD_PORT0,0);
		viu_mgr->portstreamon[0] = VIU_LLD_FALSE;
		//return all buf that enqueue but not stream on by hld
		viu_flush_bufq(&viu_mgr->buf_mgr,slave_cfg_info,VIU_LLD_OPT_SLAVE,0x0f);
		viu_flush_bufq(&viu_mgr->buf_mgr,master_cfg_info,VIU_LLD_OPT_MASTER,0x0f);
		//master_cfg_info->port_info[0] = viu_master_def_port;
		//slave_cfg_info->port_info[0] = viu_master_def_port;
		//memset(&viu_mgr->sensor_info[0],0,sizeof(viu_lld_sensor_info)*PORT_MAX_MUX_NUM);
	}
	if(viu_mgr->portstreamon[1] == VIU_LLD_TRUE && viu_port1_allchn_closed(master_cfg_info->ch_enable)){
		d_inf(D_INF_INFO,"auto close port1\n");
		viu_set_stream_port(slave_cfg_info,VIU_LLD_OPT_SLAVE,VIU_LLD_PORT1,0);
		viu_set_stream_port(master_cfg_info,VIU_LLD_OPT_MASTER,VIU_LLD_PORT1,0);
		viu_mgr->portstreamon[1] = VIU_LLD_FALSE;
		//return all buf that enqueue but not stream on by hld
		viu_flush_bufq(&viu_mgr->buf_mgr,slave_cfg_info,VIU_LLD_OPT_SLAVE,0xf0);
		viu_flush_bufq(&viu_mgr->buf_mgr,master_cfg_info,VIU_LLD_OPT_MASTER,0xf0);
		//master_cfg_info->port_info[1] = viu_master_def_port;
		//slave_cfg_info->port_info[1] = viu_master_def_port;
		//memset(&viu_mgr->sensor_info[4],0,sizeof(viu_lld_sensor_info)*PORT_MAX_MUX_NUM);
	}
	viu_release_tasklets(viu_mgr);
	if(viu_mgr->portstreamon[0] == VIU_LLD_FALSE && viu_mgr->portstreamon[1] == VIU_LLD_FALSE ){
		d_inf(D_INF_INFO,"auto reset all\n");
		enable_viu_irq_handler(0);
		viu_dig_work_disable(viu_mgr);
		viu_soft_reset();
		mdelay(1);
		viu_soft_release_reset();
	}
	d_inf(D_INF_INFO,"viu_dev_stream_off cost:%lldus\n",ktime_us_delta(ktime_get(), t_start));
	return 0;
}

static int viu_shakebuf_chn(uint8_t opt,uint32_t chnopt_bitmap)
{
	int i=0;
	struct viu_dev_mgr *viu_mgr=get_viu_dev_mgr();
	for(i=0;i<VIU_CHN_MAX;i++){
		if(chnopt_bitmap & BIT(i)){
			viu_shake_busy_buffer_toidle(&viu_mgr->buf_mgr,i,opt);
		}
	}
	
	return 0;
}
static void viu_overflow_recovery_core(void)
{
	int i=0;
	int ret=0;
	struct viu_dev_mgr *viu_mgr=get_viu_dev_mgr();
	viu_cfg_info * master_cfg_info = get_cfg_info(VIU_LLD_OPT_MASTER);
	viu_cfg_info * slave_cfg_info = get_cfg_info(VIU_LLD_OPT_SLAVE);
	pr_info("[viulld]:viu overflow!!!!!!!!!!!!!!!!!!!!!!!!");
	d_inf(D_INF_INFO,"viu_overflow_recovery_work");
	mutex_lock(&viu_mgr->viu_mgr_lock);
	viu_mgr->overflow_work_status = VIU_WORK_STATUS_WORK_END;
	//the last channel can have stopped since the interrupt
	if(!master_cfg_info->ch_enable && !slave_cfg_info->ch_enable)
		goto out;
	viu_set_stream_chn(slave_cfg_info,VIU_LLD_OPT_SLAVE,slave_cfg_info->ch_enable,0);
	viu_set_stream_chn(master_cfg_info,VIU_LLD_OPT_MASTER,master_cfg_info->ch_enable,0);
	msleep(150);
	viu_force_streamoff_chn(slave_cfg_info,VIU_LLD_OPT_SLAVE,slave_cfg_info->ch_enable);
	viu_force_streamoff_chn(master_cfg_info,VIU_LLD_OPT_MASTER,master_cfg_info->ch_enable);

	viu_set_stream_port(slave_cfg_info,VIU_LLD_OPT_SLAVE,VIU_LLD_PORT0,0);
	viu_set_stream_port(master_cfg_info,VIU_LLD_OPT_MASTER,VIU_LLD_PORT0,0);
	viu_mgr->portstreamon[0] = VIU_LLD_FALSE;

	viu_set_stream_port(slave_cfg_info,VIU_LLD_OPT_SLAVE,VIU_LLD_PORT1,0);
	viu_set_stream_port(master_cfg_info,VIU_LLD_OPT_MASTER,VIU_LLD_PORT1,0);
	viu_mgr->portstreamon[1] = VIU_LLD_FALSE;

	viu_soft_reset();
	mdelay(1);
	viu_soft_release_reset();
	
	viu_shakebuf_chn(VIU_LLD_OPT_SLAVE,slave_cfg_info->ch_enable);
	viu_shakebuf_chn(VIU_LLD_OPT_MASTER,master_cfg_info->ch_enable);
	//open irq
	enable_viu_irq_handler(1);
	viu_qos_set();
	viu_wbuf_arrange(viu_mgr,master_cfg_info->cmp_en,T_VIU_OUT_YUV420,VIU_LLD_OPT_MASTER);
	viu_wbuf_arrange(viu_mgr,slave_cfg_info->cmp_en,T_VIU_OUT_YUV420,VIU_LLD_OPT_SLAVE);
	viu_disable_all_reg(VIU_LLD_OPT_MASTER);
	viu_disable_all_reg(VIU_LLD_OPT_SLAVE);
	viu_set_glb_cfg_to_reg(master_cfg_info,VIU_LLD_OPT_MASTER);
	viu_set_glb_cfg_to_reg(slave_cfg_info,VIU_LLD_OPT_SLAVE);

	viu_init_chn_stream(master_cfg_info,VIU_LLD_OPT_MASTER,master_cfg_info->ch_enable,1);
	viu_init_chn_stream(slave_cfg_info,VIU_LLD_OPT_SLAVE,slave_cfg_info->ch_enable,1);
	viu_set_chn_cfg_to_reg(master_cfg_info,VIU_LLD_OPT_MASTER,master_cfg_info->ch_enable);
	viu_set_chn_cfg_to_reg(slave_cfg_info,VIU_LLD_OPT_SLAVE,slave_cfg_info->ch_enable);
	for(i=0;i<VIU_CHN_MAX;i++){
		if(master_cfg_info->ch_enable & BIT(i)){
			ret =viu_streamon_fill_buf(&viu_mgr->buf_mgr,i,VIU_LLD_OPT_MASTER);
			if(ret<0){
				goto out;
			}
		}
		if(slave_cfg_info->ch_enable & BIT(i)){
			ret =viu_streamon_fill_buf(&viu_mgr->buf_mgr,i,VIU_LLD_OPT_SLAVE);
			if(ret<0){
				goto out;
			}
		}
	}
	viu_set_stream_chn(slave_cfg_info,VIU_LLD_OPT_SLAVE,slave_cfg_info->ch_enable,1);
	viu_set_stream_chn(master_cfg_info,VIU_LLD_OPT_MASTER,master_cfg_info->ch_enable,1);
	//stream on port
	if(viu_have_port0_chn(master_cfg_info->ch_enable) && viu_mgr->portstreamon[0] == VIU_LLD_FALSE)
	{
		d_inf(D_INF_INFO,"viu_dev_stream_on:cfg port0\n");
		viu_set_port_cfg_to_reg(slave_cfg_info,VIU_LLD_OPT_SLAVE,VIU_LLD_PORT0);
		viu_set_port_cfg_to_reg(master_cfg_info,VIU_LLD_OPT_MASTER,VIU_LLD_PORT0);
		viu_set_stream_port(slave_cfg_info,VIU_LLD_OPT_SLAVE,VIU_LLD_PORT0,1);
		viu_set_stream_port(master_cfg_info,VIU_LLD_OPT_MASTER,VIU_LLD_PORT0,1);
		viu_mgr->portstreamon[0] = VIU_LLD_TRUE;

	}
	if(viu_have_port1_chn(master_cfg_info->ch_enable) && viu_mgr->portstreamon[1] == VIU_LLD_FALSE)
	{
		d_inf(D_INF_INFO,"viu_dev_stream_on:cfg port1\n");
		viu_set_port_cfg_to_reg(slave_cfg_info,VIU_LLD_OPT_SLAVE,VIU_LLD_PORT1);
		viu_set_port_cfg_to_reg(master_cfg_info,VIU_LLD_OPT_MASTER,VIU_LLD_PORT1);
		viu_set_stream_port(slave_cfg_info,VIU_LLD_OPT_SLAVE,VIU_LLD_PORT1,1);
		viu_set_stream_port(master_cfg_info,VIU_LLD_OPT_MASTER,VIU_LLD_PORT1,1);
		viu_mgr->portstreamon[1] = VIU_LLD_TRUE;

	}
out:
	mutex_unlock(&viu_mgr->viu_mgr_lock);
	return;
}
void viu_overflow_recovery_work(struct work_struct *work){
	viu_overflow_recovery_core();
}

int viu_dev_close_port(int port_id)
{
	viu_cfg_info * master_cfg_info = get_cfg_info(VIU_LLD_OPT_MASTER);
	viu_cfg_info * slave_cfg_info = get_cfg_info(VIU_LLD_OPT_SLAVE);
	struct viu_dev_mgr *viu_mgr = get_viu_dev_mgr();
	if(viu_mgr->portstreamon[port_id] == VIU_LLD_TRUE){
		d_inf(D_INF_INFO,"close port%d\n",port_id);
		viu_set_stream_port(slave_cfg_info,VIU_LLD_OPT_SLAVE,port_id,0);
		viu_set_stream_port(master_cfg_info,VIU_LLD_OPT_MASTER,port_id,0);
		viu_mgr->portstreamon[port_id] = VIU_LLD_FALSE;
		viu_hold_tasklets(viu_mgr);
		//return all buf that enqueue but not stream on by hld
		viu_flush_bufq(&viu_mgr->buf_mgr,slave_cfg_info,VIU_LLD_OPT_SLAVE,
					(port_id==0)?0x0f:0xf0);
		viu_flush_bufq(&viu_mgr->buf_mgr,master_cfg_info,VIU_LLD_OPT_MASTER,
					(port_id==0)?0x0f:0xf0);
		//reset channel and bq
		viu_reset_chninfo_bq_2default(&viu_mgr->buf_mgr,slave_cfg_info,VIU_LLD_OPT_SLAVE,
					(port_id==0)?0x0f:0xf0);
		viu_reset_chninfo_bq_2default(&viu_mgr->buf_mgr,master_cfg_info,VIU_LLD_OPT_MASTER,
					(port_id==0)?0x0f:0xf0);
		viu_release_tasklets(viu_mgr);
	}
	master_cfg_info->port_info[port_id] = viu_master_def_port;
	slave_cfg_info->port_info[port_id] = viu_master_def_port;
	memset(&viu_mgr->sensor_info[port_id*4],0,sizeof(viu_lld_sensor_info)*PORT_MAX_MUX_NUM);
	if(viu_mgr->portstreamon[0] == VIU_LLD_FALSE && viu_mgr->portstreamon[1] == VIU_LLD_FALSE &&
		viu_mgr->port_on_ctl[0] == 0 && viu_mgr->port_on_ctl[1] == 0){
		d_inf(D_INF_INFO,"all close,reset all\n");
		enable_viu_irq_handler(0);
		viu_reset_viu_mgr_2default();
		viu_dig_work_disable(viu_mgr);
		viu_soft_reset();
		mdelay(1);
		viu_soft_release_reset();
	}
	return 0;
}
void viu_lld_soft_reset(void)
{
	d_inf(D_INF_INFO,"viu_lld_soft_reset\n");
	viu_soft_reset();
	mdelay(1);
	viu_soft_release_reset();
}
#define dump(s, fmt, arg...) do {			\
	if (s)						\
		seq_printf(s, fmt, ##arg);		\
	else						\
		pr_err(fmt, ##arg);			\
} while (0)

void viu_lld_dump_mgr(struct seq_file *s)
{
	int ch=0;
	int port=0;
	uint8_t opt = VIU_LLD_OPT_MASTER;
	viu_cfg_info *viu_item=NULL;
	viu_port_info *port_info=NULL;
	viu_ch_info *ch_info=NULL;
	int ds_en = 0;
	int ch_downsubsample = 0;
	int hsd_en = 0;
	int scl_num = 0;
	int vds_en = 0;
	int ec_enable;
	int ec_mode;
	struct viu_dev_mgr *viu_mgr = get_viu_dev_mgr();
	dump(s,"viu_mgr->overflow_cnt:%d.lostsynccnt:%d,CAPOVERcnt:%d,lostintcnt:%d\n",
		viu_mgr->overflow_cnt,lostsynccnt,capovercnt,lostintcnt);
	dump(s,"viu_lld_dump_mgr,portstream:%d-%d,ad_on[0]:%d-ad_on[1]%d,viu_ctl_ad_flag:%d============\n",
				viu_mgr->portstreamon[0],viu_mgr->portstreamon[1],viu_mgr->ad_on[0],viu_mgr->ad_on[1],viu_mgr->viu_ctl_ad_flag);
	for(opt=VIU_LLD_OPT_MASTER;opt<=VIU_LLD_OPT_SLAVE;opt++){
		viu_item = &viu_mgr->viu_item[opt];
		ec_enable = viu_item->cmp_en;
		ec_mode = viu_item->viu_enc.bytemode;
		dump(s,"viu%d,ch_enable:0x%x,cmp_en:%d============\n",opt,viu_item->ch_enable,viu_item->cmp_en);
		for(port=0;port<MAX_PORT_NUM;port++)
		{
			port_info = &viu_item->port_info[port];
			dump(s,"viu%d port%d,capen:%d,edgemode:%d,reverseData:%d,interleavemode:%d,muxmode:%d\n",opt,port,port_info->port_cap.capen,port_info->port_cap.edgemode,
				port_info->port_cap.reverseData,port_info->port_cfg.interleavemode,port_info->port_cfg.muxmode);
		}
		for(ch=0;ch<VIU_CHN_MAX;ch++)
		{
			ch_info = &viu_item->ch_info[ch];
			ds_en = (ch_info->ch_output_cfg.downsamplebypass == 1)? 0:1;
			ch_downsubsample = 1<<(ch_info->ch_downsubsample +1);
			hsd_en = ch_info->ch_output_cfg.hsden;
			scl_num = ch_info->ch_scl_num;
			vds_en = ch_info->ch_output_cfg.vdsen;

			dump(s,"%s,ch%d_cropwxh:%dx%d;outwxh:%dx%d,hds:%d-%d,hsd:%d-%d,vds:%d,stride:%d,ec:%d-%d,drop_en:%d,mirr:%d,flip:%d,disirq:%d,field_sensor_flag:%d\n",opt==VIU_LLD_OPT_MASTER?"Master":"Lite",ch,ch_info->ch_crop_w,ch_info->ch_crop_h,
						ch_info->ch_out_w,ch_info->ch_out_h,ds_en,ch_downsubsample,hsd_en,scl_num,vds_en,ch_info->y_stride,ec_enable,ec_mode,ch_info->ch_frame_ctrl.dropframe_en,ch_info->mirr_en,ch_info->flip_en,ch_info->dis_irq,ch_info->field_sensor_flag);
			if(ch_info->ch_frame_ctrl.dropframe_en){
				dump(s,"viu%d,ch%d,dropframe_en.srcfrate:%d,dstfrate:%d.mask:0x%x,len:%d\n",opt,ch,
					ch_info->ch_frame_ctrl.src_frame_rate,ch_info->ch_frame_ctrl.dst_frame_rate,ch_info->ch_rcv_mask0,ch_info->ch_frame_ctrl.masklen);
			}
		}
	}
	return;
}

void viu_lld_dump_reg(void)
{
	int i=0;
	int j=0;
	int ch=0;
	uint32_t offset=0;
	uint8_t opt = VIU_LLD_OPT_MASTER;
	for(i=0;i<=VIU_LLD_OPT_SLAVE;i++){
		d_inf(D_INF_INFO,"============viu%d reg===========\n",opt);
		d_inf(D_INF_INFO,"============viu%d glb reg============\n",opt);
		for(j=0;j<=VIU_RBUF_QOS_TH/4;j++)
		{
			offset = j*4;
			d_inf(D_INF_INFO,"[0x%08x]=0x%08x\n",offset,viu_read(offset,opt));
		}
		for(j=VIU_EC0_1D_GLD_INFO/4;j<=VIU_EC0_CLEAR/4;j++)
		{
			offset = j*4;
			d_inf(D_INF_INFO,"[0x%08x]=0x%08x\n",offset,viu_read(offset,opt));
		}
		for(ch=0;ch<VIU_CHN_MAX;ch++)
		{
			d_inf(D_INF_INFO,"============viu%d ch%d reg============\n",opt,ch);
			for(j=VIU_MODE_CFG_CH(ch)/4;j<VIU_DEBUG_SIZE_CH(ch)/4;j++)
			{
				offset = j*4;
				d_inf(D_INF_INFO,"[0x%08x]=0x%08x\n",offset,viu_read(offset,opt));
			}
		}
		opt++;
	}
	return;
}

uint32_t viu_read_ch_ysum(uint8_t ch_id,uint8_t opt)
{
	return viu_read(VIU_Y_SUM_CH(ch_id),opt);
}

