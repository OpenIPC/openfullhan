
#ifndef VIU_REG_H_
#define VIU_REG_H_
#include <linux/types.h>
#include "viu_lld_interface.h"
#include "viu_proc.h"

#define write32(addr, val) (*(volatile unsigned int *)(addr) = (val))
#define read32(addr) (*(volatile unsigned int *)(addr))

#define write64(addr, val) (*(volatile unsigned long long *)(addr) = (val))
#define read64(addr) (*(volatile unsigned long long *)(addr))


#if 1
//note align upper
#define ALIGN_TO(x, iAlign) ( (((unsigned int)(x)) + (iAlign) - 1) & (~((iAlign) - 1)) )
#else
//note align low
#define ALIGN_TO(_x, _a)	((((_x))) / (_a) * (_a))
#endif

//reg offset
#define CH_BASE(x)				((x + 1) << 8)
#define VIU_VER_INFO                 (0x0000)//Ronly
#define VIU_PKG_CMD                  (0x0004)
#define VIU_INT_STA0                 (0x0008)
	#define VIU_INT_INTSYNC_CH0			BIT(0)
	#define VIU_INT_INTSYNC_CH1			BIT(1)
	#define VIU_INT_INTSYNC_CH2 		BIT(2)
	#define VIU_INT_INTSYNC_CH3 		BIT(3)
	#define VIU_INT_INTSYNC_CH4			BIT(4)
	#define VIU_INT_INTSYNC_CH5			BIT(5)
	#define VIU_INT_INTSYNC_CH6 		BIT(6)
	#define VIU_INT_INTSYNC_CH7 		BIT(7)
	#define VIT_INT_INTSYNC_ALL			(0x000000ff)
	#define VIU_INT_INTLOSTSYNC_CH0 	BIT(16)
	#define VIU_INT_INTLOSTSYNC_CH1 	BIT(17)
	#define VIU_INT_INTLOSTSYNC_CH2 	BIT(18)
	#define VIU_INT_INTLOSTSYNC_CH3 	BIT(19)
	#define VIU_INT_INTLOSTSYNC_CH4 	BIT(20)
	#define VIU_INT_INTLOSTSYNC_CH5 	BIT(21)
	#define VIU_INT_INTLOSTSYNC_CH6 	BIT(22)
	#define VIU_INT_INTLOSTSYNC_CH7 	BIT(23)
	#define VIT_INT_INTLOSTSYNC_ALL 		(0x00ff0000)
#define VIU_INT_STA1                 (0x000c)
	#define VIU_INT_INTPICMOD_CH0 		BIT(0)
	#define VIU_INT_INTPICMOD_CH1 		BIT(1)
	#define VIU_INT_INTPICMOD_CH2 		BIT(2)
	#define VIU_INT_INTPICMOD_CH3 		BIT(3)
	#define VIU_INT_INTPICMOD_CH4 		BIT(4)
	#define VIU_INT_INTPICMOD_CH5 		BIT(5)
	#define VIU_INT_INTPICMOD_CH6 		BIT(6)
	#define VIU_INT_INTPICMOD_CH7 		BIT(7)
	#define VIU_INT_INTPICMOD_ALL (0x000000ff)
	#define VIU_INT_INTOUTBUFOVER 		BIT(16)
	#define VIU_INT_INTDLLLOCK0 		BIT(20)
	#define VIU_INT_INTDLLLOCK1 		BIT(21)
	#define VIU_INT_INTCAPOVER0 		BIT(24)
	#define VIU_INT_INTCAPOVER1 		BIT(25)
#define VIU_INT_STA2                 (0x0010)
	#define VIU_INT_INTLINEOVF_CH0 		BIT(0)
	#define VIU_INT_INTLINEOVF_CH1 		BIT(1)
	#define VIU_INT_INTLINEOVF_CH2 		BIT(2)
	#define VIU_INT_INTLINEOVF_CH3 		BIT(3)
	#define VIU_INT_INTLINEOVF_CH4 		BIT(4)
	#define VIU_INT_INTLINEOVF_CH5 		BIT(5)
	#define VIU_INT_INTLINEOVF_CH6 		BIT(6)
	#define VIU_INT_INTLINEOVF_CH7 		BIT(7)
	#define VIU_INT_INTLINEOVF_ALL    (0x000000ff)
	#define VIU_INT_INTFIELDOVF_CH0 	BIT(16)
	#define VIU_INT_INTFIELDOVF_CH1 	BIT(17)
	#define VIU_INT_INTFIELDOVF_CH2 	BIT(18)
	#define VIU_INT_INTFIELDOVF_CH3 	BIT(19)
	#define VIU_INT_INTFIELDOVF_CH4 	BIT(20)
	#define VIU_INT_INTFIELDOVF_CH5 	BIT(21)
	#define VIU_INT_INTFIELDOVF_CH6 	BIT(22)
	#define VIU_INT_INTFIELDOVF_CH7 	BIT(23)
	#define VIT_INT_INTFIELDOVF_ALL 	(0x00ff0000)
