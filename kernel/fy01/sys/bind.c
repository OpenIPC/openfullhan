// SPDX-License-Identifier: GPL-2.0
/* Which channel feeds which: senders, receivers and the data between them */
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/srcu.h>

#include "sys_priv.h"

struct sender {
	struct bind_sender_info info;
	struct mpp_bind_dest dest[];	/* by dev * max_chn + chn */
};

struct recv_chn {
	bool bound;
	struct mpp_chn src;
	u64 send_cnt;
};

struct receiver {
	struct bind_receiver_info info;
	struct recv_chn chn[];
};

static struct sender *senders[FY_ID_BUTT];
static struct receiver *receivers[FY_ID_BUTT];
/* The tables above and all they point to; modules send from softirqs too */
static DEFINE_SPINLOCK(bind_lock);
/* Changes of them, so that notify() sees them in order */
static DEFINE_MUTEX(bind_mutex);
/* Held over the modules' callbacks, so that unregistering waits for them */
DEFINE_STATIC_SRCU(bind_srcu);

static const char * const mod_names[] = {
	[0] = "cmpi", [1] = "vb", [2] = "sys", [3] = "rgn", [4] = "lcm",
	[5] = "vdec", [6] = "grp", [7] = "vpss", [8] = "venc", [9] = "vda",
	[10] = "h264e", [11] = "jpege", [12] = "mpeg4e", [13] = "h264d",
	[14] = "jpegd", [15] = "vo", [16] = "vi", [17] = "dsu", [19] = "rc",
	[20] = "aio", [21] = "ai", [22] = "ao", [23] = "aenc", [24] = "adec",
	[26] = "pciv", [27] = "pcivfmw", [28] = "isp", [29] = "ive",
	[31] = "dccm", [32] = "dccs", [33] = "proc", [34] = "logfy",
	[35] = "mstlogfy", [38] = "vcmp", [39] = "fb", [40] = "hdmi",
	[41] = "voie", [42] = "tde", [43] = "usr", [44] = "vedu",
	[45] = "vgs", [46] = "h265e", [47] = "fd", [60] = "bgm",
	[61] = "bgmx", [62] = "bgmsw",
};

const char *SYS_GetModName(u32 mod)
{
	if (mod >= ARRAY_SIZE(mod_names) || !mod_names[mod])
		return "";
	return mod_names[mod];
}
EXPORT_SYMBOL(SYS_GetModName);

static bool same_chn(const struct mpp_chn *a, const struct mpp_chn *b)
{
	return a->mod == b->mod && a->dev == b->dev && a->chn == b->chn;
}

/* These modules have one device, or one channel, whatever they say */
static void fix_src(struct mpp_chn *src)
{
	if (src->mod == FY_ID_VDEC || src->mod == FY_ID_VIU)
		src->dev = 0;
	if (src->mod == FY_ID_VOU)
		src->chn = 0;
}

/* Both with bind_lock held; NULL if there is no such channel */
static struct mpp_bind_dest *find_src(const struct mpp_chn *c)
{
	struct sender *s = c->mod < FY_ID_BUTT ? senders[c->mod] : NULL;

	if (!s || c->dev >= s->info.max_dev || c->chn >= s->info.max_chn)
		return NULL;
	return &s->dest[c->dev * s->info.max_chn + c->chn];
}

static struct recv_chn *find_dest(const struct mpp_chn *c)
{
	struct receiver *r = c->mod < FY_ID_BUTT ? receivers[c->mod] : NULL;

	if (!r || c->dev >= r->info.max_dev || c->chn >= r->info.max_chn)
		return NULL;
	return &r->chn[c->dev * r->info.max_chn + c->chn];
}

static int bad_chn(const char *what, const struct mpp_chn *c)
{
	sys_err("no such %s: module %u (%s), dev %u, chn %u\n", what, c->mod,
		SYS_GetModName(c->mod), c->dev, c->chn);
	return SYS_ERR(ILLEGAL_PARAM);
}

