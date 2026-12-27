// SPDX-License-Identifier: GPL-2.0-only
/*
 * /proc/umap/ai, ao1, ao2, aenc and adec, in i2s.ko's format. What the driver
 * does not know itself comes from libmpi.
 */
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include "fybase.h"
#include "i2s.h"

static DEFINE_MUTEX(umap_mutex);
static struct umap_dev devs[I2S_DEVS];
static struct umap_aenc aenc[AENC_MAX_CHN];
static struct umap_adec adec[ADEC_MAX_CHN];

struct umap_dev *i2s_umap_get(int id)
{
	mutex_lock(&umap_mutex);
	return &devs[id];
}

void i2s_umap_put(void)
{
	mutex_unlock(&umap_mutex);
}

static int set_table(void *table, size_t size, const void __user *arg)
{
	void *copy = memdup_user(arg, size);

	if (IS_ERR(copy))
		return PTR_ERR(copy);
	mutex_lock(&umap_mutex);
	memcpy(table, copy, size);
	mutex_unlock(&umap_mutex);
	kfree(copy);
	return 0;
}

int i2s_umap_set_chns(int id, const void __user *arg)
{
	return set_table(devs[id].chn, sizeof(devs[id].chn), arg);
}

/* AENC's table comes to i2s-0, ADEC's to i2s-1 */
int i2s_umap_set_codec(int id, const void __user *arg)
{
	if (id == 0)
		return set_table(aenc, sizeof(aenc), arg);
	if (id == 1)
		return set_table(adec, sizeof(adec), arg);
	return 0;
}

/* ---- AI and AO ---- */

static const char *enabled(u32 on)
{
	return on ? "true" : "false";
}

static void show_dev(struct seq_file *m, int id, bool ai)
{
	const struct umap_dev *d = &devs[id];
	const char *name = ai ? "AI" : "AO", *dev = ai ? "   AiDev" : "   AoDev";
	const char *chn = ai ? "   AiChn" : "   AoChn";
	u32 points = d->fs / 25;
	int i;

	if (d->mode != (ai ? I2S_MODE_RX : I2S_MODE_TX))
		return;
	seq_printf(m, "-----%s DEV ATTR--------------------------------------------------------------------\n",
		   name);
	seq_printf(m, "%s   WorkMod   SampR   BitWid   ChnCnt   ClkCnt   ClkSel   SoundMod   PoiNum   ExFlag   FrmNum\n",
		   dev);
	seq_printf(m, "%5d%12s%8u%9u%9d%12d%6d%9s%9u%9s%9d\n", id, d->slave ? "Slave" : "Master",
		   d->fs, d->chn_width, d->chn_num, d->mclk, d->clk_div, "MONO", points,
		   d->format == I2S_FMT_CHN ? "chn" : "mix", I2S_NODES);
	seq_printf(m, "\n\n-----%s DEV STATUS--------------------------------------------------------------------\n",
		   name);
	seq_printf(m, "%s   DMASize   CBPhy   CBSize   ROffSet   WOffSet\n", dev);
	seq_printf(m, "%5d%10x%10x%8x%8s%8s\n", id, d->period, d->dma_phys,
		   d->period * I2S_NODES, "NA", "NA");
	seq_printf(m, "\n\n-----%s DEV EXTEND STATUS--------------------------------------------------------------------\n",
		   name);
	seq_printf(m, "%s   enTrack   bMute   Volume\n", dev);
	seq_printf(m, "%5d%10s%8s%8s\n", id, "NA", "NA", "NA");

	seq_printf(m, "\n\n-----%s CHN STATUS--------------------------------------------------------------------\n",
		   name);
	seq_printf(m, "%s%s   State   FrmNum   FrmSize   bEqbuf   uPhyaddr   bResmp   PoiNum   InSampR   OutSampR   ResampParm\n",
		   dev, chn);
	for (i = 0; i < I2S_INFO_CHNS; i++) {
		const struct umap_chn *c = &d->chn[i];

		if (!c->enabled)
			continue;
		seq_printf(m, "%5d%10d%10s%8u%8u%10d%12x%9d%8u%10d%10d%10d\n", id, i, "enable",
			   c->frm_num, c->frm_size, c->need_buf, c->phys, c->resample, points,
			   ai ? d->fs : c->rate, ai ? c->rate ?: d->fs : d->fs,
			   c->flags & 0xff);
	}

	seq_printf(m, "\n\n-----%s VQE STATUS--------------------------------------------------------------------\n",
		   name);
	seq_printf(m, "%s%s   State   SampRate   ANR-En   ANR-Param1   ANR-Param2   AGC-En   AGC-Param1   AGC-Param2   AGC-Param3   AEC-En   AEC-Param1   AEC-Param2\n",
		   dev, chn);
	for (i = 0; i < I2S_INFO_CHNS; i++) {
		const struct umap_chn *c = &d->chn[i];

		if (!(c->flags & UMAP_VQE))
			continue;
		seq_printf(m, "%5d%10d%10s%10u%10s%13x%13x%8s%12x%12x%12x%10s%12x%12x\n", id, i,
			   "enable", c->vqe_rate, enabled(c->flags & UMAP_ANR), c->anr[0],
			   c->anr[1], enabled(c->flags & UMAP_AGC), c->agc[0], c->agc[1],
			   c->agc[2], enabled(c->flags & UMAP_AEC), c->aec[0], c->aec[1]);
	}
	seq_puts(m, "\n\n");
}

