// SPDX-License-Identifier: GPL-2.0
/* /proc/driver/bgm, with the table of Molchip's module */
#include <linux/proc_fs.h>
#include <linux/seq_file.h>

#include "bgm.h"

#define NAME	"driver/bgm"

static void line(struct seq_file *m, u32 n)
{
	while (n--)
		seq_putc(m, '-');
	seq_putc(m, '\n');
}

static void show_chn(struct seq_file *m, const struct bgm_chn *c)
{
	const struct bgm_table *t = &c->table;

	seq_printf(m, "%7u%8s%7u%7u%7u%7u%8u%8u%11u%16u%14u",
		   c->id, c->running ? "OPEN" : "CLOSE", c->w, c->h, c->max_w, c->max_h,
		   c->queued, c->lost, 0, c->interval, 0);
	seq_printf(m, "%20x%6u%3u%13u%8u%13u%9u%11u\n", c->phys + c->at.pkg, BGM_PKG_WORDS * 4,
		   c->level, t->period[min(c->level, t->num)],
		   c->nres ? c->res[c->last].set : 0, c->nres ? c->res[c->last].set : 0,
		   c->set, c->cost_us);
}

static int show(struct seq_file *m, void *v)
{
	const struct bgm_stat *s = &bgm_stat;
	u32 i;

	line(m, 113);
	seq_puts(m, "    BGM STATUS\n");
	line(m, 113);
	seq_puts(m, "SDK    VERSION : V1.1.1\n");
	seq_puts(m, "DRIVER VERSION : openfullhan\n");
	seq_puts(m, "BUILD  DATE    : -\n");
	seq_printf(m, "[HW Status:%s][Kick Cnt:%u] [Finish Cnt:%u]\n",
		   s->busy ? "BUSY" : "IDLE", s->kicks, s->done);
	seq_puts(m, "    Chn    Stat  Width   Heigh   MaxW    MaxH   Wait_cnt  Lost_cnt  Bkg_Init_Cnt  Sgau_Update_Cnt  Mgau_Enable  PKG       Size  Mv_level  GOP_value Latest_idx   R_index   W_index  Sw_avg\n\n");
	line(m, 125);
	mutex_lock(&bgm_mutex);
	spin_lock_bh(&bgm_lock);
	for (i = 0; i < BGM_CHNS; i++)
		if (bgm_chns[i])
			show_chn(m, bgm_chns[i]);
	spin_unlock_bh(&bgm_lock);
	mutex_unlock(&bgm_mutex);
	line(m, 122);
	seq_puts(m, "BGM detail information:\n");
	seq_printf(m, "[Interrupt cnt:%u][HW cnt:%u][SW cnt:%u][SW charge cnt:%u]\n",
		   s->irqs, s->done, s->woken, s->analysed);
	seq_printf(m, "[Timeout cnt:%u][Late interrupt cnt:%u]\n", s->timeouts, s->late_irqs);
	line(m, 123);
	return 0;
}

int bgm_proc_init(void)
{
	return proc_create_single(NAME, 0444, NULL, show) ? 0 : -ENOMEM;
}

void bgm_proc_exit(void)
{
	remove_proc_entry(NAME, NULL);
}
