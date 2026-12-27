// SPDX-License-Identifier: GPL-2.0
/*
 * Devices (the two input ports), channels, and their settings.
 *
 * A channel's settings go to the LLD when they are made, and again when the
 * channel starts: closing a port sets the LLD's back to the defaults.
 */
#include <linux/math64.h>
#include <linux/slab.h>

#include "viu_mpp.h"

#define VIU_MIN_SIZE		0x20
#define VIU_ADMODE_TEST		9000	/* from here on there is no AD to set up */
#define AD_NONE			0

/* One change of the configuration at a time; taken before a channel's lock */
DEFINE_MUTEX(viu_mutex);
struct viu_dev viu_devs[VIU_MAX_DEV];
struct viu_chn viu_chns[VIU_DEV_CNT][VIU_MAX_CHN];

static u32 bound_phys[VIU_MAX_CHN];	/* written under viu_mutex */
static u32 ec_level;			/* 0: no compression, 1 to 3: 128, 160, 192 bytes */
static u32 detect_err_frame;
static LIST_HEAD(old_cvbs);		/* buffers of stopped channels, still in use */
static u32 lld_buf, lld_buf_size;	/* what the LLD writes to when it has no buffer */
static bool ready;

/* ---- numbers and sizes ---- */

bool viu_ready(void)
{
	return READ_ONCE(ready);
}

int viu_chn2phys(u32 chn)
{
	return chn < VIU_MAX_CHN ? READ_ONCE(bound_phys[chn]) : -1;
}

int viu_phys2chn(u32 phys)
{
	u32 i;

	for (i = 0; i < VIU_MAX_CHN; i++)
		if (READ_ONCE(bound_phys[i]) == phys)
			return i;
	return -1;
}

static struct viu_chn *get_chn(u32 chn, u32 opt)
{
	int phys = viu_chn2phys(chn);

	lockdep_assert_held(&viu_mutex);
	if (phys < 0) {
		viu_log(ERR, "no channel %u", chn);
		return NULL;
	}
	return &viu_chns[opt][phys];
}

static struct viu_chn *other_chn(const struct viu_chn *c)
{
	return &viu_chns[!c->opt][c->phys];
}

u32 viu_ec_mode(void)
{
	/* COMPRESS_MODE_E: 5, 6, 7 */
	return ec_level ? ec_level + 4 : 0;
}

/* The hardware can only drop pixels, one of 2, 4, 8 or 16 */
static u32 hor_scale(const struct viu_chn_attr *a)
{
	u32 r = a->w / a->dst_w;

	return r == 2 || r == 4 || r == 8 || r == 16 ? r : 1;
}

/* This many pixels it writes for a line, whatever dst_w is */
u32 viu_out_width(const struct viu_chn_attr *a)
{
	return a->w / hor_scale(a);
}

/* Lines are this long in memory; an interlaced picture's h is one field's */
void viu_align_size(const struct viu_chn_attr *a, u32 *w, u32 *h)
{
	/* The LLD aligns the mirrored lines of a field to 128 bytes */
	bool narrow = a->progressive ? a->pixel_format == PIXEL_FORMAT_YUV_SEMIPLANAR_420 :
				       a->mirror != 1;

	*w = ALIGN(a->dst_w, narrow ? 4 : 128);
	*h = ALIGN(a->dst_h, 4);
	/* 704 pixels of a D1 line: all 720 are written, and there is room */
	if (*w == 704 && viu_out_width(a) == 720)
		*w = 720;
}

static u64 plain_size(u64 w, u64 h, u32 pixel_format)
{
	/* Room for 720 pixels, the other width of a D1 line */
	w = w == 704 ? 720 : ALIGN(w, 4);
	h = ALIGN(h, 4);
	switch (pixel_format) {
	case PIXEL_FORMAT_YUV_SEMIPLANAR_422:
		return w * h * 2;
	case PIXEL_FORMAT_YUV_SEMIPLANAR_420:
		return w * h * 3 / 2;
	default:
		viu_log(ERR, "pixel format %u is not supported", pixel_format);
		return U64_MAX;
	}
}

/* Of the whole picture. w and h are up to 65535: 32 bits are not enough. */
static u64 picture_size(const struct viu_chn_attr *a, u32 w, u32 h)
{
	static const u32 part[] = { 0x100, 0x80, 0xa0, 0xc0 };
	u64 size = plain_size(w, h, a->pixel_format);

	if (size == U64_MAX)
		return size;
	if (!a->progressive)
		return size * 2;
	return size * part[ec_level] >> 8;
}

u32 viu_vb_size(const struct viu_chn_attr *a, u32 w, u32 h)
{
	return min_t(u64, picture_size(a, w, h), U32_MAX);
}

/*
 * What the hardware writes has to fit into a video buffer, and into the one
 * buffer that the LLD uses when it has none.
 */
static int check_size(const struct viu_chn *c, const struct viu_chn_attr *a)
{
	u32 out_h = a->h == a->dst_h * 2 ? a->h / 2 : a->h;
	u32 w, h;

	viu_align_size(a, &w, &h);
	if (picture_size(a, a->dst_w, a->dst_h) > lld_buf_size ||
	    (ec_level && a->progressive && picture_size(a, w, h) > lld_buf_size)) {
		viu_log(ERR, "[%u:%c] %ux%u needs %u bytes, buff_size is %u", c->phys,
			viu_chn_char(c), a->dst_w, a->dst_h, viu_vb_size(a, w, h), lld_buf_size);
		return VIU_ERR(NOMEM);
	}
	/* The hardware's fields have 16 bits */
	if (max3(a->x, a->y, max(a->sensor_w, a->sensor_h)) > U16_MAX ||
	    max3(a->w, a->h, max(a->dst_w, a->dst_h)) > U16_MAX ||
	    viu_out_width(a) > w || out_h > h) {
		viu_log(ERR, "[%u:%c] %ux%u cannot be scaled to %ux%u", c->phys, viu_chn_char(c),
			a->w, a->h, a->dst_w, a->dst_h);
		return VIU_ERR(INVALID_PARA);
	}
	return 0;
}

