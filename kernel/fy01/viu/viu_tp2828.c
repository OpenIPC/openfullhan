#include "viu_reg.h"
#include "viu_tp2828.h"
#include <linux/i2c.h>
#include <linux/i2c-dev.h>


#define TP2802A_I2C_ADDR_AD0 	0x44
#define TP2802A_I2C_ADDR_AD1 	0x45

static struct i2c_board_info viu_board_info_tp0 =
{
    I2C_BOARD_INFO("viu_i2c_tp0", TP2802A_I2C_ADDR_AD0),
};
static struct i2c_board_info viu_board_info_tp1 =
{
	I2C_BOARD_INFO("viu_i2c_tp1", TP2802A_I2C_ADDR_AD1),
};

struct viu_i2c_mgr
{
	struct i2c_adapter *viu_i2c_adapter;
	struct i2c_client *viu_i2c_client;
	struct i2c_board_info *viu_i2c_info;
	uint8_t i2c_addr;
	uint8_t i2c_inited;
};

static struct viu_i2c_mgr g_viu_i2c_tp0={0};
static struct viu_i2c_mgr g_viu_i2c_tp1={0};

static struct viu_i2c_mgr* viu_i2c_client_init_tp(int ad_id)
{
	struct viu_i2c_mgr *viu_mgr=&g_viu_i2c_tp0;
	struct i2c_board_info *i2c_info=&viu_board_info_tp0;

	if(ad_id == 1){
		viu_mgr = &g_viu_i2c_tp1;
		i2c_info=&viu_board_info_tp1;
	}
	if(viu_mgr->i2c_inited == 0){
		viu_mgr->i2c_inited = 1;
		d_inf(D_INF_INFO,"viu_i2c_client_init_tp:%d\n",ad_id);
		viu_mgr->i2c_addr = i2c_info->addr;
		viu_mgr->viu_i2c_info = i2c_info;
		viu_mgr->viu_i2c_adapter = i2c_get_adapter(0);
		if (!viu_mgr->viu_i2c_adapter){
			d_inf(D_INF_ERR,"viu_i2c_adapter failxxxxxxxxxxxxxxxxxxxxxxxxxxx\n");
			return NULL;
		}
		viu_mgr->viu_i2c_client = i2c_new_client_device(viu_mgr->viu_i2c_adapter, viu_mgr->viu_i2c_info);
		if (IS_ERR(viu_mgr->viu_i2c_client)) {
			d_inf(D_INF_ERR,"viu_i2c_client failxxxxxxxxxxxxxxxxxxxxxxxxxxx\n");
			i2c_put_adapter(viu_mgr->viu_i2c_adapter);
			return NULL;
		}
		viu_mgr->viu_i2c_client->addr = viu_mgr->i2c_addr;
		d_inf(D_INF_INFO,"viu_i2c_client_init_tp ok\n");
	}
	return viu_mgr;
}
/*
static void viu_i2c_client_exit_tp(void)
{
	i2c_unregister_device(g_viu_i2c_tp.viu_i2c_client);
}
*/
static u8 tp28xx_byte_read(struct viu_i2c_mgr * i2c_mgr,u8 reg_addr)
{
	u8 ret_data = 0x0;
	int ret=0;
	struct i2c_msg msg;
	u8 val[2];
	msg.addr = i2c_mgr->i2c_addr;
	msg.flags = 0;//0 w;1 read
	msg.len = 1;//addr
	msg.buf = val;
	val[0] = reg_addr & 0xff;
	while(1){
		ret = i2c_transfer(i2c_mgr->viu_i2c_adapter, &msg, 1);
		if (ret < 0) {
			d_inf(D_INF_ERR,"viu_i2c_read:0x%x err\n",reg_addr);
		}else{
			break;
		}
	}
	msg.addr = i2c_mgr->i2c_addr;
	msg.flags = I2C_M_RD;//0 w;1 read
	msg.len = 1;//addr
	msg.buf = val;
	val[0] = reg_addr & 0xff;
	ret = i2c_transfer(i2c_mgr->viu_i2c_adapter, &msg, 1);
	if (ret < 0) {
		d_inf(D_INF_ERR,"viu_i2c_read:0x%x err\n",reg_addr);
		return 0;
	}
	ret_data = val[0];
	//d_inf(D_INF_INFO,"viu read,0x%x\n",ret_data);
	return ret_data;
}

//8 bit addr+8 bit value
static int tp28xx_byte_write(struct viu_i2c_mgr * i2c_mgr, unsigned char reg_addr, unsigned char value)
{
	int ret=0;
	struct i2c_msg msg;
	u8 val[2];
	msg.addr = i2c_mgr->i2c_addr;
	msg.flags = 0;//0 w;1 read
	msg.len = 2;//addr+valu
	msg.buf = val;
	val[0] = reg_addr & 0xff;
	val[1] = value & 0xff;
	while(1){
		ret = i2c_transfer(i2c_mgr->viu_i2c_adapter, &msg, 1);
		if (ret < 0) {
			d_inf(D_INF_ERR,"viu_i2c_write:0x%x err\n",reg_addr);
		}else{
			break;
		}
	}
	return ret;
}

static void tp2802_write_table(struct viu_i2c_mgr * i2c_mgr,unsigned char addr, unsigned char *tbl_ptr, unsigned char tbl_cnt)
{
	unsigned char i = 0;
	
	for(i = 0; i < tbl_cnt; i ++)
	{
		tp28xx_byte_write(i2c_mgr, (addr + i), *(tbl_ptr + i));
	}
}

#define BT1120_HEADER   0x00 //reg0x02 bit3 0=double head
#define BT656_HEADER_8BIT   0x08 //reg0x02 bit3 1=single head,
#define HALF_FLAG_ENABLE    0
#define OUTPUT_MODE_16BIT 0x00
#define OUTPUT_MODE_8BIT 0x80
#define OUTCLK_148M 0x1
#define OUTCLK_78M 0x0
static int rx_mode = PTZ_RX_TVI_CMD;
viu_ad_multi_input_info multi_4mux_ch_info;

static int sav_head = BT656_HEADER_8BIT;
static int bt_outputmode = OUTPUT_MODE_8BIT;
static int fpsmode = TP2802_720P25;
static int stdard = STD_TVI;
static int output = SDR_1CH;
static int out_clk_frq = OUTCLK_78M;
static int vin_clk_frq = OUTCLK_78M;
static int half_mode_en = 0;

#if 0
//bt656 ddr 1 ch
static int sav_head = BT656_HEADER_8BIT;
static int bt_outputmode = OUTPUT_MODE_8BIT;
static int fpsmode = TP2802_1080P25;
static int stdard = STD_TVI;
static int output = DDR_1CH;
static int out_clk_frq = OUTCLK_78M;
static int vin_clk_frq = OUTCLK_148M;
#endif
#if 0
//bt656 ddr 2 ch
static int sav_head = BT656_HEADER_8BIT;
static int bt_outputmode = OUTPUT_MODE_8BIT;
static int fpsmode = TP2802_1080P25;
static int stdard = STD_TVI;
static int output = DDR_2CH;
static int out_clk_frq = OUTCLK_148M;
static int vin_clk_frq = OUTCLK_148M;
#endif
#if 0
//bt656 ddr 2 ch 720p
static int sav_head = BT656_HEADER_8BIT;
static int bt_outputmode = OUTPUT_MODE_8BIT;
static int fpsmode = TP2802_720P25;
static int stdard = STD_TVI;
static int output = DDR_2CH;
static int out_clk_frq = OUTCLK_78M;
static int vin_clk_frq = OUTCLK_78M;
#endif

#if 0
//bt1120 16bit.need 78M sdr1ch mode
static int sav_head = BT656_HEADER_8BIT;
static int bt_outputmode = OUTPUT_MODE_16BIT;
static int fpsmode = TP2802_1080P25;
static int stdard = STD_TVI;
static int output = SDR_1CH;
static int out_clk_frq = OUTCLK_78M;
static int vin_clk_frq = OUTCLK_148M;
#endif


static unsigned int id;

static const unsigned char SYS_MODE[5]= {0x01,0x02,0x04,0x08,0x0f}; //{ch1,ch2,ch3,ch4,ch_all}
static const unsigned char SYS_AND[5] = {0xfe,0xfd,0xfb,0xf7,0xf0};

static const unsigned char DDR_2CH_MUX[5] = {0x01,0x02,0x40,0x80,0xc3}; //default Vin1&2@port1 Vin3&4@port2
static const unsigned char TP2826_DDR2CH_MUX[5]= {0x01,0x02,0x04,0x08,0x0f}; //{ch1,ch2,ch3,ch4,ch_all}

static const unsigned char CLK_MODE[4]= {0x01,0x10,0x01,0x10}; //for SDR_1CH/DDR_1CH output only
static const unsigned char CLK_ADDR[4]= {0xfa,0xfa,0xfb,0xfb};
static const unsigned char CLK_AND[4] = {0xf8,0x8f,0xf8,0x8f};
static const unsigned char SDR1_SEL[4]= {0x00,0x11,0x22,0x33}; //
static const unsigned char DDR1_SEL[4]= {0x40,0x51,0x62,0x73}; //
static const unsigned char TP2827C_DDR1_SEL[4]= {0x04,0x15,0x26,0x37}; //
static const unsigned char DAT_ADDR[4]= {0xf6,0xf7,0xf8,0xf9};

static void tp2802_set_reg_page(struct viu_i2c_mgr * chip, unsigned char ch)
{
    switch(ch)
    {
    case CH_1:
        tp28xx_byte_write(chip, 0x40, 0x00);
        break;  // VIN1 registers
    case CH_2:
        tp28xx_byte_write(chip, 0x40, 0x01);
        break;  // VIN2 registers
    case CH_3:
        tp28xx_byte_write(chip, 0x40, 0x02);
        break;  // VIN3 registers
    case CH_4:
        tp28xx_byte_write(chip, 0x40, 0x03);
        break;  // VIN4 registers
    case CH_ALL:
        tp28xx_byte_write(chip, 0x40, 0x04);
        break;  // Write All VIN1-4 registers
    case AUDIO_PAGE:
        tp28xx_byte_write(chip, 0x40, 0x40);
        break;  // Audio
    case DATA_PAGE:
        tp28xx_byte_write(chip, 0x40, 0x10);
        break;  // PTZ data
    default:
        tp28xx_byte_write(chip, 0x40, 0x04);
        break;
    }
}

static void tp2828_set_case_cfg(struct viu_i2c_mgr * chip, unsigned char ch,
	char lo_out_clk_frq,char lo_vin_clk_frq,char lo_bt_outputmode,char lo_half_mode_en)
{
	int val=0;
	int i=0;
	d_inf(D_INF_INFO,"tp2828_set_case_cfg.ch:%d\n",ch);
	tp2802_set_reg_page(chip, ch);
	if(lo_out_clk_frq == OUTCLK_78M){
	tp28xx_byte_write(chip, 0xFA, 0x99);
	tp28xx_byte_write(chip, 0xFB, 0x99);
	}
	if(lo_vin_clk_frq == OUTCLK_78M){
		tp28xx_byte_write(chip, 0xF5, 0x0f);
	}
	if(lo_bt_outputmode == OUTPUT_MODE_16BIT)
	{
		tp28xx_byte_write(chip, 0xF6, 0x00);
		tp28xx_byte_write(chip, 0xF8, 0x44);
		tp28xx_byte_write(chip, 0xFA, 0xcb);
		tp28xx_byte_write(chip, 0xFB, 0xed);
	}
	if(DDR_2CH == output && lo_out_clk_frq == OUTCLK_78M){
		tp28xx_byte_write(chip, 0xF6, 0x10);
		tp28xx_byte_write(chip, 0xF7, 0x10);
		tp28xx_byte_write(chip, 0xF8, 0x10);
		tp28xx_byte_write(chip, 0xF9, 0x10);
		tp28xx_byte_write(chip, 0x50, 0x81);
		tp28xx_byte_write(chip, 0x51, 0x81);
		tp28xx_byte_write(chip, 0x52, 0x81);
		tp28xx_byte_write(chip, 0x53, 0x81);
	}
	if(lo_half_mode_en){
		val = tp28xx_byte_read(chip, 0x35);
		val |= 0x40;
		tp28xx_byte_write(chip, 0x35, val);		
	}
	if(multi_4mux_ch_info.multi_en){
		val=0x00;
		for(i=0;i<4;i++){
			if(multi_4mux_ch_info.chn_input_type[i]!=TP2802_1080P25&&
				multi_4mux_ch_info.chn_input_type[i]!=TP2802_1080P30){
				val|=BIT(i);
			}
		}
		tp28xx_byte_write(chip, 0xF5, val);
	}
	tp28xx_byte_write(chip, 0x4e, 0x05);//clk enable
	tp28xx_byte_write(chip, 0x4d, 0x0f);//pin output control
}

void tp2802_set_work_mode_1080p25(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_1080p25_raster, 9);
}

void tp2802_set_work_mode_1080p30(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_1080p30_raster, 9);
}

void tp2802_set_work_mode_720p25(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_720p25_raster, 9);
}

void tp2802_set_work_mode_720p30(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_720p30_raster, 9);
}

void tp2802_set_work_mode_720p50(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_720p50_raster, 9);
}

void tp2802_set_work_mode_720p60(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_720p60_raster, 9);
}

void tp2802_set_work_mode_PAL(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_PAL_raster, 9);
}

void tp2802_set_work_mode_NTSC(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_NTSC_raster, 9);
}

void tp2802_set_work_mode_3M(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_3M_raster, 9);
}

void tp2802_set_work_mode_5M(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_5M_raster, 9);
}
void tp2802_set_work_mode_4M(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_4M_raster, 9);
}
void tp2802_set_work_mode_3M20(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_3M20_raster, 9);
}
void tp2802_set_work_mode_4M12(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_4M12_raster, 9);
}
void tp2802_set_work_mode_6M10(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_6M10_raster, 9);
}
void tp2802_set_work_mode_QHDH30(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_QHDH30_raster, 9);
}
void tp2802_set_work_mode_QHDH25(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_QHDH25_raster, 9);
}
void tp2802_set_work_mode_QHD15(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_QHD15_raster, 9);
}
void tp2802_set_work_mode_QXGAH30(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_QXGAH30_raster, 9);
}
void tp2802_set_work_mode_QXGAH25(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_QXGAH25_raster, 9);
}
void tp2802_set_work_mode_QHD30(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_QHD30_raster, 9);
}
void tp2802_set_work_mode_QHD25(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_QHD25_raster, 9);
}
void tp2802_set_work_mode_QXGA30(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_QXGA30_raster, 9);
}
void tp2802_set_work_mode_QXGA25(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_QXGA25_raster, 9);
}
/*
void tp2802_set_work_mode_4M30(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_4M30_raster, 9);
}
void tp2802_set_work_mode_4M25(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_4M25_raster, 9);
}
*/
void tp2802_set_work_mode_5M20(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_5M20_raster, 9);
}
void tp2802_set_work_mode_5MH20(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_5MH20_raster, 9);
}
/*
void tp2802_set_work_mode_4MH30(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_4MH30_raster, 9);
}
void tp2802_set_work_mode_4MH25(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_4MH25_raster, 9);
}
*/
void tp2802_set_work_mode_8M15(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_8M15_raster, 9);
}
void tp2802_set_work_mode_8MH15(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_8MH15_raster, 9);
}
void tp2802_set_work_mode_8M12(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_8M12_raster, 9);
}
void tp2802_set_work_mode_8MH12(struct viu_i2c_mgr * chip)
{
    // Start address 0x15, Size = 9B
    tp2802_write_table(chip, 0x15, tbl_tp2802_8MH12_raster, 9);
}
void TP2826_RX_init(struct viu_i2c_mgr * chip)
{
	d_inf(D_INF_INFO,"TP2826_RX_init in.\n");

        tp28xx_byte_write(chip, 0xc9, 0x00);
        tp28xx_byte_write(chip, 0xca, 0x00);
        tp28xx_byte_write(chip, 0xcb, 0x06);
        tp28xx_byte_write(chip, 0xcc, 0x07);
        tp28xx_byte_write(chip, 0xcd, 0x08);
        tp28xx_byte_write(chip, 0xce, 0x09); //line6,7,8,9
        tp28xx_byte_write(chip, 0xcf, 0x03);
        tp28xx_byte_write(chip, 0xd0, 0x48);
        tp28xx_byte_write(chip, 0xd1, 0x34); //39 clock per bit 0.526us
        tp28xx_byte_write(chip, 0xd2, 0x60);
        tp28xx_byte_write(chip, 0xd3, 0x10);
        tp28xx_byte_write(chip, 0xd4, 0x04); //
        tp28xx_byte_write(chip, 0xd5, 0xf0);
        tp28xx_byte_write(chip, 0xd6, 0xd8);
        tp28xx_byte_write(chip, 0xd7, 0x17); //24bit

}

