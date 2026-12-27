// SPDX-License-Identifier: GPL-2.0
/*
 * /dev/vo, for the SDK's libmpi, and the module's place in the MPP.
 *
 * libmpi opens the device once for each object: a device, a layer, a channel,
 * a graphics layer or the write-back. The first ioctl (bind) says which. Only
 * the file that enabled an object can disable it; closing it does so too.
 */
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include "vou_mpp.h"

struct vo_file {
	bool bound;
	bool configured;	/* attributes were given through this file */
	bool begun;		/* SetAttrBegin was called */
	u32 what;		/* device << 16 | layer << 8 | channel, or: */
};
#define VO_IS_GFX	BIT(31)	/* graphics layer in bits 30-28 */
#define VO_IS_WBC	BIT(27)

static DEFINE_MUTEX(vo_store_lock);	/* the settings that are only kept */

static struct vo_hw_param {
	struct vo_vga vga;
	struct vo_csc hdmi;
} vo_param;

/* ---- which object ---- */

static u32 f_dev(const struct vo_file *f)
{
	return f->what >> 16 & 0xff;
}

static s32 on_dev(const struct vo_file *f, struct vo_dev **d)
{
	if (f_dev(f) >= VO_DEVS)
		return VO_ERR(DEVID);
	*d = &vo_devs[f_dev(f)];
	return 0;
}

static s32 on_layer(const struct vo_file *f, u32 *layer)
{
	if (f_dev(f) >= VO_DEVS)
		return VO_ERR(DEVID);
	*layer = f->what >> 8 & 0xff;
	return *layer < VO_LAYERS ? 0 : VO_ERR(LAYERID);
}

static s32 on_bound_layer(const struct vo_file *f, u32 *layer)
{
	return f->bound ? on_layer(f, layer) : VO_ERR(LAYER_NOT_BOUND);
}

static s32 on_chn(const struct vo_file *f, u32 *layer, u32 *chn)
{
	s32 ret = on_layer(f, layer);

	*chn = f->what & 0xff;
	return ret ?: *chn < VO_CHNS ? 0 : VO_ERR(CHNID);
}

static s32 on_bound_chn(const struct vo_file *f, u32 *layer, u32 *chn)
{
	return f->bound ? on_chn(f, layer, chn) : VO_ERR(LAYER_NOT_BOUND);
}

static s32 on_gfx(const struct vo_file *f, u32 *gfx)
{
	if (!(f->what & VO_IS_GFX))
		return VO_ERR(PARAM);
	*gfx = f->what >> 28 & 7;
	return *gfx < VO_GFXS ? 0 : VO_ERR(LAYERID);
}

static s32 on_wbc(const struct vo_file *f)
{
	if (!f->bound)
		return VO_ERR(LAYER_NOT_BOUND);
	return f->what & VO_IS_WBC ? 0 : VO_ERR(WBCID);
}

/* Only device 0 has HDMI and VGA */
static s32 on_hdmi(const struct vo_file *f)
{
	struct vo_dev *d;
	s32 ret = on_dev(f, &d);

	return ret ?: d->id ? VO_ERR(NOT_SUPPORT) : 0;
}

static s32 on_bound_hdmi(const struct vo_file *f)
{
	return f->bound ? on_hdmi(f) : VO_ERR(DEV_NOT_BOUND);
}

/*
 * Handlers. STORE and LOAD are for settings that are kept as they come.
 */
#define HANDLER(name)	static s32 name(struct vo_file *f, void *arg)

#define LOAD(field)	kept_copy(arg, &(field), sizeof(field))
#define STORE(field)	kept_copy(&(field), arg, sizeof(field))

static s32 kept_copy(void *to, const void *from, u32 len)
{
	mutex_lock(&vo_store_lock);
	memcpy(to, from, len);
	mutex_unlock(&vo_store_lock);
	return 0;
}

HANDLER(do_nothing)
{
	return 0;
}

HANDLER(not_supported)
{
	return VO_ERR(NOT_SUPPORT);
}

HANDLER(do_bind)
{
	u32 what = *(u32 *)arg;

	if (f->bound)
		return VO_ERR(DEV_BOUND);
	if (!(what & (VO_IS_GFX | VO_IS_WBC)) && (what >> 8 & 0xff) == 1)
		what = (what & 0xff) | 0x10100;	/* layer 1 is on device 1 only */
	f->what = what;
	f->bound = true;
	return 0;
}

/* ---- devices ---- */

HANDLER(dev_set_attr)
{
	struct vo_dev *d;
	s32 ret = f->bound ? on_dev(f, &d) : VO_ERR(DEV_NOT_BOUND);

	if (ret)
		return ret;

	STORE(d->user_attr);
	if (f->configured)
		return 0;
	ret = vo_dev_config(d->id, arg);
	f->configured = !ret;
	return ret;
}

HANDLER(dev_get_attr)
{
	struct vo_dev *d;
	s32 ret = on_dev(f, &d);

	if (ret)
		return ret;

	return LOAD(d->user_attr);
}

HANDLER(dev_set_fps)
{
	struct vo_dev *d;
	s32 ret = f->bound ? on_dev(f, &d) : VO_ERR(DEV_NOT_BOUND);

	if (ret)
		return ret;

	return vo_dev_set_fps(d->id, *(u32 *)arg);
}

HANDLER(dev_get_fps)
{
	struct vo_dev *d;
	s32 ret = on_dev(f, &d);

	if (ret)
		return ret;

	return LOAD(d->fps_set);
}

HANDLER(dev_set_vtth)
{
	struct vo_dev *d;
	s32 ret = f->bound ? on_dev(f, &d) : VO_ERR(DEV_NOT_BOUND);

	if (ret)
		return ret;

	return STORE(d->vtth);
}