/* With bind_lock held */
static void dest_del(struct mpp_bind_dest *d, const struct mpp_chn *chn)
{
	u32 i;

	for (i = 0; i < d->cnt; i++) {
		if (same_chn(&d->chn[i], chn)) {
			d->cnt--;
			memmove(&d->chn[i], &d->chn[i + 1], (d->cnt - i) * sizeof(*chn));
			return;
		}
	}
}

int SYS_Bind(const struct mpp_chn *src, const struct mpp_chn *dest)
{
	u8 format[BIND_FORMAT_LEN] __aligned(8) = {};
	void (*get_format)(u32, u32, u32 *, void *) = NULL;
	int (*check_format)(u32, u32, u32, void *) = NULL;
	void (*notify)(u32, u32, struct mpp_bind_dest *) = NULL;
	struct mpp_bind_dest *d, now = {};
	struct recv_chn *r;
	struct mpp_chn old = {};
	int idx, ret = 0;
	u32 type = 0;

	if (!src || !dest)
		return SYS_ERR(NULL_PTR);

	if (mutex_lock_interruptible(&bind_mutex))
		return -EINTR;
	idx = srcu_read_lock(&bind_srcu);

	spin_lock_bh(&bind_lock);
	d = find_src(src);
	r = find_dest(dest);
	if (d && r) {
		if (r->bound) {
			old = r->src;
			ret = SYS_ERR(NOT_PERM);
		} else if (d->cnt >= BIND_MAX_DEST) {
			ret = SYS_ERR(NOT_PERM);
		}
		get_format = senders[src->mod]->info.get_format;
		notify = senders[src->mod]->info.notify;
		check_format = receivers[dest->mod]->info.check_format;
	}
	spin_unlock_bh(&bind_lock);

	if (!d || !r) {
		ret = d ? bad_chn("receiver", dest) : bad_chn("sender", src);
		goto out;
	}
	if (ret) {
		sys_err("cannot bind (%u,%u,%u) to (%u,%u,%u): bound to (%u,%u,%u), or 8 bound\n",
			src->mod, src->dev, src->chn, dest->mod, dest->dev,
			dest->chn, old.mod, old.dev, old.chn);
		goto out;
	}

	if (get_format && check_format) {
		get_format(src->dev, src->chn, &type, format);
		if (check_format(dest->dev, dest->chn, type, format)) {
			sys_err("(%u,%u,%u) cannot take the format of (%u,%u,%u)\n",
				dest->mod, dest->dev, dest->chn,
				src->mod, src->dev, src->chn);
			ret = SYS_ERR(NOT_PERM);
			goto out;
		}
	}

	/* bind_mutex kept both modules registered and the channels free */
	spin_lock_bh(&bind_lock);
	memmove(&d->chn[1], &d->chn[0], d->cnt * sizeof(d->chn[0]));
	d->chn[0] = *dest;
	d->cnt++;
	r->bound = true;
	r->src = *src;
	r->send_cnt = 0;
	now = *d;
	spin_unlock_bh(&bind_lock);

	if (notify)
		notify(src->dev, src->chn, &now);
	FY_LOG(FY_LOG_NOTICE, FY_ID_SYS, "bind (%u,%u,%u)->(%u,%u,%u)\n",
	       src->mod, src->dev, src->chn, dest->mod, dest->dev, dest->chn);
out:
	srcu_read_unlock(&bind_srcu, idx);
	mutex_unlock(&bind_mutex);
	return ret;
}
EXPORT_SYMBOL(SYS_Bind);

