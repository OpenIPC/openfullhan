#include <linux/types.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/interrupt.h>
#include <linux/proc_fs.h>
#include "viu_util.h"

#ifndef VIU_LLD_VER
    #define VIU_LLD_VER "cannot find git info"
#endif

#define SENSOR_W 1280
#define SENSOR_H 720

#define VIU_PKG_ITEM_MAX (32)
#define NVP1MUX 1
#define NVP2MUX 2
#define NVP4MUX 3
#define NVP1MUX_SD 4
#define NVP2MUX_SD 5
#define NVP4MUX_SD 6
#define NVP1MUX_FHD 7
#define NVP2MUX_FHD 8
#define NVP4MUX_FHD 9

#define VIU_USE_HRTIMER 1
//FOR MULTI input
typedef struct
{
	uint8_t  chn_input_type[PORT_MAX_MUX_NUM];
	uint8_t  chn_half_mode[PORT_MAX_MUX_NUM];
	uint8_t  multi_en;
} viu_ad_multi_input_info;

//addr distribution
#define VIU_CHN_BUF_MAX (4)
#define VIU_CHN_ONEBUF_SIZE_MAX (0x400000)

#define VIU_PKG_NUM_MAX (0x4)
#define VIU_PKG_SIZE (0x2000)
#define VIU_PKG_CH_SIZE (0x10000)
#define VIU_PKGADDR_START_CH0	(0x81000000)
#define VIU_PKGADDR_START_CH1	(0x81010000)
#define VIU_PKGADDR_START_CH2	(0x81020000)
#define VIU_PKGADDR_START_CH3	(0x81030000)
#define VIU_PKGADDR_START_CH4	(0x81040000)
#define VIU_PKGADDR_START_CH5	(0x81050000)
#define VIU_PKGADDR_START_CH6	(0x81060000)
#define VIU_PKGADDR_START_CH7	(0x81070000)

#define VIU_LITE_PKGADDR_START_CH0	(0x81080000)
#define VIU_LITE_PKGADDR_START_CH1	(0x81090000)
#define VIU_LITE_PKGADDR_START_CH2	(0x810A0000)
#define VIU_LITE_PKGADDR_START_CH3	(0x810B0000)
#define VIU_LITE_PKGADDR_START_CH4	(0x810C0000)
#define VIU_LITE_PKGADDR_START_CH5	(0x810D0000)
#define VIU_LITE_PKGADDR_START_CH6	(0x810E0000)
#define VIU_LITE_PKGADDR_START_CH7	(0x810F0000)

#define VIU_OUT_YADDR_CH0	(0x82000000)
#define VIU_OUT_YADDR_CH1	(0x83000000)
#define VIU_OUT_YADDR_CH2	(0x84000000)
#define VIU_OUT_YADDR_CH3	(0x85000000)
#define VIU_OUT_YADDR_CH4	(0x86000000)
#define VIU_OUT_YADDR_CH5	(0x87000000)
#define VIU_OUT_YADDR_CH6	(0x88000000)
#define VIU_OUT_YADDR_CH7	(0x89000000)

#define VIU_LITE_OUT_YADDR_CH0	(0x8A000000)
#define VIU_LITE_OUT_YADDR_CH1	(0x8B000000)
#define VIU_LITE_OUT_YADDR_CH2	(0x8C000000)
#define VIU_LITE_OUT_YADDR_CH3	(0x8D000000)
#define VIU_LITE_OUT_YADDR_CH4	(0x8E000000)
#define VIU_LITE_OUT_YADDR_CH5	(0x8F000000)
#define VIU_LITE_OUT_YADDR_CH6	(0x88000000)
#define VIU_LITE_OUT_YADDR_CH7	(0x89000000)

#define ALIGN_TO(x, iAlign) ( (((unsigned int)(x)) + (iAlign) - 1) & (~((iAlign) - 1)) )

typedef union
{
    struct
    {
        unsigned int addr           :24;
        unsigned int size           :7; //4byte为单位
        unsigned int continue_flag  :1;
    }bf;
    unsigned int dw;
} viu_pkg_head;

typedef struct
{
	viu_pkg_head    pkg_head;
	uint32_t        pkg_value;
} viu_pkg_item;

