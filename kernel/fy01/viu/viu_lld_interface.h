#ifndef __VIU_LLD_INTERFACE_H__
#define __VIU_LLD_INTERFACE_H__
#include <linux/types.h>

//////just for lld test start////////
#define VIU_TEST_CASE_FIELD 1
#define VIU_TEST_CASE_FRAME 2

//////just for lld test end////////
//evb or haps viu flag
#define VIU_EVB_EN 1
#define VIU_CMD_STREAMOFF_MODE (0xef)
#define VIU_DEINT_USE_MA3 1
#define PORT_MAX_MUX_NUM 4
#define MAX_PORT_NUM	2
#define VIU_CHN_MAX 8
#define MAX_BLOCK_NUM 4
#define VIU_DEV_CNT	2 /*VIU master+viu slave*/
#define VIU_ENQ_BUF_MIN_NUM 3
#define VIU_SYNC_DROP_NUM 4
#define AD_NEXTCHIP 1
#define AD_TP2828 2

#define VIU_DY_UPDATE_RATE (0x1)
#define VIU_DY_UPDATE_MIRR (0x2)

typedef enum {
	VIU_LLD_FALSE=0,
	VIU_LLD_TRUE=1,
} viu_lld_bool_e;

typedef enum {
	VIU_LLD_OPT_MASTER=0,
	VIU_LLD_OPT_SLAVE,
} viu_lld_opt_e;

typedef enum {
	VIU_LLD_PORT0=0,
	VIU_LLD_PORT1,
} viu_lld_portid_e;
typedef enum {
	VIU_LLD_CH0=0,
	VIU_LLD_CH1,
	VIU_LLD_CH2,
	VIU_LLD_CH3,
	VIU_LLD_CH4,
	VIU_LLD_CH5,
	VIU_LLD_CH6,
	VIU_LLD_CH7,
} viu_lld_chnid_e;

typedef struct
{
	uint16_t  w;
	uint16_t  h;
} viu_lld_size;

typedef struct
{
	uint16_t  start_x;
	uint16_t  start_y;
	uint16_t  w;
	uint16_t  h;
} viu_lld_roi;

typedef enum {
	T_VIU_OUT_YUV420 = 0,
	T_VIU_OUT_YUV422,
	T_VIU_OUT_YONLY,
}viu_lld_out_fmt;

typedef enum
{
    INPUT_FMT_UYVY = 0,
    INPUT_FMT_YUYV,
	INPUT_FMT_YONLY,
} viu_lld_inputfmt_e;


//////////////////Port Setting start///////////////////////////////////////////

typedef enum {
	PORT_OUTMODE_1MUX = 0,
	PORT_OUTMODE_2MUX,	
	PORT_OUTMODE_4MUX,
} viu_lld_port_outtype_e;

typedef enum
{
    BT656 = 0,              /* ITU-R BT.656 YUV4:2:2 */
    BT1120_INTERLEAVE,
	BT1120_16BITMODE,
} viu_lld_bt_e;

typedef enum
{
    CLK_EDGE_SINGLE = 0,         /* single edge mode*/
    CLK_EDGE_DOUBLE ,            /* Double edge mode */
} viu_lld_clk_edge_e;

typedef struct
{
	viu_lld_portid_e port_id;
	uint8_t reverseData;//1:means AD data0-7 map viu data7-0
	viu_lld_bt_e bt_info;
	viu_lld_clk_edge_e edge_mode;
	viu_lld_port_outtype_e    port_outtype;
} viu_lld_port_info;

typedef enum {
	NTSC_30=0,
	PAL_25,
} viu_lld_sensor_fps_e;

/*sensor info*/
typedef struct
{
	uint32_t chn_bitmap;//means opt bit(n) channel,max can set 8 channel cfg together
	viu_lld_size sensor_size;
	uint8_t sensor_fmt;//viu_lld_inputfmt_e
	uint8_t sensor_fps;//viu_lld_sensor_fps_e
	uint8_t field_sensor_flag;//1:means field sensor input
	//0:fullmode,1:means AD would downsample sensor.such as sensor input(1920x1080)-->AD-->960x1080 to VIU
	//now half_mode just support 1080p
	uint8_t half_mode_en;
} viu_lld_sensor_info;

