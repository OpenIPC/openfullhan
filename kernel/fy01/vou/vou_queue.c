// SPDX-License-Identifier: GPL-2.0
/*
 * The queues of pictures: a channel's, the canvases of a layer, a GUI layer's
 * and the write-back's.
 *
 * A picture on a queue holds one VO_VB_USER reference to its video buffer.
 * The low-level driver knows it by a number (uuid) made from the queue and the
 * place in it. The nodes stay until the module goes, so a late answer from the
 * hardware finds at worst a node that is no longer shown.
 */
#include <linux/jiffies.h>
#include <linux/math64.h>
#include <linux/slab.h>

#include "vou_mpp.h"

#define VO_QUEUES	(VO_LAYERS * (VO_CHNS + 1) + VO_GFXS + 1)
#define PTS_JUMP	600000	/* us; a larger step starts a new timeline */

static struct vo_queue *queues[VO_QUEUES];

void vo_queue_init(struct vo_queue *q, u32 id)
{
	u32 i;

	spin_lock_init(&q->lock);
	init_waitqueue_head(&q->wait);
	for (i = 0; i < VO_STATES; i++)
		INIT_LIST_HEAD(&q->list[i]);
	q->id = id;
	queues[id] = q;
}

void vo_queue_destroy(struct vo_queue *q)
{
	kvfree(q->nodes);
	q->nodes = NULL;
}

u32 vo_node_uuid(const struct vo_node *n)
{
	return n->q->id * VO_NODES + (n - n->q->nodes) + 1;
}

struct vo_node *vo_queue_by_uuid(u32 uuid)
{
	struct vo_queue *q;

	if (!uuid || uuid > VO_QUEUES * VO_NODES)
		return NULL;
	q = queues[(uuid - 1) / VO_NODES];
	return q && q->nodes ? &q->nodes[(uuid - 1) % VO_NODES] : NULL;
}

static void node_move(struct vo_node *n, enum vo_node_state to)
{
	struct vo_queue *q = n->q;

	q->cnt[n->state]--;
	n->state = to;
	q->cnt[to]++;
	list_move_tail(&n->list, &q->list[to]);
}

static struct vo_node *node_take(struct vo_queue *q, enum vo_node_state from)
{
	struct vo_node *n;

	n = list_first_entry_or_null(&q->list[from], struct vo_node, list);
	if (n)
		node_move(n, VO_TAKEN);
	return n;
}

/* The oldest node in that state, for the caller alone */
struct vo_node *vo_queue_take(struct vo_queue *q, enum vo_node_state from)
{
	struct vo_node *n;

	spin_lock_bh(&q->lock);
	n = node_take(q, from);
	spin_unlock_bh(&q->lock);
	return n;
}

void vo_queue_put(struct vo_node *n, enum vo_node_state to)
{
	struct vo_queue *q = n->q;

	spin_lock_bh(&q->lock);
	node_move(n, to);
	spin_unlock_bh(&q->lock);
	wake_up_all(&q->wait);
}

static int frame_get(const struct video_frame_info *f)
{
	/* A picture that is in no pool is its owner's to keep */
	if (f->pool == VB_INVALID)
		return 0;
	return VB_UserAdd(f->pool, f->phys[0], VO_VB_USER) ? VO_ERR(FRAME) : 0;
}

/* Of a taken node: let the picture go */
void vo_queue_free(struct vo_node *n)
{
	if (n->f.pool != VB_INVALID && n->f.phys[0])
		VB_UserSub(n->f.pool, n->f.phys[0], VO_VB_USER);
	vo_queue_put(n, VO_FREE);
}

void vo_queue_flush(struct vo_queue *q, enum vo_node_state from)
{
	struct vo_node *n;

	while ((n = vo_queue_take(q, from)))
		vo_queue_free(n);
}

void vo_queue_reset_pts(struct vo_queue *q)
{
	spin_lock_bh(&q->lock);
	q->started = false;
	q->interval = 0;
	q->last_pts = 0;
	q->made_pts = 0;
	spin_unlock_bh(&q->lock);
}

