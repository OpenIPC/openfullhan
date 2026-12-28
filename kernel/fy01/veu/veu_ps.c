// SPDX-License-Identifier: GPL-2.0
/*
 * The parts of the streams that software writes: VPS, SPS, PPS and SEI. The
 * hardware codes the slices, and their headers, on its own. What it codes them
 * with (sizes of counters, blocks and transforms, CABAC, deblocking) has to be
 * here as it is.
 */
#include <linux/bitops.h>
#include <linux/log2.h>
#include <linux/minmax.h>

#include "veu.h"

#define SEI_VENDOR		0xf0	/* the payload type that Molchip uses */

/* ---- bits ---- */

struct bits {
	u8 *buf;
	u32 size, len;
	u32 acc, cnt;		/* bits that are not a byte yet */
	u32 zeros;
	bool over;
};

static void put_raw(struct bits *b, u8 v)
{
	if (b->len < b->size)
		b->buf[b->len++] = v;
	else
		b->over = true;
}

static void put_byte(struct bits *b, u8 v)
{
	/* No start code inside a NAL unit */
	if (b->zeros >= 2 && v <= 3) {
		put_raw(b, 3);
		b->zeros = 0;
	}
	put_raw(b, v);
	b->zeros = v ? 0 : b->zeros + 1;
}

static void u(struct bits *b, u32 n, u32 v)
{
	while (n--) {
		b->acc = b->acc << 1 | ((v >> n) & 1);
		if (++b->cnt == 8) {
			put_byte(b, b->acc);
			b->acc = 0;
			b->cnt = 0;
		}
	}
}

static void ue(struct bits *b, u32 v)
{
	u32 n = fls(v + 1);

	u(b, n - 1, 0);
	u(b, n, v + 1);
}

static void nal_start(struct bits *b, bool h265, u32 type)
{
	put_raw(b, 0);
	put_raw(b, 0);
	put_raw(b, 0);
	put_raw(b, 1);
	b->zeros = 0;
	if (h265) {
		put_byte(b, type << 1);
		put_byte(b, 1);			/* the lowest temporal layer */
	} else {
		put_byte(b, (type == 6 ? 0 : 3) << 5 | type);
	}
}

static void nal_end(struct bits *b)
{
	u(b, 1, 1);
	while (b->cnt)
		u(b, 1, 0);
}

/* ---- VUI ---- */

static void put_aspect(struct bits *b, const struct veu_vui_aspect *a)
{
	u(b, 1, !!a->present);
	if (a->present) {
		u(b, 8, a->idc);
		if (a->idc == 255) {
			u(b, 16, a->sar_w);
			u(b, 16, a->sar_h);
		}
	}
	u(b, 1, !!a->overscan_present);
	if (a->overscan_present)
		u(b, 1, a->overscan_appropriate);
}

static void put_signal(struct bits *b, const struct veu_vui_signal *s)
{
	u(b, 1, !!s->present);
	if (s->present) {
		u(b, 3, s->format);
		u(b, 1, s->full_range);
		u(b, 1, !!s->colour_present);
		if (s->colour_present) {
			u(b, 8, s->primaries);
			u(b, 8, s->transfer);
			u(b, 8, s->matrix);
		}
	}
	u(b, 1, 0);				/* chroma_loc_info */
}

static void put_vui_h264(struct bits *b, const struct veu_vui_h264 *v, u32 refs)
{
	bool time = v->time.present && v->time.units_in_tick && v->time.time_scale;

	put_aspect(b, &v->aspect);
	put_signal(b, &v->signal);
	u(b, 1, time);
	if (time) {
		u(b, 32, v->time.units_in_tick);
		u(b, 32, v->time.time_scale);
		u(b, 1, v->time.fixed_rate);
	}
	u(b, 1, 0);				/* nal_hrd_parameters */
	u(b, 1, 0);				/* vcl_hrd_parameters */
	u(b, 1, 0);				/* pic_struct */
	u(b, 1, !!v->restriction);
	if (v->restriction) {
		u(b, 1, 1);			/* vectors may leave the picture */
		ue(b, 0);			/* any size of a picture */
		ue(b, 0);			/* and of a macroblock */
		ue(b, 16);			/* any length of the vectors */
		ue(b, 16);
		ue(b, 0);			/* no reordering */
		ue(b, refs);
	}
}

