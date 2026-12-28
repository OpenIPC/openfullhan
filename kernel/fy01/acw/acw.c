// SPDX-License-Identifier: GPL-2.0-only
/*
 * /dev/acw: the external audio codec of a Molchip FY01 board.
 *
 * project=none (what the SDK's loadko.sh sets) is a board without a codec that
 * needs setting up: there is no node, libmpi does without it. project=nau88c10
 * is the Nuvoton NAU88C10 on I2C bus 0. libmpi's cfgACW() opens the node and
 * sends the calls below. The register values are those of acw.ko (GPL) in
 * Molchip's SDK release.
 */
#include <linux/i2c.h>
#include <linux/math64.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>

#include "fybase.h"

#define NAU_BUS		0
#define NAU_ADDR	0x1a
#define NAU_REGS	0x4f
#define NAU_MCLK	12000000

/* the registers' bits that are set apart from the rest */
#define NAU_CLOCK	0x06
#define NAU_SLAVE_MASTER	BIT(0)
#define NAU_FROM_PLL	BIT(8)

/* Low byte of the call's number. Molchip's _IOC() size is 4 in all of them. */
enum {
	ACW_INIT	= 0x12,
	ACW_AI_CFG	= 0x13,
	ACW_ADC_CTRL	= 0x14,
	ACW_ADC_GAIN	= 0x18,
	ACW_PGA_GAIN	= 0x1a,
	ACW_AO_CFG	= 0x1e,
	ACW_DAC_CTRL	= 0x1f,
	ACW_DAC_GAIN	= 0x23,
	ACW_SPK_GAIN	= 0x24,
	ACW_VERSION	= 0x29,
	ACW_HPF		= 0x2a,
	ACW_ALC		= 0x2b,
	ACW_NOTCH	= 0x2c,
	ACW_NOISE_GATE	= 0x2d,
	ACW_LIMITER	= 0x2e,
	ACW_MUTE	= 0x2f,
	ACW_MISC	= 0x30,
	ACW_EQ		= 0x31,
	ACW_POWER_ON	= 0x32,
};

#define ACW_IOW(nr)	_IOW('x', nr, u32)

/* what a stream needs of the codec */
struct acw_cfg {
	u8 reserved0[5];
	u8 width;
	u8 reserved1[2];
	u32 fs;
	u32 reserved2[2];
	u32 master;
};

static char *project = "none";
module_param(project, charp, 0444);
MODULE_PARM_DESC(project, "codec of the board: none or nau88c10");

static struct i2c_client *nau;
static struct cmpi_proc_item *acw_proc;
static DEFINE_MUTEX(acw_mutex);

/* ---- registers: 7 bits of address, 9 bits of data ---- */

static int nau_write(u8 reg, u16 val)
{
	u8 buf[2] = { reg << 1 | (val >> 8 & 1), val };
	int ret = i2c_master_send(nau, buf, sizeof(buf));

	if (ret < 0)
		return ret;
	return ret == sizeof(buf) ? 0 : -EIO;
}

static int nau_read(u8 reg)
{
	u8 addr = reg << 1, buf[2];
	struct i2c_msg msg[2] = {
		{ .addr = nau->addr, .len = 1, .buf = &addr },
		{ .addr = nau->addr, .flags = I2C_M_RD, .len = 2, .buf = buf },
	};
	int ret = i2c_transfer(nau->adapter, msg, 2);

	if (ret < 0)
		return ret;
	return ret == 2 ? (buf[0] << 8 | buf[1]) & 0x1ff : -EIO;
}

static int nau_update(u8 reg, u16 mask, u16 val)
{
	int old = nau_read(reg);

	if (old < 0)
		return old;
	return nau_write(reg, (old & ~mask) | (val & mask));
}

struct nau_reg {
	u8 reg;
	u16 val;
};

static int nau_write_all(const struct nau_reg *r, int n)
{
	int i, ret = 0;

	for (i = 0; i < n && !ret; i++)
		ret = nau_write(r[i].reg, r[i].val);
	return ret;
}