#define VIU_INT_STA3                 (0x0014)
	#define VIU_INT_INTSOF_CH0 		BIT(0)
	#define VIU_INT_INTSOF_CH1 		BIT(1)
	#define VIU_INT_INTSOF_CH2 		BIT(2)
	#define VIU_INT_INTSOF_CH3 		BIT(3)
	#define VIU_INT_INTSOF_CH4 		BIT(4)
	#define VIU_INT_INTSOF_CH5 		BIT(5)
	#define VIU_INT_INTSOF_CH6 		BIT(6)
	#define VIU_INT_INTSOF_CH7 		BIT(7)
	#define VIU_INT_INTSOF_ALL	  (0x000000ff)
	#define VIU_INT_INTEOF_CH0 	BIT(16)
	#define VIU_INT_INTEOF_CH1 	BIT(17)
	#define VIU_INT_INTEOF_CH2 	BIT(18)
	#define VIU_INT_INTEOF_CH3 	BIT(19)
	#define VIU_INT_INTEOF_CH4 	BIT(20)
	#define VIU_INT_INTEOF_CH5 	BIT(21)
	#define VIU_INT_INTEOF_CH6 	BIT(22)
	#define VIU_INT_INTEOF_CH7 	BIT(23)
	#define VIT_INT_INTEOF_ALL 	(0x00ff0000)

#define VIU_INT_MASK0                (0x0018)
#define VIU_INT_MASK1                (0x001c)
#define VIU_INT_MASK2                (0x0020)
#define VIU_INT_MASK3                (0x0024)
#define VIU_INT_ENABLE0              (0x0028)
#define VIU_INT_ENABLE1              (0x002c)
#define VIU_INT_ENABLE2              (0x0030)
#define VIU_INT_ENABLE3              (0x0034)
#define VIU_DMU_WBUF_CFG0            (0x0038)
#define VIU_DMU_WBUF_CFG1            (0x003c)
#define VIU_DMU_PRIORITY             (0x0040)
#define VIU_USER0                    (0x0044)
#define VIU_USER1                    (0x0048)
#define VIU_USER2                    (0x004c)
#define VIU_USER3                    (0x0050)
#define VIU_USER4                    (0x0054)
#define VIU_PORT0_CAP                (0x0058)
#define VIU_PORT1_CAP                (0x005c)
#define VIU_DLL0_IN_CTRL             (0x0068)
#define VIU_DLL1_IN_CTRL             (0x006c)
#define VIU_DLL0_IN_INFO             (0x0078)
#define VIU_DLL1_IN_INFO             (0x007c)
#define VIU_DLL0_OUT_STATUS          (0x0088)//Ronly
#define VIU_DLL1_OUT_STATUS          (0x008c)//Ronly
#define VIU_PORT_CFG                 (0x0098)
#define VIU_PORT_STATUS              (0x009c)//Ronly
#define VIU_CH_ENABLE                (0x00a0)
#define VIU_CLK_ENABLE               (0x00a4)
#define VIU_PKG0_ADDR                (0x00a8)
#define VIU_PKG1_ADDR                (0x00ac)
#define VIU_PKG2_ADDR                (0x00b0)
#define VIU_PKG3_ADDR                (0x00b4)
#define VIU_PKG4_ADDR                (0x00b8)
#define VIU_PKG5_ADDR                (0x00bc)
#define VIU_PKG6_ADDR                (0x00c0)
#define VIU_PKG7_ADDR                (0x00c4)
#define VIU_PKG0_ADDR_CUR            (0x00c8)//Ronly
#define VIU_PKG1_ADDR_CUR            (0x00cc)//Ronly
#define VIU_PKG2_ADDR_CUR            (0x00d0)//Ronly
#define VIU_PKG3_ADDR_CUR            (0x00d4)//Ronly
#define VIU_PKG4_ADDR_CUR            (0x00d8)//Ronly
#define VIU_PKG5_ADDR_CUR            (0x00dc)//Ronly
#define VIU_PKG6_ADDR_CUR            (0x00e0)//Ronly
#define VIU_PKG7_ADDR_CUR            (0x00e4)//Ronly
#define VIU_WBUF_QOS_TH            (0x00e8)
#define VIU_RBUF_QOS_TH            (0x00ec)