//////////////////Globe Setting start///////////////////////////////////////////
typedef struct {
	uint8_t         viu_id;
	uint8_t		    chn_id;
	uint8_t			fmt;
	uint8_t         compressed;
	uint16_t              width;
	uint16_t              height;
	uint32_t              phyAddr[2];//y addr,c addr
	int32_t				  vbpoolid;//HLD used
	uint32_t              frmae_id;//used for lld set frameid.HLD according frameid can deinterlace in field sensormode,alos can match master and slave channel.
	uint64_t              timestamp;
	//void                  *pVirAddr[2];
} viu_lld_buf_item;

typedef enum {
	LLD_VALID_BUF=0,
	LLD_INVALID_BUF,//means this buf's data is not normal pic.such as coms from stream off flush buf opt by lld
	LLD_INVALID_TIMER_TRIGGER_BUF,
} viu_lld_rtbuf_e;

typedef enum {
	VIU_LLD_FRAME =0,
	VIU_LLD_FIELD_TOP,
	VIU_LLD_FIELD_BOTTOM,
} viu_lld_frame_type_e;

typedef struct{
	viu_lld_opt_e opt;
	viu_lld_chnid_e chn_id;
	uint8_t buf_idx;//store HLD index，maybe for HLD fast search buf.
	viu_lld_buf_item buf;
	viu_lld_rtbuf_e buf_type;
	viu_lld_frame_type_e frame_type;
}viu_lld_buf_info;

typedef struct{
	uint8_t viu_id;//0:master;1:slave
	uint8_t chn_id;
}viu_lld_cb_info;

/*
功能说明：viu lld在buf finish时刻触发调用cb。hld将收到finish的buf，并把当前全部的idle buf enqueue给LLD
参数：buf为lld完成的buf，当buf == NULL,lld主动要求hld发送所有的idle buf.
	hld_priv_data:store hld static cfg,lld donot care it.
	lld_cb_info:redundancy data,set viu id and chn id
*/
typedef int (*viu_lld_delivery_buf_cb)(viu_lld_buf_info *buf, viu_lld_cb_info lld_cb_info,void *hld_priv_data);

typedef struct {
	viu_lld_delivery_buf_cb delivery_buf_cb;
	void *priv_data;
	void *reserved_buf;
} viu_lld_hld_cb_t;

typedef enum {
	T_1DCMP_128BYTE = 0,
	T_1DCMP_160BYTE,
	T_1DCMP_192BYTE,
}viu_lld_1dcmp_fmt;

typedef struct
{
	viu_lld_opt_e opt;
	uint8_t    cmp_en;//0:no used cmp,chn output yuv data
	viu_lld_1dcmp_fmt        cmp_type;
} viu_lld_cmp_info;

typedef struct
{
	uint8_t		testmode_en;
	uint16_t	w;
	uint16_t	h;
}viu_lld_testmode_info;

//////////////////Channel Setting start///////////////////////////////////////////
typedef struct
{
	viu_lld_opt_e opt;
	uint32_t en_bitmap;//means opt bit(n) channel,max can set 8 channel cfg together
	uint32_t append_value;//VIU_CMD_SET_CHN_HSD_EN: the ratio, 2 or 4
}viu_lld_chn_en_cfg;

typedef struct
{
	uint8_t  b_en;
	uint8_t b_color_y;
	uint8_t b_color_u;
	uint8_t b_color_v;
	uint16_t b_startx;
	uint16_t b_starty;
	uint16_t b_w;
	uint16_t b_h;
} viu_lld_ch_block_info;

typedef struct
{
	viu_lld_opt_e opt;
	uint32_t cfg_bitmap;//means opt bit(n) channel,max can set 8 channel cfg together using the same cfg.
	viu_lld_ch_block_info block[MAX_BLOCK_NUM];
}viu_lld_chn_block_en;

typedef struct
{
	viu_lld_opt_e opt;
	uint32_t en_bitmap;//means opt bit(n) channel,max can set 8 channel cfg together using the same cfg.
	uint8_t ch_downsubsample;//0:2x,1:4x
}viu_lld_chn_ds_en;

typedef struct
{
	viu_lld_opt_e opt;
	uint32_t en_bitmap;//means opt bit(n) channel,max can set 8 channel cfg together using the same cfg.
	viu_lld_roi crop_roi;
}viu_lld_chn_crop_en;