static int ai_show(struct seq_file *m, void *v)
{
	seq_puts(m, "[ai] Version:[openfullhan]\n");
	mutex_lock(&umap_mutex);
	show_dev(m, 0, true);
	show_dev(m, 2, true);
	mutex_unlock(&umap_mutex);
	return 0;
}

static int ao1_show(struct seq_file *m, void *v)
{
	seq_puts(m, "[ao1] Version:[openfullhan]\n");
	mutex_lock(&umap_mutex);
	show_dev(m, 1, false);
	show_dev(m, 2, false);
	mutex_unlock(&umap_mutex);
	return 0;
}

static int ao2_show(struct seq_file *m, void *v)
{
	seq_puts(m, "[ao2] Version:[openfullhan]\n");
	mutex_lock(&umap_mutex);
	show_dev(m, 3, false);
	mutex_unlock(&umap_mutex);
	return 0;
}

/* ---- AENC and ADEC ---- */

static const char *type_name(u32 type)
{
	switch (type) {
	case 0x13:
		return "PT_G711A";
	case 0x14:
		return "PT_G711U";
	case 0x15:
		return "PT_G726";
	case 0x16:
		return "PT_G726_32K";
	case 0x18:
		return "PT_LPCM";
	case 0x25:
		return "AAC";
	}
	return "(null)";	/* as i2s.ko prints it */
}

static int aenc_show(struct seq_file *m, void *v)
{
	int i;

	seq_puts(m, "[aenc] Version:[openfullhan]\n");
	seq_puts(m, "-----AENC CHN STATUS--------------------------------------------------------------------\n");
	seq_puts(m, "   AencChn   State   enType   FrmCnt   FrmSize   EncodeSize   Fs   ChnWidth   TrkMode   bData\n");
	mutex_lock(&umap_mutex);
	for (i = 0; i < AENC_MAX_CHN; i++) {
		const struct umap_aenc *c = &aenc[i];

		if (c->enabled)
			seq_printf(m, "%8d%10s%10s%8d%10x%12d%8d%9d%9d%9u\n", i, "enable",
				   type_name(c->type), c->frm_cnt, c->frm_size, c->enc_size,
				   c->fs, c->chn_width, c->track, c->data);
	}
	mutex_unlock(&umap_mutex);
	seq_puts(m, "\n\n");
	return 0;
}