#define VIU_MODE_CFG_CH(x)             (CH_BASE(x) + 0x00)
	#define VIU_MODE_CFG_CH_SHOW_MODE_ON	BIT(16)
#define VIU_STATUS_CH(x)               (CH_BASE(x) + 0x04)//Ronly
#define VIU_WIDTH_CH(x)                (CH_BASE(x) + 0x08)//Ronly
#define VIU_HEIGH_CH(x)                (CH_BASE(x) + 0x0c)//Ronly
#define VIU_MOD_NUM_CH(x)              (CH_BASE(x) + 0x10)
#define VIU_PIC_CNT_CH(x)              (CH_BASE(x) + 0x14)//Ronly
#define VIU_INPUT_CFG_CH(x)            (CH_BASE(x) + 0x18)
#define VIU_OUTPUT_CFG_CH(x)           (CH_BASE(x) + 0x1c)
#define VIU_FRAME_CTRL_CH(x)           (CH_BASE(x) + 0x20)
#define VIU_RCV_MASK0_CH(x)            (CH_BASE(x) + 0x24)
#define VIU_RCV_MASK1_CH(x)            (CH_BASE(x) + 0x28)
#define VIU_FIELD_THD_CH(x)            (CH_BASE(x) + 0x2c)
#define VIU_DS_CH(x)                   (CH_BASE(x) + 0x30)
#define VIU_CROP_X_CH(x)               (CH_BASE(x) + 0x34)
#define VIU_CROP_YPOS_CH(x)            (CH_BASE(x) + 0x38)
#define VIU_CROP_HEIGH_CH(x)           (CH_BASE(x) + 0x3c)
#define VIU_SCL_XPHASE_CH(x)           (CH_BASE(x) + 0x40)
#define VIU_SCL_XRATIO_CH(x)           (CH_BASE(x) + 0x44)
#define VIU_SCL_SIZE_CH(x)             (CH_BASE(x) + 0x48)
#define VIU_BLOCK0_START_CH(x)         (CH_BASE(x) + 0x4c)
#define VIU_BLOCK1_START_CH(x)         (CH_BASE(x) + 0x50)
#define VIU_BLOCK2_START_CH(x)         (CH_BASE(x) + 0x54)
#define VIU_BLOCK3_START_CH(x)         (CH_BASE(x) + 0x58)
#define VIU_BLOCK0_SIZE_CH(x)          (CH_BASE(x) + 0x5c)
#define VIU_BLOCK1_SIZE_CH(x)          (CH_BASE(x) + 0x60)
#define VIU_BLOCK2_SIZE_CH(x)          (CH_BASE(x) + 0x64)
#define VIU_BLOCK3_SIZE_CH(x)          (CH_BASE(x) + 0x68)
#define VIU_BLOCK0_COLOR_CH(x)         (CH_BASE(x) + 0x6c)
#define VIU_BLOCK1_COLOR_CH(x)         (CH_BASE(x) + 0x70)
#define VIU_BLOCK2_COLOR_CH(x)         (CH_BASE(x) + 0x74)
#define VIU_BLOCK3_COLOR_CH(x)         (CH_BASE(x) + 0x78)
#define VIU_Y_SUM_CH(x)                (CH_BASE(x) + 0x7c)//Ronly
#define VIU_DEBUG_SIZE_CH(x)           (CH_BASE(x) + 0x80)//Ronly