static void TP2829_RX_init(struct viu_i2c_mgr * chip, unsigned char mod)
{

    int i, index=0;
    unsigned char regA7=0x00;
    unsigned char regA8=0x00;

    //regC9~D7
    static const unsigned char PTZ_RX_dat[][15]=
    {
        {0x00,0x00,0x07,0x08,0x00,0x00,0x04,0x00,0x00,0x60,0x10,0x06,0xbe,0x39,0x27}, //TVI command
        {0x00,0x00,0x07,0x08,0x09,0x0a,0x04,0x00,0x00,0x60,0x10,0x06,0xbe,0x39,0x27}, //TVI burst
        {0x00,0x00,0x06,0x07,0x08,0x09,0x05,0xbf,0x11,0x60,0x0b,0x04,0xf0,0xd8,0x2f}, //ACP1 0.525
        {0x00,0x00,0x06,0x07,0x08,0x09,0x02,0xdf,0x88,0x60,0x10,0x04,0xf0,0xd8,0x17}, //ACP2 0.6
        //{0x00,0x00,0x06,0x07,0x08,0x09,0x04,0xec,0xe9,0x60,0x10,0x04,0xf0,0xd8,0x17}, //ACP3 0.35
        {0x00,0x00,0x07,0x08,0x09,0x0a,0x09,0xd9,0xd3,0x60,0x08,0x04,0xf0,0xd8,0x2f}, //ACP3 0.35
        {0x00,0x00,0x06,0x07,0x08,0x09,0x03,0x52,0x53,0x60,0x10,0x04,0xf0,0xd8,0x17}  //ACP1 0.525
    };

        if(PTZ_RX_TVI_CMD == mod)
        {
            index = 0;
            regA7 = 0x03;
            regA8 = 0x00;
        }
        else if(PTZ_RX_TVI_BURST == mod)
        {
            index = 1;
            regA7 = 0x03;
            regA8 = 0x00;
        }
        else if(PTZ_RX_ACP1 == mod)
        {
            index = 2;
            regA7 = 0x03;
            regA8 = 0x00;
        }
        else if(PTZ_RX_ACP2 == mod)
        {
            index = 3;
            regA7 = 0x27;
            regA8 = 0x0f;
        }
        else if(PTZ_RX_ACP3 == mod)
        {
            index = 4;
            regA7 = 0x03;
            regA8 = 0x00;
        }
        else if(PTZ_RX_TEST == mod)
        {
            index = 5;
            regA7 = 0x03;
            regA8 = 0x00;
        }

        for(i = 0; i < 15; i++)
        {
            tp28xx_byte_write(chip, 0xc9+i, PTZ_RX_dat[index][i]);
            tp28xx_byte_write(chip, 0xa8, regA8);
            tp28xx_byte_write(chip, 0xa7, regA7);
        }
		tp28xx_byte_write(chip, 0xc6, 0x19);
		tp28xx_byte_write(chip, 0xc8, 0x21);
}

void TP2829_PLL_Reset( struct viu_i2c_mgr * chip)
{
    tp28xx_byte_write(chip, 0x40, 0x04);
    tp28xx_byte_write(chip, 0x3b, 0x20);
    tp28xx_byte_write(chip, 0x3d, 0xe0);
    tp28xx_byte_write(chip, 0x3d, 0x60);
    tp28xx_byte_write(chip, 0x3b, 0x25);
    tp28xx_byte_write(chip, 0x40, 0x40);
    tp28xx_byte_write(chip, 0x7a, 0x20);
    tp28xx_byte_write(chip, 0x3c, 0x20);
    tp28xx_byte_write(chip, 0x3c, 0x00);
    tp28xx_byte_write(chip, 0x7a, 0x25);
    tp28xx_byte_write(chip, 0x40, 0x00);

    if(DDR_2CH == output|| DDR_4CH == output || DDR_1CH == output)
        tp28xx_byte_write(chip, 0x44, 0x07);
    else
        tp28xx_byte_write(chip, 0x44, 0x17);

    tp28xx_byte_write(chip, 0x43, 0x12);
    tp28xx_byte_write(chip, 0x45, 0x09);
}

void TP2829_output(struct viu_i2c_mgr * chip)
{
    unsigned int tmp;

    tp28xx_byte_write(chip, 0xF5, 0x00);
    tp28xx_byte_write(chip, 0xF1, 0x00);
    tp28xx_byte_write(chip, 0x4D, 0x0f);
    tp28xx_byte_write(chip, 0x4E, 0x0f);
    tp28xx_byte_write(chip, 0x4f, 0x03);

    if( SDR_1CH == output )
    {
        tp28xx_byte_write(chip, 0xFA, 0x88);
        tp28xx_byte_write(chip, 0xFB, 0x88);
        tp28xx_byte_write(chip, 0xF4, 0x80); //output clock 148.5M
        tp28xx_byte_write(chip, 0xF6, 0x00);
        tp28xx_byte_write(chip, 0xF7, 0x11);
        tp28xx_byte_write(chip, 0xF8, 0x22);
        tp28xx_byte_write(chip, 0xF9, 0x33);
        tp28xx_byte_write(chip, 0x50, 0x00); //
        tp28xx_byte_write(chip, 0x51, 0x00); //
        tp28xx_byte_write(chip, 0x52, 0x00); //
        tp28xx_byte_write(chip, 0x53, 0x00); //
        tp28xx_byte_write(chip, 0xF3, 0x77);
        tp28xx_byte_write(chip, 0xF2, 0x77);
        if(TP2802_720P25V2 == fpsmode || TP2802_720P30V2 == fpsmode || TP2802_PAL == fpsmode || TP2802_NTSC == fpsmode )
        {
            tmp = tp28xx_byte_read(chip, 0xFA);
            tmp &= 0x88;
            tmp |= 0x11;
            tp28xx_byte_write(chip, 0xFA, tmp);
            tmp = tp28xx_byte_read(chip, 0xFB);
            tmp &= 0x88;
            tmp |= 0x11;
            tp28xx_byte_write(chip, 0xFB, tmp);
        }
        else if(FLAG_HALF_MODE == (fpsmode & FLAG_HALF_MODE) )
        {
            tmp = tp28xx_byte_read(chip, 0xFA);
            tmp &= 0x88;
            tmp |= 0x43;
            tp28xx_byte_write(chip, 0xFA, tmp);
            tmp = tp28xx_byte_read(chip, 0xFB);
            tmp &= 0x88;
            tmp |= 0x65;
            tp28xx_byte_write(chip, 0xFB, tmp);
        }
    }
    else if(SDR_2CH == output)
    {
        tp28xx_byte_write(chip, 0xFA, 0x88);
        tp28xx_byte_write(chip, 0xFB, 0x88);
        tp28xx_byte_write(chip, 0xF4, 0x80); //output clock 148.5M
        tp28xx_byte_write(chip, 0xF6, 0x10);
        tp28xx_byte_write(chip, 0xF7, 0x23);
        tp28xx_byte_write(chip, 0xF8, 0x10);
        tp28xx_byte_write(chip, 0xF9, 0x23);
        tp28xx_byte_write(chip, 0x50, 0x00); //
        tp28xx_byte_write(chip, 0x51, 0x00); //
        tp28xx_byte_write(chip, 0x52, 0x00); //
        tp28xx_byte_write(chip, 0x53, 0x00); //
        tp28xx_byte_write(chip, 0xF3, 0x77);
        tp28xx_byte_write(chip, 0xF2, 0x77);
    }
    else if(DDR_2CH == output)
    {
        tp28xx_byte_write(chip, 0xFA, 0x88);
        tp28xx_byte_write(chip, 0xFB, 0x88);
        //tp28xx_byte_write(chip, 0x45, 0x54); //PLL 297M
        tp28xx_byte_write(chip, 0xF4, 0xa0); //output clock 148.5M
        tp28xx_byte_write(chip, 0xF6, 0x10); //
        tp28xx_byte_write(chip, 0xF7, 0x23); //
        tp28xx_byte_write(chip, 0xF8, 0x10); //
        tp28xx_byte_write(chip, 0xF9, 0x23); //
        tp28xx_byte_write(chip, 0x50, 0x00); //
        tp28xx_byte_write(chip, 0x51, 0x00); //
        tp28xx_byte_write(chip, 0x52, 0x00); //
        tp28xx_byte_write(chip, 0x53, 0x00); //
        tp28xx_byte_write(chip, 0xF3, 0x77);
        tp28xx_byte_write(chip, 0xF2, 0x77);

    }
    else if(DDR_4CH == output)
    {
        tp28xx_byte_write(chip, 0xFA, 0x88);
        tp28xx_byte_write(chip, 0xFB, 0x88);
        //tp28xx_byte_write(chip, 0x45, 0x54); //PLL 297M
        tp28xx_byte_write(chip, 0xF4, 0xa0); //output clock 148.5M
        tp28xx_byte_write(chip, 0xF6, 0x10); //
        tp28xx_byte_write(chip, 0xF7, 0x10); //
        tp28xx_byte_write(chip, 0xF8, 0x10); //
        tp28xx_byte_write(chip, 0xF9, 0x10); //
        tp28xx_byte_write(chip, 0x50, 0xB2); //
        tp28xx_byte_write(chip, 0x51, 0xB2); //
        tp28xx_byte_write(chip, 0x52, 0xB2); //
        tp28xx_byte_write(chip, 0x53, 0xB2); //
        tp28xx_byte_write(chip, 0xF3, 0x77);
        tp28xx_byte_write(chip, 0xF2, 0x77);
    }
    else if( DDR_1CH == output )
    {
        tp28xx_byte_write(chip, 0xFA, 0x88);
        tp28xx_byte_write(chip, 0xFB, 0x88);
        //tp28xx_byte_write(chip, 0x45, 0x54); //PLL 297M
        tp28xx_byte_write(chip, 0xF4, 0xa0); //output clock 148.5M
        tp28xx_byte_write(chip, 0xF6, 0x04);
        tp28xx_byte_write(chip, 0xF7, 0x15);
        tp28xx_byte_write(chip, 0xF8, 0x26);
        tp28xx_byte_write(chip, 0xF9, 0x37);
        tp28xx_byte_write(chip, 0x50, 0x00); //
        tp28xx_byte_write(chip, 0x51, 0x00); //
        tp28xx_byte_write(chip, 0x52, 0x00); //
        tp28xx_byte_write(chip, 0x53, 0x00); //
        tp28xx_byte_write(chip, 0xF3, 0x77);
        tp28xx_byte_write(chip, 0xF2, 0x77);
    }
}
static void TP2828_output(struct viu_i2c_mgr * chip)
{
    unsigned int tmp;
    tp28xx_byte_write(chip, 0xF5, 0x00);
    tp28xx_byte_write(chip, 0xF1, 0x14);
    tp28xx_byte_write(chip, 0x4D, 0x07);
    tp28xx_byte_write(chip, 0x4E, 0x05);
    tp28xx_byte_write(chip, 0x4f, 0x03);

    if( SDR_1CH == output )
    {
        tp28xx_byte_write(chip, 0xFA, 0x88);
        tp28xx_byte_write(chip, 0xFB, 0x88);
        //tp28xx_byte_write(chip, 0x45, 0x09); //PLL 148.5M
        tp28xx_byte_write(chip, 0xF4, 0x80); //output clock 148.5M
        tp28xx_byte_write(chip, 0xF6, 0x00);
        tp28xx_byte_write(chip, 0xF7, 0x11);
        tp28xx_byte_write(chip, 0xF8, 0x22);
        tp28xx_byte_write(chip, 0xF9, 0x33);
        tp28xx_byte_write(chip, 0x50, 0x00); //
        tp28xx_byte_write(chip, 0x51, 0x00); //
        tp28xx_byte_write(chip, 0x52, 0x00); //
        tp28xx_byte_write(chip, 0x53, 0x00); //
		
        tp28xx_byte_write(chip, 0xF3, 0x01);
        tp28xx_byte_write(chip, 0xF2, 0x03);
        if(TP2802_720P25V2 == fpsmode || TP2802_720P30V2 == fpsmode || TP2802_PAL == fpsmode || TP2802_NTSC == fpsmode )
        {
            tmp = tp28xx_byte_read(chip, 0xFA);
            tmp &= 0x88;
            tmp |= 0x11;
            tp28xx_byte_write(chip, 0xFA, tmp);
            tmp = tp28xx_byte_read(chip, 0xFB);
            tmp &= 0x88;
            tmp |= 0x11;
            tp28xx_byte_write(chip, 0xFB, tmp);
        }
        else if(FLAG_HALF_MODE == (fpsmode & FLAG_HALF_MODE) )
        {
            tmp = tp28xx_byte_read(chip, 0xFA);
            tmp &= 0x88;
            tmp |= 0x43;
            tp28xx_byte_write(chip, 0xFA, tmp);
            tmp = tp28xx_byte_read(chip, 0xFB);
            tmp &= 0x88;
            tmp |= 0x65;
            tp28xx_byte_write(chip, 0xFB, tmp);
        }
    }
    else if(SDR_2CH == output)
    {
        tp28xx_byte_write(chip, 0xFA, 0x88);
        tp28xx_byte_write(chip, 0xFB, 0x88);
        //tp28xx_byte_write(chip, 0x45, 0x09); //PLL 148.5M
        tp28xx_byte_write(chip, 0xF4, 0x80); //output clock 148.5M
        tp28xx_byte_write(chip, 0xF6, 0x10);
        tp28xx_byte_write(chip, 0xF7, 0x10);
        tp28xx_byte_write(chip, 0xF8, 0x23);
        tp28xx_byte_write(chip, 0xF9, 0x23);
        tp28xx_byte_write(chip, 0x50, 0x00); //
        tp28xx_byte_write(chip, 0x51, 0x00); //
        tp28xx_byte_write(chip, 0x52, 0x00); //
        tp28xx_byte_write(chip, 0x53, 0x00); //
        tp28xx_byte_write(chip, 0xF3, 0x00);
        tp28xx_byte_write(chip, 0xF2, 0x00);
    }
    else if(DDR_2CH == output)
    {
        tp28xx_byte_write(chip, 0xFA, 0x88);
        tp28xx_byte_write(chip, 0xFB, 0x88);
        tp28xx_byte_write(chip, 0x45, 0x09); //PLL 297M
        tp28xx_byte_write(chip, 0xF4, 0xa0); //output clock 148.5M
        tp28xx_byte_write(chip, 0xF6, 0x10); //
        tp28xx_byte_write(chip, 0xF7, 0x10); //
        tp28xx_byte_write(chip, 0xF8, 0x23); //
        tp28xx_byte_write(chip, 0xF9, 0x23); //
        tp28xx_byte_write(chip, 0x50, 0x00); //
        tp28xx_byte_write(chip, 0x51, 0x00); //
        tp28xx_byte_write(chip, 0x52, 0x00); //
        tp28xx_byte_write(chip, 0x53, 0x00); //
        tp28xx_byte_write(chip, 0xF3, 0x00);
        tp28xx_byte_write(chip, 0xF2, 0x00);

    }
    else if(DDR_4CH == output)
    {
        tp28xx_byte_write(chip, 0xFA, 0x88);
        tp28xx_byte_write(chip, 0xFB, 0x88);
        tp28xx_byte_write(chip, 0x45, 0x09); //PLL 297M
        tp28xx_byte_write(chip, 0xF4, 0xa0); //output clock 148.5M
        tp28xx_byte_write(chip, 0xF6, 0x10); //
        tp28xx_byte_write(chip, 0xF7, 0x10); //
        tp28xx_byte_write(chip, 0xF8, 0x10); //
        tp28xx_byte_write(chip, 0xF9, 0x10); //
        tp28xx_byte_write(chip, 0x50, 0xB2); //
        tp28xx_byte_write(chip, 0x51, 0xB2); //
        tp28xx_byte_write(chip, 0x52, 0xB2); //
        tp28xx_byte_write(chip, 0x53, 0xB2); //
        tp28xx_byte_write(chip, 0xF3, 0x00);
        tp28xx_byte_write(chip, 0xF2, 0x00);
    }
    else if( DDR_1CH == output )
    {
        tp28xx_byte_write(chip, 0xFA, 0x88);
        tp28xx_byte_write(chip, 0xFB, 0x88);
        tp28xx_byte_write(chip, 0x45, 0x09); //PLL 297M
        tp28xx_byte_write(chip, 0xF4, 0xa0); //output clock 148.5M
        tp28xx_byte_write(chip, 0xF6, 0x04);
        tp28xx_byte_write(chip, 0xF7, 0x15);
        tp28xx_byte_write(chip, 0xF8, 0x26);
        tp28xx_byte_write(chip, 0xF9, 0x37);
        tp28xx_byte_write(chip, 0x50, 0x00); //
        tp28xx_byte_write(chip, 0x51, 0x00); //
        tp28xx_byte_write(chip, 0x52, 0x00); //
        tp28xx_byte_write(chip, 0x53, 0x00); //
        tp28xx_byte_write(chip, 0xF3, 0x00);
        tp28xx_byte_write(chip, 0xF2, 0x00);
    }
}
static void TP2829_reset_default(struct viu_i2c_mgr * chip, unsigned char ch)
{
    unsigned int tmp;
    //tp28xx_byte_write(chip, 0x26, 0x04);
    tp28xx_byte_write(chip, 0x07, 0xc0);
    tp28xx_byte_write(chip, 0x0b, 0xc0);
    tp28xx_byte_write(chip, 0x21, 0x84);
    tp28xx_byte_write(chip, 0x38, 0x00);
    tp28xx_byte_write(chip, 0x39, 0x1C);
    tp28xx_byte_write(chip, 0x3a, 0x32);
    tp28xx_byte_write(chip, 0x3B, 0x26);

    tmp = tp28xx_byte_read(chip, 0x26);
    tmp &= 0xfe;
    tp28xx_byte_write(chip, 0x26, tmp);

    tmp = tp28xx_byte_read(chip, 0x06);
    tmp &= 0xfb;
    tp28xx_byte_write(chip, 0x06, tmp);
}
//////////////////////////////////////////////////////////////
static void TP2829_NTSC_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    //tp28xx_byte_write(chip, 0x07, 0xc0);
    tp28xx_byte_write(chip, 0x0b, 0xc0);
    tp28xx_byte_write(chip, 0x0c, 0x13);
    tp28xx_byte_write(chip, 0x0d, 0x50);

    tp28xx_byte_write(chip, 0x20, 0x40);
    tp28xx_byte_write(chip, 0x21, 0x84);
    tp28xx_byte_write(chip, 0x22, 0x36);
    tp28xx_byte_write(chip, 0x23, 0x3c);

    tp28xx_byte_write(chip, 0x25, 0xff);
    tp28xx_byte_write(chip, 0x26, 0x05);
    tp28xx_byte_write(chip, 0x27, 0x2d);
    tp28xx_byte_write(chip, 0x28, 0x00);

    tp28xx_byte_write(chip, 0x2b, 0x70);
    tp28xx_byte_write(chip, 0x2c, 0x2a);
    tp28xx_byte_write(chip, 0x2d, 0x68);
    tp28xx_byte_write(chip, 0x2e, 0x57);

    tp28xx_byte_write(chip, 0x30, 0x62);
    tp28xx_byte_write(chip, 0x31, 0xbb);
    tp28xx_byte_write(chip, 0x32, 0x96);
    tp28xx_byte_write(chip, 0x33, 0xc0);
    //tp28xx_byte_write(chip, 0x35, 0x25);
    tp28xx_byte_write(chip, 0x38, 0x00);
    tp28xx_byte_write(chip, 0x39, 0x04);
    tp28xx_byte_write(chip, 0x3a, 0x32);
    tp28xx_byte_write(chip, 0x3B, 0x26);

    tp28xx_byte_write(chip, 0x18, 0x12);

    tp28xx_byte_write(chip, 0x13, 0x00);
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp &= 0x9f;
    tp28xx_byte_write(chip, 0x14, tmp);
}
static void TP2829_PAL_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    //tp28xx_byte_write(chip, 0x07, 0xc0);
    tp28xx_byte_write(chip, 0x0b, 0xc0);
    tp28xx_byte_write(chip, 0x0c, 0x13);
    tp28xx_byte_write(chip, 0x0d, 0x51);

    tp28xx_byte_write(chip, 0x20, 0x48);
    tp28xx_byte_write(chip, 0x21, 0x84);
    tp28xx_byte_write(chip, 0x22, 0x37);
    tp28xx_byte_write(chip, 0x23, 0x3f);

    tp28xx_byte_write(chip, 0x25, 0xff);
    tp28xx_byte_write(chip, 0x26, 0x05);
    tp28xx_byte_write(chip, 0x27, 0x2d);
    tp28xx_byte_write(chip, 0x28, 0x00);

    tp28xx_byte_write(chip, 0x2b, 0x70);
    tp28xx_byte_write(chip, 0x2c, 0x2a);
    tp28xx_byte_write(chip, 0x2d, 0x64);
    tp28xx_byte_write(chip, 0x2e, 0x56);

    tp28xx_byte_write(chip, 0x30, 0x7a);
    tp28xx_byte_write(chip, 0x31, 0x4a);
    tp28xx_byte_write(chip, 0x32, 0x4d);
    tp28xx_byte_write(chip, 0x33, 0xf0);
    //tp28xx_byte_write(chip, 0x35, 0x25);
    tp28xx_byte_write(chip, 0x38, 0x00);
    tp28xx_byte_write(chip, 0x39, 0x04);
    tp28xx_byte_write(chip, 0x3a, 0x32);
    tp28xx_byte_write(chip, 0x3B, 0x26);

    tp28xx_byte_write(chip, 0x18, 0x17);

    tp28xx_byte_write(chip, 0x13, 0x00);
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp &= 0x9f;
    tp28xx_byte_write(chip, 0x14, tmp);
}
static void TP2829_V1_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    //tp28xx_byte_write(chip, 0x07, 0xc0);
    tp28xx_byte_write(chip, 0x0b, 0xc0);
    tp28xx_byte_write(chip, 0x0c, 0x03);
    tp28xx_byte_write(chip, 0x0d, 0x50);

    tp28xx_byte_write(chip, 0x20, 0x30);
    tp28xx_byte_write(chip, 0x21, 0x84);
    tp28xx_byte_write(chip, 0x22, 0x36);
    tp28xx_byte_write(chip, 0x23, 0x3c);

    tp28xx_byte_write(chip, 0x25, 0xff);
    tp28xx_byte_write(chip, 0x26, 0x05);
    tp28xx_byte_write(chip, 0x27, 0x2d);
    tp28xx_byte_write(chip, 0x28, 0x00);

    tp28xx_byte_write(chip, 0x2b, 0x60);
    tp28xx_byte_write(chip, 0x2c, 0x0a);
    tp28xx_byte_write(chip, 0x2d, 0x30);
    tp28xx_byte_write(chip, 0x2e, 0x70);

    tp28xx_byte_write(chip, 0x30, 0x48);
    tp28xx_byte_write(chip, 0x31, 0xbb);
    tp28xx_byte_write(chip, 0x32, 0x2e);
    tp28xx_byte_write(chip, 0x33, 0x90);
    //tp28xx_byte_write(chip, 0x35, 0x05);
    tp28xx_byte_write(chip, 0x38, 0x00);
    tp28xx_byte_write(chip, 0x39, 0x1c);
    tp28xx_byte_write(chip, 0x3a, 0x32);
    tp28xx_byte_write(chip, 0x3B, 0x26);

    tp28xx_byte_write(chip, 0x13, 0x00);
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp &= 0x9f;
    tp28xx_byte_write(chip, 0x14, tmp);
}
static void TP2829_V2_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    //tp28xx_byte_write(chip, 0x07, 0xc0);
    tp28xx_byte_write(chip, 0x0b, 0xc0);
    tp28xx_byte_write(chip, 0x0c, 0x13);
    tp28xx_byte_write(chip, 0x0d, 0x50);

    tp28xx_byte_write(chip, 0x20, 0x30);
    tp28xx_byte_write(chip, 0x21, 0x84);
    tp28xx_byte_write(chip, 0x22, 0x36);
    tp28xx_byte_write(chip, 0x23, 0x3c);

    tp28xx_byte_write(chip, 0x25, 0xff);
    tp28xx_byte_write(chip, 0x26, 0x05);
    tp28xx_byte_write(chip, 0x27, 0x2d);
    tp28xx_byte_write(chip, 0x28, 0x00);

    tp28xx_byte_write(chip, 0x2b, 0x60);
    tp28xx_byte_write(chip, 0x2c, 0x0a);
    tp28xx_byte_write(chip, 0x2d, 0x30);
    tp28xx_byte_write(chip, 0x2e, 0x70);

    tp28xx_byte_write(chip, 0x30, 0x48);
    tp28xx_byte_write(chip, 0x31, 0xbb);
    tp28xx_byte_write(chip, 0x32, 0x2e);
    tp28xx_byte_write(chip, 0x33, 0x90);
    //tp28xx_byte_write(chip, 0x35, 0x25);
    tp28xx_byte_write(chip, 0x38, 0x00);
    tp28xx_byte_write(chip, 0x39, 0x18);
    tp28xx_byte_write(chip, 0x3a, 0x32);
    tp28xx_byte_write(chip, 0x3B, 0x26);

    tp28xx_byte_write(chip, 0x13, 0x00);
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp &= 0x9f;
    tp28xx_byte_write(chip, 0x14, tmp);
}

