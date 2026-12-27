// SPDX-License-Identifier: GPL-2.0
/* /dev/bgm: the calls that libmpi's FY_MPI_BGM_* functions make */
#include <linux/fs.h>
#include <linux/ioctl.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include "bgm.h"

#define BGM_IOC(nr, words)	_IOWR('B', nr, u32[words])

/* All begin with the channel, which the driver fills in */
#define IOC_SET_CAP		BGM_IOC(0x00, 4)
#define IOC_GET_CAP		BGM_IOC(0x01, 4)
#define IOC_QUERY_MEM		BGM_IOC(0x02, 4)
#define IOC_CREATE		BGM_IOC(0x03, 6)
#define IOC_DESTROY		BGM_IOC(0x04, 1)
#define IOC_SET_ATTR		BGM_IOC(0x05, 5)
#define IOC_GET_ATTR		BGM_IOC(0x06, 5)
#define IOC_START		BGM_IOC(0x07, 1)
#define IOC_STOP		BGM_IOC(0x08, 1)
#define IOC_SEND_FRAME		BGM_IOC(0x09, 8)
#define IOC_GET_HW_RESULT	BGM_IOC(0x0a, 48)
#define IOC_GET_SW_RESULT	BGM_IOC(0x0b, 24)
#define IOC_SET_TABLE		BGM_IOC(0x0c, 13)
#define IOC_GET_TABLE		BGM_IOC(0x0d, 13)
#define IOC_RESTART		BGM_IOC(0x0e, 1)
/* These do not */
#define IOC_BIND		BGM_IOC(0xbe, 1)
#define IOC_MAP_MEM		BGM_IOC(0xca, 3)
#define IOC_MAP_CREATE		BGM_IOC(0xcb, 5)

/* The second block's limits and errors: Molchip's bgm.ko hands these two on to bgm_cv.ko */
#define MAP_MAX_W		480
#define MAP_MAX_H		270
#define MAP_ERR_SUPPORT		((int)0x803d8008)
#define MAP_ERR_SMALL		((int)0x803d800c)

/* What a channel can do, also while there is none. bgm_mutex. */
static struct {
	bool map;
	u32 files;
} slots[BGM_CHNS];

struct bgm_file {
	int chn;		/* -1: not bound */
};

/* ---- under bgm_mutex, a: the call's words ---- */

static int even_size(u32 *w, u32 *h)
{
	if (!*w || !*h || *w > BGM_MAX_MEM_DIM || *h > BGM_MAX_MEM_DIM)
		return ERR_PARAM;
	*w = ALIGN(*w, 2);
	*h = ALIGN(*h, 2);
	return 0;
}

/*
 * a[1]: several gaussians for each pixel, a[2]: a background from several
 * pictures. libmpi wants neither, and this driver cannot do them.
 */
static int set_cap(u32 id, u32 *a)
{
	if (bgm_chns[id])
		return ERR_PERM;
	if (a[1] || a[2] || a[3] > 1)
		return ERR_PARAM;
	slots[id].map = a[3];
	return 0;
}

static int get_cap(u32 id, u32 *a)
{
	a[1] = 0;
	a[2] = 0;
	a[3] = slots[id].map;
	return 0;
}

static int query_mem(u32 id, u32 *a)
{
	struct bgm_layout at;
	int ret = even_size(&a[1], &a[2]);

	if (ret)
		return ret;
	bgm_layout(&at, a[1], a[2]);
	a[3] = at.size;
	return 0;
}

static int create(u32 id, u32 *a)
{
	int ret;

	if (!a[3] || !a[4])
		return ERR_NULL;
	ret = even_size(&a[1], &a[2]);
	if (ret)
		return ret;
	if (a[3] % 128)
		return ERR_PARAM;
	return bgm_chn_create(id, a[1], a[2], a[3], a[4], a[5], slots[id].map);
}

static int destroy(u32 id, u32 *a)
{
	bgm_chn_destroy(id);
	return 0;
}

static int set_attr(u32 id, u32 *a)
{
	struct bgm_chn *c = bgm_chns[id];
	int ret;

	if (!c)
		return ERR_UNEXIST;
	ret = even_size(&a[1], &a[2]);
	return ret ?: bgm_chn_set_attr(c, a[1], a[2], a[4]);
}

