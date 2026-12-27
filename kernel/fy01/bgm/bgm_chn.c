// SPDX-License-Identifier: GPL-2.0
/*
 * The model's channels: their memory, which comes from user space, their
 * attributes and the pictures that wait.
 */
#include <linux/io.h>
#include <linux/slab.h>

#include "bgm.h"

DEFINE_MUTEX(bgm_mutex);
DEFINE_SPINLOCK(bgm_lock);
struct bgm_chn *bgm_chns[BGM_CHNS];

/* As the driver's GetStillFrmGopTh gives them before they are set */
static const struct bgm_table default_table = {
	.num = 4,
	.limit = { 8, 15, 25, 35 },
	.period = { 380, 330, 270, 220, 160 },
};

static u32 take(u32 *at, u32 size)
{
	u32 start = *at;

	*at += ALIGN(size, 128);
	return start;
}

/*
 * Whole bytes for 8 pixels in all planes: it is not known whether the hardware
 * fills up the lines of narrow pictures. w, h: at most BGM_MAX_MEM_DIM.
 */
void bgm_layout(struct bgm_layout *at, u32 w, u32 h)
{
	u32 n = ALIGN(w, 8) * h, i;

	at->size = 0;
	at->pixels = n;
	at->pkg = take(&at->size, BGM_PKG_WORDS * 4);
	at->bkg = take(&at->size, n);
	at->gauss = take(&at->size, 8 * n);
	at->fixed = take(&at->size, n);
	for (i = 0; i < BGM_SETS; i++) {
		struct bgm_set *s = &at->set[i];

		s->disturb = take(&at->size, n / 8);
		s->fg = take(&at->size, n / 4);
		s->diff = take(&at->size, n / 2);
		s->cnt0 = take(&at->size, n / 2);
		s->pos0 = take(&at->size, 2 * n);
		s->cnt1 = take(&at->size, n / 2 + 0x50);
		s->pos1 = take(&at->size, 2 * n);
	}
	for (i = 0; i < BGM_RESULTS; i++)
		at->map[i] = take(&at->size, w / 2 * (h / 2));
}

/* ---- pictures ---- */

/* Keep the picture's memory. May sleep. */
int bgm_pic_hold(struct bgm_pic *p)
{
	if (p->mmb)
		return 0;
	if (p->phys % 8)
		return ERR_PARAM;
	p->mmb = fyl_mmb_get_phys(p->phys, &p->room);
	if (!p->mmb)
		return ERR_PARAM;
	if (p->room >= p->w * p->h)
		return 0;
	fyl_mmb_put(p->mmb);
	p->mmb = NULL;
	return ERR_PARAM;
}

/* May sleep */
void bgm_pic_drop(struct bgm_pic *p)
{
	if (p->mmb)
		fyl_mmb_put(p->mmb);
	if (p->phys && p->pool != VB_INVALID)
		VB_UserSub(p->pool, p->phys, BGM_VB_USER);
	memset(p, 0, sizeof(*p));
}

static int queue_pic(struct bgm_chn *c, const struct bgm_pic *p)
{
	lockdep_assert_held(&bgm_lock);
	if (!c->ready)
		return ERR_NOT_READY;
	if (p->w != c->w || p->h != c->h)
		return ERR_PARAM;
	if (c->queued >= BGM_QUEUE) {
		c->lost++;
		return ERR_FULL;
	}
	if (p->pool != VB_INVALID && VB_UserAdd(p->pool, p->phys, BGM_VB_USER))
		return ERR_VB;
	c->queue[c->queued++] = *p;
	return 0;
}

/* From user space. The picture is the channel's if this returns 0. */
int bgm_chn_send(struct bgm_chn *c, struct bgm_pic *p)
{
	int ret;

	if (!p->phys)
		return ERR_NULL;
	ret = bgm_pic_hold(p);
	if (ret)
		return ret;
	spin_lock_bh(&bgm_lock);
	ret = c->dead ? ERR_UNEXIST : queue_pic(c, p);
	spin_unlock_bh(&bgm_lock);
	if (ret)
		fyl_mmb_put(p->mmb);
	else
		bgm_run_kick();
	return ret;
}

/*
 * From the scaler, perhaps not in a thread: the worker looks at the address.
 * That a picture is not taken is no error for the scaler.
 */
int bgm_picture(u32 dev, u32 chn, u32 block, u32 type, void *data)
{
	const struct video_frame_info *f = data;
	struct bgm_chn *c;
	struct bgm_pic p;
	int ret = ERR_UNEXIST;

	if (type != BGM_DATA_PICTURE)
		return ERR_SUPPORT;
	if (chn >= BGM_CHNS)
		return ERR_PARAM;
	p = (struct bgm_pic){
		.phys = f->phys[0], .pool = f->pool, .pts = f->pts,
		.w = f->width, .h = f->height,
	};
	if (!p.phys)
		return 0;
	spin_lock_bh(&bgm_lock);
	c = bgm_chns[chn];
	if (c)
		ret = queue_pic(c, &p);
	spin_unlock_bh(&bgm_lock);
	if (!ret)
		bgm_run_kick();
	return 0;
}