/////HDA QHD30
static void TP2829_AQHDP30_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
#if 0
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp |= 0x40;
    tp28xx_byte_write(chip, 0x14, tmp);
#else
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp &= 0x9f;
    tp28xx_byte_write(chip, 0x14, tmp);
    tmp = tp28xx_byte_read(chip, 0x1c);
    tmp |= 0x80;
    tp28xx_byte_write(chip, 0x1c, tmp);
    tp28xx_byte_write(chip, 0x0d, 0x70);
#endif
    tp28xx_byte_write(chip, 0x13, 0x00);
    tp28xx_byte_write(chip, 0x15, 0x23);
    tp28xx_byte_write(chip, 0x16, 0x16);
    tp28xx_byte_write(chip, 0x18, 0x32);

    tp28xx_byte_write(chip, 0x20, 0x80);
    tp28xx_byte_write(chip, 0x21, 0x86);
    tp28xx_byte_write(chip, 0x22, 0x36);

    tp28xx_byte_write(chip, 0x25, 0xff);
    tp28xx_byte_write(chip, 0x26, 0x05);
    tp28xx_byte_write(chip, 0x27, 0xad);

    tp28xx_byte_write(chip, 0x2b, 0x60);
    tp28xx_byte_write(chip, 0x2d, 0xa0);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0x48);
    tp28xx_byte_write(chip, 0x31, 0x6a);
    tp28xx_byte_write(chip, 0x32, 0xbe);
    tp28xx_byte_write(chip, 0x33, 0x80);
    //tp28xx_byte_write(chip, 0x35, 0x15);
    tp28xx_byte_write(chip, 0x39, 0x40);
}

/////HDA QHD25
static void TP2829_AQHDP25_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
#if 0
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp |= 0x40;
    tp28xx_byte_write(chip, 0x14, tmp);
#else
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp &= 0x9f;
    tp28xx_byte_write(chip, 0x14, tmp);
    tmp = tp28xx_byte_read(chip, 0x1c);
    tmp |= 0x80;
    tp28xx_byte_write(chip, 0x1c, tmp);
    tp28xx_byte_write(chip, 0x0d, 0x70);
#endif

    tp28xx_byte_write(chip, 0x13, 0x00);
    tp28xx_byte_write(chip, 0x15, 0x23);
    tp28xx_byte_write(chip, 0x16, 0x16);
    tp28xx_byte_write(chip, 0x18, 0x32);

    tp28xx_byte_write(chip, 0x20, 0x80);
    tp28xx_byte_write(chip, 0x21, 0x86);
    tp28xx_byte_write(chip, 0x22, 0x36);

    tp28xx_byte_write(chip, 0x25, 0xff);
    tp28xx_byte_write(chip, 0x26, 0x05);
    tp28xx_byte_write(chip, 0x27, 0xad);

    tp28xx_byte_write(chip, 0x2b, 0x60);
    tp28xx_byte_write(chip, 0x2d, 0xa0);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0x48);
    tp28xx_byte_write(chip, 0x31, 0x6f);
    tp28xx_byte_write(chip, 0x32, 0xb5);
    tp28xx_byte_write(chip, 0x33, 0x80);
    //tp28xx_byte_write(chip, 0x35, 0x15);
    tp28xx_byte_write(chip, 0x39, 0x40);
}

/////HDA QXGA30
static void TP2829_AQXGAP30_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp |= 0x40;
    tp28xx_byte_write(chip, 0x14, tmp);

    tp28xx_byte_write(chip, 0x13, 0x00);

    //tp28xx_byte_write(chip, 0x07, 0xc0);
    tp28xx_byte_write(chip, 0x0b, 0xc0);
    tp28xx_byte_write(chip, 0x0c, 0x03);
    tp28xx_byte_write(chip, 0x0d, 0x50);

    tp28xx_byte_write(chip, 0x20, 0x90);
    tp28xx_byte_write(chip, 0x21, 0x86);
    tp28xx_byte_write(chip, 0x22, 0x36);
    tp28xx_byte_write(chip, 0x23, 0x3c);

    tp28xx_byte_write(chip, 0x25, 0xff);
    tp28xx_byte_write(chip, 0x26, 0x01);
    tp28xx_byte_write(chip, 0x27, 0xad);
    tp28xx_byte_write(chip, 0x28, 0x00);

    tp28xx_byte_write(chip, 0x2b, 0x60);
    tp28xx_byte_write(chip, 0x2c, 0x0a);
    tp28xx_byte_write(chip, 0x2d, 0xa0);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0x48);
    tp28xx_byte_write(chip, 0x31, 0x68);
    tp28xx_byte_write(chip, 0x32, 0xbe);
    tp28xx_byte_write(chip, 0x33, 0x80);

    tp28xx_byte_write(chip, 0x38, 0x40);
    tp28xx_byte_write(chip, 0x39, 0x40);
    tp28xx_byte_write(chip, 0x3a, 0x12);
    tp28xx_byte_write(chip, 0x3b, 0x26);
}

/////HDA QXGA25
static void TP2829_AQXGAP25_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp |= 0x60;
    tp28xx_byte_write(chip, 0x14, tmp);
    tp28xx_byte_write(chip, 0x13, 0x00);

    //tp28xx_byte_write(chip, 0x07, 0xc0);
    tp28xx_byte_write(chip, 0x0b, 0xc0);
    tp28xx_byte_write(chip, 0x0c, 0x03);
    tp28xx_byte_write(chip, 0x0d, 0x50);

    tp28xx_byte_write(chip, 0x20, 0x90);
    tp28xx_byte_write(chip, 0x21, 0x86);
    tp28xx_byte_write(chip, 0x22, 0x36);
    tp28xx_byte_write(chip, 0x23, 0x3c);

    tp28xx_byte_write(chip, 0x25, 0xff);
    tp28xx_byte_write(chip, 0x26, 0x01);
    tp28xx_byte_write(chip, 0x27, 0xad);
    tp28xx_byte_write(chip, 0x28, 0x00);

    tp28xx_byte_write(chip, 0x2b, 0x60);
    tp28xx_byte_write(chip, 0x2c, 0x0a);
    tp28xx_byte_write(chip, 0x2d, 0xa0);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0x48);
    tp28xx_byte_write(chip, 0x31, 0x6c);
    tp28xx_byte_write(chip, 0x32, 0xbe);
    tp28xx_byte_write(chip, 0x33, 0x80);

    tp28xx_byte_write(chip, 0x38, 0x40);
    tp28xx_byte_write(chip, 0x39, 0x40);
    tp28xx_byte_write(chip, 0x3a, 0x12);
    tp28xx_byte_write(chip, 0x3b, 0x26);
}


/////HDC QHD30
static void TP2829_CQHDP30_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp &= 0x9f;
    tp28xx_byte_write(chip, 0x14, tmp);

    tp28xx_byte_write(chip, 0x13, 0x40);
    tp28xx_byte_write(chip, 0x15, 0x13);
    tp28xx_byte_write(chip, 0x16, 0xfa);
    tp28xx_byte_write(chip, 0x18, 0x38);
    tp28xx_byte_write(chip, 0x1c, 0x0c);
    tp28xx_byte_write(chip, 0x1d, 0x80);

    tp28xx_byte_write(chip, 0x20, 0x50);
    tp28xx_byte_write(chip, 0x21, 0x86);
    tp28xx_byte_write(chip, 0x22, 0x38);

    tp28xx_byte_write(chip, 0x26, 0x05);
    tp28xx_byte_write(chip, 0x27, 0xda);

    tp28xx_byte_write(chip, 0x2d, 0x6c);
    tp28xx_byte_write(chip, 0x2e, 0x50);

    tp28xx_byte_write(chip, 0x30, 0x75);
    tp28xx_byte_write(chip, 0x31, 0x39);
    tp28xx_byte_write(chip, 0x32, 0xc0);
    tp28xx_byte_write(chip, 0x33, 0x31);

    tp28xx_byte_write(chip, 0x39, 0x48);
}

/////HDC QHD25
static void TP2829_CQHDP25_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp &= 0x9f;
    tp28xx_byte_write(chip, 0x14, tmp);

    tp28xx_byte_write(chip, 0x13, 0x40);
    tp28xx_byte_write(chip, 0x15, 0x13);
    tp28xx_byte_write(chip, 0x16, 0xd8);
    tp28xx_byte_write(chip, 0x18, 0x30);
    tp28xx_byte_write(chip, 0x1c, 0x0c);
    tp28xx_byte_write(chip, 0x1d, 0x80);

    tp28xx_byte_write(chip, 0x20, 0x50);
    tp28xx_byte_write(chip, 0x21, 0x86);
    tp28xx_byte_write(chip, 0x22, 0x38);

    tp28xx_byte_write(chip, 0x26, 0x05);
    tp28xx_byte_write(chip, 0x27, 0xda);

    tp28xx_byte_write(chip, 0x2d, 0x6c);
    tp28xx_byte_write(chip, 0x2e, 0x50);

    tp28xx_byte_write(chip, 0x30, 0x75);
    tp28xx_byte_write(chip, 0x31, 0x39);
    tp28xx_byte_write(chip, 0x32, 0xc0);
    tp28xx_byte_write(chip, 0x33, 0x3b);

    tp28xx_byte_write(chip, 0x39, 0x48);
}

///////HDA QHD15
static void TP2829_AQHDP15_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp |= 0x40;
    tp28xx_byte_write(chip, 0x14, tmp);
    tp28xx_byte_write(chip, 0x13, 0x00);

    tp28xx_byte_write(chip, 0x20, 0x38);
    tp28xx_byte_write(chip, 0x21, 0x46);

    tp28xx_byte_write(chip, 0x25, 0xfe);
    tp28xx_byte_write(chip, 0x26, 0x01);

    tp28xx_byte_write(chip, 0x2d, 0x44);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0x29);
    tp28xx_byte_write(chip, 0x31, 0x68);
    tp28xx_byte_write(chip, 0x32, 0x78);
    tp28xx_byte_write(chip, 0x33, 0x10);

    tp28xx_byte_write(chip, 0x38, 0x40);
    tp28xx_byte_write(chip, 0x39, 0x40);
    tp28xx_byte_write(chip, 0x3a, 0x12);
}

/////HDA QXGA18
static void TP2829_AQXGAP18_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp |= 0x40;
    tp28xx_byte_write(chip, 0x14, tmp);
    tp28xx_byte_write(chip, 0x13, 0x00);

    tp28xx_byte_write(chip, 0x15, 0x13);
    tp28xx_byte_write(chip, 0x16, 0x10);
    tp28xx_byte_write(chip, 0x18, 0x68);

    tp28xx_byte_write(chip, 0x20, 0x48);
    tp28xx_byte_write(chip, 0x21, 0x46);
    tp28xx_byte_write(chip, 0x25, 0xfe);
    tp28xx_byte_write(chip, 0x26, 0x05);

    tp28xx_byte_write(chip, 0x2b, 0x60);
    tp28xx_byte_write(chip, 0x2d, 0x52);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0x29);
    tp28xx_byte_write(chip, 0x31, 0x65);
    tp28xx_byte_write(chip, 0x32, 0x2b);
    tp28xx_byte_write(chip, 0x33, 0xd0);

    tp28xx_byte_write(chip, 0x38, 0x40);
    tp28xx_byte_write(chip, 0x39, 0x40);
    tp28xx_byte_write(chip, 0x3a, 0x12);
}