static int need_attr(u32 id)
{
	struct bgm_chn *c = bgm_chns[id];

	if (!c)
		return ERR_UNEXIST;
	return c->ready ? 0 : ERR_NOT_READY;
}

static int get_attr(u32 id, u32 *a)
{
	struct bgm_chn *c = bgm_chns[id];
	int ret = need_attr(id);

	if (ret)
		return ret;
	a[1] = c->w;
	a[2] = c->h;
	a[3] = 0;	/* pictures for the first background */
	a[4] = c->interval;
	return 0;
}

static int run(u32 id, bool on)
{
	int ret = need_attr(id);

	if (ret)
		return ret;
	spin_lock_bh(&bgm_lock);
	bgm_chns[id]->running = on;
	if (!on)
		bgm_ask_forget(bgm_chns[id]);
	spin_unlock_bh(&bgm_lock);
	if (on)
		bgm_run_kick();
	else
		bgm_ask_check();
	return 0;
}

static int start(u32 id, u32 *a)
{
	return run(id, true);
}

static int stop(u32 id, u32 *a)
{
	return run(id, false);
}

static int set_table(u32 id, u32 *a)
{
	struct bgm_chn *c = bgm_chns[id];

	if (!c)
		return ERR_UNEXIST;
	if (!a[1] || a[1] > BGM_LEVELS)
		return ERR_PARAM;
	spin_lock_bh(&bgm_lock);
	memcpy(&c->table, &a[1], sizeof(c->table));
	spin_unlock_bh(&bgm_lock);
	return 0;
}

static int get_table(u32 id, u32 *a)
{
	struct bgm_chn *c = bgm_chns[id];

	if (!c)
		return ERR_UNEXIST;
	memcpy(&a[1], &c->table, sizeof(c->table));
	return 0;
}

/* The next picture becomes the background */
static int restart(u32 id, u32 *a)
{
	struct bgm_chn *c = bgm_chns[id];

	if (!c)
		return ERR_UNEXIST;
	spin_lock_bh(&bgm_lock);
	c->fresh = true;
	spin_unlock_bh(&bgm_lock);
	return 0;
}

static int map_mem(u32 id, u32 *a)
{
	if (a[0] > MAP_MAX_W || a[1] > MAP_MAX_H)
		return MAP_ERR_SUPPORT;
	/* This driver needs none. libmpi may not like to allocate nothing. */
	a[2] = PAGE_SIZE;
	return 0;
}

static int map_create(u32 id, u32 *a)
{
	if (a[0] > MAP_MAX_W || a[1] > MAP_MAX_H)
		return MAP_ERR_SUPPORT;
	return a[4] < PAGE_SIZE ? MAP_ERR_SMALL : 0;
}

/* ---- without bgm_mutex ---- */

static int send_frame(struct bgm_chn *c, u32 *a)
{
	struct bgm_pic p = {
		.w = a[1], .h = a[2], .phys = a[3], .pool = VB_INVALID,
		.pts = (u64)a[5] << 32 | a[4],
	};

	return bgm_chn_send(c, &p);
}

/* With a time: the next result, not one that is there */
static int wait_result(struct bgm_chn *c, u32 ms)
{
	u32 seq = READ_ONCE(c->seq);
	long left;

	if (!ms)
		return 0;
	left = wait_event_interruptible_timeout(c->wait, READ_ONCE(c->seq) != seq ||
						READ_ONCE(c->dead), msecs_to_jiffies(ms));
	if (left < 0)
		return -EINTR;
	return left ? 0 : ERR_TIMEOUT;
}

static struct bgm_buf buf(const struct bgm_chn *c, u32 at, u32 size)
{
	return (struct bgm_buf){ c->phys + at, c->user + at, size };
}

