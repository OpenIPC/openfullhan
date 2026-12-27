// SPDX-License-Identifier: GPL-2.0-only
/*
 * /dev/tp2830: TechPoint TP28xx, the front end for four analogue cameras.
 *
 * Molchip's tp2830.ko came without its source; ../tp28xx is an older part of
 * it. This is new code with the same calls, parameters and /proc/umap/ad. The
 * calls and their structures are in the SDK's tp2802.h.
 *
 * The chips are on I2C bus 0: the first one at 0x44, the second one at 0x45.
 * The bus is used without a client of our own, as ../viu may have one there.
 */
#include <linux/ctype.h>
#include <linux/i2c.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include "tp2830.h"

#define TP_BUS		0
#define TP_ADDR		0x44
#define TP_TRIES	3

unsigned int tp_num_chips = 1;
module_param_named(chips, tp_num_chips, uint, 0444);
MODULE_PARM_DESC(chips, "how many chips: 1 or 2");

/* As in tp2830.ko: it also sets chips, to the number of values */
static unsigned int output[TP_MAX_CHIPS] = { DDR_4CH, DDR_4CH };
module_param_array(output, uint, &tp_num_chips, 0444);
MODULE_PARM_DESC(output, "for each chip: 0 SDR 1 channel, 1 SDR 2, 2 DDR 2, 3 DDR 4, 4 DDR 1");

unsigned int tp_first_mode;
module_param_named(mode, tp_first_mode, uint, 0444);
MODULE_PARM_DESC(mode, "format of all channels at start-up, as in tp2802.h");

DEFINE_MUTEX(tp_lock);
struct tp_chip tp_chips[TP_MAX_CHIPS];

static struct i2c_adapter *tp_bus;

/* ---- registers ---- */

u8 tp_read(const struct tp_chip *c, u8 reg)
{
	u8 val = 0;
	struct i2c_msg msg[2] = {
		{ .addr = c->addr, .len = 1, .buf = &reg },
		{ .addr = c->addr, .flags = I2C_M_RD, .len = 1, .buf = &val },
	};
	int ret = i2c_transfer(tp_bus, msg, 2);

	if (ret == 2)
		return val;
	pr_err_ratelimited("tp2830: chip %d: no read of register 0x%02x: %d\n",
			   c->no, reg, ret);
	return 0;
}

void tp_write(const struct tp_chip *c, u8 reg, u8 val)
{
	u8 buf[2] = { reg, val };
	struct i2c_msg msg = { .addr = c->addr, .len = 2, .buf = buf };
	int tries, ret;

	for (tries = 0; tries < TP_TRIES; tries++) {
		ret = i2c_transfer(tp_bus, &msg, 1);
		if (ret == 1)
			return;
	}
	pr_err_ratelimited("tp2830: chip %d: no write of register 0x%02x: %d\n",
			   c->no, reg, ret);
}

/* ---- the calls: tp2802.h ---- */

enum {
	TP_READ_REG = 1,
	TP_WRITE_REG,
	TP_SET_VIDEO_MODE,
	TP_GET_VIDEO_MODE,
	TP_GET_VIDEO_LOSS,
	TP_SET_IMAGE_ADJUST,
	TP_GET_IMAGE_ADJUST,
	TP_SET_PTZ_DATA,
	TP_GET_PTZ_DATA,
	TP_SET_SCAN_MODE,
	TP_DUMP_REG,
	TP_FORCE_DETECT,
	TP_SET_SAMPLE_RATE,
	TP_SET_AUDIO_PLAYBACK,
	TP_SET_AUDIO_DA_VOLUME,
	TP_SET_AUDIO_DA_MUTE,
	TP_SET_BURST_DATA,
	TP_SET_PTZ_NEW,			/* the same as TP_SET_PTZ_DATA */
	TP_SET_BURST_NEW,		/* these are not in the header: */
	TP_SET_PTZ_REPEAT,
	TP_SET_PTZ_RECEIVE,
	TP_SET_AUDIO_COAX = 0x17,
	TP_CALLS
};