/* ---- settings for the LLD ---- */

static int set_rates(const struct viu_chn *c, const struct viu_chn_attr *a)
{
	viu_lld_chn_frmrate rate = {
		.opt = c->opt,
		.en_bitmap = BIT(c->phys),
		.framerate = a->src_rate,
	};
	int ret = viu_cmd(VIU_CMD_SET_CHN_SCR_FRMRATE, &rate);

	rate.framerate = a->dst_rate;
	return ret ?: viu_cmd(VIU_CMD_SET_CHN_DST_FRMRATE, &rate);
}

static int set_sensor(const struct viu_chn *c, const struct viu_chn_attr *a)
{
	viu_lld_sensor_info s = {
		.chn_bitmap = BIT(c->phys),
		.sensor_size = { .w = a->sensor_w, .h = a->sensor_h },
		.sensor_fps = a->src_rate == 25 ? PAL_25 : NTSC_30,
		.field_sensor_flag = !a->progressive,
		.half_mode_en = a->w == 960 && a->h == 1080 && a->sensor_w == 1920,
	};

	switch (a->data_seq) {
	case 0:
		s.sensor_fmt = INPUT_FMT_UYVY;
		break;
	case 2:
		s.sensor_fmt = INPUT_FMT_YUYV;
		break;
	case 4:
		s.sensor_fmt = INPUT_FMT_YONLY;
		break;
	default:
		viu_log(ERR, "data sequence %u is not supported", a->data_seq);
		return VIU_ERR(NOT_SUPPORT);
	}
	if (a->src_rate != 25 && a->src_rate != 30)
		viu_log(WARN, "frame rate %d is taken for 30", a->src_rate);
	return viu_cmd(VIU_CMD_SET_CFGDATA_SENSOR_INFO, &s);
}

static int set_scale(const struct viu_chn *c, const struct viu_chn_attr *a)
{
	u32 r = hor_scale(a);
	viu_lld_chn_en_cfg hsd = {
		.opt = c->opt,
		.en_bitmap = BIT(c->phys),
		.append_value = min(r, 4),
	};
	viu_lld_chn_ds_en ds = {
		.opt = c->opt,
		.en_bitmap = BIT(c->phys),
		.ch_downsubsample = r == 16,
	};
	viu_lld_chn_en_cfg vds = { .opt = c->opt, .en_bitmap = BIT(c->phys) };
	int ret;

	ret = viu_cmd(r > 1 ? VIU_CMD_SET_CHN_HSD_EN : VIU_CMD_SET_CHN_HSD_DISABLE, &hsd);
	if (!ret)
		ret = viu_cmd(r > 4 ? VIU_CMD_SET_CHN_DS_EN : VIU_CMD_SET_CHN_DS_DISABLE, &ds);
	if (!ret)
		ret = viu_cmd(a->h == a->dst_h * 2 ? VIU_CMD_SET_CHN_VDS_EN :
						     VIU_CMD_SET_CHN_VDS_DISABLE, &vds);
	return ret;
}

static int apply_attr(const struct viu_chn *c, const struct viu_chn_attr *a)
{
	viu_lld_chn_crop_en crop = {
		.opt = c->opt,
		.en_bitmap = BIT(c->phys),
		.crop_roi = { .start_x = a->x, .start_y = a->y, .w = a->w, .h = a->h },
	};
	viu_lld_chn_outfmt fmt = {
		.opt = c->opt,
		.en_bitmap = BIT(c->phys),
		.outfmt = a->pixel_format == PIXEL_FORMAT_YUV_SEMIPLANAR_420 ?
			T_VIU_OUT_YUV420 : T_VIU_OUT_YUV422,
	};
	viu_lld_chn_en_cfg turn = { .opt = c->opt, .en_bitmap = BIT(c->phys) };
	int ret = 0;

	if (c->opt == VIU_LLD_OPT_MASTER)
		ret = set_sensor(c, a);
	if (!ret)
		ret = viu_cmd(VIU_CMD_SET_CHN_CROP_EN, &crop);
	if (!ret)
		ret = viu_cmd(VIU_CMD_SET_CHN_OUT_FMT, &fmt);
	if (!ret && a->src_rate > 0)
		ret = set_rates(c, a);
	if (!ret)
		ret = set_scale(c, a);
	if (!ret)
		ret = viu_cmd(a->mirror == 1 ? VIU_CMD_SET_CHN_MIRROR_EN :
					       VIU_CMD_SET_CHN_MIRROR_DISABLE, &turn);
	if (!ret)
		ret = viu_cmd(a->progressive && a->flip == 1 ? VIU_CMD_SET_CHN_FLIP_EN :
							       VIU_CMD_SET_CHN_FLIP_DISABLE, &turn);
	return ret;
}

