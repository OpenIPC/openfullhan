// SPDX-License-Identifier: GPL-2.0-only
/*
 * TP28xx: the thread that finds out what camera is on a channel, 1080p or 5M,
 * TVI, AHD or CVI, and whether there is one.
 *
 * A channel goes UNPLUG -> IN -> LOCKED, and to UNLOCK when the picture gets
 * lost. In the state IN a format is tried in each round, as the chip's own
 * detection says, or in turn where it says the same for several. After LOCKED
 * the rounds are counted: the standard, the gain and the check of the format
 * have their round each.
 */
#include <linux/delay.h>
#include <linux/err.h>
#include <linux/jiffies.h>
#include <linux/kthread.h>
#include <linux/minmax.h>
#include <linux/printk.h>

#include "tp2830.h"

#define ROUND_MS	710
#define COUNT_MAX	0xffff

/* register 1 */
#define ST_LOSS		0x80
#define ST_LOCKED	0x60
#define ST_CARRIER	0x04		/* of TVI */

/* register 3 */
#define FMT_MASK	0x07
#define FMT_V2		0x08

/* the formats that are tried in turn */
enum {
	MODE_3M18	= 0x20,
	MODE_5M12	= 0x21,
	MODE_4M15	= 0x22,
	MODE_4M12	= 0x24,
	MODE_6M10	= 0x25,
	MODE_QHD30	= 0x26,
	MODE_QHD25	= 0x27,
	MODE_QHD15	= 0x28,
	MODE_QXGA18	= 0x29,
	MODE_QXGA30	= 0x2a,
	MODE_QXGA25	= 0x2b,
	MODE_5M20	= 0x2e,
	MODE_8M15	= 0x2f,
	MODE_8M12	= 0x30,
	MODE_1080P60	= 0x31,
	MODE_1080P50	= 0x32,
	MODE_5M12V2	= 0x35,
	MODE_1080P30V2	= 0x36,
	MODE_720PHDR	= 0x37,
	MODE_6M20	= 0x38,
	MODE_8M15V2	= 0x39,
	MODE_5M20V2	= 0x3a,
};

/* the chips that know more than 1080p by themselves */
#define DETECT_CHIPS	(TP2853C | TP2826 | TP2827 | FROM_2826C)

static struct task_struct *tp_task;

static void try_mode(struct tp_chip *c, int i, u32 mode)
{
	c->ch[i].mode = mode;
	tp_set_mode(c, i, mode, c->ch[i].std);
}

static void try_std(struct tp_chip *c, int i, u32 std)
{
	c->ch[i].std = std;
	tp_set_mode(c, i, c->ch[i].mode, std);
}

static u8 read_rx(const struct tp_chip *c, u8 select)
{
	tp_write(c, 0x2f, select);
	return tp_read(c, 0x04);
}

static u8 read_gain(const struct tp_chip *c)
{
	if (c->type & (TP2802 | TP2822 | TP2823))
		return tp_read(c, 0x03) >> 4;
	return read_rx(c, 0x00);
}

/* ---- state IN: what may it be ---- */

/* The chip measures the length of a line: several formats have the same */
static void detect_mega(struct tp_chip *c, int i)
{
	static const struct {
		u8 line, mode;
	} by_line[] = {
		{ 0x5c, MODE_5M12 }, { 0x75, MODE_6M10 },
		{ 0x89, MODE_1080P60 }, { 0x22, MODE_1080P50 },
		{ 0x29, MODE_5M12V2 }, { 0xce, MODE_1080P30V2 },
		{ 0x42, MODE_5M20V2 }, { 0x93, MODE_NTSC },
		{ 0x94, MODE_PAL }, { 0x67, MODE_720P30V2 },
		{ 0x7b, MODE_720P25V2 },
	};
	struct tp_channel *ch = &c->ch[i];
	u8 line = read_rx(c, 0x09);
	int n;

	ad_log(FY_LOG_INFO, "detection %02x ch%02x chip%2x\n", line, i, c->no);

	switch (line) {
	case 0x4e:
		try_mode(c, i, ch->scan == SCAN_AUTO || ch->scan == SCAN_HDA ?
			 MODE_QXGA18 : MODE_3M18);
		return;
	case 0x5d:
		if (ch->count % 3 == 0) {
			ch->std = STD_HDA;
			try_mode(c, i, MODE_5M12);
		} else {
			try_mode(c, i, ch->count % 3 == 1 ? MODE_4M15 : MODE_720PHDR);
		}
		return;
	case 0x38:
	case 0x2e:
		ch->std = STD_HDA;
		try_mode(c, i, line == 0x38 ? MODE_QXGA25 : MODE_QXGA30);
		return;
	case 0x3a:
		if (ch->mode != MODE_5M20) {
			try_mode(c, i, MODE_5M20);
			tp_update(c, 0x06, 0, 0x80);
		}
		return;
	case 0x39:
		if (ch->mode != MODE_6M20) {
			ch->std = STD_HDC;
			try_mode(c, i, MODE_6M20);
		}
		return;
	}
	for (n = 0; n < ARRAY_SIZE(by_line); n++) {
		if (by_line[n].line == line) {
			try_mode(c, i, by_line[n].mode);
			return;
		}
	}
}