struct tp_register {
	u8 chip;
	u8 ch;
	u32 reg;
	u32 value;
};

struct tp_video_mode {
	u8 chip;
	u8 ch;
	u8 mode;
	u8 std;
};

/* also the calls with a mode or a loss instead of the value */
struct tp_channel_value {
	u8 chip;
	u8 ch;
	u8 value;
};

struct tp_image_adjust {
	u8 chip;
	u8 ch;
	u32 hue;
	u32 contrast;
	u32 brightness;
	u32 saturation;
	u32 sharpness;
};

struct tp_audio {
	u32 chip;		/* TP_SET_SAMPLE_RATE: only this, the rate */
	u32 value;
	u32 on;			/* TP_SET_AUDIO_COAX only */
};

union tp_arg {
	struct tp_register reg;
	struct tp_video_mode mode;
	struct tp_channel_value value;
	struct tp_image_adjust image;
	struct tp_ptz ptz;
	struct tp_audio audio;
	struct {
		u8 chip;
		u8 ch;
	};
};

/* the first two bytes are the chip and the channel, or the first word is the chip */
enum { ARG_CHIP8 = 1, ARG_CHANNEL = 2, ARG_CHIP32 = 4, ARG_OUT = 8 };

static const struct {
	u8 size;
	u8 flags;
} tp_calls[TP_CALLS] = {
	[TP_READ_REG]		= { sizeof(struct tp_register), ARG_CHIP8 | ARG_OUT },
	[TP_WRITE_REG]		= { sizeof(struct tp_register), ARG_CHIP8 },
	[TP_SET_VIDEO_MODE]	= { sizeof(struct tp_video_mode), ARG_CHANNEL },
	[TP_GET_VIDEO_MODE]	= { sizeof(struct tp_video_mode), ARG_CHANNEL | ARG_OUT },
	[TP_GET_VIDEO_LOSS]	= { sizeof(struct tp_channel_value), ARG_CHANNEL | ARG_OUT },
	[TP_SET_IMAGE_ADJUST]	= { sizeof(struct tp_image_adjust), ARG_CHANNEL },
	[TP_GET_IMAGE_ADJUST]	= { sizeof(struct tp_image_adjust), ARG_CHANNEL | ARG_OUT },
	[TP_SET_PTZ_DATA]	= { sizeof(struct tp_ptz), ARG_CHANNEL },
	[TP_GET_PTZ_DATA]	= { sizeof(struct tp_ptz), ARG_CHANNEL | ARG_OUT },
	[TP_SET_SCAN_MODE]	= { sizeof(struct tp_channel_value), ARG_CHIP8 },
	[TP_DUMP_REG]		= { sizeof(struct tp_register), ARG_CHIP8 | ARG_OUT },
	[TP_FORCE_DETECT]	= { sizeof(struct tp_channel_value), ARG_CHIP8 },
	[TP_SET_SAMPLE_RATE]	= { sizeof(u32), 0 },
	[TP_SET_AUDIO_PLAYBACK]	= { offsetof(struct tp_audio, on), ARG_CHIP32 },
	[TP_SET_AUDIO_DA_VOLUME] = { offsetof(struct tp_audio, on), ARG_CHIP32 },
	[TP_SET_AUDIO_DA_MUTE]	= { offsetof(struct tp_audio, on), ARG_CHIP32 },
	[TP_SET_BURST_DATA]	= { sizeof(struct tp_ptz), ARG_CHANNEL },
	[TP_SET_PTZ_NEW]	= { sizeof(struct tp_ptz), ARG_CHANNEL },
	[TP_SET_BURST_NEW]	= { sizeof(struct tp_ptz), ARG_CHANNEL },
	[TP_SET_PTZ_REPEAT]	= { sizeof(struct tp_ptz), ARG_CHANNEL },
	[TP_SET_PTZ_RECEIVE]	= { sizeof(struct tp_ptz), ARG_CHANNEL },
	[TP_SET_AUDIO_COAX]	= { sizeof(struct tp_audio), ARG_CHIP32 },
};