static int apply_ec(void)
{
	viu_lld_cmp_info cmp = {
		.cmp_en = ec_level > 0,
		.cmp_type = ec_level ? ec_level - 1 : T_1DCMP_128BYTE,
	};
	int ret;

	cmp.opt = VIU_LLD_OPT_MASTER;
	ret = viu_cmd(VIU_CMD_SET_CFGDATA_CMP_INFO, &cmp);
	cmp.opt = VIU_LLD_OPT_SLAVE;
	return ret ?: viu_cmd(VIU_CMD_SET_CFGDATA_CMP_INFO, &cmp);
}

static int apply_port(u32 dev)
{
	const struct viu_dev_attr *a = &viu_devs[dev].attr;
	viu_lld_port_info port = {
		.port_id = dev,
		.reverseData = a->reverse,
		.bt_info = a->intf == VIU_BT656 ? BT656 :
			   a->intf == VIU_BT1120_STANDARD ? BT1120_16BITMODE : BT1120_INTERLEAVE,
		.edge_mode = a->clk_edge == 2 ? CLK_EDGE_DOUBLE : CLK_EDGE_SINGLE,
		.port_outtype = a->mux,
	};

	return viu_cmd(VIU_CMD_SET_CFGDATA_PORT_INFO, &port);
}

/* ---- buffers of interlaced channels ---- */

static void put_blk(u32 blk)
{
	if (blk != VB_INVALID)
		VB_UserSub(VB_Handle2PoolId(blk), VB_Handle2Phys(blk), VIU_VB_UID);
}

static void free_cvbs(struct viu_cvbs *p)
{
	VB_DestroyPool(p->pool);
	put_blk(p->blk[0]);
	put_blk(p->blk[1]);
	kfree(p);
}

/* The buffers go back to the common pool when nobody has a part of them */
static void free_old_cvbs(bool force)
{
	struct viu_cvbs *p, *n;
	u32 busy;

	list_for_each_entry_safe(p, n, &old_cvbs, list) {
		if (!force && !VB_InquirePoolBusyBlkCnt(p->pool, &busy) && busy)
			continue;
		list_del(&p->list);
		free_cvbs(p);
	}
}

static void retire_cvbs(struct viu_chn *c)
{
	if (c->cvbs) {
		viu_queue_drain(&c->queue);
		list_add(&c->cvbs->list, &old_cvbs);
		c->cvbs = NULL;
	}
	free_old_cvbs(false);
}

/*
 * Without private pools, an interlaced channel takes two buffers of double
 * size and makes four of them. It is no error if there are none.
 */
static void make_cvbs(struct viu_chn *c)
{
	u32 size, phys, i;
	struct viu_cvbs *p;

	lockdep_assert_held(&viu_mutex);
	free_old_cvbs(false);
	if (vi_vb_source == 2 || c->attr.progressive || c->cvbs)
		return;
	p = kzalloc_obj(*p);
	if (!p)
		return;
	viu_align_size(&c->attr, &size, &phys);
	size = viu_vb_size(&c->attr, size, phys);

	p->pool = VB_INVALID;
	p->blk[0] = VB_GetBlkBySize(size * 2, VIU_VB_UID, NULL);
	p->blk[1] = p->blk[0] == VB_INVALID ? VB_INVALID :
		    VB_GetBlkBySize(size * 2, VIU_VB_UID, NULL);
	if (p->blk[1] == VB_INVALID ||
	    VB_CreatePoolExt2(&p->pool, 4, 0, 0)) {
		viu_log(INFO, "[%u:%c] no double buffers of %u bytes",
			c->phys, viu_chn_char(c), size);
		put_blk(p->blk[0]);
		put_blk(p->blk[1]);
		kfree(p);
		return;
	}
	for (i = 0; i < 4; i++) {
		phys = VB_Handle2Phys(p->blk[i / 2]);
		VB_AddBlkToPoolExt2(p->pool, phys + i % 2 * size, NULL, size, VIU_VB_UID);
	}
	c->cvbs = p;
}

/* ---- starting and stopping ---- */

/* Back to the defaults. The LLD has stopped the channel. */
static void reset_chn(struct viu_chn *c)
{
	spin_lock_bh(&c->lock);
	viu_empty_slots(c);
	c->configured = false;
	c->userpic = false;
	c->irq_off = false;
	c->skip_mode = 0;
	c->vb_cnt = VIU_SLOTS;
	c->pool[0] = VB_INVALID;
	c->pool[1] = VB_INVALID;
	spin_unlock_bh(&c->lock);

	retire_cvbs(c);
}

static void set_enabled(struct viu_chn *c, bool on)
{
	spin_lock_bh(&c->lock);
	c->enabled = on;
	if (on) {
		c->irq_off = false;
		viu_fill_slots(c, true);
		viu_reset_stats(c);
	}
	spin_unlock_bh(&c->lock);
}

/* This gives all buffers back, through the callback */
static void stream_off(const struct viu_chn *master, const struct viu_chn *slave)
{
	viu_lld_stream_info off = {
		.master_chnopt_bitmap = master ? BIT(master->phys) : 0,
		.slave_chnopt_bitmap = slave ? BIT(slave->phys) : 0,
	};

	viu_cmd(VIU_CMD_SET_STREAM_OFF, &off);
}

static void stop_chn(struct viu_chn *master)
{
	struct viu_chn *slave = other_chn(master);

	if (!master->enabled)
		return;
	set_enabled(master, false);
	set_enabled(slave, false);
	stream_off(master, slave);
	reset_chn(master);
	reset_chn(slave);
}