/* A format with more pixels can look like one of 720p or 1080p: try it in turn */
static void detect_alternate(struct tp_chip *c, int i)
{
	static const u8 like_1080p30[] = {
		0, MODE_QXGA30, MODE_QXGA25, MODE_5M20, MODE_8M15
	};
	struct tp_channel *ch = &c->ch[i];
	bool old = c->type == TP2853C, odd = ch->count & 1;
	u32 mode = 0;

	switch (ch->mode) {
	case 0x00:			/* 720p60 */
		mode = odd ? MODE_QHD30 : 0;
		break;
	case 0x01:			/* 720p50 */
		if (old)
			mode = odd ? MODE_QHD25 : 0;
		else if (ch->count % 3)
			mode = ch->count % 3 == 1 ? MODE_QHD25 : MODE_8M15V2;
		break;
	case MODE_1080P30:
		if (old)
			mode = like_1080p30[ch->count % 5];
		else
			mode = odd ? MODE_8M15 : 0;
		break;
	case MODE_1080P25:
		mode = odd ? MODE_8M12 : 0;
		break;
	case MODE_720P30:
		mode = odd ? MODE_4M12 : 0;
		break;
	case MODE_720P30V2:
		mode = odd ? MODE_QHD15 : 0;
		break;
	case MODE_QXGA18:
		mode = ch->count > 2 && ch->scan == SCAN_AUTO ? MODE_3M18 : 0;
		break;
	}
	if (mode)
		try_mode(c, i, mode);
}

static void detect_format(struct tp_chip *c, int i)
{
	struct tp_channel *ch = &c->ch[i];
	u8 fmt = tp_read(c, 0x03);

	ad_log(FY_LOG_INFO, "video format %2x detected ch%02x chip%2x count%2x\n",
	       fmt, i, c->no, ch->count);

	ch->std = ch->scan == SCAN_HDA ? STD_HDA :
		  ch->scan == SCAN_HDC ? STD_HDC : STD_TVI;
	fmt &= FMT_MASK;
	if (fmt < MODE_720P30)
		try_mode(c, i, fmt);
	else if (c->type & DETECT_CHIPS)
		detect_mega(c, i);
	if (c->type & DETECT_CHIPS)
		detect_alternate(c, i);
}

/* ---- state LOCKED, by the round ---- */

static void locked_first(struct tp_chip *c, int i)
{
	struct tp_channel *ch = &c->ch[i];
	u8 v;

	if (c->type & (TP2823 | TP2834))
		tp_update(c, 0x26, 0x03, 0x02);
	else
		tp_update(c, 0x26, 0, 0x01);

	if (ch->scan == SCAN_AUTO || ch->scan == SCAN_TVI) {
		/* 720p at 25 and 30 frames has an old and a new variant */
		if (ch->mode == MODE_720P30V2 || ch->mode == MODE_720P25V2 ||
		    ch->mode == MODE_720P30 || ch->mode == MODE_720P25) {
			v = tp_read(c, 0x03) & FMT_V2;
			if (v != (ch->mode & FMT_V2)) {
				ch->mode ^= FMT_V2;
				ad_log(FY_LOG_INFO, "720P %s Detected ch%02x chip%2x\n",
				       v ? "V2" : "V1", i, c->no);
				tp_set_mode(c, i, ch->mode, STD_TVI);
			}
		}
		if (c->type & FROM_2826) {
			tp_update(c, 0xa7, 0x01, 0);
			tp_write(c, 0x1f, 0x06);
			tp_write(c, 0x1e, 0x60);
		} else if (c->type != TP2802) {
			/* off and on again */
			v = tp_update(c, 0xb9, BIT(i), 0);
			tp_write(c, 0xb9, v | BIT(i));
		}
	}
	if (c->type != TP2802 && tp_read(c, 0x35) & MODE_HALF)
		ch->mode |= MODE_HALF;
}

