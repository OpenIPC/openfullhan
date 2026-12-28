// SPDX-License-Identifier: GPL-2.0
/*
 * Picture buffers: from the video buffer pools to the LLD, back from it with
 * a picture, and then to the bound channels and to user space.
 */
#include <linux/math64.h>
#include <linux/sched/signal.h>

#include "viu_mpp.h"

#define FIELD_INTERLACED	3
#define FIELD_FRAME		4

/* ---- the user's queue ---- */

void viu_queue_init(struct viu_queue *q)
{
	spin_lock_init(&q->lock);
	init_waitqueue_head(&q->wait);
}

static struct video_frame_info *queue_pop(struct viu_queue *q)
{
	struct video_frame_info *f;

	lockdep_assert_held(&q->lock);
	if (!q->cnt)
		return NULL;
	f = &q->frame[q->head];
	q->head = (q->head + 1) % VIU_MAX_DEPTH;
	q->cnt--;
	return f;
}

static void queue_shrink(struct viu_queue *q, u32 cnt)
{
	while (q->cnt > cnt) {
		struct video_frame_info *f = queue_pop(q);

		VB_UserSub(f->pool, f->phys[0], VIU_VB_UID);
	}
}

static void queue_push(struct viu_queue *q, const struct video_frame_info *f)
{
	bool added = false;

	spin_lock_bh(&q->lock);
	if (q->depth) {
		queue_shrink(q, q->depth - 1);
		if (!VB_UserAdd(f->pool, f->phys[0], VIU_VB_UID)) {
			q->frame[(q->head + q->cnt) % VIU_MAX_DEPTH] = *f;
			q->cnt++;
			added = true;
		}
	}
	spin_unlock_bh(&q->lock);
	if (added)
		wake_up_interruptible(&q->wait);
}

/* Drop the frames that nobody took */
void viu_queue_drain(struct viu_queue *q)
{
	spin_lock_bh(&q->lock);
	queue_shrink(q, 0);
	spin_unlock_bh(&q->lock);
}

int viu_set_depth(u32 chn, u32 depth)
{
	int opt, phys = viu_chn2phys(chn);

	if (phys < 0)
		return VIU_ERR(INVALID_CHNID);
	if (depth > VIU_MAX_DEPTH) {
		viu_log(ERR, "depth %u, not 0 to %u", depth, VIU_MAX_DEPTH);
		return VIU_ERR(INVALID_PARA);
	}
	for (opt = 0; opt < VIU_DEV_CNT; opt++) {
		struct viu_queue *q = &viu_chns[opt][phys].queue;

		spin_lock_bh(&q->lock);
		q->depth = depth;
		queue_shrink(q, depth);
		spin_unlock_bh(&q->lock);
	}
	return 0;
}

int viu_get_depth(u32 chn, u32 *depth)
{
	int phys = viu_chn2phys(chn);

	if (phys < 0)
		return VIU_ERR(INVALID_CHNID);
	*depth = READ_ONCE(viu_chns[VIU_LLD_OPT_MASTER][phys].queue.depth);
	return 0;
}

/* The buffer gets a user reference before it loses the queue's */
static bool queue_take(struct viu_queue *q, struct video_frame_info *out)
{
	struct video_frame_info *f;
	bool ok = false;

	spin_lock_bh(&q->lock);
	while (!ok && (f = queue_pop(q))) {
		ok = !VB_UserAdd(f->pool, f->phys[0], VB_UID_MPI);
		VB_UserSub(f->pool, f->phys[0], VIU_VB_UID);
		if (ok)
			*out = *f;
	}
	spin_unlock_bh(&q->lock);
	return ok;
}

int viu_get_frame(u32 chn, struct video_frame_info *f, s32 ms, bool master)
{
	int phys = viu_chn2phys(chn);
	struct viu_queue *q;
	bool ok;

	if (phys < 0)
		return VIU_ERR(INVALID_CHNID);
	q = &viu_chns[master ? VIU_LLD_OPT_MASTER : VIU_LLD_OPT_SLAVE][phys].queue;

	ok = queue_take(q, f);
	if (!ok && ms == -1)
		ok = !wait_event_interruptible(q->wait, queue_take(q, f));
	else if (!ok && ms > 0)
		ok = wait_event_interruptible_timeout(q->wait, queue_take(q, f),
						      msecs_to_jiffies(ms)) > 0;
	return ok ? 0 : VIU_ERR(BUF_EMPTY);
}