int viu_enable_chn(u32 chn)
{
	struct viu_chn *master = get_chn(chn, VIU_LLD_OPT_MASTER), *slave;
	viu_lld_stream_info on = {};
	int ret;

	if (!master)
		return VIU_ERR(INVALID_CHNID);
	if (master->enabled) {
		viu_log(WARN, "channel %u is enabled already", chn);
		return 0;
	}
	if (!master->configured) {
		viu_log(ERR, "channel %u has no attributes", chn);
		return VIU_ERR(NOTCONFIG);
	}
	slave = other_chn(master);
	if (!slave->configured)
		slave = NULL;

	/* The compression can be another one since they were set */
	ret = check_size(master, &master->attr);
	if (!ret && slave)
		ret = check_size(slave, &slave->attr);
	if (!ret && ec_level && (master->attr.pixel_format != PIXEL_FORMAT_YUV_SEMIPLANAR_422 ||
				 (slave && slave->attr.pixel_format != PIXEL_FORMAT_YUV_SEMIPLANAR_422)))
		ret = VIU_ERR(INVALID_PARA);
	if (!ret)
		ret = apply_ec();
	if (!ret)
		ret = apply_attr(master, &master->attr);
	if (!ret && slave)
		ret = apply_attr(slave, &slave->attr);
	if (ret) {
		viu_log(ERR, "channel %u cannot be set up: 0x%x", chn, ret);
		return ret;
	}

	make_cvbs(master);
	set_enabled(master, true);
	on.master_chnopt_bitmap = BIT(master->phys);
	if (slave) {
		make_cvbs(slave);
		set_enabled(slave, true);
		on.slave_chnopt_bitmap = BIT(slave->phys);
	}
	ret = viu_cmd(VIU_CMD_SET_STREAM_ON, &on);
	if (ret) {
		viu_log(ERR, "channel %u does not start: %d", chn, ret);
		stop_chn(master);
		return VIU_ERR(BUSY);
	}
	return 0;
}

int viu_disable_chn(u32 chn)
{
	struct viu_chn *master = get_chn(chn, VIU_LLD_OPT_MASTER);

	if (!master)
		return VIU_ERR(INVALID_CHNID);
	stop_chn(master);
	return 0;
}

int viu_clear_minor(u32 chn)
{
	struct viu_chn *slave = get_chn(chn, VIU_LLD_OPT_SLAVE);
	bool was;

	if (!slave)
		return VIU_ERR(INVALID_CHNID);
	was = slave->enabled;
	set_enabled(slave, false);
	if (was)
		stream_off(NULL, slave);

	spin_lock_bh(&slave->lock);
	viu_empty_slots(slave);
	slave->configured = false;
	spin_unlock_bh(&slave->lock);
	retire_cvbs(slave);
	return 0;
}

/* ---- devices ---- */

int viu_enable_dev(u32 dev)
{
	struct viu_dev *d;
	u8 ad = AD_NONE;
	int port = dev;

	if (dev >= VIU_MAX_DEV)
		return VIU_ERR(INVALID_DEVID);
	d = &viu_devs[dev];
	if (!d->enabled && admode < VIU_ADMODE_TEST) {
		if (admode >= 2800 && admode < 2900)
			ad = AD_TP2828;
		else if (admode == 6124)
			ad = AD_NEXTCHIP;
		if (ad != AD_NONE)
			viu_cmd(VIU_CMD_SET_CFGDATA_VIU_CTL_AD, &ad);
		if (d->configured)
			apply_port(dev);
		viu_cmd(VIU_CMD_SET_CFGDATA_PORT_OPEN, &port);
		d->port_open = true;
	}
	d->enabled = true;
	return 0;
}

int viu_disable_dev(u32 dev)
{
	struct viu_dev *d;
	int i, port = dev;

	if (dev >= VIU_MAX_DEV)
		return VIU_ERR(INVALID_DEVID);
	d = &viu_devs[dev];
	for (i = dev * VIU_MAX_WAY; i < (dev + 1) * VIU_MAX_WAY; i++) {
		viu_disable_chn(i);
		/* Closing the port stops its inputs, whichever channel they are */
		stop_chn(&viu_chns[VIU_LLD_OPT_MASTER][i]);
	}
	if (d->port_open)
		viu_cmd(VIU_CMD_SET_CFGDATA_PORT_CLOSE, &port);
	d->port_open = false;
	d->enabled = false;
	return 0;
}

int viu_set_dev_attr(u32 dev, const struct viu_dev_attr *a)
{
	if (dev >= VIU_MAX_DEV)
		return VIU_ERR(INVALID_DEVID);
	if (a->intf != VIU_BT656 && a->intf != VIU_BT1120_STANDARD &&
	    a->intf != VIU_BT1120_INTERLEAVED) {
		viu_log(ERR, "interface mode %u is not supported", a->intf);
		return VIU_ERR(NOT_SUPPORT);
	}
	if (a->mux > 2 || a->clk_edge > 2) {
		viu_log(ERR, "work mode %u or clock edge %u is not supported", a->mux, a->clk_edge);
		return VIU_ERR(NOT_SUPPORT);
	}
	viu_devs[dev].attr = *a;
	viu_devs[dev].configured = true;
	return apply_port(dev);
}

int viu_get_dev_attr(u32 dev, struct viu_dev_attr *a)
{
	if (dev >= VIU_MAX_DEV)
		return VIU_ERR(INVALID_DEVID);
	if (!viu_devs[dev].configured)
		return VIU_ERR(NOTCONFIG);
	*a = viu_devs[dev].attr;
	return 0;
}