typedef struct
{
	viu_lld_opt_e opt;
	uint32_t en_bitmap;//means opt bit(n) channel,max can set 8 channel cfg together using the same cfg.
	viu_lld_out_fmt outfmt;
}viu_lld_chn_outfmt;

typedef struct
{
	viu_lld_opt_e opt;
	uint32_t en_bitmap;//means opt bit(n) channel,max can set 8 channel cfg together using the same cfg.
	uint8_t framerate;
}viu_lld_chn_frmrate;

typedef struct
{
	uint32_t master_chnopt_bitmap;//means opt bit(n) channel,max can set 8 channel cfg together using the same cfg.
	uint32_t slave_chnopt_bitmap;//means opt bit(n) channel,max can set 8 channel cfg together using the same cfg.
	uint8_t dis_irq_mode_en;//1:lld ignore ad data,and lld just use timer triger callback to hld(fake irq)
}viu_lld_stream_info;

typedef struct
{
	viu_lld_opt_e opt;
	uint32_t bitmap;//means opt bit(n) channel,max can get 8 channel cfg together using the same cfg.
	uint32_t value[VIU_CHN_MAX];//value[0]:ch0,value[4]:ch4,value[x]:chx info
}viu_lld_chn_get_info;

typedef struct
{
	viu_lld_opt_e opt;
	uint32_t bitmap;//means opt bit(n) channel,max can get 8 channel cfg together using the same cfg.
	viu_lld_ch_block_info block[VIU_CHN_MAX][MAX_BLOCK_NUM];//block[x][MAX_BLOCK_NUM]:chx info
}viu_lld_chn_block_info;

typedef struct
{
	viu_lld_opt_e opt;
	uint32_t bitmap;//means opt bit(n) channel,max can get 8 channel cfg together using the same cfg.
	viu_lld_roi crop_roi[VIU_CHN_MAX];//crop_roi[x]:chx info
}viu_lld_chn_crop_info;

typedef struct
{
	viu_lld_opt_e opt;
	uint32_t bitmap;//means opt bit(n) channel,max can get 8 channel cfg together using the same cfg.
	viu_lld_sensor_info sensor[VIU_CHN_MAX];//sensor[x]:sensorx info
}viu_lld_sensor_get_info;

typedef struct
{
	viu_lld_portid_e port_id;
	uint32_t delay;
}viu_lld_port_delay;

typedef struct
{
	uint32_t lineovf_cnt;
	uint32_t fieldovf_cnt;
	uint32_t lostint_cnt;
	uint32_t lostsync_cnt;
	uint32_t overflow_cnt;//of the whole device
}viu_lld_dig_stat;

typedef struct
{
	viu_lld_opt_e opt;
	uint32_t bitmap;
	viu_lld_dig_stat stat[VIU_CHN_MAX];
}viu_lld_chn_dig_stat;

typedef enum  {
	VIUCHN_OK	= 0,
	VIUCHN_INT_LOSE = 0x1,
	VIUCHN_SYNC_ABNORMAL = 0x2,
	VIU_OUTBUF_OVF = 0x4,
}viu_dig_state;