/////TVI QHD30/QHD25
static void TP2829_QHDP30_25_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;

    tp28xx_byte_write(chip, 0x13, 0x00);
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp &= 0x9f;
    tp28xx_byte_write(chip, 0x14, tmp);

    //tp28xx_byte_write(chip, 0x07, 0xc0);
    tp28xx_byte_write(chip, 0x0b, 0xc0);
    tp28xx_byte_write(chip, 0x0c, 0x03);
    tp28xx_byte_write(chip, 0x0d, 0x50);

    tp28xx_byte_write(chip, 0x15, 0x23);
    tp28xx_byte_write(chip, 0x16, 0x1b);
    tp28xx_byte_write(chip, 0x18, 0x38);

    tp28xx_byte_write(chip, 0x20, 0x50);
    tp28xx_byte_write(chip, 0x21, 0x84);
    tp28xx_byte_write(chip, 0x22, 0x36);
    tp28xx_byte_write(chip, 0x23, 0x3c);

    tp28xx_byte_write(chip, 0x25, 0xff);
    tp28xx_byte_write(chip, 0x26, 0x05);
    tp28xx_byte_write(chip, 0x27, 0xad);
    tp28xx_byte_write(chip, 0x28, 0x00);

    tp28xx_byte_write(chip, 0x2b, 0x60);
    tp28xx_byte_write(chip, 0x2c, 0x0a);
    tp28xx_byte_write(chip, 0x2d, 0x58);
    tp28xx_byte_write(chip, 0x2e, 0x70);

    tp28xx_byte_write(chip, 0x30, 0x74);
    tp28xx_byte_write(chip, 0x31, 0x58);
    tp28xx_byte_write(chip, 0x32, 0x9f);
    tp28xx_byte_write(chip, 0x33, 0x60);

    //tp28xx_byte_write(chip, 0x35, 0x05);
    tp28xx_byte_write(chip, 0x38, 0x40);
    tp28xx_byte_write(chip, 0x39, 0x48);
    tp28xx_byte_write(chip, 0x3a, 0x12);
    tp28xx_byte_write(chip, 0x3b, 0x26);
}

/////TVI 5M20
static void TP2829_5MP20_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    //tp28xx_byte_write(chip, 0x07, 0xc0);
    tp28xx_byte_write(chip, 0x0b, 0xc0);
    tp28xx_byte_write(chip, 0x0c, 0x03);
    tp28xx_byte_write(chip, 0x0d, 0x50);

    tp28xx_byte_write(chip, 0x20, 0x50);
    tp28xx_byte_write(chip, 0x21, 0x84);
    tp28xx_byte_write(chip, 0x22, 0x36);
    tp28xx_byte_write(chip, 0x23, 0x3c);

    tp28xx_byte_write(chip, 0x25, 0xff);
    tp28xx_byte_write(chip, 0x26, 0x05);
    tp28xx_byte_write(chip, 0x27, 0xad);
    tp28xx_byte_write(chip, 0x28, 0x00);

    tp28xx_byte_write(chip, 0x2b, 0x60);
    tp28xx_byte_write(chip, 0x2c, 0x0a);
    tp28xx_byte_write(chip, 0x2d, 0x54);
    tp28xx_byte_write(chip, 0x2e, 0x70);

    tp28xx_byte_write(chip, 0x30, 0x74);
    tp28xx_byte_write(chip, 0x31, 0xa7);
    tp28xx_byte_write(chip, 0x32, 0x18);
    tp28xx_byte_write(chip, 0x33, 0x50);

    //tp28xx_byte_write(chip, 0x35, 0x05);
    tp28xx_byte_write(chip, 0x38, 0x40);
    tp28xx_byte_write(chip, 0x39, 0x48);
    tp28xx_byte_write(chip, 0x3a, 0x12);
    tp28xx_byte_write(chip, 0x3b, 0x26);

    tp28xx_byte_write(chip, 0x13, 0x00);
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp &= 0x9f;
    tp28xx_byte_write(chip, 0x14, tmp);
}

/////HDA 5M20
static void TP2829_A5MP20_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
#if 0
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp |= 0x40;
    tp28xx_byte_write(chip, 0x14, tmp);
#else
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp &= 0x9f;
    tp28xx_byte_write(chip, 0x14, tmp);
    tmp = tp28xx_byte_read(chip, 0x1c);
    tmp |= 0x80;
    tp28xx_byte_write(chip, 0x1c, tmp);
    tp28xx_byte_write(chip, 0x0d, 0x70);
#endif
    tp28xx_byte_write(chip, 0x20, 0x80);
    tp28xx_byte_write(chip, 0x21, 0x86);
    tp28xx_byte_write(chip, 0x22, 0x36);

    tp28xx_byte_write(chip, 0x25, 0xff);
    tp28xx_byte_write(chip, 0x26, 0x05);
    tp28xx_byte_write(chip, 0x27, 0xad);

    tp28xx_byte_write(chip, 0x2b, 0x60);
    tp28xx_byte_write(chip, 0x2d, 0xA0);
    tp28xx_byte_write(chip, 0x2e, 0x70);

    tp28xx_byte_write(chip, 0x30, 0x48);
    tp28xx_byte_write(chip, 0x31, 0x77);
    tp28xx_byte_write(chip, 0x32, 0x0e);
    tp28xx_byte_write(chip, 0x33, 0xa0);
    tp28xx_byte_write(chip, 0x39, 0x48);
}

/////TVI 8M15
static void TP2829_8MP15_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    //tp28xx_byte_write(chip, 0x07, 0xc0);
    tp28xx_byte_write(chip, 0x0b, 0xc0);
    tp28xx_byte_write(chip, 0x0c, 0x03);
    tp28xx_byte_write(chip, 0x0d, 0x50);

    tp28xx_byte_write(chip, 0x20, 0x60);
    tp28xx_byte_write(chip, 0x21, 0x84);
    tp28xx_byte_write(chip, 0x22, 0x36);
    tp28xx_byte_write(chip, 0x23, 0x3c);

    tp28xx_byte_write(chip, 0x25, 0xff);
    tp28xx_byte_write(chip, 0x26, 0x05);
    tp28xx_byte_write(chip, 0x27, 0xad);
    tp28xx_byte_write(chip, 0x28, 0x00);

    tp28xx_byte_write(chip, 0x2b, 0x60);
    tp28xx_byte_write(chip, 0x2c, 0x0a);
    tp28xx_byte_write(chip, 0x2d, 0x58);
    tp28xx_byte_write(chip, 0x2e, 0x70);

    tp28xx_byte_write(chip, 0x30, 0x74);
    tp28xx_byte_write(chip, 0x31, 0x59);
    tp28xx_byte_write(chip, 0x32, 0xbd);
    tp28xx_byte_write(chip, 0x33, 0x60);

    //tp28xx_byte_write(chip, 0x35, 0x05);
    tp28xx_byte_write(chip, 0x38, 0x40);
    tp28xx_byte_write(chip, 0x39, 0x48);
    tp28xx_byte_write(chip, 0x3a, 0x12);
    tp28xx_byte_write(chip, 0x3b, 0x26);

    tp28xx_byte_write(chip, 0x13, 0x00);
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp &= 0x9f;
    tp28xx_byte_write(chip, 0x14, tmp);
}
///////HDA 5M12.5
static void TP2829_A5MP12_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp |= 0x40;
    tp28xx_byte_write(chip, 0x14, tmp);
    tp28xx_byte_write(chip, 0x13, 0x00);

    tp28xx_byte_write(chip, 0x20, 0x38);
    tp28xx_byte_write(chip, 0x21, 0x46);

    tp28xx_byte_write(chip, 0x25, 0xfe);
    tp28xx_byte_write(chip, 0x26, 0x01);

    tp28xx_byte_write(chip, 0x2d, 0x44);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0x29);
    tp28xx_byte_write(chip, 0x31, 0x68);
    tp28xx_byte_write(chip, 0x32, 0x72);
    tp28xx_byte_write(chip, 0x33, 0xb0);

    tp28xx_byte_write(chip, 0x16, 0x10);
    tp28xx_byte_write(chip, 0x18, 0x1a);
    tp28xx_byte_write(chip, 0x1d, 0xb8);
    tp28xx_byte_write(chip, 0x36, 0xbc);

    tp28xx_byte_write(chip, 0x38, 0x40);
    tp28xx_byte_write(chip, 0x39, 0x40);
    tp28xx_byte_write(chip, 0x3a, 0x12);
}
///////////////////////////////////////////////////////////////////
static void TP2829_A720P30_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    tmp = tp28xx_byte_read(chip, 0x02);
    tmp |= 0x04;
    tp28xx_byte_write(chip, 0x02, tmp);

    tp28xx_byte_write(chip, 0x0d, 0x70);

    tp28xx_byte_write(chip, 0x20, 0x40);
    tp28xx_byte_write(chip, 0x21, 0x46);

    tp28xx_byte_write(chip, 0x25, 0xfe);
    tp28xx_byte_write(chip, 0x26, 0x01);

    tp28xx_byte_write(chip, 0x2c, 0x3a);
    tp28xx_byte_write(chip, 0x2d, 0x5a);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0x9d);
    tp28xx_byte_write(chip, 0x31, 0xca);
    tp28xx_byte_write(chip, 0x32, 0x01);
    tp28xx_byte_write(chip, 0x33, 0xd0);
}
static void TP2829_A720P25_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    tmp = tp28xx_byte_read(chip, 0x02);
    tmp |= 0x04;
    tp28xx_byte_write(chip, 0x02, tmp);

    tp28xx_byte_write(chip, 0x0d, 0x71);

    tp28xx_byte_write(chip, 0x20, 0x40);
    tp28xx_byte_write(chip, 0x21, 0x46);

    tp28xx_byte_write(chip, 0x25, 0xfe);
    tp28xx_byte_write(chip, 0x26, 0x01);

    tp28xx_byte_write(chip, 0x2c, 0x3a);
    tp28xx_byte_write(chip, 0x2d, 0x5a);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0x9e);
    tp28xx_byte_write(chip, 0x31, 0x20);
    tp28xx_byte_write(chip, 0x32, 0x10);
    tp28xx_byte_write(chip, 0x33, 0x90);
}
static void TP2829_A1080P30_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    tmp = tp28xx_byte_read(chip, 0x02);
    tmp |= 0x04;
    tp28xx_byte_write(chip, 0x02, tmp);

    tp28xx_byte_write(chip, 0x15, 0x01);
    tp28xx_byte_write(chip, 0x16, 0xf0);

    tp28xx_byte_write(chip, 0x0d, 0x72);

    tp28xx_byte_write(chip, 0x20, 0x38);
    tp28xx_byte_write(chip, 0x21, 0x46);

    tp28xx_byte_write(chip, 0x25, 0xfe);
    tp28xx_byte_write(chip, 0x26, 0x0d);

    tp28xx_byte_write(chip, 0x2c, 0x3a);
    tp28xx_byte_write(chip, 0x2d, 0x54);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0xa5);
    tp28xx_byte_write(chip, 0x31, 0x95);
    tp28xx_byte_write(chip, 0x32, 0xe0);
    tp28xx_byte_write(chip, 0x33, 0x60);
}
static void TP2829_A1080P25_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    tmp = tp28xx_byte_read(chip, 0x02);
    tmp |= 0x04;
    tp28xx_byte_write(chip, 0x02, tmp);

    tp28xx_byte_write(chip, 0x15, 0x01);
    tp28xx_byte_write(chip, 0x16, 0xf0);

    tp28xx_byte_write(chip, 0x0d, 0x73);

    tp28xx_byte_write(chip, 0x20, 0x3c);
    tp28xx_byte_write(chip, 0x21, 0x46);

    tp28xx_byte_write(chip, 0x25, 0xfe);
    tp28xx_byte_write(chip, 0x26, 0x0d);

    tp28xx_byte_write(chip, 0x2c, 0x3a);
    tp28xx_byte_write(chip, 0x2d, 0x54);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0xa5);
    tp28xx_byte_write(chip, 0x31, 0x86);
    tp28xx_byte_write(chip, 0x32, 0xfb);
    tp28xx_byte_write(chip, 0x33, 0x60);
}
static void TP2829_1080P60_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;

    //tp28xx_byte_write(chip, 0x07, 0xc0);
    tp28xx_byte_write(chip, 0x0b, 0xc0);
    tp28xx_byte_write(chip, 0x0c, 0x03);
    tp28xx_byte_write(chip, 0x0d, 0x50);

    tp28xx_byte_write(chip, 0x15, 0x03);
    tp28xx_byte_write(chip, 0x16, 0xf0);
    tp28xx_byte_write(chip, 0x17, 0x80);
    tp28xx_byte_write(chip, 0x18, 0x12);
    tp28xx_byte_write(chip, 0x19, 0x38);
    tp28xx_byte_write(chip, 0x1a, 0x47);
    tp28xx_byte_write(chip, 0x1c, 0x08);
    tp28xx_byte_write(chip, 0x1d, 0x96);

    tp28xx_byte_write(chip, 0x20, 0x50);
    tp28xx_byte_write(chip, 0x21, 0x84);
    tp28xx_byte_write(chip, 0x22, 0x36);
    tp28xx_byte_write(chip, 0x23, 0x3c);

    tp28xx_byte_write(chip, 0x25, 0xff);
    tp28xx_byte_write(chip, 0x26, 0x05);
    tp28xx_byte_write(chip, 0x27, 0xad);
    tp28xx_byte_write(chip, 0x28, 0x00);

    tp28xx_byte_write(chip, 0x2b, 0x60);
    tp28xx_byte_write(chip, 0x2c, 0x0a);
    tp28xx_byte_write(chip, 0x2d, 0x40);
    tp28xx_byte_write(chip, 0x2e, 0x70);

    tp28xx_byte_write(chip, 0x30, 0x74);
    tp28xx_byte_write(chip, 0x31, 0x9b);
    tp28xx_byte_write(chip, 0x32, 0xa5);
    tp28xx_byte_write(chip, 0x33, 0xe0);

    //tp28xx_byte_write(chip, 0x35, 0x05);
    tp28xx_byte_write(chip, 0x38, 0x40);
    tp28xx_byte_write(chip, 0x39, 0x48);
    tp28xx_byte_write(chip, 0x3a, 0x12);
    tp28xx_byte_write(chip, 0x3b, 0x26);

    tp28xx_byte_write(chip, 0x13, 0x00);
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp &= 0x9f;
    tp28xx_byte_write(chip, 0x14, tmp);
}
//HDC 8M15
static void TP2829_C8MP15_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp &= 0x9f;
    tp28xx_byte_write(chip, 0x14, tmp);

    tp28xx_byte_write(chip, 0x13, 0x40);

    tp28xx_byte_write(chip, 0x20, 0x50);
    tp28xx_byte_write(chip, 0x21, 0x86);
    tp28xx_byte_write(chip, 0x22, 0x38);

    tp28xx_byte_write(chip, 0x26, 0x05);
    tp28xx_byte_write(chip, 0x27, 0xda);

    tp28xx_byte_write(chip, 0x2d, 0x84);
    tp28xx_byte_write(chip, 0x2e, 0x50);

    tp28xx_byte_write(chip, 0x30, 0x75);
    tp28xx_byte_write(chip, 0x31, 0x39);
    tp28xx_byte_write(chip, 0x32, 0xc0);
    tp28xx_byte_write(chip, 0x33, 0x31);

    tp28xx_byte_write(chip, 0x39, 0x48);
}