//8 byte 对齐
typedef struct
{
	viu_pkg_item    pkg_item[VIU_PKG_ITEM_MAX];
	uint32_t 		pkg_valid_item;
} viu_pkg_info;

typedef struct{
	uint8_t vds_opt;//1:need opt
	uint8_t vds_en;//1:enable,0:disable
	uint8_t hsd_opt;//1:need opt
	uint8_t hsd_en;//1:enable,0:disable
	uint16_t y_stride;
	uint16_t c_stride;
	uint16_t w;
	uint16_t h;
	uint32_t addr_y;
	uint32_t addr_c;
}viu_chn_shadow_info;

typedef enum {
	T_SC_2TAP_MODE = 0,
	T_SC_4TAP_MODE,
}viu_sc_type;

typedef struct
{
	uint8_t force_sync;// 1:force sync;0: close force sync
	uint8_t force_interlace;//1:interlace.0:frame
	uint8_t mode_det_en;// 1:interlacemode detect.0:disable detect
	uint8_t size_det_en;// 1:pic size detect.0:disable detect
	uint8_t mode_check;// 1:mode失同步检查
	uint8_t size_check;//1:size 失同步检查
	uint8_t av_verify;//1:sav eav check,0:disable check
	uint8_t av_det_en;//1:视频有效监测
	uint8_t immed_regup;//0:shadowmode;1:direct mode
} viu_ch_modecfg_info;

typedef struct
{
	uint8_t sync;//0:not sync;1:synced
	uint8_t inmode;//0:interlace;1:frame
	uint8_t vdet;//1:视频有效
	uint8_t fldcur;
	uint8_t spridx;
	uint8_t ptsidx;
	uint8_t bufidx;
	uint16_t linecnt;
} viu_ch_status_info;

typedef struct
{
	uint16_t picwidth;
	uint16_t outwidth;
	uint16_t oddheigh;
	uint16_t evenheigh;
} viu_ch_size_info;

typedef struct
{
	uint8_t in_width_depth;//0:8bit(bt656),1:16bit(bt1120)
	uint8_t in_mode;//0:yuv422 1plane,1:y only
	uint8_t sync_mode;//0:内同步，由sav/eav同步.1:外同步，外部有同步信号
	uint8_t hs_pol;//h sync 极性
	uint8_t vs_pol;//v sync 极性
	uint8_t fld_pol;//场标识极性
	uint8_t interleaveseq;//0:uyvy,1:yuyv
	uint8_t intlostsyncen;//失同步中断使能，只有force_sync=0有效
} viu_ch_inputcfg_info;

typedef struct
{
	uint8_t ch_out_en;//1:enable out.0:disable out
	uint8_t ch_out_mode;//1:frame,0:interlace
	uint8_t bot_first;//0:顶场在前;1:底场在前
	uint8_t line_crop_en;//h crop enable
	uint8_t col_crop_en;//v crop enable
	uint8_t hsden;//h downscalar enable
	uint8_t vdsen;//v downsample enable.1:v downsample enable
	uint8_t ycsampmode;//0:420(2p),1:422 2p,2:y only,3:off
	uint8_t activethdmode;//1:只对有效行计数
	uint8_t activelinemode;//1:只输出有效行不输出blanking
	uint8_t downsamplebypass;//1:bypass 2x4xds
	uint8_t blockbypass[MAX_BLOCK_NUM];//1:bypass block
} viu_ch_output_cfg_info;

typedef struct
{
	uint8_t masklen;//MASK0有效长度
	uint8_t dropframe_en;//1:丢帧使能，和enhrcven互斥
	uint8_t src_frame_rate;
	uint8_t dst_frame_rate;
	uint8_t enhrcven;//1:选择接收使能
	uint8_t en_vds_flag;//1:enable vds
	uint8_t en_hsd_flag;//1:enable hsd
	uint8_t outmodetable;//控制ch_out_mode
	uint8_t hdstable;//控制hsden
	uint8_t vdstable;//控制vdsen.1:ds;0:fullframe
	uint16_t samptable;//控制ycsampmode
} viu_ch_frame_ctrl_info;

typedef struct
{
	uint32_t int_enable0;
	uint32_t int_enable1;
	uint32_t int_enable2;
	uint32_t int_enable3;
}viu_int_info;