static void put_vui_h265(struct bits *b, const struct veu_vui_h265 *v)
{
	bool time = v->time.present && v->time.units_in_tick && v->time.time_scale;

	put_aspect(b, &v->aspect);
	put_signal(b, &v->signal);
	u(b, 3, 0);			/* neutral chroma, fields, field info */
	u(b, 1, 0);			/* default_display_window */
	u(b, 1, time);
	if (time) {
		u(b, 32, v->time.units_in_tick);
		u(b, 32, v->time.time_scale);
		u(b, 1, 1);
		ue(b, min(v->time.ticks_poc_minus1, U32_MAX - 1));
		u(b, 1, 0);			/* hrd_parameters */
	}
	u(b, 1, !!(v->restriction & 0xff));
	if (v->restriction & 0xff) {
		u(b, 1, 0);			/* tiles_fixed_structure */
		u(b, 1, 1);			/* vectors may leave the picture */
		u(b, 1, 0);			/* restricted_ref_pic_lists */
		ue(b, 0);
		ue(b, 0);
		ue(b, 0);
		ue(b, 15);
		ue(b, 15);
	}
}

/* ---- H.264 ---- */

/* How many pictures a decoder has to keep */
static u32 ref_frames(const struct veu_chn *c)
{
	const struct veu_ref *r = &c->ref;

	if (c->smart)
		return 2;
	if (r->mode < 2)
		return 1;
	return 1 + (r->n - 1) / r->m;
}

static u32 h264_level(u32 w_mbs, u32 h_mbs, u32 refs)
{
	static const struct { u8 idc; u32 mbs, dpb; } levels[] = {
		{ 11, 396, 900 }, { 12, 396, 2376 }, { 21, 792, 4752 },
		{ 22, 1620, 8100 }, { 31, 3600, 18000 }, { 32, 5120, 20480 },
		{ 41, 8192, 32768 }, { 42, 8704, 34816 }, { 50, 22080, 110400 },
		{ 51, 36864, 184320 },
	};
	u32 mbs = w_mbs * h_mbs, i;

	for (i = 0; i < ARRAY_SIZE(levels) - 1; i++) {
		if (mbs <= levels[i].mbs && refs * mbs <= levels[i].dpb &&
		    w_mbs * w_mbs <= 8 * levels[i].mbs && h_mbs * h_mbs <= 8 * levels[i].mbs)
			break;
	}
	return levels[i].idc;
}

static void put_h264_sps(struct bits *b, const struct veu_chn *c, const struct veu_pic *p)
{
	static const u8 profiles[] = { 66, 77, 100 };
	u32 w = ALIGN(p->w, 16), h = ALIGN(p->h, 16);
	u32 right = (w - p->w) / 2, bottom = (h - p->h) / 2;
	u32 refs = ref_frames(c);

	nal_start(b, false, 7);
	u(b, 8, profiles[c->attr.profile]);
	u(b, 8, 0);				/* constraints */
	u(b, 8, h264_level(w / 16, h / 16, refs));
	ue(b, 0);				/* id */
	if (c->attr.profile == 2) {
		ue(b, 1);			/* 4:2:0, 8 bits */
		ue(b, 0);
		ue(b, 0);
		u(b, 1, 0);
		u(b, 1, 0);			/* no scaling lists */
	}
	ue(b, 12);				/* 16 bits of frame_num */
	ue(b, 0);
	ue(b, 12);				/* and of the POC */
	ue(b, refs);
	u(b, 1, 0);
	ue(b, w / 16 - 1);
	ue(b, h / 16 - 1);
	u(b, 1, 1);				/* frames only */
	u(b, 1, 1);				/* direct_8x8_inference */
	u(b, 1, right || bottom);
	if (right || bottom) {
		ue(b, 0);
		ue(b, right);
		ue(b, 0);
		ue(b, bottom);
	}
	u(b, 1, 1);
	put_vui_h264(b, &c->vui_h264, refs);
	nal_end(b);
}