int viu_set_delay(u32 dev, u32 delay)
{
	viu_lld_port_delay d = { .port_id = dev, .delay = delay };

	return dev < VIU_MAX_DEV ? viu_cmd(VIU_CMD_SET_PORT_DELAY, &d) : VIU_ERR(INVALID_DEVID);
}

int viu_get_delay(u32 dev, u32 *delay)
{
	viu_lld_port_delay d = { .port_id = dev };
	int ret;

	if (dev >= VIU_MAX_DEV)
		return VIU_ERR(INVALID_DEVID);
	ret = viu_cmd(VIU_CMD_GET_PORT_DELAY, &d);
	*delay = d.delay;
	return ret;
}

/* ---- which input a channel takes ---- */

int viu_bind_chn(u32 chn, const struct viu_bind *b)
{
	struct viu_chn *c = get_chn(chn, VIU_LLD_OPT_MASTER);
	u32 phys;

	if (!c)
		return VIU_ERR(INVALID_CHNID);
	if (b->dev >= VIU_MAX_DEV)
		return VIU_ERR(INVALID_DEVID);
	if (b->way >= VIU_MAX_WAY)
		return VIU_ERR(INVALID_CHNID);
	if (!viu_devs[b->dev].configured) {
		viu_log(ERR, "device %u has no attributes", b->dev);
		return VIU_ERR(NOTCONFIG);
	}
	phys = b->dev * VIU_MAX_WAY + b->way;
	if (c->enabled || viu_chns[VIU_LLD_OPT_MASTER][phys].enabled) {
		viu_log(ERR, "channel %u or input %u is enabled", chn, phys);
		return VIU_ERR(NOTDISABLE);
	}
	WRITE_ONCE(bound_phys[chn], phys);
	/* As in viu.ko: a second binding is made, and this is returned */
	return c->phys == chn ? 0 : VIU_ERR(BINDED);
}

int viu_unbind_chn(u32 chn)
{
	struct viu_chn *c = get_chn(chn, VIU_LLD_OPT_MASTER);

	if (!c)
		return VIU_ERR(INVALID_CHNID);
	if (c->enabled && c->phys != chn)
		return VIU_ERR(NOTDISABLE);
	WRITE_ONCE(bound_phys[chn], chn);
	return 0;
}

int viu_get_chn_bind(u32 chn, struct viu_bind *b)
{
	struct viu_chn *c = get_chn(chn, VIU_LLD_OPT_MASTER);

	if (!c)
		return VIU_ERR(INVALID_CHNID);
	b->dev = c->phys / VIU_MAX_WAY;
	b->way = c->phys % VIU_MAX_WAY;
	return 0;
}

/* ---- channel attributes ---- */

static bool attr_ok(const struct viu_chn_attr *a)
{
	return a->w >= VIU_MIN_SIZE && a->h >= VIU_MIN_SIZE &&
	       a->dst_w >= VIU_MIN_SIZE && a->dst_h >= VIU_MIN_SIZE;
}

int viu_set_chn_attr(u32 chn, u32 opt, struct viu_chn_attr *a)
{
	struct viu_chn *c = get_chn(chn, opt);
	int ret;

	if (!c)
		return VIU_ERR(INVALID_CHNID);
	if ((ec_level || !a->progressive) && a->pixel_format != PIXEL_FORMAT_YUV_SEMIPLANAR_422) {
		viu_log(ERR, "pixel format %u: only SP422 is interlaced or compressed",
			a->pixel_format);
		return VIU_ERR(INVALID_PARA);
	}
	/* The hardware takes one field at a time */
	if (!a->progressive && a->h > 300) {
		a->h >>= 1;
		a->dst_h >>= 1;
		a->sensor_h >>= 1;
		a->sensor_w >>= c->skip_mode;
	}

	if (c->enabled) {
		ret = a->src_rate > 0 ? set_rates(c, a) : 0;
		c->attr.src_rate = a->src_rate;
		c->attr.dst_rate = a->dst_rate;
		return ret;
	}
	if (!attr_ok(a)) {
		viu_log(ERR, "%ux%u at %u,%u to %ux%u: bad size", a->w, a->h, a->x, a->y,
			a->dst_w, a->dst_h);
		return VIU_ERR(INVALID_PARA);
	}
	ret = check_size(c, a);
	if (!ret)
		ret = apply_attr(c, a);
	if (ret)
		return ret;

	spin_lock_bh(&c->lock);
	c->attr = *a;
	c->configured = true;
	spin_unlock_bh(&c->lock);
	return 0;
}

int viu_get_chn_attr(u32 chn, u32 opt, struct viu_chn_attr *a)
{
	struct viu_chn *c = get_chn(chn, opt);

	if (!c)
		return VIU_ERR(INVALID_CHNID);
	if (!c->configured)
		return VIU_ERR(NOTCONFIG);
	*a = c->attr;
	return 0;
}

/* ---- the rest of the channels' settings ---- */

int viu_set_chn_irq(u32 chn, bool on)
{
	struct viu_chn *master = get_chn(chn, VIU_LLD_OPT_MASTER), *slave;
	viu_lld_stream_info info = {};

	if (!master)
		return VIU_ERR(INVALID_CHNID);
	if (!master->enabled)
		return on ? VIU_ERR(NOTENABLE) : 0;
	if (master->irq_off == !on)
		return 0;
	slave = other_chn(master);
	master->irq_off = !on;
	slave->irq_off = !on;
	info.master_chnopt_bitmap = BIT(master->phys);
	info.slave_chnopt_bitmap = slave->enabled ? BIT(slave->phys) : 0;
	return viu_cmd(on ? VIU_CMD_SET_CHN_EN_IRQ : VIU_CMD_SET_CHN_DIS_IRQ, &info);
}

