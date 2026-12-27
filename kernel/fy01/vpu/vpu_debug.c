// SPDX-License-Identifier: GPL-2.0
/*
 * /proc/umap/vpu, with the same tables as the vendor's module. Written to, it
 * takes gosd=1 (show the logos too) and stop_kick=1 (start no more pictures).
 */
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include "vpu.h"

/* The vendor's module has so many places for pictures in work */
#define QUEUE_LEN	400

static long show_logos;

static const char *yes(u32 v)
{
	return v == 1 ? "Y" : "N";
}

static const char *format_name(u32 f)
{
	switch (f) {
	case PIXEL_FORMAT_YUV_SEMIPLANAR_422:
		return "422-sp";
	case PIXEL_FORMAT_YUV_SEMIPLANAR_420:
		return "420-sp";
	case PIXEL_FORMAT_YUV_420_BLOCK:
		return "420-b";
	default:
		return f >= 0x16 && f <= 0x2c ? "" : "N/A";
	}
}

static const char *compress_name(u32 c)
{
	switch (c) {
	case COMPRESS_MODE_NONE:
		return "none";
	case COMPRESS_MODE_SLICE:
		return "slice";
	case COMPRESS_MODE_TILE_192:
	case COMPRESS_MODE_TILE_224:
	case COMPRESS_MODE_TILE_256:
		return "tile";
	default:
		return c < 14 ? "" : "N/A";
	}
}

static const char *input_name(enum vpu_fmt f)
{
	switch (f) {
	case VPU_FMT_420:
		return "420-sp";
	case VPU_FMT_422:
		return "422-sp";
	case VPU_FMT_422_1D:
		return "422-1d";
	case VPU_FMT_422_SLICE:
		return "422-slice";
	case VPU_FMT_422_FIELD:
		return "422-field";
	default:
		return "N/A";
	}
}

static const char *logo_name(u32 f)
{
	static const char * const names[] = {
		"1bpp", "2bpp", "4bpp", "8bpp", "", "4444", "", "565", "1555", "", "8888",
	};

	return f < ARRAY_SIZE(names) ? names[f] : "N/A";
}

static const char *fps(const struct vpu_rate *r, char s[16])
{
	if (!r->mean)
		return "0.00";
	snprintf(s, 16, "%lu.%02lu", USEC_PER_SEC / r->mean,
		 USEC_PER_SEC % r->mean * 100 / r->mean);
	return s;
}

/* The groups in the order of their numbers; all shows run under vpu_mutex */
#define for_each_grp(g, i)					\
	for ((i) = 0; (i) < VPU_GRPS; (i)++)			\
		if (!!((g) = vpu_grp_find(i)))

static void show_hw(struct seq_file *m)
{
	const struct vpu_hw_stat *hw = &vpu_hw_stat;
	bool busy = vpu_job_active();
	struct vpu_grp *g;
	u32 i;

	seq_puts(m, "\n-------------------------VPSS HW INFO-----------------------------------\n");
	seq_printf(m, "%12s%12s%15s%14s%12s%12s%12s%12s\n", "Pic_Start", "Pic_End",
		   "Kick_Off_NUM", "slice_err", "waitNum", "busyNum", "freeNum", "RegStatus");
	seq_printf(m, "%12d%12d%15d%14d%12d%12d%12d%12x\n", hw->starts, hw->ends, hw->kicks,
		   hw->slice_err, vpu_job_queued(), busy, QUEUE_LEN - busy, hw->busy);

	seq_puts(m, "\n-------------------------VPSS Grp HW INFO-----------------------------------\n");
	seq_printf(m, "%8s%12s%12s%12s%12s%14s%14s%14s%15s%15s%10s%10s%10s%10s%10s%10s\n",
		   "GrpId", "Pixformat", "lld_width", "lld_height", "submit_cnt",
		   "kickoff_cnt", "pic_start_cnt", "pic_end_cnt", "pic_status_cnt",
		   "nr3d_cmprate", "pkg_addr1", "pkg_size1", "pkg_addr2", "pkg_size2",
		   "nrChnIdx0", "nrChnIdx1");
	for_each_grp(g, i) {
		const struct vpu_pkg *p = g->regs.pkg;

		seq_printf(m, "%8d%12s%12d%12d%12d%14d%14d%14d%15d%15d%10x%10x%10x%10x%10d%10d\n",
			   i, input_name(g->in.fmt), g->in_w, g->in.h, g->st.submits,
			   g->st.kicks, g->st.starts, g->st.ends, g->st.bad_status,
			   g->nr_on ? VPU_RATE_SLICE : VPU_RATE_NONE,
			   p[0].phys, VPU_PKG_ROOM, p[1].phys, p[1].phys ? VPU_PKG_ROOM : 0,
			   g->nr_idx[0], g->regs.in.num > 1 ? g->nr_idx[1] : -1);
	}
}