#define VIU_EC0_1D_GLD_INFO          (0x1100)
#define VIU_EC0_1D_RC_CFG0           (0x110c)
#define VIU_EC0_1D_RC_CFG1           (0x1110)
#define VIU_EC0_1D_RC_CFG2           (0x1114)
#define VIU_EC0_1D_RC_CFG3           (0x1118)
#define VIU_EC0_1D_RC_CFG4           (0x111c)
#define VIU_EC0_1D_DBG_REG           (0x1188)//Ronly
#define VIU_EC0_CFG_BYPASS           (0x118c)
#define VIU_EC0_Y0_ADDR             (0x1190)
#define VIU_EC0_Y1_ADDR             (0x1194)
#define VIU_EC0_Y2_ADDR             (0x1198)
#define VIU_EC0_Y3_ADDR             (0x119c)
#define VIU_EC0_Y4_ADDR             (0x11a0)
#define VIU_EC0_Y5_ADDR             (0x11a4)
#define VIU_EC0_Y6_ADDR             (0x11a8)
#define VIU_EC0_Y7_ADDR             (0x11ac)
#define VIU_EC0_C0_ADDR             (0x11b0)
#define VIU_EC0_C1_ADDR             (0x11b4)
#define VIU_EC0_C2_ADDR             (0x11b8)
#define VIU_EC0_C3_ADDR             (0x11bc)
#define VIU_EC0_C4_ADDR             (0x11c0)
#define VIU_EC0_C5_ADDR             (0x11c4)
#define VIU_EC0_C6_ADDR             (0x11c8)
#define VIU_EC0_C7_ADDR             (0x11cc)
#define VIU_EC0_STRIDE0              (0x11d0)
#define VIU_EC0_STRIDE1              (0x11d4)
#define VIU_EC0_STRIDE2              (0x11d8)
#define VIU_EC0_STRIDE3              (0x11dc)
#define VIU_EC0_STRIDE4              (0x11e0)
#define VIU_EC0_STRIDE5              (0x11e4)
#define VIU_EC0_STRIDE6              (0x11e8)
#define VIU_EC0_STRIDE7              (0x11ec)
#define VIU_EC0_STRIDE(x)            (VIU_EC0_STRIDE0 + (x<<2))
#define VIU_EC0_CLEAR                (0x11f0)
#define VIU_CH_PTS                   (0x1300)//Ronly

#define VIU_REG_LIST_SIZE 	0x20000
#define VIU_REG_NAME_SIZE 	64


typedef struct {
	uint32_t addr;
	uint32_t value;
	char name[VIU_REG_NAME_SIZE];
}viu_reg_t;

typedef struct {
	uint32_t index;
	viu_reg_t list[VIU_REG_LIST_SIZE];
}viu_reg_list_t;

typedef union
{
	struct
	{
		unsigned int version                  :32;
	}bit;
	unsigned int dw;
} viu_ver;

typedef union
{
	struct
	{
		unsigned int pkgmode                  :2;
		unsigned int reserved_31_2            :30;
	}bit;
	unsigned int dw;
} viu_pkg_cmd;

typedef union
{
	struct
	{
		unsigned int intsync                  :8;
		unsigned int reserved_15_8            :8;
		unsigned int intlostsync              :8;
		unsigned int reserved_31_24           :8;
	}bit;
	unsigned int dw;
} viu_int_sta0;

typedef union
{
	struct
	{
		unsigned int intpicmod                :8;
		unsigned int reserved_15_8            :8;
		unsigned int intoutbufover            :1;
		unsigned int reserved_19_17           :3;
		unsigned int intdlllock0              :1;
		unsigned int intdlllock1              :1;
		unsigned int reserved_23_22           :2;
		unsigned int intcapover0              :1;
		unsigned int intcapover1              :1;
		unsigned int reserved_27_26           :2;
		unsigned int reserved_31_28           :4;
	}bit;
	unsigned int dw;
} viu_int_sta1;

typedef union
{
	struct
	{
		unsigned int intlineovf               :8;
		unsigned int reserved_15_8            :8;
		unsigned int intfieldovf              :8;
		unsigned int reserved_31_24           :8;
	}bit;
	unsigned int dw;
} viu_int_sta2;

typedef union
{
	struct
	{
		unsigned int intpicstart              :8;
		unsigned int reserved_15_8            :8;
		unsigned int intpicend                :8;
		unsigned int reserved_31_24           :8;
	}bit;
	unsigned int dw;
} viu_int_sta3;

typedef union
{
	struct
	{
		unsigned int intsyncmask              :8;
		unsigned int reserved_15_8            :8;
		unsigned int intlostsyncmask          :8;
		unsigned int reserved_31_24           :8;
	}bit;
	unsigned int dw;
} viu_int_mask0;

typedef union
{
	struct
	{
		unsigned int intpicmodmask            :16;
		unsigned int intoutbufovermask        :1;
		unsigned int reserved_19_17           :3;
		unsigned int intdlllock0mask          :1;
		unsigned int intdlllock1mask          :1;
		unsigned int intdlllock2mask          :1;
		unsigned int intdlllock3mask          :1;
		unsigned int intcapover0mask          :1;
		unsigned int intcapover1mask          :1;
		unsigned int intcapover2mask          :1;
		unsigned int intcapover3mask          :1;
		unsigned int reserved_31_28           :4;
	}bit;
	unsigned int dw;
} viu_int_mask1;

typedef union
{
	struct
	{
		unsigned int intlineovfmask           :16;
		unsigned int intfieldovfmask          :16;
	}bit;
	unsigned int dw;
} viu_int_mask2;

typedef union
{
	struct
	{
		unsigned int intpicstartmask          :16;
		unsigned int intpicendmask            :16;
	}bit;
	unsigned int dw;
} viu_int_mask3;

