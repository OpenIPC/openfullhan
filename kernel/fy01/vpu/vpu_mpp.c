// SPDX-License-Identifier: GPL-2.0
/*
 * The video post-processor of Molchip FY01 (MC6630, MC6830): /dev/vpu and the
 * module's place in the MPP. libmpi's FY_MPI_VPSS_* are these ioctls.
 */
#include <linux/fs.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include "vpu.h"

static uint osdmode;
module_param(osdmode, uint, 0444);
MODULE_PARM_DESC(osdmode, "1: more of the memory bandwidth for wide logos");

#define VPU_IO(nr)		_IO('P', nr)
#define VPU_IOW(nr, size)	_IOC(_IOC_WRITE, 'P', nr, size)
#define VPU_IOR(nr, size)	_IOC(_IOC_READ, 'P', nr, size)
#define VPU_IOWR(nr, size)	_IOC(_IOC_READ | _IOC_WRITE, 'P', nr, size)

#define IOC_BIND_FD		VPU_IOW(0xbe, 4)
#define IOC_CREATE_GRP		VPU_IOW(0x01, sizeof(struct vpu_grp_attr))
#define IOC_DESTROY_GRP		VPU_IO(0x02)
#define IOC_SET_GRP_ATTR	VPU_IOW(0x03, sizeof(struct vpu_grp_attr))
#define IOC_GET_GRP_ATTR	VPU_IOR(0x04, sizeof(struct vpu_grp_attr))
#define IOC_START_GRP		VPU_IO(0x05)
#define IOC_STOP_GRP		VPU_IO(0x06)
#define IOC_SET_CHN_ATTR	VPU_IOW(0x07, sizeof(struct vpu_crop))
#define IOC_GET_CHN_ATTR	VPU_IOR(0x08, sizeof(struct vpu_crop))
#define IOC_SET_CHN_MODE	VPU_IOW(0x09, sizeof(struct vpu_chn_mode))
#define IOC_GET_CHN_MODE	VPU_IOR(0x0a, sizeof(struct vpu_chn_mode))
#define IOC_ENABLE_CHN		VPU_IO(0x0b)
#define IOC_DISABLE_CHN		VPU_IO(0x0c)
#define IOC_SET_MASK		VPU_IOW(0x0d, sizeof(struct vpu_mask))
#define IOC_GET_MASK		VPU_IOR(0x0e, sizeof(struct vpu_mask))
#define IOC_GET_CPY		VPU_IOWR(0x14, sizeof(struct vpu_pic))
#define IOC_GET_BGM		VPU_IOWR(0x15, sizeof(struct vpu_pic))
#define IOC_GET_MEAN		VPU_IOWR(0x16, sizeof(struct vpu_pic))
#define IOC_SEND_FRAME		VPU_IOW(0x17, sizeof(struct vpu_frame_wait))
#define IOC_GET_FRAME		VPU_IOWR(0x18, sizeof(struct vpu_frame_wait))
#define IOC_RELEASE_FRAME	VPU_IOW(0x19, sizeof(struct video_frame_info))
#define IOC_SET_LOGO		VPU_IOW(0x1a, sizeof(struct vpu_logo))
#define IOC_GET_LOGO		VPU_IOWR(0x1b, sizeof(struct vpu_logo))
#define IOC_SET_DEPTH		VPU_IOW(0x21, 4)
#define IOC_GET_DEPTH		VPU_IOR(0x22, 4)
#define IOC_SET_GRP_RATE	VPU_IOW(0x23, sizeof(struct grp_rate))
#define IOC_GET_GRP_RATE	VPU_IOR(0x24, sizeof(struct grp_rate))
#define IOC_SET_NR		VPU_IOW(0x2d, 0x30)
#define IOC_GET_NR		VPU_IOR(0x2e, 0x30)
#define IOC_SET_APC		VPU_IOW(0x2f, 0x10)
#define IOC_GET_APC		VPU_IOR(0x30, 0x10)
#define IOC_SET_PURPLE		VPU_IOW(0x31, 0x4c)
#define IOC_GET_PURPLE		VPU_IOR(0x32, 0x4c)
#define IOC_SET_CHROMA		VPU_IOW(0x33, 4)
#define IOC_SET_LC		VPU_IOW(0x35, 0x60)
#define IOC_GET_LC		VPU_IOR(0x36, 0x60)
#define IOC_GET_HIST		VPU_IOWR(0x37, sizeof(struct vpu_hist))
#define IOC_SET_GAMMA		VPU_IOW(0x38, 0x140)
#define IOC_SET_IE		VPU_IOW(0x3b, 0x14)
#define IOC_GET_IE		VPU_IOR(0x3c, 0x14)
#define IOC_GET_SPLIT		VPU_IOWR(0x3d, sizeof(struct split_info))
#define IOC_GET_PKG		VPU_IOWR(0x3e, sizeof(struct pkg_info))
#define IOC_SET_GLOBAL		VPU_IOW(0x3f, sizeof(struct vpu_global_cfg))
#define IOC_GET_GLOBAL		VPU_IOWR(0x40, sizeof(struct vpu_global_cfg))
#define IOC_NOTHING		VPU_IOW(0x41, 4)
#define IOC_ADV			VPU_IOWR(0xfe, sizeof(struct adv_arg))