static int set_video_mode(struct tp_chip *c, const struct tp_video_mode *m)
{
	if (tp_set_mode(c, m->ch, m->mode, m->std)) {
		pr_warn_ratelimited("tp2830: invalid mode: 0x%02x\n", m->mode);
		return FY_FAILURE;
	}
	c->ch[m->ch].mode = m->mode;
	c->ch[m->ch].std = m->std;
	return 0;
}

static void set_image(const struct tp_chip *c, const struct tp_image_adjust *a)
{
	tp_write(c, 0x10, a->brightness);
	tp_write(c, 0x11, a->contrast);
	tp_write(c, 0x12, a->saturation);
	tp_write(c, 0x13, a->hue);
	tp_update(c, 0x14, 0x1f, a->sharpness & 0x1f);
}

static void get_image(const struct tp_chip *c, struct tp_image_adjust *a)
{
	a->brightness = tp_read(c, 0x10);
	a->contrast = tp_read(c, 0x11);
	a->saturation = tp_read(c, 0x12);
	a->hue = tp_read(c, 0x13);
	a->sharpness = tp_read(c, 0x14) & 0x1f;
}

/* channels from 4 on: all of them */
static void set_scan(struct tp_chip *c, const struct tp_channel_value *a, bool force)
{
	int i;

	for (i = 0; i < TP_CHANNELS; i++) {
		if (a->ch < TP_CHANNELS && a->ch != i)
			continue;
		if (force)
			c->ch[i].force = true;
		else
			c->ch[i].scan = a->value;
	}
}

static u8 dump_regs(const struct tp_chip *c, u32 page, int num)
{
	u8 row[16];
	int i;

	tp_set_page(c, page);
	for (i = 0; i < num; i++) {
		row[i % 16] = tp_read(c, i);
		if (i % 16 == 15)
			pr_info("tp2830: chip %d page %u %02x: %16ph\n",
				c->no, page, i - 15, row);
	}
	return row[15];
}

static void set_sample_rate(u32 rate)
{
	int i;

	for (i = 0; i < tp_num_chips; i++) {
		tp_set_page(&tp_chips[i], 9);
		tp_update(&tp_chips[i], 0x18, 0x07, rate == 1);	/* 16 kHz, else 8 */
		tp_write(&tp_chips[i], 0x3d, 0x01);
	}
}

/* Sound from the coax cable instead of the audio inputs */
static int set_audio_coax(const struct tp_chip *c, const struct tp_audio *a)
{
	int i;

	if (!(c->type & FAM_2831) || a->value > TP_CH_ALL)
		return FY_FAILURE;
	tp_set_page(c, 9);
	if (c->no) {
		i = a->value < TP_CHANNELS ? BIT(a->value) : 0x0f;
		tp_update(c, 0x7b, i, a->on ? i : 0);
		return 0;
	}
	for (i = 0; i < TP_CHANNELS; i++)
		if (a->value == TP_CH_ALL || a->value == i)
			tp_write(c, i, (a->on ? 0x1a : 0x01) + i);
	return 0;
}

