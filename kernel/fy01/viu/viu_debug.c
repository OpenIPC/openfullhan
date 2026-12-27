// SPDX-License-Identifier: GPL-2.0
/* /proc/umap/vi, in viu.ko's format */
#include <linux/math64.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include "viu_mpp.h"
#include "viu_proc.h"

static bool show_lld;

static const char *name_of(const char *const *names, u32 cnt, u32 i)
{
	return i < cnt && names[i] ? names[i] : "N/A";
}

static void show_param(struct seq_file *m)
{
	static const char *const ec[] = { "None", "128byte", "160byte", "192byte" };

	seq_puts(m, "-----MODULE PARAM--------------------------------------------------------------\n");
	seq_printf(m, "%16s%15s\n", "vi_vb_source", "compress");
	seq_printf(m, "%16d%15s\n", vi_vb_source, ec[viu_get_ec()]);
}

static void show_devs(struct seq_file *m)
{
	static const char *const intf[] = {
		[VIU_BT656] = "BT656",
		[VIU_BT1120_STANDARD] = "Std",
		[VIU_BT1120_INTERLEAVED] = "Interld",
	};
	static const char *const mux[] = { "1Mux", "2Mux", "4Mux" };
	static const char *const edge[] = { "SINGLE UP", "SINGLE DOWN", "DOUBLE" };
	int i;

	seq_puts(m, "\n-----VI DEV ATTR---------------------------------------------------------------\n");
	seq_printf(m, "%4s%8s%8s%12s\n", "Dev", "IntfM", "WkM", "CLKM");
	for (i = 0; i < VIU_MAX_DEV; i++) {
		const struct viu_dev_attr *a = &viu_devs[i].attr;

		if (viu_devs[i].enabled)
			seq_printf(m, "%4d%8s%8s%12s\n", i,
				   name_of(intf, ARRAY_SIZE(intf), a->intf),
				   name_of(mux, ARRAY_SIZE(mux), a->mux),
				   name_of(edge, ARRAY_SIZE(edge), a->clk_edge));
	}
}

static const char *format_name(u32 format)
{
	return format == PIXEL_FORMAT_YUV_SEMIPLANAR_422 ? "SP422" :
	       format == PIXEL_FORMAT_YUV_SEMIPLANAR_420 ? "SP420" : "N/A";
}

static void show_attr(struct seq_file *m, u32 opt)
{
	bool master = opt == VIU_LLD_OPT_MASTER;
	int i;

	seq_printf(m, "%7s%5s%5s%6s%6s%6s%6s%7s%6s%10s%7s%7s%7s%7s", "PhyChn", "CapX", "CapY",
		   "CapW", "CapH", "DstW", "DstH", "Mirror", "Flip", "PixFom", "SrcRat",
		   "DstRat", "Depth", "VBNs");
	if (master)
		seq_printf(m, "%10s%6s", "UserPic", "Irq");
	seq_putc(m, '\n');
	for (i = 0; i < VIU_MAX_CHN; i++) {
		const struct viu_chn *c = &viu_chns[opt][i];
		const struct viu_chn_attr *a = &c->attr;

		if (!c->enabled)
			continue;
		seq_printf(m, "%7d%5d%5d%6d%6d%6d%6d%7d%6d%10s%7d%7d%7d%7u", i, a->x, a->y,
			   a->w, a->h, a->dst_w, a->dst_h, a->mirror, a->flip,
			   format_name(a->pixel_format), a->src_rate, a->dst_rate,
			   READ_ONCE(c->queue.depth), c->vb_cnt);
		if (master)
			seq_printf(m, "%10c%6c", c->userpic ? 'Y' : 'N', c->irq_off ? 'N' : 'Y');
		seq_putc(m, '\n');
	}
}

static bool get_stats(u32 opt, u32 phys, struct viu_stats *s, u32 *used)
{
	struct viu_chn *c = &viu_chns[opt][phys];
	int i;

	if (!c->enabled)
		return false;
	*used = 0;
	spin_lock_bh(&c->lock);
	*s = c->stats;
	for (i = 0; i < VIU_SLOTS; i++)
		*used += !!c->slot[i].phys;
	spin_unlock_bh(&c->lock);
	return true;
}