/* ---- channels ---- */

struct bgm_chn *bgm_chn_get(u32 id)
{
	struct bgm_chn *c;

	spin_lock_bh(&bgm_lock);
	c = bgm_chns[id];
	if (c)
		kref_get(&c->ref);
	spin_unlock_bh(&bgm_lock);
	return c;
}

static void chn_free(struct kref *ref)
{
	struct bgm_chn *c = container_of(ref, struct bgm_chn, ref);

	kvfree(c->maps);
	kfree(c);
}

void bgm_chn_put(struct bgm_chn *c)
{
	kref_put(&c->ref, chn_free);
}

int bgm_chn_create(u32 id, u32 w, u32 h, u32 phys, u32 user, u32 size, bool map)
{
	unsigned long room = 0;
	struct bgm_chn *c;
	u32 i, blocks;
	int ret;

	if (bgm_chns[id])
		return ERR_PERM;
	c = kzalloc_obj(*c);
	if (!c)
		return ERR_NOMEM;
	kref_init(&c->ref);
	init_waitqueue_head(&c->wait);
	c->id = id;
	c->max_w = w;
	c->max_h = h;
	c->phys = phys;
	c->user = user;
	c->want_map = map;
	c->table = default_table;
	bgm_layout(&c->at, w, h);

	ret = ERR_SMALL;
	if (size < c->at.size)
		goto put;
	/* The driver writes there, and has the hardware write there */
	ret = ERR_MAP;
	c->mmb = fyl_mmb_get_phys(phys, &room);
	if (!c->mmb)
		goto put;
	if (room < c->at.size)
		goto unref;
	c->mem = ioremap_wc(phys, c->at.size);
	if (!c->mem)
		goto unref;
	blocks = min_t(u32, w, BGM_MAX_W) / 2 * (min_t(u32, h, BGM_MAX_H) / 2);
	c->maps = kvzalloc(blocks * BGM_RESULTS, GFP_KERNEL);
	if (!c->maps) {
		ret = ERR_NOMEM;
		goto unmap;
	}
	for (i = 0; i < BGM_RESULTS; i++) {
		c->res[i].map = c->maps + i * blocks;
		memset_io(c->mem + c->at.map[i], 0, w / 2 * (h / 2));
	}

	spin_lock_bh(&bgm_lock);
	bgm_chns[id] = c;
	spin_unlock_bh(&bgm_lock);
	return 0;

unmap:
	iounmap(c->mem);
unref:
	fyl_mmb_put(c->mmb);
put:
	bgm_chn_put(c);
	return ret;
}

static void drop_queue(struct bgm_chn *c)
{
	u32 i;

	for (i = 0; i < c->queued; i++)
		bgm_pic_drop(&c->queue[i]);
	c->queued = 0;
}

void bgm_chn_destroy(u32 id)
{
	struct bgm_chn *c = bgm_chns[id];

	if (!c)
		return;
	spin_lock_bh(&bgm_lock);
	bgm_chns[id] = NULL;
	c->dead = true;		/* no new pictures, from nobody */
	bgm_ask_forget(c);
	spin_unlock_bh(&bgm_lock);

	bgm_run_hold(c);
	drop_queue(c);
	bgm_pic_drop(&c->prev);
	iounmap(c->mem);
	fyl_mmb_put(c->mmb);
	wake_up_all(&c->wait);
	bgm_ask_check();
	bgm_chn_put(c);
}

int bgm_chn_set_attr(struct bgm_chn *c, u32 w, u32 h, u32 interval)
{
	struct bgm_pic old[BGM_QUEUE];
	u32 i, n;

	if (!w || !h || w > min_t(u32, c->max_w, BGM_MAX_W) ||
	    h > min_t(u32, c->max_h, BGM_MAX_H))
		return ERR_PARAM;

	bgm_run_hold(c);
	spin_lock_bh(&bgm_lock);
	/* Pictures of another size will not be taken */
	n = w != c->w || h != c->h ? c->queued : 0;
	memcpy(old, c->queue, n * sizeof(old[0]));
	c->queued -= n;
	c->w = w;
	c->h = h;
	c->interval = interval;
	c->nres = 0;
	c->fresh = true;
	c->ready = true;
	spin_unlock_bh(&bgm_lock);
	for (i = 0; i < n; i++)
		bgm_pic_drop(&old[i]);
	bgm_run_release(c);
	return 0;
}
