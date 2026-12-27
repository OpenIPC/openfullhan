/* SPDX-License-Identifier: GPL-2.0-only */
/* TechPoint TP28xx: four analogue cameras to one digital stream or two */
#ifndef __TP2830_H__
#define __TP2830_H__

#include <linux/bits.h>
#include <linux/mutex.h>
#include <linux/types.h>

#include "fybase.h"

#define FY_ID_AD	64
#define ad_log(level, fmt, ...)	FY_LOG(level, FY_ID_AD, fmt, ##__VA_ARGS__)

#define TP_MAX_CHIPS	2	/* I2C addresses 0x44 and 0x45 */
#define TP_CHANNELS	4
#define TP_CH_ALL	4	/* writes go to the four of them */

/* one bit for each chip, in the order of modes.c */
#define TP2802		BIT(0)
#define TP2822		BIT(1)
#define TP2823		BIT(2)
#define TP2833		BIT(3)
#define TP2834		BIT(4)
#define TP2853C		BIT(5)
#define TP2833C		BIT(6)
#define TP2823C		BIT(7)
#define TP2826		BIT(8)
#define TP2816		BIT(9)
#define TP2827		BIT(10)
#define TP2826C		BIT(11)
#define TP2827C		BIT(12)
#define TP2828		BIT(13)
#define TP2829		BIT(14)
#define TP2830		BIT(15)
#define TP2831		BIT(16)

#define FAM_2853C	(TP2853C | TP2833C | TP2823C)
#define FAM_2826	(TP2826 | TP2816 | TP2827)
#define FAM_2827C	(TP2826C | TP2827C)
#define FAM_2829	(TP2828 | TP2829)
#define FAM_2831	(TP2830 | TP2831)
#define FROM_2826C	(FAM_2827C | FAM_2829 | FAM_2831)
#define FROM_2826	(FAM_2826 | FROM_2826C)

/* register 0x40: the page */
#define TP_PAGE		0x40
#define PAGE_DATA	0x10
#define PAGE_AUDIO	0x40
#define PAGE_PLL	0x40

/* the parameter "output" */
enum {
	SDR_1CH,		/* 148.5 MHz */
	SDR_2CH,
	DDR_2CH,		/* 297 MHz */
	DDR_4CH,
	DDR_1CH,
	TP_OUTPUTS
};

/* The formats of the SDK's tp2802.h that the driver itself needs */
enum {
	MODE_1080P30	= 0x02,
	MODE_1080P25	= 0x03,
	MODE_720P30	= 0x04,
	MODE_720P25	= 0x05,
	MODE_INVALID	= 0x07,
	MODE_PAL	= 0x08,
	MODE_NTSC	= 0x09,
	MODE_720P30V2	= 0x0c,
	MODE_720P25V2	= 0x0d,
	MODE_MEGA	= 0x20,		/* bit: more than 1080p */
	MODE_HALF	= 0x40,		/* bit: half of the width */
};

/* what a camera speaks */
enum { STD_TVI, STD_HDA, STD_HDC, STD_HDA_DEFAULT, STD_HDC_DEFAULT };

/* what the thread looks for on a channel */
enum {
	SCAN_DISABLE, SCAN_AUTO, SCAN_TVI, SCAN_HDA, SCAN_HDC, SCAN_MANUAL,
	SCAN_TEST
};

/* the state of a channel */
enum { VIDEO_UNPLUG, VIDEO_IN, VIDEO_LOCKED, VIDEO_UNLOCK };

struct tp_channel {
	u32 count;		/* rounds of the thread in this state */
	u32 mode;
	u32 scan;
	u32 gain[4];		/* of the equaliser, the newest first */
	u32 std;
	u32 state;
	bool force;		/* detect again */
};

struct tp_chip {
	int no;
	u16 addr;
	u16 id;
	u32 type;		/* one of the bits above */
	u32 output;
	struct tp_channel ch[TP_CHANNELS];
};

/*
 * One step of a set of registers: write (old & keep) | val, without the read
 * if nothing is kept. Register TP_OP_RX is none: val is the format whose
 * receiver settings are to be loaded.
 */
struct tp_op {
	u8 reg;
	u8 keep;
	u8 val;
};

#define TP_OP_RX	0xff

struct tp_set {
	u32 stds;		/* bits of STD_ */
	u32 chips;
	const struct tp_op *ops;
	u32 num;
};

enum tp_clock { TP_CLK_148, TP_CLK_74, TP_CLK_297 };

struct tp_mode {
	u8 mode;
	u8 clk;
	u8 reg02, reg35, reg36;	/* 0: not written, but for reg02 */
	u8 size[9];		/* registers 0x15 to 0x1d, or none */
	const struct tp_set *first;	/* by the clock, for first_chips */
	u32 num_first;
	u32 first_chips;
	const struct tp_set *sets;
	u32 num_sets;
};

extern struct mutex tp_lock;	/* registers and the channels' states */
extern struct tp_chip tp_chips[TP_MAX_CHIPS];
extern unsigned int tp_num_chips;
extern unsigned int tp_first_mode;	/* the parameter "mode" */

/* main.c: a failed transfer is logged, a failed read gives 0 */
u8 tp_read(const struct tp_chip *c, u8 reg);
void tp_write(const struct tp_chip *c, u8 reg, u8 val);

/* write (old & ~clear) | set, and return what was read */
static inline u8 tp_update(const struct tp_chip *c, u8 reg, u8 clear, u8 set)
{
	u8 old = tp_read(c, reg);

	tp_write(c, reg, (old & ~clear) | set);
	return old;
}

/* modes.c */
const struct tp_mode *tp_find_mode(unsigned int mode);

/* chip.c */
int tp_chip_detect(struct tp_chip *c);
void tp_chip_init(struct tp_chip *c);
void tp_audio_defaults(const struct tp_chip *c);
void tp_audio_cascade(void);
void tp_set_page(const struct tp_chip *c, u32 page);
int tp_set_mode(const struct tp_chip *c, u32 ch, u32 mode, u32 std);
void tp_reset_channel(const struct tp_chip *c, u32 ch);
void tp_rx_init(const struct tp_chip *c, u32 format);

/* detect.c */
int tp_detect_start(void);
void tp_detect_stop(void);

/* ptz.c */
struct tp_ptz {
	u8 chip;
	u8 ch;
	u8 mode;
	u8 data[16];
};

void tp_ptz_send(const struct tp_chip *c, const struct tp_ptz *p);
void tp_ptz_receive(const struct tp_chip *c, struct tp_ptz *p);
void tp_ptz_burst(const struct tp_chip *c, const struct tp_ptz *p);
void tp_ptz_repeat(const struct tp_chip *c, const struct tp_ptz *p);

#endif