typedef union
{
	struct
	{
		unsigned int intsyncen                :16;
		unsigned int intlostsyncen            :16;
	}bit;
	unsigned int dw;
} viu_int_enable0;

typedef union
{
	struct
	{
		unsigned int intpicmoden              :16;
		unsigned int intoutbufoveren          :1;
		unsigned int reserved_19_17           :3;
		unsigned int intdlllock0en            :1;
		unsigned int intdlllock1en            :1;
		unsigned int intdlllock2en            :1;
		unsigned int intdlllock3en            :1;
		unsigned int intcapover0en            :1;
		unsigned int intcapover1en            :1;
		unsigned int intcapover2en            :1;
		unsigned int intcapover3en            :1;
		unsigned int reserved_31_28           :4;
	}bit;
	unsigned int dw;
} viu_int_enable1;

typedef union
{
	struct
	{
		unsigned int intlineovfen             :16;
		unsigned int intfieldovfen            :16;
	}bit;
	unsigned int dw;
} viu_int_enable2;

typedef union
{
	struct
	{
		unsigned int intpicstarten            :16;
		unsigned int intpicenden              :16;
	}bit;
	unsigned int dw;
} viu_int_enable3;

typedef union
{
	struct
	{
		unsigned int pos0                     :8;
		unsigned int pos1                     :8;
		unsigned int pos2                     :8;
		unsigned int pos3                     :8;
	}bit;
	unsigned int dw;
} viu_dmu_wbuf_cfg0;

typedef union
{
	struct
	{
		unsigned int pos4                     :8;
		unsigned int pos5                     :8;
		unsigned int pos6                     :8;
		unsigned int pos7                     :8;
	}bit;
	unsigned int dw;
} viu_dmu_wbuf_cfg1;

typedef union
{
	struct
	{
		unsigned int info                     :32;
	}bit;
	unsigned int dw;
} viu_dmu_priority;

typedef union
{
	struct
	{
		unsigned int testmode_en                 :1;
        unsigned int reserved_31_1            :31;
	}bit;
	unsigned int dw;
} viu_user0;

typedef union
{
	struct
	{
		unsigned int picallwidth              :16;
		unsigned int picallheigh              :16;
	}bit;
	unsigned int dw;
} viu_user1;

typedef union
{
	struct
	{
		unsigned int picactwidth              :16;
        unsigned int picactheigh              :16;
	}bit;
	unsigned int dw;
} viu_user2;

typedef union
{
	struct
	{
		unsigned int capen                    :1;
		unsigned int reserved_3_1             :3;
		unsigned int edgemode                 :1;
		unsigned int reserved_7_5             :3;
		unsigned int dllclksel                :1;
		unsigned int reserved_11_9            :3;
		unsigned int dllclkgate               :1;
		unsigned int reserved_15_13           :3;
		unsigned int dllbypass                :1;
		unsigned int reserved_19_17           :3;
		unsigned int dataclksel               :1;
		unsigned int reserved_23_21           :3;
		unsigned int dataclkgate              :1;
		unsigned int reserved_30_25           :6;
		unsigned int reverseData              :1;
	}bit;
	unsigned int dw;
} viu_port_cap;

typedef union
{
	struct
	{
		unsigned int param_dll_start_point	  :8;
		unsigned int phase_dll_start_point	  :3;
		unsigned int param_dll_bypass_mode	  :1;
		unsigned int dll_rst_n				  :1;
		unsigned int resync_dll				  :1;
		unsigned int lp_ls_phy_en_n			  :1;
		unsigned int reserved_31_15           :17;
	}bit;
	unsigned int dw;
} viu_dll_in_ctrl;

typedef union
{
	struct
	{
		unsigned int data_clk_delay           :32;
	}bit;
	unsigned int dw;
} viu_dll_in_data_clk_delay;

typedef union
{
	struct
	{
		unsigned int dll_lock                 :1;
		unsigned int dll_locked_mode		  :2;
		unsigned int reserved_7_3			  :5;
		unsigned int dll_lock_value			  :8;
		unsigned int reserved_23_16			  :8;
		unsigned int decoder_out			  :8;
	}bit;
	unsigned int dw;
} viu_dll_out_status;

typedef union
{
	struct
	{
		unsigned char modeautodet_p0			  :1;
		unsigned char interleavemode_p0		  	  :1;
		unsigned char muxmode_p0				  :2;
		unsigned char ch2mode_p0				  :2;
		unsigned char ch4mode_p0				  :2;
		unsigned char modeautodet_p1			  :1;
		unsigned char interleavemode_p1		      :1;
		unsigned char muxmode_p1				  :2;
		unsigned char ch2mode_p1				  :2;
		unsigned char ch4mode_p1				  :2;
		unsigned int reserved_31_16               :16;
	}bit;
	unsigned int dw;
} viu_port_cfg;


