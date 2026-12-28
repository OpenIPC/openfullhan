// SPDX-License-Identifier: GPL-2.0
/*
 * What the hardware gets for each picture: the job, a table with a record for
 * each block of 64x64 (CTU), and the places of the pictures that it refers to.
 *
 * The names are guesses from what the values follow. The constants have no
 * known meaning; Molchip's driver always writes them.
 */
#include <linux/align.h>
#include <linux/io.h>
#include <linux/minmax.h>
#include <linux/string.h>

#include "veu.h"

#define J_SIZE		0x040	/* height - 1, width - 1 */
#define J_REFS		0x044
#define J_PICTURE	0x050
#define J_REF_LIST	0x054
#define J_ROI_QP	0x074	/* 8 bytes, the first is not used */
#define J_FORMAT	0x100
#define J_CODEC		0x114
#define J_POC		0x144
#define J_REF_POC	0x148
#define J_DEBLOCK	0x160
#define J_BASE		0x170	/* the addresses below are from here, in KiB */
#define J_IN_LUMA	0x174
#define J_IN_CHROMA	0x178
#define J_IN_ROWS	0x17c
#define J_REF0		0x180	/* luma, chroma, lines; the bitmap at 0x14 */
#define J_REF1		0x198
#define J_NEW		0x1b0
#define J_CTU_TABLE	0x1d0
#define J_STREAM	0x1dc	/* H.264: the entropy coder's work buffer */
#define J_HEADER	0x250
#define J_ROOM		0x254
#define J_HEADER2	0x258
#define J_ROOM2		0x25c
#define J_ROW_QP	0x268
#define J_TARGET	0x26c
#define J_REFRESH	0x214
#define J_REORDER	0x270
#define J_CTU_ROWS	0x274
#define J_ENTROPY	0x278	/* the size of the work buffer in 8 KiB, it seems */
#define J_H264_STREAM	0x360
#define J_H264_COUNT	0x384	/* POC, frame_num */
#define J_H264_SLICE	0x388
#define J_H265_384	0x384
#define J_H265_CTUS	0x304
#define J_H265_LAST	0x30c
#define J_H265_LAST2	0x310
#define J_H265_354	0x354
#define J_H265_POC	0x3a0	/* and the type of the NAL unit */
#define J_H265_SLICE	0x3a4
#define J_H265_3A8	0x3a8

#define PIC_REF		BIT(0)
#define PIC_H264	BIT(1)

#define WINDOW_KIB	BIT(19)

struct word {
	u16 off;
	u32 val;
};

static const struct word common_words[] = {
	{ 0x004, 0x173 }, { 0x008, 0x3bfd }, { 0x04c, 0x00400040 }, { 0x060, 0xff },
	{ 0x070, 0x1004c },
	{ 0x07c, 0x40c }, { 0x080, 0x40c }, { 0x084, 0x40c }, { 0x088, 0x40c },
	{ 0x08c, 0x10016168 }, { 0x090, 0x8020 },
	/* Limits of the texture classes, which are not used */
	{ 0x094, 0x012c0096 }, { 0x098, 0x025801c2 }, { 0x09c, 0x038402ee },
	{ 0x0a0, 0x012c0096 }, { 0x0a4, 0x025801c2 }, { 0x0a8, 0x038402ee },
	{ 0x0ac, 0x012c0096 }, { 0x0b0, 0x025801c2 }, { 0x0b4, 0x038402ee },
	{ 0x0b8, 0x0400a020 }, { 0x0bc, 0x0801c050 }, { 0x0c0, 0x00200000 },
	{ 0x0c4, 0xffff }, { 0x0d4, 0xffff0000 }, { 0x0e8, 0xffff },
	{ 0x200, 0x00e2c000 }, { 0x204, 0x2424 }, { 0x208, 3 },
};

static const struct word h264_words[] = {
	{ J_CODEC, 0x04510441 },
	{ 0x304, 0xf07 }, { 0x340, 0xff00 }, { 0x354, 0x11110618 }, { 0x370, 0x300 },
};

static const struct word h265_words[] = {
	{ J_CODEC, 0x04510451 },
	{ 0x300, 0x25006436 }, { 0x308, 0x210 }, { 0x340, 3 }, { 0x350, 0xd },
	{ 0x358, 0x00506033 }, { 0x370, 0x0001ff00 }, { 0x390, 0x30000 }, { 0x3a8, 1 },
};