struct grp_rate {
	s32 src, dst;
};

struct split_info {
	u32 grp, num;
};

struct pkg_info {
	u32 grp, idx;
	u32 phys, virt;
	u32 size;
};

struct adv_arg {
	u16 cmd;
	u16 pad;
	u32 ptr;
};

enum {
	ADV_SET_MOD_PARAM = 1, ADV_GET_MOD_PARAM, ADV_RELEASE_PIC, ADV_SET_LOGO_COLOR,
	ADV_GET_LOGO_COLOR, ADV_GET_GRP_FRAME, ADV_RELEASE_GRP_FRAME, ADV_SET_EFFECT,
	ADV_GET_EFFECT, ADV_GET_FILTER, ADV_SET_FILTER, ADV_SET_MODE_AI,
};

/* The room for any ioctl's argument */
union vpu_arg {
	u32 val;
	u32 vals[80];
	struct vpu_grp_attr grp_attr;
	struct vpu_crop crop;
	struct vpu_chn_mode mode;
	struct vpu_ai_mode ai;
	struct vpu_mask mask;
	struct vpu_logo logo;
	struct vpu_palette palette;
	struct vpu_filter filter;
	struct vpu_pic pic;
	struct vpu_frame_wait wait;
	struct video_frame_info frame;
	struct vpu_hist hist;
	struct vpu_global_cfg global;
	struct vpu_mod_param mod;
	struct grp_rate rate;
	struct split_info split;
	struct pkg_info pkg;
	struct adv_arg adv;
};

/* ---- the picture controls ---- */

static bool tune_enabled(const struct vpu_grp *g, enum vpu_tune t)
{
	switch (t) {
	case VPU_TUNE_NR:
		return g->nr_on;
	case VPU_TUNE_APC:
		return g->attr.apc;
	case VPU_TUNE_PURPLE:
		return g->attr.purple;
	case VPU_TUNE_LC:
		return g->attr.lc;
	default:
		return true;
	}
}

static int set_tune(struct vpu_grp *g, enum vpu_tune t, const u32 *val)
{
	bool on = tune_enabled(g, t);
	int ret;

	/* The vendor's order, so that the result is the same */
	if (!on && (t == VPU_TUNE_PURPLE || t == VPU_TUNE_LC))
		return ERR_PERM;
	ret = vpu_tune_check(t, val);
	if (ret || !on)
		return ret ?: ERR_PERM;
	vpu_tune_set(&g->regs, t, val);
	return 0;
}

/* Zeros and no error for what is off: the vendor's module gives any numbers */
static int get_tune(struct vpu_grp *g, enum vpu_tune t, u32 *val)
{
	if (tune_enabled(g, t))
		vpu_tune_get(&g->regs, t, val);
	return 0;
}

static int set_effect(struct vpu_grp *g, const u32 *val)
{
	u32 v[4], i;

	for (i = 0; i < ARRAY_SIZE(v); i++) {
		v[i] = val[i];
		if (v[i] > 255)
			return ERR_PARAM;
	}
	vpu_set_pic_effect(&g->regs, v);
	return 0;
}

