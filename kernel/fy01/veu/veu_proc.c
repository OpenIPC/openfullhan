// SPDX-License-Identifier: GPL-2.0
/* /proc/driver/hhe, with the tables of Molchip's driver */
#include <linux/math64.h>
#include <linux/seq_file.h>

#include "veu.h"

#define LINE	"---------------------------------------------------------------------------\n"

static struct veu_chn *created_from(u32 *i)
{
	for (; *i < veu_max_chn; (*i)++)
		if (READ_ONCE(veu_chns[*i].created))
			return &veu_chns[*i];
	return NULL;
}

#define for_each_created(i, c)						\
	for ((i) = 0; ((c) = created_from(&(i))); (i)++)

static const char *rc_name(const struct veu_chn *c)
{
	static const char * const names[] = {
		[VRC_CBR] = "CBR", [VRC_VBR] = "VBR", [VRC_AVBR] = "AVBR", [VRC_FIXQP] = "FIXQP",
	};

	return names[c->rc.cfg.mode];
}

/* Hundredths of a picture a second */
static u32 rate_of(const struct veu_times *t)
{
	u32 n = t->cnt, last, first;
	u64 us;

	if (n < 2)
		return 0;
	last = (t->pos + ARRAY_SIZE(t->t) - 1) % ARRAY_SIZE(t->t);
	first = (t->pos + ARRAY_SIZE(t->t) - n) % ARRAY_SIZE(t->t);
	us = t->t[last] - t->t[first];
	if (t->t[last] <= t->t[first] || us >> 32)
		return 0;
	return div_u64((u64)(n - 1) * 100000000, us);
}

static u32 actual_rate(const struct veu_chn *c)
{
	const struct vrc_cfg *rc = &c->rc.cfg;

	if (!c->size_cnt)
		return 0;
	return div_u64(c->size_sum * 8 * min(rc->src_fps, rc->dst_fps), c->size_cnt);
}

static void show_rate(struct seq_file *m)
{
	struct veu_chn *c;
	u32 i;

	seq_puts(m, "\nRC status:\n");
	seq_printf(m, "%7s%10s%8s%5s%5s%5s%7s%7s%7s%7s%7s%9s%7s%7s%7s%8s%10s%10s\n", "Chn",
		   "RcMode", "RefMode", "SvcM", "SvcN", "Gop", "LastQp", "IQpMin", "IQpMax",
		   "PQpMin", "PQpMax", "BkgDelta", "BkgMax", "RefFps", "DstFps", "DropFrm",
		   "TargetBps", "ActualBps");
	seq_puts(m, LINE);
	for_each_created(i, c) {
		const struct vrc_cfg *rc = &c->rc.cfg;
		bool fix = rc->mode == VRC_FIXQP;

		seq_printf(m, "%7u%10s%8u%5u%5u%5u%7u%7u%7u%7u%7u%9u%7u%7u%7u%8u%10u%10u\n", i,
			   rc_name(c), c->ref.mode, c->ref.m, c->ref.n, rc->gop, c->last_qp,
			   fix ? rc->fix_i_qp : rc->i_qp_min, fix ? rc->fix_i_qp : rc->i_qp_max,
			   fix ? rc->fix_p_qp : rc->p_qp_min, fix ? rc->fix_p_qp : rc->p_qp_max,
			   0, 0, rc->src_fps, rc->dst_fps, c->count.rate_drop,
			   fix ? 0 : rc->rate * 8, actual_rate(c));
	}
}

static void show_other(struct seq_file *m)
{
	struct veu_chn *c;
	u32 i, j;

	seq_puts(m, "\nOther:\n");
	seq_printf(m, "%7s%8s%6s%6s%6s%7s%10s%9s%12s%24s\n\n", "Chn", "isSmart", "isTex", "isBgm",
		   "isRoi", "HwTime", "HwTimeMax", "SoftTime", "SoftTimeMax", "InputFormat");
	seq_puts(m, LINE);
	for_each_created(i, c) {
		bool roi = false;

		for (j = 0; j < VEU_ROIS; j++)
			roi |= c->roi[j].enable;
		seq_printf(m, "%7u%8u%6u%6u%6u%7u%10u%9u%12u%25s\n", i, c->smart, 0,
			   c->bg_data, roi,
			   c->count.hw_us, c->count.hw_max, c->count.sw_us, c->count.sw_max,
			   c->last_format == 1 ? "YUV_DATA_MODE_TILE192" :
			   c->last_format == 5 ? "YUV_DATA_MODE_TILE224" :
			   c->last_format == 9 ? "YUV_DATA_MODE_TILE256" : "YUV_DATA_MODE_BLK");
	}
}