int vo_queue_open(struct vo_queue *q, u32 depth, u32 chn_fps)
{
	u32 i;

	if (!q->nodes) {
		struct vo_node *nodes = kvcalloc(VO_NODES, sizeof(*nodes), GFP_KERNEL);

		if (!nodes)
			return VO_ERR(NOMEM);
		for (i = 0; i < VO_NODES; i++) {
			nodes[i].q = q;
			list_add_tail(&nodes[i].list, &q->list[VO_FREE]);
		}
		q->cnt[VO_FREE] = VO_NODES;
		/* The nodes before the pointer, for vo_queue_by_uuid() */
		smp_store_release(&q->nodes, nodes);
	}

	vo_queue_reset_pts(q);
	spin_lock_bh(&q->lock);
	q->depth = depth;
	q->chn_fps = chn_fps;
	q->recv_pts = 0;
	q->drop_all = q->by_pts = false;
	q->recv = q->disp = q->dropped = q->jumped = q->made = 0;
	q->sent = q->released = 0;
	q->sec_disp = q->sec_drop = q->sec_empty = 0;
	q->last_disp = q->last_drop = q->last_empty = 0;
	q->sec_start = SYS_GetTimeStamp();
	q->open = true;
	spin_unlock_bh(&q->lock);
	return 0;
}

/* Everything goes but what the hardware still has */
void vo_queue_close(struct vo_queue *q)
{
	spin_lock_bh(&q->lock);
	q->open = false;
	spin_unlock_bh(&q->lock);
	wake_up_all(&q->wait);

	if (!q->nodes)
		return;
	vo_queue_flush(q, VO_USER);
	vo_queue_flush(q, VO_BUSY);
	vo_queue_flush(q, VO_DONE);
	vo_queue_flush(q, VO_HELD);
}

/* Wait until the hardware has given everything back; it needs two frames */
bool vo_queue_wait_off(struct vo_queue *q)
{
	return wait_event_timeout(q->wait, !READ_ONCE(q->cnt[VO_SHOWN]),
				  msecs_to_jiffies(500));
}

static void node_fill(struct vo_node *n, const struct video_frame_info *f)
{
	n->f = *f;
}

/*
 * A node with this picture, for the caller alone; NULL if there is no room.
 * Without take_ref the caller gives its own reference away.
 */
struct vo_node *vo_queue_new(struct vo_queue *q, const struct video_frame_info *f,
			     bool take_ref)
{
	struct vo_node *n = vo_queue_take(q, VO_FREE);

	if (!n)
		return NULL;
	node_fill(n, f);
	if (take_ref && frame_get(f)) {
		vo_queue_put(n, VO_FREE);
		return NULL;
	}
	return n;
}

/* Show the newest picture on the screen once more, unless another one waits */
void vo_queue_again(struct vo_queue *q)
{
	struct vo_node *n, *src;

	spin_lock_bh(&q->lock);
	if (q->open && q->cnt[VO_SHOWN] && !q->cnt[VO_USER]) {
		src = list_last_entry(&q->list[VO_SHOWN], struct vo_node, list);
		if (!frame_get(&src->f)) {
			n = node_take(q, VO_FREE);
			if (n) {
				node_fill(n, &src->f);
				node_move(n, VO_USER);
			} else if (src->f.pool != VB_INVALID) {
				VB_UserSub(src->f.pool, src->f.phys[0], VO_VB_USER);
			}
		}
	}
	spin_unlock_bh(&q->lock);
}

/* Move a node, but only from the state the caller expects */
bool vo_queue_move(struct vo_node *n, enum vo_node_state from, enum vo_node_state to)
{
	struct vo_queue *q = n->q;
	bool ours;

	spin_lock_bh(&q->lock);
	ours = n->state == from;
	if (ours)
		node_move(n, to);
	spin_unlock_bh(&q->lock);
	if (ours)
		wake_up_all(&q->wait);
	return ours;
}

/* The hardware has written a taken picture: keep the newest for applications */
void vo_queue_finish(struct vo_node *n)
{
	struct vo_queue *q = n->q;
	struct vo_node *old;

	spin_lock_bh(&q->lock);
	old = n;
	if (q->open) {
		old = node_take(q, VO_BUSY);
		node_move(n, VO_BUSY);
		q->disp++;
		q->sec_disp++;
	}
	spin_unlock_bh(&q->lock);
	wake_up_all(&q->wait);
	if (old)
		vo_queue_free(old);
}

/* Put a new picture on a list; the one dropped to make room goes to *old */
static s32 queue_add(struct vo_queue *q, const struct video_frame_info *f,
		     enum vo_node_state to, struct vo_node **old)
{
	struct vo_node *n;
	s32 ret;

	*old = NULL;
	if (!q->open)
		return VO_ERR(CHN_NOT_ENABLE);
	if (to == VO_USER && q->cnt[VO_USER] >= VO_USER_LIMIT)
		*old = node_take(q, VO_USER);
	n = node_take(q, VO_FREE);
	if (!n)
		return VO_ERR(NULL);
	ret = frame_get(f);
	if (ret) {
		node_move(n, VO_FREE);
		return ret;
	}
	node_fill(n, f);
	node_move(n, to);
	q->recv++;
	return 0;
}

static long ms_to_wait(s32 ms)
{
	return ms < 0 ? MAX_SCHEDULE_TIMEOUT : msecs_to_jiffies(ms);
}