/* Under vpu_mutex */
static int tune_ioctl(struct vpu_grp *g, unsigned int cmd, u32 *val)
{
	switch (cmd) {
	case IOC_SET_NR:
		return set_tune(g, VPU_TUNE_NR, val);
	case IOC_GET_NR:
		return get_tune(g, VPU_TUNE_NR, val);
	case IOC_SET_APC:
		return set_tune(g, VPU_TUNE_APC, val);
	case IOC_GET_APC:
		return get_tune(g, VPU_TUNE_APC, val);
	case IOC_SET_PURPLE:
		return set_tune(g, VPU_TUNE_PURPLE, val);
	case IOC_GET_PURPLE:
		return get_tune(g, VPU_TUNE_PURPLE, val);
	case IOC_SET_LC:
		return set_tune(g, VPU_TUNE_LC, val);
	case IOC_GET_LC:
		return get_tune(g, VPU_TUNE_LC, val);
	case IOC_SET_IE:
		return set_tune(g, VPU_TUNE_IE, val);
	case IOC_GET_IE:
		return get_tune(g, VPU_TUNE_IE, val);
	case IOC_SET_CHROMA:
		if (!g->attr.chroma)
			return ERR_PERM;
		vpu_set_chroma(&g->regs, *val);
		return 0;
	case IOC_SET_GAMMA:
		if (!g->attr.gamma)
			return ERR_PERM;
		vpu_set_gamma(&g->regs, val);
		return 0;
	default:
		return ERR_PERM;
	}
}

/* ---- pictures for user space ---- */

/* cond is looked at without the locks, and again by the caller with them */
#define wait_for(g, cond, ms) ({							\
	long _t = (ms) < 0 ? MAX_SCHEDULE_TIMEOUT : (long)msecs_to_jiffies(ms);		\
	_t = wait_event_interruptible_timeout((g)->wait, (cond) || READ_ONCE((g)->dying), _t); \
	_t < 0 ? -ERESTARTSYS : _t ? 0 : ERR_TIMEOUT; })

static int get_frame(struct vpu_grp *g, u32 c, struct vpu_frame_wait *w)
{
	struct vpu_chn *ch = &g->chn[c];
	int ret;

	if (w->ms < -1)
		return ERR_PARAM;
	do {
		if (READ_ONCE(g->dying))
			return ERR_UNEXIST;
		if (!READ_ONCE(ch->enabled))
			return ERR_CHN_OFF;
		if (READ_ONCE(ch->mode.mode) != VPU_MODE_USER || !READ_ONCE(ch->depth))
			return ERR_PERM;

		spin_lock_bh(&vpu_lock);
		if (ch->saved.cnt) {
			w->frame = ch->saved.frame[0];
			ret = vpu_frame_ref(&w->frame, VB_UID_MPI);
			if (!ret) {
				vpu_frame_unref(&w->frame, VPU_UID);
				ch->saved.cnt--;
				memmove(&ch->saved.frame[0], &ch->saved.frame[1],
					ch->saved.cnt * sizeof(w->frame));
			}
			spin_unlock_bh(&vpu_lock);
			return ret;
		}
		spin_unlock_bh(&vpu_lock);
		if (!w->ms)
			return ERR_EMPTY;
		ret = wait_for(g, READ_ONCE(ch->saved.cnt) || !READ_ONCE(ch->enabled) ||
			       !READ_ONCE(ch->depth), w->ms);
	} while (!ret);
	return ret;
}

static int send_frame(struct vpu_grp *g, struct vpu_frame_wait *w)
{
	u32 seq;
	int ret;

	ret = vpu_job_check(g, &w->frame);
	if (!ret)
		ret = vpu_job_receive(g->id, &w->frame, &seq);
	if (ret || !w->ms)
		return ret;
	ret = wait_for(g, (s32)(READ_ONCE(g->done_seq) - seq) >= 0, w->ms);
	return ret == ERR_TIMEOUT ? ERR_WAIT_FRAME : ret;
}

/* The next small picture of this kind, or for the means the last one */
static int get_pic(struct vpu_grp *g, enum vpu_pic_type t, struct vpu_pic *p)
{
	s32 ms = p->ms;
	bool done = false;
	int ret;

	mutex_lock(&vpu_mutex);
	g->wanted[t]++;
	mutex_unlock(&vpu_mutex);
	do {
		ret = wait_for(g, READ_ONCE(g->kept[t].phys), ms);
		mutex_lock(&vpu_mutex);
		if (!ret && g->dying)
			ret = ERR_UNEXIST;
		if (!ret && g->kept[t].phys) {
			*p = g->kept[t];
			p->ms = ms;
			ret = vpu_pic_ref(p, VB_UID_MPI);
			done = true;
		}
		if (ret || done)
			g->wanted[t]--;
		if (t != VPU_PIC_MEAN && !g->wanted[t] && g->kept[t].phys) {
			vpu_pic_unref(&g->kept[t], VPU_UID);
			g->kept[t].phys = 0;
		}
		mutex_unlock(&vpu_mutex);
	} while (!ret && !done);
	return ret;
}