static void locked_second(struct tp_chip *c, int i)
{
	u8 status, fmt;

	if (c->type & FROM_2826)
		tp_update(c, 0xa7, 0, 0x01);
	status = tp_read(c, 0x01);
	fmt = tp_read(c, 0x03);
	ad_log(FY_LOG_INFO, "status%02x CVSTD%02x ch%02x\n", status, fmt, i);
}

/* TVI was assumed: is it AHD or CVI? */
static void locked_standard(struct tp_chip *c, int i)
{
	struct tp_channel *ch = &c->ch[i];
	bool no_carrier;
	u8 v, burst, reg;

	if (c->type & (TP2802 | TP2822 | TP2823) ||
	    ch->scan != SCAN_AUTO || ch->std != STD_TVI)
		return;
	no_carrier = (tp_read(c, 0x01) & (ST_LOCKED | ST_CARRIER)) == ST_LOCKED;

	switch (ch->mode) {
	case MODE_PAL:
	case MODE_NTSC:
		return;
	case MODE_QXGA18:
	case MODE_QHD15:
	case MODE_5M12:
		if (no_carrier)
			try_std(c, i, STD_HDA);
		return;
	case MODE_QHD30:
	case MODE_QHD25:
	case MODE_5M20:
	case MODE_8M15:
	case MODE_8M12:
		v = tp_read(c, 0x10);
		tp_write(c, 0x10, 0x00);
		burst = read_rx(c, 0x0f);
		ad_log(FY_LOG_INFO, "RX1=%02x ch%02x\n", burst, i);
		tp_write(c, 0x10, v);
		if (burst > 0x30)
			try_std(c, i, STD_HDA);
		else if (no_carrier)
			try_std(c, i, STD_HDC);
		else if (ch->mode == MODE_8M15 || ch->mode == MODE_8M12)
			tp_write(c, 0x20, 0x50);
		return;
	}
	if (!no_carrier)
		return;
	/* tp2830.ko has the TP2826C on the registers of the chips without pages */
	reg = c->type & (FROM_2826 & ~TP2826C) ? 0x94 : 0x94 + 10 * i;
	v = tp_read(c, reg);
	try_std(c, i, v == 0xff ? STD_HDC : v ? STD_HDA : STD_HDC_DEFAULT);
	ad_log(FY_LOG_INFO, "RX=%02x standard to %02x ch%02x\n", v, ch->std, i);
}

static void locked_read_gain(struct tp_chip *c, int i)
{
	u32 *gain = c->ch[i].gain;
	int n;

	for (n = 3; n > 0; n--)
		gain[n] = gain[n - 1];
	gain[0] = read_gain(c);
}

/* Go on when four values are about the same */
static void locked_wait_gain(struct tp_chip *c, int i)
{
	struct tp_channel *ch = &c->ch[i];
	int n;

	locked_read_gain(c, i);
	for (n = 1; n < 4; n++)
		if (abs_diff(ch->gain[n], ch->gain[0]) > 1)
			return;
	ch->count = 19;
}

/* The equaliser's gain becomes fixed */
static void locked_set_gain(struct tp_chip *c, int i)
{
	static const u8 r2e_2802[16] = {
		0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70,
		0x70, 0x70, 0x70, 0x60, 0x50, 0x40, 0x38, 0x30,
	};
	static const u8 r2b_2802[16] = {
		0x4a, 0x4a, 0x4a, 0x4a, 0x4a, 0x4a, 0x4a, 0x4a,
		0x4a, 0x4a, 0x4a, 0x44, 0x44, 0x44, 0x44, 0x44,
	};
	static const u8 r2b[16] = {
		0x4a, 0x47, 0x46, 0x45, 0x44, 0x44, 0x43, 0x43,
		0x42, 0x42, 0x42, 0x42, 0x40, 0x40, 0x40, 0x40,
	};
	struct tp_channel *ch = &c->ch[i];
	u8 gain = read_gain(c);

	if (ch->std != STD_TVI) {
		gain >>= 2;
		if (c->type & (FAM_2829 | FAM_2831) && gain >= 0x10)
			gain = min(gain + 0x0c, 0x3f);
		tp_write(c, 0x07, gain | 0x80);
		return;
	}
	switch (c->type) {
	case TP2833:
	case TP2834:
		if (ch->mode & MODE_MEGA)
			tp_write(c, 0x07, gain / 3 | 0x80);
		break;
	case TP2822:
		tp_write(c, 0x07, gain << 2);
		tp_write(c, 0x2b, r2b[gain]);
		break;
	case TP2823:
		tp_write(c, 0x2b, ch->mode == MODE_PAL || ch->mode == MODE_NTSC ?
			 0x70 : r2b[gain]);
		break;
	case TP2802:
		tp_write(c, 0x2e, r2e_2802[gain]);
		tp_write(c, 0x2b, r2b_2802[gain]);
		if (gain < 2) {
			tp_write(c, 0x3a, 0x0d);
			tp_write(c, 0x2e, 0x74);
		} else if (gain > 3 && (ch->mode == MODE_720P30V2 ||
					ch->mode == MODE_720P25V2)) {
			tp_write(c, 0x3a, 0x09);
			tp_write(c, 0x07, 0x40);
			tp_write(c, 0x09, 0x20);
			tp_update(c, 0x06, 0, 0x80);
		}
		break;
	}
}