/* The receiver knows its sender, so src is only for the log */
int SYS_UnBind(const struct mpp_chn *src, const struct mpp_chn *dest)
{
	void (*notify)(u32, u32, struct mpp_bind_dest *) = NULL;
	struct mpp_bind_dest *d, now = {};
	struct mpp_chn from = {};
	struct recv_chn *r;
	int idx;

	if (!src || !dest)
		return SYS_ERR(NULL_PTR);

	if (mutex_lock_interruptible(&bind_mutex))
		return -EINTR;
	idx = srcu_read_lock(&bind_srcu);

	spin_lock_bh(&bind_lock);
	r = find_dest(dest);
	if (r && r->bound) {
		from = r->src;
		r->bound = false;
		d = find_src(&from);
		if (d) {
			dest_del(d, dest);
			now = *d;
			/* As Molchip's: no other sender hears of an unbind */
			if (from.mod == FY_ID_VPSS)
				notify = senders[from.mod]->info.notify;
		}
	}
	spin_unlock_bh(&bind_lock);

	if (notify)
		notify(from.dev, from.chn, &now);
	srcu_read_unlock(&bind_srcu, idx);
	mutex_unlock(&bind_mutex);

	if (!r)
		return bad_chn("receiver", dest);
	FY_LOG(FY_LOG_NOTICE, FY_ID_SYS, "unbind (%u,%u,%u)->(%u,%u,%u)\n",
	       src->mod, src->dev, src->chn, dest->mod, dest->dev, dest->chn);
	return 0;
}
EXPORT_SYMBOL(SYS_UnBind);

int SYS_GetBindbyDest(const struct mpp_chn *dest, struct mpp_chn *src)
{
	struct recv_chn *r;
	bool bound = false;

	if (!dest || !src)
		return SYS_ERR(NULL_PTR);

	spin_lock_bh(&bind_lock);
	r = find_dest(dest);
	if (r && r->bound) {
		*src = r->src;
		bound = true;
	}
	spin_unlock_bh(&bind_lock);

	if (!r)
		return bad_chn("receiver", dest);
	if (!bound) {
		sys_err("nothing is bound to (%u,%u,%u)\n", dest->mod, dest->dev, dest->chn);
		return SYS_ERR(ILLEGAL_PARAM);
	}
	return 0;
}
EXPORT_SYMBOL(SYS_GetBindbyDest);

int SYS_GetBindbySrc(struct mpp_chn *src, struct mpp_bind_dest *dest)
{
	struct mpp_bind_dest *d;

	if (!src || !dest)
		return SYS_ERR(NULL_PTR);
	fix_src(src);

	spin_lock_bh(&bind_lock);
	d = find_src(src);
	if (d) {
		/* Only what is valid: callers may have it on a small stack */
		dest->cnt = d->cnt;
		memcpy(dest->chn, d->chn, d->cnt * sizeof(d->chn[0]));
	}
	spin_unlock_bh(&bind_lock);

	if (!d) {
		bad_chn("sender", src);
		return SYS_ERR(NOT_PERM);
	}
	return 0;
}
EXPORT_SYMBOL(SYS_GetBindbySrc);

int SYS_BIND_SendData(u32 mod, u32 dev, u32 chn, u32 block, u32 type, void *data)
{
	struct mpp_chn src = { mod, dev, chn };
	struct mpp_bind_dest *d, dest = {};
	int idx, ret = 0;
	u32 i;

	if (!data)
		return SYS_ERR(NULL_PTR);
	if (WARN_ON_ONCE(mod >= FY_ID_BUTT || type > MPP_DATA_BUTT))
		return SYS_ERR(ILLEGAL_PARAM);
	fix_src(&src);

	idx = srcu_read_lock(&bind_srcu);
	spin_lock_bh(&bind_lock);
	d = find_src(&src);
	if (d)
		dest = *d;
	spin_unlock_bh(&bind_lock);

	if (!dest.cnt) {
		if (!d)
			bad_chn("sender", &src);
		ret = SYS_ERR(NOT_PERM);
		goto out;
	}

	for (i = 0; i < dest.cnt; i++) {
		int (*send)(u32, u32, u32, u32, void *) = NULL;
		struct mpp_chn *to = &dest.chn[i];
		struct recv_chn *r;

		spin_lock_bh(&bind_lock);
		r = find_dest(to);
		/* It may have been unbound since */
		if (r && r->bound && same_chn(&r->src, &src)) {
			r->send_cnt++;
			send = receivers[to->mod]->info.send;
		}
		spin_unlock_bh(&bind_lock);
		if (send)
			ret |= send(to->dev, to->chn, block, type, data);
	}
out:
	srcu_read_unlock(&bind_srcu, idx);
	return ret;
}
EXPORT_SYMBOL(SYS_BIND_SendData);

/* ---- registration ---- */