static int get_input(struct vpu_grp *g, struct video_frame_info *f)
{
	bool done = false;
	int ret;

	mutex_lock(&vpu_mutex);
	g->wanted_in++;
	mutex_unlock(&vpu_mutex);
	do {
		ret = wait_for(g, READ_ONCE(g->kept_in.phys[0]), 200);
		mutex_lock(&vpu_mutex);
		if (!ret && g->dying)
			ret = ERR_UNEXIST;
		if (!ret && g->kept_in.phys[0]) {
			*f = g->kept_in;
			ret = vpu_frame_ref(f, VB_UID_MPI);
			g->st.got += !ret;
			done = true;
		}
		if (ret || done)
			g->wanted_in--;
		if (!g->wanted_in && g->kept_in.phys[0]) {
			vpu_frame_unref(&g->kept_in, VPU_UID);
			g->kept_in.phys[0] = 0;
		}
		mutex_unlock(&vpu_mutex);
	} while (!ret && !done);
	return ret;
}

static int release_input(struct vpu_grp *g, const struct video_frame_info *f)
{
	int ret = vpu_frame_unref(f, VB_UID_MPI);

	mutex_lock(&vpu_mutex);
	g->st.put += !ret;
	mutex_unlock(&vpu_mutex);
	return ret;
}

/* ---- the ioctls ---- */

static int split_info(struct split_info *s)
{
	struct vpu_grp *g;
	int ret = ERR_UNEXIST;

	if (s->grp >= VPU_GRPS)
		return ERR_GRP;
	mutex_lock(&vpu_mutex);
	g = vpu_grp_find(s->grp);
	if (g) {
		s->num = g->regs.in.num;
		ret = 0;
	}
	mutex_unlock(&vpu_mutex);
	return ret;
}

static int pkg_info(struct pkg_info *p)
{
	struct vpu_grp *g;
	int ret = ERR_UNEXIST;

	if (p->grp >= VPU_GRPS)
		return ERR_GRP;
	mutex_lock(&vpu_mutex);
	g = vpu_grp_find(p->grp);
	if (g && p->idx > VPU_BLKS)
		ret = ERR_PARAM;
	if (g && p->idx <= VPU_BLKS) {
		p->phys = p->idx < VPU_BLKS ? g->regs.pkg[p->idx].phys : 0;
		p->size = p->phys ? VPU_PKG_ROOM : 0;
		ret = 0;
	}
	mutex_unlock(&vpu_mutex);
	return ret;
}

/* Those that need no group */
static int global_ioctl(unsigned int cmd, u32 id, union vpu_arg *a)
{
	switch (cmd) {
	case IOC_CREATE_GRP:
		return vpu_grp_create(id, &a->grp_attr);
	case IOC_GET_SPLIT:
		return split_info(&a->split);
	case IOC_GET_PKG:
		return pkg_info(&a->pkg);
	case IOC_SET_GLOBAL:
		return vpu_global_set(&a->global);
	case IOC_GET_GLOBAL:
		if (a->global.idx >= VPU_GLOBALS)
			return ERR_PARAM;
		vpu_global_get(&a->global);
		return 0;
	case IOC_NOTHING:
		return 0;
	default:
		return ERR_PERM;
	}
}

static bool is_global(unsigned int cmd)
{
	return cmd == IOC_CREATE_GRP || cmd == IOC_GET_SPLIT || cmd == IOC_GET_PKG ||
	       cmd == IOC_SET_GLOBAL || cmd == IOC_GET_GLOBAL || cmd == IOC_NOTHING;
}

static void get_mode(const struct vpu_chn *ch, struct vpu_chn_mode *m)
{
	*m = ch->mode;
	if (m->mode == VPU_MODE_AUTO) {
		memset(m, 0, sizeof(*m));
		m->w = ch->w;
		m->h = ch->h;
		m->rate = VPU_RATE_NONE;
		m->src_rate = -1;
		m->dst_rate = -1;
	}
}

static int get_logo(const struct vpu_chn *ch, struct vpu_logo *l)
{
	u32 idx = l->idx;

	if (idx >= VPU_RECTS)
		return ERR_PARAM;
	*l = ch->logo[idx];
	l->idx = idx;
	return 0;
}

static int get_hist(const struct vpu_grp *g, struct vpu_hist *h)
{
	*h = g->hist;
	return 0;
}