static void show_stats(struct seq_file *m, u32 opt)
{
	const char *name = opt == VIU_LLD_OPT_MASTER ? "Master" : "Slave";
	struct viu_stats s;
	u32 used, ms, fps, rest;
	int i;

	seq_printf(m, "\n-----VI PHYCHN STATUS 1 %s ----------------------------------------------------------\n",
		   name);
	seq_printf(m, "%7s%12s%12s%8s%12s%12s%8s%8s%8s%8s%8s\n", "PhyChn", "IntCnt", "ValidInt",
		   "VbFail", "time(s)", "fps(T)", "fps(1)", "IntT", "SendT", "VBGetT", "LostInt");
	for (i = 0; i < VIU_MAX_CHN; i++) {
		if (!get_stats(opt, i, &s, &used))
			continue;
		ms = viu_stats_ms(&s);
		fps = s.int_cnt;
		rest = 0;
		if (ms >= 1000)
			fps = div_u64_rem(div_u64(s.valid_int * 100000ULL, ms), 100, &rest);
		seq_printf(m, "%7d%12d%12d%8d%12u%9d.%02d%8d%8d%8d%8d%8d\n", i, s.int_cnt,
			   s.valid_int, s.vb_fail, ms / 1000, fps, rest, s.fps, s.int_time,
			   s.send_time, s.vb_time, s.lost_int);
	}

	seq_printf(m, "\n-----VI PHYCHN STATUS 2 %s ----------------------------------------------------------\n",
		   name);
	seq_printf(m, "%7s%8s%8s%12s%12s%12s%8s%8s%8s%8s\n", "PhyChn", "MaxIntT", "IntGapT",
		   "MaxGapT", "OverCnt", "LIntCnt", "SendT", "VBGetT", "VBUsed", "SendF");
	for (i = 0; i < VIU_MAX_CHN; i++) {
		if (!get_stats(opt, i, &s, &used))
			continue;
		seq_printf(m, "%7d%8d%8d%12d%12d%12d%8d%8d%8d%8d\n", i, s.max_int_time,
			   s.int_gap, s.max_int_gap, s.over_cnt, s.long_cnt,
			   s.send_time_at_max, s.vb_time_at_max, used, s.send_fail);
	}
}

int viu_proc_show(struct seq_file *m, void *v)
{
	static const char *const attr =
		"\n-----VI PHYCHN ATTR------------------------------------------------------------------------\n";
	int i;

	mutex_lock(&viu_mutex);
	seq_puts(m, "\n[VIU] Version:[openfullhan]\n\n");
	show_param(m);
	show_devs(m);
	seq_puts(m, attr);
	seq_puts(m, attr);	/* viu.ko has it twice, and there are parsers */
	show_attr(m, VIU_LLD_OPT_MASTER);
	seq_puts(m, "\n-----VI PHYCHN MINOR ATTR------------------------------------------------------------\n");
	show_attr(m, VIU_LLD_OPT_SLAVE);
	show_stats(m, VIU_LLD_OPT_MASTER);
	show_stats(m, VIU_LLD_OPT_SLAVE);

	seq_puts(m, "\n-----VI CHN Bind Status ----------------------------------------------------------\n");
	seq_printf(m, "%12s%12s\n", "CHN", "PhyChn");
	for (i = 0; i < VIU_MAX_CHN; i++)
		if (viu_chn2phys(i) != i)
			seq_printf(m, "%12d%12d\n", i, viu_chn2phys(i));
	if (show_lld) {
		seq_puts(m, "\n-----VI CHN LLD Status ----------------------------------------------------------\n");
		viu_lld_dump_mgr(m);
	}
	seq_putc(m, '\n');
	mutex_unlock(&viu_mutex);
	return 0;
}

/* Commands with "," or ";" between them: help, lld=0, lld=1 */
ssize_t viu_proc_write(struct file *file, const char __user *buf,
		       size_t count, loff_t *ppos)
{
	char text[64], *next = text, *cmd;
	u32 val;

	if (!count || count >= sizeof(text))
		return -EINVAL;
	if (copy_from_user(text, buf, count))
		return -EFAULT;
	text[count] = 0;

	while ((cmd = strsep(&next, ",;"))) {
		cmd = strim(cmd);
		if (!strcmp(cmd, "help"))
			pr_info("Usage:\n  echo lld=1 > /proc/umap/vi\n       show viu lld info in vi proc\n");
		else if (!strncmp(cmd, "lld=", 4) && !kstrtou32(cmd + 4, 0, &val))
			show_lld = val;
	}
	return count;
}