typedef union
{
	struct
	{
		unsigned int info                     :32;
	}bit;
	unsigned int dw;
} viu_pkg_addr;

typedef union
{
	struct
	{
		unsigned int info                     :32;
	}bit;
	unsigned int dw;
} viu_pkg_addr_cur;

typedef union
{
	struct
	{
		unsigned int force_sync				  :1;
		unsigned int force_interlace		  :1;
		unsigned int mode_det_en			  :1;
		unsigned int size_det_en			  :1;
		unsigned int mode_check				  :1;
		unsigned int size_check				  :1;
		unsigned int av_verify				  :1;
		unsigned int av_det_en				  :1;
		unsigned int reserved_9_8			  :2;
		unsigned int reserved_15_10			  :6;
		unsigned int immed_regup			  :1;
		unsigned int reserved_31_17			  :15;
	}bit;
	unsigned int dw;
} viu_ch_mode_cfg;

typedef union
{
	struct
	{
		unsigned int sync                     :1;
		unsigned int inmode                   :1;
		unsigned int vdet                     :1;
		unsigned int fldcur                   :1;
		unsigned int linecnt                  :12;
		unsigned int spridx                   :5;
		unsigned int ptsidx                   :2;
		unsigned int reserved_23_23           :1;
		unsigned int bufidx                   :8;
	}bit;
	unsigned int dw;
} viu_ch_status;

typedef union
{
	struct
	{
		unsigned int picwidth                 :16;
		unsigned int outwidth                 :16;
	}bit;
	unsigned int dw;
} viu_ch_width;

typedef union
{
	struct
	{
		unsigned int oddheigh                 :16;
		unsigned int evenheigh                :16;
	}bit;
	unsigned int dw;
} viu_ch_heigh;

typedef union
{
	struct
	{
		unsigned int picmodnum                :32;
	}bit;
	unsigned int dw;
} viu_ch_mod_num;

typedef union
{
	struct
	{
		unsigned int piccnt                   :32;
	}bit;
	unsigned int dw;
} viu_ch_pic_cnt;

typedef union
{
	struct
	{
		unsigned int in_width                 :1;
		unsigned int in_mode                  :1;
		unsigned int reserved_2_2             :1;
		unsigned int sync_mode                :1;
		unsigned int reserved_4_4             :1;
		unsigned int hs_pol                   :1;
		unsigned int vs_pol                   :1;
		unsigned int fld_pol                  :1;
		unsigned int interleaveseq            :1;
		unsigned int intlostsyncen            :1;
		unsigned int reserved_31_10           :22;
	}bit;
	unsigned int dw;
} viu_ch_input_cfg;

typedef union
{
	struct
	{
		unsigned int ch_out_en                :1;
		unsigned int ch_out_mode              :1;
		unsigned int bot_first                :1;
		unsigned int line_crop_en             :1;
		unsigned int col_crop_en              :1;
		unsigned int hsden                    :1;
		unsigned int ycsampmode               :2;
		unsigned int activethdmode            :1;
		unsigned int activelinemode           :1;
		unsigned int downsamplebypass         :1;
		unsigned int block0bypass             :1;
		unsigned int block1bypass             :1;
		unsigned int block2bypass             :1;
		unsigned int block3bypass             :1;
		unsigned int vdsen					  :1;
		unsigned int reserved_31_16           :16;
	}bit;
	unsigned int dw;
} viu_ch_output_cfg;

typedef union
{
	struct
	{
		unsigned int masklen                  :5;
		unsigned int enhrcven                 :1;
		unsigned int vdstable             :2;
		unsigned int outmodetable             :4;
		unsigned int hdstable                 :4;
		unsigned int samptable                :16;
	}bit;
	unsigned int dw;
} viu_ch_frame_ctrl;

typedef union
{
	struct
	{
		unsigned int picmask                 :32;
	}bit;
	unsigned int dw;
} viu_ch_rcv_mask;

typedef union
{
	struct
	{
		unsigned int oddthd                   :16;
		unsigned int eveehd                   :16;
	}bit;
	unsigned int dw;
} viu_ch_field_thd;

typedef union
{
	struct
	{
		unsigned int mode                     :1;
		unsigned int reserved_31_1            :31;
	}bit;
	unsigned int dw;
} viu_ch_ds;