typedef struct
{
	uint8_t		testmode_en;
	uint16_t	picallwidth;
	uint16_t	picallheigh;
	uint16_t	picactwidth;
	uint16_t	picactheigh;
}viu_testmode_info;

typedef struct
{
	uint8_t cmpen;//1:cmp enable.
	uint8_t onlyy;//1:only cmp y
	uint8_t bytemode;//0:128bytes,1:160bytes,2:192 bytes
	uint8_t  rawbitpnt;//raw模式惩罚比例
	uint8_t smththr;//平滑区阈值
	uint8_t	stillthr;//静止区阈值
	uint8_t smthpixnumthr;//判断平滑区个数阈值
	uint8_t	stillpixnumthr;
	uint8_t	smthpixnumblkthr;
	uint8_t	graydiffthr;//灰度区阈值
	uint8_t	graypixnumthr;
	uint16_t glbstat;
	uint16_t bitsdiffthr0;//编码比特差阈值
	uint16_t bitsdiffthr1;
	uint16_t bitsdiffthr2;
}viu_enc_info;

typedef struct
{
	uint8_t	capen;//1:cap enable
	uint8_t	edgemode;//0:single edge,1:double edge
	uint8_t	dllclksel;
	uint8_t	dllclkgate;
	uint8_t	dllbypass;
	uint8_t dataclksel;
	uint8_t dataclkgate;
	uint8_t reverseData;//1:means AD data0-7 map viu data7-0
}viu_portcap_info;

typedef struct
{
	uint8_t	modeautodet;//0:port软件配置，1:硬件自动检测
	uint8_t	interleavemode;//0:bt656,1:bt1120
	uint8_t	muxmode;//0:f标记，1:no-mux,2:2mux,3:4mux
	uint8_t	ch2mode;//0:2-ch pixel interlace auto,1:2835,2:2816/2864/5158;3:force sep disable channel id detect.
	uint8_t	ch4mode;//0:2-ch pixel interlace auto,1,channel id in sav/eav;2:channel id in blanking;3:force sep disable channel id detect.
}viu_portcfg_info;

typedef struct
{
	uint8_t	param_dll_start_point;
	uint8_t	phase_dll_start_point;
	uint8_t	param_dll_bypass_mode;
	uint8_t	dll_rst_n;
	uint8_t resync_dll;
	uint8_t lp_ls_phy_en_n;
	uint32_t	data_clk_delay;
}viu_dll_info;

typedef struct
{
	uint16_t	y_stride;
	uint16_t	c_stride;
}viu_stride_info;
typedef enum  {
	VIUSTOP_NOSTOP	= 0,
	VIUSTOP_START_STOP,
	VIUSTOP_SOF_START_STOP,
	VIUSTOP_EOF_END_STOP,
}viu_stop_state;

typedef enum  {
	VIU_CH_NOSYNC	= 0,
	VIU_CH_SYNC,
}viu_sync_state;
typedef enum {
	VIU_FIELD_EVE =0,
	VIU_FIELD_ODD,
} viu_lld_field_type_e;

