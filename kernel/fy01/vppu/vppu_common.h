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

#ifndef __VPPU_COMMON_H__
#define __VPPU_COMMON_H__

#include "mc_vppu.h"
#include "vppu_interface.h"

#define VPPU_SUCCESS		0
#define ALIGN_TO(x, iAlign) ( (((unsigned int)(x)) + (iAlign) - 1) & (~((iAlign) - 1)) )

extern int vppu_dbgfs_para;//log level

#define DBG_INF_ERR			(1)
#define DBG_INF_INFO		(2)
#define DBG_INF_DETAIL		(3)
#define DBG_INF_DEBUG0		(4)
#define DBG_INF_DEBUG1		(5)
#define DBG_INF_DEBUG2		(6)
#define DBG_INF_LEVEL_MASK	(0x0000000f)

/*dmesg.proc kmsg*/
#define d_printk(level, fmt, arg...) \
	do { \
			if ((level & DBG_INF_LEVEL_MASK) == DBG_INF_ERR) { \
				printk(KERN_ERR "[vppullderr] : " fmt, ##arg); \
			} else { \
				if ((level & DBG_INF_LEVEL_MASK) <= DBG_INF_DETAIL) { \
					printk(KERN_INFO "[vppulld] : " fmt, ##arg); \
				} \
			} \
	} while (0)

#define MODULE_NUM				3

#define VPPU_IMG0_MAX_WIDTH			4096
#define VPPU_IMG1_MAX_WIDTH			2048
#define VPPU_OSD_MAX_WIDTH			4096
#define VPPU_WOUT_MAX_WIDTH			4096

#define VPPU_YUVSC0_MAX_WIDTH		4096
#define VPPU_YUVSC1_MAX_WIDTH		2048
#define VPPU_OSD1_RGBSC_MAX_WIDTH	4096
#define VPPU_CH1_RGBSC_MAX_WIDTH	2048

typedef enum {
	JOB_STATUS_IDLE = 0,
	JOB_STATUS_PREPARING,
	JOB_STATUS_READY,
	JOB_STATUS_RUNNING,
	JOB_STATUS_DONE,
	JOB_STATUS_MAX,
} job_status_e;

typedef enum {
	PROC_STATUS_IDLE = 0,
	PROC_STATUS_PREPARING,
	PROC_STATUS_READY,
	PROC_STATUS_RUNNING,
	PROC_STATUS_DONE,
	PROC_STATUS_MAX,
} proc_status_e;

typedef enum {
	MODULE_NONE = 0,
	MODULE_VPPU_CH0,
	MODULE_VPPU_CH1,
	MODULE_VDMA,
	MODULE_MAX,
} module_type_e;

/*typedef enum {
	VPPU_RST_NONE = 0,
	VPPU_RST_CH0,
	VPPU_RST_CH1,
	VPPU_RST_BOTH,
	VPPU_RST_MAX,
} vppu_reset_e;*/

typedef struct {
	int8_t job_index;
	int8_t proc_index;
} index_info_t;

typedef struct {
	int8_t job_index;
	int8_t proc_index;
	uint32_t baseaddr_vir;
	uint32_t baseaddr_phy;
} module_info_t;

typedef struct {
	uint32_t cmd;
	struct list_head hook;
	void *param;
} vppu_cmdparam_t;

typedef struct {
	uint8_t valid;
	uint8_t start_flag;
	uint8_t set_failflag;
	uint8_t project;
	uint32_t job_id;
	vppu_startproc_t startproc;
} vppu_jobinfo_t;

typedef struct {
	uint8_t setpara_flag;
	uint8_t proc_status;
	uint8_t modtype;
	uint8_t cmd_num;
	uint8_t cmd_id;
	uint8_t is_uv;
	uint32_t cmdpaptr[CMD_NUM];
	uint32_t cmdptr[CMD_NUM];
} vppu_procset_t;

typedef struct {
	uint8_t start_flag;
	uint8_t job_status;
	uint8_t project;
	uint8_t job_priority;
	uint8_t last_mod;
	uint8_t proc_num;
	uint32_t job_id;
	uint64_t timestamp;
	vppu_procset_t procset[PROC_NUM];
} vppu_jobset_t;

typedef struct {
	uint8_t tasklet_inited;
	struct tasklet_struct tasklet[MODULE_NUM];
} vppu_tasklet_info_t;

/*baseaddr pingpang buffer*/
typedef struct {
	uint32_t ch0addr0_vir;
	uint32_t ch0addr0_phy;
	uint32_t ch0addr1_vir;
	uint32_t ch0addr1_phy;
	uint32_t ch1addr0_vir;
	uint32_t ch1addr0_phy;
	uint32_t ch1addr1_vir;
	uint32_t ch1addr1_phy;
	uint32_t vdmaaddr0;
	uint32_t vdmaaddr1;
} vppu_baseaddr_t;

typedef struct {
	uint8_t init_cnt;

	struct regmap *vpu_apb_reg;
	uint32_t vppu_cfg_base;
	uint32_t vdma_apb_cfg_base;
	uint32_t vdma_axi_cfg_base;
	struct clk *vpu_vppu_clk;
	struct clk *vpu_mux_vppu;
	struct clk *vpu_apb_vdma;
	struct clk *vpu_axi_vdma;
	struct device *dev;
	struct vppu_mem mem[JOB_NUM];
	uint32_t phyaddr;
	uint32_t viraddr;
	vppu_baseaddr_t baseaddr;
	struct mutex vppu_mutex;
	struct task_struct *vppu_thread;
	unsigned int is_thread_stop;
	struct completion proc_run;
	struct completion job_done[JOB_NUM];
	struct completion cancel_done[JOB_NUM];
	struct completion all_done[PROJECT_NUM];
	struct completion reset_done[PROJECT_NUM];
	struct list_head cmd_list;
	struct list_head *cmd_pos;
	spinlock_t cmdlist_lock;
	spinlock_t vppu_ch0_lock;
	spinlock_t vppu_ch1_lock;
	spinlock_t vdma_lock;
	vppu_tasklet_info_t vppu_tasklet;

	atomic_t timeout_cnt;
	atomic_t restart_flag;
	uint32_t jobid_for_done[JOB_NUM];
	uint32_t cancel_jobid[JOB_NUM];
	uint32_t timeout_jobid[JOB_NUM];
	uint8_t waitall_project[PROJECT_NUM];
	uint8_t reset_project[PROJECT_NUM];
	void *cmdparam_ptr[JOB_NUM];
	vppu_jobinfo_t job_info[JOB_NUM];

	uint8_t start_run;
	uint8_t vppu_ch0_work_status;
	uint8_t vppu_ch1_work_status;
	uint8_t vdma_work_status;
	uint8_t vppu_ch0_ready_start;
	uint8_t vppu_ch1_ready_start;
	uint8_t vdma_ready_start;
	uint32_t vppu_ch0_baseaddr;
	uint32_t vppu_ch1_baseaddr;
	uint32_t vdma_baseaddr;
	index_info_t vppu_ch0_run_index;
	index_info_t vppu_ch1_run_index;
	index_info_t vdma_run_index;
	module_info_t vppu_ch0_info_cur;
	module_info_t vppu_ch1_info_cur;
	module_info_t vdma_info_cur;
	vppu_jobset_t jobset[JOB_NUM];
	uint32_t jobid_for_startproc[JOB_NUM];

	uint8_t waitdone_cnt;
	uint8_t g2dsc_cnt;
	uint32_t jobid_for_waitdone[JOB_NUM];
	uint32_t job_id_for_g2dsc[JOB_NUM];
	uint32_t bufsize_for_g2dsc[JOB_NUM];
} vppu_context_t;

uint32_t readreg(uint32_t addr);
void writereg(uint32_t addr, uint32_t val);

uint32_t vppu_int_status(uint8_t chn_id);
void vppu_int_clr(uint8_t chn_id);
int vppu_clk_down(void);
int vppu_clk_on(void);
int vppu_ch0_reset(void);
int vppu_ch1_reset(void);
int vppu_reset(void);
int vppu_check_ch0_cfg_data(vppu_cmd_t *cmd);
int vppu_check_ch1_cfg_data(g2d_cmd_t *cmd);
int vppu_set_ch0_param(void *param, uint32_t cmdptr, uint32_t param_type);
int vppu_set_ch1_param(void *param, uint32_t cmdptr, uint32_t param_type);
int vppu_proc(uint8_t chn_id, uint8_t cmd_num, uint32_t cmdbase);

uint32_t vdma_int_status(void);
void vdma_int_clr(void);
int vdma_clk_down(void);
int vdma_clk_on(void);
int vdma_module_reset(void);
int vdma_check_cfg_data(vdma_cmdset_t *param);
int vdma_set_param(void *param, uint32_t cmdptr, uint8_t is_uv);
int vdma_proc(uint32_t cmdptr);

void *vppu_create_handle(void);
void vppu_destroy_handle(void);
irqreturn_t vppu_ch0_irq_handler(int irq, void *priv);
irqreturn_t vppu_ch1_irq_handler(int irq, void *priv);
irqreturn_t vdma_irq_handler(int irq, void *priv);

void vppu_set_context(vppu_context_t *vppu_context);
vppu_context_t *vppu_get_context(void);

#endif /* __VPPU_COMMON_H__ */