static void show_grps(struct seq_file *m)
{
	static const char * const die[] = { "nodie", "auto", "die" };
	struct vpu_grp *g;
	u32 i;

	seq_puts(m, "\n-------------------------VPSS GRP ATTR-----------------------------------\n");
	seq_printf(m, "%8s%8s%8s%8s%8s%8s%8s%14s%12s%14s%8s%8s%8s\n", "GrpID", "MaxW",
		   "MaxH", "PixFmt", "DieMode", "NrEn", "APC", "PurpleEn", "GammaEn",
		   "ChromaEn", "LcEn", "HistEn", "IeEn");
	for_each_grp(g, i) {
		const struct vpu_grp_attr *a = &g->attr;

		seq_printf(m, "%8d%8d%8d%8s%8s%8s%8s%14s%12s%14s%8s%8s%8s\n", i, a->max_w,
			   a->max_h, format_name(a->pixel_format), die[a->die_mode],
			   yes(a->nr), yes(a->apc), yes(a->purple), yes(a->gamma),
			   yes(a->chroma), yes(a->lc), yes(a->hist), yes(a->ie));
	}
	seq_puts(m, "\n");
}

static void show_crops(struct seq_file *m)
{
	struct vpu_grp *g;
	u32 i, c;

	seq_puts(m, "\n----------------------VPSS CHN ATTR INFORMATION-----------------------\n");
	seq_printf(m, "%8s%8s%10s%8s%8s%8s%8s\n", "GrpID", "ChnID", "bEnable", "Sx", "Sy",
		   "Width", "Height");
	for_each_grp(g, i)
		for (c = 0; c < VPU_CHNS; c++) {
			const struct vpu_crop *a = &g->chn[c].attr;

			if (a->en)
				seq_printf(m, "%8d%8d%8d%8d%8d%8d%8d\n", i, c, a->en, a->x,
					   a->y, a->w, a->h);
		}
	seq_puts(m, "\n");
}

/* In an auto channel these are the last picture's, from the video output */
static void auto_mode(const struct vpu_chn *ch, struct vpu_chn_mode *d)
{
	d->w = ch->w;
	d->h = ch->h;
	d->compress = COMPRESS_MODE_NONE;
	d->rate = ch->out.rate;
	switch (ch->out.fmt) {
	case VPU_FMT_420_TILE:
		d->compress = COMPRESS_MODE_TILE_192;
		fallthrough;
	case VPU_FMT_420:
		d->pixel_format = PIXEL_FORMAT_YUV_SEMIPLANAR_420;
		break;
	case VPU_FMT_420_MB:
		d->pixel_format = PIXEL_FORMAT_YUV_420_BLOCK;
		break;
	case VPU_FMT_422_SLICE:
		d->compress = COMPRESS_MODE_SLICE;
		fallthrough;
	default:
		d->pixel_format = PIXEL_FORMAT_YUV_SEMIPLANAR_422;
	}
}

static void show_chns(struct seq_file *m)
{
	struct vpu_grp *g;
	char s[16];
	u32 i, c;

	seq_puts(m, "\n----------------------VPSS CHN OUTPUT RESOLUTION-----------------------\n");
	seq_printf(m, "%8s%8s%8s%8s%8s%8s%8s%8s%8s%6s%6s%6s%6s%8s%8s%12s%10s%10s%10s\n",
		   "GrpID", "ChnID", "Enable", "ChnMode", "Width", "Height", "pixfmt",
		   "cmpMode", "cmpRate", "srcFR", "dstFR", "BgmEn", "CpyEn", "YMeanEn",
		   "dsMode", "FrameRate", "Get", "Put", "SubErr");
	for_each_grp(g, i)
		for (c = 0; c < VPU_CHNS; c++) {
			const struct vpu_chn *ch = &g->chn[c];
			struct vpu_chn_mode d = ch->mode;

			if (!ch->enabled)
				continue;
			if (d.mode == VPU_MODE_AUTO && ch->valid)
				auto_mode(ch, &d);
			seq_printf(m, "%8d%8d%8s%8s%8d%8d%8s%8s%8d%6d%6d%6s%6s%8s%8d%12s%10d%10d%10d\n",
				   i, c, "Y", d.mode == VPU_MODE_USER ? "user" : "auto",
				   d.w, d.h, format_name(d.pixel_format),
				   compress_name(d.compress), d.rate, d.src_rate, d.dst_rate,
				   c ? "" : yes(d.bgm), c ? "" : yes(d.cpy),
				   c ? "" : yes(d.mean), c ? 0 : d.mean_ratio,
				   fps(&ch->rate, s), ch->got, ch->put, ch->sub_err);
		}
	seq_puts(m, "\n");
}