static void show_control(struct seq_file *m)
{
	struct veu_chn *c;
	u32 i;

	seq_puts(m, "\nAdvance Rc Detail:\n");
	seq_printf(m, "%7s%7s%7s%10s%7s%11s%13s%11s%12s%10s\n", "Chn", "IProp", "PProp",
		   "FlucLevel", "InitQp", "MaxRatePer", "StillRatePer", "MaxStillQp",
		   "IFrmMaxBits", "IPDeltaQp");
	seq_puts(m, LINE);
	for_each_created(i, c) {
		const struct vrc_cfg *rc = &c->rc.cfg;

		if (rc->mode == VRC_FIXQP)
			continue;
		seq_printf(m, "%7u%7u%7u%10u%7u%11u%13u%11u%12u%10d\n", i, rc->i_prop, rc->p_prop,
			   rc->fluct, rc->init_qp, rc->max_rate,
			   rc->mode == VRC_AVBR ? rc->still_rate : 0,
			   rc->mode == VRC_AVBR ? rc->still_qp : 0,
			   rc->i_max_bytes * 8, rc->ip_delta);
	}
}

static void show_lost(struct seq_file *m)
{
	struct veu_chn *c;
	u32 i;

	seq_puts(m, "\nLost status:\n");
	seq_printf(m, "%7s%10s%10s%10s%10s%10s%10s%10s\n", "Chn", "Total", "MemFull", "SizeFlow",
		   "InfoNoRd", "AddrFlow", "YuvFull", "TimeOut");
	seq_puts(m, LINE);
	for_each_created(i, c)
		seq_printf(m, "%7u%10u%10u%10u%10u%10u%10u%10u\n", i, c->count.lost,
			   c->count.mem_full, c->count.size_flow, 0, c->count.addr_flow,
			   c->count.yuv_full, c->count.timeout);
}

static void show_detail(struct seq_file *m)
{
	struct veu_chn *c;
	u32 i;

	seq_puts(m, "\nDetail:\n");
	seq_printf(m, "%7s%6s%6s%6s%6s%6s%6s%7s%7s%11s%11s%11s%11s%11s%13s%13s%9s%11s%12s\n\n",
		   "Chn", "Stat", "Type", "CurW", "CurH", "MaxW", "MaxH", "SrcFps", "EncFps",
		   "VpuCnt", "EncCnt", "FrmCnt", "WaitCnt", "UnBgmCnt", "OcupyStrmBuf",
		   "TotalStrmBuf", "StrmThrd", "StrmMax", "StrmBase");
	seq_puts(m, LINE);
	for_each_created(i, c) {
		u32 in, out, used, frames, waiting, max_used, size, base;
		bool started;

		spin_lock_bh(&c->lock);
		if (!c->created) {
			spin_unlock_bh(&c->lock);
			continue;
		}
		started = c->started;
		in = rate_of(&c->in);
		used = veu_strm_used(&c->strm);
		frames = c->strm.cnt;
		waiting = c->pic_cnt;
		max_used = c->strm.max_used;
		size = c->strm.size;
		base = c->strm_mem->phys + c->strm.off;
		spin_unlock_bh(&c->lock);
		out = rate_of(&c->out);
		seq_printf(m, "%7u%6s%6s%6u%6u%6u%6u%4u.%02u%4u.%02u%11u%11u%11u%11u%11u%13u%13u%9u%11u   0x%08x\n",
			   i, started ? "OPEN" : "STOP",
			   c->attr.codec == VEU_CODEC_H264 ? "h264" : "h265",
			   c->attr.w, c->attr.h, c->attr.max_w, c->attr.max_h,
			   in / 100, in % 100, out / 100, out % 100, c->count.bound,
			   c->count.coded, frames, waiting, c->count.no_data, used, size, 30, max_used, base);
	}
}

/* Numbers that change while they are read may not fit together */
int veu_proc_show(struct seq_file *m, void *v)
{
	u32 chn, us;

	seq_puts(m, "------------------------------------------------------------\n");
	seq_puts(m, "            HHE STATUS\n");
	seq_puts(m, "------------------------------------------------------------\n");
	seq_puts(m, "DRIVER VERSION : openfullhan\n");
	if (veu_hw_busy(&chn, &us))
		seq_printf(m, "[HW: busy][Chan: %u][Time: %u]\n", chn, us);
	else
		seq_puts(m, "[HW: idle]\n");
	show_rate(m);
	show_other(m);
	show_control(m);
	show_lost(m);
	show_detail(m);
	return 0;
}