int viu_enable_userpic(u32 chn, bool on)
{
	struct viu_chn *c;
	int opt;

	for (opt = 0; opt < VIU_DEV_CNT; opt++) {
		c = get_chn(chn, opt);
		if (!c)
			return VIU_ERR(INVALID_CHNID);
		/* Without a picture the channel sends nothing */
		if (on && c->configured)
			viu_userpic_make(c->attr.dst_w, c->attr.dst_h);
		spin_lock_bh(&c->lock);
		c->userpic = on;
		spin_unlock_bh(&c->lock);
	}
	return 0;
}

int viu_set_skip_mode(u32 chn, u32 mode)
{
	struct viu_chn *c = get_chn(chn, VIU_LLD_OPT_MASTER);

	if (!c)
		return VIU_ERR(INVALID_CHNID);
	if (mode > 2) {
		viu_log(ERR, "skip mode %u is not supported", mode);
		return VIU_ERR(NOT_SUPPORT);
	}
	c->skip_mode = mode;
	other_chn(c)->skip_mode = mode;
	return 0;
}

int viu_get_skip_mode(u32 chn, u32 *mode)
{
	struct viu_chn *c = get_chn(chn, VIU_LLD_OPT_MASTER);

	if (!c)
		return VIU_ERR(INVALID_CHNID);
	*mode = c->skip_mode;
	return 0;
}

int viu_set_vb_cnt(u32 chn, u32 cnt)
{
	struct viu_chn *c;
	int opt;

	for (opt = 0; opt < VIU_DEV_CNT; opt++) {
		c = get_chn(chn, opt);
		if (!c)
			return VIU_ERR(INVALID_CHNID);
		spin_lock_bh(&c->lock);
		c->vb_cnt = min(cnt, VIU_SLOTS);
		spin_unlock_bh(&c->lock);
	}
	return 0;
}

static u32 pool_blk_size(u32 pool)
{
	struct vb_pool_info info = { .pool = pool };

	return VB_GetPoolInfo(&info) ? 0 : info.blk_size;
}

static void share_pools(struct viu_chn *master)
{
	struct viu_chn *slave = other_chn(master);

	spin_lock_bh(&slave->lock);
	slave->pool[0] = master->pool[0];
	slave->pool[1] = master->pool[1];
	spin_unlock_bh(&slave->lock);
}

int viu_attach_pool(u32 chn, u32 pool)
{
	struct viu_chn *c = get_chn(chn, VIU_LLD_OPT_MASTER);
	u32 size[2];

	if (!c)
		return VIU_ERR(INVALID_CHNID);
	if (pool == VB_INVALID)
		return VIU_ERR(INVALID_PARA);
	if (vi_vb_source != 2 || !c->configured || c->enabled) {
		viu_log(ERR, "channel %u: not with vi_vb_source %u, not configured or enabled",
			chn, vi_vb_source);
		return VIU_ERR(NOT_PERM);
	}
	if (c->pool[0] == pool || c->pool[1] == pool) {
		viu_log(ERR, "channel %u has pool %u already", chn, pool);
		return VIU_ERR(INVALID_PARA);
	}
	if (c->pool[0] == VB_INVALID)
		c->pool[0] = pool;
	else if (c->pool[1] == VB_INVALID)
		c->pool[1] = pool;
	else
		return VIU_ERR(NOT_PERM);

	size[0] = pool_blk_size(c->pool[0]);
	size[1] = pool_blk_size(c->pool[1]);
	if (size[0] && size[1] && size[1] < size[0])
		swap(c->pool[0], c->pool[1]);
	share_pools(c);
	return 0;
}

int viu_detach_pool(u32 chn, u32 pool, bool all)
{
	struct viu_chn *c = get_chn(chn, VIU_LLD_OPT_MASTER);
	bool found = all;
	int i;

	if (!c)
		return VIU_ERR(INVALID_CHNID);
	if (vi_vb_source != 2) {
		viu_log(ERR, "channel %u: not with vi_vb_source %u", chn, vi_vb_source);
		return VIU_ERR(NOT_PERM);
	}
	spin_lock_bh(&c->lock);
	for (i = 0; i < ARRAY_SIZE(c->pool); i++) {
		if (all || c->pool[i] == pool) {
			c->pool[i] = VB_INVALID;
			found = true;
		}
	}
	spin_unlock_bh(&c->lock);
	if (!found) {
		viu_log(ERR, "channel %u does not have pool %u", chn, pool);
		return VIU_ERR(INVALID_PARA);
	}
	share_pools(c);
	return 0;
}

int viu_set_ec(u32 level)
{
	int i, opt;

	if (level > 3) {
		viu_log(ERR, "compression %u is not supported", level);
		return VIU_ERR(NOT_SUPPORT);
	}
	if (level == ec_level)
		return apply_ec();
	/* Pictures under way have buffers and strides of the old one */
	for (opt = 0; opt < VIU_DEV_CNT; opt++)
		for (i = 0; i < VIU_MAX_CHN; i++)
			if (viu_chns[opt][i].enabled) {
				viu_log(ERR, "channel %d is enabled", i);
				return VIU_ERR(NOTDISABLE);
			}
	ec_level = level;
	return apply_ec();
}