typedef union
{
	struct
	{
		unsigned int startx                   :16;
		unsigned int width                    :16;
	}bit;
	unsigned int dw;
} viu_ch_crop_x;

typedef union
{
	struct
	{
		unsigned int startoddy                :16;
		unsigned int starteveny               :16;
	}bit;
	unsigned int dw;
} viu_ch_crop_ypos;

typedef union
{
	struct
	{
		unsigned int heigh                    :16;
		unsigned int reserved_31_16           :16;
	}bit;
	unsigned int dw;
} viu_ch_crop_heigh;

typedef union
{
	struct
	{
		unsigned int info                     :32;
	}bit;
	unsigned int dw;
} viu_ch_scl_xphase;

typedef union
{
	struct
	{
		unsigned int info                     :32;
	}bit;
	unsigned int dw;
} viu_ch_scl_xratio;

typedef union
{
	struct
	{
		unsigned int scloutwidth              :12;
		unsigned int reserved_31_12           :20;
	}bit;
	unsigned int dw;
} viu_ch_scl_size;

typedef union
{
	struct
	{
		unsigned int startx                   :12;
		unsigned int reserved_15_12           :4;
		unsigned int starty                   :12;
		unsigned int reserved_31_28           :4;
	}bit;
	unsigned int dw;
} viu_ch_block_start;

typedef union
{
	struct
	{
		unsigned int width                    :16;
		unsigned int heigh                    :16;
	}bit;
	unsigned int dw;
} viu_ch_block_size;

typedef union
{
	struct
	{
		unsigned int y                        :8;
		unsigned int cb                       :8;
		unsigned int cr                       :8;
		unsigned int reserved_31_24           :8;
	}bit;
	unsigned int dw;
} viu_ch_block_color;

typedef union
{
	struct
	{
		unsigned int ysum                     :32;
	}bit;
	unsigned int dw;
} viu_ch_y_sum;

typedef union
{
	struct
	{
		unsigned int info                     :32;
	}bit;
	unsigned int dw;
} viu_ch_debug_size;

typedef union
{
	struct
	{
		unsigned int cmpen                    :1;
		unsigned int onlyy                    :1;
		unsigned int bytemode                 :2;
		unsigned int reserved_31_4            :28;
	}bit;
	unsigned int dw;
} viu_ec_1d_gld;

typedef union
{
	struct
	{
		unsigned int reserved_15_0            :16;
		unsigned int bitsdiffthr0             :14;
		unsigned int reserved_31_30           :2;
	}bit;
	unsigned int dw;
} viu_ec_1d_rc_cfg0;

typedef union
{
	struct
	{
		unsigned int bitsdiffthr1             :14;
		unsigned int reserved_15_14           :2;
		unsigned int bitsdiffthr2             :14;
		unsigned int reserved_31_30           :2;
	}bit;
	unsigned int dw;
} viu_ec_1d_rc_cfg1;

typedef union
{
	struct
	{
		unsigned int rawbitpnt                :3;
		unsigned int reserved_15_3            :13;
		unsigned int smththr                  :8;
		unsigned int stillthr                 :8;
	}bit;
	unsigned int dw;
} viu_ec_1d_rc_cfg2;

typedef union
{
	struct
	{
		unsigned int smthpixnumthr            :5;
		unsigned int reserved_7_5             :3;
		unsigned int stillpixnumthr           :5;
		unsigned int reserved_15_13           :3;
		unsigned int smthpixnumblkthr         :8;
		unsigned int graydiffthr              :8;
	}bit;
	unsigned int dw;
} viu_ec_1d_rc_cfg3;

typedef union
{
	struct
	{
		unsigned int graypixnumthr            :6;
		unsigned int reserved_31_6            :26;
	}bit;
	unsigned int dw;
} viu_ec_1d_rc_cfg4;

typedef union
{
	struct
	{
		unsigned int glbstat                  :13;
		unsigned int reserved_31_13           :19;
	}bit;
	unsigned int dw;
} viu_ec_1d_dbg_reg;

typedef union
{
	struct
	{
		unsigned int ecch0bypass              :1;
		unsigned int ecch1bypass              :1;
		unsigned int ecch2bypass              :1;
		unsigned int ecch3bypass              :1;
		unsigned int ecch4bypass              :1;
		unsigned int ecch5bypass              :1;
		unsigned int ecch6bypass              :1;
		unsigned int ecch7bypass              :1;
		unsigned int mirch0bypass             :1;
		unsigned int mirch1bypass             :1;
		unsigned int mirch2bypass             :1;
		unsigned int mirch3bypass             :1;
		unsigned int mirch4bypass             :1;
		unsigned int mirch5bypass             :1;
		unsigned int mirch6bypass             :1;
		unsigned int mirch7bypass             :1;
		unsigned int reserved                 :16;
	}bit;
	unsigned int dw;
} viu_ec_cfg_bypass;

