// SPDX-License-Identifier: GPL-2.0
/*
 * /proc/umap/vo: the state of everything, in Molchip's layout.
 *
 * Writing "voDev=N", with "voLayer=N", "voChn=N" or "voGfx=N" added, limits
 * the tables to that object, "voWbc=N" to the write-back; "voAll" ends that.
 * "voDev=N voErr=0" restarts a device that has stopped because of an error.
 */
#include <linux/kernel.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include "vou_mpp.h"

static struct vo_pick {
	int dev, layer, chn, gfx, wbc;	/* -1: all */
} pick = { -1, -1, -1, -1, -1 };

static const char *yes(bool b)
{
	return b ? "Y" : "N";
}

static const char *sync_name(const struct vo_dev *d, char *buf, size_t len)
{
	static const char * const name[] = {
		[0] = "PAL@25", [1] = "NTSC@30",
		[4] = "1920x1080@24", [5] = "1920x1080@25", [6] = "1920x1080@30",
		[7] = "1280x720@50", [8] = "1280x720@60",
		[9] = "1920x1080#50", [10] = "1920x1080#60", [12] = "1920x1080@60",
		[13] = "720x576@50", [14] = "720x480@60", [15] = "640x480@60",
		[16] = "800x480@60", [18] = "1024x768@60", [19] = "1024x600@60",
		[20] = "1280x1024@60", [21] = "1366x768@60", [22] = "1440x900@60",
		[23] = "1280x800@60", [26] = "1600x1200@60", [29] = "2560x1440@60",
		[32] = "3840x2160@30", [35] = "4096x2160@30", [36] = "800x1280@60",
		[38] = "480x854@60", [39] = "240x320@60",
	};
	u32 sync = d->attr.intf_sync;

	if (sync == VO_SYNC_USER) {
		snprintf(buf, len, "%ux%u@%u", d->out.width, d->out.height, d->fps);
		return buf;
	}
	return sync < ARRAY_SIZE(name) && name[sync] ? name[sync] : "";
}

static const char *format_name(u32 pixfmt)
{
	return pixfmt == VO_PIXFMT_YUV_420SP ? "420" :
	       pixfmt == VO_PIXFMT_YUV_422SP ? "422" : "";
}

static bool dev_picked(u32 dev)
{
	return pick.wbc < 0 && (pick.dev < 0 || pick.dev == dev);
}

static bool layer_picked(u32 l)
{
	return dev_picked(l == 1) && pick.gfx < 0 && (pick.layer < 0 || pick.layer == l) &&
	       READ_ONCE(vo_layers[l].enabled);
}

static bool chn_picked(u32 l, u32 c)
{
	return layer_picked(l) && (pick.chn < 0 || pick.chn == c) &&
	       READ_ONCE(vo_layers[l].chn[c].enabled);
}

static void head(struct seq_file *m, const char *title)
{
	seq_printf(m, "\n-----%s%.*s\n", title, (int)(74 - strlen(title)),
		   "--------------------------------------------------------------------------");
}

static void show_devs(struct seq_file *m)
{
	static const struct {
		u32 bit;
		const char *name;
	} intf[] = {
		{ VO_INTF_VGA, "VGA" }, { VO_INTF_HDMI, "HDMI" }, { VO_INTF_CVBS, "CVBS" },
	};
	char user[32];
	u32 i, k, n;

	head(m, "DEV CONFIG");
	seq_puts(m, " DevId   DevEn    Mux1    Mux2    Mux3     InfSync     BkClr  DevFrt\n");
	for (i = 0; i < VO_DEVS; i++) {
		const struct vo_dev *d = &vo_devs[i];

		if (!dev_picked(i) || !READ_ONCE(d->enabled))
			continue;
		seq_printf(m, "%6u%8s", i, "Y");
		for (k = n = 0; k < ARRAY_SIZE(intf); k++)
			if (d->attr.intf_type & intf[k].bit) {
				seq_printf(m, "%8s", intf[k].name);
				n++;
			}
		for (; n < 3; n++)
			seq_printf(m, "%8s", "");
		seq_printf(m, "%14s%8x%8u\n", sync_name(d, user, sizeof(user)),
			   d->attr.bg_color, d->out.frame_rate);
	}
}