HANDLER(dev_get_vtth)
{
	struct vo_dev *d;
	s32 ret = on_dev(f, &d);

	if (ret)
		return ret;

	return LOAD(d->vtth);
}

HANDLER(dev_enable)
{
	struct vo_dev *d;
	s32 ret;

	if (!f->configured)
		return VO_ERR(DEV_NOT_CONFIG);
	ret = on_dev(f, &d);
	return ret ?: vo_dev_on(d->id, f);
}

HANDLER(dev_disable)
{
	struct vo_dev *d;
	s32 ret = 0;

	if (on_dev(f, &d) || READ_ONCE(d->owner) != f)
		return 0;
	ret = vo_dev_off(d->id);
	f->configured = false;
	return ret;
}

/* There is no plug detection */
HANDLER(dev_plug_status)
{
	u32 *a = arg;
	struct vo_dev *d;
	s32 ret = on_dev(f, &d);

	if (ret)
		return ret;

	if (a[0] != VO_INTF_CVBS && a[0] != VO_INTF_VGA)
		return VO_ERR(NOT_SUPPORT);
	a[1] = 0;
	return 0;
}

HANDLER(dev_test)
{
	struct vo_dev *d;
	s32 ret = f->bound ? on_dev(f, &d) : VO_ERR(DEV_NOT_BOUND);

	if (ret)
		return ret;

	if (READ_ONCE(d->enabled) && READ_ONCE(d->owner) != f)
		return VO_ERR(DEV_ENABLED);
	return vo_dev_test(d->id, arg);
}

HANDLER(vga_set)
{
	s32 ret = on_bound_hdmi(f);

	return ret ?: STORE(vo_param.vga);
}

HANDLER(vga_get)
{
	s32 ret = on_hdmi(f);

	return ret ?: LOAD(vo_param.vga);
}

HANDLER(hdmi_set)
{
	s32 ret = on_bound_hdmi(f);

	return ret ?: STORE(vo_param.hdmi);
}

HANDLER(hdmi_get)
{
	s32 ret = on_hdmi(f);

	return ret ?: LOAD(vo_param.hdmi);
}

HANDLER(hdmi_set_audio)
{
	s32 ret = on_bound_hdmi(f);

	return ret ?: vo_hdmi_audio(*(u32 *)arg);
}

HANDLER(hdmi_get_audio)
{
	s32 ret = on_hdmi(f);

	return ret ?: LOAD(vo_devs[0].audio_rate);
}

HANDLER(hdmi_set_pol)
{
	s32 ret = on_hdmi(f);

	if (ret)
		return ret;
	STORE(vo_devs[0].pol);
	return vo_hdmi_pol(arg);
}

HANDLER(hdmi_get_pol)
{
	s32 ret = on_hdmi(f);

	return ret ?: LOAD(vo_devs[0].pol);
}

HANDLER(hdmi_edid)
{
	s32 ret = on_hdmi(f);

	return ret ?: vo_hdmi_edid(arg);
}

HANDLER(hdmi_enable)
{
	s32 ret = on_bound_hdmi(f);

	return ret ?: vo_hdmi_onoff(true);
}

HANDLER(hdmi_disable)
{
	s32 ret = on_bound_hdmi(f);

	return ret ?: vo_hdmi_onoff(false);
}

HANDLER(y2r_set)
{
	s32 ret = on_bound_hdmi(f);

	return ret ?: vo_y2r_set(arg);
}

HANDLER(y2r_get)
{
	s32 ret = on_bound_hdmi(f);

	return ret ?: vo_y2r_get(arg);
}

/* ---- layers ---- */

HANDLER(layer_set_attr)
{
	u32 l;
	s32 ret = on_bound_layer(f, &l);

	if (ret)
		return ret;

	STORE(vo_layers[l].user_attr);
	if (f->configured)
		return 0;
	ret = vo_layer_config(l, arg);
	f->configured = !ret;
	return ret;
}

HANDLER(layer_get_attr)
{
	u32 l;
	s32 ret = on_bound_layer(f, &l);

	if (ret)
		return ret;

	return LOAD(vo_layers[l].user_attr);
}

HANDLER(layer_enable)
{
	u32 l;
	s32 ret;

	if (!f->configured)
		return VO_ERR(NOT_CONFIG);
	ret = on_layer(f, &l);
	return ret ?: vo_layer_on(l, f);
}

HANDLER(layer_disable)
{
	u32 l;

	if (on_layer(f, &l) || READ_ONCE(vo_layers[l].owner) != f)
		return 0;
	f->configured = false;
	return vo_layer_off(l);
}

/* Kept only, and for layer 0 only: canvases are never compressed here */
HANDLER(layer_set_compress)
{
	u32 l;
	s32 ret = on_bound_layer(f, &l);

	if (ret)
		return ret;

	if (!l)
		WRITE_ONCE(vo_layers[l].compress, !!*(u32 *)arg);
	return 0;
}

HANDLER(layer_get_compress)
{
	u32 l;
	s32 ret = on_bound_layer(f, &l);

	if (ret)
		return ret;

	return LOAD(vo_layers[l].compress);
}

HANDLER(layer_set_part)
{
	u32 l;
	s32 ret;

	if (!f->bound)
		return VO_ERR(LAYER_NOT_BOUND);
	ret = on_layer(f, &l);
	return ret ?: vo_layer_part(l, *(u32 *)arg);
}

HANDLER(layer_get_part)
{
	u32 l;
	s32 ret = on_bound_layer(f, &l);

	if (ret)
		return ret;

	return LOAD(vo_layers[l].part);
}

HANDLER(layer_set_priority)
{
	u32 l;
	s32 ret = on_bound_layer(f, &l);

	if (ret)
		return ret;

	return STORE(vo_layers[l].priority);
}