//input-->crop-->ds-->hsd-->block-->vds-->output
typedef struct
{
	uint8_t ch_en;
	uint8_t             mirr_en;
	uint8_t             flip_en;
	uint8_t		dis_irq;//AD err.user timer cb hld.
	uint16_t     timework_delay_time;//ms
	uint8_t    field_sensor_flag;
	uint8_t		mirr_minus_coef;//for mirror minus calc
	uint8_t  ch_downsubsample;//0:2x,1:4x
	uint8_t	ch_stop_state;//viu_stop_state
	uint8_t  ch_sync_state;//viu_sync_state
	uint8_t ch_sof_set_buf_cnt;//make sof eof maintain buf.
	int16_t ch_sync_drop_cnt;//to make sure field mode drop double
	viu_ch_modecfg_info ch_mode_cfg;
	//viu_ch_status_info  ch_status;//read from hw
	//viu_ch_size_info	ch_in_size;//read from hw
	uint32_t            ch_mod_num;// n:n帧来一个图形模计数
	//uint32_t            ch_pic_cnt;// read from hw,接受图形计数
	viu_ch_inputcfg_info     ch_input_cfg;
	viu_ch_output_cfg_info   ch_output_cfg;
	viu_ch_frame_ctrl_info   ch_frame_ctrl;
	uint8_t      mask_dy_update_flag;
	uint32_t     ch_rcv_mask0;//ctrl frame drop.and field eve
	uint32_t     ch_rcv_mask1;//ctrl field odd drop
	uint16_t	y_stride;
	uint16_t	c_stride;
	//uint16_t ch_oddthd;//奇场发生场溢出中断时，接受行数大于阈值将保留
	//uint16_t ch_eveehd;
	uint16_t ch_crop_x;
	uint16_t ch_crop_eveny;
	uint16_t ch_crop_oddy;
	uint16_t ch_crop_w;//first step crop
	uint16_t ch_crop_h;
	uint16_t ch_out_w;//final output w
	uint16_t ch_out_h;
	uint16_t   ch_scl_w;
	uint16_t   ch_scl_num;//2:2x,4:4x
	uint16_t   ch_scl_mode;//T_SC_2TYPE_MODE;T_SC_4TYPE_MODE. 4typemode just support scldown 2x.
	uint32_t   ch_scl_xphase;
	uint32_t   ch_scl_xratio;
	viu_lld_ch_block_info ch_block_info_ori[MAX_BLOCK_NUM];//store setting by hld
	viu_lld_ch_block_info ch_block_info[MAX_BLOCK_NUM];//due to hscalar and vdownsample,store hw setting.
	uint32_t ch_sof_cnt;
	uint32_t ch_eof_cnt;
	uint32_t ch_lineovf_cnt;
	uint32_t ch_fieldovf_cnt;
	uint32_t ch_usebusy1_cnt;
	uint32_t ch_lostint_cnt;
	uint32_t ch_lostsync_cnt;
	uint32_t  chn_dig_sta;//viu_dig_state
	uint8_t cur_pts_idx;
} viu_ch_info;
typedef struct
{
	viu_portcap_info port_cap;
	viu_portcfg_info port_cfg;
	viu_dll_info     port_dll;
}viu_port_info;

typedef struct
{
	uint8_t 			     opt;
	uint8_t             	 cmp_en;
	viu_testmode_info	     viu_testmode;
	viu_port_info            port_info[MAX_PORT_NUM];
	uint32_t                 ch_enable;
	uint32_t                 clk_enable;
	viu_ch_info			     ch_info[VIU_CHN_MAX];
	viu_enc_info			 viu_enc;
} viu_cfg_info;


#define VIU_QUEUE_BUF_MAX 10
#define VIU_FAKE_BUF_MAX 4
typedef enum{
	VIU_BUFSTS_INITED,   /*can use to store userspace queue buf*/
	VIU_BUFSTS_IDLE, //store in idle list
	VIU_BUFSTS_BUSY,//store in busy list
	VIU_BUFSTS_FAKE,//means this is no sync dirty data.fake buf always using first idle buf info.
	VIU_BUFSTS_MAX
}viu_buf_status;

struct viu_qbuf_buffer_info{
	uint8_t array_id;//buf id in lld buf_q
	uint8_t buf_idx;//store HLD index，maybe for HLD fast search buf.
	uint8_t buf_status;//viu_buf_status
	viu_lld_buf_item buf;
	struct list_head	hook;/*hook to queue idle_buf and busy_buf*/
	struct viu_buf_queue *parqueue;
	viu_lld_frame_type_e frame_type;//for field mode special opt
};


struct viu_buf_queue{
	uint8_t			opt;
	uint8_t			idle_buf_cnt;
	uint8_t			busy_buf_cnt;
	struct viu_qbuf_buffer_info buf_q[VIU_QUEUE_BUF_MAX];
	struct viu_qbuf_buffer_info fake_buf[VIU_FAKE_BUF_MAX]; /*for no sync case.mirror idle buf info.*/
	/*for channel bufqueue opt.
	if buf enqueue not in tasklet after stream on,no need used queue_lock.
	if buf enqueue by HLD Multi-thread,would used queue_lock
	*/
	struct mutex queue_lock;
	spinlock_t		q_spin_lock; /*for idle_buf and busy buf,buf_status*/
	struct viu_buf_mgr * buf_mgr;
	struct list_head	idle_buf;
	struct list_head	busy_buf;
	uint32_t enqueue_cnt;//for field mode special opt
	struct viu_qbuf_buffer_info enqueue_latest_buf_info;//for field mode special opt
	struct viu_qbuf_buffer_info irq_latest_buf_info;//for field mode special opt
};

