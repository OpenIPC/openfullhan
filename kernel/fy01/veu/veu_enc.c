// SPDX-License-Identifier: GPL-2.0
/* The thread that codes the pictures of all channels, one at a time */
#include <linux/io.h>
#include <linux/kthread.h>
#include <linux/ktime.h>
#include <linux/sched.h>
#include <linux/string.h>

#include "veu.h"

static struct task_struct *task;
static DECLARE_WAIT_QUEUE_HEAD(work);

void veu_enc_wake(void)
{
	wake_up(&work);
}

void veu_pic_put(const struct veu_pic *pic)
{
	if (pic->pool != VB_INVALID)
		VB_UserSub(pic->pool, pic->luma, VB_UID_VENC);
}

static bool has_work(const struct veu_chn *c)
{
	return READ_ONCE(c->started) && READ_ONCE(c->pic_cnt);
}

/*
 * Channels with priority first, by number, then the one that has the most
 * pictures waiting. A look without locks: code_next() looks again.
 */
static struct veu_chn *next_chn(void)
{
	struct veu_chn *best = NULL;
	u32 i;

	for (i = 0; i < veu_max_chn; i++) {
		struct veu_chn *c = &veu_chns[i];

		if (!has_work(c))
			continue;
		if (READ_ONCE(c->priority))
			return c;
		if (!best || READ_ONCE(c->pic_cnt) > READ_ONCE(best->pic_cnt))
			best = c;
	}
	return best;
}

static bool take_pic(struct veu_chn *c, struct veu_pic *pic)
{
	bool ok;

	spin_lock_bh(&c->lock);
	ok = c->created && c->started && c->pic_cnt;
	if (ok) {
		*pic = c->buf->pics[c->pic_head];
		c->pic_head = (c->pic_head + 1) % VEU_PICS;
		c->pic_cnt--;
	}
	spin_unlock_bh(&c->lock);
	return ok;
}

/* The picture, or what became of it, is of no use */
static void lost(struct veu_chn *c, u32 *why)
{
	spin_lock_bh(&c->lock);
	c->count.lost++;
	if (why)
		(*why)++;
	spin_unlock_bh(&c->lock);
	vrc_lost(&c->rc);
}

/*
 * The parameter sets are for whole blocks and say what to cut off: the
 * attributes know that better, a picture may have been sent with its padding.
 */
static void visible_size(const struct veu_chn *c, struct veu_pic *pic)
{
	if (ALIGN(c->attr.w, 16) == ALIGN(pic->w, 16))
		pic->w = min(pic->w, c->attr.w);
	if (ALIGN(c->attr.h, 16) == ALIGN(pic->h, 16))
		pic->h = min(pic->h, c->attr.h);
}

/* Parameter sets and user data into c->buf->header; the length, in whole 16 bytes */
static int make_header(struct veu_chn *c, const struct veu_pic *pic, bool intra,
		       struct veu_frame *f)
{
	u8 *b = c->buf->header;
	u32 len = 0, sei, size = sizeof(c->buf->header);
	bool h265 = c->attr.codec == VEU_CODEC_H265;

	memset(b, 0, size);
	if (intra) {
		len = veu_put_headers(c, pic, b, size, f);
		if (!len)
			return -ENOSPC;
		len = ALIGN(len, 16);
	}

	spin_lock_bh(&c->lock);
	if (c->user_cnt) {
		sei = veu_put_sei(h265, c->buf->user_data[c->user_head].data,
				  c->buf->user_data[c->user_head].len, b + len, size - len);
		c->user_head = (c->user_head + 1) % VEU_USER_DATA;
		c->user_cnt--;
		if (sei) {
			f->pack[f->packs++] = (struct veu_pack) {
				.type = h265 ? 39 : 6, .off = len, .len = sei,
			};
			len = ALIGN(len + sei, 16);
		}
	}
	spin_unlock_bh(&c->lock);
	return len;
}

/* Room for the picture in the stream buffer, 0 if it has to be dropped */
static u32 find_room(struct veu_chn *c, enum vrc_type type, u32 *off)
{
	/* As much as Molchip's wants at least, and twice of what is likely */
	u32 least = c->cur_w * c->cur_h / 256 * (type == VRC_I ? 30 : 10) / 100;
	u32 good = c->last_len[type] ?: c->cur_w * c->cur_h / 8;
	u32 room = 0;

	least = ALIGN(least, 1024) + sizeof(c->buf->header);
	good = clamp(good * 2, least, max(c->strm.size / 2, least));
	spin_lock_bh(&c->lock);
	if (c->strm.cnt < c->max_frames - 1)
		room = veu_strm_room(&c->strm, least, good, off);
	spin_unlock_bh(&c->lock);
	return room & ~15u;
}

static bool too_large(const struct veu_chn *c, bool intra, u32 len)
{
	u32 limit = intra ? c->super.i_bits : c->super.p_bits;

	/* Priority 1 puts the rate before the size */
	return c->super.mode == 1 && c->super.priority == 2 && (u64)len * 8 > limit;
}

static void add_time(struct veu_times *t, u64 us)
{
	t->t[t->pos] = us;
	t->pos = (t->pos + 1) % ARRAY_SIZE(t->t);
	t->cnt = min(t->cnt + 1, (u32)ARRAY_SIZE(t->t));
}

static void count_size(struct veu_chn *c, u32 len)
{
	if (c->size_cnt == VEU_RATE_PICS)
		c->size_sum -= c->buf->sizes[c->size_pos];
	else
		c->size_cnt++;
	c->buf->sizes[c->size_pos] = len;
	c->size_sum += len;
	c->size_pos = (c->size_pos + 1) % VEU_RATE_PICS;
}