u32 viu_get_ec(void)
{
	return ec_level;
}

/* The minor picture is taken to have half the size */
int viu_set_block(u32 chn, const struct viu_block *b)
{
	struct viu_chn *c;
	int i, opt, ret = 0;

	for (opt = 0; opt < VIU_DEV_CNT && !ret; opt++) {
		viu_lld_chn_block_en info = { .opt = opt };

		c = get_chn(chn, opt);
		if (!c)
			return VIU_ERR(INVALID_CHNID);
		if (opt == VIU_LLD_OPT_SLAVE && !c->configured)
			break;
		info.cfg_bitmap = BIT(c->phys);
		for (i = 0; i < MAX_BLOCK_NUM; i++) {
			if (b->on[i] != 1)
				continue;
			info.block[i].b_en = 1;
			info.block[i].b_startx = b->rect[i].x / (opt + 1);
			info.block[i].b_starty = b->rect[i].y / (opt + 1);
			info.block[i].b_w = b->rect[i].w / (opt + 1);
			info.block[i].b_h = b->rect[i].h / (opt + 1);
			info.block[i].b_color_y = b->colour[i].y;
			info.block[i].b_color_u = b->colour[i].cb;
			info.block[i].b_color_v = b->colour[i].cr;
		}
		ret = viu_cmd(VIU_CMD_SET_CHN_BLOCK_EN, &info);
	}
	return ret;
}

int viu_get_block(u32 chn, struct viu_block *b)
{
	struct viu_chn *c = get_chn(chn, VIU_LLD_OPT_MASTER);
	viu_lld_chn_block_info *info;
	int i, ret;

	if (!c)
		return VIU_ERR(INVALID_CHNID);
	info = kzalloc_obj(*info);
	if (!info)
		return VIU_ERR(NOMEM);
	info->opt = VIU_LLD_OPT_MASTER;
	info->bitmap = BIT(c->phys);
	ret = viu_cmd(VIU_CMD_GET_CHN_BLOCK_INFO, info);
	for (i = 0; i < MAX_BLOCK_NUM; i++) {
		const viu_lld_ch_block_info *from = &info->block[c->phys][i];

		b->on[i] = from->b_en;
		b->rect[i].x = from->b_startx;
		b->rect[i].y = from->b_starty;
		b->rect[i].w = from->b_w;
		b->rect[i].h = from->b_h;
		b->colour[i].y = from->b_color_y;
		b->colour[i].cb = from->b_color_u;
		b->colour[i].cr = from->b_color_v;
	}
	kfree(info);
	return ret;
}

int viu_get_luma(u32 chn, struct viu_luma *l)
{
	struct viu_chn *c = get_chn(chn, VIU_LLD_OPT_MASTER);
	viu_lld_chn_get_info info = { .opt = VIU_LLD_OPT_MASTER };
	int ret;

	if (!c)
		return VIU_ERR(INVALID_CHNID);
	info.bitmap = BIT(c->phys);
	ret = viu_cmd(VIU_CMD_GET_CHN_YSUM, &info);
	l->luma = info.value[c->phys];
	l->pts = SYS_GetSyncTimeStamp();
	return ret;
}

int viu_get_chn_status(u32 chn, u32 *status)
{
	struct viu_chn *c = get_chn(chn, VIU_LLD_OPT_MASTER);
	viu_lld_chn_en_cfg info = { .opt = VIU_LLD_OPT_MASTER };
	int ret;

	if (!c)
		return VIU_ERR(INVALID_CHNID);
	ret = viu_cmd(VIU_CMD_GET_CHN_EN, &info);
	*status = info.en_bitmap & BIT(c->phys);
	return ret;
}

int viu_query(u32 chn, u32 opt, struct viu_chn_stat *st)
{
	struct viu_chn *c = get_chn(chn, opt);
	struct viu_stats s;
	u32 ms;

	if (!c)
		return VIU_ERR(INVALID_CHNID);
	if (!c->enabled)
		return VIU_ERR(NOTENABLE);
	spin_lock_bh(&c->lock);
	s = c->stats;
	spin_unlock_bh(&c->lock);

	ms = viu_stats_ms(&s);
	*st = (struct viu_chn_stat){
		.enable = 1,
		.int_cnt = s.int_cnt,
		.frame_rate = ms >= 1000 ? div_u64(s.int_cnt * 1000ULL, ms) : s.int_cnt,
		.lost_int = s.lost_int,
		.vb_fail = s.vb_fail,
		.width = c->attr.dst_w,
		.height = c->attr.progressive ? c->attr.dst_h : c->attr.dst_h * 2,
	};
	return 0;
}

/* ---- the module's settings ---- */

static int alloc_lld_buf(u32 size)
{
	viu_lld_hld_cb_t cb = { .delivery_buf_cb = viu_callback };
	u32 buf = CMPI_MmzMalloc(NULL, "VIU", size);
	int ret;

	if (!buf) {
		viu_log(ERR, "no media memory for %u bytes", size);
		return VIU_ERR(NOMEM);
	}
	cb.reserved_buf = (void *)buf;
	ret = viu_cmd(VIU_CMD_SET_CFGDATA_HLD_CB, &cb);
	if (ret) {
		CMPI_MmzFree(buf, NULL);
		return ret;
	}
	if (lld_buf)
		CMPI_MmzFree(lld_buf, NULL);
	lld_buf = buf;
	lld_buf_size = size;
	return 0;
}