static void set(u32 *job, u32 off, u32 val)
{
	job[off / 4] = val;
}

static void set_words(u32 *job, const struct word *w, u32 cnt)
{
	while (cnt--) {
		set(job, w->off, w->val);
		w++;
	}
}

/* ---- the channel's memory ---- */

static u32 kib_up(u32 v)
{
	return ALIGN(v, 1024);
}

/*
 * One plane is a ring: it has 8 rows of 16 lines more than the picture, and a
 * new picture goes over the one that it refers to, that far behind it.
 *
 * Mode 2 keeps two pictures. There is room for two in the plane and 8 rows
 * more, so the first level's picture is at one end, and what is left is a ring
 * for the second level. The next one of the first level goes to the other end.
 *
 * Smart channels have the ring in the first plane and the last I picture in the
 * second one.
 */
void veu_layout(struct veu_layout *l, u32 w, u32 h, bool two_planes, u32 buf_size)
{
	u32 planes = two_planes ? 2 : 1, luma, chroma, ctus, at = 0;

	w = ALIGN(w, 16);
	h = ALIGN(h, 16);
	luma = kib_up(w * h);
	chroma = kib_up(w * h / 2);
	ctus = DIV_ROUND_UP(w, 64) * DIV_ROUND_UP(h, 64);

	l->luma[0] = at;
	l->luma[1] = luma + w * 128;
	at += planes * luma + w * 128;
	l->chroma[0] = at;
	l->chroma[1] = at + chroma + w * 64;
	at += planes * chroma + w * 64;
	l->bitmaps = at;
	l->bitmap_size = kib_up(ctus * 32);
	at += (planes + 1) * l->bitmap_size;
	l->ctu_table = at;
	at += kib_up(ctus * 0xb0);
	/* Five for the background model; Molchip's has one for the regions, too */
	l->maps = at;
	at += 6 * kib_up(ctus * 16);
	l->stream = at;
	l->size = at + buf_size;
}

/* ---- which picture refers to which ---- */

static u32 rows(const struct veu_chn *c)
{
	return c->cur_h / 16;
}

static void at_plane(const struct veu_layout *l, struct veu_place *p, u32 i, bool ring)
{
	*p = (struct veu_place) {
		.luma = l->luma[i], .chroma = l->chroma[i], .ring = ring,
		.bitmap = i ? 2 : 0,
	};
}

/* The ring for the second level: all that the first level's picture leaves */
static void second_level(struct veu_chn *c, struct veu_place *p)
{
	const struct veu_layout *l = &c->layout;
	u32 mb_luma = kib_up(c->mem_w * c->mem_h);
	bool behind = c->base.luma == l->luma[0];

	p->luma = behind ? l->luma[0] + mb_luma : l->luma[0];
	p->chroma = behind ? l->chroma[0] + kib_up(mb_luma / 2) : l->chroma[0];
	p->y = rows(c) * (c->inner + 1) % (rows(c) + 8);
	p->ring = true;
	for (p->bitmap = 2; p->bitmap == c->base.bitmap || p->bitmap == c->last.bitmap;)
		p->bitmap--;
}

static void order_smart(const struct veu_chn *c, enum vrc_type type, struct veu_order *o)
{
	const struct veu_layout *l = &c->layout;

	*o = (struct veu_order) { .is_ref = true, .base = true };
	if (type == VRC_I) {
		o->intra = true;
		at_plane(l, &o->self, 1, false);
		at_plane(l, &o->ref, 0, true);
		return;
	}
	o->n = c->n;
	at_plane(l, &o->self, 0, true);
	at_plane(l, &o->ref2, 1, false);
	if (type == VRC_REFRESH) {
		o->refresh = true;
		o->ref_type = 1;
		o->ref = o->ref2;
		return;
	}
	o->ref_type = 2;
	o->self.y = rows(c) * c->m % (rows(c) + 8);
	o->self.bitmap = c->m % 2;
	o->ref = c->last;
	/* The first one after an I picture has only that */
	o->two = c->last.luma != o->ref2.luma;
}