int viu_release_frame(u32 chn, const struct video_frame_info *f)
{
	int ret;

	if (viu_chn2phys(chn) < 0)
		return VIU_ERR(INVALID_CHNID);
	if (VB_IsBlkValid(f->pool, f->phys[0]) != 1) {
		viu_log(ERR, "channel %u: 0x%08x in pool %u is no buffer",
			chn, f->phys[0], f->pool);
		return VIU_ERR(INVALID_PARA);
	}
	ret = VB_UserSub(f->pool, f->phys[0], VB_UID_MPI);
	if (ret)
		viu_log(ERR, "channel %u: the user does not have 0x%08x", chn, f->phys[0]);
	return ret;
}

/* ---- buffers for the LLD ---- */

static u32 get_blk(struct viu_chn *c, u32 size)
{
	u32 blk = VB_INVALID;
	int i;

	if (vi_vb_source == 2) {
		for (i = 0; i < ARRAY_SIZE(c->pool) && blk == VB_INVALID; i++)
			if (c->pool[i] != VB_INVALID)
				blk = VB_GetBlkBySizeAndPoolId(c->pool[i], size, VIU_VB_UID);
		return blk;
	}
	if (c->cvbs)
		blk = VB_GetBlkBySizeAndPoolId(c->cvbs->pool, size, VIU_VB_UID);
	return blk != VB_INVALID ? blk : VB_GetBlkBySize(size, VIU_VB_UID, NULL);
}

static void put_slot(struct viu_chn *c, struct viu_slot *s)
{
	if (VB_UserSub(s->pool, s->phys, VIU_VB_UID))
		viu_log(ERR, "[%u:%c] cannot release 0x%08x", c->phys, viu_chn_char(c), s->phys);
	s->phys = 0;
	s->held = 0;
}

/* A slot is empty again when the LLD has no part of it and no field waits */
static void try_put_slot(struct viu_chn *c, int i)
{
	struct viu_slot *s = &c->slot[i];

	if (s->phys && !s->held && c->top != i)
		put_slot(c, s);
}

/* Only when the LLD has none of them: the channel is off */
void viu_empty_slots(struct viu_chn *c)
{
	int i;

	lockdep_assert_held(&c->lock);
	c->top = -1;
	for (i = 0; i < VIU_SLOTS; i++)
		if (c->slot[i].phys)
			put_slot(c, &c->slot[i]);
}

/* Interlaced: the top field's lines, the bottom field's, then all the chroma */
static u32 part_offset(const struct viu_chn *c, u32 part)
{
	u32 w, h;

	viu_align_size(&c->attr, &w, &h);
	return part * w * h;
}

static void give_slot(struct viu_chn *c, int i)
{
	u32 part, parts = c->attr.progressive ? 1 : 2;
	struct viu_slot *s = &c->slot[i];
	viu_lld_buf_info buf = {
		.opt = c->opt,
		.chn_id = c->phys,
		.buf_idx = i,
		.buf = {
			.viu_id = c->opt,
			.chn_id = c->phys,
			.fmt = c->attr.pixel_format == PIXEL_FORMAT_YUV_SEMIPLANAR_420 ?
				T_VIU_OUT_YUV420 : T_VIU_OUT_YUV422,
			.width = c->attr.dst_w,
			.height = c->attr.dst_h,
			.phyAddr[1] = s->phys + part_offset(c, parts),
			.vbpoolid = s->pool,
		},
	};

	for (part = 0; part < parts; part++) {
		buf.buf.phyAddr[0] = s->phys + part_offset(c, part);
		if (viu_cmd(VIU_CMD_ENQUEUE_BUF, &buf)) {
			viu_log(ERR, "[%u:%c] the driver does not take buffer %d",
				c->phys, viu_chn_char(c), i);
			break;
		}
		s->held |= BIT(part);
	}
	try_put_slot(c, i);
}

