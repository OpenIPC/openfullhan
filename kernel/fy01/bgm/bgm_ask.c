// SPDX-License-Identifier: GPL-2.0
/*
 * The encoder's questions. veu_bgm.h has the rules for both sides; here is how
 * this side keeps them.
 *
 * - Without patience, which is what the encoder wants, answer() has been called
 *   and is over when the question's SYS_BIND_SendData() returns, in the same
 *   thread. That call keeps both modules registered, and nothing is left behind.
 * - With patience p a question that finds no result of its time is copied, for
 *   p * 110 ms at most, and answered by a work item: with the result it waits
 *   for, with the nearest one when the time is over, with NULL when the channel
 *   stops or goes away. The module's exit runs that work item once more after
 *   the last channel, so nothing stays open.
 * - bgm_lock covers finding the result and copying the map. answer() is called
 *   behind it, so it may take locks and sleep.
 */
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/math64.h>
#include <linux/slab.h>
#include <linux/workqueue.h>

#include "bgm.h"

/* Open questions of a channel */
#define ASK_MAX			5
#define ASK_PATIENCE_MS		110
#define ASK_PATIENCE_MAX	100
/* This near the time stamp is the picture that was asked for */
#define ASK_NEAR_US		1000

struct ask {
	struct list_head list;
	struct veu_bgm_question q;
	struct bgm_chn *c;	/* NULL: gone */
	unsigned long until;
};

static LIST_HEAD(asks);		/* bgm_lock */

static u64 distance(u64 a, u64 b)
{
	return a > b ? a - b : b - a;
}

static const struct bgm_result *newest(const struct bgm_chn *c, u32 back)
{
	return &c->res[(c->last + BGM_RESULTS - back) % BGM_RESULTS];
}

/* The result nearest to this time, NULL if there is none */
static const struct bgm_result *find(const struct bgm_chn *c, u64 pts)
{
	const struct bgm_result *best = NULL, *r;
	u32 i;

	for (i = 0; i < c->nres; i++) {
		r = newest(c, i);
		if (!best || (pts && distance(r->pts, pts) < distance(best->pts, pts)))
			best = r;
	}
	return best;
}

static void copy_map(const struct bgm_chn *c, const struct bgm_result *r,
		    const struct veu_bgm_question *q)
{
	u32 blocks = c->w / 2 * (c->h / 2);

	if (!r->has_map || !q->map.virt || q->map.size < blocks ||
	    q->w != c->w * 8 || q->h != c->h * 8)
		return;
	memcpy_toio((void __iomem *)q->map.virt, r->map, blocks);
}

/* Is there something to say? With bgm_lock. */
static bool fill(struct veu_bgm_answer *a, const struct veu_bgm_question *q, const struct bgm_chn *c)
{
	const struct bgm_result *r = c ? find(c, q->pts) : NULL;
	const struct bgm_counts *n;

	lockdep_assert_held(&bgm_lock);
	if (!r)
		return false;
	n = &r->counts;
	copy_map(c, r, q);
	*a = (struct veu_bgm_answer){
		.map = q->map,
		.foreground = n->fg,
		.changed = n->diff,
		.more = { n->sum_prev, n->sum_bkg, n->blocks, n->bkg[0], n->dark[0],
			  n->bright[0], n->luma[0], n->luma_bkg[0] },
		.permille = div_u64((u64)n->fg * 1000, c->w * c->h),
		.scene_change = r->scene_change,
		.renewed = r->renewed,
		.renewals = r->renewals,
		.pts_asked = q->pts ?: r->pts,
		.pts = r->pts,
	};
	return true;
}

/* Need this question wait no longer? With bgm_lock. */
static bool ripe(const struct veu_bgm_question *q, const struct bgm_chn *c)
{
	const struct bgm_result *r = c ? find(c, q->pts) : NULL;

	return !r || !c->running || (q->pts && distance(r->pts, q->pts) <= ASK_NEAR_US);
}

static void ask_work_fn(struct work_struct *work);
static DECLARE_DELAYED_WORK(ask_work, ask_work_fn);

/* One question that can be answered now, or NULL and the time to the next */
static struct ask *take_ask(struct veu_bgm_answer *a, bool *known, unsigned long *next)
{
	struct ask *k;

	*next = MAX_JIFFY_OFFSET;
	list_for_each_entry(k, &asks, list) {
		struct bgm_chn *c = k->c;

		if (time_after_eq(jiffies, k->until) || ripe(&k->q, c)) {
			*known = fill(a, &k->q, c);
			list_del(&k->list);
			if (c)
				c->asks--;
			return k;
		}
		*next = min(*next, k->until - jiffies);
	}
	return NULL;
}

static void ask_work_fn(struct work_struct *work)
{
	struct veu_bgm_answer a;
	unsigned long next;
	struct ask *k;
	bool known;

	for (;;) {
		spin_lock_bh(&bgm_lock);
		k = take_ask(&a, &known, &next);
		if (!k && next != MAX_JIFFY_OFFSET)
			mod_delayed_work(system_highpri_wq, &ask_work, next);
		spin_unlock_bh(&bgm_lock);
		if (!k)
			return;
		k->q.answer(k->q.value, known ? &a : NULL);
		kfree(k);
	}
}

/* The channel stops or goes away. With bgm_lock; bgm_ask_check() then answers. */
void bgm_ask_forget(struct bgm_chn *c)
{
	struct ask *k;

	lockdep_assert_held(&bgm_lock);
	list_for_each_entry(k, &asks, list)
		if (k->c == c)
			k->c = NULL;
	c->asks = 0;
}

/* There is a result, or a channel less */
void bgm_ask_check(void)
{
	spin_lock_bh(&bgm_lock);
	if (!list_empty(&asks))
		mod_delayed_work(system_highpri_wq, &ask_work, 0);
	spin_unlock_bh(&bgm_lock);
}

int bgm_ask(u32 dev, u32 chn, u32 block, u32 type, void *data)
{
	const struct veu_bgm_question *q = data;
	struct veu_bgm_answer a;
	struct ask *k = NULL;
	struct bgm_chn *c;
	bool known;

	if (type != VEU_BGM_QUESTION)
		return ERR_SUPPORT;
	if (chn >= BGM_CHNS)
		return ERR_PARAM;
	if (!q->answer)
		return 0;
	if (q->patience) {
		k = kmalloc_obj(*k, GFP_ATOMIC);
		if (!k)
			return ERR_NOMEM;
		k->q = *q;
		k->until = jiffies + msecs_to_jiffies(min_t(u32, q->patience, ASK_PATIENCE_MAX) *
						      ASK_PATIENCE_MS);
	}

	spin_lock_bh(&bgm_lock);
	c = bgm_chns[chn];
	if (k && !ripe(q, c)) {
		if (c->asks >= ASK_MAX) {
			spin_unlock_bh(&bgm_lock);
			kfree(k);
			return ERR_SUPPORT;
		}
		c->asks++;
		k->c = c;
		list_add_tail(&k->list, &asks);
		mod_delayed_work(system_highpri_wq, &ask_work, 0);
		spin_unlock_bh(&bgm_lock);
		return 0;
	}
	known = fill(&a, q, c);
	spin_unlock_bh(&bgm_lock);
	kfree(k);
	q->answer(q->value, known ? &a : NULL);
	return 0;
}

/* No more questions come, and all channels are gone */
void bgm_ask_exit(void)
{
	bgm_ask_check();
	flush_delayed_work(&ask_work);
	cancel_delayed_work_sync(&ask_work);
}
