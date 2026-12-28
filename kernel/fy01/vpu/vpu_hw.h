/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The registers of the VPU, FY01's video post-processor: five scaled copies of
 * a picture (channels), with overlays, masks, noise reduction and compression.
 *
 * The CPU writes only a few registers. For each picture the VPU reads a
 * "package" from memory: runs of register values, each with a header that says
 * for which registers they are. A picture wider than 1920 is done in two
 * halves (blocks), and each has its own package.
 *
 * Molchip ships vpu.ko without source. This is new code after what that module
 * writes; the names of the registers and fields are ours.
 */
#ifndef __VPU_HW_H__
#define __VPU_HW_H__

#include <linux/types.h>

#define VPU_BLKS		2
#define VPU_CHNS		5
#define VPU_MAX_BLK_W		1920
#define VPU_RECTS		8	/* masks or logos of a channel */

/* Layouts of a picture */
enum vpu_fmt {
	VPU_FMT_RGB		= 0x00,
	VPU_FMT_1BPP		= 0x14,	/* these and up to 4444 are for logos */
	VPU_FMT_2BPP		= 0x15,
	VPU_FMT_4BPP		= 0x16,
	VPU_FMT_8BPP		= 0x17,
	VPU_FMT_4444		= 0x18,
	VPU_FMT_8888		= 0x19,
	VPU_FMT_1555		= 0x1a,
	VPU_FMT_565		= 0x1b,
	VPU_FMT_420		= 0x28,
	VPU_FMT_422		= 0x29,
	VPU_FMT_420_MB		= 0x2c,	/* macroblocks, for the encoder */
	VPU_FMT_422_1D		= 0x3d,	/* lines compressed one by one */
	VPU_FMT_422_SLICE	= 0x51,
	VPU_FMT_420_TILE	= 0x53,
	VPU_FMT_422_FIELD	= 0x54,	/* interlaced */
};

/* Sizes in percent of the plain picture */
#define VPU_RATE_NONE		100
#define VPU_RATE_SLICE		60
#define VPU_RATE_1D_128		50
#define VPU_RATE_1D_160		63
#define VPU_RATE_1D_192		75
#define VPU_RATE_TILE_192	50
#define VPU_RATE_TILE_224	59
#define VPU_RATE_TILE_256	67

#define VPU_SLICE_HEAD		64	/* before a compressed picture */

/* Registers the CPU writes or reads itself */
#define VPU_REGS_SIZE		0x975c
#define VPU_CTRL		0x0004
#define VPU_STATUS		0x0008	/* write 1 to clear */
#define  VPU_ST_DONE		BIT(0)
#define  VPU_ST_START		BIT(8)
#define  VPU_ST_SLICE_ERR	BIT(18)
#define VPU_IRQ_EN		0x000c
#define VPU_IRQ_MASK		0x0010
#define VPU_BUSY		0x0014
#define  VPU_BUSY_IDLE		0x3ffff8
#define  VPU_BUSY_ANY		0x003800	/* these do not matter */
#define VPU_LOGO_DMU0		0x0020
#define VPU_LOGO_DMU1		0x0040
#define VPU_CLK_GATE		0x0094
#define VPU_NEXT_PKG		0x00a0
#define VPU_YUV2RGB		0x0750
#define VPU_CPY_SUM1		0x087c
#define VPU_CPY_SUM0		0x0880
#define VPU_NR_REF_LEN		0x94e0
#define VPU_SLICE_LEN		0x9750