static int tp_call(unsigned int nr, struct tp_chip *c, union tp_arg *arg)
{
	u32 value = arg->audio.value;
	struct tp_channel *ch;
	int i;

	switch (nr) {
	case TP_READ_REG:
		tp_set_page(c, arg->ch);
		arg->reg.value = tp_read(c, arg->reg.reg);
		return 0;
	case TP_WRITE_REG:
		tp_set_page(c, arg->ch);
		tp_write(c, arg->reg.reg, arg->reg.value);
		return 0;
	case TP_SET_VIDEO_MODE:
		return set_video_mode(c, &arg->mode);
	case TP_GET_VIDEO_MODE:
		arg->mode.mode = c->ch[arg->ch].mode;
		arg->mode.std = c->ch[arg->ch].std;
		return 0;
	case TP_GET_VIDEO_LOSS:
		ch = &c->ch[arg->ch];
		arg->value.value = ch->state != VIDEO_LOCKED && ch->state != VIDEO_UNLOCK;
		return 0;
	case TP_SET_IMAGE_ADJUST:
		tp_set_page(c, arg->ch);
		set_image(c, &arg->image);
		return 0;
	case TP_GET_IMAGE_ADJUST:
		tp_set_page(c, arg->ch);
		get_image(c, &arg->image);
		return 0;
	case TP_SET_PTZ_DATA:
	case TP_SET_PTZ_NEW:
		tp_ptz_send(c, &arg->ptz);
		return 0;
	case TP_GET_PTZ_DATA:
		tp_ptz_receive(c, &arg->ptz);
		return 0;
	case TP_SET_SCAN_MODE:
		if (arg->value.value > SCAN_TEST)
			return FY_FAILURE;
		set_scan(c, &arg->value, false);
		return 0;
	case TP_FORCE_DETECT:
		set_scan(c, &arg->value, true);
		return 0;
	case TP_DUMP_REG:
		for (i = 0; i < TP_CHANNELS; i++)
			dump_regs(c, i, 0x100);
		arg->reg.value = dump_regs(c, 9, 0x80);
		return 0;
	case TP_SET_SAMPLE_RATE:
		set_sample_rate(arg->audio.chip);
		return 0;
	case TP_SET_AUDIO_PLAYBACK:	/* a channel of a chain of chips */
		if (value < 1 || value > 25)
			return FY_FAILURE;
		tp_set_page(c, 9);
		tp_write(c, 0x1a, value);
		return 0;
	case TP_SET_AUDIO_DA_VOLUME:
		if (value > 15)
			return FY_FAILURE;
		tp_set_page(c, 9);
		tp_write(c, 0x1f, value);
		return 0;
	case TP_SET_AUDIO_DA_MUTE:
		tp_set_page(c, 9);
		tp_update(c, 0x38, 0x0f, value ? 0 : 0x08);
		return 0;
	case TP_SET_BURST_DATA:
	case TP_SET_BURST_NEW:
		tp_ptz_burst(c, &arg->ptz);
		return 0;
	case TP_SET_PTZ_REPEAT:
		tp_ptz_repeat(c, &arg->ptz);
		return 0;
	case TP_SET_PTZ_RECEIVE:
		if (c->type & FROM_2826) {
			tp_set_page(c, arg->ch);
			tp_rx_init(c, arg->ptz.mode);
		}
		return 0;
	case TP_SET_AUDIO_COAX:
		return set_audio_coax(c, &arg->audio);
	}
	return FY_FAILURE;
}

/* Only the number of a call is looked at, as in tp2830.ko: every failure is -1 */
static long tp_ioctl(struct file *file, unsigned int cmd, unsigned long uarg)
{
	unsigned int nr = _IOC_NR(cmd), flags;
	void __user *user = (void __user *)uarg;
	union tp_arg arg = {};
	u32 chip = 0;
	int ret;

	if (nr >= TP_CALLS || !tp_calls[nr].size)
		return FY_FAILURE;
	if (copy_from_user(&arg, user, tp_calls[nr].size))
		return FY_FAILURE;

	flags = tp_calls[nr].flags;
	if (flags & ARG_CHIP32)
		chip = arg.audio.chip;
	else if (flags & (ARG_CHIP8 | ARG_CHANNEL))
		chip = arg.chip;
	if (chip >= tp_num_chips ||
	    (flags & ARG_CHANNEL && arg.ch >= TP_CHANNELS))
		return FY_FAILURE;

	mutex_lock(&tp_lock);
	ret = tp_call(nr, &tp_chips[chip], &arg);
	mutex_unlock(&tp_lock);

	if (!ret && flags & ARG_OUT &&
	    copy_to_user(user, &arg, tp_calls[nr].size))
		return FY_FAILURE;
	return ret;
}

static const struct file_operations tp_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = tp_ioctl,
};

static struct miscdevice tp_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "tp2830",
	.fops = &tp_fops,
};

/* ---- /proc/umap/ad ---- */