/////HDC 8M12
static void TP2829_C8MP12_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    tp28xx_byte_write(chip, 0x0c, 0x03);
    tp28xx_byte_write(chip, 0x0d, 0x50);

    tmp = tp28xx_byte_read(chip, 0x14);
    tmp &= 0x9f;
    tp28xx_byte_write(chip, 0x14, tmp);

    tp28xx_byte_write(chip, 0x13, 0x40);
    tp28xx_byte_write(chip, 0x15, 0x23);
    tp28xx_byte_write(chip, 0x16, 0xf8);
    tp28xx_byte_write(chip, 0x18, 0x50);

    tp28xx_byte_write(chip, 0x20, 0x68);
    tp28xx_byte_write(chip, 0x21, 0x84);
    tp28xx_byte_write(chip, 0x22, 0x36);
    tp28xx_byte_write(chip, 0x22, 0x3c);

    tp28xx_byte_write(chip, 0x25, 0xff);
    tp28xx_byte_write(chip, 0x26, 0x05);
    tp28xx_byte_write(chip, 0x27, 0xda);
    tp28xx_byte_write(chip, 0x28, 0x00);

    tp28xx_byte_write(chip, 0x2b, 0x60);
    tp28xx_byte_write(chip, 0x2c, 0x0a);
    tp28xx_byte_write(chip, 0x2d, 0x84);
    tp28xx_byte_write(chip, 0x2e, 0x50);

    tp28xx_byte_write(chip, 0x30, 0x75);
    tp28xx_byte_write(chip, 0x31, 0x39);
    tp28xx_byte_write(chip, 0x32, 0xc0);
    tp28xx_byte_write(chip, 0x33, 0x32);

    tp28xx_byte_write(chip, 0x38, 0x40);
    tp28xx_byte_write(chip, 0x39, 0x48);
    tp28xx_byte_write(chip, 0x3a, 0x12);
    tp28xx_byte_write(chip, 0x3b, 0x26);
}
/////HDA 8M15
static void TP2829_A8MP15_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;
    tmp = tp28xx_byte_read(chip, 0x14);
    tmp |= 0x40;
    tp28xx_byte_write(chip, 0x14, tmp);

    tp28xx_byte_write(chip, 0x13, 0x00);
    tp28xx_byte_write(chip, 0x15, 0x13);
    tp28xx_byte_write(chip, 0x16, 0x74);
    //tp28xx_byte_write(chip, 0x18, 0x32);

    tp28xx_byte_write(chip, 0x20, 0x50);
    //tp28xx_byte_write(chip, 0x21, 0x86);
    //tp28xx_byte_write(chip, 0x22, 0x36);

    //tp28xx_byte_write(chip, 0x25, 0xff);
    tp28xx_byte_write(chip, 0x26, 0x05);
    tp28xx_byte_write(chip, 0x27, 0xad);

    tp28xx_byte_write(chip, 0x2b, 0x60);
    tp28xx_byte_write(chip, 0x2d, 0x58);
    tp28xx_byte_write(chip, 0x2e, 0x48);

    tp28xx_byte_write(chip, 0x30, 0x48);
    tp28xx_byte_write(chip, 0x31, 0x68);
    tp28xx_byte_write(chip, 0x32, 0x43);
    tp28xx_byte_write(chip, 0x33, 0x00);
    //tp28xx_byte_write(chip, 0x35, 0x15);
    tp28xx_byte_write(chip, 0x39, 0x40);
}
static void tp282x_SYSCLK_V2(struct viu_i2c_mgr * chip, unsigned char ch)
{
    unsigned char tmp, i;


    if(SDR_2CH == output || DDR_4CH == output)
    {

    }
    else if(DDR_2CH == output )
    {
        if(  TP2828 == id )
        {
            tmp = tp28xx_byte_read(chip,0x46);
            tmp |= TP2826_DDR2CH_MUX[ch];
            tp28xx_byte_write(chip, 0x46, tmp);
                tmp = tp28xx_byte_read(chip,0x47);
                tmp |= TP2826_DDR2CH_MUX[ch];
                tp28xx_byte_write(chip, 0x47, tmp);
                tmp = tp28xx_byte_read(chip,0x49);
                tmp |= TP2826_DDR2CH_MUX[ch];
                tp28xx_byte_write(chip, 0x49, tmp);
/*
            tmp = tp28xx_byte_read(chip,0x46);
            tmp |= SYS_MODE[ch];
            tp28xx_byte_write(chip, 0x46, tmp);

            if(CH_1 == ch || CH_2 == ch)
            {
                tmp = tp28xx_byte_read(chip,0x47);
                tmp |= SYS_MODE[ch];
                tp28xx_byte_write(chip, 0x47, tmp);
            }
            else if(CH_3 == ch || CH_4 == ch)
            {
                tmp = tp28xx_byte_read(chip,0x49);
                tmp |= SYS_MODE[ch];
                tp28xx_byte_write(chip, 0x49, tmp);
            }
            else //ch_all
            {
                tp28xx_byte_write(chip, 0x47, 0x03);
                tp28xx_byte_write(chip, 0x49, 0x0c);
            }
*/
        }
       
    }
    else if(SDR_1CH == output)
    {
        if(TP2828 == id)
        {
            if( ch >= CH_ALL)
            {
                for(i = 0; i < 2; i++) //two ports
                {
                    tmp = tp28xx_byte_read(chip,CLK_ADDR[i*2]);
                    tmp &= CLK_AND[i*2];
                    tmp |= CLK_MODE[i*2];
                    tp28xx_byte_write(chip, CLK_ADDR[i*2], tmp);
                }
            }
            else
            {
                tmp = tp28xx_byte_read(chip,CLK_ADDR[(ch%2)*2]);
                tmp &= CLK_AND[(ch%2)*2];
                tmp |= CLK_MODE[(ch%2)*2];
                tp28xx_byte_write(chip, CLK_ADDR[(ch%2)*2], tmp);
            }
        }
      
    }
    else if(DDR_1CH == output)
    {
       if(TP2828 == id)
        {
            if( ch >= CH_ALL)
            {
                for(i = 0; i < 2; i++) //two ports
                {
                    tmp = tp28xx_byte_read(chip,CLK_ADDR[i*2]);
                    tmp &= CLK_AND[i*2];
                    tmp |= CLK_MODE[i*2];
                    tp28xx_byte_write(chip, CLK_ADDR[i*2], tmp);
                    //tp28xx_byte_write(chip, 0xf6+i*2, SDR1_SEL[i]);
                    tp28xx_byte_write(chip, DAT_ADDR[i*2], SDR1_SEL[i]);
                }
            }
            else
            {
                tmp = tp28xx_byte_read(chip,CLK_ADDR[(ch%2)*2]);
                tmp &= CLK_AND[(ch%2)*2];
                tmp |= CLK_MODE[(ch%2)*2];
                tp28xx_byte_write(chip, CLK_ADDR[(ch%2)*2], tmp);
                //tp28xx_byte_write(chip, 0xf6+(ch%2)*2, SDR1_SEL[ch]);
                tp28xx_byte_write(chip, DAT_ADDR[(ch%2)*2], SDR1_SEL[ch]);
            }
        }
    }

}
static void tp282x_SYSCLK_V1(struct viu_i2c_mgr * chip, unsigned char ch)
{
    unsigned char tmp, i;

    if(SDR_2CH == output || DDR_4CH == output)
    {
		//molchip note:no need half mode
/*
        if( id >= TP2822 )
        {
            tmp = tp28xx_byte_read(chip, 0x35); //to match 3M/5M
            tmp |= 0x40;
            tp28xx_byte_write(chip, 0x35, tmp);
        }
*/
    }
    else if(DDR_2CH == output )
    {
        if( TP2828 == id)
        {
            tmp = tp28xx_byte_read(chip,0x46);
            tmp &= ~TP2826_DDR2CH_MUX[ch];
            tp28xx_byte_write(chip, 0x46, tmp);
                tmp = tp28xx_byte_read(chip,0x47);
                tmp &= ~TP2826_DDR2CH_MUX[ch];
                tp28xx_byte_write(chip, 0x47, tmp);
                tmp = tp28xx_byte_read(chip,0x49);
                tmp &= ~TP2826_DDR2CH_MUX[ch];
                tp28xx_byte_write(chip, 0x49, tmp);
/*
            tmp = tp28xx_byte_read(chip,0x46);
            tmp &= ~SYS_MODE[ch];
            tp28xx_byte_write(chip, 0x46, tmp);

            if(CH_1 == ch || CH_2 == ch)
            {
                tmp = tp28xx_byte_read(chip,0x47);
                tmp &= ~SYS_MODE[ch];
                tp28xx_byte_write(chip, 0x47, tmp);
            }
            else if(CH_3 == ch || CH_4 == ch)
            {
                tmp = tp28xx_byte_read(chip,0x49);
                tmp &= ~SYS_MODE[ch];
                tp28xx_byte_write(chip, 0x49, tmp);
            }
            else //ch_all
            {
                tp28xx_byte_write(chip, 0x47, 0x00);
                tp28xx_byte_write(chip, 0x49, 0x00);
            }
*/
        }
       
    }
    else if(SDR_1CH == output)
    {
        if(TP2826 == id || TP2826C == id || TP2828 == id)
        {
            if( ch >= CH_ALL)
            {
                for(i = 0; i < 2; i++) //two ports
                {
                    tmp = tp28xx_byte_read(chip,CLK_ADDR[i*2]);
                    tmp &= CLK_AND[i*2];
                    tp28xx_byte_write(chip, CLK_ADDR[i*2], tmp);
                }
            }
            else
            {
                tmp = tp28xx_byte_read(chip,CLK_ADDR[(ch%2)*2]);
                tmp &= CLK_AND[(ch%2)*2];
                tp28xx_byte_write(chip, CLK_ADDR[(ch%2)*2], tmp);
            }
        }
        
    }
    else if(DDR_1CH == output)
    {
		if(TP2826 == id || TP2826C == id || TP2828 == id)
        {
            if( ch >= CH_ALL)
            {
                for(i = 0; i < 2; i++) //two ports
                {
                    tmp = tp28xx_byte_read(chip,CLK_ADDR[i*2]);
                    tmp &= CLK_AND[i*2];
                    tp28xx_byte_write(chip, CLK_ADDR[i*2], tmp);
                    //tp28xx_byte_write(chip, 0xf6+i*2, SDR1_SEL[i]);
                    tp28xx_byte_write(chip, DAT_ADDR[i*2], SDR1_SEL[i]);
                }
            }
            else
            {
                tmp = tp28xx_byte_read(chip,CLK_ADDR[(ch%2)*2]);
                tmp &= CLK_AND[(ch%2)*2];
                tp28xx_byte_write(chip, CLK_ADDR[(ch%2)*2], tmp);
                //tp28xx_byte_write(chip, 0xf6+(ch%2)*2, SDR1_SEL[ch]);
                tp28xx_byte_write(chip, DAT_ADDR[(ch%2)*2], SDR1_SEL[ch]);
            }
        }

    }
}
static void tp282x_SYSCLK_V3(struct viu_i2c_mgr * chip, unsigned char ch)
{
    unsigned char tmp, i;

    if(DDR_1CH == output)
    {
		if(TP2826C == id || TP2828 == id)
        {
            if( ch >= CH_ALL)
            {
                for(i = 0; i < 2; i++) //two ports
                {
                    tmp = tp28xx_byte_read(chip,CLK_ADDR[i*2]);
                    tmp &= CLK_AND[i*2];
                    tp28xx_byte_write(chip, CLK_ADDR[i*2], tmp);
                    tp28xx_byte_write(chip, DAT_ADDR[i*2], TP2827C_DDR1_SEL[i]);
                }
            }
            else
            {
                tmp = tp28xx_byte_read(chip,CLK_ADDR[(ch%2)*2]);
                tmp &= CLK_AND[(ch%2)*2];
                tp28xx_byte_write(chip, CLK_ADDR[(ch%2)*2], tmp);
                tp28xx_byte_write(chip, DAT_ADDR[(ch%2)*2], TP2827C_DDR1_SEL[ch]);
            }
        }
       
    }
    else if(DDR_2CH == output)
    {
        if(TP2826 == id || TP2826C == id || TP2828 == id)
        {
            tmp = tp28xx_byte_read(chip, 0x35);
            tmp |= 0x40;
            tp28xx_byte_write(chip, 0x35, tmp);

            tmp = tp28xx_byte_read(chip,0x46);
            tmp &= ~TP2826_DDR2CH_MUX[ch];
            tp28xx_byte_write(chip, 0x46, tmp);
                tmp = tp28xx_byte_read(chip,0x47);
                tmp &= ~TP2826_DDR2CH_MUX[ch];
                tp28xx_byte_write(chip, 0x47, tmp);
                tmp = tp28xx_byte_read(chip,0x49);
                tmp &= ~TP2826_DDR2CH_MUX[ch];
                tp28xx_byte_write(chip, 0x49, tmp);
/*
            tmp = tp28xx_byte_read(chip,0x46);
            tmp &= ~SYS_MODE[ch];
            tp28xx_byte_write(chip, 0x46, tmp);

            if(CH_1 == ch || CH_2 == ch)
            {
                tmp = tp28xx_byte_read(chip,0x47);
                tmp &= ~SYS_MODE[ch];
                tp28xx_byte_write(chip, 0x47, tmp);
            }
            else if(CH_3 == ch || CH_4 == ch)
            {
                tmp = tp28xx_byte_read(chip,0x49);
                tmp &= ~SYS_MODE[ch];
                tp28xx_byte_write(chip, 0x49, tmp);
            }
            else //ch_all
            {
                tp28xx_byte_write(chip, 0x47, 0x00);
                tp28xx_byte_write(chip, 0x49, 0x00);
            }
*/
        }
       
    }
    else if(SDR_1CH == output)
    { if(TP2826 == id || TP2826C == id || TP2828 == id)
        {
            tmp = tp28xx_byte_read(chip, 0x35); //
            tmp |= 0x40;
            tp28xx_byte_write(chip, 0x35, tmp);

            if( ch >= CH_ALL)
            {
                for(i = 0; i < 2; i++) //two ports
                {
                    tmp = tp28xx_byte_read(chip,CLK_ADDR[i*2]);
                    tmp &= CLK_AND[i*2];
                    tp28xx_byte_write(chip, CLK_ADDR[i*2], tmp);
                }
            }
            else
            {
                tmp = tp28xx_byte_read(chip,CLK_ADDR[(ch%2)*2]);
                tmp &= CLK_AND[(ch%2)*2];
                tp28xx_byte_write(chip, CLK_ADDR[(ch%2)*2], tmp);
            }
        }
       
    }
}
static void TP2826_C1080P25_DataSet(struct viu_i2c_mgr * chip)
{

    tp28xx_byte_write(chip, 0x13, 0x40);

    tp28xx_byte_write(chip, 0x20, 0x50);

    tp28xx_byte_write(chip, 0x26, 0x01);
    tp28xx_byte_write(chip, 0x27, 0x5a);
    tp28xx_byte_write(chip, 0x28, 0x04);

    tp28xx_byte_write(chip, 0x2b, 0x60);

    tp28xx_byte_write(chip, 0x2d, 0x54);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0x41);
    tp28xx_byte_write(chip, 0x31, 0x82);
    tp28xx_byte_write(chip, 0x32, 0x27);
    tp28xx_byte_write(chip, 0x33, 0xa2);

}
static void TP2826_C720P25_DataSet(struct viu_i2c_mgr * chip)
{

    tp28xx_byte_write(chip, 0x13, 0x40);

    tp28xx_byte_write(chip, 0x20, 0x3a);

    tp28xx_byte_write(chip, 0x26, 0x01);
    tp28xx_byte_write(chip, 0x27, 0x5a);
    tp28xx_byte_write(chip, 0x28, 0x04);

    tp28xx_byte_write(chip, 0x2b, 0x60);
    tp28xx_byte_write(chip, 0x2d, 0x36);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0x48);
    tp28xx_byte_write(chip, 0x31, 0x67);
    tp28xx_byte_write(chip, 0x32, 0x6f);
    tp28xx_byte_write(chip, 0x33, 0x33);

}
static void TP2826_C720P50_DataSet(struct viu_i2c_mgr * chip)
{

    tp28xx_byte_write(chip, 0x13, 0x40);

    tp28xx_byte_write(chip, 0x20, 0x3a);

    tp28xx_byte_write(chip, 0x26, 0x01);
    tp28xx_byte_write(chip, 0x27, 0x5a);
    tp28xx_byte_write(chip, 0x28, 0x04);

    tp28xx_byte_write(chip, 0x2b, 0x60);

    tp28xx_byte_write(chip, 0x2d, 0x42);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0x41);
    tp28xx_byte_write(chip, 0x31, 0x82);
    tp28xx_byte_write(chip, 0x32, 0x27);
    tp28xx_byte_write(chip, 0x33, 0xa3);

}
static void TP2826_C1080P30_DataSet(struct viu_i2c_mgr * chip)
{

    tp28xx_byte_write(chip, 0x13, 0x40);

    tp28xx_byte_write(chip, 0x20, 0x3c);

    tp28xx_byte_write(chip, 0x26, 0x01);
    tp28xx_byte_write(chip, 0x27, 0x5a);
    tp28xx_byte_write(chip, 0x28, 0x04);

    tp28xx_byte_write(chip, 0x2b, 0x60);

    tp28xx_byte_write(chip, 0x2d, 0x4c);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0x41);
    tp28xx_byte_write(chip, 0x31, 0x82);
    tp28xx_byte_write(chip, 0x32, 0x27);
    tp28xx_byte_write(chip, 0x33, 0xa4);

}
static void TP2826_C720P30_DataSet(struct viu_i2c_mgr * chip)
{

    tp28xx_byte_write(chip, 0x13, 0x40);

    tp28xx_byte_write(chip, 0x20, 0x30);

    tp28xx_byte_write(chip, 0x26, 0x01);
    tp28xx_byte_write(chip, 0x27, 0x5a);
    tp28xx_byte_write(chip, 0x28, 0x04);

    tp28xx_byte_write(chip, 0x2b, 0x60);

    tp28xx_byte_write(chip, 0x2d, 0x37);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0x48);
    tp28xx_byte_write(chip, 0x31, 0x67);
    tp28xx_byte_write(chip, 0x32, 0x6f);
    tp28xx_byte_write(chip, 0x33, 0x30);

}
static void TP2826_C720P60_DataSet(struct viu_i2c_mgr * chip)
{

    tp28xx_byte_write(chip, 0x13, 0x40);

    tp28xx_byte_write(chip, 0x20, 0x30);

    tp28xx_byte_write(chip, 0x26, 0x01);
    tp28xx_byte_write(chip, 0x27, 0x5a);
    tp28xx_byte_write(chip, 0x28, 0x04);

    tp28xx_byte_write(chip, 0x2b, 0x60);

    tp28xx_byte_write(chip, 0x2d, 0x37);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0x41);
    tp28xx_byte_write(chip, 0x31, 0x82);
    tp28xx_byte_write(chip, 0x32, 0x27);
    tp28xx_byte_write(chip, 0x33, 0xa0);

}
static void TP2826_A720P60_DataSet(struct viu_i2c_mgr * chip)
{
    unsigned char tmp;

    tmp = tp28xx_byte_read(chip, 0x14);
    tmp |= 0x60;
    tp28xx_byte_write(chip, 0x14, tmp);

    tp28xx_byte_write(chip, 0x20, 0x38);
    tp28xx_byte_write(chip, 0x21, 0x46);

    tp28xx_byte_write(chip, 0x25, 0xfe);
    tp28xx_byte_write(chip, 0x26, 0x01);

    tp28xx_byte_write(chip, 0x2d, 0x44);
    tp28xx_byte_write(chip, 0x2e, 0x40);

    tp28xx_byte_write(chip, 0x30, 0x29);
    tp28xx_byte_write(chip, 0x31, 0x62);
    tp28xx_byte_write(chip, 0x32, 0x78);
    tp28xx_byte_write(chip, 0x33, 0x10);

    //tp28xx_byte_write(chip, 0x3B, 0x05);
}