/* Registers in the package */
#define VPU_MODE0		0x00a4
#define  VPU_M0_GROUP		BIT(0)
#define  VPU_M0_IN_420		BIT(1)
#define  VPU_M0_IN_FIELD	BIT(2)
#define  VPU_M0_NR		BIT(3)
#define  VPU_M0_APC		BIT(4)
#define  VPU_M0_PURPLE		BIT(5)
#define  VPU_M0_GAMMA		BIT(6)
#define  VPU_M0_CHROMA		BIT(7)
#define  VPU_M0_LC		BIT(8)
#define  VPU_M0_HIST		BIT(24)
#define  VPU_M0_MEAN		BIT(25)
#define  VPU_M0_BGM		BIT(26)
#define  VPU_M0_CPY		BIT(27)
#define VPU_MODE1		0x00a8
#define VPU_IN_MODE		0x00ac
#define VPU_IN_SIZE		0x00b0
#define VPU_IN_STRIDE		0x00b4
#define VPU_IN_STRIDE2		0x00b8
#define VPU_IN_LUMA		0x00bc
#define VPU_IN_LUMA2		0x00c0
#define VPU_IN_CHROMA		0x00fc
#define VPU_IN_CHROMA2		0x0100
#define VPU_FMT_CTRL		0x0120
#define VPU_DEINT		0x0124
#define VPU_DEINT_LINE0		0x0144
#define VPU_DEINT_LINE1		0x0148
#define VPU_NR			0x0170
#define  VPU_NR_FIRST		BIT(3)
#define VPU_NR_NEW		0x01f8
#define VPU_NR_DIFF		0x01fc
#define VPU_NR_NOISE		0x0200
#define VPU_NR_OLD		0x0208
#define VPU_APC			0x0280
#define VPU_PURPLE		0x02c4
#define VPU_CHROMA		0x02e0
#define VPU_LC			0x02f0
#define VPU_HIST		0x0320
#define VPU_IE			0x0370
#define VPU_IE_RANGE		0x0374
#define VPU_IE_SATURATION	0x0378
#define VPU_SCALE		0x0380
#define VPU_SCALE_STEP		0x38	/* of the next channel's */
#define VPU_MASK0		0x0470
#define VPU_MASK_STEP		0x44
#define VPU_LOGO0		0x0560
#define VPU_LOGO_CHN_STEP	0xa0
#define VPU_LOGO_STEP		0x14
#define VPU_CPY_TH		0x0740
#define VPU_C4_SIZE		0x076c
#define VPU_C4_STEP_X		0x0778
#define VPU_C4_STEP_Y		0x077c
#define VPU_MEAN_MODE		0x0780
#define VPU_MEAN_LUMA		0x0784
#define VPU_MEAN_LUMA_STRIDE	0x0788
#define VPU_MEAN_CHROMA		0x078c
#define VPU_MEAN_CHROMA_STRIDE	0x0790
#define VPU_BGM_CTRL		0x0794
#define VPU_BGM_ADDR		0x0798
#define VPU_BGM_STRIDE		0x079c
#define VPU_CPY_ADDR		0x07a0
#define VPU_CPY_STRIDE		0x07a4
#define VPU_HIST_ADDR		0x07a8
#define VPU_RGB_MODE		0x07d0
#define VPU_OUT_W		0x080c
#define VPU_GAMMA0		0x0900
#define VPU_GAMMA1		0x09a0
#define VPU_FILTERS		0x1000
#define VPU_FILTER_CHN_STEP	0x800
#define VPU_PALETTES		0x3000
#define VPU_PALETTE_CHN_STEP	0x2000
#define VPU_PALETTE_STEP	0x400
#define VPU_IN_1D		0x9400
#define VPU_IN_1D_SIZE		0x9404
#define VPU_IN_SLICE		0x9430
#define VPU_IN_SLICE_SIZE	0x9434
#define VPU_NR_REF_EC		0x9460
#define VPU_NR_REF_DC		0x94f0
#define VPU_NR_REF_DC_SIZE	0x94f4
#define VPU_TILE_MAIN		0x9520
#define VPU_TILE_SUB		0x95b0
#define VPU_SLICE_EC		0x96d0

#define VPU_PKG_ROOM		0x8dc0	/* what the vendor's module takes for it */
#define VPU_PKG_SIZE		0x8db0

struct vpu_pkg {
	u32 phys;
	void *virt;
};

/* Tables from vpu.ko */
#define VPU_SCALER_LEVELS	16
#define VPU_SCALER_AUTO		16	/* as a level: choose by the ratio */
#define VPU_FILTER_WORDS	128
#define VPU_GAMMA_WORDS		80
extern const u32 vpu_scaler_filter[VPU_SCALER_LEVELS][VPU_FILTER_WORDS];
extern const u8 vpu_scaler_auto_540[23][2];
extern const u8 vpu_scaler_auto_1080[41][2];
extern const u32 vpu_gamma_default[VPU_GAMMA_WORDS];

struct vpu_crop {
	u32 en, x, y, w, h;
};

/*
 * One half of a picture. start..end is what this half is for. The input is read
 * from rstart to rend, more than that, so that the filters have neighbours at
 * the border between the halves.
 */
struct vpu_blk {
	u32 start, end, w;
	u32 rstart, rend, rw;
	/* Outputs only */
	u32 out_w, out_h;	/* what the scaler makes */
	u32 logo_start, logo_end;
	u32 out_start;
	bool skip;
	struct vpu_crop crop;
};

struct vpu_split {
	u32 num, w, h;
	struct vpu_blk b[VPU_BLKS];
};

/* What the pictures of a group are, and what is done with them */
struct vpu_in_cfg {
	enum vpu_fmt fmt;
	u32 rate, w, h;
	bool nr, apc, purple, gamma, chroma, lc, hist;
	u32 nr_idx[VPU_BLKS];
};

enum { VPU_RGB_PLANES, VPU_RGB_PACKED, VPU_RGB_AI };

struct vpu_out_cfg {
	enum vpu_fmt fmt;
	u32 rate, w, h, stride;
	u32 rgb_mode;
	u32 mean_ratio;		/* 0: no means */
	bool bgm;
	bool global;		/* a part of a picture this wide */
	u32 global_w;
	struct vpu_crop crop;
};