struct viu_buf_mgr{
	struct viu_buf_queue viu_master_bq[VIU_CHN_MAX];
	struct viu_buf_queue viu_slave_bq[VIU_CHN_MAX];
	void* reserved_buf;
	struct viu_dev_mgr *viu_mgr;
};

/*viu sof eof tasklet*/
struct viu_tasklet_info{
	uint8_t tasklet_inited;
	struct tasklet_struct tasklet[VIU_DEV_CNT];
	spinlock_t lock[VIU_DEV_CNT];
	uint32_t irqs_3[VIU_DEV_CNT];//viu sof eof irq3
};

/*viu disirq tasklet*/
struct viu_disirq_tasklet_info{
	uint8_t tasklet_inited;
	struct tasklet_struct tasklet;
	spinlock_t lock;
	unsigned long  master_chn_bitmap;
	unsigned long  slave_chn_bitmap;
};

struct viu_chn_hr_timer {
	uint8_t opt;
	uint8_t chn_id;
	uint8_t ht_timer_inited;
	struct viu_dev_mgr *viu_mgr;
	struct hrtimer hr_timer;
};
struct viu_chn_disirq_work {
	uint8_t opt;
	uint8_t chn_id;
	struct viu_dev_mgr *viu_mgr;
	struct delayed_work disirq_work;
};

struct viu_chn_disirq_works{
	uint8_t inited;
	struct viu_dev_mgr *viu_mgr;
	struct viu_chn_disirq_work disirq_work[VIU_DEV_CNT][VIU_CHN_MAX];
	struct viu_chn_hr_timer viu_hr_timer[VIU_DEV_CNT][VIU_CHN_MAX]; 
};

struct viu_dig_lasttime_info{
	uint8_t	 inited;
	uint32_t ch_sof_cnt;
	uint32_t ch_eof_cnt;
	uint32_t ch_lineovf_cnt;
	uint32_t ch_fieldovf_cnt;
};

struct viu_diagnose_work {
	uint8_t inited;
	uint8_t enable;
	uint16_t delay_time_ms;
	struct viu_dev_mgr *viu_mgr;
	struct delayed_work dig_work;
	uint16_t sof_cnt_th;
	uint16_t eof_cnt_th;
	uint16_t lineovf_cnt_th;
	uint16_t fieldovf_cnt_th;
	uint16_t lostsync_cnt_th;
	struct viu_dig_lasttime_info last_info[VIU_DEV_CNT][VIU_CHN_MAX];
};

struct viu_dts_info {
	uint32_t viu_base;
	uint32_t vioaph_base;//0x34000000
	uint32_t viuclksel_base;//0x28100000
	uint32_t gpio0_base;//0x1b000000
	uint32_t cen_glb_apb_base;//0x28000000
	uint32_t top_pin_base;//0x28200000
	uint32_t vio_pin_base;//0x34400000
	uint32_t vpu_pin_base;//0x30100000
	uint32_t viu_qos_base;//0x28000000;b0[31:2] viulite;b4[31:0] viu
	int irq_viu_master;
	int irq_viu_slave;
	uint32_t viu_lite_base;
};

struct mc_viu_info {
	struct viu_dts_info dts_info;
	struct device *dev;
	struct proc_dir_entry *viu_proc_dir;
	struct viu_dev_mgr *viu_mgr;
};

enum viu_work_status{
	VIU_WORK_STATUS_IDLE = 0,
	VIU_WORK_STATUS_WORK_START,
	VIU_WORK_STATUS_WORK_END,
	VIU_WORK_STATUS_CANCEL,
};