HANDLER(layer_get_priority)
{
	u32 l;
	s32 ret = on_bound_layer(f, &l);

	if (ret)
		return ret;

	return LOAD(vo_layers[l].priority);
}

HANDLER(layer_set_toleration)
{
	u32 l;
	s32 ret = on_bound_layer(f, &l);

	if (ret)
		return ret;

	return STORE(vo_layers[l].toleration);
}

HANDLER(layer_get_toleration)
{
	u32 l;
	s32 ret = on_bound_layer(f, &l);

	if (ret)
		return ret;

	return LOAD(vo_layers[l].toleration);
}

HANDLER(layer_set_csc)
{
	u32 l;
	s32 ret = on_bound_layer(f, &l);

	if (ret)
		return ret;

	return STORE(vo_layers[l].csc);
}

HANDLER(layer_get_csc)
{
	u32 l;
	s32 ret = on_bound_layer(f, &l);

	if (ret)
		return ret;

	return LOAD(vo_layers[l].csc);
}

HANDLER(layer_set_depth)
{
	u32 l;
	s32 ret = on_bound_layer(f, &l);

	if (ret)
		return ret;

	return vo_layer_depth(l, *(u32 *)arg);
}

HANDLER(layer_get_depth)
{
	u32 l;
	s32 ret = on_bound_layer(f, &l);

	if (ret)
		return ret;

	return LOAD(vo_layers[l].depth);
}

HANDLER(layer_begin)
{
	u32 l;
	s32 ret = on_bound_layer(f, &l);

	if (ret)
		return ret;

	f->begun = true;
	return vo_layer_begin(l);
}

HANDLER(layer_end)
{
	u32 l;
	s32 ret = on_bound_layer(f, &l);

	if (ret)
		return ret;

	return f->begun ? vo_layer_end(l) : VO_ERR(NO_BEGIN);
}

/* A kernel address is of no use in there, and nobody else's business */
static void hide_kernel(struct video_frame_info *f)
{
	u32 i;

	for (i = 0; i < 3; i++) {
		if (f->virt[i] >= TASK_SIZE)
			f->virt[i] = 0;
		if (f->header_virt[i] >= TASK_SIZE)
			f->header_virt[i] = 0;
	}
}

HANDLER(layer_get_frame)
{
	struct vo_frame_arg *a = arg;
	u32 l;
	s32 ret = on_layer(f, &l);

	if (ret)
		return ret;

	if (vo_layers[l].part)
		return VO_ERR(NOT_PERM);
	if (!READ_ONCE(vo_layers[l].enabled))
		return VO_ERR(NOT_ENABLE);
	ret = vo_queue_hold(&vo_layers[l].q, VO_SHOWN, &a->f,
			    vo_layer_dev(l)->id << 16 | l << 8, a->ms);
	hide_kernel(&a->f);
	return ret;
}

HANDLER(layer_put_frame)
{
	struct video_frame_info *v = arg;
	u32 l;
	s32 ret = on_layer(f, &l);

	if (ret)
		return ret;

	if (vo_layers[l].part)
		return VO_ERR(NOT_PERM);
	if (v->pool == VB_INVALID || !v->phys[0])
		return 0;
	return vo_queue_unhold(&vo_layers[l].q, v);
}

/* ---- channels ---- */

HANDLER(chn_set_attr)
{
	u32 l, c;
	s32 ret = on_bound_chn(f, &l, &c);

	if (ret)
		return ret;

	if (f->configured)
		return STORE(vo_layers[l].chn[c].attr);
	ret = vo_chn_config(l, c, arg);
	f->configured = !ret;
	return ret;
}

HANDLER(chn_get_attr)
{
	u32 l, c;
	s32 ret = on_bound_chn(f, &l, &c);

	if (ret)
		return ret;

	return LOAD(vo_layers[l].chn[c].attr);
}

HANDLER(chn_set_param)
{
	u32 l, c;
	s32 ret = on_bound_chn(f, &l, &c);

	if (ret)
		return ret;

	return vo_chn_set_param(l, c, arg);
}

HANDLER(chn_get_param)
{
	u32 l, c;
	s32 ret = on_bound_chn(f, &l, &c);

	if (ret)
		return ret;

	return LOAD(vo_layers[l].chn[c].param);
}

HANDLER(chn_enable)
{
	u32 l, c;
	s32 ret;

	if (!f->configured)
		return VO_ERR(CHN_NOT_CONFIG);
	ret = on_chn(f, &l, &c);
	return ret ?: vo_chn_on(l, c, f);
}

HANDLER(chn_disable)
{
	u32 l, c;

	if (on_chn(f, &l, &c) || READ_ONCE(vo_layers[l].chn[c].owner) != f)
		return 0;
	f->configured = false;
	return vo_chn_off(l, c);
}

/* The channel for a file that has configured it, or if somebody enabled it */
static s32 on_live_chn(const struct vo_file *f, u32 *l, u32 *c)
{
	s32 ret = on_chn(f, l, c);

	if (!f->configured && (ret || !READ_ONCE(vo_layers[*l].chn[*c].enabled)))
		return VO_ERR(CHN_NOT_CONFIG);
	return ret;
}

HANDLER(chn_send)
{
	struct vo_frame_arg *a = arg;
	u32 l, c;
	s32 ret = on_live_chn(f, &l, &c);

	return ret ?: vo_chn_send(l, c, &a->f, a->ms);
}

HANDLER(chn_show)
{
	u32 l, c;
	s32 ret = on_live_chn(f, &l, &c);

	return ret ?: vo_chn_show(l, c, true);
}