static int check_info(u32 mod, u32 max_dev, u32 max_chn)
{
	u32 cnt;

	if (mod >= FY_ID_BUTT)
		return SYS_ERR(ILLEGAL_PARAM);
	if (check_mul_overflow(max_dev, max_chn, &cnt) || !cnt || cnt > 65536) {
		sys_err("module %u has %u devices of %u channels\n", mod, max_dev, max_chn);
		return SYS_ERR(ILLEGAL_PARAM);
	}
	return 0;
}

int SYS_BIND_RegisterSender(const struct bind_sender_info *info)
{
	struct sender *s;
	int ret;

	if (!info)
		return SYS_ERR(NULL_PTR);
	ret = check_info(info->mod, info->max_dev, info->max_chn);
	if (ret)
		return ret;
	s = kvzalloc(struct_size(s, dest, info->max_dev * info->max_chn), GFP_KERNEL);
	if (!s)
		return SYS_ERR(NOMEM);
	s->info = *info;

	mutex_lock(&bind_mutex);
	spin_lock_bh(&bind_lock);
	if (senders[info->mod])
		ret = SYS_ERR(NOT_PERM);
	else
		senders[info->mod] = s;
	spin_unlock_bh(&bind_lock);
	mutex_unlock(&bind_mutex);

	if (ret) {
		sys_err("module %u is a sender already\n", info->mod);
		kvfree(s);
	}
	return ret;
}
EXPORT_SYMBOL(SYS_BIND_RegisterSender);

int SYS_BIND_RegisterReceiver(const struct bind_receiver_info *info)
{
	struct receiver *r;
	int ret;

	if (!info || !info->send)
		return SYS_ERR(NULL_PTR);
	ret = check_info(info->mod, info->max_dev, info->max_chn);
	if (ret)
		return ret;
	r = kvzalloc(struct_size(r, chn, info->max_dev * info->max_chn), GFP_KERNEL);
	if (!r)
		return SYS_ERR(NOMEM);
	r->info = *info;

	mutex_lock(&bind_mutex);
	spin_lock_bh(&bind_lock);
	if (receivers[info->mod])
		ret = SYS_ERR(NOT_PERM);
	else
		receivers[info->mod] = r;
	spin_unlock_bh(&bind_lock);
	mutex_unlock(&bind_mutex);

	if (ret) {
		sys_err("module %u is a receiver already\n", info->mod);
		kvfree(r);
	}
	return ret;
}
EXPORT_SYMBOL(SYS_BIND_RegisterReceiver);

int SYS_BIND_UnRegisterSender(u32 mod)
{
	struct sender *s;
	struct recv_chn *r;
	u32 i, j;

	if (mod >= FY_ID_BUTT)
		return SYS_ERR(ILLEGAL_PARAM);

	mutex_lock(&bind_mutex);
	spin_lock_bh(&bind_lock);
	s = senders[mod];
	if (s) {
		for (i = 0; i < s->info.max_dev * s->info.max_chn; i++) {
			for (j = 0; j < s->dest[i].cnt; j++) {
				r = find_dest(&s->dest[i].chn[j]);
				if (r)
					r->bound = false;
			}
		}
		senders[mod] = NULL;
	}
	spin_unlock_bh(&bind_lock);
	mutex_unlock(&bind_mutex);

	if (!s) {
		sys_err("module %u is not a sender\n", mod);
		return SYS_ERR(NOT_PERM);
	}
	synchronize_srcu(&bind_srcu);
	kvfree(s);
	return 0;
}
EXPORT_SYMBOL(SYS_BIND_UnRegisterSender);