void veu_order(struct veu_chn *c, enum vrc_type type, struct veu_order *o)
{
	bool intra = type == VRC_I;
	u32 n = c->ref.mode ? c->ref.n : 1, m = c->ref.mode == 2 ? c->ref.m : n;
	bool two = c->ref.mode == 2;
	u32 pos = c->n % n;

	if (c->smart) {
		order_smart(c, type, o);
		return;
	}
	*o = (struct veu_order) { .intra = intra, .is_ref = true };
	if (intra) {
		o->base = true;
		at_plane(&c->layout, &o->self, 0, !two);
		at_plane(&c->layout, &o->ref, two, true);
		if (!two)
			o->ref.bitmap = 1;
		return;
	}

	o->n = c->n;
	if (!pos) {
		o->base = true;
		o->ref_type = 2;
		o->skipped = c->inner;
		o->ref = c->base;
		o->ref.ring = true;
		if (two) {
			at_plane(&c->layout, &o->self, c->base.luma == c->layout.luma[0], false);
		} else {
			o->self = c->base;
			o->self.y = (c->base.y + rows(c)) % (rows(c) + 8);
			o->self.bitmap ^= 1;
		}
		return;
	}

	o->ref = c->last;
	if (pos % m == 0) {
		o->ref_type = 3;
		second_level(c, &o->self);
	} else {
		/* Nothing is kept of it, and nothing is written there */
		o->ref_type = 5;
		o->is_ref = false;
		o->self = o->ref;
	}
}

void veu_order_done(struct veu_chn *c, const struct veu_order *o)
{
	if (o->intra) {
		c->n = 0;
		c->frame_num = 0;
	}
	if (o->intra || o->refresh)
		c->m = 0;
	c->n++;
	c->m++;
	if (!o->is_ref)
		return;
	c->frame_num++;
	c->last = o->self;
	if (o->base) {
		c->base = o->self;
		c->inner = 0;
	} else {
		c->inner++;
	}
}

/* ---- the CTU table ---- */

/* The first bytes of all records */
#define CTU_H264	0x00020155
#define CTU_H265	0x00020555
#define CTU_WORDS	(0xb0 / 4)

#define EL_P		(0xaau << 24 | 0x10)	/* first word */
#define EL_ROI		5			/* its shift there */
#define EL_COMMON	(1u << 16 | 0x18u << 8)	/* second word */
#define EL_NO_SKIP	(2u << 16)
#define EL_MOVING	(0xa0u << 8)
#define EL_REFRESH	(0x40u << 16)
/* By the classes of a smart channel */
#define EL_SMART	(0x18u << 8)
#define EL_NEW		(1u << 16)
#define EL_KNOWN	(3u << 16)
#define EL_STILL	(0x40u << 8)

/*
 * The hardware knows regions 1 to 7, a block has the highest one that it is in.
 * Region 0 of the interface takes a number that is free: at most 7 are enabled.
 */
static u32 roi_number(const struct veu_chn *c, u32 i)
{
	if (i)
		return i;
	for (i = VEU_ROIS - 1; i > 1 && c->roi[i].enable; i--)
		;
	return i;
}

static bool roi_any(const struct veu_chn *c)
{
	u32 i;

	for (i = 0; i < VEU_ROIS; i++)
		if (c->roi[i].enable)
			return true;
	return false;
}

/* The number of each 16x16 block */
static void roi_paint(struct veu_chn *c)
{
	u32 w = c->cur_w / 16, h = c->cur_h / 16, i, y;
	u8 *map = c->buf->roi_map;

	memset(map, 0, w * h);
	for (i = 0; i < VEU_ROIS; i++) {
		const struct veu_roi *r = &c->roi[i];
		u32 x0 = DIV_ROUND_UP(r->x, 16), x1 = min(x0 + DIV_ROUND_UP(r->w, 16), w);
		u32 y0 = DIV_ROUND_UP(r->y, 16), y1 = min(y0 + DIV_ROUND_UP(r->h, 16), h);

		if (!r->enable || x0 >= x1)
			continue;
		for (y = y0; y < y1; y++)
			memset(map + y * w + x0, roi_number(c, i), x1 - x0);
	}
}

static u32 roi_at(const struct veu_chn *c, u32 x, u32 y)
{
	u32 w = c->cur_w / 16, h = c->cur_h / 16;

	return x < w && y < h ? c->buf->roi_map[y * w + x] : 0;
}

/* Rows of CTUs that the intra refresh codes again in this picture */
static bool in_refresh(const struct veu_chn *c, const struct veu_order *o, u32 row, u32 ctu_rows)
{
	u32 band = c->refresh.lines * c->refresh.step, turn;

	if (!c->refresh.enable || o->intra)
		return false;
	turn = (o->n - 1) % (ctu_rows / band + 1);
	return row >= turn * band && row < (turn + 1) * band;
}