HANDLER(chn_hide)
{
	u32 l, c;
	s32 ret = on_live_chn(f, &l, &c);

	return ret ?: vo_chn_show(l, c, false);
}

HANDLER(chn_pause)
{
	u32 l, c;
	s32 ret = on_chn(f, &l, &c);

	if (ret)
		return ret;

	return vo_chn_pause(l, c, VO_PAUSE);
}

HANDLER(chn_resume)
{
	u32 l, c;
	s32 ret = on_chn(f, &l, &c);

	if (ret)
		return ret;

	return vo_chn_pause(l, c, VO_RESUME);
}

HANDLER(chn_step)
{
	u32 l, c;
	s32 ret = on_chn(f, &l, &c);

	if (ret)
		return ret;

	return vo_chn_pause(l, c, VO_STEP);
}

HANDLER(chn_refresh)
{
	u32 l, c;
	s32 ret = on_chn(f, &l, &c);

	if (ret)
		return ret;

	return vo_chn_refresh(l, c);
}

HANDLER(chn_clear)
{
	u32 l, c;
	s32 ret = on_chn(f, &l, &c);

	if (ret)
		return ret;

	return vo_chn_clear(l, c);
}

HANDLER(chn_fill)
{
	u32 l, c;
	s32 ret = on_chn(f, &l, &c);

	if (ret)
		return ret;

	return vo_chn_fill(l, c, *(u32 *)arg);
}

HANDLER(chn_query)
{
	u32 l, c;
	s32 ret = on_chn(f, &l, &c);

	if (ret)
		return ret;

	return vo_chn_query(l, c, arg);
}

HANDLER(chn_get_frame)
{
	struct vo_frame_arg *a = arg;
	u32 l, c;
	s32 ret = on_chn(f, &l, &c);

	if (ret)
		return ret;

	ret = vo_queue_hold(&vo_layers[l].chn[c].q, VO_SHOWN, &a->f,
			    vo_layer_dev(l)->id << 16 | l << 8 | c, a->ms);
	hide_kernel(&a->f);
	return ret;
}

HANDLER(chn_put_frame)
{
	u32 l, c;
	s32 ret = on_chn(f, &l, &c);

	if (ret)
		return ret;

	return vo_queue_unhold(&vo_layers[l].chn[c].q, arg);
}

HANDLER(chn_get_buffer)
{
	struct vo_frame_arg *a = arg;
	u32 l, c;
	s32 ret = on_chn(f, &l, &c);

	if (ret)
		return ret;

	ret = vo_canvas_get(VB_UID_MPI, l, c, &a->f, a->ms);
	hide_kernel(&a->f);
	return ret;
}

HANDLER(chn_put_buffer)
{
	u32 l, c;
	s32 ret = on_chn(f, &l, &c);

	if (ret)
		return ret;

	return vo_canvas_put(VB_UID_MPI, l, c, arg);
}

HANDLER(chn_set_pos)
{
	u32 l, c;
	s32 ret = on_bound_chn(f, &l, &c);

	if (ret)
		return ret;

	return vo_chn_set_pos(l, c, arg);
}

HANDLER(chn_get_pos)
{
	const struct vo_point *p;
	u32 l, c;
	s32 ret = on_bound_chn(f, &l, &c);

	if (ret)
		return ret;

	p = &vo_layers[l].chn[c].pos;
	*(struct vo_point *)arg = p->x < 0 ? (struct vo_point){} : *p;
	return 0;
}

HANDLER(chn_set_fps)
{
	u32 l, c;
	s32 ret = on_bound_chn(f, &l, &c);

	if (ret)
		return ret;

	return vo_chn_set_fps(l, c, *(s32 *)arg);
}

HANDLER(chn_get_fps)
{
	u32 l, c;
	s32 ret = on_bound_chn(f, &l, &c);

	if (ret)
		return ret;

	return LOAD(vo_layers[l].chn[c].fps);
}

/* Molchip's answer. The SDK's own programs do not use it. */
HANDLER(chn_get_pts)
{
	u32 l, c;
	s32 ret = on_chn(f, &l, &c);

	if (ret)
		return ret;

	*(u64 *)arg = 12345678;
	return 0;
}

HANDLER(chn_set_threshold)
{
	u32 l, c;
	s32 ret = on_bound_chn(f, &l, &c);

	if (ret)
		return ret;

	return STORE(vo_layers[l].chn[c].threshold);
}

HANDLER(chn_get_threshold)
{
	u32 l, c;
	s32 ret = on_bound_chn(f, &l, &c);

	if (ret)
		return ret;

	return LOAD(vo_layers[l].chn[c].threshold);
}

HANDLER(chn_set_zoom)
{
	u32 l, c;
	s32 ret = on_bound_chn(f, &l, &c);

	if (ret)
		return ret;

	STORE(vo_layers[l].chn[c].zoom);
	return vo_chn_set_zoom(l, c, arg);
}

HANDLER(chn_get_zoom)
{
	u32 l, c;
	s32 ret = on_bound_chn(f, &l, &c);

	if (ret)
		return ret;

	return LOAD(vo_layers[l].chn[c].zoom);
}

HANDLER(chn_set_border)
{
	u32 l, c;
	s32 ret = on_bound_chn(f, &l, &c);

	if (ret)
		return ret;

	return vo_chn_set_border(l, c, arg);
}

HANDLER(chn_get_border)
{
	u32 l, c;
	s32 ret = on_chn(f, &l, &c);

	if (ret)
		return ret;

	return LOAD(vo_layers[l].chn[c].border);
}

HANDLER(chn_set_cm)
{
	u32 l, c;
	s32 ret = on_bound_chn(f, &l, &c);

	if (ret)
		return ret;

	return vo_chn_set_cm(l, c, arg);
}