static unsigned int dump_chip, dump_channel;

static int tp_proc_show(struct seq_file *m, void *v)
{
	const struct tp_chip *c;
	int i;

	mutex_lock(&tp_lock);
	c = &tp_chips[dump_chip];
	seq_puts(m, "\n[TP28XX] Version:[openfullhan]\n\n");
	seq_printf(m, "================chip: %02d chn: %02d====================\r\n",
		   dump_chip, dump_channel);
	seq_puts(m, "    00 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F\r\n");
	seq_puts(m, "----------------------------------------------------\r\n");
	tp_set_page(c, dump_channel);
	for (i = 0; i < 0x100; i++) {
		if (!(i & 15))
			seq_printf(m, "%02x |", i);
		seq_printf(m, "%02x ", tp_read(c, i));
		if ((i & 15) == 15)
			seq_putc(m, '\n');
	}
	seq_putc(m, '\n');
	mutex_unlock(&tp_lock);
	return 0;
}

static void tp_proc_help(void)
{
	pr_info("Usage:\n"
		"  echo chip=0,chn=1 > /proc/umap/ad\n"
		"       dump registers in chip 0 channel 1\n"
		"  echo chip=0,chn=1,reg=0x32 > /proc/umap/ad\n"
		"       read a register value\n"
		"  echo chip=0,chn=1,reg=0x32,val=0x44 > /proc/umap/ad\n"
		"       write a register value; with mode=or, set its bits\n"
		"  echo c=0,n=1,r=0x32,v=0x44 > /proc/umap/ad\n"
		"       Abbr. write a register value\n"
		"  echo c=0,n=1,set > /proc/umap/ad\n"
		"       chip and channel to show from now on\n");
}

struct tp_proc_cmd {
	unsigned int chip, channel, reg, val;
	bool has_reg, has_val, or, set, help;
};

static int tp_proc_word(struct tp_proc_cmd *cmd, char *word)
{
	char *arg = strchr(word, '=');
	unsigned int num;

	if (!arg) {
		if (str_has_prefix(word, "help"))
			cmd->help = true;
		else if (str_has_prefix(word, "set"))
			cmd->set = true;
		else
			return -EINVAL;
		return 0;
	}
	*arg++ = '\0';
	if (!strcmp(word, "mode") || !strcmp(word, "m")) {
		cmd->or = str_has_prefix(arg, "or");
		return 0;
	}
	if (kstrtouint(arg, 0, &num))
		return -EINVAL;

	if (!strcmp(word, "chip") || !strcmp(word, "c")) {
		cmd->chip = num;
	} else if (!strcmp(word, "chn") || !strcmp(word, "channel") ||
		   !strcmp(word, "n") || !strcmp(word, "p")) {
		cmd->channel = num;
	} else if (!strcmp(word, "reg") || !strcmp(word, "r")) {
		cmd->reg = num;
		cmd->has_reg = true;
	} else if (!strcmp(word, "val") || !strcmp(word, "v")) {
		cmd->val = num;
		cmd->has_val = true;
	} else {
		return -EINVAL;
	}
	return 0;
}

static void tp_proc_run(const struct tp_proc_cmd *cmd)
{
	const struct tp_chip *c = &tp_chips[cmd->chip];
	u8 old, val = cmd->val;
	int i;

	if (cmd->set) {
		dump_chip = cmd->chip;
		dump_channel = cmd->channel;
		pr_info("[AD]: Set default: chip -> %u, channel -> %u\n",
			cmd->chip, cmd->channel);
		return;
	}
	if (!cmd->has_reg) {
		dump_regs(c, cmd->channel, 0x100);
		return;
	}
	tp_set_page(c, cmd->channel);
	old = tp_read(c, cmd->reg);
	if (!cmd->has_val) {
		pr_info("REG[chip:%u][chn:%u][0x%02x] =  0x%02x\n",
			cmd->chip, cmd->channel, cmd->reg, old);
		return;
	}
	i = cmd->or ? old | val : val;
	tp_write(c, cmd->reg, i);
	pr_info("W[chip:%u][chn:%u][0x%02x]: val 0x%02x -> 0x%02x\n",
		cmd->chip, cmd->channel, cmd->reg, old, i);
}