static void fix_agc(const struct tp_chip *c)
{
	u32 sum = read_rx(c, 0x02);
	int n;

	for (n = 0; n < 3; n++)
		sum += tp_read(c, 0x04);
	sum &= 0x3f0;
	tp_write(c, 0x08, sum >> 1 & 0xf8);
	tp_update(c, 0x06, 0x06, (sum >> 8 & 2) | 0x04);
}

/* Lower the equaliser until the colour's gain is the target */
static void fix_colour_gain(const struct tp_chip *c, u32 target)
{
	u32 gain = read_rx(c, 0x06), eq;
	int tries;

	if (gain >= target)
		return;
	for (tries = 0; tries < 30; tries++) {
		eq = tp_read(c, 0x07) & 0x3f;
		if (gain > target || eq <= target - gain) {
			tp_write(c, 0x07, 0x80);
			return;
		}
		tp_write(c, 0x07, (eq - (target - gain)) | 0x80);
		msleep(40);
		gain = read_rx(c, 0x06);
		if (gain > target + 1) {	/* too far */
			eq = min((tp_read(c, 0x07) & 0x3f) + 2, 0x3f);
			tp_write(c, 0x07, eq | 0x80);
			if (eq == 0x3f)
				return;
			msleep(40);
			gain = tp_read(c, 0x04);
		}
		if (abs_diff(gain, target) < 2)
			return;
	}
}

static void locked_agc(struct tp_chip *c, int i)
{
	struct tp_channel *ch = &c->ch[i];
	bool new_720p = ch->mode == MODE_720P30V2 || ch->mode == MODE_720P25V2;
	u8 v, status;

	if (c->type & (TP2802 | TP2822 | TP2823)) {
		if ((c->type == TP2802 && !new_720p) || c->type == TP2822 ||
		    c->type == TP2823)
			fix_agc(c);
		return;
	}
	if (ch->scan == SCAN_AUTO && ch->std == STD_HDC_DEFAULT) {
		v = read_rx(c, 0x0c);
		status = tp_read(c, 0x01);
		try_std(c, i, (status & 0x11) == 0x10 ? STD_HDC : STD_HDA);
		ad_log(FY_LOG_INFO, "reg01=%02x reg04@2f=0c %02x std%02x ch%02x\n",
		       status, v, ch->std, i);
	}
	if (ch->std == STD_TVI) {
		if (c->type & (TP2833 | TP2834) && ch->mode & MODE_MEGA)
			fix_colour_gain(c, 0x16);
		return;
	}
	if (c->type & (TP2833 | TP2834 | FAM_2853C))
		fix_agc(c);
	fix_colour_gain(c, 0x0c);
	if (ch->std == STD_HDC && c->type & FAM_2853C)
		tp_write(c, 0x07, min((tp_read(c, 0x07) & 0x3f) + 8, 0x3f) | 0x80);
}

/* Another camera without a loss in between? */
static void locked_check(struct tp_chip *c, int i)
{
	struct tp_channel *ch = &c->ch[i];
	u32 fmt;

	if (ch->scan != SCAN_AUTO || (ch->mode & ~MODE_HALF) >= MODE_MEGA)
		return;
	fmt = tp_read(c, 0x03) & FMT_MASK;
	if (fmt <= MODE_720P25 && fmt != (ch->mode & FMT_MASK)) {
		ad_log(FY_LOG_INFO, "correct %02x from %02x ch%02x\n",
		       fmt, ch->mode, i);
		ch->force = true;
	}
}