HANDLER(chn_get_cm)
{
	u32 l, c;
	s32 ret = on_bound_chn(f, &l, &c);

	if (ret)
		return ret;

	return LOAD(vo_layers[l].chn[c].cm);
}

/* ---- graphics layers ---- */

HANDLER(gfx_enable)
{
	u32 g;
	s32 ret = on_gfx(f, &g);

	if (ret)
		return ret;

	return vo_gfx_onoff(g, true, f);
}

HANDLER(gfx_disable)
{
	u32 g;
	s32 ret = on_gfx(f, &g);

	if (ret)
		return ret;

	if (READ_ONCE(vo_gfxs[g].owner) != f)
		return 0;
	return vo_gfx_onoff(g, false, f);
}

HANDLER(gfx_bind)
{
	u32 g;
	s32 ret = on_gfx(f, &g);

	if (ret)
		return ret;

	if (*(u32 *)arg >= VO_DEVS)
		return VO_ERR(DEVID);
	return vo_gfx_onoff(g, true, f);
}

HANDLER(gfx_show)
{
	u32 g;
	s32 ret = on_gfx(f, &g);

	if (ret)
		return ret;

	return vo_gfx_show(g, true);
}

HANDLER(gfx_hide)
{
	u32 g;
	s32 ret = on_gfx(f, &g);

	if (ret)
		return ret;

	return vo_gfx_show(g, false);
}

HANDLER(gfx_set_pos)
{
	u32 g;
	s32 ret = f->bound ? on_gfx(f, &g) : VO_ERR(LAYER_NOT_BOUND);

	if (ret)
		return ret;

	return vo_gfx_set_pos(g, arg);
}

HANDLER(gfx_set_size)
{
	u32 g;
	s32 ret = f->bound ? on_gfx(f, &g) : VO_ERR(LAYER_NOT_BOUND);

	if (ret)
		return ret;

	return vo_gfx_set_size(g, arg);
}

HANDLER(gfx_set_alpha)
{
	u32 g;
	s32 ret = f->bound ? on_gfx(f, &g) : VO_ERR(LAYER_NOT_BOUND);

	if (ret)
		return ret;

	return READ_ONCE(vo_gfxs[g].enabled) ? vo_gfx_set_alpha(g, arg) : 0;
}

HANDLER(gfx_set_csc)
{
	u32 g;
	s32 ret = on_gfx(f, &g);

	if (ret)
		return ret;

	return STORE(vo_gfxs[g].csc);
}

HANDLER(gfx_get_csc)
{
	u32 g;
	s32 ret = on_gfx(f, &g);

	if (ret)
		return ret;

	return LOAD(vo_gfxs[g].csc);
}

HANDLER(gfx_update)
{
	struct vo_frame_arg *a = arg;
	u32 g;
	s32 ret = on_gfx(f, &g);

	if (ret)
		return ret;

	return READ_ONCE(vo_gfxs[g].enabled) ? vo_gfx_update(g, &a->f, a->ms) : 0;
}

HANDLER(gfx_get_frame)
{
	struct vo_frame_arg *a = arg;
	u32 g;
	s32 ret = on_gfx(f, &g);

	if (ret)
		return ret;

	ret = vo_queue_hold(&vo_gfxs[g].q, VO_SHOWN, &a->f,
			    VO_IS_GFX | g << 28 | (g & 1) << 16, a->ms);
	hide_kernel(&a->f);
	return ret;
}

HANDLER(gfx_put_frame)
{
	u32 g;
	s32 ret = on_gfx(f, &g);

	if (ret)
		return ret;

	return vo_queue_unhold(&vo_gfxs[g].q, arg);
}

/* ---- write-back ---- */

HANDLER(wbc_set_source)
{
	s32 ret = on_wbc(f);

	return ret ?: vo_wbc_source(arg);
}

HANDLER(wbc_get_source)
{
	s32 ret = on_wbc(f);

	return ret ?: LOAD(vo_wbc.src);
}

HANDLER(wbc_set_mode)
{
	s32 ret = on_wbc(f);

	return ret ?: STORE(vo_wbc.mode);
}

HANDLER(wbc_get_mode)
{
	s32 ret = on_wbc(f);

	return ret ?: LOAD(vo_wbc.mode);
}

HANDLER(wbc_set_depth)
{
	u32 depth = *(u32 *)arg;
	s32 ret = on_wbc(f);

	if (ret)
		return ret;
	if (!depth || depth > VO_DEPTH_LIMIT)
		return VO_ERR(PARAM);
	return STORE(vo_wbc.depth);
}

HANDLER(wbc_get_depth)
{
	s32 ret = on_wbc(f);

	return ret ?: LOAD(vo_wbc.depth);
}

HANDLER(wbc_set_attr)
{
	s32 ret = on_wbc(f);

	return ret ?: vo_wbc_config(arg);
}

HANDLER(wbc_get_attr)
{
	s32 ret = on_wbc(f);

	return ret ?: LOAD(vo_wbc.attr);
}

HANDLER(wbc_enable)
{
	if (!(f->what & VO_IS_WBC))
		return VO_ERR(WBCID);
	return vo_wbc_onoff(true, f);
}

HANDLER(wbc_disable)
{
	if (!(f->what & VO_IS_WBC))
		return VO_ERR(WBCID);
	return READ_ONCE(vo_wbc.owner) == f ? vo_wbc_onoff(false, f) : 0;
}

HANDLER(wbc_get_frame)
{
	struct vo_frame_arg *a = arg;
	s32 ret = on_wbc(f);

	if (ret)
		return ret;
	ret = vo_queue_hold(&vo_wbc.q, VO_BUSY, &a->f, VO_IS_WBC, a->ms);
	hide_kernel(&a->f);
	return ret;
}