////////////////cmd define///////////////////////////////////////////////
//VIU_CMD_SET_CFGDATA_ :means just setting cfg data before stream on.cfg can not change after stream on.
//VIU_CMD_SET_CHN_ :means setting cfg data can both before stream on and after stream on
typedef enum {
	VIU_CMD_SET_CFGDATA_HLD_CB=0,//viu_lld_hld_cb_t ;set High level buf finish cb
	VIU_CMD_SET_CFGDATA_PORT_INFO,//viu_lld_port_info
	VIU_CMD_SET_CFGDATA_PORT_OPEN,//int,means:portid
	VIU_CMD_SET_CFGDATA_PORT_CLOSE,//int,means:portid
	VIU_CMD_SET_CFGDATA_CMP_INFO,//viu_lld_cmp_info
	VIU_CMD_SET_CFGDATA_TESTMODE_EN,//viu_lld_testmode_info
	VIU_CMD_SET_CFGDATA_VIU_CTL_AD,//unsigned char,1:use nextchip.2:use TP2827
	VIU_CMD_SET_CFGDATA_SENSOR_INFO,//viu_lld_sensor_info
	VIU_CMD_SET_CHN_BLOCK_EN,//viu_lld_chn_block_en
	VIU_CMD_SET_CHN_SCR_FRMRATE,//viu_lld_chn_frmrate
	VIU_CMD_SET_CHN_DST_FRMRATE,//viu_lld_chn_frmrate
	VIU_CMD_SET_CHN_DS_EN,//viu_lld_chn_ds_en
	VIU_CMD_SET_CHN_HSD_EN,//viu_lld_chn_en_cfg
	VIU_CMD_SET_CHN_VDS_EN,//viu_lld_chn_en_cfg
	VIU_CMD_SET_CHN_CROP_EN,//viu_lld_chn_crop_en
	VIU_CMD_SET_CHN_MIRROR_EN,//viu_lld_chn_en_cfg
	VIU_CMD_SET_CHN_FLIP_EN,//viu_lld_chn_en_cfg
	VIU_CMD_SET_CHN_MIRROR_DISABLE,//viu_lld_chn_en_cfg
	VIU_CMD_SET_CHN_FLIP_DISABLE,//viu_lld_chn_en_cfg
	VIU_CMD_SET_CHN_OUT_FMT,//viu_lld_chn_outfmt
	VIU_CMD_SET_STREAM_ON,//viu_lld_stream_info;stream on device according to cfg
	VIU_CMD_SET_STREAM_OFF,//viu_lld_stream_info;stream off device
	VIU_CMD_ENQUEUE_BUF,//viu_lld_buf_info,enqueue buf to lld;
	VIU_CMD_GET_CHN_EN,//viu_lld_chn_en_cfg,get ch enable info
	VIU_CMD_GET_CHN_YSUM,//viu_lld_chn_get_info
	VIU_CMD_GET_CHN_BLOCK_INFO,//viu_lld_chn_block_info
	VIU_CMD_GET_CHN_SCR_FRMRATE,//viu_lld_chn_get_info
	VIU_CMD_GET_CHN_DST_FRMRATE,//viu_lld_chn_get_info
	VIU_CMD_GET_CHN_DS_INFO,//viu_lld_chn_get_info
	VIU_CMD_GET_CHN_HSD_INFO,//viu_lld_chn_get_info
	VIU_CMD_GET_CHN_VDS_INFO,//viu_lld_chn_get_info
	VIU_CMD_GET_CHN_CROP_INFO,//viu_lld_chn_crop_info
	VIU_CMD_GET_CHN_MIRROR_INFO,//viu_lld_chn_get_info
	VIU_CMD_GET_CHN_FLIP_INFO,//viu_lld_chn_get_info
	VIU_CMD_GET_CHN_OUT_FMT_INFO,//viu_lld_chn_get_info
	VIU_CMD_GET_CFGDATA_PORT_INFO,//viu_lld_port_info
	VIU_CMD_GET_CFGDATA_CMP_INFO,//viu_lld_cmp_info
	VIU_CMD_GET_CFGDATA_SENSOR_INFO,//viu_lld_sensor_get_info
	VIU_CMD_DUMP_LLD_CTX,//dump lld context
	VIU_CMD_DUMP_LLD_REG,//dump lld reg
	VIU_CMD_SOFT_RESET,//for soft reset viu
	VIU_CMD_HARD_RESET,//for hard reset viu
	VIU_CMD_SET_CHN_DIS_IRQ,//viu_lld_stream_info
	VIU_CMD_SET_CHN_EN_IRQ,//viu_lld_stream_info
	VIU_CMD_GET_CHN_DIAGNOSE,//viu_lld_chn_get_info
	VIU_CMD_SET_CHN_DS_DISABLE,//viu_lld_chn_ds_en
	VIU_CMD_SET_CHN_HSD_DISABLE,//viu_lld_chn_en_cfg
	VIU_CMD_SET_CHN_VDS_DISABLE,//viu_lld_chn_en_cfg
	VIU_CMD_SET_PORT_DELAY,//viu_lld_port_delay
	VIU_CMD_GET_PORT_DELAY,//viu_lld_port_delay
	VIU_CMD_GET_CHN_DIG_STAT,//viu_lld_chn_dig_stat
} viu_lld_cmd_e;

int viu_init(void);//used for clk and power control,struct init.
int viu_cmd(viu_lld_cmd_e cmd, void *arg);
int viu_deinit(void);
void viu_sample(uint32_t test_flag);

#endif