/* Fill empty slots, up to vb_cnt of them in use; or one only */
void viu_fill_slots(struct viu_chn *c, bool all)
{
	u32 i, w, h, blk, used = 0;

	lockdep_assert_held(&c->lock);
	for (i = 0; i < VIU_SLOTS; i++)
		used += !!c->slot[i].phys;
	viu_align_size(&c->attr, &w, &h);

	for (i = 0; i < VIU_SLOTS && used < c->vb_cnt; i++) {
		if (c->slot[i].phys)
			continue;
		blk = get_blk(c, viu_vb_size(&c->attr, w, h));
		if (blk == VB_INVALID) {
			c->stats.vb_fail++;
			viu_log(WARN, "[%u:%c] no video buffer of %u bytes", c->phys,
				viu_chn_char(c), viu_vb_size(&c->attr, w, h));
			continue;
		}
		c->slot[i].phys = VB_Handle2Phys(blk);
		c->slot[i].pool = VB_Handle2PoolId(blk);
		give_slot(c, i);
		used++;
		if (!all)
			break;
	}
}

/* ---- pictures from the LLD ---- */

void viu_reset_stats(struct viu_chn *c)
{
	c->stats = (struct viu_stats){ .last_id = -1 };
}

u32 viu_stats_ms(const struct viu_stats *s)
{
	return s->last > s->first ? div_u64(s->last - s->first, 1000) : 0;
}

/* The LLD gave a part back. Returns its slot, or -1 if it is none of ours. */
static int take_back(struct viu_chn *c, const viu_lld_buf_info *buf)
{
	int i = buf->buf_idx;
	u32 part;

	for (part = 0; i < VIU_SLOTS && part < 2; part++) {
		if (!(c->slot[i].held & BIT(part)) ||
		    c->slot[i].phys + part_offset(c, part) != buf->buf.phyAddr[0])
			continue;
		c->slot[i].held &= ~BIT(part);
		return i;
	}
	viu_log(ERR, "[%u:%c] the driver does not have buffer %d at 0x%08x",
		c->phys, viu_chn_char(c), i, buf->buf.phyAddr[0]);
	return -1;
}

static void describe(const struct viu_chn *c, const viu_lld_buf_info *buf,
		     struct video_frame_info *f)
{
	const struct viu_chn_attr *a = &c->attr;
	u32 w, h;

	viu_align_size(a, &w, &h);
	/* Lines are not shorter in memory than the hardware makes them */
	*f = (struct video_frame_info){
		.width = a->dst_w,
		.height = a->progressive ? h : h * 2,
		.field = a->progressive ? FIELD_FRAME : FIELD_INTERLACED,
		.pixel_format = a->pixel_format,
		.video_format = buf->frame_type,
		.stride = { max(a->dst_w, viu_out_width(a)), w, w },
		.offset_bottom = a->h,
		.offset_right = a->w,
		.pts = SYS_GetSyncTimeStamp(),
		.time_ref = buf->buf.frmae_id,
		.pool = c->slot[buf->buf_idx].pool,
	};
	if (a->progressive) {
		f->compress_mode = viu_ec_mode();
		if (f->compress_mode)
			f->stride[0] = w;
		f->phys[0] = buf->buf.phyAddr[0];
		f->phys[1] = buf->buf.phyAddr[1];
		return;
	}
	/* Mirrored lines end at the stride */
	if (a->mirror) {
		f->stride[0] = w;
		f->offset_left = w - a->dst_w;
	}
	f->phys[0] = c->top_y;
	f->phys[1] = buf->buf.phyAddr[0];
	f->phys[2] = buf->buf.phyAddr[1];
}

/* The channel's number in the MPP, or -1 if none is bound to the input */
static int mpp_chn(const struct viu_chn *c)
{
	int chn = viu_phys2chn(c->phys);

	return chn >= 0 && c->opt == VIU_LLD_OPT_SLAVE ? chn + VIU_SLAVE_CHN : chn;
}

static void send(struct viu_chn *c, struct video_frame_info *f)
{
	int chn = mpp_chn(c);

	if (chn >= 0 && SYS_BIND_SendData(FY_ID_VIU, chn / VIU_MAX_WAY, chn, 0, 0, f))
		c->stats.send_fail++;
}

static void send_picture(struct viu_chn *c, const viu_lld_buf_info *buf)
{
	struct video_frame_info f;
	u64 start;

	if (c->userpic || mpp_chn(c) < 0)
		return;
	start = SYS_GetTimeStamp();
	describe(c, buf, &f);
	send(c, &f);
	c->stats.send_time = SYS_GetTimeStamp() - start;
	queue_push(&c->queue, &f);
}

static void send_userpic(struct viu_chn *c)
{
	struct video_frame_info f;

	if (viu_userpic_get(c->attr.dst_w, c->attr.dst_h, &f))
		return;
	f.time_ref = c->stats.int_cnt;
	f.pts = SYS_GetSyncTimeStamp();
	send(c, &f);
	VB_UserSub(f.pool, f.phys[0], VIU_VB_UID);
}