HANDLER(wbc_put_frame)
{
	s32 ret = on_wbc(f);

	return ret ?: vo_queue_unhold(&vo_wbc.q, arg);
}

/* ---- the table ---- */

#define IN	1
#define OUT	2

/*
 * The direction bits of many commands are the wrong way round, so the table
 * says what is copied. undo: when a picture could not be handed over.
 */
static const struct vo_ioctl {
	u32 cmd;
	u8 copy;
	s32 (*fn)(struct vo_file *f, void *arg);
	s32 (*undo)(struct vo_file *f, void *arg);
} vo_ioctls[] = {
	{ 0x40044f00, IN, do_bind },
	{ 0x4f02, 0, dev_enable },
	{ 0x4f03, 0, dev_disable },
	{ 0x40404f04, IN, dev_set_attr },
	{ 0x80404f05, OUT, dev_get_attr },
	{ 0x40044f06, IN, dev_set_fps },
	{ 0x80044f07, OUT, dev_get_fps },
	{ 0x40044f08, IN, dev_set_vtth },
	{ 0x80044f09, OUT, dev_get_vtth },
	{ 0x4f0a, 0, not_supported },
	{ 0x4f0b, 0, not_supported },
	{ 0x40084f0c, IN, wbc_set_source },
	{ 0x80084f0d, OUT, wbc_get_source },
	{ 0x4f0e, 0, wbc_enable },
	{ 0x4f0f, 0, wbc_disable },
	{ 0x40104f10, IN, wbc_set_attr },
	{ 0x80104f11, OUT, wbc_get_attr },
	{ 0x40044f12, IN, wbc_set_mode },
	{ 0x80044f13, OUT, wbc_get_mode },
	{ 0x40044f14, IN, wbc_set_depth },
	{ 0x80044f15, OUT, wbc_get_depth },
	{ 0xc0984f16, IN | OUT, wbc_get_frame, wbc_put_frame },
	{ 0x40904f17, IN, wbc_put_frame },
	{ 0x4f18, 0, layer_enable },
	{ 0x4f19, 0, layer_disable },
	{ 0x40284f1a, IN, layer_set_attr },
	{ 0x80284f1b, OUT, layer_get_attr },
	{ 0x40044f1c, IN, layer_set_compress },
	{ 0x80044f1d, OUT, layer_get_compress },
	{ 0x4f1e, 0, do_nothing },
	{ 0x4f1f, 0, do_nothing },
	{ 0x40044f20, IN, layer_set_priority },
	{ 0x80044f21, OUT, layer_get_priority },
	{ 0x40144f22, IN, layer_set_csc },
	{ 0x80144f23, OUT, layer_get_csc },
	{ 0x40044f24, IN, layer_set_depth },
	{ 0x80044f25, OUT, layer_get_depth },
	{ 0x40044f26, IN, layer_set_toleration },
	{ 0x80044f27, OUT, layer_get_toleration },
	{ 0xc0984f28, IN | OUT, layer_get_frame, layer_put_frame },
	{ 0x40904f29, IN, layer_put_frame },
	{ 0x40044f2a, IN, layer_set_part },
	{ 0x80044f2b, OUT, layer_get_part },
	{ 0x4f2c, 0, layer_begin },
	{ 0x4f2d, 0, layer_end },
	{ 0x4f30, 0, chn_enable },
	{ 0x4f31, 0, chn_disable },
	{ 0x40184f32, IN, chn_set_attr },
	{ 0x80184f33, OUT, chn_get_attr },
	{ 0x40184f34, IN, chn_set_param },
	{ 0x80184f35, OUT, chn_get_param },
	{ 0x40084f36, IN, chn_set_pos },
	{ 0x80084f37, OUT, chn_get_pos },
	{ 0x40044f38, 0, not_supported },
	{ 0x80044f39, 0, not_supported },
	{ 0x40984f3a, IN, chn_send },
	{ 0xc0984f3b, IN | OUT, chn_get_frame, chn_put_frame },
	{ 0x40904f3c, IN, chn_put_frame },
	{ 0x80044f3d, OUT, chn_get_fps },
	{ 0x40044f3e, IN, chn_set_fps },
	{ 0x4f3f, 0, chn_pause },
	{ 0x4f40, 0, chn_resume },
	{ 0x4f41, 0, chn_step },
	{ 0x4f42, 0, chn_refresh },
	{ 0x40144f43, IN, chn_set_zoom },
	{ 0x80144f44, OUT, chn_get_zoom },
	{ 0x4f45, 0, chn_show },
	{ 0x4f46, 0, chn_hide },
	{ 0x80084f47, OUT, chn_get_pts },
	{ 0x80104f48, OUT, chn_query },
	{ 0x40044f49, IN, chn_clear },
	{ 0x40184f4a, IN, chn_set_border },
	{ 0x80184f4b, OUT, chn_get_border },
	{ 0x40044f50, IN, chn_set_threshold },
	{ 0x80044f51, OUT, chn_get_threshold },
	{ 0xc5084f52, 0, not_supported },
	{ 0x40104f53, 0, not_supported },
	{ 0x80104f54, 0, not_supported },
	{ 0x4f55, 0, not_supported },
	{ 0x4f56, 0, not_supported },
	{ 0x40044f57, 0, not_supported },
	{ 0x80044f58, 0, not_supported },
	{ 0x40044f59, 0, not_supported },
	{ 0x40044f5a, 0, not_supported },
	{ 0x4f5b, 0, not_supported },
	{ 0x4f5c, 0, not_supported },
	{ 0x40044f5d, IN, gfx_bind },
	{ 0x40044f5e, IN, gfx_disable },
	{ 0x40144f5f, IN, gfx_set_csc },
	{ 0x80144f60, OUT, gfx_get_csc },
	{ 0x401c4f61, IN, vga_set },
	{ 0x801c4f62, OUT, vga_get },
	{ 0x40144f63, IN, hdmi_set },
	{ 0x80144f64, OUT, hdmi_get },
	{ 0xc0084f65, IN | OUT, dev_plug_status },
	{ 0x80104f66, IN, chn_set_cm },
	{ 0x40104f67, OUT, chn_get_cm },
	{ 0x4f68, 0, gfx_enable },
	{ 0x4f69, 0, gfx_disable },
	{ 0x40084f6a, IN, gfx_set_pos },
	{ 0x400c4f6b, IN, gfx_set_alpha },
	{ 0x4f6c, 0, gfx_show },
	{ 0x4f6d, 0, gfx_hide },
	{ 0x40984f6e, IN, gfx_update },
	{ 0x40084f6f, IN, gfx_set_size },
	{ 0x40044f70, IN, hdmi_set_audio },
	{ 0x80044f71, OUT, hdmi_get_audio },
	{ 0xc0984f72, IN | OUT, gfx_get_frame, gfx_put_frame },
	{ 0x40904f73, IN, gfx_put_frame },
	{ 0x40044f76, IN, chn_fill },
	{ 0xc0984f77, IN | OUT, chn_get_buffer, chn_put_buffer },
	{ 0x40904f78, IN, chn_put_buffer },
	{ 0xc0104f79, IN, dev_test },
	{ 0x4f7a, 0, hdmi_enable },
	{ 0x4f7b, 0, hdmi_disable },
	{ 0x801c4f7c, IN, y2r_set },
	{ 0x401c4f7d, OUT, y2r_get },
	{ 0x42084f7e, OUT, hdmi_edid },
	{ 0x800c4f7f, IN, hdmi_set_pol },
	{ 0x800c4f80, OUT, hdmi_get_pol },
	{ 0xc0084ffe, IN, do_nothing },
};