static const struct nau_reg nau_defaults[] = {
	{ 0x00, 0x000 },		/* software reset */
	{ 0x01, 0x17d }, { 0x02, 0x015 }, { 0x03, 0x0ed },	/* power */
	{ 0x04, 0x010 }, { 0x05, 0x000 },	/* I2S, 16 bits; no companding */
	{ 0x06, 0x1ad }, { 0x07, 0x00a },	/* clock from the PLL, 8 kHz */
	{ 0x0a, 0x008 }, { 0x0b, 0x0ff },	/* DAC */
	{ 0x0e, 0x108 }, { 0x0f, 0x0ff },	/* ADC */
	{ 0x18, 0x032 }, { 0x19, 0x000 },	/* DAC limiter */
	{ 0x1b, 0x000 }, { 0x1c, 0x000 }, { 0x1d, 0x000 }, { 0x1e, 0x000 }, /* notch */
	{ 0x20, 0x038 }, { 0x21, 0x00b }, { 0x22, 0x132 }, { 0x23, 0x000 }, /* ALC */
	{ 0x24, 0x018 }, { 0x25, 0x00c }, { 0x26, 0x093 }, { 0x27, 0x0e9 }, /* PLL */
	{ 0x28, 0x000 },
	{ 0x2c, 0x003 }, { 0x2d, 0x010 }, { 0x2f, 0x100 },	/* input */
	{ 0x31, 0x002 }, { 0x32, 0x001 }, { 0x36, 0x039 }, { 0x38, 0x001 }, /* output */
	{ 0x3a, 0x010 }, { 0x3b, 0x000 }, { 0x3c, 0x000 }, { 0x3d, 0x000 },
	{ 0x45, 0x001 }, { 0x49, 0x005 },
};

/* ---- clock ---- */

static int nau_set_rate(u32 fs)
{
	/* register 7: filters for the rate; register 6: divider of the clock */
	static const struct {
		u32 fs;
		u8 filter, div;
	} rates[] = {
		{ 8000, 0xa, 0xa0 }, { 11025, 0x8, 0x00 }, { 16000, 0x6, 0x60 },
		{ 22050, 0x4, 0x00 }, { 32000, 0x2, 0x20 },
	};
	u8 filter = 0, div = 0;
	int i, ret;

	for (i = 0; i < ARRAY_SIZE(rates); i++) {
		if (rates[i].fs == fs) {
			filter = rates[i].filter;
			div = rates[i].div;
		}
	}
	ret = nau_update(0x07, 0x00e, filter);
	return ret ?: nau_update(NAU_CLOCK, 0x0e0, div);
}

/* The PLL makes 90 to 100 MHz; the codec gets it divided to 256 * fs */
static int nau_set_pll(u32 fs)
{
	static const u8 scaler[] = { 10, 15, 20, 30, 40, 60, 80, 120 };
	u32 f2 = 0, ratio, frac;
	int i, best = 0, pre = 0, ret;

	for (i = 0; i < ARRAY_SIZE(scaler); i++) {
		u64 f = div_u64((u64)fs * scaler[i] * 1024, 10);

		if (f > 90000000 && f < 100000000 && f > f2) {
			f2 = f;
			best = i;
		}
	}
	if (!f2)
		return -EINVAL;

	/* multiplier: 4 bits and a fraction of 24 bits */
	ratio = div_u64((u64)f2 << 28, NAU_MCLK);
	if (ratio >> 28 < 6) {
		pre = BIT(4);
		ratio = div_u64((u64)f2 << 29, NAU_MCLK);
	}
	frac = (ratio & 0xfffffff) >> 4;
	ret = nau_update(0x24, 0x01f, pre | ratio >> 28);
	ret = ret ?: nau_write(0x25, frac >> 18);
	ret = ret ?: nau_write(0x26, frac >> 9 & 0x1ff);
	ret = ret ?: nau_write(0x27, frac & 0x1ff);
	ret = ret ?: nau_update(NAU_CLOCK, 0x0e0, best << 5);
	return ret ?: nau_update(NAU_CLOCK, NAU_FROM_PLL, NAU_FROM_PLL);
}

static int nau_config(const struct acw_cfg *cfg)
{
	int ret, width;

	switch (cfg->width) {
	case 16:
		width = 0x00;
		break;
	case 20:
		width = 0x20;
		break;
	case 24:
		width = 0x40;
		break;
	case 32:
		width = 0x60;
		break;
	default:
		return -EINVAL;
	}
	ret = nau_set_rate(cfg->fs);
	ret = ret ?: nau_set_pll(cfg->fs);
	ret = ret ?: nau_update(0x04, 0x060, width);
	return ret ?: nau_update(NAU_CLOCK, NAU_SLAVE_MASTER, cfg->master);
}