static ssize_t tp_proc_write(struct file *file, const char __user *ubuf,
			     size_t count, loff_t *ppos)
{
	char buf[128], *p, *q, *word;
	struct tp_proc_cmd cmd;

	if (!count || count >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, count))
		return -EFAULT;
	buf[count] = '\0';
	for (p = q = buf; *p; p++)
		if (!isspace(*p))
			*q++ = *p;
	*q = '\0';

	mutex_lock(&tp_lock);
	cmd = (struct tp_proc_cmd){ .chip = dump_chip, .channel = dump_channel };
	p = buf;
	while ((word = strsep(&p, ",")))
		if (*word && tp_proc_word(&cmd, word))
			pr_info("[AD]: unknown command: %s\n", word);

	if (cmd.help)
		tp_proc_help();
	else if (cmd.chip >= tp_num_chips)
		pr_err("The chip number [%u] must be in [0, %u]\n",
		       cmd.chip, tp_num_chips - 1);
	else if (cmd.reg > 0xff || cmd.val > 0xff)
		pr_err("The reg [%u] and the val [%u] must be in [0, 0xff]\n",
		       cmd.reg, cmd.val);
	else
		tp_proc_run(&cmd);
	mutex_unlock(&tp_lock);
	return count;
}

/* ---- module ---- */

static int __init tp_chips_init(void)
{
	int i, ret;

	for (i = 0; i < tp_num_chips; i++) {
		tp_chips[i].no = i;
		tp_chips[i].addr = TP_ADDR + i;
		tp_chips[i].output = output[i];
	}
	tp_audio_defaults(&tp_chips[0]);
	for (i = 0; i < tp_num_chips; i++) {
		ret = tp_chip_detect(&tp_chips[i]);
		if (ret)
			return ret;
		pr_info("tp2830: chip %d is %04x\n", i, tp_chips[i].id);
		tp_chip_init(&tp_chips[i]);
	}
	tp_audio_cascade();
	return 0;
}

static int __init tp_init(void)
{
	struct cmpi_proc_item *proc;
	int i, ret;

	if (tp_num_chips < 1 || tp_num_chips > TP_MAX_CHIPS) {
		pr_err("tp2830: chips=%u: 1 or 2 are possible\n", tp_num_chips);
		return -EINVAL;
	}
	for (i = 0; i < tp_num_chips; i++) {
		if (output[i] >= TP_OUTPUTS) {
			pr_err("tp2830: output=%u: 0 to 4 are possible\n", output[i]);
			return -EINVAL;
		}
	}
	tp_bus = i2c_get_adapter(TP_BUS);
	if (!tp_bus) {
		pr_err("tp2830: no I2C bus %d\n", TP_BUS);
		return -ENODEV;
	}

	CMPI_RegisterLogModule(FY_ID_AD, "ad", FY_LOG_ERR);
	ret = tp_chips_init();
	if (ret)
		goto err_log;
	ret = tp_detect_start();
	if (ret)
		goto err_log;
	ret = misc_register(&tp_dev);
	if (ret)
		goto err_thread;
	proc = CMPI_CreateProc("ad", tp_proc_show, NULL);
	if (proc)
		proc->write = tp_proc_write;
	return 0;

err_thread:
	tp_detect_stop();
err_log:
	CMPI_UnRegisterLogModule(FY_ID_AD);
	i2c_put_adapter(tp_bus);
	return ret;
}

static void __exit tp_exit(void)
{
	CMPI_RemoveProc("ad");
	misc_deregister(&tp_dev);
	tp_detect_stop();
	CMPI_UnRegisterLogModule(FY_ID_AD);
	i2c_put_adapter(tp_bus);
}

module_init(tp_init);
module_exit(tp_exit);

MODULE_DESCRIPTION("TechPoint TP28xx analogue camera front end");
MODULE_LICENSE("GPL");