static int adec_show(struct seq_file *m, void *v)
{
	int i;

	seq_puts(m, "[adec] Version:[openfullhan]\n");
	seq_puts(m, "-----ADEC CHN ATTR--------------------------------------------------------------------\n");
	seq_puts(m, "   AdecChn   State   enType\tbBind   FrmCnt   FrmSize   Fs   ChnWidth   DecodeMode   AACSize\n");
	mutex_lock(&umap_mutex);
	for (i = 0; i < ADEC_MAX_CHN; i++) {
		const struct umap_adec *c = &adec[i];

		if (c->enabled & 0xffff)
			seq_printf(m, "%8d%10s%10s%8s%10x%10d%7d%9d%12d%12u\n", i, "enable",
				   type_name(c->type), c->enabled >> 16 ? "yes" : "no",
				   c->frm_cnt, c->frm_size, c->fs, c->chn_width, c->mode,
				   c->aac_size);
	}
	seq_puts(m, "\n\n-----ADEC CHN CACHE INFO--------------------------------------------------------------\n");
	seq_puts(m, "   AdecChn   PoolSize   CachedSize\tRdNum   WtNum   LastWtNum   GetCnt   LastGetCnt\n");
	for (i = 0; i < ADEC_MAX_CHN; i++) {
		const struct umap_adec *c = &adec[i];

		if (c->enabled & 0xffff)
			seq_printf(m, "%10d%10x%13x%12d%8d%12d%9d%13d\n", i, c->pool_size,
				   c->cached, c->rd, c->wt, c->last_wt, c->get, c->last_get);
	}
	mutex_unlock(&umap_mutex);
	seq_puts(m, "\n\n");
	return 0;
}

/* ---- libmpi's log levels ---- */

/*
 * "lv=3" written to /proc/umap/ai makes /proc/umap/log_ai3, which libmpi looks
 * for; "lv=0" or "clear" removes it.
 */
static struct umap_entry {
	const char *name;
	int (*show)(struct seq_file *m, void *v);
	u32 level;
} entries[] = {
	{ "ai", ai_show },
	{ "aenc", aenc_show },
	{ "ao1", ao1_show },
	{ "adec", adec_show },
	{ "ao2", ao2_show },
};

static int level_show(struct seq_file *m, void *v)
{
	return 0;
}

static void set_level(struct umap_entry *e, u32 level)
{
	char name[16];

	if (e->level) {
		snprintf(name, sizeof(name), "log_%s%u", e->name, e->level);
		CMPI_RemoveProc(name);
	}
	e->level = level;
	if (level) {
		snprintf(name, sizeof(name), "log_%s%u", e->name, level);
		if (!CMPI_CreateProc(name, level_show, NULL))
			e->level = 0;
	}
}

static ssize_t level_write(struct file *file, const char __user *buf, size_t count,
			   loff_t *ppos)
{
	const struct cmpi_proc_item *item = ((struct seq_file *)file->private_data)->private;
	char text[33], *cmd = text, *lv;
	size_t len = min(count, sizeof(text) - 1);
	u32 level = 0;

	if (copy_from_user(text, buf, len))
		return -EFAULT;
	text[len] = 0;
	lv = strsep(&cmd, ";");
	lv = strim(lv);
	if (!strncmp(lv, "lv=", 3)) {
		if (kstrtou32(lv + 3, 0, &level) || level > 7)
			return -EINVAL;
	} else if (strcmp(lv, "clear")) {
		return -EINVAL;
	}
	mutex_lock(&umap_mutex);
	set_level(item->data, level);
	mutex_unlock(&umap_mutex);
	return count;
}

void i2s_umap_exit(void)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(entries); i++) {
		CMPI_RemoveProc(entries[i].name);
		set_level(&entries[i], 0);
	}
}

int i2s_umap_init(void)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(entries); i++) {
		struct cmpi_proc_item *item = CMPI_CreateProc(entries[i].name, entries[i].show,
							      &entries[i]);

		if (!item) {
			i2s_umap_exit();
			return -ENOMEM;
		}
		item->write = level_write;
	}
	return 0;
}