/*
 * The second word of an element of a smart channel, from its class in this
 * picture and in the one before
 */
static u32 smart_word(const struct veu_order *o, u32 qp, u32 now, u32 before)
{
	bool moved = before >= 5, moves = now >= 5;
	u32 v = EL_SMART;

	if (o->intra)
		return v | EL_KNOWN | qp;
	v |= veu_smart_qp(qp, now);
	if (!moved && !moves)
		v |= EL_STILL;
	if (o->refresh)
		return v | EL_KNOWN;
	return v | (moved ? EL_NEW | EL_MOVING : EL_KNOWN);
}

static void smart_record(const struct veu_chn *c, const struct veu_order *o, u32 qp,
			 u32 col, u32 row, u32 more, u32 rec[CTU_WORDS])
{
	u8 now[21], before[21];
	u32 i;

	veu_smart_classes(c, c->buf->classes[c->map_now], col, row, now);
	veu_smart_classes(c, c->buf->classes[c->map_now ^ 1], col, row, before);
	rec[2] = smart_word(o, qp, now[20], before[20]) | more;
	for (i = 0; i < 4; i++)
		rec[5 + i * 2] = smart_word(o, qp, now[16 + i], before[16 + i]) | more;
	for (i = 0; i < 16; i++)
		rec[13 + i * 2] = smart_word(o, qp, now[i], before[i]) | more;
}

/* Returns the rows of the table if its records differ, else 0 */
static u32 write_ctu_table(struct veu_chn *c, const struct veu_order *o, u32 qp)
{
	void __iomem *table = c->mem->virt + c->layout.ctu_table;
	u32 cols = veu_ctu_cols(c->cur_w), ctu_rows = DIV_ROUND_UP(c->cur_h, 64);
	bool roi = roi_any(c), special = roi || c->refresh.enable || c->smart;
	u32 key = BIT(31) | o->intra << 8 | qp;
	u32 first = o->intra || o->refresh ? 0 : EL_P;
	u32 second = EL_COMMON | qp;
	u32 rec[CTU_WORDS], row, col, x, y, i;
	u32 r16[16], r32[4], r64;

	if (!special && c->ctu_key == key)
		return 0;
	if (special)
		second |= o->intra ? EL_NO_SKIP : EL_MOVING;
	if (roi)
		roi_paint(c);

	memset(rec, 0, sizeof(rec));
	rec[0] = c->attr.codec == VEU_CODEC_H264 ? CTU_H264 : CTU_H265;
	for (row = 0; row < ctu_rows; row++) {
		u32 word1 = second | (in_refresh(c, o, row, ctu_rows) ? EL_REFRESH : 0);

		for (col = 0; col < cols; col++) {
			memset(r32, 0, sizeof(r32));
			r64 = 0;
			for (i = 0; i < 16; i++) {
				x = i % 4;
				y = i / 4;
				r16[i] = roi ? roi_at(c, col * 4 + x, row * 4 + y) : 0;
				r32[y / 2 * 2 + x / 2] = max(r32[y / 2 * 2 + x / 2], r16[i]);
				r64 = max(r64, r16[i]);
			}
			rec[1] = first | r64 << EL_ROI;
			rec[2] = word1;
			for (i = 0; i < 4; i++) {
				rec[4 + i * 2] = first | r32[i] << EL_ROI;
				rec[5 + i * 2] = word1;
			}
			for (i = 0; i < 16; i++) {
				rec[12 + i * 2] = first | r16[i] << EL_ROI;
				rec[13 + i * 2] = word1;
			}
			if (c->smart)
				smart_record(c, o, qp, col, row, word1 & EL_REFRESH, rec);
			memcpy_toio(table, rec, sizeof(rec));
			table += sizeof(rec);
		}
	}
	c->ctu_key = special ? 0 : key;
	return special ? ctu_rows : 0;
}

/* ---- the job ---- */

static u32 roi_qp(const struct veu_roi *r, s32 qp, s32 lo, s32 hi)
{
	s32 want = r->abs_qp ? r->qp : clamp(qp + r->qp, lo, hi);

	/* 6 bits with a sign */
	return clamp(want - qp, -32, 31) & 0x3f;
}

static void set_roi(u32 *job, const struct veu_chn *c, s32 qp, s32 lo, s32 hi)
{
	u8 *b = (u8 *)job + J_ROI_QP;
	u32 i;

	for (i = 1; i < 8; i++)
		b[i] = -qp & 0x3f;
	for (i = 0; i < VEU_ROIS; i++)
		if (c->roi[i].enable)
			b[roi_number(c, i)] = roi_qp(&c->roi[i], qp, lo, hi);
}