static int set_rate(struct vpu_grp *g, const struct grp_rate *r)
{
	/* As in the vendor's module: kept, and nothing uses it */
	if (r->src < -1 || r->src > 50)
		return ERR_PARAM;
	g->rate_src = r->src;
	g->rate_dst = r->dst;
	return 0;
}

/* Quick ones: under vpu_mutex */
static int quick_ioctl(struct vpu_grp *g, unsigned int cmd, u32 c, union vpu_arg *a)
{
	struct vpu_chn *ch = &g->chn[c];

	switch (cmd) {
	case IOC_GET_GRP_ATTR:
		a->grp_attr = g->attr;
		return 0;
	case IOC_GET_CHN_ATTR:
		a->crop = ch->attr;
		return 0;
	case IOC_GET_CHN_MODE:
		get_mode(ch, &a->mode);
		return 0;
	case IOC_GET_MASK:
		if (c == 2 || c == 4)
			return ERR_CHN;
		a->mask = ch->mask;
		return 0;
	case IOC_GET_LOGO:
		return get_logo(ch, &a->logo);
	case IOC_GET_DEPTH:
		a->val = ch->depth;
		return 0;
	case IOC_SET_GRP_RATE:
		return set_rate(g, &a->rate);
	case IOC_GET_GRP_RATE:
		a->rate = (struct grp_rate){ g->rate_src, g->rate_dst };
		return 0;
	case IOC_GET_HIST:
		return get_hist(g, &a->hist);
	default:
		return tune_ioctl(g, cmd, a->vals);
	}
}

/* Those that change the group, one at a time */
static int config_ioctl(struct vpu_grp *g, unsigned int cmd, u32 c, union vpu_arg *a)
{
	int ret;

	switch (cmd) {
	case IOC_SET_GRP_ATTR:
		return vpu_grp_set_attr(g, &a->grp_attr);
	case IOC_START_GRP:
		return vpu_grp_start(g);
	case IOC_STOP_GRP:
		return vpu_grp_stop(g);
	case IOC_SET_CHN_ATTR:
		return vpu_chn_set_attr(g, c, &a->crop);
	case IOC_SET_CHN_MODE:
		return vpu_chn_set_mode(g, c, &a->mode);
	case IOC_ENABLE_CHN:
		return vpu_chn_enable(g, c);
	case IOC_DISABLE_CHN:
		return vpu_chn_disable(g, c);
	case IOC_SET_MASK:
		return vpu_chn_set_mask(g, c, &a->mask);
	case IOC_SET_LOGO:
		return vpu_chn_set_logo(g, c, &a->logo);
	case IOC_SET_DEPTH:
		return vpu_chn_set_depth(g, c, a->val);
	default:
		mutex_lock(&vpu_mutex);
		ret = quick_ioctl(g, cmd, c, a);
		mutex_unlock(&vpu_mutex);
		return ret;
	}
}

static int locked_ioctl(struct vpu_grp *g, unsigned int cmd, u32 c, union vpu_arg *a)
{
	int ret;

	if (mutex_lock_interruptible(&g->lock))
		return -ERESTARTSYS;
	ret = g->dying ? ERR_UNEXIST : config_ioctl(g, cmd, c, a);
	mutex_unlock(&g->lock);
	return ret;
}

static int grp_ioctl(struct vpu_grp *g, unsigned int cmd, u32 c, union vpu_arg *a)
{
	switch (cmd) {
	/* These wait for pictures without the group's lock */
	case IOC_SEND_FRAME:
		return send_frame(g, &a->wait);
	case IOC_GET_FRAME:
		return get_frame(g, c, &a->wait);
	case IOC_RELEASE_FRAME:
		return vpu_frame_unref(&a->frame, VB_UID_MPI);
	case IOC_GET_CPY:
		return get_pic(g, VPU_PIC_CPY, &a->pic);
	case IOC_GET_BGM:
		return get_pic(g, VPU_PIC_BGM, &a->pic);
	case IOC_GET_MEAN:
		return get_pic(g, VPU_PIC_MEAN, &a->pic);
	default:
		return locked_ioctl(g, cmd, c, a);
	}
}

/* ---- the "advanced" ioctl: a number and a pointer ---- */