static long vo_ioctl(struct file *file, unsigned int cmd, unsigned long uarg)
{
	struct vo_file *f = file->private_data;
	void __user *user = (void __user *)uarg;
	const struct vo_ioctl *io = NULL;
	union {
		u8 bytes[sizeof(struct vo_edid)];
		u64 align;
	} arg;
	u32 size = _IOC_SIZE(cmd), i;
	s32 ret;

	static_assert(sizeof(arg) >= 0x208);
	for (i = 0; i < ARRAY_SIZE(vo_ioctls) && !io; i++)
		if (vo_ioctls[i].cmd == cmd)
			io = &vo_ioctls[i];
	if (!io)
		return VO_ERR(NOT_PERM);
	if (io->copy && !user)
		return VO_ERR(NULL);

	memset(&arg, 0, io->copy ? size : 0);
	if (io->copy & IN && copy_from_user(&arg, user, size))
		return VO_ERR(PARAM);
	ret = io->fn(f, &arg);
	if (!ret && io->copy & OUT && copy_to_user(user, &arg, size)) {
		if (io->undo)
			io->undo(f, &arg);
		return VO_ERR(PARAM);
	}
	return ret;
}

static int vo_open(struct inode *inode, struct file *file)
{
	file->private_data = kzalloc_obj(struct vo_file);
	return file->private_data ? 0 : -ENOMEM;
}

/* Switch off whatever this file has enabled, or everything */
static void vo_all_off(const void *owner)
{
	u32 l, i;

	if (!owner || READ_ONCE(vo_wbc.owner) == owner)
		vo_wbc_onoff(false, NULL);
	for (i = 0; i < VO_GFXS; i++)
		if (!owner || READ_ONCE(vo_gfxs[i].owner) == owner)
			vo_gfx_onoff(i, false, NULL);
	for (l = 0; l < VO_LAYERS; l++) {
		for (i = 0; i < VO_CHNS; i++)
			if (!owner || READ_ONCE(vo_layers[l].chn[i].owner) == owner)
				vo_chn_off(l, i);
		if (!owner || READ_ONCE(vo_layers[l].owner) == owner)
			vo_layer_off(l);
	}
	for (i = 0; i < VO_DEVS; i++)
		if (!owner || READ_ONCE(vo_devs[i].owner) == owner)
			vo_dev_off(i);
}

static int vo_release(struct inode *inode, struct file *file)
{
	vo_all_off(file->private_data);
	kfree(file->private_data);
	return 0;
}

static const struct file_operations vo_fops = {
	.owner		= THIS_MODULE,
	.open		= vo_open,
	.release	= vo_release,
	.unlocked_ioctl	= vo_ioctl,
};

static struct fymedia_device vo_device = {
	.minor		= FY_ID_VOU,
	.devfs_name	= "vo",
	.owner		= THIS_MODULE,
	.fops		= &vo_fops,
};

/* ---- the MPP ---- */

static int vo_mod_init(void *data)
{
	return 0;
}

/* The buffer pools go next, so nothing may stay on the screen */
static void vo_mod_exit(void)
{
	vo_all_off(NULL);
}

static u32 vo_mod_ver(void)
{
	return FY_VERSION_MAGIC;
}

static int ex_canvas_get(u32 user, u32 layer, u32 chn, struct video_frame_info *f, s32 ms)
{
	return vo_canvas_get(user, layer, chn, f, ms);
}

static int ex_canvas_put(u32 user, u32 layer, u32 chn, const struct video_frame_info *f)
{
	return vo_canvas_put(user, layer, chn, f);
}

/* The frame buffer driver's calls name device and graphics layer */
static s32 ex_gfx(u32 dev, u32 gfx)
{
	if (dev >= VO_DEVS)
		return VO_ERR(DEVID);
	return gfx < VO_GFXS && (gfx & 1) == dev ? 0 : VO_ERR(LAYERID);
}