/* ---- calls: most of them carry the registers' values in the argument itself ---- */

static int nau_notch(u32 arg)
{
	/* a0 and a1, 14 bits each, in two registers each; bit 8 loads them */
	const struct nau_reg r[] = {
		{ 0x1b, (arg & 0xffff) >> 9 | (arg & 3) << 7 },
		{ 0x1c, (arg & 2) << 7 | (arg & 0x1ff) >> 2 },
		{ 0x1d, (arg & 2) << 7 | (arg & 0x3fffffff) >> 23 },
		{ 0x1e, (arg & 2) << 7 | (arg & 0x7fffff) >> 16 },
	};

	return nau_write_all(r, ARRAY_SIZE(r));
}

static int nau_eq(const void __user *arg)
{
	u16 v[5];
	int i, ret = 0;

	if (copy_from_user(v, arg, sizeof(v)))
		return -EFAULT;
	for (i = 0; i < ARRAY_SIZE(v) && !ret; i++)
		ret = nau_write(0x12 + i, v[i] & (i == 4 ? 0x7f : 0x1ff));
	return ret;
}

static int nau_power(const void __user *arg)
{
	static const u8 reg[] = { 0x01, 0x02, 0x03, 0x3a };
	u16 v[4];
	int i, ret = 0;

	if (copy_from_user(v, arg, sizeof(v)))
		return -EFAULT;
	for (i = 0; i < ARRAY_SIZE(v) && !ret; i++)
		ret = nau_write(reg[i], v[i] & 0x1ff);
	return ret;
}

static int nau_call(unsigned int cmd, unsigned long arg)
{
	const void __user *user = (const void __user *)arg;
	struct acw_cfg cfg;
	int ret;

	switch (cmd) {
	case ACW_IOW(ACW_INIT):
		return nau_write_all(nau_defaults, ARRAY_SIZE(nau_defaults));
	case ACW_IOW(ACW_AI_CFG):
	case ACW_IOW(ACW_AO_CFG):
		if (copy_from_user(&cfg, user, sizeof(cfg)))
			return -EFAULT;
		return nau_config(&cfg);
	case ACW_IOW(ACW_ADC_CTRL):
		return nau_write(0x0e, arg & 0x0f);
	case ACW_IOW(ACW_ADC_GAIN):
		return nau_write(0x0f, arg & 0xff);
	case ACW_IOW(ACW_PGA_GAIN):
		return nau_write(0x2d, arg & 0x1ff);
	case ACW_IOW(ACW_DAC_CTRL):
		ret = nau_write(0x0a, arg & 0x7f);
		return ret ?: nau_write(0x32, (arg & 0x7fffff) >> 16);
	case ACW_IOW(ACW_DAC_GAIN):
		return nau_write(0x0b, arg & 0xff);
	case ACW_IOW(ACW_SPK_GAIN):
		return nau_write(0x36, arg & 0x1ff);
	case ACW_IOW(ACW_HPF):
		return nau_update(0x0e, 0x1f0, (arg & 0x1f) << 4);
	case ACW_IOW(ACW_ALC):
		ret = nau_write(0x20, arg & 0x1ff);
		ret = ret ?: nau_write(0x21, arg >> 9 & 0x1ff);
		return ret ?: nau_write(0x22, arg >> 18 & 0x1ff);
	case ACW_IOW(ACW_NOTCH):
		return nau_notch(arg);
	case ACW_IOW(ACW_NOISE_GATE):
		return nau_write(0x23, arg & 0x1ff);
	case ACW_IOW(ACW_LIMITER):
		ret = nau_write(0x18, arg & 0x1ff);
		return ret ?: nau_write(0x19, arg >> 9 & 0x1ff);
	case ACW_IOW(ACW_MUTE):
		return 0;	/* does nothing in acw.ko either */
	case ACW_IOW(ACW_MISC):
		return nau_write(0x49, arg & 0x1ff);
	case ACW_IOW(ACW_EQ):
		return nau_eq(user);
	case ACW_IOW(ACW_POWER_ON):
		return nau_power(user);
	case _IOR('x', ACW_VERSION, u32):
		ret = nau_read(0x3e);
		return ret < 0 ? ret : put_user(ret, (u32 __user *)arg);
	}
	return -EPERM;	/* acw.ko's answer: -1 */
}