/*
 * From an application: shown at the next frame, before any bound picture.
 * With ms, wait until it is on its way to the screen. Molchip's driver woke
 * the waiter only when an older picture came back, so that a channel's first
 * picture always ended in a timeout.
 */
s32 vo_queue_send(struct vo_queue *q, const struct video_frame_info *f, s32 ms)
{
	struct vo_node *old;
	long left;
	s32 ret;

	spin_lock_bh(&q->lock);
	ret = queue_add(q, f, VO_USER, &old);
	spin_unlock_bh(&q->lock);
	if (old)
		vo_queue_free(old);
	if (ret || !ms)
		return ret;

	left = wait_event_interruptible_timeout(q->wait,
			!READ_ONCE(q->cnt[VO_USER]) || !READ_ONCE(q->open),
			ms_to_wait(ms));
	if (left < 0)
		return -EINTR;
	if (!READ_ONCE(q->open))
		return VO_ERR(CHN_NOT_ENABLE);
	return left ? 0 : VO_ERR(TIMEOUT);
}

/* Under the lock: is there room for one more bound picture? */
static bool queue_room(struct vo_queue *q)
{
	return !q->cnt[VO_BUSY] ||
	       q->cnt[VO_BUSY] + q->cnt[VO_SHOWN] + q->cnt[VO_USER] < q->depth;
}

static bool queue_ready(struct vo_queue *q)
{
	bool ret;

	spin_lock_bh(&q->lock);
	ret = !q->open || queue_room(q);
	spin_unlock_bh(&q->lock);
	return ret;
}

/*
 * From a bound decoder. by_pts: show each picture at its time. block: wait
 * for room; else keep only the newest.
 */
s32 vo_queue_play(struct vo_queue *q, const struct video_frame_info *f,
		  bool by_pts, bool block)
{
	struct video_frame_info frame = *f;
	struct vo_node *old = NULL, *none;
	s32 ret;

	if (by_pts && frame.pts == U64_MAX)
		return 0;
	if (block && wait_event_interruptible(q->wait, queue_ready(q)))
		return VO_ERR(BUSY);

	spin_lock_bh(&q->lock);
	if (!q->open || !q->depth) {
		spin_unlock_bh(&q->lock);
		return 0;
	}
	q->by_pts = by_pts;
	q->drop_all = !block;
	if (by_pts && !frame.pts) {
		q->made_pts += 1000000 / (q->chn_fps ?: 30);
		q->made++;
		frame.pts = q->made_pts;
	}
	/* Several senders can have passed the wait at once */
	if (block ? q->cnt[VO_BUSY] >= VO_DEPTH_LIMIT : q->cnt[VO_BUSY]) {
		old = node_take(q, VO_BUSY);
		q->dropped++;
	}
	ret = queue_add(q, &frame, VO_BUSY, &none);
	if (!ret)
		q->recv_pts = frame.pts;
	spin_unlock_bh(&q->lock);
	if (old)
		vo_queue_free(old);
	return ret;
}

/* From a bound camera or scaler: the oldest goes when the queue is full */
s32 vo_queue_preview(struct vo_queue *q, const struct video_frame_info *f)
{
	struct vo_node *old = NULL, *none;
	s32 ret = 0;

	spin_lock_bh(&q->lock);
	if (q->open && q->depth) {
		q->by_pts = false;
		if (q->cnt[VO_BUSY] >= q->depth) {
			old = node_take(q, VO_BUSY);
			q->dropped++;
		}
		ret = queue_add(q, f, VO_BUSY, &none);
	}
	spin_unlock_bh(&q->lock);
	if (old)
		vo_queue_free(old);
	return ret;
}

enum pts_verdict { PTS_SHOW, PTS_DROP, PTS_KEEP };

static enum pts_verdict pts_rebase(struct vo_queue *q, u64 pts, u64 now)
{
	if (q->started)
		q->jumped++;
	q->started = true;
	q->first_pts = q->last_pts = pts;
	q->base_time = now;
	q->interval = 0;
	return PTS_SHOW;
}

/* Is it this picture's time? more: another one waits behind it */
static enum pts_verdict pts_check(struct vo_queue *q, u64 pts, u64 now, bool more)
{
	u32 chn_gap = q->chn_fps ? 1000000 / q->chn_fps : 33333;
	enum pts_verdict ret = PTS_SHOW;
	s64 half, due, elapsed;

	if (!q->started)
		return pts_rebase(q, pts, now);

	if (pts < q->last_pts) {
		if (q->last_pts - pts > PTS_JUMP)
			return pts_rebase(q, pts, now);
		return PTS_DROP;
	}