static int ex_gfx_enable(u32 dev, u32 gfx, u32 on)
{
	return ex_gfx(dev, gfx) ?: vo_gfx_onoff(gfx, on == 1, &vo_device);
}

static int ex_gfx_show(u32 dev, u32 gfx, u32 on)
{
	return ex_gfx(dev, gfx) ?: vo_gfx_show(gfx, on == 1);
}

static int ex_gfx_pos(u32 dev, u32 gfx, const struct vo_point *p)
{
	return p ? ex_gfx(dev, gfx) ?: vo_gfx_set_pos(gfx, p) : VO_ERR(NULL);
}

static int ex_gfx_alpha(u32 dev, u32 gfx, const struct vo_gfx_alpha *a)
{
	return a ? ex_gfx(dev, gfx) ?: vo_gfx_set_alpha(gfx, a) : VO_ERR(NULL);
}

static int ex_gfx_update(u32 dev, u32 gfx, const struct video_frame_info *f, s32 ms)
{
	return f ? ex_gfx(dev, gfx) ?: vo_gfx_update(gfx, f, ms) : VO_ERR(NULL);
}

static int ex_gfx_size(u32 dev, u32 gfx, const struct vo_size *s)
{
	return s ? ex_gfx(dev, gfx) ?: vo_gfx_set_size(gfx, s) : VO_ERR(NULL);
}

/* 1 if device 1 shows 720x480 */
static int ex_gfx_check(u32 dev, u32 gfx, u32 *ntsc)
{
	if (dev >= VO_DEVS)
		return VO_ERR(DEVID);
	if (ntsc)
		*ntsc = dev && vo_devs[dev].out.width == 720 &&
			vo_devs[dev].out.height == 480;
	return 0;
}

/* What CMPI_GetModuleFuncById(FY_ID_VOU) points to; vppu and fb know the order */
static struct vo_export_funcs {
	int (*get_frame_timeout)(u32 user, u32 layer, u32 chn,
				 struct video_frame_info *v, s32 ms);
	int (*get_frame)(u32 user, u32 layer, u32 chn, struct video_frame_info *v, s32 ms);
	int (*put_frame)(u32 user, u32 layer, u32 chn, const struct video_frame_info *v);
	int (*gfx_enable)(u32 dev, u32 gfx, u32 on);
	int (*gfx_show)(u32 dev, u32 gfx, u32 on);
	int (*gfx_pos)(u32 dev, u32 gfx, const struct vo_point *p);
	int (*gfx_alpha)(u32 dev, u32 gfx, const struct vo_gfx_alpha *a);
	int (*gfx_update)(u32 dev, u32 gfx, const struct video_frame_info *v, s32 ms);
	int (*gfx_size)(u32 dev, u32 gfx, const struct vo_size *size);
	int (*gfx_check)(u32 dev, u32 gfx, u32 *ntsc);
} vo_funcs = {
	ex_canvas_get, ex_canvas_get, ex_canvas_put, ex_gfx_enable, ex_gfx_show,
	ex_gfx_pos, ex_gfx_alpha, ex_gfx_update, ex_gfx_size, ex_gfx_check,
};

static struct umap_module vo_module = {
	.owner		= THIS_MODULE,
	.name		= "vo",
	.id		= FY_ID_VOU,
	.init		= vo_mod_init,
	.exit		= vo_mod_exit,
	.ver_checker	= vo_mod_ver,
	.export_funcs	= &vo_funcs,
};

static void wbc_get_format(u32 dev, u32 chn, u32 *type, void *format)
{
	u32 *p = format;

	if (dev)
		return;
	*type = 4;
	p[0] = READ_ONCE(vo_wbc.enabled) ? vo_wbc.attr.size.w : 0;
	p[1] = READ_ONCE(vo_wbc.enabled) ? vo_wbc.attr.size.h : 0;
	p[3] = vo_wbc.attr.pixfmt;
	p[4] = p[5] = 0;
}

static const struct bind_sender_info vo_sender = {
	.mod		= FY_ID_VOU,
	.max_dev	= 2,
	.max_chn	= 4,
	.get_format	= wbc_get_format,
};

static const struct bind_receiver_info vo_receiver = {
	.mod		= FY_ID_VOU,
	.max_dev	= 4,
	.max_chn	= VO_CHNS,
	.send		= vo_receive,
};

int vo_mpp_init(struct platform_device *pdev)
{
	int ret = vo_disp_init(pdev);

	if (ret)
		return ret;
	ret = -EBUSY;
	if (vo_umap_init())
		goto err_disp;
	if (CMPI_RegisterModule(&vo_module))
		goto err_umap;
	if (SYS_BIND_RegisterSender(&vo_sender))
		goto err_module;
	if (SYS_BIND_RegisterReceiver(&vo_receiver))
		goto err_sender;
	if (CMPI_RegisterDevice(&vo_device))
		goto err_receiver;
	return 0;

err_receiver:
	SYS_BIND_UnRegisterReceiver(FY_ID_VOU);
err_sender:
	SYS_BIND_UnRegisterSender(FY_ID_VOU);
err_module:
	CMPI_UnRegisterModule(FY_ID_VOU);
err_umap:
	vo_umap_exit();
err_disp:
	vo_disp_exit();
	return ret;
}

void vo_mpp_exit(void)
{
	CMPI_UnRegisterDevice(&vo_device);
	SYS_BIND_UnRegisterReceiver(FY_ID_VOU);
	SYS_BIND_UnRegisterSender(FY_ID_VOU);
	CMPI_UnRegisterModule(FY_ID_VOU);
	vo_umap_exit();
	vo_disp_exit();
}
