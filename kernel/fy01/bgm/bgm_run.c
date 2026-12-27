// SPDX-License-Identifier: GPL-2.0
/*
 * The worker: gives pictures to the hardware, one at a time and the channels
 * in turn, and judges the results.
 *
 * While it judges one picture, the hardware works on the next one if that is
 * of another channel. A channel's next picture has to wait, because the result
 * decides whether the background changes.
 */
#include <linux/io.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/mm.h>
#include <linux/slab.h>
#include <linux/workqueue.h>

#include "bgm.h"

/* More than this moves: no map, all is class 6 */
#define MAP_MAX_MOTION		70
/* Pixels, in percent, that make a scene change */
#define SCENE_CHANGE		60
/* What a higher level than at the last renewal adds to the period, in percent */
#define LEVEL_DELAY		8

/* A pixel of the hardware's gaussian: mean and variance */
#define GAUSS_MEAN(luma)	((u32)(luma) << 13)
#define GAUSS_VAR		0x32000

#define COPY_PIXELS		512

static struct workqueue_struct *bgm_wq;
static DECLARE_WAIT_QUEUE_HEAD(bgm_idle);
static u32 last_chn;

struct bgm_stat bgm_stat;

static struct {
	struct bgm_map_work map;
	u8 fg[ALIGN(BGM_MAX_W, 8) / 4 * BGM_MAX_H];
	u8 classes[BGM_MAX_W / 2 * (BGM_MAX_H / 2)];
	u8 luma[COPY_PIXELS];
	u32 gauss[COPY_PIXELS][2];
} *tmp;

struct job {
	struct bgm_chn *c;	/* NULL: none */
	struct bgm_pic pic;
	bool fresh;
};

/* ---- before the hardware ---- */

static bool pick(struct job *j, const struct bgm_chn *not)
{
	struct bgm_chn *c;
	u32 i, id;

	j->c = NULL;
	spin_lock_bh(&bgm_lock);
	for (i = 1; i <= BGM_CHNS; i++) {
		id = (last_chn + i) % BGM_CHNS;
		c = bgm_chns[id];
		if (!c || c == not || !c->running || c->hold || !c->queued)
			continue;
		j->c = c;
		j->pic = c->queue[0];
		c->queued--;
		memmove(&c->queue[0], &c->queue[1], c->queued * sizeof(c->queue[0]));
		j->fresh = c->fresh;
		c->fresh = false;
		c->busy = true;
		last_chn = id;
		break;
	}
	spin_unlock_bh(&bgm_lock);
	return j->c;
}

static void let_go(struct bgm_chn *c)
{
	spin_lock_bh(&bgm_lock);
	c->busy = false;
	/* Under the lock: then nobody frees the channel before this is over */
	wake_up_all(&bgm_idle);
	spin_unlock_bh(&bgm_lock);
}

/* The picture is not in memory that the driver may use, or cannot be mapped */
static void skip(struct job *j)
{
	bgm_pic_drop(&j->pic);
	spin_lock_bh(&bgm_lock);
	j->c->lost++;
	j->c->fresh |= j->fresh;
	spin_unlock_bh(&bgm_lock);
	let_go(j->c);
}

/* As many bytes as a plane has, if the picture's memory goes on */
static u32 pic_bytes(const struct bgm_chn *c, const struct bgm_pic *p)
{
	return min_t(unsigned long, ALIGN(c->w, 8) * c->h, p->room);
}

static int set_background(struct bgm_chn *c, const struct bgm_pic *p)
{
	u32 size = pic_bytes(c, p), at, n;
	void __iomem *src = ioremap_wc(p->phys, size);

	if (!src)
		return -ENOMEM;
	for (at = 0; at < size; at += n) {
		n = min_t(u32, size - at, COPY_PIXELS);
		memcpy_fromio(tmp->luma, src + at, n);
		memcpy_toio(c->mem + c->at.bkg + at, tmp->luma, n);
	}
	iounmap(src);
	return 0;
}