static int tp2802_set_video_mode(struct viu_i2c_mgr * chip, unsigned char mode, unsigned char ch, unsigned char std)
{
	int err=0;
	unsigned int tmp;

	if(STD_HDA_DEFAULT == std) std = STD_HDA;

	// Set Page Register to the appropriate Channel
	tp2802_set_reg_page(chip, ch);

	//if(id >= TP2822) tp28xx_byte_write(chip, 0x35, 0x05);

	//switch(mode)
	switch(mode&(~FLAG_HALF_MODE))
	{
	case TP2802_HALF1080P25:
		//tp28xx_byte_write(chip, 0x35, 0x45);
	case TP2802_1080P25:
		if(id >= TP2822) tp28xx_byte_write(chip, 0x35, 0x05);
		tp2802_set_work_mode_1080p25(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
		
		if(TP2828  == id) TP2829_V1_DataSet(chip);

		{
			tp28xx_byte_write(chip, 0x55, 0xb5); 
			tp28xx_byte_write(chip, 0x6e, 0xb5); 
			tp28xx_byte_write(chip, 0x8b, 0xff); 
			tp28xx_byte_write(chip, 0x8c, 0xb5); 
			tp28xx_byte_write(chip, 0x8e, 0xf3); 
			tp28xx_byte_write(chip, 0x91, 0xff); 
			tp28xx_byte_write(chip, 0x92, 0x55); 
			tp28xx_byte_write(chip, 0x93, 0x07); 
			tp28xx_byte_write(chip, 0x94, 0xc4); 
			tp28xx_byte_write(chip, 0x95, 0x58); 
		}
		if( STD_HDA == std)
		{
			if(TP2828 == id || TP2829 == id)
			{
				TP2829_A1080P25_DataSet(chip);
			}
		}
		else if(STD_HDC == std || STD_HDC_DEFAULT == std)
		{
			
			if(TP2828 == id || TP2829 == id)
			{
				TP2826_C1080P25_DataSet(chip);
			}
			if(STD_HDC == std) //HDC 1080p25 position adjust
			   {
					tp28xx_byte_write(chip, 0x15, 0x13);
					tp28xx_byte_write(chip, 0x16, 0x84);
					if( TP2828 == id || TP2829 == id)
					{
						tp28xx_byte_write(chip, 0x15, 0x13);
						tp28xx_byte_write(chip, 0x16, 0x60);
						tp28xx_byte_write(chip, 0x17, 0x80);
						tp28xx_byte_write(chip, 0x18, 0x29);
						tp28xx_byte_write(chip, 0x19, 0x38);
						tp28xx_byte_write(chip, 0x1A, 0x47);
						//tp28xx_byte_write(chip, 0x1C, 0x0a);
						//tp28xx_byte_write(chip, 0x1D, 0x50);
						tp28xx_byte_write(chip, 0x1C, 0x09);
						tp28xx_byte_write(chip, 0x1D, 0x60);
					}
			   }
		}

		tp282x_SYSCLK_V1(chip, ch);
		break;

	case TP2802_HALF1080P30:
		//tp28xx_byte_write(chip, 0x35, 0x45);
	case TP2802_1080P30:
		if(id >= TP2822) tp28xx_byte_write(chip, 0x35, 0x05);
		tp2802_set_work_mode_1080p30(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
		
		if(TP2828  == id) TP2829_V1_DataSet(chip);
		if(TP2829  == id) TP2829_V1_DataSet(chip);

		if( STD_HDA == std)
		{
			if(TP2828 == id || TP2829 == id)
			{
				TP2829_A1080P30_DataSet(chip);
			}
		}
		else if(STD_HDC == std || STD_HDC_DEFAULT == std)
		{
			if(TP2828 == id || TP2829 == id)
			{
				TP2826_C1080P30_DataSet(chip);
			}
			if(STD_HDC == std) //HDC 1080p30 position adjust
			   {
					tp28xx_byte_write(chip, 0x15, 0x13);
					tp28xx_byte_write(chip, 0x16, 0x44);
					if(TP2827 == id || TP2826 == id || TP2816 == id || TP2827C == id || TP2826C == id || TP2828 == id || TP2829 == id)
					{
						tp28xx_byte_write(chip, 0x15, 0x13);
						tp28xx_byte_write(chip, 0x16, 0x60);
						tp28xx_byte_write(chip, 0x17, 0x80);
						tp28xx_byte_write(chip, 0x18, 0x29);
						tp28xx_byte_write(chip, 0x19, 0x38);
						tp28xx_byte_write(chip, 0x1A, 0x47);
						tp28xx_byte_write(chip, 0x1C, 0x09);
						tp28xx_byte_write(chip, 0x1D, 0x60);
					}
			   }
		}

		tp282x_SYSCLK_V1(chip, ch);
		break;

	case TP2802_HALF720P25:
		//tp28xx_byte_write(chip, 0x35, 0x45);
	case TP2802_720P25:
		if(id >= TP2822) tp28xx_byte_write(chip, 0x35, 0x05);
		tp2802_set_work_mode_720p25(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tmp |=0x02;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
		
		if(TP2828  == id) TP2829_V1_DataSet(chip);
		if(TP2829  == id) TP2829_V1_DataSet(chip);

		tp282x_SYSCLK_V1(chip, ch);
		break;

	case TP2802_HALF720P30:
		//tp28xx_byte_write(chip, 0x35, 0x45);
	case TP2802_720P30:
		if(id >= TP2822) tp28xx_byte_write(chip, 0x35, 0x05);
		tp2802_set_work_mode_720p30(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tmp |=0x02;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
	
		if(TP2828  == id) TP2829_V1_DataSet(chip);
		if(TP2829  == id) TP2829_V1_DataSet(chip);

		tp282x_SYSCLK_V1(chip, ch);
		break;

	case TP2802_HALF720P50:
		//tp28xx_byte_write(chip, 0x35, 0x45);
	case TP2802_720P50:
		if(id >= TP2822) tp28xx_byte_write(chip, 0x35, 0x05);
		tp2802_set_work_mode_720p50(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tmp |=0x02;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
	
		if(TP2828  == id) TP2829_V1_DataSet(chip);
		if(TP2829  == id) TP2829_V1_DataSet(chip);

		if(STD_HDA == std)
		{

		}
		else if(STD_HDC == std || STD_HDC_DEFAULT == std)
		{
			
			if(TP2828 == id || TP2829 == id)
			{
				TP2826_C720P50_DataSet(chip);
			}
			if(STD_HDC == std) //HDC 720p50 position adjust
			   {
					tp28xx_byte_write(chip, 0x16, 0x40);
					if( TP2828 == id || TP2829 == id)
					{
						tp28xx_byte_write(chip, 0x15, 0x13);
						tp28xx_byte_write(chip, 0x16, 0x0a);
						tp28xx_byte_write(chip, 0x17, 0x00);
						tp28xx_byte_write(chip, 0x18, 0x19);
						tp28xx_byte_write(chip, 0x19, 0xd0);
						tp28xx_byte_write(chip, 0x1A, 0x25);
						tp28xx_byte_write(chip, 0x1C, 0x06);
						tp28xx_byte_write(chip, 0x1D, 0x7a);
					}
			   }
		}

		tp282x_SYSCLK_V1(chip, ch);
		break;

	case TP2802_HALF720P60:
		//tp28xx_byte_write(chip, 0x35, 0x45);
	case TP2802_720P60:
		if(id >= TP2822) tp28xx_byte_write(chip, 0x35, 0x05);
		tp2802_set_work_mode_720p60(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tmp |=0x02;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
		
		if(TP2828  == id) TP2829_V1_DataSet(chip);
		if(TP2829  == id) TP2829_V1_DataSet(chip);

		if(STD_HDA == std)
		{
			if(TP2828 == id || TP2829 == id)
			{
				TP2826_A720P60_DataSet(chip);
			}
		}
		else if(STD_HDC == std || STD_HDC_DEFAULT == std)
		{
			if(TP2828 == id || TP2829 == id)
			{
				TP2826_C720P60_DataSet(chip);
			}
			if(STD_HDC == std) //HDC 720p60 position adjust
			   {
					tp28xx_byte_write(chip, 0x16, 0x02);
					if(TP2828 == id || TP2829 == id)
					{
						tp28xx_byte_write(chip, 0x15, 0x13);
						tp28xx_byte_write(chip, 0x16, 0x08);
						tp28xx_byte_write(chip, 0x17, 0x00);
						tp28xx_byte_write(chip, 0x18, 0x19);
						tp28xx_byte_write(chip, 0x19, 0xd0);
						tp28xx_byte_write(chip, 0x1A, 0x25);
						tp28xx_byte_write(chip, 0x1C, 0x06);
						tp28xx_byte_write(chip, 0x1D, 0x72);
					}
			   }

		}

		tp282x_SYSCLK_V1(chip, ch);
		break;

	case TP2802_720P30V2:
		if(id >= TP2822) tp28xx_byte_write(chip, 0x35, 0x25);
		tp2802_set_work_mode_720p60(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tmp |=0x02;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp |= SYS_MODE[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
		
		if(TP2828  == id) TP2829_V2_DataSet(chip);
		if(TP2829  == id) TP2829_V2_DataSet(chip);

		if(STD_HDA == std)
		{
			if(TP2828 == id || TP2829 == id)
			{
				TP2829_A720P30_DataSet(chip);
			}
		}
		else if(STD_HDC == std || STD_HDC_DEFAULT == std)
		{
			if(TP2828 == id || TP2829 == id)
			{
				TP2826_C720P30_DataSet(chip);
			}
			if(STD_HDC == std) //HDC 720p30 position adjust
			   {
					tp28xx_byte_write(chip, 0x16, 0x02);
					if( TP2828 == id || TP2829 == id)
					{
						tp28xx_byte_write(chip, 0x15, 0x13);
						tp28xx_byte_write(chip, 0x16, 0x08);
						tp28xx_byte_write(chip, 0x17, 0x00);
						tp28xx_byte_write(chip, 0x18, 0x19);
						tp28xx_byte_write(chip, 0x19, 0xd0);
						tp28xx_byte_write(chip, 0x1A, 0x25);
						tp28xx_byte_write(chip, 0x1C, 0x06);
						tp28xx_byte_write(chip, 0x1D, 0x72);
					}
			   }
		}

		tp282x_SYSCLK_V2(chip, ch);
		break;

	case TP2802_720P25V2:
		if(id >= TP2822) tp28xx_byte_write(chip, 0x35, 0x25);
		tp2802_set_work_mode_720p50(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tmp |=0x02;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp |= SYS_MODE[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
	
		if(TP2828  == id) TP2829_V2_DataSet(chip);
		if(TP2829  == id) TP2829_V2_DataSet(chip);

		if(STD_HDA == std)
		{
			if(TP2828 == id || TP2829 == id)
			{
				TP2829_A720P25_DataSet(chip);
			}
		}
		else if(STD_HDC == std || STD_HDC_DEFAULT == std)
		{
			if(TP2828 == id || TP2829 == id)
			{
				TP2826_C720P25_DataSet(chip);
			}
			if(STD_HDC == std) //HDC 720p25 position adjust
			   {
					tp28xx_byte_write(chip, 0x16, 0x40);
					if(TP2828 == id || TP2829 == id)
					{
						tp28xx_byte_write(chip, 0x15, 0x13);
						tp28xx_byte_write(chip, 0x16, 0x0a);
						tp28xx_byte_write(chip, 0x17, 0x00);
						tp28xx_byte_write(chip, 0x18, 0x19);
						tp28xx_byte_write(chip, 0x19, 0xd0);
						tp28xx_byte_write(chip, 0x1A, 0x25);
						tp28xx_byte_write(chip, 0x1C, 0x06);
						tp28xx_byte_write(chip, 0x1D, 0x7a);
					}
			   }

		}

		tp282x_SYSCLK_V2(chip, ch);
		break;

	case TP2802_PAL:
		tp28xx_byte_write(chip, 0x35, 0x25);
		tp2802_set_work_mode_PAL(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tmp |=0x07;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp |= SYS_MODE[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
		
		if(TP2828  == id) TP2829_PAL_DataSet(chip);
		if(TP2829  == id) TP2829_PAL_DataSet(chip);

		tp282x_SYSCLK_V1(chip, ch);
		break;

	case TP2802_NTSC:
		tp28xx_byte_write(chip, 0x35, 0x25);
		tp2802_set_work_mode_NTSC(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tmp |=0x07;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp |= SYS_MODE[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
		
		if(TP2828  == id) TP2829_NTSC_DataSet(chip);
		if(TP2829  == id) TP2829_NTSC_DataSet(chip);

		tp282x_SYSCLK_V1(chip, ch);
		break;

	case TP2802_3M18:
		tp28xx_byte_write(chip, 0x35, 0x16);
		tp28xx_byte_write(chip, 0x36, 0x30);
		tp2802_set_work_mode_3M(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
		
		if(TP2828  == id) TP2829_V1_DataSet(chip);
		if(TP2829  == id) TP2829_V1_DataSet(chip);

		tp282x_SYSCLK_V1(chip, ch);
		break;

	case TP2802_5M12:
		tp28xx_byte_write(chip, 0x35, 0x17);
		tp28xx_byte_write(chip, 0x36, 0xD0);
		tp2802_set_work_mode_5M(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
	
		if(TP2828  == id) TP2829_V1_DataSet(chip);
		if(TP2829  == id) TP2829_V1_DataSet(chip);

		if( STD_HDA == std)
		{
					if(TP2828 == id || TP2829 == id)
					{
						TP2829_A5MP12_DataSet(chip);
					}
		}
		tp282x_SYSCLK_V1(chip, ch);
		break;

	case TP2802_4M15:
		tp28xx_byte_write(chip, 0x35, 0x16);
		tp28xx_byte_write(chip, 0x36, 0x72);
		tp2802_set_work_mode_4M(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
	
		if(TP2828  == id) TP2829_V1_DataSet(chip);
		if(TP2829  == id) TP2829_V1_DataSet(chip);

		tp282x_SYSCLK_V1(chip, ch);
		break;

	case TP2802_3M20:
		tp28xx_byte_write(chip, 0x35, 0x16);
		tp28xx_byte_write(chip, 0x36, 0x72);
		tp2802_set_work_mode_3M20(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
		
		if(TP2828  == id) TP2829_V1_DataSet(chip);
		if(TP2829  == id) TP2829_V1_DataSet(chip);

		tp28xx_byte_write(chip, 0x2d, 0x26);

		tp282x_SYSCLK_V1(chip, ch);
		break;

	case TP2802_4M12:
		tp28xx_byte_write(chip, 0x35, 0x17);
		tp28xx_byte_write(chip, 0x36, 0x08);
		tp2802_set_work_mode_4M12(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
	
		if(TP2828  == id) TP2829_V1_DataSet(chip);
		if(TP2829  == id) TP2829_V1_DataSet(chip);

		tp282x_SYSCLK_V1(chip, ch);
		break;

	case TP2802_6M10:
		tp28xx_byte_write(chip, 0x35, 0x17);
		tp28xx_byte_write(chip, 0x36, 0xbc);
		tp2802_set_work_mode_6M10(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
		
		if(TP2828  == id) TP2829_V1_DataSet(chip);
		if(TP2829  == id) TP2829_V1_DataSet(chip);

		tp282x_SYSCLK_V1(chip, ch);
		break;

	case TP2802_QHD30:
		tp28xx_byte_write(chip, 0x35, 0x15);
		tp28xx_byte_write(chip, 0x36, 0xdc);
		//tp2802_set_work_mode_4MH30(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);

		
		if(TP2828  == id) {tp2802_set_work_mode_QHD30(chip); TP2829_QHDP30_25_DataSet(chip);}
		if(TP2829  == id) {tp2802_set_work_mode_QHD30(chip); TP2829_QHDP30_25_DataSet(chip);}

		if( STD_HDA == std)
		{
					
					if(TP2828 == id) TP2829_AQHDP30_DataSet(chip);
					if(TP2829  == id) TP2829_AQHDP30_DataSet(chip);
		}
		else if(STD_HDC == std || STD_HDC_DEFAULT == std)
		{
					
					if(TP2828  == id) TP2829_CQHDP30_DataSet(chip);
					if(TP2829  == id) TP2829_CQHDP30_DataSet(chip);
		}

		tp282x_SYSCLK_V3(chip, ch);
		break;
	case TP2802_QHD25:
		tp28xx_byte_write(chip, 0x35, 0x15);
		tp28xx_byte_write(chip, 0x36, 0xdc);
		//tp2802_set_work_mode_4MH25(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);

	
		if(TP2828  == id) {tp2802_set_work_mode_QHD25(chip); TP2829_QHDP30_25_DataSet(chip);}
		if(TP2829  == id) {tp2802_set_work_mode_QHD25(chip); TP2829_QHDP30_25_DataSet(chip);}
		if( STD_HDA == std)
		{
					
					if(TP2828  == id) TP2829_AQHDP25_DataSet(chip);
					if(TP2829  == id) TP2829_AQHDP25_DataSet(chip);
		}
		else if(STD_HDC == std || STD_HDC_DEFAULT == std)
		{
					
					if(TP2828  == id) TP2829_CQHDP25_DataSet(chip);
					if(TP2829  == id) TP2829_CQHDP25_DataSet(chip);
		}

		tp282x_SYSCLK_V3(chip, ch);
		break;
	case TP2802_QHD15:
		tp28xx_byte_write(chip, 0x35, 0x15);
		tp28xx_byte_write(chip, 0x36, 0xdc);
		tp2802_set_work_mode_QHD15(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
		
		if(TP2828  == id) TP2829_V1_DataSet(chip);
		if(TP2829  == id) TP2829_V1_DataSet(chip);
		if( STD_HDA == std)
		{
					
					if(TP2828 == id || TP2829 == id)
					{
						TP2829_AQHDP15_DataSet(chip);
					}
		}
		tp282x_SYSCLK_V1(chip, ch);
		break;
	case TP2802_QXGA18:
		tp28xx_byte_write(chip, 0x35, 0x16);
		tp28xx_byte_write(chip, 0x36, 0x72);
		tp2802_set_work_mode_3M(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
	
		if(TP2828  == id) TP2829_V1_DataSet(chip);
		if(TP2829  == id) TP2829_V1_DataSet(chip);
		if( STD_HDA == std )
		{
					if(TP2828 == id || TP2829 == id)
					{
						TP2829_AQXGAP18_DataSet(chip);
					}
		}
		tp282x_SYSCLK_V1(chip, ch);
		break;
	case TP2802_QXGA25:
		tp28xx_byte_write(chip, 0x35, 0x16);
		tp28xx_byte_write(chip, 0x36, 0x72);
		//tp2802_set_work_mode_QXGAH25(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);

	
		if(TP2828  == id) {tp2802_set_work_mode_QXGA25(chip); TP2829_AQXGAP25_DataSet(chip);}
		if(TP2829  == id) {tp2802_set_work_mode_QXGA25(chip); TP2829_AQXGAP25_DataSet(chip);}
		
		tp282x_SYSCLK_V3(chip, ch);
		break;
	case TP2802_QXGA30:
		tp28xx_byte_write(chip, 0x35, 0x16);
		tp28xx_byte_write(chip, 0x36, 0x71);
		//tp2802_set_work_mode_QXGAH30(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);

		
		if(TP2828  == id) {tp2802_set_work_mode_QXGA30(chip); TP2829_AQXGAP30_DataSet(chip);}
		if(TP2829  == id) {tp2802_set_work_mode_QXGA30(chip); TP2829_AQXGAP30_DataSet(chip);}
	
		tp282x_SYSCLK_V3(chip, ch);
		break;

	case TP2802_5M20:
		tp28xx_byte_write(chip, 0x35, 0x17);
		tp28xx_byte_write(chip, 0x36, 0xbc);
		//tp2802_set_work_mode_QXGAH30(chip);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);

	
		if(TP2828  == id) {tp2802_set_work_mode_5M20(chip); TP2829_5MP20_DataSet(chip);}
		if(TP2829  == id) {tp2802_set_work_mode_5M20(chip); TP2829_5MP20_DataSet(chip);}
		if( STD_HDA == std)
		{
					
					if(TP2828  == id) TP2829_A5MP20_DataSet(chip);
					if(TP2829  == id) TP2829_A5MP20_DataSet(chip);
		}

		tp282x_SYSCLK_V3(chip, ch);
		//soft reset
		if(STD_TVI == std)
		{
			tmp = tp28xx_byte_read(chip, 0x06);
			tmp |=0x80;
			tp28xx_byte_write(chip, 0x06, tmp);
		}

		break;

	case TP2802_8M15:
		tp28xx_byte_write(chip, 0x35, 0x18);
		tp28xx_byte_write(chip, 0x36, 0xca);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);

		
		if(TP2828  == id) {tp2802_set_work_mode_8M15(chip); TP2829_8MP15_DataSet(chip);}
		if(TP2829  == id) {tp2802_set_work_mode_8M15(chip); TP2829_8MP15_DataSet(chip);}
		if( STD_HDA == std)
		{

					if(TP2828  == id) TP2829_A8MP15_DataSet(chip);
					if(TP2829  == id) TP2829_A8MP15_DataSet(chip);

		}
		else if(STD_HDC == std || STD_HDC_DEFAULT == std)
		{

					if(TP2828  == id) TP2829_C8MP15_DataSet(chip);
					if(TP2829  == id) TP2829_C8MP15_DataSet(chip);
		}
		tp282x_SYSCLK_V3(chip, ch);
		break;

	case TP2802_8M12:
		tp28xx_byte_write(chip, 0x35, 0x18);
		tp28xx_byte_write(chip, 0x36, 0xca);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);

	
		if(TP2828  == id) {tp2802_set_work_mode_8M12(chip); TP2829_8MP15_DataSet(chip);}
		if(TP2829  == id) {tp2802_set_work_mode_8M12(chip); TP2829_8MP15_DataSet(chip);}
		if( STD_HDA == std)
		{

		}
		else if(STD_HDC_DEFAULT == std)
		{
					if(TP2828  == id) TP2829_C8MP12_DataSet(chip);
					if(TP2829  == id) TP2829_C8MP12_DataSet(chip);
		}
		else if(STD_HDC == std)
		{
					if(TP2828  == id || TP2829  == id)
					{
						TP2829_C8MP12_DataSet(chip);
						tp28xx_byte_write(chip, 0x1c, 0x13);
						tp28xx_byte_write(chip, 0x1d, 0x10);
					}
		}

		tp282x_SYSCLK_V3(chip, ch);
		break;

	case TP2802_1080P60:
		tp28xx_byte_write(chip, 0x35, 0x05);
		tmp = tp28xx_byte_read(chip, 0x02);
		tmp &=0xF8;
		tp28xx_byte_write(chip, 0x02, tmp);
		tmp = tp28xx_byte_read(chip, 0xf5);
		tmp &= SYS_AND[ch];
		tp28xx_byte_write(chip, 0xf5, tmp);
		if(TP2828  == id) {TP2829_1080P60_DataSet(chip);}
		if(TP2829  == id) {TP2829_1080P60_DataSet(chip);}
		tp282x_SYSCLK_V3(chip, ch);
		break;

	default:
		err = -1;
		break;
	}

	// already set the reg0x35 in SYSCLK_V1/V2/V3 according to output mode.
	//if(mode&FLAG_HALF_MODE)
	//{
	//	  tmp = tp28xx_byte_read(chip, 0x35);
	//	  tmp |=0x40;
	//	  tp28xx_byte_write(chip, 0x35, tmp);
	//}

	return err;
}
static void TP28xx_ChannelID(struct viu_i2c_mgr * chip)
{

    tp28xx_byte_write(chip, 0x40, 0x00);
    tp28xx_byte_write(chip, 0x34, 0x10);
    tp28xx_byte_write(chip, 0x40, 0x01);
    tp28xx_byte_write(chip, 0x34, 0x11);
    if(DDR_4CH == output)
    {
        tp28xx_byte_write(chip, 0x40, 0x02);
        tp28xx_byte_write(chip, 0x34, 0x12);
        tp28xx_byte_write(chip, 0x40, 0x03);
        tp28xx_byte_write(chip, 0x34, 0x13);
    }
    else
    {
        tp28xx_byte_write(chip, 0x40, 0x02);
        tp28xx_byte_write(chip, 0x34, 0x10);
        tp28xx_byte_write(chip, 0x40, 0x03);
        tp28xx_byte_write(chip, 0x34, 0x11);
    }
	tp28xx_byte_write(chip, 0x40, 0x00);
}


static void tp2802_comm_init( struct viu_i2c_mgr * chip)
{
	tp2802_set_reg_page(chip, CH_ALL);

	if(TP2828 == id )
	{
		TP2829_reset_default(chip, CH_ALL);

		TP2828_output(chip);
		
		tp28xx_byte_write(chip, 0x02, 0x40|sav_head|bt_outputmode); //BT656 header

		if(multi_4mux_ch_info.multi_en){
			d_inf(D_INF_INFO,"multi_4mux_ch_info.multi_en:0x%x\n",multi_4mux_ch_info.multi_en);
			tp2802_set_video_mode(chip, multi_4mux_ch_info.chn_input_type[CH_1], CH_1, stdard);
			tp2828_set_case_cfg(chip,CH_1,out_clk_frq,vin_clk_frq,bt_outputmode,
					 				multi_4mux_ch_info.chn_half_mode[CH_1]);
			tp2802_set_video_mode(chip, multi_4mux_ch_info.chn_input_type[CH_2], CH_2, stdard);
			tp2828_set_case_cfg(chip,CH_2,out_clk_frq,vin_clk_frq,bt_outputmode,
									multi_4mux_ch_info.chn_half_mode[CH_2]);
			tp2802_set_video_mode(chip, multi_4mux_ch_info.chn_input_type[CH_3], CH_3, stdard);
			tp2828_set_case_cfg(chip,CH_3,out_clk_frq,vin_clk_frq,bt_outputmode,
									multi_4mux_ch_info.chn_half_mode[CH_3]);
			tp2802_set_video_mode(chip, multi_4mux_ch_info.chn_input_type[CH_4], CH_4, stdard);
			tp2828_set_case_cfg(chip,CH_4,out_clk_frq,vin_clk_frq,bt_outputmode,
									multi_4mux_ch_info.chn_half_mode[CH_4]);
		}else{
			tp2802_set_video_mode(chip, fpsmode, CH_ALL, stdard);
			//tp2802_set_video_mode(chip, TP2802_1080P25, CH_3, stdard);
			//tp2802_set_video_mode(chip, TP2802_1080P25, CH_4, stdard);
			tp2828_set_case_cfg(chip,CH_ALL,out_clk_frq,vin_clk_frq,bt_outputmode,half_mode_en);
		}
		TP2829_RX_init(chip, rx_mode);

		{
			unsigned int val;
			int i=0;
			for(i=0;i<4;i++)
			{
				msleep(100);
				tp2802_set_reg_page(chip, CH_1);
				val = tp28xx_byte_read(chip, 0x01);
				d_inf(D_INF_INFO,"detect ad status:0x%x\n",val);
				tp28xx_byte_read(chip, 0x02);
				tp28xx_byte_read(chip, 0x03);
			}
		}

		TP28xx_ChannelID(chip);
	}
}
void dump_tp_reg_bychn(struct viu_i2c_mgr * chip,unsigned char ch)
{
	unsigned char tmp=0;
	int i=0;
	unsigned char output[1024]={'\0'};

	msleep(10);
	sprintf(output + strlen(output),"dump ch%d reg============\n",ch);
	sprintf(output + strlen(output),"  00 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F\n");
	sprintf(output + strlen(output),"----------------------------------------------------\n");

	tp2802_set_reg_page(chip, ch);
	for(i=0;i<=0x7f;i++){
		if(i%16==0){
			sprintf(output + strlen(output),"%02x |",i);
		}
		tmp = tp28xx_byte_read(chip,i);
		sprintf(output + strlen(output),"%02x ",tmp);
		if(i%16==15){
			sprintf(output + strlen(output),"\n");
		}
	}
	d_inf(D_INF_INFO,"%s",output);
	memset(output,'\0',sizeof(output));
	for(i=80;i<=0xff;i++){
		if(i%16==0){
			sprintf(output + strlen(output),"%02x |",i);
		}
		tmp = tp28xx_byte_read(chip,i);
		sprintf(output + strlen(output),"%02x ",tmp);
		if(i%16==15){
			sprintf(output + strlen(output),"\n");
		}
	}
	d_inf(D_INF_INFO,"%s",output);
}
void dump_tp_reg(struct viu_i2c_mgr * chip)
{
	dump_tp_reg_bychn(chip, CH_1);

	if(multi_4mux_ch_info.multi_en){
		dump_tp_reg_bychn(chip, CH_2);
		dump_tp_reg_bychn(chip, CH_3);
		dump_tp_reg_bychn(chip, CH_4);
	}
}

#define NTSC		0x00
#define PAL			0x01
char tp2828_init_open_multi_input(int port_id,viu_lld_sensor_info sensor_info[VIU_CHN_MAX])
{
	int i=0;
	int fps_mode = sensor_info[port_id*4].sensor_fps;
	int sensor_w = sensor_info[port_id*4].sensor_size.w;

	for(i=port_id*4;i<port_id*4+4;i++){
		if((fps_mode!=sensor_info[i].sensor_fps)||(sensor_w!=sensor_info[i].sensor_size.w))
			return 1;
	}
	return 0;
}
void tp2828_init_multi_input(int port_id,viu_lld_sensor_info sensor_info[VIU_CHN_MAX])
{
	int i=0;
	int j=0;
	int fps_mode = sensor_info[port_id*4].sensor_fps;
	int sensor_w = sensor_info[port_id*4].sensor_size.w;
	if(tp2828_init_open_multi_input(port_id,sensor_info)){
		multi_4mux_ch_info.multi_en = 1;
		for(i=0,j=port_id*4;i<4;i++,j++){
			multi_4mux_ch_info.chn_half_mode[i]=sensor_info[j].half_mode_en;
			sensor_w = sensor_info[j].sensor_size.w;
			fps_mode = sensor_info[j].sensor_fps;
			if(sensor_w<1280)
			{
				if(fps_mode == NTSC)
					multi_4mux_ch_info.chn_input_type[i] = TP2802_NTSC;
				else
					multi_4mux_ch_info.chn_input_type[i] = TP2802_PAL;
			}
			else if(sensor_w>=1280 && sensor_w<1920){
				if(fps_mode == NTSC)
					multi_4mux_ch_info.chn_input_type[i] = TP2802_720P30;
				else
					multi_4mux_ch_info.chn_input_type[i] = TP2802_720P25;
			}
			else if(sensor_w>=1920){
				if(fps_mode == NTSC)
					multi_4mux_ch_info.chn_input_type[i] = TP2802_1080P30;
				else
					multi_4mux_ch_info.chn_input_type[i] = TP2802_1080P25;
			}else{
				d_inf(D_INF_ERR,"multi err\n");
			}
			d_inf(D_INF_INFO,"multiinput:ch%d,type:%d,half_mode:%d\n",i,multi_4mux_ch_info.chn_input_type[i],
					multi_4mux_ch_info.chn_half_mode[i]);
		}
	}
}
int tp2828_module_init(int mux_num,int fps_mode,int port_id,int is_dll_mode,viu_lld_sensor_info sensor_info[VIU_CHN_MAX])
{
	unsigned char val;
	struct viu_i2c_mgr *viu_mgr;

	d_inf(D_INF_INFO,"tp2828_module_init:mux_num:%d,fps_mode:%d,port_id:%d,is_dll_mode:%d\n",
			mux_num,fps_mode,port_id,is_dll_mode);
	//tp2828_init_multi_input(port_id,sensor_info);
	stdard = STD_TVI;
	half_mode_en = 0;
	if(mux_num>=NVP1MUX_FHD)
	{
		half_mode_en = sensor_info[port_id*4].half_mode_en;
	}
	if(mux_num<NVP1MUX_FHD && half_mode_en){
		d_inf(D_INF_ERR,"ad config.half mode just support 1080p\n");
		return -1;
	}
	if(mux_num == NVP1MUX){
		d_inf(D_INF_INFO,"tp2827_OUTMODE_1MUX_HD\n");
		if(fps_mode == NTSC)
			fpsmode = TP2802_720P30;
		else
			fpsmode = TP2802_720P25;
		output = SDR_1CH;
		out_clk_frq = OUTCLK_78M;
		vin_clk_frq = OUTCLK_78M;
		if(is_dll_mode){
			d_inf(D_INF_ERR,"ad config\n");
			return -1;
		}
	}
	if(mux_num == NVP2MUX){
		d_inf(D_INF_INFO,"tp2827_OUTMODE_2MUX_HD\n");
		if(fps_mode == NTSC)
			fpsmode = TP2802_720P30;
		else
			fpsmode = TP2802_720P25;
		output = SDR_2CH;
		out_clk_frq = OUTCLK_148M;
		vin_clk_frq = OUTCLK_78M;
		if(is_dll_mode){
			output = DDR_2CH;
			out_clk_frq = OUTCLK_78M;
			vin_clk_frq = OUTCLK_78M;
		}
	}
	if(mux_num == NVP4MUX){
		d_inf(D_INF_INFO,"tp2827_OUTMODE_4MUX_HD\n");
		if(fps_mode == NTSC)
			fpsmode = TP2802_720P30;
		else
			fpsmode = TP2802_720P25;
		output = DDR_4CH;
		out_clk_frq = OUTCLK_148M;
		vin_clk_frq = OUTCLK_78M;
		if(!is_dll_mode){
			d_inf(D_INF_ERR,"ad config\n");
			return -1;
		}
	}
	if(mux_num == NVP1MUX_SD){
		d_inf(D_INF_INFO,"tp2827_OUTMODE_1MUX_SD\n");
		if(fps_mode == NTSC)
			fpsmode = TP2802_NTSC;
		else
			fpsmode = TP2802_PAL;
		output = SDR_1CH;
		out_clk_frq = OUTCLK_78M;
		vin_clk_frq = OUTCLK_78M;
		if(is_dll_mode){
			d_inf(D_INF_ERR,"ad config\n");
			return -1;
		}
	}
	if(mux_num == NVP2MUX_SD){
		d_inf(D_INF_INFO,"tp2827_OUTMODE_2MUX_SD\n");
		if(fps_mode == NTSC)
			fpsmode = TP2802_NTSC;
		else
			fpsmode = TP2802_PAL;
		output = SDR_2CH;
		out_clk_frq = OUTCLK_148M;
		vin_clk_frq = OUTCLK_78M;
		if(is_dll_mode){
			output = DDR_2CH;
			out_clk_frq = OUTCLK_78M;
			vin_clk_frq = OUTCLK_78M;
		}
	}
	if(mux_num == NVP4MUX_SD){
		d_inf(D_INF_INFO,"tp2827_OUTMODE_4MUX_SD\n");
		if(fps_mode == NTSC)
			fpsmode = TP2802_NTSC;
		else
			fpsmode = TP2802_PAL;
		output = DDR_4CH;
		out_clk_frq = OUTCLK_148M;
		vin_clk_frq = OUTCLK_78M;
		if(!is_dll_mode){
			d_inf(D_INF_ERR,"ad config\n");
			return -1;
		}
	}
	if(mux_num == NVP1MUX_FHD){
		d_inf(D_INF_INFO,"tp2827_OUTMODE_1MUX_FHD\n");
		if(fps_mode == NTSC)
			fpsmode = TP2802_1080P30;
		else
			fpsmode = TP2802_1080P25;
		output = SDR_1CH;
		out_clk_frq = OUTCLK_148M;
		vin_clk_frq = OUTCLK_148M;
		if(half_mode_en){
			out_clk_frq = OUTCLK_78M;
		}
		if(is_dll_mode){
			output = DDR_1CH;
			out_clk_frq = OUTCLK_78M;
			vin_clk_frq = OUTCLK_148M;
			if(half_mode_en){
				d_inf(D_INF_ERR,"ad config.half mode not support 1080p 1mux dll\n");
				return -1;
			}
		}
	}
	if(mux_num == NVP2MUX_FHD){
		d_inf(D_INF_INFO,"tp2827_OUTMODE_2MUX_FHD\n");
		if(fps_mode == NTSC)
			fpsmode = TP2802_1080P30;
		else
			fpsmode = TP2802_1080P25;
		output = DDR_2CH;
		out_clk_frq = OUTCLK_148M;
		vin_clk_frq = OUTCLK_148M;
		if(half_mode_en){
			out_clk_frq = OUTCLK_78M;
		}
		if(!is_dll_mode){
			d_inf(D_INF_ERR,"ad config\n");
			return -1;
		}
	}
	if(mux_num == NVP4MUX_FHD){
		d_inf(D_INF_INFO,"tp2827_OUTMODE_4MUX_FHD\n");
		if(fps_mode == NTSC)
			fpsmode = TP2802_1080P30;
		else
			fpsmode = TP2802_1080P25;
		output = DDR_4CH;
		if(!half_mode_en){
			d_inf(D_INF_ERR,"viuerr:ad config.1080p 4mux just support half mode\n");
			return -1;
		}else{
			out_clk_frq = OUTCLK_148M;
			vin_clk_frq = OUTCLK_148M;
		}
		if(!is_dll_mode){
			d_inf(D_INF_ERR,"viuerr:ad config\n");
			return -1;
		}
	}

	d_inf(D_INF_INFO,"stdard:%d,mode:%d,output:%d,out_clk_frq:%d,vin_clk_frq:%d\n",stdard,fpsmode,output,out_clk_frq,vin_clk_frq);
  

    viu_mgr = viu_i2c_client_init_tp(port_id);
	if(viu_mgr == NULL)
		return -1;
   //page reset
    tp28xx_byte_write(viu_mgr, 0x40, 0x00);
    //output disable
    tp28xx_byte_write(viu_mgr, 0x4d, 0x00);
    tp28xx_byte_write(viu_mgr, 0x4e, 0x00);
    //PLL reset
    val = tp28xx_byte_read(viu_mgr, 0x44);
    tp28xx_byte_write(viu_mgr, 0x44, val|0x40);
    msleep(20);
    tp28xx_byte_write(viu_mgr, 0x44, val);

    val = tp28xx_byte_read(viu_mgr, 0xfe);
    if(0x28 == val)
        d_inf(D_INF_INFO,"Detected TP28xx \n");
    else
        d_inf(D_INF_INFO,"Invalid chip %2x\n", val);

    id = tp28xx_byte_read(viu_mgr, 0xff);
    id <<=8;
    id+=tp28xx_byte_read(viu_mgr, 0xfd);

    TP2829_PLL_Reset(viu_mgr);

    d_inf(D_INF_INFO,"Detected ID&revision %04x\n", id);
	id = TP2828;
    tp2802_comm_init(viu_mgr);

    dump_tp_reg(viu_mgr);

    d_inf(D_INF_INFO,"TP2802 Driver Init Successful!\n");

    return 0;
}

int tp28xx_audio_init(void)
{
	struct viu_i2c_mgr *viu_mgr;
	d_inf(D_INF_INFO,"tp28xx_audio_init\n");
    viu_mgr = viu_i2c_client_init_tp(0);
	if(viu_mgr == NULL)
		return -1;

	tp28xx_byte_write(viu_mgr,0x40,0x40);

	tp28xx_byte_write(viu_mgr,0x00,0x01);
	tp28xx_byte_write(viu_mgr,0x01,0x02);
	tp28xx_byte_write(viu_mgr,0x02,0x03);
	tp28xx_byte_write(viu_mgr,0x03,0x04);
	tp28xx_byte_write(viu_mgr,0x04,0x05);
	tp28xx_byte_write(viu_mgr,0x05,0x06);
	tp28xx_byte_write(viu_mgr,0x06,0x07);
	tp28xx_byte_write(viu_mgr,0x07,0x08);
	tp28xx_byte_write(viu_mgr,0x08,0x09);
	tp28xx_byte_write(viu_mgr,0x09,0x0A);
	tp28xx_byte_write(viu_mgr,0x0A,0x0B);
	tp28xx_byte_write(viu_mgr,0x0B,0x0C);
	tp28xx_byte_write(viu_mgr,0x0C,0x0D);
	tp28xx_byte_write(viu_mgr,0x0D,0x0E);
	tp28xx_byte_write(viu_mgr,0x0E,0x0F);
	tp28xx_byte_write(viu_mgr,0x0F,0x10);

	tp28xx_byte_write(viu_mgr,0x10,0x00);
	tp28xx_byte_write(viu_mgr,0x11,0x00);
	tp28xx_byte_write(viu_mgr,0x12,0x00);
	tp28xx_byte_write(viu_mgr,0x13,0x00);
	tp28xx_byte_write(viu_mgr,0x14,0x09);
	tp28xx_byte_write(viu_mgr,0x15,0xb5);
	tp28xx_byte_write(viu_mgr,0x16,0x83);
	tp28xx_byte_write(viu_mgr,0x17,0x00);
	tp28xx_byte_write(viu_mgr,0x18,0x20);   //8K
	tp28xx_byte_write(viu_mgr,0x19,0x0f);
	tp28xx_byte_write(viu_mgr,0x1A,0x15);
	tp28xx_byte_write(viu_mgr,0x1B,0x01);
	tp28xx_byte_write(viu_mgr,0x1C,0x08);
	tp28xx_byte_write(viu_mgr,0x1D,0x00);
	tp28xx_byte_write(viu_mgr,0x1E,0x04);
	tp28xx_byte_write(viu_mgr,0x1F,0x0F);

	tp28xx_byte_write(viu_mgr,0x20,0x19);
	tp28xx_byte_write(viu_mgr,0x21,0x00);
	tp28xx_byte_write(viu_mgr,0x22,0x00);
	tp28xx_byte_write(viu_mgr,0x23,0x00);
	tp28xx_byte_write(viu_mgr,0x24,0x00);
	tp28xx_byte_write(viu_mgr,0x25,0x00);
	tp28xx_byte_write(viu_mgr,0x26,0x00);
	tp28xx_byte_write(viu_mgr,0x27,0x00);
	tp28xx_byte_write(viu_mgr,0x28,0x00);
	tp28xx_byte_write(viu_mgr,0x29,0x00);
	tp28xx_byte_write(viu_mgr,0x2A,0x00);
	tp28xx_byte_write(viu_mgr,0x2B,0x00);
	tp28xx_byte_write(viu_mgr,0x2C,0x00);
	tp28xx_byte_write(viu_mgr,0x2D,0x00);
	tp28xx_byte_write(viu_mgr,0x2E,0x00);
	tp28xx_byte_write(viu_mgr,0x2F,0x00);

	tp28xx_byte_write(viu_mgr,0x30,0x00);
	tp28xx_byte_write(viu_mgr,0x31,0x00);
	tp28xx_byte_write(viu_mgr,0x32,0x00);
	tp28xx_byte_write(viu_mgr,0x33,0x00);
	tp28xx_byte_write(viu_mgr,0x34,0x55);
	tp28xx_byte_write(viu_mgr,0x35,0x55);
	tp28xx_byte_write(viu_mgr,0x36,0x55);
	tp28xx_byte_write(viu_mgr,0x37,0x20);
	tp28xx_byte_write(viu_mgr,0x38,0x38);
	tp28xx_byte_write(viu_mgr,0x39,0x88);
	tp28xx_byte_write(viu_mgr,0x3A,0x88);
	tp28xx_byte_write(viu_mgr,0x3B,0x08);
	tp28xx_byte_write(viu_mgr,0x3C,0x00);
	tp28xx_byte_write(viu_mgr,0x3D,0x01);
	tp28xx_byte_write(viu_mgr,0x3E,0x00);
	tp28xx_byte_write(viu_mgr,0x3F,0x00);

	tp28xx_byte_write(viu_mgr,0x40,0x40);
	tp28xx_byte_write(viu_mgr,0x41,0x02);
	tp28xx_byte_write(viu_mgr,0x42,0x80);
	tp28xx_byte_write(viu_mgr,0x43,0x02);
	tp28xx_byte_write(viu_mgr,0x44,0x80);
	tp28xx_byte_write(viu_mgr,0x45,0x02);
	tp28xx_byte_write(viu_mgr,0x46,0x80);
	tp28xx_byte_write(viu_mgr,0x47,0x02);
	tp28xx_byte_write(viu_mgr,0x48,0x80);
	tp28xx_byte_write(viu_mgr,0x49,0x02);
	tp28xx_byte_write(viu_mgr,0x4A,0x80);

//	dump_tp_reg(viu_mgr);
	return 0;
}
EXPORT_SYMBOL(tp28xx_audio_init);

int tp28xx_tmp_test(int caseid)
{
	struct viu_i2c_mgr *viu_mgr;
	int fps=TP2802_1080P25;
	d_inf(D_INF_INFO,"tp28xx_tmp_test:%d\n",caseid);
    viu_mgr = viu_i2c_client_init_tp(0);
	tp2802_set_reg_page(viu_mgr, CH_ALL);
	if(caseid == 0){
		fps=TP2802_1080P25;
		tp2802_set_work_mode_1080p25(viu_mgr);
	}else{
		fps=TP2802_1080P30;
		tp2802_set_work_mode_1080p30(viu_mgr);
	}
	//tp28xx_byte_write(viu_mgr,0x40,0x0);
	tp28xx_byte_write(viu_mgr,0xa7,0x1);
	tp28xx_byte_write(viu_mgr,0xa7,0x0);
	tp28xx_byte_write(viu_mgr,0x7,0xc0);
	tp28xx_byte_write(viu_mgr,0x6,0x32);
	tp28xx_byte_write(viu_mgr,0x3a,0x22);
	tp28xx_byte_write(viu_mgr,0x14,0x2);


	tp28xx_byte_write(viu_mgr,0x27,0x2d);
	tp28xx_byte_write(viu_mgr,0x36,0x66);
	tp28xx_byte_write(viu_mgr,0x38,0x0);
	tp28xx_byte_write(viu_mgr,0x80,0x52);
	tp28xx_byte_write(viu_mgr,0x81,0x10);
	tp28xx_byte_write(viu_mgr,0x82,0x18);
	tp28xx_byte_write(viu_mgr,0x83,0x4a);
	tp28xx_byte_write(viu_mgr,0x84,0x14);
	tp28xx_byte_write(viu_mgr,0x88,0x58);
	tp28xx_byte_write(viu_mgr,0x7,0xc0);
	tp28xx_byte_write(viu_mgr,0x14,0x2);
	tp28xx_byte_write(viu_mgr,0x2,0xc8);
	tp28xx_byte_write(viu_mgr,0xc,0x3);
	tp28xx_byte_write(viu_mgr,0xd,0x50);
	tp28xx_byte_write(viu_mgr,0x2b,0x60);
	tp28xx_byte_write(viu_mgr,0x35,0x45);
	tp28xx_byte_write(viu_mgr,0x39,0xc);
	tp28xx_byte_write(viu_mgr,0xf5,0xf0);
	tp28xx_byte_write(viu_mgr,0x47,0x0);
	tp28xx_byte_write(viu_mgr,0x46,0x0);

	//tp28xx_byte_write(viu_mgr,0x40,0x0);
	tp28xx_byte_write(viu_mgr,0x80,0x0);
	tp28xx_byte_write(viu_mgr,0x81,0x0);
	tp28xx_byte_write(viu_mgr,0x82,0x0);
	tp28xx_byte_write(viu_mgr,0x83,0x0);
	tp28xx_byte_write(viu_mgr,0x84,0x0);
	tp28xx_byte_write(viu_mgr,0x85,0x0);
	tp28xx_byte_write(viu_mgr,0x86,0x0);
	tp28xx_byte_write(viu_mgr,0x87,0x0);
	tp28xx_byte_write(viu_mgr,0x88,0x0);
	//tp28xx_byte_write(viu_mgr,0x40,0x0);
	tp28xx_byte_write(viu_mgr,0x6f,0x0);
	tp28xx_byte_write(viu_mgr,0xa7,0x3);
	tp28xx_byte_write(viu_mgr,0xa8,0x0);
	tp28xx_byte_write(viu_mgr,0xc9,0x0);
	tp28xx_byte_write(viu_mgr,0xca,0x0);
	tp28xx_byte_write(viu_mgr,0xcb,0x7);
	tp28xx_byte_write(viu_mgr,0xcc,0x8);
	tp28xx_byte_write(viu_mgr,0xcd,0x0);
	tp28xx_byte_write(viu_mgr,0xce,0x0);
	tp28xx_byte_write(viu_mgr,0xcf,0x4);
	tp28xx_byte_write(viu_mgr,0xd0,0x0);
	tp28xx_byte_write(viu_mgr,0xd1,0x0);
	tp28xx_byte_write(viu_mgr,0xd2,0x60);
	tp28xx_byte_write(viu_mgr,0xd3,0x10);
	tp28xx_byte_write(viu_mgr,0xd4,0x6);
	tp28xx_byte_write(viu_mgr,0xd5,0xbe);
	tp28xx_byte_write(viu_mgr,0xd6,0x39);
	tp28xx_byte_write(viu_mgr,0xd7,0x27);
	//tp28xx_byte_write(viu_mgr,0x40,0x0);
	tp28xx_byte_write(viu_mgr,0xa7,0x3);
	tp28xx_byte_write(viu_mgr,0xa7,0x3);

	//tp28xx_byte_write(viu_mgr,0x40,0x0);
	tp28xx_byte_write(viu_mgr,0xa7,0x3);
	tp28xx_byte_write(viu_mgr,0xa7,0x3);

	tp28xx_byte_write(viu_mgr,0x10,0x0);
	tp28xx_byte_write(viu_mgr,0x11,0x40);
	tp28xx_byte_write(viu_mgr,0x12,0x40);
	tp28xx_byte_write(viu_mgr,0x13,0x0);
	tp28xx_byte_write(viu_mgr,0x14,0x2);
	//tp2802_set_video_mode(viu_mgr, fps, CH_ALL, stdard);
	return 0;
}

int tp28xx_tmp_test_2(int caseid)
{
	struct viu_i2c_mgr *viu_mgr;
	d_inf(D_INF_INFO,"tp28xx_tmp_test_2:%d\n",caseid);
    viu_mgr = viu_i2c_client_init_tp(0);
	if(caseid == 0){
		int fps=TP2802_1080P25;
		tp2802_set_reg_page(viu_mgr, CH_ALL);
		fps=TP2802_1080P25;
		tp2802_set_work_mode_1080p25(viu_mgr);
		tp28xx_byte_write(viu_mgr,0x40,0x0);
		tp28xx_byte_write(viu_mgr,0x20,0x30);
		tp28xx_byte_write(viu_mgr,0x21,0x84);
		tp28xx_byte_write(viu_mgr,0x22,0x36);
		tp28xx_byte_write(viu_mgr,0x23,0x3c);
		tp28xx_byte_write(viu_mgr,0x25,0xff);
		tp28xx_byte_write(viu_mgr,0x27,0x2d);
		tp28xx_byte_write(viu_mgr,0x26,0x5);
		tp28xx_byte_write(viu_mgr,0x28,0x0);
		tp28xx_byte_write(viu_mgr,0x2a,0x30);
		tp28xx_byte_write(viu_mgr,0x2c,0xa);
		tp28xx_byte_write(viu_mgr,0x2d,0x30);
		tp28xx_byte_write(viu_mgr,0x2e,0x70);
		tp28xx_byte_write(viu_mgr,0x30,0x48);
		tp28xx_byte_write(viu_mgr,0x31,0xbb);
		tp28xx_byte_write(viu_mgr,0x32,0x2e);
		tp28xx_byte_write(viu_mgr,0x33,0x90);
		tp28xx_byte_write(viu_mgr,0x35,0x5);
		tp28xx_byte_write(viu_mgr,0x36,0xdc);
		tp28xx_byte_write(viu_mgr,0x3e,0x0);
		tp28xx_byte_write(viu_mgr,0x2,0xc8);
		tp28xx_byte_write(viu_mgr,0x15,0x3);
		tp28xx_byte_write(viu_mgr,0x16,0xd2);
		tp28xx_byte_write(viu_mgr,0x17,0x80);
		tp28xx_byte_write(viu_mgr,0x18,0x29);
		tp28xx_byte_write(viu_mgr,0x19,0x38);
		tp28xx_byte_write(viu_mgr,0x1a,0x47);
		tp28xx_byte_write(viu_mgr,0x1c,0xa);
		tp28xx_byte_write(viu_mgr,0x27,0x2d);
		tp28xx_byte_write(viu_mgr,0x36,0x66);
		tp28xx_byte_write(viu_mgr,0x38,0x0);
		tp28xx_byte_write(viu_mgr,0x1d,0x50);
		tp28xx_byte_write(viu_mgr,0x80,0x52);
		tp28xx_byte_write(viu_mgr,0x81,0x10);
		tp28xx_byte_write(viu_mgr,0x82,0x18);
		tp28xx_byte_write(viu_mgr,0x83,0x4a);
		tp28xx_byte_write(viu_mgr,0x84,0x14);
		tp28xx_byte_write(viu_mgr,0x88,0x58);
	}else
	{
		tp28xx_byte_write(viu_mgr,0x35,0x45);
	}
	return 0;
}
int tp28xx_tmp_test_3(int caseid)
{
	struct viu_i2c_mgr *viu_mgr;
	pr_info("tp28xx_tmp_test_3:%d\n",caseid);
    viu_mgr = viu_i2c_client_init_tp(0);
	if(caseid == 0){
		tp28xx_byte_write(viu_mgr,0x40,0x0);
		tp28xx_byte_write(viu_mgr,0x35,0x5);
		tp28xx_byte_write(viu_mgr,0x1a,0x47);
	}else{
		tp28xx_byte_write(viu_mgr,0x35,0x45);
	}
	return 0;
}