static void show_layers(struct seq_file *m)
{
	u32 i;

	head(m, "VIDEO LAYER STATUS");
	seq_puts(m, " LayerId VideoEn ClustMode  PixFmt    ImgW    ImgH   DispW   DispH DispFrt DoubFrm Toleration Priority\n");
	for (i = 0; i < VO_LAYERS; i++) {
		const struct vo_layer *l = &vo_layers[i];
		const struct vo_layer_attr *a = &l->attr;

		if (layer_picked(i))
			seq_printf(m, "%8u%8s%10s%8s%8u%8u%8u%8u%8u%8s%11u%9d\n",
				   i, "Y", yes(a->cluster), format_name(a->pixfmt),
				   a->image.w, a->image.h, a->disp.w, a->disp.h, a->fps,
				   yes(a->double_frame), l->toleration, l->priority);
	}

	head(m, "VIDEO LAYER STATUS 2");
	seq_puts(m, " layerId DevId  SetBeg  SetEnd PartitionMode SupportCompress u32BufLenA u32BufLenB\n");
	for (i = 0; i < VO_LAYERS; i++) {
		const struct vo_layer *l = &vo_layers[i];

		if (layer_picked(i))
			seq_printf(m, "%8u%6u%8s%8s%14s%16s%11u%11u\n", i, i == 1,
				   yes(l->begun), "N", l->part ? "Mult" : "Single",
				   yes(l->compress), l->depth, vo_buf_len);
	}

	head(m, "VIDEO LAYER STATUS 3");
	seq_puts(m, " layerId DevId    bInit bStarted   u32FPS    u32ChnCnt     u32Count     u64TickL    u64CostE0    u64CostE1\n");
	for (i = 0; i < VO_LAYERS; i++) {
		const struct vo_layer *l = &vo_layers[i];

		if (layer_picked(i) && !l->part)
			seq_printf(m, "%8u%6u%9s%9s%9u%13u%13u%13lld%13lld%13lld\n",
				   i, i == 1, "Y", "N", l->drawn_last,
				   l->chn_cnt, l->drawn, l->draw_start, l->draw_us,
				   l->draw_us_max);
	}
}

#define FOR_PICKED_CHNS(l, c)				\
	for ((l) = 0; (l) < VO_LAYERS; (l)++)		\
		for ((c) = 0; (c) < VO_CHNS; (c)++)	\
			if (chn_picked(l, c))

static void show_chns(struct seq_file *m)
{
	const struct vo_chn *ch;
	const struct vo_queue *q;
	u32 l, c;

	head(m, "CHN BASE INFO ");
	seq_puts(m, " LayerId ChnId ChnEn  Prio DeFlk  ChnX  ChnY  ChnW  ChnH DispX DispY\n");
	FOR_PICKED_CHNS(l, c) {
		ch = &vo_layers[l].chn[c];
		seq_printf(m, "%8u%6u%6s%6u%6s%6d%6d%6u%6u%6d%6d\n", l, c, "Y", 0, "N",
			   ch->rect.x, ch->rect.y, ch->rect.w, ch->rect.h,
			   ch->pos.x, ch->pos.y);
	}

	head(m, "CHN CLIP INFO ");
	seq_puts(m, " LayerId ChnId ChnEn  ChnX  ChnY  ChnW  ChnH\n");
	FOR_PICKED_CHNS(l, c) {
		const struct vo_rect *r = &vo_layers[l].chn[c].canvas.clip;

		seq_printf(m, "%8u%6u%6s%6d%6d%6u%6u\n", l, c, "Y", r->x, r->y, r->w, r->h);
	}

	head(m, "CHN PLAY INFO 1");
	seq_puts(m, " LayerId ChnId Batch  Show Pause  Step ChnFrt DisFrt DrpFrt EmpFrt   ChnGap\n");
	FOR_PICKED_CHNS(l, c) {
		ch = &vo_layers[l].chn[c];
		q = &ch->q;
		seq_printf(m, "%8u%6u%6s%6s%6s%6s%7u%7u%7u%7u%9u\n", l, c, "N",
			   yes(ch->shown), yes(ch->paused), yes(ch->step), ch->fps,
			   q->last_disp, q->last_drop, q->last_empty,
			   ch->fps ? 1000000 / ch->fps : 0);
	}

	head(m, "CHN PLAY INFO 2");
	seq_puts(m, " LayerId ChnId            FirstPts             DispPts             NextPts             MakePts             RecvPts\n");
	FOR_PICKED_CHNS(l, c) {
		struct vo_queue *lq = &vo_layers[l].chn[c].q;
		const struct vo_node *next;
		u64 first, last, next_pts = 0, made, recv;

		spin_lock_bh(&lq->lock);
		first = lq->started ? lq->first_pts : 0;
		last = lq->last_pts;
		next = list_first_entry_or_null(&lq->list[VO_BUSY], struct vo_node, list);
		if (next)
			next_pts = next->f.pts;
		made = lq->made_pts;
		recv = lq->recv_pts;
		spin_unlock_bh(&lq->lock);
		seq_printf(m, "%8u%6u%20lld%20lld%20lld%20lld%20lld\n", l, c,
			   first, last, next_pts, made, recv);
	}

	head(m, "ByMutli CHN STATUS1");
	seq_puts(m, " LayerId ChnId   FrmRevCnt   FrmDisCnt   FrmDrpCnt   FrmJmpCnt   FrmMakCnt\n");
	FOR_PICKED_CHNS(l, c) {
		q = &vo_layers[l].chn[c].q;
		seq_printf(m, "%8u%6u%12u%12u%12u%12u%12u\n", l, c, q->recv, q->disp,
			   q->dropped, q->jumped, q->made);
	}

	head(m, "ByMutli CHN STATUS2");
	seq_puts(m, " LayerId ChnId   BufSndCnt   BufRlsCnt   NodeBusyN   NodeDispN   NodeFreeN\n");
	FOR_PICKED_CHNS(l, c) {
		u32 busy, used;

		q = &vo_layers[l].chn[c].q;
		busy = q->cnt[VO_BUSY] + q->cnt[VO_USER];
		used = busy + q->cnt[VO_SHOWN];
		seq_printf(m, "%8u%6u%12u%12u%12u%12u%12u\n", l, c, q->sent, q->released,
			   busy, q->cnt[VO_SHOWN], used < q->depth ? q->depth - used : 0);
	}
}