static const struct adv_cmd {
	u16 size;
	u8 in, out;
} adv_cmds[] = {
	[ADV_SET_MOD_PARAM] = { sizeof(struct vpu_mod_param), 1, 0 },
	[ADV_GET_MOD_PARAM] = { sizeof(struct vpu_mod_param), 0, 1 },
	[ADV_RELEASE_PIC] = { sizeof(struct vpu_pic), 1, 0 },
	[ADV_SET_LOGO_COLOR] = { sizeof(struct vpu_palette), 1, 0 },
	[ADV_GET_LOGO_COLOR] = { },
	[ADV_GET_GRP_FRAME] = { sizeof(struct video_frame_info), 0, 1 },
	[ADV_RELEASE_GRP_FRAME] = { sizeof(struct video_frame_info), 1, 0 },
	[ADV_SET_EFFECT] = { 4 * sizeof(u32), 1, 0 },
	[ADV_GET_EFFECT] = { 4 * sizeof(u32), 0, 1 },
	[ADV_GET_FILTER] = { sizeof(struct vpu_filter), 1, 1 },
	[ADV_SET_FILTER] = { sizeof(struct vpu_filter), 1, 0 },
	[ADV_SET_MODE_AI] = { sizeof(struct vpu_ai_mode), 1, 0 },
};

static int adv_param(u32 cmd, struct vpu_mod_param *p)
{
	int ret = 0;

	mutex_lock(&vpu_mutex);
	if (cmd == ADV_SET_MOD_PARAM)
		ret = vpu_mem_set_param(p);
	else
		vpu_mem_get_param(p);
	mutex_unlock(&vpu_mutex);
	return ret;
}

static int adv_config(struct vpu_grp *g, u32 cmd, u32 c, union vpu_arg *a)
{
	int ret = 0;

	switch (cmd) {
	case ADV_SET_FILTER:
		return vpu_chn_set_filter(g, c, &a->filter);
	case ADV_SET_LOGO_COLOR:
		if (a->palette.idx >= VPU_RECTS)
			return ERR_PARAM;
		if (a->palette.half > 1)
			return LLD_ERR_PARAM;
		break;
	}

	mutex_lock(&vpu_mutex);
	switch (cmd) {
	case ADV_SET_LOGO_COLOR:
		ret = vpu_grp_set_palette(g, c, &a->palette);
		break;
	case ADV_SET_EFFECT:
		ret = set_effect(g, a->vals);
		break;
	case ADV_GET_EFFECT:
		vpu_get_pic_effect(&g->regs, a->vals);
		break;
	case ADV_GET_FILTER:
		if (a->filter.vertical > 1)
			ret = ERR_PARAM;
		else if (c == 4)
			ret = ERR_SCALER;
		else
			a->filter.level = g->regs.level[c][a->filter.vertical];
		break;
	case ADV_SET_MODE_AI:
		if (a->ai.cnt > ARRAY_SIZE(a->ai.rect))
			ret = ERR_PARAM;
		else
			g->ai = a->ai;
		g->chn[2].dirty = true;
		break;
	}
	mutex_unlock(&vpu_mutex);
	return ret;
}

static int adv_do(struct vpu_grp *g, u32 cmd, u32 c, union vpu_arg *a)
{
	int ret;

	switch (cmd) {
	case ADV_SET_MOD_PARAM:
	case ADV_GET_MOD_PARAM:
		return adv_param(cmd, &a->mod);
	case ADV_RELEASE_PIC:
		vpu_pic_unref(&a->pic, VB_UID_MPI);
		return 0;
	case ADV_GET_LOGO_COLOR:
		return 0;
	case ADV_GET_GRP_FRAME:
		return get_input(g, &a->frame);
	case ADV_RELEASE_GRP_FRAME:
		return release_input(g, &a->frame);
	default:
		if (mutex_lock_interruptible(&g->lock))
			return -ERESTARTSYS;
		ret = g->dying ? ERR_UNEXIST : adv_config(g, cmd, c, a);
		mutex_unlock(&g->lock);
		return ret;
	}
}

static int adv_ioctl(u32 id, u32 c, union vpu_arg *a)
{
	void __user *ptr = (void __user *)a->adv.ptr;
	const struct adv_cmd *d;
	struct vpu_grp *g = NULL;
	u32 cmd = a->adv.cmd;
	int ret;

	if (cmd != ADV_SET_MOD_PARAM && cmd != ADV_GET_MOD_PARAM) {
		g = vpu_grp_get(id);
		if (!g)
			return ERR_UNEXIST;
	}
	ret = ERR_PERM;
	if (!cmd || cmd >= ARRAY_SIZE(adv_cmds))
		goto out;
	d = &adv_cmds[cmd];
	memset(a, 0, sizeof(*a));
	ret = ERR_PARAM;
	if (d->in && copy_from_user(a, ptr, d->size))
		goto out;
	ret = adv_do(g, cmd, c, a);
	if (!ret && d->out && copy_to_user(ptr, a, d->size))
		ret = ERR_PARAM;
out:
	if (g)
		vpu_grp_put(g);
	return ret;
}