static void put_h264_pps(struct bits *b, const struct veu_chn *c)
{
	nal_start(b, false, 8);
	ue(b, 0);
	ue(b, 0);
	u(b, 1, c->attr.profile > 0);		/* CABAC */
	u(b, 1, 0);
	ue(b, 0);				/* one slice group */
	ue(b, c->smart);			/* references, less one */
	ue(b, c->smart);
	u(b, 1, 0);
	u(b, 2, 0);
	ue(b, 0);				/* QP 26 */
	ue(b, 0);
	ue(b, 0);				/* no other QP for chroma */
	u(b, 1, 1);				/* deblocking_filter_control */
	u(b, 1, 0);
	u(b, 1, 0);
	if (c->attr.profile == 2) {
		u(b, 1, 1);			/* transforms of 8x8 */
		u(b, 1, 0);
		ue(b, 0);
	}
	nal_end(b);
}

/* ---- H.265 ---- */

static u32 h265_level(u32 w, u32 h)
{
	static const struct { u8 idc; u32 samples; } levels[] = {
		{ 30, 36864 }, { 60, 122880 }, { 63, 245760 }, { 90, 552960 },
		{ 93, 983040 }, { 120, 2228224 }, { 150, 8912896 },
	};
	u32 i;

	for (i = 0; i < ARRAY_SIZE(levels) - 1; i++) {
		if (w * h <= levels[i].samples && w * w <= 8 * levels[i].samples &&
		    h * h <= 8 * levels[i].samples)
			break;
	}
	return levels[i].idc;
}

static void put_h265_profile(struct bits *b, u32 level)
{
	u(b, 3, 0);
	u(b, 5, 1);				/* Main */
	u(b, 32, 0x60000000);			/* a Main 10 decoder takes it, too */
	u(b, 32, 0);
	u(b, 16, 0);
	u(b, 8, level);
}

static void put_h265_order(struct bits *b, const struct veu_chn *c)
{
	u(b, 1, 1);
	ue(b, c->ref.mode == 2 || c->smart ? 2 : 1);		/* pictures to keep besides this */
	ue(b, 0);				/* no reordering */
	ue(b, 0);
}

static void put_h265_vps(struct bits *b, const struct veu_chn *c, u32 level)
{
	nal_start(b, true, 32);
	u(b, 4, 0);
	u(b, 2, 3);
	u(b, 6, 0);
	u(b, 3, 0);
	u(b, 1, 1);
	u(b, 16, 0xffff);
	put_h265_profile(b, level);
	put_h265_order(b, c);
	u(b, 6, 0);
	ue(b, 0);
	u(b, 1, 0);				/* no timing */
	u(b, 1, 0);
	nal_end(b);
}

/*
 * What a picture refers to, for each place in the group of N pictures, and one
 * empty set. In mode 2 the first picture of the group stays while others refer
 * to those of the second level.
 */
static void put_h265_ref_sets(struct bits *b, const struct veu_ref *r)
{
	u32 n = r->mode ? r->n : 1, m = r->mode == 2 ? r->m : n;
	u32 i, ref;

	ue(b, n + 1);
	for (i = 1; i <= n; i++) {
		if (i > 1)
			u(b, 1, 0);		/* not predicted from another */
		ref = i == n ? 0 : (i - 1) / m * m;
		ue(b, ref ? 2 : 1);
		ue(b, 0);			/* none that comes later */
		ue(b, i - ref - 1);
		u(b, 1, 1);
		if (ref) {
			ue(b, ref - 1);
			u(b, 1, 0);		/* only kept */
		}
	}
	u(b, 1, 0);
	ue(b, 0);
	ue(b, 0);
}