struct viu_dev_mgr
{
	uint8_t viu_ctl_ad_flag;//1:means viu ctl ad video driver
	uint8_t ad_type;//0:nextchip,1:tp2827
	uint8_t port_on_ctl[MAX_PORT_NUM];//1:means port is streamon before chan start
	uint8_t portstreamon[MAX_PORT_NUM];//1:means port is streamon
	uint8_t ad_on[MAX_PORT_NUM];//1:means ad is streamon
	uint8_t init_cnt;
	struct mutex viu_mgr_lock;/*for viu_mgr opt lock*/
	viu_cfg_info viu_item[VIU_DEV_CNT];//viu master and viu slave cfg
	struct viu_buf_mgr buf_mgr;
	viu_lld_hld_cb_t hld_ctx;
	viu_lld_sensor_info sensor_info[VIU_CHN_MAX];
	struct viu_tasklet_info viu_tasklet;
	struct viu_disirq_tasklet_info disirq_tasklet;
	struct viu_chn_disirq_works viu_disirq_work;
	struct viu_dts_info viu_sys_info;
	enum viu_work_status overflow_work_status;
	struct work_struct	 overflow_recovery_work;
	uint16_t overflow_cnt;
	struct viu_diagnose_work dig_work;
};
struct viu_dts_info *get_dts_info(void);
void viu_clk_enable(int enable);
void viu_soft_reset(void);
void viu_soft_release_reset(void);
void viu_set_gpio(void);
void viu_set_pinmux_and_ad_clk(void);
void enable_viu_irq_handler(int enable);
int viu_dev_stream_on(viu_lld_stream_info * stream_info);
int viu_dev_stream_off(viu_lld_stream_info * stream_info);
int viu_dev_close_port(int port_id);

int viu_dev_chn_dis_irq(viu_lld_stream_info * stream_info);
int viu_dev_chn_en_irq(viu_lld_stream_info * stream_info);

int viu_init_dev_cfg(void);
struct viu_dev_mgr *get_viu_dev_mgr(void);
struct viu_buf_queue *get_chn_bq_by_opt(struct viu_buf_mgr *buf_mgr,viu_lld_chnid_e chn_id,viu_lld_opt_e opt);
int viu_buf_enqueue(viu_lld_buf_info       *info,struct viu_buf_mgr *buf_mgr);
void viu_gen_shadow_data(viu_cfg_info* cfg_info,uint8_t chn_id,uint32_t in_yaddr,
	uint32_t in_uvaddr,uint8_t cur_field_e_o_flag,viu_chn_shadow_info *shadow_info,uint8_t reserved_flag);
void viu_ch_output_en(viu_cfg_info *cfg_info,int ch_id,uint8_t opt,uint8_t on);
int viu_nextframe_notdrop(viu_ch_info *ch_info,uint8_t cur_mengban_idx,uint8_t cur_field_e_o_flag);
int viu_curframe_notdrop(viu_ch_info *ch_info,uint8_t cur_mengban_idx);
void viu_fix_block_para_in_vdsen(viu_ch_info *ch_info);
void viu_set_block_direct(int ch_id,viu_ch_info	*ch_info,uint8_t opt);
void viu_set_block_bypass(int ch_id,viu_ch_info	*ch_info,uint8_t opt);
void viu_lld_dump_reg(void);
struct seq_file;
void viu_lld_dump_mgr(struct seq_file *s);//NULL: to the kernel log
void viu_proc_clear_cnt(void);
int viu_init_tasklet(void);
int viu_rm_tasklet(void);
void viu_stop_timers(struct viu_dev_mgr *viu_mgr);
void viu_dig_work_disable(struct viu_dev_mgr *viu_mgr);
//ms per frame; a rate of 0 counts as 1
static inline uint16_t viu_frame_ms(uint8_t fps)
{
	return 1000 / (fps ? fps : 1);
}
uint32_t viu_read_ch_ysum(uint8_t ch_id,uint8_t opt);
void viu_lld_soft_reset(void);
int viu_testmode_is_en(viu_cfg_info *cfg_info);
int tp28xx_audio_init(void);
void set_viu_mgr(struct viu_dev_mgr *viu_mgr);
irqreturn_t viu_irq_handler(int irq, void *priv);
irqreturn_t viu_irq_lite_handler(int irq, void *priv);
int tp2828_module_init(int mux_num,int fps_mode,int port_id,int is_dll_mode,viu_lld_sensor_info sensor_info[VIU_CHN_MAX]);
void viu_overflow_recovery_work(struct work_struct *work);
void viu_set_dropframe(viu_ch_info *ch_info,int opt,int chn_id);