/* A group's registers and what they were made from */
struct vpu_regs {
	struct vpu_pkg pkg[VPU_BLKS];
	struct vpu_in_cfg cfg;
	struct vpu_split in;
	struct vpu_split out[VPU_CHNS];
	int slice_chn;		/* which has the only slice compressor, or -1 */
	u32 mean_ratio;
	u8 level[VPU_CHNS][2];
	u32 nr_frames;
	bool purple;		/* its settings are in the package */
};

struct vpu_rect {
	u32 x, y, w, h;
};

struct vpu_mask {
	u32 en[VPU_RECTS];
	struct vpu_rect rect[VPU_RECTS];
	u32 mode, color, size;
};

/* A logo as libmpi gives it; fmt is the SDK's */
struct vpu_logo {
	u32 idx, en;
	u32 fmt, phys;
	u32 x, y, cut_x, cut_y;
	u32 stride;
	u32 rgb_mode;
	u32 alpha_en, alpha;
	u32 key_en, key;
	u32 w, h;
};

/* vpu_pkg.c */
int vpu_pkg_map_init(void);
u32 vpu_pkg_rd(const struct vpu_pkg *p, u32 reg);
void vpu_pkg_wr(const struct vpu_pkg *p, u32 reg, u32 val);
void vpu_pkg_rmw(const struct vpu_pkg *p, u32 reg, u32 clear, u32 set);
void vpu_pkg_setup(struct vpu_regs *r, u32 noise);
int vpu_set_input(struct vpu_regs *r, const struct vpu_in_cfg *c);
void vpu_set_effects(struct vpu_regs *r, const struct vpu_in_cfg *c);
int vpu_set_output(struct vpu_regs *r, u32 chn, const struct vpu_out_cfg *c);
void vpu_enable_output(struct vpu_regs *r, u32 chn, bool on);
void vpu_enable_module(struct vpu_regs *r, u32 mods, bool on);
void vpu_set_input_addr(struct vpu_regs *r, u32 luma, u32 chroma);
void vpu_set_input_fields(struct vpu_regs *r, u32 old_bottom, u32 top, u32 bottom,
			  u32 chroma, const u32 line[2]);
void vpu_set_output_addr(struct vpu_regs *r, u32 chn, const struct vpu_out_cfg *c,
			 const u32 addr[3]);
void vpu_set_bgm_addr(struct vpu_regs *r, u32 addr);
void vpu_set_cpy_addr(struct vpu_regs *r, u32 addr);
void vpu_set_cpy_level(struct vpu_regs *r, u32 level);
void vpu_set_mean_addr(struct vpu_regs *r, u32 luma, u32 chroma, u32 ratio);
void vpu_set_hist_addr(struct vpu_regs *r, u32 addr);
void vpu_set_nr_addr(struct vpu_regs *r, u32 diff);
void vpu_set_nr_ref(struct vpu_regs *r, const u32 old[], const u32 new[]);
void vpu_set_filter(struct vpu_regs *r, u32 chn, u32 vertical, u32 level);
u32 vpu_auto_filter(u32 in, u32 out, u32 vertical);
void vpu_set_mask(struct vpu_regs *r, u32 chn, const struct vpu_mask *m);
int vpu_logo_fmt(u32 fmt);
u32 vpu_logo_bits(int fmt);
void vpu_set_logo(struct vpu_regs *r, u32 chn, const struct vpu_logo *l);
void vpu_set_palette(struct vpu_regs *r, u32 slot, u32 idx, u32 half, const u32 *color);

/* vpu_tune.c: the parameters as arrays of u32, in libmpi's order */
enum vpu_tune { VPU_TUNE_NR, VPU_TUNE_APC, VPU_TUNE_PURPLE, VPU_TUNE_LC, VPU_TUNE_IE };
int vpu_tune_check(enum vpu_tune t, const u32 *val);
void vpu_tune_set(struct vpu_regs *r, enum vpu_tune t, const u32 *val);
void vpu_tune_get(struct vpu_regs *r, enum vpu_tune t, u32 *val);
void vpu_tune_default(const struct vpu_pkg *p, enum vpu_tune t, bool interlaced, u32 w);
void vpu_set_chroma(struct vpu_regs *r, u32 val);
void vpu_set_gamma(struct vpu_regs *r, const u32 *val);
void vpu_default_gamma(const struct vpu_pkg *p);
void vpu_default_hist(const struct vpu_pkg *p, u32 blks, u32 w, u32 h);
void vpu_set_pic_effect(struct vpu_regs *r, const u32 val[4]);
void vpu_get_pic_effect(struct vpu_regs *r, u32 val[4]);

/* vpu_probe.c */
struct vpu_hw_stat {
	u32 kicks, starts, ends, slice_err, busy;
	u32 run_us;		/* the last picture's time in the hardware */
};

extern struct vpu_hw_stat vpu_hw_stat;

int vpu_hw_init(bool wide_logo, void (*done)(void));
void vpu_hw_exit(void);
void vpu_hw_kick(const struct vpu_regs *r);
bool vpu_hw_done(void);
void vpu_hw_reset(void);
u32 vpu_hw_cpy_sum(u32 blks);
u32 vpu_hw_slice_len(void);

#endif