static void got_picture(struct viu_chn *c, const viu_lld_buf_info *buf)
{
	int old, i = take_back(c, buf);
	bool done = true;
	u64 start;

	c->stats.send_time = 0;
	if (i < 0)
		return;

	if (c->attr.progressive) {
		send_picture(c, buf);
	} else if (buf->frame_type == VIU_LLD_FIELD_TOP) {
		old = c->top;
		c->top = i;
		c->top_y = buf->buf.phyAddr[0];
		done = false;
		if (old >= 0) {
			viu_log(WARN, "[%u:%c] a bottom field is missing",
				c->phys, viu_chn_char(c));
			try_put_slot(c, old);
		}
	} else if (c->top == i) {
		send_picture(c, buf);
		c->top = -1;
	} else {
		viu_log(WARN, "[%u:%c] a bottom field without its top field",
			c->phys, viu_chn_char(c));
	}
	try_put_slot(c, i);

	if (done) {
		start = SYS_GetTimeStamp();
		viu_fill_slots(c, false);
		c->stats.vb_time = SYS_GetTimeStamp() - start;
	}
}

/* Off, or the LLD empties its queue: the buffer comes back without a picture */
static void got_nothing(struct viu_chn *c, const viu_lld_buf_info *buf)
{
	int i = take_back(c, buf);

	if (i < 0)
		return;
	if (c->top == i)
		c->top = -1;
	try_put_slot(c, i);
}

static void count_int(struct viu_chn *c, u64 now)
{
	struct viu_stats *s = &c->stats;

	if (!s->first) {
		s->first = now;
		s->second = now;
	} else {
		s->int_gap = now - s->last;
		s->max_int_gap = max(s->max_int_gap, s->int_gap);
		if (now - s->second > USEC_PER_SEC) {
			s->second = now;
			s->fps = s->cnt;
			s->cnt = 0;
		}
	}
	s->last = now;
	if (c->attr.dst_rate > 0 && (u64)s->int_gap * c->attr.dst_rate > 1200000)
		s->over_cnt++;
	s->int_cnt++;
}

/*
 * The LLD has a picture, had no buffer for one (buf is NULL), returns a buffer
 * or its timer ran out. This runs in its tasklets, and from viu_cmd() when a
 * channel stops.
 */
int viu_callback(viu_lld_buf_info *buf, viu_lld_cb_info info, void *priv)
{
	u32 opt = buf ? buf->opt : info.viu_id;
	u32 phys = buf ? buf->chn_id : info.chn_id;
	u64 now = SYS_GetTimeStamp();
	bool valid = buf && buf->buf_type == LLD_VALID_BUF;
	bool timer = buf && buf->buf_type == LLD_INVALID_TIMER_TRIGGER_BUF;
	struct viu_stats *s;
	struct viu_chn *c;

	if (opt >= VIU_DEV_CNT || phys >= VIU_MAX_CHN)
		return VIU_ERR(INVALID_CHNID);
	c = &viu_chns[opt][phys];
	s = &c->stats;

	spin_lock_bh(&c->lock);
	count_int(c, now);
	if (c->enabled && c->userpic)
		send_userpic(c);

	if (c->enabled && valid) {
		s->valid_int++;
		s->cnt++;
		if (s->last_id != -1 && buf->buf.frmae_id - s->last_id > 1)
			viu_log(WARN, "[%u:%c] frame %u after %d", phys, viu_chn_char(c),
				buf->buf.frmae_id, s->last_id);
		got_picture(c, buf);
		s->last_id = buf->buf.frmae_id;
	} else if (c->enabled && !buf) {
		if (c->userpic)
			s->valid_int++;
		else
			s->lost_int++;
		viu_fill_slots(c, true);
	} else if (buf && !timer) {
		got_nothing(c, buf);
	} else if (c->enabled && c->userpic) {
		s->valid_int++;
	}

	s->int_time = SYS_GetTimeStamp() - now;
	if (s->int_time > s->max_int_time) {
		s->max_int_time = s->int_time;
		s->send_time_at_max = s->send_time;
		s->vb_time_at_max = s->vb_time;
	}
	if (s->int_time > 100)
		s->long_cnt++;
	spin_unlock_bh(&c->lock);
	return 0;
}