struct window {
	u32 base;		/* KiB */
	bool over;
};

static u32 rel(struct window *w, u32 phys)
{
	u32 kib = (phys >> 10) - w->base;

	if (kib >= WINDOW_KIB)
		w->over = true;
	return kib;
}

static void set_place(u32 *job, u32 at, const struct veu_chn *c,
		      const struct veu_place *p, struct window *w)
{
	u32 mem = c->mem->phys;

	set(job, at, rel(w, mem + p->luma));
	set(job, at + 4, rel(w, mem + p->chroma));
	set(job, at + 8, p->y << 10 | (rows(c) + (p->ring ? 8 : 0) - 1));
	set(job, at + 0x14, rel(w, mem + c->layout.bitmaps + p->bitmap * c->layout.bitmap_size));
}

static void set_smart(u32 *job, const struct veu_chn *c, const struct veu_order *o)
{
	bool h264 = c->attr.codec == VEU_CODEC_H264;

	if (o->refresh)
		set(job, J_REFRESH, BIT(20));
	if (o->two || o->refresh)
		set(job, J_REF_LIST, 0x210);
	if (o->two || (o->refresh && !h264))
		set(job, J_REFS, BIT(4));
	/* Molchip's sets this one for both codecs */
	job[J_H265_SLICE / 4] |= BIT(10);
	if (h264) {
		job[J_H264_SLICE / 4] |= BIT(9);
		/* The slice's first reference is the long-term picture 0 */
		if (o->refresh) {
			job[J_H264_SLICE / 4] |= BIT(4);
			set(job, J_REORDER, 2 << 2 | 1);
		}
		return;
	}
	if (o->two || o->refresh) {
		set(job, J_H265_384, BIT(9));
		job[J_H265_3A8 / 4] |= BIT(16);
	} else if (!o->intra) {
		/* One reference, where the PPS says two */
		job[J_H265_SLICE / 4] |= BIT(0);
	}
}

static void set_h264(u32 *job, const struct veu_chn *c, const struct veu_order *o,
		     u32 old_frame_num, u32 stream)
{
	bool reorder = c->ref.mode == 2 && o->base && !o->intra;

	set_words(job, h264_words, ARRAY_SIZE(h264_words));
	set(job, 0x300, c->attr.profile == 2 ? 3 : 0);
	set(job, J_H264_STREAM, stream);
	/* On an I picture Molchip's leaves the last frame_num; 0 was never tried */
	set(job, J_H264_COUNT, (o->n * 2) << 16 | (o->intra ? old_frame_num : c->frame_num));
	set(job, J_H264_SLICE, (o->intra ? 0 : BIT(0)) | BIT(1) | BIT(5) | (c->attr.profile ? BIT(3) : 0) |
	    (reorder ? BIT(4) : 0) | (c->dblk.disable ? BIT(6) : 0));
	/* The slice's first reference is not the last picture that was kept */
	if (reorder)
		set(job, J_REORDER, o->skipped << 10 | 1);
	set(job, J_REF_POC, o->intra ? 0 : (o->n - 1) * 2);
	set(job, J_POC, o->n * 2);
}

static void set_h265(u32 *job, const struct veu_chn *c, const struct veu_order *o)
{
	u32 cols = veu_ctu_cols(c->cur_w), ctu_rows = DIV_ROUND_UP(c->cur_h, 64);
	u32 last = cols * ctu_rows - 1, n = c->ref.mode ? c->ref.n : 1;

	set_words(job, h265_words, ARRAY_SIZE(h265_words));
	set(job, J_H265_CTUS, (ctu_rows - 1) << 8 | (cols - 1));
	set(job, J_H265_LAST, last);
	set(job, J_H265_LAST2, (o->intra ? 0xf0f000 : 0xf0e000) | last);
	set(job, J_H265_354, o->intra ? 0xd23 : 0xd18);
	set(job, J_H265_POC, o->n << 16 | (o->intra ? 19 : 1));
	/* The number of reference sets in the SPS, and which one it is */
	set(job, J_H265_SLICE, (n + 1) << 24 |
	    (o->intra ? 0x00ff2033 : ((o->n - 1) % n) << 16 | 0x1032));
	set(job, J_REF_POC, o->n - o->n % n);
	set(job, J_POC, o->n);
}