	/* Half a picture's time to either side counts as in time */
	half = q->interval ? div_s64(q->interval * 5, 8) : chn_gap / 2;
	due = pts - q->first_pts;
	elapsed = now - q->base_time;

	if (elapsed > due + half) {
		if (elapsed > due + PTS_JUMP)
			return pts_rebase(q, pts, now);
		if (more && q->interval && elapsed <= due + 100000)
			ret = PTS_DROP;
	} else if (elapsed < due - half) {
		if (pts - q->last_pts > PTS_JUMP)
			return pts_rebase(q, pts, now);
		if (!q->interval || pts - q->last_pts <= div_s64(q->interval * 8, 5))
			return PTS_KEEP;
	}
	q->interval = pts - q->last_pts;
	q->last_pts = pts;
	return ret;
}

/* The picture to show now, for the caller alone, or NULL */
struct vo_node *vo_queue_next(struct vo_queue *q)
{
	u64 now = SYS_GetTimeStamp();
	enum pts_verdict verdict;
	struct vo_node *n;

	spin_lock_bh(&q->lock);
	n = node_take(q, VO_USER);
	while (!n) {
		n = list_first_entry_or_null(&q->list[VO_BUSY], struct vo_node, list);
		if (!n)
			break;
		verdict = PTS_SHOW;
		if (q->by_pts)
			verdict = pts_check(q, n->f.pts, now, q->cnt[VO_BUSY] > 1);
		if (verdict == PTS_KEEP) {
			spin_unlock_bh(&q->lock);
			return NULL;
		}
		node_move(n, VO_TAKEN);
		if (verdict == PTS_SHOW)
			break;
		q->dropped++;
		q->sec_drop++;
		spin_unlock_bh(&q->lock);
		vo_queue_free(n);
		spin_lock_bh(&q->lock);
		n = NULL;
	}
	if (n) {
		q->disp++;
		q->sec_disp++;
	} else {
		q->sec_empty++;
	}
	spin_unlock_bh(&q->lock);
	return n;
}

/* Once per frame: close the counters of a full second */
void vo_queue_tick(struct vo_queue *q)
{
	u64 now = SYS_GetTimeStamp();

	spin_lock_bh(&q->lock);
	if (now - q->sec_start >= 1000000) {
		q->last_disp = q->sec_disp;
		q->last_drop = q->sec_drop;
		q->last_empty = q->sec_empty;
		q->sec_disp = q->sec_drop = q->sec_empty = 0;
		q->sec_start = now;
	}
	spin_unlock_bh(&q->lock);
}

/*
 * Lend a picture to an application: a second reference to the one on the
 * screen (from == VO_SHOWN), or the oldest of a list itself.
 */
s32 vo_queue_hold(struct vo_queue *q, enum vo_node_state from,
		  struct video_frame_info *f, u32 private, s32 ms)
{
	struct vo_node *n = NULL, *src;
	long left;

	if (!READ_ONCE(q->open))
		return VO_ERR(TIMEOUT);
	left = wait_event_interruptible_timeout(q->wait,
			READ_ONCE(q->cnt[from]) || !READ_ONCE(q->open),
			ms_to_wait(ms));
	if (left < 0)
		return -EINTR;

	spin_lock_bh(&q->lock);
	src = list_first_entry_or_null(&q->list[from], struct vo_node, list);
	if (src && q->open && q->cnt[VO_HELD] < VO_HELD_LIMIT) {
		if (from != VO_SHOWN) {
			n = src;
		} else if (!frame_get(&src->f)) {
			n = node_take(q, VO_FREE);
			if (n)
				node_fill(n, &src->f);
			else if (src->f.pool != VB_INVALID)
				VB_UserSub(src->f.pool, src->f.phys[0], VO_VB_USER);
		}
	}
	if (n) {
		n->f.private_data = private;
		*f = n->f;
		node_move(n, VO_HELD);
	}
	spin_unlock_bh(&q->lock);
	return n ? 0 : VO_ERR(TIMEOUT);
}

/*
 * Molchip's driver takes back the oldest picture lent, whichever the
 * application names. Look for the right one first.
 */
s32 vo_queue_unhold(struct vo_queue *q, const struct video_frame_info *f)
{
	struct vo_node *n, *found = NULL;

	spin_lock_bh(&q->lock);
	list_for_each_entry(n, &q->list[VO_HELD], list) {
		if (n->f.phys[0] == f->phys[0]) {
			found = n;
			break;
		}
	}
	if (found)
		node_move(found, VO_TAKEN);
	else
		found = node_take(q, VO_HELD);
	spin_unlock_bh(&q->lock);
	if (found)
		vo_queue_free(found);
	return 0;
}