int viu_set_mode_param(const struct viu_mode_param *p)
{
	int i, ret;

	if (viu_devs[0].configured || viu_devs[1].configured) {
		viu_log(ERR, "a device has its attributes already");
		return VIU_ERR(NOT_PERM);
	}
	if (p->vb_source && p->vb_source != 2) {
		viu_log(ERR, "vb_source is %u, not 0 or 2", p->vb_source);
		return VIU_ERR(NOT_PERM);
	}
	/* Channels go by the size of the buffer, and can run without a device */
	for (i = 0; i < VIU_MAX_CHN; i++)
		if (viu_chns[VIU_LLD_OPT_MASTER][i].enabled)
			return VIU_ERR(NOT_PERM);

	if (p->buff_size && ready && p->buff_size != lld_buf_size) {
		ret = alloc_lld_buf(p->buff_size);
		if (ret)
			return ret;
	}
	if (p->buff_size)
		buff_size = p->buff_size;
	detect_err_frame = p->detect_err_frame;
	vi_vb_source = p->vb_source;
	userpic_mode = p->userpic_mode;
	return 0;
}

void viu_get_mode_param(struct viu_mode_param *p)
{
	p->detect_err_frame = detect_err_frame;
	p->vb_source = vi_vb_source;
	p->buff_size = buff_size;
	p->userpic_mode = userpic_mode;
}

/* For SYS_Bind(): what a channel sends */
static void get_format(u32 dev, u32 chn, u32 *type, void *format)
{
	u32 opt = chn >= VIU_SLAVE_CHN ? VIU_LLD_OPT_SLAVE : VIU_LLD_OPT_MASTER;
	int phys = viu_chn2phys(chn % VIU_SLAVE_CHN);
	struct viu_chn *c;
	u32 *f = format;

	*type = 0;
	if (phys < 0)
		return;
	c = &viu_chns[opt][phys];
	spin_lock_bh(&c->lock);
	f[0] = c->attr.dst_w;
	f[1] = c->attr.progressive ? c->attr.dst_h : c->attr.dst_h * 2;
	f[2] = c->attr.progressive ? 4 : 3;	/* a frame, or two fields */
	f[3] = c->attr.pixel_format;
	f[4] = 0;
	f[5] = 0;
	spin_unlock_bh(&c->lock);
}

static const struct bind_sender_info viu_sender = {
	.mod = FY_ID_VIU,
	.max_dev = VIU_MAX_DEV,
	.max_chn = VIU_SLAVE_CHN + VIU_MAX_CHN,
	.get_format = get_format,
};

/* When the module is loaded: file descriptors outlive SYS_Exit */
void viu_drv_setup(void)
{
	struct viu_chn *c;
	int i, opt;

	for (opt = 0; opt < VIU_DEV_CNT; opt++) {
		for (i = 0; i < VIU_MAX_CHN; i++) {
			c = &viu_chns[opt][i];
			c->opt = opt;
			c->phys = i;
			spin_lock_init(&c->lock);
			viu_queue_init(&c->queue);
			reset_chn(c);
			bound_phys[i] = i;
		}
	}
}

/* SYS_Init */
int viu_drv_init(void)
{
	viu_lld_testmode_info test = { .testmode_en = 1, .w = 1296, .h = 1944 };
	int i, ret;

	lockdep_assert_held(&viu_mutex);
	if (ready)
		return 0;
	for (i = 0; i < VIU_MAX_CHN; i++) {
		WRITE_ONCE(bound_phys[i], i);
		reset_chn(&viu_chns[VIU_LLD_OPT_MASTER][i]);
		reset_chn(&viu_chns[VIU_LLD_OPT_SLAVE][i]);
	}
	memset(viu_devs, 0, sizeof(viu_devs));
	ec_level = 0;

	ret = viu_init();
	if (ret)
		return ret;
	if (admode > VIU_ADMODE_TEST) {
		viu_cmd(VIU_CMD_SET_CFGDATA_TESTMODE_EN, &test);
		viu_log(WARN, "VIU is in its test mode");
	}
	ret = alloc_lld_buf(buff_size);
	if (!ret)
		ret = SYS_BIND_RegisterSender(&viu_sender);
	if (ret) {
		viu_deinit();
		return ret;
	}
	WRITE_ONCE(ready, true);
	return 0;
}

/* SYS_Exit, or the module goes */
void viu_drv_exit(void)
{
	viu_lld_hld_cb_t none = {};
	int i, opt;

	lockdep_assert_held(&viu_mutex);
	if (!ready)
		return;
	WRITE_ONCE(ready, false);
	for (i = 0; i < VIU_MAX_CHN; i++)
		stop_chn(&viu_chns[VIU_LLD_OPT_MASTER][i]);
	for (i = 0; i < VIU_MAX_DEV; i++)
		viu_disable_dev(i);
	SYS_BIND_UnRegisterSender(FY_ID_VIU);
	for (i = 0; i < VIU_MAX_CHN; i++)
		for (opt = 0; opt < VIU_DEV_CNT; opt++) {
			WRITE_ONCE(viu_chns[opt][i].queue.depth, 0);
			viu_queue_drain(&viu_chns[opt][i].queue);
		}
	free_old_cvbs(true);
	viu_userpic_drop();

	viu_cmd(VIU_CMD_SET_CFGDATA_HLD_CB, &none);
	viu_deinit();
	CMPI_MmzFree(lld_buf, NULL);
	lld_buf = 0;
	lld_buf_size = 0;
}