static int set_gauss(struct bgm_chn *c, const struct bgm_pic *p)
{
	u32 size = pic_bytes(c, p), at, n, i;
	void __iomem *src = ioremap_wc(p->phys, size);

	if (!src)
		return -ENOMEM;
	for (at = 0; at < size; at += n) {
		n = min_t(u32, size - at, COPY_PIXELS);
		memcpy_fromio(tmp->luma, src + at, n);
		for (i = 0; i < n; i++) {
			tmp->gauss[i][0] = GAUSS_MEAN(tmp->luma[i]);
			tmp->gauss[i][1] = GAUSS_VAR;
		}
		memcpy_toio(c->mem + c->at.gauss + at * 8, tmp->gauss, n * 8);
	}
	iounmap(src);
	return 0;
}

static int begin(struct bgm_chn *c, const struct bgm_pic *p)
{
	if (set_background(c, p) || set_gauss(c, p))
		return -ENOMEM;
	memset_io(c->mem + c->at.fixed, 0, ALIGN(c->w, 8) * c->h);
	bgm_pic_drop(&c->prev);
	c->from = -1;
	c->since = 0;
	c->since_gauss = 0;
	c->level = 0;
	return 0;
}

static bool start(struct job *j)
{
	struct bgm_chn *c = j->c;
	struct bgm_hw_job h;
	u32 pkg[BGM_PKG_WORDS], *a, i;

	if (bgm_pic_hold(&j->pic) || (j->fresh && begin(c, &j->pic))) {
		skip(j);
		return false;
	}
	c->set = (c->set + 1) % BGM_SETS;
	h = (struct bgm_hw_job){
		.w = c->w, .h = c->h,
		.cur = j->pic.phys,
		.prev = c->prev.phys ?: j->pic.phys,
		.bkg = c->phys + c->at.bkg,
		.gauss = c->phys + c->at.gauss,
		.fixed = c->phys + c->at.fixed,
		.out = c->at.set[c->set],
	};
	for (a = (u32 *)&h.out, i = 0; i < sizeof(h.out) / 4; i++)
		a[i] += c->phys;
	bgm_hw_package(pkg, &h);
	memcpy_toio(c->mem + c->at.pkg, pkg, sizeof(pkg));
	bgm_hw_start(c->phys + c->at.pkg);
	return true;
}

/* ---- and behind it ---- */

static u32 percent(u32 part, u32 all)
{
	return min(part * 100 / all, 100u);
}

/*
 * Is it time for a new background? In a restless scene it comes more often, but
 * it rather waits while more moves than at the last one.
 */
static bool renewal_due(struct bgm_chn *c, const struct bgm_table *t, u32 level)
{
	u64 wait;
	u32 i, from;

	if (c->from < 0)
		return c->since >= t->period[t->num];
	from = min_t(u32, c->from, t->num);
	wait = t->period[from];
	for (i = from; i < level && i + 1 < t->num; i++)
		wait += div_u64((u64)t->period[i] * LEVEL_DELAY, 100);
	return c->since >= wait;
}

static void make_map(struct bgm_chn *c, struct bgm_result *r, u32 motion)
{
	u32 pitch = DIV_ROUND_UP(c->w, 4), blocks = c->w / 2 * (c->h / 2);
	const struct bgm_result *before = &c->res[c->last];

	if (motion >= MAP_MAX_MOTION) {
		memset(tmp->classes, 6, blocks);
	} else {
		memcpy_fromio(tmp->fg, c->mem + c->at.set[c->set].fg, pitch * c->h);
		bgm_map_make(&tmp->map, tmp->fg, pitch, c->w, c->h,
			     c->nres && before->has_map ? before->map : NULL, tmp->classes);
	}
	r->has_map = true;
}