typedef union
{
	struct
	{
		unsigned int info                     :32;
	}bit;
	unsigned int dw;
} viu_ec_y_addrs;

typedef union
{
	struct
	{
		unsigned int info                     :32;
	}bit;
	unsigned int dw;
} viu_ec_c_addrs;

typedef union
{
	struct
	{
		int ystride                  :16;
		int cstride                  :16;
	}bit;
	unsigned int dw;
} viu_ec_stride;

typedef union
{
	struct
	{
		unsigned int clearsync                :1;
		unsigned int reserved_31_1            :31;
	}bit;
	unsigned int dw;
} viu_ec_clear;

typedef union
{
	struct
	{
		unsigned int info                     :32;
	}bit;
	unsigned int dw;
} viu_ch_pts;

uint32_t viu_reg_read(unsigned int reg);
void viu_reg_write(unsigned int reg, uint32_t val);
void viu_reg_write_mask(unsigned int reg, uint32_t val, uint32_t mask);
void viu_reg_set_bit(unsigned int reg, uint32_t val);
void viu_reg_clear_bit(unsigned int reg, uint32_t val);
void viu_reg_write_mask_nolog(unsigned int reg, uint32_t val, uint32_t mask);
void viu_reg_set_bit_nolog(unsigned int reg, uint32_t val);
void viu_reg_clear_bit_nolog(unsigned int reg, uint32_t val);
uint32_t viu_write(uint32_t offset,uint32_t value,uint8_t opt);
uint32_t viu_read(uint32_t offset,uint8_t opt);

void viu_set_chn_cfg_to_reg(viu_cfg_info *info,uint8_t opt,uint32_t chnopt_bitmap);
int viu_set_stream_chn(viu_cfg_info * cfg_info,uint8_t opt,uint32_t chnopt_bitmap,uint8_t on);
void viu_wait_stream_stop(viu_cfg_info * cfg_info,uint8_t opt,uint32_t chnopt_bitmap,int waitcnt);

void viu_disable_all_reg(uint8_t opt);
void viu_read_cur_pkg_reg(int ch_id,uint8_t opt);
void viu_read_ch_info(int ch_id,uint8_t opt);
void viu_read_ch_pts(uint8_t ch_id,uint8_t opt,uint8_t pts_id,uint32_t *pts_h,uint32_t *pts_l,uint32_t *matadata);
void viu_ch_shadowmode_en(int ch_id,uint8_t opt);
int viu_force_streamoff_chn(viu_cfg_info * cfg_info,uint8_t opt,uint32_t chnopt_bitmap);
int viu_set_chn_disirqmode(viu_cfg_info * cfg_info,uint8_t opt,uint32_t chnopt_bitmap,uint8_t on);
void viu_mirr_enc_bypass_cfg(viu_cfg_info *info,uint8_t opt);
void viu_ch_directmode_en(int ch_id,uint8_t opt);
void viu_ch_pkg_mode_en(void);
void viu_ch_addr_cfg(int ch_id,viu_ch_info	*ch_info,uint8_t opt,uint32_t y_addr,uint32_t c_addr);
void viu_ch_addr_stride_cfg(int ch_id,viu_ch_info	*ch_info,uint8_t opt,uint32_t y_addr,uint32_t c_addr);
void viu_ch_addr_cfg_nolog(int ch_id,viu_ch_info	*ch_info,uint8_t opt,viu_chn_shadow_info *shadow_info);
void viu_irq_reg_set(viu_int_info intinfo,uint8_t opt);
void viu_get_pts_maskidx(int ch_id,uint8_t opt,uint8_t *ptsidx,uint8_t *maskidx,uint8_t *field_e_o_flag);
void _viu_ch_block_cfg(int ch_id,viu_ch_info	*ch_info,uint8_t opt);
void viu_set_glb_cfg_to_reg(viu_cfg_info *info,uint8_t opt);
void viu_set_port_cfg_to_reg(viu_cfg_info *info,uint8_t opt,uint8_t port_id);
int viu_set_stream_port(viu_cfg_info * cfg_info,uint8_t opt,uint8_t port_id,uint8_t on);
uint32_t viu_get_ch_piccnt(int ch_id,uint8_t opt);
void viu_eco_clear(uint8_t opt);
int viu_read_detect_high(int ch_id,uint8_t opt,uint16_t cfg_h,uint8_t field_flag);
#endif /* VIU_REG_H_ */