static int get_result(struct bgm_chn *c, u32 *a, bool sw)
{
	int ret = wait_result(c, a[1]);
	const struct bgm_result *r;

	if (ret)
		return ret;
	spin_lock_bh(&bgm_lock);
	r = &c->res[c->last];
	if (c->dead) {
		ret = ERR_UNEXIST;
	} else if (!c->nres) {
		ret = ERR_SUPPORT;
	} else if (sw) {
		struct bgm_sw_result *o = (void *)a;
		const struct bgm_counts *n = &r->counts;

		*o = (struct bgm_sw_result){
			.chn = a[0], .wait_ms = a[1], .w = c->w * 8, .h = c->h * 8,
			.map = buf(c, c->at.map[c->last], c->w / 2 * (c->h / 2)),
			.scene_change = r->scene_change,
			.renewed = r->renewed,
			.renewals = r->renewals,
			.fg = n->fg, .diff = n->diff,
			.stat = { n->sum_prev, n->sum_bkg, n->blocks, n->bkg[0],
				  n->dark[0], n->bright[0], n->luma[0], n->luma_bkg[0] },
			.pixels = c->w * c->h,
			.pts = r->pts,
		};
	} else {
		struct bgm_hw_result *o = (void *)a;
		const struct bgm_set *s = &c->at.set[r->set];
		u32 n = c->w * c->h;

		*o = (struct bgm_hw_result){
			.chn = a[0], .wait_ms = a[1], .w = c->w, .h = c->h,
			.disturb = buf(c, s->disturb, n / 8),
			.fg = buf(c, s->fg, n / 4),
			.cnt0 = buf(c, s->cnt0, n / 2),
			/* A copy of the counters is in front of them */
			.cnt1 = buf(c, s->cnt1 + 0x50, n / 2),
			.pos0 = buf(c, s->pos0, 2 * n),
			.pos1 = buf(c, s->pos1, 2 * n),
			.diff = buf(c, s->diff, n / 2),
			.counts = r->counts,
			.pts = r->pts,
		};
	}
	spin_unlock_bh(&bgm_lock);
	return ret;
}

static int get_hw_result(struct bgm_chn *c, u32 *a)
{
	return get_result(c, a, false);
}

static int get_sw_result(struct bgm_chn *c, u32 *a)
{
	return get_result(c, a, true);
}

/* ---- the device ---- */

static const struct bgm_call {
	u32 cmd;
	bool no_chn;		/* word 0 is not the channel */
	int (*locked)(u32 id, u32 *a);
	int (*free)(struct bgm_chn *c, u32 *a);
} calls[] = {
	{ .cmd = IOC_SET_CAP, .locked = set_cap },
	{ .cmd = IOC_GET_CAP, .locked = get_cap },
	{ .cmd = IOC_QUERY_MEM, .locked = query_mem },
	{ .cmd = IOC_CREATE, .locked = create },
	{ .cmd = IOC_DESTROY, .locked = destroy },
	{ .cmd = IOC_SET_ATTR, .locked = set_attr },
	{ .cmd = IOC_GET_ATTR, .locked = get_attr },
	{ .cmd = IOC_START, .locked = start },
	{ .cmd = IOC_STOP, .locked = stop },
	{ .cmd = IOC_SEND_FRAME, .free = send_frame },
	{ .cmd = IOC_GET_HW_RESULT, .free = get_hw_result },
	{ .cmd = IOC_GET_SW_RESULT, .free = get_sw_result },
	{ .cmd = IOC_SET_TABLE, .locked = set_table },
	{ .cmd = IOC_GET_TABLE, .locked = get_table },
	{ .cmd = IOC_RESTART, .locked = restart },
	{ .cmd = IOC_MAP_MEM, .no_chn = true, .locked = map_mem },
	{ .cmd = IOC_MAP_CREATE, .no_chn = true, .locked = map_create },
};

static int bind_file(struct bgm_file *f, u32 __user *arg)
{
	int ret = 0;
	u32 id;

	if (get_user(id, arg))
		return -EFAULT;
	mutex_lock(&bgm_mutex);
	if (f->chn >= 0) {
		ret = ERR_PERM;
	} else if (id >= BGM_CHNS) {
		ret = ERR_PARAM;
	} else {
		if (!slots[id].files++)
			slots[id].map = true;
		WRITE_ONCE(f->chn, id);
	}
	mutex_unlock(&bgm_mutex);
	return ret;
}