static void judge(struct job *j, const struct bgm_counts *n)
{
	struct bgm_chn *c = j->c;
	u32 pixels = c->w * c->h, blocks = pixels / 4, motion, next, cost;
	struct bgm_result r = { .counts = *n, .pts = j->pic.pts, .set = c->set };
	ktime_t t0 = ktime_get();
	struct bgm_table table;
	u8 *map;

	spin_lock_bh(&bgm_lock);
	table = c->table;
	spin_unlock_bh(&bgm_lock);

	motion = percent(max(n->fg, n->diff), pixels);
	c->level = 0;
	for (u32 i = 0; i < table.num; i++)
		c->level += motion >= table.limit[i];
	r.scene_change = n->diff * 100 > pixels * SCENE_CHANGE;

	if (c->want_map)
		make_map(c, &r, motion);

	c->since++;
	if (renewal_due(c, &table, c->level) && !set_background(c, &j->pic)) {
		c->from = c->level;
		c->since = 0;
		c->renewals++;
		r.renewed = true;
	}
	r.renewals = c->renewals;
	c->since_gauss++;
	if (c->interval && c->since_gauss >= c->interval && !set_gauss(c, &j->pic))
		c->since_gauss = 0;

	bgm_pic_drop(&c->prev);
	c->prev = j->pic;

	next = (c->last + 1) % BGM_RESULTS;
	if (r.has_map)
		memcpy_toio(c->mem + c->at.map[next], tmp->classes, blocks);
	cost = ktime_us_delta(ktime_get(), t0);
	c->cost_us = c->cost_us ? (c->cost_us * 7 + cost) / 8 : cost;
	bgm_stat.analysed++;

	spin_lock_bh(&bgm_lock);
	map = c->res[next].map;
	if (r.has_map)
		memcpy(map, tmp->classes, blocks);
	c->res[next] = r;
	c->res[next].map = map;
	c->last = next;
	c->nres = min(c->nres + 1, (u32)BGM_RESULTS);
	c->seq++;
	spin_unlock_bh(&bgm_lock);
}

/* The hardware did not finish: what it left is worth nothing */
static void give_up(struct job *j)
{
	struct bgm_chn *c = j->c;

	bgm_pic_drop(&j->pic);
	spin_lock_bh(&bgm_lock);
	c->no_answer++;
	c->nres = 0;
	c->fresh = true;
	spin_unlock_bh(&bgm_lock);
}

static void bgm_work_fn(struct work_struct *work)
{
	struct job done = {}, next = {};
	struct bgm_counts n = {};
	int ret = 0;

	bgm_stat.woken++;
	do {
		done = next;
		if (done.c)
			ret = bgm_hw_wait(&n);
		while (pick(&next, done.c) && !start(&next))
			;
		if (done.c) {
			if (ret)
				give_up(&done);
			else
				judge(&done, &n);
			wake_up_all(&done.c->wait);
			bgm_ask_check();
			let_go(done.c);
		}
		cond_resched();
	} while (next.c || done.c);
}
static DECLARE_WORK(bgm_work, bgm_work_fn);

void bgm_run_kick(void)
{
	queue_work(bgm_wq, &bgm_work);
}

void bgm_run_hold(struct bgm_chn *c)
{
	spin_lock_bh(&bgm_lock);
	c->hold = true;
	spin_unlock_bh(&bgm_lock);
	/* At most a picture of another channel, this one's, and the timeouts */
	wait_event(bgm_idle, !READ_ONCE(c->busy));
	/* let_go() has left the lock, too */
	spin_lock_bh(&bgm_lock);
	spin_unlock_bh(&bgm_lock);
}

void bgm_run_release(struct bgm_chn *c)
{
	spin_lock_bh(&bgm_lock);
	c->hold = false;
	spin_unlock_bh(&bgm_lock);
	bgm_run_kick();
}

int bgm_run_init(void)
{
	tmp = kvzalloc_obj(*tmp);
	if (!tmp)
		return -ENOMEM;
	bgm_wq = alloc_ordered_workqueue("bgm", WQ_HIGHPRI);
	if (!bgm_wq) {
		kvfree(tmp);
		return -ENOMEM;
	}
	return 0;
}

void bgm_run_exit(void)
{
	destroy_workqueue(bgm_wq);
	kvfree(tmp);
}