static void channel_locked(struct tp_chip *c, int i)
{
	struct tp_channel *ch = &c->ch[i];

	switch (ch->count) {
	case 0:
		locked_first(c, i);
		break;
	case 1:
		locked_second(c, i);
		break;
	case 2 ... 6:
		locked_standard(c, i);
		break;
	case 7 ... 9:
		locked_read_gain(c, i);
		break;
	case 10 ... 19:
		locked_wait_gain(c, i);
		break;
	case 20:
		locked_set_gain(c, i);
		break;
	case 21:
		locked_agc(c, i);
		break;
	case 25:
		if (c->type == TP2802 && (ch->mode == MODE_720P30V2 ||
					  ch->mode == MODE_720P25V2))
			fix_agc(c);
		break;
	default:
		locked_check(c, i);
	}
}

/* ---- the states ---- */

static void enter(struct tp_channel *ch, u32 state)
{
	ch->state = state;
	ch->count = 0;
}

static void channel_lost(struct tp_chip *c, int i)
{
	struct tp_channel *ch = &c->ch[i];

	if (ch->state != VIDEO_UNPLUG) {
		enter(ch, VIDEO_UNPLUG);
		if (ch->scan != SCAN_MANUAL)
			ch->mode = MODE_INVALID;
		ad_log(FY_LOG_INFO, "video loss ch%02x chip%2x\n", i, c->no);
	}
	if (!ch->count)
		tp_reset_channel(c, i);
	if (ch->count < COUNT_MAX)
		ch->count++;
}

static void channel_round(struct tp_chip *c, int i)
{
	struct tp_channel *ch = &c->ch[i];
	bool locked;
	u8 status;

	tp_set_page(c, i);
	status = tp_read(c, 0x01);
	if (status & ST_LOSS) {
		channel_lost(c, i);
		return;
	}
	locked = (status & ST_LOCKED) == ST_LOCKED;

	if (ch->state == VIDEO_UNPLUG) {
		enter(ch, VIDEO_IN);
		ad_log(FY_LOG_INFO, "video in ch%02x chip%2x\n", i, c->no);
	} else if (locked && ch->state != VIDEO_LOCKED) {
		if (ch->mode != MODE_INVALID) {
			enter(ch, VIDEO_LOCKED);
			ad_log(FY_LOG_INFO, "video locked %02x ch%02x chip%2x\n",
			       status, i, c->no);
		}
	} else if (!locked && ch->state == VIDEO_LOCKED) {
		enter(ch, VIDEO_UNLOCK);
		ad_log(FY_LOG_INFO, "video unstable ch%02x chip%2x\n", i, c->no);
	} else {
		if (ch->count < COUNT_MAX)
			ch->count++;
		if (ch->state == VIDEO_UNLOCK && ch->count > 2) {
			enter(ch, VIDEO_IN);
			if (ch->scan != SCAN_MANUAL)
				tp_reset_channel(c, i);
			ad_log(FY_LOG_INFO, "video unlocked ch%02x chip%2x\n",
			       i, c->no);
		}
	}

	if (ch->force) {
		ch->force = false;
		enter(ch, VIDEO_UNPLUG);
		ch->mode = MODE_INVALID;
		tp_reset_channel(c, i);
		ad_log(FY_LOG_INFO, "video force to reset default ch%02x chip%2x\n",
		       i, c->no);
	}

	if (ch->state == VIDEO_IN && ch->scan != SCAN_MANUAL)
		detect_format(c, i);
	else if (ch->state == VIDEO_LOCKED)
		channel_locked(c, i);
}

static int tp_detect_thread(void *unused)
{
	int n, i;

	while (!kthread_should_stop()) {
		for (n = 0; n < tp_num_chips; n++) {
			for (i = 0; i < TP_CHANNELS; i++) {
				mutex_lock(&tp_lock);
				if (tp_chips[n].ch[i].scan != SCAN_DISABLE)
					channel_round(&tp_chips[n], i);
				mutex_unlock(&tp_lock);
			}
		}
		schedule_timeout_interruptible(msecs_to_jiffies(ROUND_MS));
	}
	return 0;
}

int tp_detect_start(void)
{
	int n, i;

	for (n = 0; n < tp_num_chips; n++) {
		for (i = 0; i < TP_CHANNELS; i++) {
			tp_chips[n].ch[i].mode = MODE_INVALID;
			tp_chips[n].ch[i].scan = SCAN_AUTO;
		}
	}
	tp_task = kthread_run(tp_detect_thread, NULL, "tp2830");
	return PTR_ERR_OR_ZERO(tp_task);
}

void tp_detect_stop(void)
{
	kthread_stop(tp_task);
}