/* ---- the device ---- */

/* What a file is for; private_data is this as a number, 0 before it is set */
#define FILE_BOUND		BIT(16)

static int bind_file(struct file *file, void __user *arg)
{
	unsigned long val;
	u32 id;

	if (READ_ONCE(file->private_data))
		return ERR_BOUND;
	if (get_user(id, (u32 __user *)arg))
		return ERR_PARAM;
	val = FILE_BOUND | (id >> 16 & 0xff) << 8 | (id & 0xff);
	return cmpxchg(&file->private_data, NULL, (void *)val) ? ERR_BOUND : 0;
}

/* Those of a group */
static const unsigned int grp_cmds[] = {
	IOC_DESTROY_GRP, IOC_SET_GRP_ATTR, IOC_GET_GRP_ATTR, IOC_START_GRP, IOC_STOP_GRP,
	IOC_SET_CHN_ATTR, IOC_GET_CHN_ATTR, IOC_SET_CHN_MODE, IOC_GET_CHN_MODE,
	IOC_ENABLE_CHN, IOC_DISABLE_CHN, IOC_SET_MASK, IOC_GET_MASK, IOC_GET_CPY,
	IOC_GET_BGM, IOC_GET_MEAN, IOC_SEND_FRAME, IOC_GET_FRAME, IOC_RELEASE_FRAME,
	IOC_SET_LOGO, IOC_GET_LOGO, IOC_SET_DEPTH, IOC_GET_DEPTH, IOC_SET_GRP_RATE,
	IOC_GET_GRP_RATE, IOC_SET_NR, IOC_GET_NR, IOC_SET_APC, IOC_GET_APC, IOC_SET_PURPLE,
	IOC_GET_PURPLE, IOC_SET_CHROMA, IOC_SET_LC, IOC_GET_LC, IOC_GET_HIST,
	IOC_SET_GAMMA, IOC_SET_IE, IOC_GET_IE,
};

static bool is_known(unsigned int cmd)
{
	u32 i;

	for (i = 0; i < ARRAY_SIZE(grp_cmds); i++)
		if (grp_cmds[i] == cmd)
			return true;
	return false;
}

static int run_ioctl(unsigned int cmd, u32 id, u32 c, void __user *arg)
{
	u32 size = _IOC_SIZE(cmd);
	struct vpu_grp *g = NULL;
	union vpu_arg *a;
	int ret;

	if (_IOC_TYPE(cmd) != 'P' || size > sizeof(*a))
		return ERR_PERM;
	if (cmd != IOC_ADV && !is_global(cmd)) {
		if (!is_known(cmd))
			return ERR_PERM;
		g = vpu_grp_get(id);
		if (!g)
			return ERR_UNEXIST;
	}
	a = kzalloc_obj(*a);
	ret = ERR_NOMEM;
	if (!a)
		goto out;
	ret = ERR_PARAM;
	if ((_IOC_DIR(cmd) & _IOC_WRITE) && copy_from_user(a, arg, size))
		goto out;

	if (cmd == IOC_ADV) {
		ret = adv_ioctl(id, c, a);
		goto out;
	}
	if (cmd == IOC_DESTROY_GRP)
		ret = vpu_grp_destroy(id);
	else
		ret = g ? grp_ioctl(g, cmd, c, a) : global_ioctl(cmd, id, a);
	if (!ret && (_IOC_DIR(cmd) & _IOC_READ) && copy_to_user(arg, a, size))
		ret = ERR_PARAM;
out:
	kfree(a);
	if (g)
		vpu_grp_put(g);
	return ret;
}

static long vpu_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	unsigned long bound = (unsigned long)READ_ONCE(file->private_data);
	u32 c = bound & 0xff;

	if (cmd == IOC_BIND_FD)
		return bind_file(file, (void __user *)arg);
	if (!bound)
		return ERR_UNBOUND;
	if (c >= VPU_CHNS)
		return ERR_CHN;
	return run_ioctl(cmd, bound >> 8 & 0xff, c, (void __user *)arg);
}