static long bgm_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	u32 __user *user = (u32 __user *)arg;
	const struct bgm_call *call = NULL;
	struct bgm_file *f = file->private_data;
	int id = READ_ONCE(f->chn), ret;
	struct bgm_chn *c;
	u32 a[48], i;

	if (cmd == IOC_BIND)
		return bind_file(f, user);
	if (id < 0)
		return ERR_PERM;
	for (i = 0; i < ARRAY_SIZE(calls) && !call; i++)
		if (calls[i].cmd == cmd)
			call = &calls[i];
	if (!call)
		return ERR_SUPPORT;
	if (!user && !call->no_chn)
		return ERR_NULL;
	/* Programs see the channel also when the call fails */
	if (!call->no_chn && put_user(id, user))
		return -EFAULT;
	memset(a, 0, sizeof(a));
	if (_IOC_SIZE(cmd) > sizeof(a) || copy_from_user(a, user, _IOC_SIZE(cmd)))
		return -EFAULT;
	if (!call->no_chn)
		a[0] = id;

	if (call->locked) {
		if (mutex_lock_interruptible(&bgm_mutex))
			return -EINTR;
		ret = call->locked(id, a);
		mutex_unlock(&bgm_mutex);
	} else {
		c = bgm_chn_get(id);
		if (!c)
			return ERR_UNEXIST;
		ret = call->free(c, a);
		bgm_chn_put(c);
	}
	if (!ret && copy_to_user(user, a, _IOC_SIZE(cmd)))
		return -EFAULT;
	return ret;
}

static int bgm_open(struct inode *inode, struct file *file)
{
	struct bgm_file *f = kzalloc_obj(*f);

	if (!f)
		return -ENOMEM;
	f->chn = -1;
	file->private_data = f;
	return 0;
}

/* The channel lives as long as one file is bound to it */
static int bgm_release(struct inode *inode, struct file *file)
{
	struct bgm_file *f = file->private_data;

	mutex_lock(&bgm_mutex);
	if (f->chn >= 0 && !--slots[f->chn].files)
		bgm_chn_destroy(f->chn);
	mutex_unlock(&bgm_mutex);
	kfree(f);
	return 0;
}

static const struct file_operations bgm_fops = {
	.owner = THIS_MODULE,
	.open = bgm_open,
	.release = bgm_release,
	.unlocked_ioctl = bgm_ioctl,
};

static struct miscdevice bgm_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "bgm",
	.fops = &bgm_fops,
};

static const struct bind_receiver_info pictures = {
	.mod = FY_ID_BGM, .max_dev = 1, .max_chn = BGM_CHNS, .send = bgm_picture,
};

static const struct bind_receiver_info questions = {
	.mod = FY_ID_BGMSW, .max_dev = 2, .max_chn = BGM_CHNS, .send = bgm_ask,
};

static int __init bgm_init(void)
{
	int ret = bgm_run_init();

	if (ret)
		return ret;
	ret = bgm_hw_init();
	if (ret)
		goto run;
	ret = -EBUSY;
	if (SYS_BIND_RegisterReceiver(&pictures))
		goto hw;
	if (SYS_BIND_RegisterReceiver(&questions))
		goto pics;
	ret = bgm_proc_init();
	if (ret)
		goto asks;
	ret = misc_register(&bgm_dev);
	if (!ret)
		return 0;

	bgm_proc_exit();
asks:
	SYS_BIND_UnRegisterReceiver(FY_ID_BGMSW);
pics:
	SYS_BIND_UnRegisterReceiver(FY_ID_BGM);
hw:
	bgm_hw_exit();
run:
	bgm_run_exit();
	return ret;
}

/* No file is open, so there are no channels */
static void __exit bgm_exit(void)
{
	misc_deregister(&bgm_dev);
	bgm_proc_exit();
	SYS_BIND_UnRegisterReceiver(FY_ID_BGMSW);
	SYS_BIND_UnRegisterReceiver(FY_ID_BGM);
	bgm_ask_exit();
	bgm_run_exit();
	bgm_hw_exit();
}
module_init(bgm_init);
module_exit(bgm_exit);

MODULE_DESCRIPTION("Molchip FY01 background model");
MODULE_LICENSE("GPL");