/* With the channel's mutex held */
static void code(struct veu_chn *c, struct veu_pic *pic)
{
	bool h265 = c->attr.codec == VEU_CODEC_H265, intra;
	enum vrc_type type;
	u32 w = ALIGN(pic->w, 16), h = ALIGN(pic->h, 16);
	u32 off = 0, room, qp, moving, still, slice, i, us;
	ktime_t t0 = ktime_get(), t1;
	struct veu_result res = {};
	struct veu_frame f = {};
	struct veu_order order;
	int header, ret;

	if (w > c->mem_w || h > c->mem_h) {
		veu_err("channel %u: a picture of %ux%u, at most %ux%u\n", c->id,
			pic->w, pic->h, c->mem_w, c->mem_h);
		lost(c, NULL);
		return;
	}
	if (vrc_drop(&c->rc)) {
		c->count.rate_drop++;
		return;
	}
	if (w != c->cur_w || h != c->cur_h) {
		c->cur_w = w;
		c->cur_h = h;
		c->ctu_key = 0;
		c->force_intra = true;
	}
	visible_size(c, pic);
	veu_smart_ask(c, pic->pts, &moving, &still);
	if (c->force_intra)
		type = VRC_I;
	else if (c->smart)
		type = veu_smart_type(c);
	else
		type = c->n >= c->rc.cfg.gop ? VRC_I : VRC_P;
	intra = type == VRC_I;

	room = find_room(c, type, &off);
	if (!room) {
		lost(c, &c->count.mem_full);
		return;
	}
	header = make_header(c, pic, intra, &f);
	if (header < 0 || header + 32 > room) {
		lost(c, &c->count.mem_full);
		return;
	}
	memcpy_toio(c->strm_mem->virt + c->strm.off + off, c->buf->header, header);

	qp = vrc_start(&c->rc, type, moving, still);
	veu_order(c, type, &order);
	if (veu_job(c, pic, &order, qp, off, header, room)) {
		veu_err("channel %u: the buffers are more than 512 MiB apart\n", c->id);
		lost(c, &c->count.addr_flow);
		c->force_intra = true;
		return;
	}

	t1 = ktime_get();
	ret = veu_hw_run(c->id, c->buf->job, h265, c->strm_mem, &c->strm, &res);
	us = ktime_us_delta(ktime_get(), t1);
	c->count.hw_us = us;
	c->count.hw_max = max(c->count.hw_max, us);
	if (ret) {
		c->force_intra = true;
		lost(c, &c->count.timeout);
		return;
	}
	/* What did not fit has no end */
	if (res.overflow || !res.units || res.units > (room - header) / 16 ||
	    res.padding >= 16) {
		c->last_len[type] = room;
		c->force_intra = true;
		lost(c, &c->count.size_flow);
		return;
	}
	if (res.doubt)
		veu_err("channel %u: the firmware doubts the stream: 0x%x\n", c->id, res.doubt);

	slice = res.units * 16 - res.padding;
	if (too_large(c, intra, header + slice)) {
		c->force_intra = true;
		lost(c, &c->count.size_flow);
		return;
	}

	f.pack[f.packs++] = (struct veu_pack) {
		.type = !intra ? 1 : h265 ? 19 : 5,
		.off = header, .len = slice, .zeros = h265 ? 10 : 11,
	};
	for (i = 0; i < f.packs; i++)
		f.pack[i].off += off;
	f.off = off;
	f.len = header + slice;
	f.intra = intra;
	f.ref_type = order.ref_type;
	f.qp = qp;
	f.pts = pic->pts;
	f.ctus = veu_ctu_cols(w) * DIV_ROUND_UP(h, 64);
	f.stats = res.stats;

	veu_order_done(c, &order);
	veu_smart_done(c, intra);
	vrc_done(&c->rc, type, qp, f.len);
	c->force_intra = false;
	c->last_len[type] = f.len;
	c->last_qp = qp;
	c->last_format = pic->format;
	c->count.coded++;
	add_time(&c->out, pic->pts);
	count_size(c, f.len);
	us = ktime_us_delta(ktime_get(), t0) - us;
	c->count.sw_us = us;
	c->count.sw_max = max(c->count.sw_max, us);

	/* First the frame, then those who wait for it */
	spin_lock_bh(&c->lock);
	veu_strm_add(&c->strm, &f);
	spin_unlock_bh(&c->lock);
	wake_up_all(&c->wait);
}

static void code_next(struct veu_chn *c)
{
	struct veu_pic pic;

	mutex_lock(&c->mutex);
	if (take_pic(c, &pic)) {
		code(c, &pic);
		veu_pic_put(&pic);
	}
	mutex_unlock(&c->mutex);
}

static int veu_thread(void *data)
{
	struct veu_chn *c;

	while (!kthread_should_stop()) {
		wait_event_interruptible(work, kthread_should_stop() || next_chn());
		c = next_chn();
		if (c)
			code_next(c);
	}
	return 0;
}

int veu_enc_start(void)
{
	task = kthread_run(veu_thread, NULL, "hhe_manage");
	if (IS_ERR(task))
		return PTR_ERR(task);
	/* Pictures come at a fixed rate and are gone when the queue is full */
	sched_set_fifo(task);
	return 0;
}

void veu_enc_stop(void)
{
	kthread_stop(task);
}