int SYS_BIND_UnRegisterReceiver(u32 mod)
{
	struct mpp_bind_dest *d;
	struct mpp_chn chn;
	struct receiver *r;
	u32 i;

	if (mod >= FY_ID_BUTT)
		return SYS_ERR(ILLEGAL_PARAM);

	mutex_lock(&bind_mutex);
	spin_lock_bh(&bind_lock);
	r = receivers[mod];
	if (r) {
		for (i = 0; i < r->info.max_dev * r->info.max_chn; i++) {
			d = r->chn[i].bound ? find_src(&r->chn[i].src) : NULL;
			if (!d)
				continue;
			chn.mod = mod;
			chn.dev = i / r->info.max_chn;
			chn.chn = i % r->info.max_chn;
			dest_del(d, &chn);
		}
		receivers[mod] = NULL;
	}
	spin_unlock_bh(&bind_lock);
	mutex_unlock(&bind_mutex);

	if (!r) {
		sys_err("module %u is not a receiver\n", mod);
		return SYS_ERR(NOT_PERM);
	}
	/* Someone may be in its send() */
	synchronize_srcu(&bind_srcu);
	kvfree(r);
	return 0;
}
EXPORT_SYMBOL(SYS_BIND_UnRegisterReceiver);

void sys_bind_reset(void)
{
	u32 mod, i;

	mutex_lock(&bind_mutex);
	spin_lock_bh(&bind_lock);
	for (mod = 0; mod < FY_ID_BUTT; mod++) {
		struct sender *s = senders[mod];
		struct receiver *r = receivers[mod];

		for (i = 0; s && i < s->info.max_dev * s->info.max_chn; i++)
			s->dest[i].cnt = 0;
		for (i = 0; r && i < r->info.max_dev * r->info.max_chn; i++)
			r->chn[i].bound = false;
	}
	spin_unlock_bh(&bind_lock);
	mutex_unlock(&bind_mutex);
}

void sys_bind_free(void)
{
	u32 mod;

	for (mod = 0; mod < FY_ID_BUTT; mod++) {
		kvfree(senders[mod]);
		kvfree(receivers[mod]);
		senders[mod] = NULL;
		receivers[mod] = NULL;
	}
}

/* ---- /proc/umap/sys ---- */

/* Every source with where its data goes, and where it goes from there */
static void show_dest(struct seq_file *m, const struct mpp_chn *src,
		      const struct mpp_chn *to)
{
	struct mpp_bind_dest *d, next = {};
	struct recv_chn *r;
	u64 cnt = 0;
	u32 i;

	spin_lock_bh(&bind_lock);
	r = find_dest(to);
	if (r)
		cnt = r->send_cnt;
	d = find_src(to);
	if (d)
		next = *d;
	spin_unlock_bh(&bind_lock);
	if (!r)
		return;

	/* A row with nothing after it says so */
	if (!next.cnt)
		next.chn[0] = (struct mpp_chn){};
	i = 0;
	do {
		const struct mpp_chn *n = &next.chn[i];

		seq_printf(m, "%8s%8u%8u%8s%8u%8u%8s%8u%8u%8llu\n",
			   SYS_GetModName(src->mod), src->dev, src->chn,
			   SYS_GetModName(to->mod), to->dev, to->chn,
			   next.cnt ? SYS_GetModName(n->mod) : "null",
			   n->dev, n->chn, cnt);
	} while (++i < next.cnt);
}

void sys_bind_show(struct seq_file *m)
{
	struct mpp_bind_dest dest;
	struct mpp_chn src;
	u32 i, j, cnt;

	seq_puts(m, "\n-----BIND RELATION TABLE--------------------------------------------------------\n");
	seq_printf(m, "%8s%8s%8s%8s%8s%8s%8s%8s%8s%8s\n", "FirMod", "FirDev",
		   "FirChn", "SecMod", "SecDev", "SecChn", "TirMod", "TirDev",
		   "TirChn", "SendCnt");

	mutex_lock(&bind_mutex);
	/* bind_mutex keeps the senders; the lock is only for the counters */
	for (src.mod = 0; src.mod < FY_ID_BUTT; src.mod++) {
		struct sender *s = senders[src.mod];

		cnt = s ? s->info.max_dev * s->info.max_chn : 0;
		for (i = 0; i < cnt; i++) {
			src.dev = i / s->info.max_chn;
			src.chn = i % s->info.max_chn;
			dest = s->dest[i];
			for (j = 0; j < dest.cnt; j++)
				show_dest(m, &src, &dest.chn[j]);
		}
	}
	mutex_unlock(&bind_mutex);
}