static int vpu_open(struct inode *inode, struct file *file)
{
	file->private_data = NULL;
	mutex_lock(&vpu_mutex);
	vpu_mem_open();
	mutex_unlock(&vpu_mutex);
	return 0;
}

static const struct file_operations vpu_fops = {
	.owner = THIS_MODULE,
	.open = vpu_open,
	.unlocked_ioctl = vpu_ioctl,
};

static struct fymedia_device vpu_device = {
	.minor = FY_ID_VPSS,
	.devfs_name = "vpu",
	.owner = THIS_MODULE,
	.fops = &vpu_fops,
};

/* ---- the other modules ---- */

static void bind_notify(u32 dev, u32 chn, struct mpp_bind_dest *dest)
{
	struct vpu_grp *g;

	if (chn >= VPU_CHNS || !dest)
		return;
	g = vpu_grp_get(dev);
	if (!g)
		return;
	spin_lock_bh(&vpu_lock);
	g->chn[chn].bind = *dest;
	spin_unlock_bh(&vpu_lock);
	vpu_grp_put(g);
}

static int bind_send(u32 dev, u32 chn, u32 block, u32 type, void *data)
{
	return data ? vpu_job_receive(dev, data, NULL) : ERR_NULL;
}

static void bind_reset(u32 dev, u32 chn, void *priv)
{
}

static int bind_check_format(u32 dev, u32 chn, u32 type, void *format)
{
	return 0;
}

static const struct bind_sender_info vpu_sender = {
	.mod = FY_ID_VPSS,
	.max_dev = VPU_GRPS,
	.max_chn = VPU_CHNS,
	.notify = bind_notify,
};

static const struct bind_receiver_info vpu_receiver = {
	.mod = FY_ID_VPSS,
	.max_dev = VPU_GRPS,
	.max_chn = VPU_CHNS,
	.send = bind_send,
	.reset = bind_reset,
	.check_format = bind_check_format,
};

static int vpu_mod_init(void *data)
{
	return 0;
}

/* SYS_Exit: no groups, no media memory */
static void vpu_mod_exit(void)
{
	vpu_grp_destroy_all();
	mutex_lock(&vpu_mutex);
	vpu_mem_exit();
	mutex_unlock(&vpu_mutex);
}

static u32 vpu_mod_version(void)
{
	return FY_VERSION_MAGIC;
}

static struct umap_module vpu_module = {
	.owner = THIS_MODULE,
	.name = "vpu",
	.id = FY_ID_VPSS,
	.init = vpu_mod_init,
	.exit = vpu_mod_exit,
	.ver_checker = vpu_mod_version,
};

static int __init vpu_init(void)
{
	int ret;

	ret = vpu_pkg_map_init();
	if (ret)
		return ret;
	vpu_mem_init();
	ret = vpu_job_init();
	if (ret)
		return ret;
	ret = vpu_hw_init(osdmode, vpu_job_wake);
	if (ret)
		goto err_job;

	ret = -EBUSY;
	if (CMPI_RegisterModule(&vpu_module))
		goto err_hw;
	if (SYS_BIND_RegisterSender(&vpu_sender))
		goto err_module;
	if (SYS_BIND_RegisterReceiver(&vpu_receiver))
		goto err_sender;
	if (vpu_debug_init())
		goto err_receiver;
	if (CMPI_RegisterDevice(&vpu_device))
		goto err_debug;
	return 0;

err_debug:
	vpu_debug_exit();
err_receiver:
	SYS_BIND_UnRegisterReceiver(FY_ID_VPSS);
err_sender:
	SYS_BIND_UnRegisterSender(FY_ID_VPSS);
err_module:
	CMPI_UnRegisterModule(FY_ID_VPSS);
err_hw:
	vpu_hw_exit();
err_job:
	vpu_job_exit();
	return ret;
}

static void __exit vpu_exit(void)
{
	CMPI_UnRegisterDevice(&vpu_device);
	vpu_debug_exit();
	SYS_BIND_UnRegisterReceiver(FY_ID_VPSS);
	SYS_BIND_UnRegisterSender(FY_ID_VPSS);
	CMPI_UnRegisterModule(FY_ID_VPSS);
	/* Without a SYS_Exit before */
	vpu_mod_exit();
	vpu_job_exit();
	vpu_hw_exit();
}

module_init(vpu_init);
module_exit(vpu_exit);

MODULE_DESCRIPTION("Molchip FY01 video post-processor (VPSS)");
MODULE_LICENSE("GPL");