static void show_wbc(struct seq_file *m)
{
	const struct vo_wbc *w = &vo_wbc;

	head(m, "WBC INFO");
	seq_puts(m, " WbcId  WbcW  WbcH PixFmt  FrmRat RealRat SrcType  SrcId  Depth Request Receive  NotFin  SndCnt  RlsCnt\n");
	if (!READ_ONCE(w->enabled) || (pick.dev >= 0 && pick.wbc < 0) || pick.wbc > 0)
		return;
	seq_printf(m, "%6u%6u%6u%7s%8u%8u%8s%7u%7u%8u%8u%8u%8u%8u\n", 0,
		   w->attr.size.w, w->attr.size.h, format_name(w->attr.pixfmt),
		   w->attr.fps, w->q.last_disp,
		   w->src.type == 0 ? "Device" : w->src.type == 1 ? "Video" : "Graphic",
		   w->src.id, w->depth, w->request, w->receive,
		   w->request - w->receive, w->q.sent, w->receive);
}

static int vo_umap_show(struct seq_file *m, void *v)
{
	seq_puts(m, "\n[VOU] Version:[openfullhan]\n");
	show_devs(m);
	show_layers(m);
	show_chns(m);
	show_wbc(m);
	seq_puts(m, "\n\n");
	return 0;
}

/* The number after key: true if it is there, *bad if it is none */
static bool get_number(const char *s, const char *key, int *val, bool *bad)
{
	const char *p = strstr(s, key);
	u32 i;
	int n = 0;

	if (!p)
		return false;
	p += strlen(key);
	for (i = 0; i < 3 && p[i] >= '0' && p[i] <= '9'; i++)
		n = n * 10 + p[i] - '0';
	*bad |= !i;
	*val = n;
	return true;
}

static ssize_t vo_umap_write(struct file *file, const char __user *user, size_t len,
			     loff_t *ppos)
{
	struct vo_pick p = { -1, -1, -1, -1, -1 };
	bool bad = false;
	char buf[65];
	int err;

	if (!len || len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, user, len))
		return -EFAULT;
	buf[len] = 0;

	if (strstr(buf, "voAll"))
		goto done;
	if (get_number(buf, "voDev=", &p.dev, &bad)) {
		if (get_number(buf, "voLayer=", &p.layer, &bad))
			get_number(buf, "voChn=", &p.chn, &bad);
		else if (!get_number(buf, "voGfx=", &p.gfx, &bad) &&
			 get_number(buf, "voErr=", &err, &bad) && !bad) {
			if (p.dev >= VO_DEVS)
				return -EINVAL;
			vo_clear_error(p.dev);
			return len;
		}
	} else if (!get_number(buf, "voWbc=", &p.wbc, &bad)) {
		return len;
	}
	if (bad)
		return -EINVAL;
done:
	pick = p;
	return len;
}

int vo_umap_init(void)
{
	struct cmpi_proc_item *item = CMPI_CreateProc("vo", vo_umap_show, NULL);

	if (!item)
		return -ENOMEM;
	item->write = vo_umap_write;
	return 0;
}

void vo_umap_exit(void)
{
	CMPI_RemoveProc("vo");
}