static void put_h265_sps(struct bits *b, const struct veu_chn *c,
			 const struct veu_pic *p, u32 level)
{
	u32 w = ALIGN(p->w, 16), h = ALIGN(p->h, 16);

	nal_start(b, true, 33);
	u(b, 4, 0);
	u(b, 3, 0);
	u(b, 1, 1);
	put_h265_profile(b, level);
	ue(b, 0);				/* id */
	ue(b, 1);				/* 4:2:0 */
	ue(b, w);
	ue(b, h);
	u(b, 1, 1);
	ue(b, 0);
	ue(b, (w - p->w) / 2);
	ue(b, 0);
	ue(b, (h - p->h) / 2);
	ue(b, 0);				/* 8 bits */
	ue(b, 0);
	ue(b, 12);				/* 16 bits of the POC */
	put_h265_order(b, c);
	ue(b, 0);				/* coding blocks of 8 to 64 */
	ue(b, 3);
	ue(b, 0);				/* transforms of 4 to 32 */
	ue(b, 3);
	ue(b, 0);
	ue(b, 0);
	u(b, 1, 0);				/* no scaling lists */
	u(b, 1, 0);				/* no AMP */
	u(b, 1, 1);				/* SAO */
	u(b, 1, 0);				/* no PCM */
	put_h265_ref_sets(b, &c->ref);
	u(b, 1, c->smart);			/* long-term references */
	if (c->smart) {
		ue(b, 1);			/* one: the I picture, POC 0 */
		u(b, 16, 0);
		u(b, 1, 1);
	}
	u(b, 1, 0);				/* no temporal vectors */
	u(b, 1, 1);				/* strong_intra_smoothing */
	u(b, 1, 1);
	put_vui_h265(b, &c->vui_h265);
	u(b, 1, 0);
	nal_end(b);
}

static void put_h265_pps(struct bits *b, const struct veu_chn *c)
{
	nal_start(b, true, 34);
	ue(b, 0);
	ue(b, 0);
	u(b, 2, 0);
	u(b, 3, 0);
	u(b, 1, 0);				/* no sign hiding */
	u(b, 1, 1);				/* cabac_init_present */
	ue(b, c->smart);			/* references, less one */
	ue(b, c->smart);
	ue(b, 0);				/* QP 26 */
	u(b, 1, 0);
	u(b, 1, 0);
	u(b, 1, 1);				/* QPs for blocks down to 16 */
	ue(b, 2);
	ue(b, 0);
	ue(b, 0);
	u(b, 1, 0);
	u(b, 2, 0);				/* no weighting */
	u(b, 1, 0);
	u(b, 2, 0);				/* no tiles, no wavefront */
	u(b, 1, 1);				/* loop filter across slices */
	u(b, 1, 1);				/* deblocking_filter_control */
	u(b, 1, 0);
	u(b, 1, 0);
	ue(b, 0);
	ue(b, 0);
	u(b, 1, 0);
	u(b, 1, 0);
	ue(b, 0);
	u(b, 1, 0);
	u(b, 1, 0);
	nal_end(b);
}

static void add_pack(struct veu_frame *f, u32 type, u32 off, u32 end)
{
	f->pack[f->packs++] = (struct veu_pack) { .type = type, .off = off, .len = end - off };
}

/* The offsets of the packs are from the start of buf */
u32 veu_put_headers(struct veu_chn *c, const struct veu_pic *pic, u8 *buf,
		    u32 size, struct veu_frame *f)
{
	struct bits b = { .buf = buf, .size = size };
	u32 at, level;

	if (c->attr.codec == VEU_CODEC_H264) {
		put_h264_sps(&b, c, pic);
		add_pack(f, 7, 0, b.len);
		at = b.len;
		put_h264_pps(&b, c);
		add_pack(f, 8, at, b.len);
	} else {
		level = h265_level(ALIGN(pic->w, 16), ALIGN(pic->h, 16));
		put_h265_vps(&b, c, level);
		add_pack(f, 32, 0, b.len);
		at = b.len;
		put_h265_sps(&b, c, pic, level);
		add_pack(f, 33, at, b.len);
		at = b.len;
		put_h265_pps(&b, c);
		add_pack(f, 34, at, b.len);
	}
	return b.over ? 0 : b.len;
}

u32 veu_put_sei(bool h265, const u8 *data, u32 len, u8 *buf, u32 size)
{
	struct bits b = { .buf = buf, .size = size };
	u32 i;

	nal_start(&b, h265, h265 ? 39 : 6);
	u(&b, 8, SEI_VENDOR);
	for (i = len; i >= 255; i -= 255)
		u(&b, 8, 255);
	u(&b, 8, i);
	for (i = 0; i < len; i++)
		u(&b, 8, data[i]);
	nal_end(&b);
	return b.over ? 0 : b.len;
}