/*
 * The table is complete before the job starts. Molchip's starts after the first
 * row and then tells the hardware how far the table is.
 */
int veu_job(struct veu_chn *c, const struct veu_pic *pic, const struct veu_order *o,
	    u32 qp, u32 strm_off, u32 header, u32 room)
{
	bool h264 = c->attr.codec == VEU_CODEC_H264, reorder;
	const struct vrc_cfg *rc = &c->rc.cfg;
	u32 *job = c->buf->job, old_frame_num, stream, lo, hi, ctu_rows;
	struct window win = {};

	old_frame_num = (job[J_H264_COUNT / 4] & 0xffff) ?: 1;
	memset(job, 0, sizeof(c->buf->job));

	if (rc->mode == VRC_FIXQP) {
		lo = qp;
		hi = qp;
	} else {
		lo = o->intra ? rc->i_qp_min : rc->p_qp_min;
		hi = o->intra ? rc->i_qp_max : rc->p_qp_max;
	}

	stream = c->strm_mem->phys + c->strm.off + strm_off;
	win.base = min3(pic->luma, pic->chroma, c->mem->phys);
	win.base = min(win.base, stream);
	if (h264)
		win.base = min(win.base, veu_common.mem->phys);
	win.base >>= 10;
	set(job, J_BASE, win.base);

	set_words(job, common_words, ARRAY_SIZE(common_words));
	set(job, J_SIZE, (c->cur_h - 1) << 16 | (c->cur_w - 1));
	set(job, J_REFS, o->intra ? 0xff0 : 0);
	set(job, J_PICTURE, qp << 8 | (h264 || !o->intra ? BIT(6) : 0) |
	    (o->intra ? 2 : 1) << 4 | (h264 ? PIC_H264 : 0) | (o->is_ref ? PIC_REF : 0));
	reorder = h264 && c->ref.mode == 2 && o->base;
	set(job, J_REF_LIST, o->intra ? 0xff : reorder ? 0xf1 : 0xf0);
	set_roi(job, c, qp, rc->mode == VRC_FIXQP ? 0 : lo, rc->mode == VRC_FIXQP ? VEU_QP_MAX : hi);
	set(job, J_FORMAT, pic->format);
	set(job, J_DEBLOCK, 3);
	if (h264)
		set(job, J_DEBLOCK, 1 | (c->dblk.disable ? 0 : BIT(1)) |
		    (c->dblk.alpha & 0xf) << 4 | (c->dblk.beta & 0xf) << 8);

	set(job, J_IN_LUMA, rel(&win, pic->luma));
	set(job, J_IN_CHROMA, rel(&win, pic->chroma));
	set(job, J_IN_ROWS, rows(c) - 1);
	set_place(job, J_REF0, c, &o->ref, &win);
	set_place(job, J_REF1, c, o->two || o->refresh ? &o->ref2 : &o->ref, &win);
	set_place(job, J_NEW, c, &o->self, &win);
	set(job, J_CTU_TABLE, rel(&win, c->mem->phys + c->layout.ctu_table));

	set(job, J_HEADER, header / 16);
	set(job, J_HEADER2, header / 16);
	set(job, J_ROOM, (room - header) / 16);
	set(job, J_ROOM2, (room - header) / 16);
	set(job, J_ROW_QP, BIT(24) | lo << 18 | hi << 12 | (o->intra ? 2 : 3));
	set(job, J_TARGET, c->rc.target ?: c->cur_w * c->cur_h / 16);

	set(job, J_ENTROPY, veu_common.only_h265 ? 0 : VEU_ENTROPY_SIZE >> 13);
	if (h264) {
		set(job, J_STREAM, rel(&win, veu_common.mem->phys));
		set_h264(job, c, o, old_frame_num, rel(&win, stream));
	} else {
		set(job, J_STREAM, rel(&win, stream));
		set_h265(job, c, o);
	}
	if (c->smart)
		set_smart(job, c, o);
	if (win.over)
		return -ERANGE;

	ctu_rows = write_ctu_table(c, o, qp);
	if (ctu_rows)
		set(job, J_CTU_ROWS, BIT(16) | ctu_rows);
	veu_hw_tables(h264 ? VEU_TABLES_H264 : o->intra ? VEU_TABLES_H265_I : VEU_TABLES_H265_P,
		      veu_ctu_cols(c->cur_w), lo, hi);
	return 0;
}