static void show_status(struct seq_file *m)
{
	u64 now = SYS_GetTimeStamp();
	struct vpu_grp *g;
	char s[16];
	u32 i;

	seq_puts(m, "\n-------------------------VPSS GRP Status-----------------------------------\n");
	seq_printf(m, "%8s%10s%10s%10s%10s%10s%12s%10s%10s%12s%12s%14s%10s%10s%10s\n", "GrpID",
		   "FrameRate", "lostFrame", "needlost", "hldPre", "OneTask", "lldCost",
		   "lldAvg", "sendCost", "avgtime", "maxCost", "runtime(ms)", "frameNum",
		   "GetFrame", "RelFrame");
	for_each_grp(g, i) {
		const struct vpu_grp_stat *st = &g->st;

		seq_printf(m, "%8d%10s%10d%10d%10d%10d%12d%10d%10d%12d%12d%14d%10d%10d%10d\n", i,
			   fps(&g->rate, s), st->lost, st->not_needed, st->wait_us,
			   st->config_us, st->hw_us, st->hw_avg, st->send_us, st->all_avg,
			   st->all_max, (u32)div_u64(now - st->first, 1000), st->frames,
			   st->got, st->put);
	}
	seq_puts(m, "\n");
}

static void show_costs(struct seq_file *m)
{
	struct vpu_grp *g;
	u32 i;

	seq_puts(m, "\n----------------------VPSS LLD COST TIME Info-----------------------\n");
	seq_printf(m, "%8s%8s%10s%14s%14s%12s\n", "GrpID", "lldCost", "sendCost", "send-pre",
		   "kick-send", "PreCost");
	for_each_grp(g, i)
		seq_printf(m, "%8d%8d%10d%14d%14d%12d\n", i, g->st.hw_us, g->st.send_us,
			   g->st.wait_us, 0, g->st.config_us);
}

static void show_params(struct seq_file *m)
{
	struct vpu_mod_param p;

	vpu_mem_get_param(&p);
	seq_puts(m, "\n-------------------------VPSS Mod Param Info-----------------------------------\n");
	seq_printf(m, "%8s%8s%8s%8s%10s\n", "MaxW", "MaxH", "bgmNum", "cpyNum", "ymeanNum");
	seq_printf(m, "%8d%8d%8d%8d%10d\n", p.max_w, p.max_h, p.cnt[VPU_PIC_BGM],
		   p.cnt[VPU_PIC_CPY], p.cnt[VPU_PIC_MEAN]);
	seq_puts(m, "\n");
}

static void show_logo(struct seq_file *m, u32 grp, u32 chn, const struct vpu_logo *l)
{
	seq_printf(m, "%8d%8d%10d%10s%8d%8d%8d%8d%8d%10x%12d%14d%8x\n", grp, chn, l->idx,
		   logo_name(l->fmt), l->x, l->y, l->w, l->h, l->stride, l->phys, l->alpha,
		   l->alpha_en, l->stride * l->h);
}

static void show_all_logos(struct seq_file *m)
{
	struct vpu_grp *g;
	u32 i, c, l;

	seq_puts(m, "\n----------------------VPSS CHN GOSD INFORMATION-----------------------\n");
	seq_printf(m, "%8s%8s%10s%10s%8s%8s%8s%8s%8s%10s%12s%14s%8s\n", "GrpID", "ChnID",
		   "GosdIdx", "enpiexl", "Sx", "Sy", "Width", "Height", "Stride", "PhyAddr",
		   "FgAlpha", "bGlobalAlpha", "size");
	for_each_grp(g, i)
		for (c = 0; c < VPU_CHNS; c++)
			for (l = 0; l < VPU_RECTS; l++)
				if (g->chn[c].logo[l].en)
					show_logo(m, i, c, &g->chn[c].logo[l]);
	seq_puts(m, "\n");
}

static int show(struct seq_file *m, void *v)
{
	seq_printf(m, "\n[VPU Version]:[%s],[Tag/Commit]:[%s] [Build Time]:[%s, %s]\n",
		   "v0.7.1", "openfullhan", "-", "-");
	seq_puts(m, "\n");
	mutex_lock(&vpu_mutex);
	show_hw(m);
	show_grps(m);
	show_crops(m);
	show_chns(m);
	show_status(m);
	show_costs(m);
	show_params(m);
	seq_puts(m, "\n");
	if (show_logos)
		show_all_logos(m);
	mutex_unlock(&vpu_mutex);
	return 0;
}

static ssize_t write(struct file *file, const char __user *buf, size_t count, loff_t *ppos)
{
	char s[33], *name, *val;
	size_t n = min(count, sizeof(s) - 1);
	long v;

	if (!n || *ppos)
		return -EINVAL;
	if (copy_from_user(s, buf, n))
		return -EFAULT;
	s[n] = 0;
	s[strcspn(s, "\n")] = 0;
	val = s;
	name = strim(strsep(&val, "="));
	if (!val || kstrtol(strim(val), 10, &v))
		return -EINVAL;
	if (!strcmp(name, "gosd"))
		show_logos = v;
	else if (!strcmp(name, "stop_kick"))
		vpu_job_stop(v);
	*ppos += n;
	return n;
}

int vpu_debug_init(void)
{
	struct cmpi_proc_item *item = CMPI_CreateProc("vpu", show, NULL);

	if (!item)
		return -ENOMEM;
	item->write = write;
	return 0;
}

void vpu_debug_exit(void)
{
	CMPI_RemoveProc("vpu");
}