static long acw_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	int ret;

	mutex_lock(&acw_mutex);
	ret = nau_call(cmd, arg);
	mutex_unlock(&acw_mutex);
	return ret;
}

static const struct file_operations acw_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= acw_ioctl,
};

static struct miscdevice acw_misc = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= "acw",
	.fops	= &acw_fops,
};

/* ---- /proc/umap/acw ---- */

static int acw_show(struct seq_file *m, void *v)
{
	int i, val;

	seq_puts(m, "[acw] Version:[openfullhan]\n");
	if (!nau)
		return 0;
	mutex_lock(&acw_mutex);
	/* the space at the end is acw.ko's */
	for (i = 0; i < NAU_REGS; i++) {
		val = nau_read(i);
		seq_printf(m, "reg:%x data:%04x \n", i, val < 0 ? 0 : val);
	}
	mutex_unlock(&acw_mutex);
	return 0;
}

/* "8k", "16k", "32k", "48k", "master", "slave", "w <address> <value>" */
static ssize_t acw_proc_write(struct file *file, const char __user *ubuf,
			      size_t len, loff_t *pos)
{
	unsigned int reg, val;
	char buf[64], *cmd;
	int ret;

	if (!len || len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = 0;
	cmd = strim(buf);
	if (!nau)
		return -ENODEV;

	mutex_lock(&acw_mutex);
	if (!strcmp(cmd, "8k"))
		ret = nau_set_rate(8000);
	else if (!strcmp(cmd, "16k"))
		ret = nau_set_rate(16000);
	else if (!strcmp(cmd, "32k"))
		ret = nau_set_rate(32000);
	else if (!strcmp(cmd, "48k"))
		ret = nau_set_rate(48000);
	else if (!strcmp(cmd, "master") || !strcmp(cmd, "slave"))
		ret = nau_update(NAU_CLOCK, NAU_SLAVE_MASTER, cmd[0] == 'm');
	else if (sscanf(cmd, "w %i %i", &reg, &val) == 2 && reg < 0x80 && val < 0x200)
		ret = nau_write(reg, val);
	else
		ret = -EINVAL;
	mutex_unlock(&acw_mutex);
	return ret ?: len;
}

/* ---- module ---- */

static int __init nau_probe(void)
{
	static const struct i2c_board_info info = { I2C_BOARD_INFO("nau88c10", NAU_ADDR) };
	struct i2c_adapter *adap = i2c_get_adapter(NAU_BUS);
	int ret;

	if (!adap) {
		pr_err("acw: no I2C bus %d\n", NAU_BUS);
		return -ENODEV;
	}
	nau = i2c_new_client_device(adap, &info);
	i2c_put_adapter(adap);
	if (IS_ERR(nau)) {
		ret = PTR_ERR(nau);
		nau = NULL;
		return ret;
	}
	ret = nau_read(0x3e);
	if (ret < 0) {
		pr_err("acw: no NAU88C10 at %#x: %d\n", NAU_ADDR, ret);
		goto err;
	}
	ret = misc_register(&acw_misc);
	if (!ret)
		return 0;
err:
	i2c_unregister_device(nau);
	nau = NULL;
	return ret;
}

static int __init acw_init(void)
{
	int ret;

	if (!strcmp(project, "nau88c10")) {
		ret = nau_probe();
		if (ret)
			return ret;
	} else if (strcmp(project, "none") && project[0]) {
		pr_err("acw: project=%s is not supported\n", project);
		return -EINVAL;
	}
	acw_proc = CMPI_CreateProc("acw", acw_show, NULL);
	if (acw_proc)
		acw_proc->write = acw_proc_write;
	return 0;
}

static void __exit acw_exit(void)
{
	if (acw_proc)
		CMPI_RemoveProc("acw");
	if (nau) {
		misc_deregister(&acw_misc);
		i2c_unregister_device(nau);
	}
}

module_init(acw_init);
module_exit(acw_exit);
MODULE_DESCRIPTION("Molchip FY01 external audio codec");
MODULE_LICENSE("GPL");
