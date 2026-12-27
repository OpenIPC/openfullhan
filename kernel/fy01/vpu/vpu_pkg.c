// SPDX-License-Identifier: GPL-2.0
/*
 * Fills in the packages, see vpu_hw.h.
 */
#include <linux/bitfield.h>
#include <linux/bitops.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>

#include "vpu_hw.h"
#include "vpu_err.h"

/*
 * A header says which run of registers follows: the first one's word index and
 * the number of words, 64 being 0. Bit 31 is clear in the last header.
 */
#define PKG_HEAD_MORE		BIT(31)
#define PKG_HEAD_CNT		GENMASK(29, 24)
#define PKG_HEAD_REG		GENMASK(15, 0)
#define PKG_HEAD_RUN64		0xc0000000

#define PKG_BLOCK		0x42	/* 64 words, a header and an unused word */
#define PKG_FILTERS		0x26c	/* in words */
#define PKG_FILTER_BLOCKS	32
#define PKG_PALETTES		0xaac
#define PKG_LAST_HEAD		0x232a
#define PKG_REGS		0x9734

/* The runs before the filters and palettes: the header's word in the package */
static const struct pkg_run {
	u16 word;
	u32 head;
} pkg_runs[] = {
	{ 0x000, 0x81000028 }, { 0x002, 0x82000029 }, { 0x006, 0x8d00002b },
	{ 0x014, 0x8a00003f }, { 0x020, 0x8a000049 }, { 0x02c, 0xa700005c },
	{ 0x054, 0x910000a0 }, { 0x066, 0x870000b1 }, { 0x06e, 0x890000bc },
	{ 0x078, 0xb90000e0 }, { 0x0b2, 0x9100011c }, { 0x0c4, 0x9100012d },
	{ 0x0d6, 0x9100013e }, { 0x0e8, 0xa8000158 }, { 0x112, 0xa8000180 },
	{ 0x13c, 0xa80001a8 }, { 0x166, 0x830001d0 }, { 0x16a, 0x850001db },
	{ 0x170, 0x840001e8 }, { 0x176, 0x850001e0 }, { 0x17c, 0x830001e5 },
	{ 0x180, 0x8f0001ec }, { 0x190, 0x8c0001fb }, { 0x19e, 0x82002548 },
	{ 0x1a2, 0x8500254b }, { 0x1a8, 0x82002500 }, { 0x1ac, 0x8300250c },
	{ 0x1b0, 0x8200256c }, { 0x1b4, 0x8500256f }, { 0x1ba, 0x820025b4 },
	{ 0x1be, 0x940025b7 }, { 0x1d4, 0x810025cc }, { 0x1d6, 0xa3002518 },
	{ 0x1fa, 0x8200253c }, { 0x1fe, 0x810000b8 }, { 0x200, 0xa8000240 },
	{ 0x22a, 0xa8000268 }, { 0x254, 0x830000dc }, { 0x258, 0x920000c8 },
};

/* Where in the package a register is, in words; 0 if it is not there */
static u16 pkg_word[PKG_REGS / 4];

static void pkg_map_run(u32 word, u32 reg, u32 cnt)
{
	while (cnt--)
		pkg_word[reg++] = ++word;
}

/* Calls fn for each run of 64 words: the filters, then the palettes */
static void pkg_each_block(void (*fn)(const struct vpu_pkg *p, u32 word, u32 reg),
			   const struct vpu_pkg *p)
{
	u32 slot, i;

	for (i = 0; i < PKG_FILTER_BLOCKS; i++)
		fn(p, PKG_FILTERS + i * PKG_BLOCK, (VPU_FILTERS + i * 0x100) / 4);
	for (slot = 0; slot < 3; slot++)
		for (i = 0; i < PKG_FILTER_BLOCKS; i++)
			fn(p, PKG_PALETTES + (slot * PKG_FILTER_BLOCKS + i) * PKG_BLOCK,
			   (VPU_PALETTES + slot * VPU_PALETTE_CHN_STEP + i * 0x100) / 4);
}

static void pkg_map_block(const struct vpu_pkg *p, u32 word, u32 reg)
{
	pkg_map_run(word, reg, 64);
}

static void pkg_head_block(const struct vpu_pkg *p, u32 word, u32 reg)
{
	((u32 *)p->virt)[word] = PKG_HEAD_RUN64 | reg;
}

int vpu_pkg_map_init(void)
{
	u32 i;

	for (i = 0; i < ARRAY_SIZE(pkg_runs); i++)
		pkg_map_run(pkg_runs[i].word, FIELD_GET(PKG_HEAD_REG, pkg_runs[i].head),
			    FIELD_GET(PKG_HEAD_CNT, pkg_runs[i].head));
	pkg_each_block(pkg_map_block, NULL);
	return 0;
}

static u32 *pkg_reg(const struct vpu_pkg *p, u32 reg)
{
	u32 word = pkg_word[reg / 4];

	WARN_ON_ONCE(!word);
	return (u32 *)p->virt + word;
}

u32 vpu_pkg_rd(const struct vpu_pkg *p, u32 reg)
{
	return *pkg_reg(p, reg);
}

void vpu_pkg_wr(const struct vpu_pkg *p, u32 reg, u32 val)
{
	*pkg_reg(p, reg) = val;
}

void vpu_pkg_rmw(const struct vpu_pkg *p, u32 reg, u32 clear, u32 set)
{
	u32 *w = pkg_reg(p, reg);

	*w = (*w & ~clear) | set;
}

/* The mode bits that must be exactly val under the mask */
static void pkg_mode(const struct vpu_pkg *p, u32 mask, u32 val)
{
	vpu_pkg_rmw(p, VPU_MODE0, mask, val);
}

/* Same width or height for luma and chroma */
static u32 pair(u32 luma, u32 chroma)
{
	return ((luma - 1) & 0xfff) | ((chroma - 1) & 0xfff) << 16;
}

static u32 size13(u32 w, u32 h)
{
	return ((w - 1) & 0x1fff) | ((h - 1) & 0x1fff) << 16;
}

static u32 tile_bytes(u32 rate)
{
	switch (rate) {
	case VPU_RATE_TILE_192:
		return 192;
	case VPU_RATE_TILE_224:
		return 224;
	default:
		return 256;
	}
}

/* Registers of a channel's scaler */
enum {
	SC_IN_W = 0x04, SC_OUT_W = 0x08, SC_IN_H = 0x0c, SC_OUT_H = 0x10,
	SC_PHASE_X = 0x14, SC_PHASE_Y = 0x20, SC_STEP_X = 0x2c, SC_STEP_Y = 0x34,
};

static u32 sc(u32 chn)
{
	return VPU_SCALE + chn * VPU_SCALE_STEP;
}

/* A new package: headers, and filters that suit a picture of the same size */
void vpu_pkg_setup(struct vpu_regs *r, u32 noise)
{
	static const u8 level[4] = { 15, 10, 10, 15 };
	const struct vpu_pkg *p = &r->pkg[0];
	u32 *w = p->virt;
	u32 i;

	memset(w, 0, VPU_PKG_SIZE);
	for (i = 0; i < ARRAY_SIZE(pkg_runs); i++)
		w[pkg_runs[i].word] = pkg_runs[i].head;
	pkg_each_block(pkg_head_block, p);
	w[PKG_LAST_HEAD] &= ~PKG_HEAD_MORE;

	vpu_pkg_wr(p, VPU_MODE1, 0x6ff00);
	vpu_pkg_wr(p, VPU_NR_NOISE, noise);
	for (i = 0; i < ARRAY_SIZE(level); i++) {
		vpu_set_filter(r, i, 0, level[i]);
		vpu_set_filter(r, i, 1, level[i]);
	}
}

/*
 * The input is wider than what the VPU does at once: two halves, which overlap
 * by twice this many pixels.
 */
#define OVERLAP		0xc0

static int split_input(struct vpu_split *s, const struct vpu_in_cfg *c)
{
	u32 half = c->w / 2, i;

	memset(s, 0, sizeof(*s));
	s->w = c->w;
	s->h = c->h;
	if (c->w <= VPU_MAX_BLK_W) {
		s->num = 1;
		s->b[0].end = c->w - 1;
		s->b[0].w = c->w;
		s->b[0].rend = c->w - 1;
		s->b[0].rw = c->w;
		return 0;
	}
	if (half > VPU_MAX_BLK_W)
		return LLD_ERR_PARAM;

	s->num = 2;
	for (i = 0; i < 2; i++) {
		struct vpu_blk *b = &s->b[i];

		b->start = i * half;
		b->end = min(b->start + half, c->w) - 1;
		b->w = b->end - b->start + 1;
		b->rstart = i ? b->start - OVERLAP : 0;
		b->rend = min(b->start + half + OVERLAP, c->w) - 1;
		b->rw = b->rend - b->rstart + 1;
	}
	return 0;
}

/* How much of the block's input a channel's scaler takes when it does not crop */
static void set_whole_input(struct vpu_regs *r, u32 blk, u32 chn)
{
	const struct vpu_pkg *p = &r->pkg[blk];
	u32 w = r->in.b[blk].rw, h = r->in.h;
	bool half_h = r->cfg.fmt == VPU_FMT_420;

	vpu_pkg_wr(p, sc(chn) + SC_IN_W, pair(w, half_h ? w : w / 2));
	vpu_pkg_wr(p, sc(chn) + SC_IN_H, pair(h, half_h ? h / 2 : h));
}

/* Until a channel is set up it makes a picture of the input's size */
static void set_input_size(struct vpu_regs *r, u32 blk)
{
	const struct vpu_pkg *p = &r->pkg[blk];
	u32 w = r->in.b[blk].rw, h = r->in.h, c, i;

	vpu_pkg_wr(p, VPU_SCALE, 0x8888);
	for (c = 0; c < 4; c++) {
		set_whole_input(r, blk, c);
		vpu_pkg_wr(p, sc(c) + SC_OUT_W, (w - 1) & 0xfff);
		vpu_pkg_wr(p, sc(c) + SC_OUT_H, (h - 1) & 0xfff);
		for (i = 0; i < 4; i++)
			vpu_pkg_wr(p, sc(c) + SC_STEP_X + i * 4, 0x100000);
		vpu_pkg_wr(p, VPU_OUT_W + c * 4, ((w - 1) & 0x7ff) << 16);
	}
	vpu_pkg_rmw(p, VPU_FMT_CTRL, 0xf0, 0);
	vpu_pkg_rmw(p, VPU_IN_SIZE, 0x07ff07ff, ((w - 1) & 0x7ff) | ((h - 1) & 0x7ff) << 16);
}

/* How it deinterlaces */
static void set_deint(const struct vpu_pkg *p, bool on)
{
	static const u32 val[] = {	/* from 0x124; 0x12c is left alone */
		0x0001433d, 0x00001df3, 0, 0xc8182907, 0x32100f26, 0x00fa000f,
		0x07f81e0c, 0x1402c812,
	};
	u32 i;

	for (i = 0; i < ARRAY_SIZE(val); i++)
		if (i != 2)
			vpu_pkg_wr(p, VPU_DEINT + i * 4, on ? val[i] : 0);
}

/* The input's lines are compressed one by one */
static int set_input_1d(const struct vpu_pkg *p, const struct vpu_in_cfg *c)
{
	u32 units = (c->w + 127) >> 7, bytes, fmt, ctrl;

	switch (c->rate) {
	case VPU_RATE_1D_128:
		bytes = 128;
		fmt = 0;
		ctrl = 1;
		break;
	case VPU_RATE_1D_160:
		bytes = 160;
		fmt = 0x100;
		ctrl = 5;
		break;
	case VPU_RATE_1D_192:
		bytes = 192;
		fmt = 0x200;
		ctrl = 9;
		break;
	default:
		return LLD_ERR_PARAM;
	}
	vpu_pkg_rmw(p, VPU_MODE1, 0, BIT(0));
	vpu_pkg_rmw(p, VPU_FMT_CTRL, 0x30f, fmt);
	vpu_pkg_wr(p, VPU_IN_STRIDE, (units * bytes) << 16);
	vpu_pkg_wr(p, VPU_IN_1D, ctrl);
	vpu_pkg_wr(p, VPU_IN_1D_SIZE, size13(c->w, c->h));
	return 0;
}

static int set_input_fmt(const struct vpu_pkg *p, const struct vpu_in_cfg *c)
{
	/* 1904 is a picture of 1920 cut for the noise reduction */
	u32 stride = c->w == 0x770 ? 0x780 : c->w;
	u32 mode = 0;

	vpu_pkg_wr(p, VPU_IN_STRIDE, stride << 16);
	vpu_pkg_wr(p, VPU_IN_STRIDE2, stride << 16);
	set_deint(p, c->fmt == VPU_FMT_422_FIELD);
	vpu_pkg_rmw(p, VPU_IN_MODE, 0xf, 0x20 | (c->fmt == VPU_FMT_422_FIELD ? 5 : 0));
	vpu_pkg_rmw(p, VPU_MODE1, 3, 0);

	switch (c->fmt) {
	case VPU_FMT_420:
		mode = VPU_M0_IN_420;
		vpu_pkg_rmw(p, VPU_FMT_CTRL, 0xf, 10);
		break;
	case VPU_FMT_422:
		vpu_pkg_rmw(p, VPU_FMT_CTRL, 0xf, 6);
		break;
	case VPU_FMT_422_SLICE:
		vpu_pkg_rmw(p, VPU_FMT_CTRL, 0xf, 1);
		vpu_pkg_rmw(p, VPU_MODE1, 0, BIT(1));
		vpu_pkg_wr(p, VPU_IN_SLICE, 1);
		vpu_pkg_wr(p, VPU_IN_SLICE_SIZE, size13(c->w, c->h));
		break;
	case VPU_FMT_422_FIELD:
		mode = VPU_M0_IN_FIELD;
		vpu_pkg_rmw(p, VPU_FMT_CTRL, 0xf, 4);
		break;
	case VPU_FMT_422_1D:
		if (set_input_1d(p, c))
			return LLD_ERR_PARAM;
		break;
	default:
		return LLD_ERR_PARAM;
	}
	pkg_mode(p, VPU_M0_IN_420 | VPU_M0_IN_FIELD, mode);
	return 0;
}

/* A new size or format. All channels must be set up again. */
int vpu_set_input(struct vpu_regs *r, const struct vpu_in_cfg *c)
{
	struct vpu_split in;
	u32 i;
	int ret;

	ret = split_input(&in, c);
	if (ret)
		return ret;
	if (in.num > 1 && (c->fmt == VPU_FMT_422_SLICE || c->fmt == VPU_FMT_422_1D ||
			   c->fmt == VPU_FMT_422_FIELD))
		return LLD_ERR_SUPPORT;

	r->in = in;
	r->cfg = *c;
	r->nr_frames = 0;
	for (i = 0; i < in.num; i++) {
		set_input_size(r, i);
		ret = set_input_fmt(&r->pkg[i], c);
		if (ret)
			return ret;
	}
	vpu_set_effects(r, c);
	return 0;
}

/*
 * The slice compressor, of a channel or of the noise reduction's reference. A
 * slice has as many lines as fit; the rest are the vendor's constants.
 */
static void set_slice_ec(const struct vpu_pkg *p, u32 reg, u32 w, u32 h, u32 rate)
{
	static const u32 table[] = {
		0x47382312, 0x746c6255, 0x007b7977, 0x31202020, 0x52424141,
		0x63535252, 0xfcfe0002, 0xf6f8fafa, 0xf4f6f6f6, 0, 0x77654433,
	};
	u32 ratio = 100000 / rate;
	u32 mb = clamp(512000 / ratio, 0x84u, 0x200u);
	u32 used = w * 16000 / ratio;
	u32 fill = used > 0x2000 ? 0xc00 : clamp(0x2000 - used, 0x400u, 0xc00u);
	u32 slice = max(h * ((w + 31) >> 5) / (0x2000 - fill), 1u);
	u32 i;

	vpu_pkg_wr(p, reg + 0x00, 1);
	vpu_pkg_wr(p, reg + 0x04, size13(w, h));
	vpu_pkg_wr(p, reg + 0x0c, mb | (mb * 3 / 4) << 16);
	vpu_pkg_wr(p, reg + 0x10, 0xa0 << 24 | 0x3c << 16 | 0xa0);
	vpu_pkg_wr(p, reg + 0x14, 0x33 << 24 | 0x18 << 16 | 2 << 8 | 4);
	vpu_pkg_wr(p, reg + 0x18, 3 << 24 | 0x1a << 16 | 2 << 8 | 3);
	vpu_pkg_wr(p, reg + 0x1c, 100 << 24 | 0x20 << 16 | 0x78 << 8 | 0x30);
	vpu_pkg_wr(p, reg + 0x20, slice & 0xff);
	for (i = 0; i < ARRAY_SIZE(table); i++)
		vpu_pkg_wr(p, reg + 0x24 + i * 4, table[i]);
	vpu_pkg_wr(p, reg + 0x50, mb << 16 | fill);
	vpu_pkg_wr(p, reg + 0x60, 0x14 << 16 | (mb < 0xaa ? 8 : 5));
}

/* A module is turned on: true if it was off, and needs its defaults */
static bool turned_on(u32 mode, u32 bit, bool on)
{
	return on && !(mode & bit);
}

void vpu_set_effects(struct vpu_regs *r, const struct vpu_in_cfg *c)
{
	bool field = c->fmt == VPU_FMT_422_FIELD;
	bool purple = c->purple && !r->purple;
	u32 i;

	r->cfg = *c;
	r->purple = c->purple;
	r->nr_frames = 0;
	for (i = 0; i < r->in.num; i++) {
		const struct vpu_pkg *p = &r->pkg[i];
		u32 mode = vpu_pkg_rd(p, VPU_MODE0), w = r->in.b[i].rw;

		vpu_pkg_rmw(p, VPU_IN_MODE, 0xf00, (c->nr_idx[i] & 0xf) << 8);
		vpu_pkg_wr(p, VPU_NR, 1);
		vpu_pkg_rmw(p, VPU_MODE1, 0xc, c->nr ? 0xc : 0);
		if (c->nr) {
			vpu_tune_default(p, VPU_TUNE_NR, field, w);
			set_slice_ec(p, VPU_NR_REF_EC, w, r->in.h, VPU_RATE_SLICE);
			vpu_pkg_wr(p, VPU_NR_REF_DC, 1);
			vpu_pkg_wr(p, VPU_NR_REF_DC_SIZE, size13(w, r->in.h));
		}
		if (turned_on(mode, VPU_M0_APC, c->apc))
			vpu_tune_default(p, VPU_TUNE_APC, field, w);
		if (turned_on(mode, VPU_M0_APC, c->apc) || !c->apc)
			vpu_tune_default(p, VPU_TUNE_IE, field, w);
		/* Off until its settings are given, as in the vendor's module */
		if (purple)
			vpu_tune_default(p, VPU_TUNE_PURPLE, field, w);
		if (turned_on(mode, VPU_M0_CHROMA, c->chroma))
			vpu_pkg_wr(p, VPU_CHROMA, 0);
		if (turned_on(mode, VPU_M0_LC, c->lc))
			vpu_tune_default(p, VPU_TUNE_LC, field, w);
		vpu_default_gamma(p);
		if (c->hist)
			vpu_default_hist(p, r->in.num, c->w, c->h);
		pkg_mode(p, VPU_M0_NR | VPU_M0_APC | VPU_M0_PURPLE | VPU_M0_GAMMA |
			 VPU_M0_CHROMA | VPU_M0_LC | VPU_M0_HIST,
			 (c->nr ? VPU_M0_NR : 0) | (c->apc ? VPU_M0_APC : 0) |
			 (c->purple ? mode & VPU_M0_PURPLE : 0) | (c->gamma ? VPU_M0_GAMMA : 0) |
			 (c->chroma ? VPU_M0_CHROMA : 0) | (c->lc ? VPU_M0_LC : 0) |
			 (c->hist ? VPU_M0_HIST : 0));
	}
}

/*
 * The part of the input is in one half or in both. The channel's picture is cut
 * where the input is.
 */
static int split_crop(struct vpu_split *s, const struct vpu_split *in,
		      const struct vpu_crop *c, u32 align)
{
	struct vpu_blk *b0 = &s->b[0], *b1 = &s->b[1];
	u32 half = in->b[0].w, first, cut;

	b0->crop = *c;
	b1->crop = *c;
	if (ALIGN(c->x + c->w, 2) <= half) {
		b0->w = s->w;
		b0->out_w = s->w;
		b0->logo_end = s->w - 1;
		memset(&b1->crop, 0, sizeof(b1->crop));
		b1->skip = true;
		b1->logo_start = 0;
		b1->logo_end = 0;
		return 0;
	}
	if (ALIGN(c->x, 2) >= half) {
		memset(&b0->crop, 0, sizeof(b0->crop));
		b0->logo_start = 0;
		b0->logo_end = 0;
		b1->w = s->w;
		b1->out_w = s->w;
		b1->out_start = 0;
		b1->logo_start = 0;
		b1->logo_end = s->w - 1;
		b1->crop.x = c->x - in->b[1].rstart;
		return 0;
	}
	first = in->b[0].end - c->x + 1;
	cut = ALIGN(first * s->w / c->w, max(align, 32u));
	if (cut >= s->w)
		return LLD_ERR_PARAM;
	b0->w = cut;
	b0->out_w = cut;
	b0->logo_end = cut - 1;
	b0->crop.w = first;
	b1->w = s->w - cut;
	b1->out_w = s->w - cut;
	b1->out_start = cut;
	b1->logo_start = cut;
	b1->crop.x = in->b[1].start - in->b[1].rstart;
	b1->crop.w = c->w - first;
	return 0;
}

static int split_output(struct vpu_split *s, const struct vpu_split *in, u32 w, u32 h,
			u32 align, const struct vpu_crop *crop)
{
	u32 half = w / in->num, i;

	memset(s, 0, sizeof(*s));
	s->num = in->num;
	s->w = w;
	s->h = h;
	if (half <= align || half > VPU_MAX_BLK_W)
		return LLD_ERR_PARAM;

	for (i = 0; i < s->num; i++) {
		const struct vpu_blk *ib = &in->b[i];
		struct vpu_blk *b = &s->b[i];

		b->start = i ? ALIGN_DOWN(half, align) : 0;
		b->end = i == s->num - 1 ? w - 1 : ALIGN(half, align) - 1;
		b->rstart = ALIGN(ib->rstart * w / in->w, 2);
		b->rend = min(ALIGN(w * (ib->rend + 1) / in->w, 2), w) - 1;
		if (b->start < b->rstart || b->end > b->rend || b->end <= b->start)
			return LLD_ERR_PARAM;
		b->w = b->end - b->start + 1;
		b->rw = b->rend - b->rstart + 1;
		b->out_w = b->rw;
		b->out_h = h;
		b->out_start = b->start;
		b->logo_start = b->start;
		b->logo_end = b->end;
	}
	if (crop->en && crop->w && crop->h) {
		if (s->num == 1)
			s->b[0].crop = *crop;
		else if (split_crop(s, in, crop, align))
			return LLD_ERR_PARAM;
	}
	for (i = 0; i < s->num; i++)
		if (s->b[i].out_w > VPU_MAX_BLK_W)
			return LLD_ERR_PARAM;
	return 0;
}

static u32 scale_step(u32 in, u32 out)
{
	return ((in * 0x80000 + out / 4) / (out / 2)) & 0x3ffffff;
}

/* Which part of the block's input the channel takes, and how it scales it */
static void set_scaler(struct vpu_regs *r, u32 blk, u32 chn)
{
	const struct vpu_pkg *p = &r->pkg[blk];
	const struct vpu_split *out = &r->out[chn];
	const struct vpu_blk *b = &out->b[blk], *ib = &r->in.b[blk];
	u32 base = sc(chn), step_x, step_y, x, x2, y = 0, i;

	if (b->crop.en) {
		step_x = scale_step(b->crop.w, b->w);
		step_y = scale_step(b->crop.h, out->h);
		vpu_pkg_wr(p, base + SC_IN_W, pair(b->crop.w, b->crop.w / 2));
		vpu_pkg_wr(p, base + SC_IN_H, pair(b->crop.h, b->crop.h));
		x = b->crop.x << 20;
		x2 = (b->crop.x & 0xfff) << 19;
		y = b->crop.y << 20;
	} else {
		step_x = scale_step(ib->rw, b->rw);
		step_y = scale_step(r->in.h, out->h);
		set_whole_input(r, blk, chn);
		x = 0;
		if (blk) {
			u32 s = ((r->in.w >> 4) << 21) / (out->w >> 4);

			x = b->start * ((s + 1) >> 1) - (ib->rstart << 20);
		}
		x2 = x >> 1;
	}
	vpu_pkg_wr(p, base + SC_PHASE_X, x);
	vpu_pkg_wr(p, base + SC_PHASE_X + 4, x2);
	vpu_pkg_wr(p, base + SC_PHASE_X + 8, x2);
	for (i = 0; i < 3; i++)
		vpu_pkg_wr(p, base + SC_PHASE_Y + i * 4, y);
	for (i = 0; i < 2; i++) {
		vpu_pkg_wr(p, base + SC_STEP_X + i * 4, step_x);
		vpu_pkg_wr(p, base + SC_STEP_Y + i * 4, step_y);
	}
	vpu_pkg_wr(p, base + SC_OUT_W, (b->out_w - 1) & 0xfff);
	vpu_pkg_wr(p, base + SC_OUT_H, (b->out_h - 1) & 0xfff);
	vpu_pkg_wr(p, VPU_OUT_W + chn * 4, ((b->w - 1) & 0x7ff) << 16);
}

/* The picture's address registers: luma, its stride, chroma, its stride */
static u32 out_regs(u32 chn)
{
	static const u16 reg[VPU_CHNS] = { 0x7b0, 0x7c0, 0x7d4, 0x7ec, 0x7fc };

	return reg[chn];
}

static void set_strides(const struct vpu_pkg *p, u32 chn, const struct vpu_out_cfg *c)
{
	u32 s = c->global ? c->global_w :
		ALIGN(c->rate == VPU_RATE_NONE ? c->stride : c->w, 8);
	u32 reg = out_regs(chn), luma = s, chroma = s;

	if (c->fmt == VPU_FMT_420_MB) {
		luma = s * 16;
		chroma = s * 8;
	} else if (c->fmt == VPU_FMT_420_TILE) {
		luma = ((c->w + 63) >> 6) * tile_bytes(c->rate);
	}
	vpu_pkg_wr(p, reg + 4, luma << 16);
	vpu_pkg_wr(p, reg + 12, chroma << 16);
	if (chn == 2)
		vpu_pkg_wr(p, reg + 20, (c->rgb_mode == VPU_RGB_PACKED ? s * 3 : s) << 16);
}

/* The small pictures and the means, all made from channel 0 */
static void set_chn0_extra(const struct vpu_pkg *p, const struct vpu_out_cfg *c)
{
	u32 cols;

	vpu_pkg_wr(p, VPU_BGM_STRIDE, ALIGN(c->w >> 3, 8) << 16);
	vpu_pkg_wr(p, VPU_CPY_STRIDE, ALIGN(c->w >> 4, 8) << 16);
	if (c->mean_ratio) {
		cols = c->w / c->mean_ratio;
		vpu_pkg_wr(p, VPU_MEAN_LUMA_STRIDE, ALIGN_DOWN(cols, 8) << 16);
		vpu_pkg_wr(p, VPU_MEAN_CHROMA_STRIDE, ALIGN(cols * 2, 8) << 16);
		vpu_pkg_wr(p, VPU_MEAN_MODE,
			   c->mean_ratio == 16 ? 0 : c->mean_ratio == 8 ? 1 : 2);
	}
	if (c->bgm)
		vpu_pkg_wr(p, VPU_BGM_CTRL, 2);
}

/* Channel 4 has a scaler of its own, without filters */
static void set_chn4_size(struct vpu_regs *r, u32 blk, const struct vpu_out_cfg *c)
{
	const struct vpu_pkg *p = &r->pkg[blk];

	vpu_pkg_wr(p, VPU_C4_SIZE, ((c->w - 1) & 0x7ff) | ((c->h - 1) & 0x7ff) << 16);
	vpu_pkg_wr(p, VPU_C4_STEP_X, (((r->in.w << 21) / c->w) & 0xffffff) << 2);
	vpu_pkg_wr(p, VPU_C4_STEP_Y, (((r->in.h << 21) / c->h) & 0xffffff) << 2);
}

/* Tiles of 64 pixels, each compressed to the same size */
static int set_tile_ec(struct vpu_regs *r, u32 blk, u32 chn, const struct vpu_out_cfg *c)
{
	const struct vpu_pkg *p = &r->pkg[blk];
	u32 reg = chn ? VPU_TILE_SUB : VPU_TILE_MAIN, w = r->out[chn].b[blk].w;
	u32 code = (tile_bytes(c->rate) - 192) / 32;

	if (w & 1 || w < 0xb0 || w > VPU_MAX_BLK_W || c->h & 3 || c->h > 0x870)
		return LLD_ERR_PARAM;
	if (chn) {
		vpu_pkg_rmw(p, VPU_MODE1, 0, BIT(5));
		vpu_pkg_rmw(p, VPU_FMT_CTRL, 0xc0000, code << 18);
	} else {
		vpu_pkg_rmw(p, VPU_MODE1, BIT(16), BIT(4));
		vpu_pkg_rmw(p, VPU_FMT_CTRL, 0x30000, code << 16);
	}
	vpu_pkg_wr(p, reg + 0x00, code << 2 | 1);
	vpu_pkg_wr(p, reg + 0x04, size13(w, c->h));
	vpu_pkg_wr(p, reg + 0x0c, 0x01000000);
	vpu_pkg_wr(p, reg + 0x10, 0x008000c0);
	vpu_pkg_wr(p, reg + 0x14, 0x02040002);
	vpu_pkg_wr(p, reg + 0x18, 0x04100405);
	vpu_pkg_wr(p, reg + 0x1c, 0x00000010);
	return 0;
}

static int set_compressor(struct vpu_regs *r, u32 blk, u32 chn, const struct vpu_out_cfg *c)
{
	const struct vpu_pkg *p = &r->pkg[blk];

	if (c->fmt == VPU_FMT_420_TILE)
		return chn < 2 ? set_tile_ec(r, blk, chn, c) : LLD_ERR_SUPPORT;
	if (c->fmt != VPU_FMT_422_SLICE)
		return 0;
	if (c->rate < 40 || c->rate > 70 || c->w & 1 || c->w < 0xa0)
		return LLD_ERR_PARAM;
	if (chn == 0)
		vpu_pkg_rmw(p, VPU_MODE1, 0x100c0, BIT(16));
	else
		vpu_pkg_rmw(p, VPU_MODE1, 0x10040, BIT(7));
	set_slice_ec(p, VPU_SLICE_EC, c->w, c->h, c->rate);
	return 0;
}

static void set_output_fmt(const struct vpu_pkg *p, u32 chn, const struct vpu_out_cfg *c)
{
	bool is422 = c->fmt == VPU_FMT_422 || c->fmt == VPU_FMT_422_SLICE;
	bool plain = c->fmt != VPU_FMT_422_SLICE && c->fmt != VPU_FMT_420_TILE;
	bool mb = c->fmt == VPU_FMT_420_MB;
	u32 rgb;

	switch (chn) {
	case 0:
		vpu_pkg_rmw(p, VPU_FMT_CTRL, BIT(24), mb ? BIT(24) : 0);
		pkg_mode(p, BIT(20), is422 ? 0 : BIT(20));
		if (plain)
			vpu_pkg_rmw(p, VPU_MODE1, BIT(16) | BIT(4), 0);
		else if (is422)
			vpu_pkg_rmw(p, VPU_MODE1, BIT(4), 0);
		break;
	case 1:
		vpu_pkg_rmw(p, VPU_FMT_CTRL, BIT(25), mb ? BIT(25) : 0);
		pkg_mode(p, BIT(21), is422 ? 0 : BIT(21));
		if (plain)
			vpu_pkg_rmw(p, VPU_MODE1, BIT(5), 0);
		break;
	case 2:
		rgb = c->rgb_mode == VPU_RGB_PACKED ? BIT(1) : 0;
		pkg_mode(p, BIT(31), is422 ? 0 : BIT(31));
		if (c->fmt == VPU_FMT_RGB)
			vpu_pkg_rmw(p, VPU_RGB_MODE, 0x33, rgb | BIT(4));
		else
			vpu_pkg_rmw(p, VPU_RGB_MODE, 0x32, rgb | BIT(0));
		break;
	case 3:
		if (plain)
			vpu_pkg_rmw(p, VPU_MODE1, BIT(7), 0);
		break;
	}
}

int vpu_set_output(struct vpu_regs *r, u32 chn, const struct vpu_out_cfg *c)
{
	bool split = r->in.num > 1;
	u32 align = c->fmt == VPU_FMT_420_TILE && split ? 64 : 2, i;
	struct vpu_split s;
	int ret;

	if (c->fmt == VPU_FMT_422_SLICE) {
		/* Two halves would be two streams */
		if (split || (r->slice_chn >= 0 && r->slice_chn != chn))
			return LLD_ERR_SUPPORT;
	}
	ret = split_output(&s, &r->in, c->w, c->h, align, &c->crop);
	if (ret)
		return ret;

	r->out[chn] = s;
	if (c->fmt == VPU_FMT_422_SLICE)
		r->slice_chn = chn;
	else if (r->slice_chn == chn)
		r->slice_chn = -1;
	if (chn == 0)
		r->mean_ratio = c->mean_ratio;
	for (i = 0; i < s.num; i++) {
		const struct vpu_pkg *p = &r->pkg[i];

		if (chn == 4)
			set_chn4_size(r, i, c);
		else
			set_scaler(r, i, chn);
		if (chn == 0)
			set_chn0_extra(p, c);
		set_strides(p, chn, c);
		ret = set_compressor(r, i, chn, c);
		if (ret)
			return ret;
		set_output_fmt(p, chn, c);
	}
	return 0;
}

void vpu_enable_output(struct vpu_regs *r, u32 chn, bool on)
{
	static const u32 bits[VPU_CHNS] = {
		BIT(22) | BIT(9), BIT(23) | BIT(10), BIT(28) | BIT(11),
		BIT(29) | BIT(12), BIT(30),
	};
	u32 i;

	for (i = 0; i < r->in.num; i++) {
		bool en = on && !r->out[chn].b[i].skip;

		pkg_mode(&r->pkg[i], bits[chn], en ? bits[chn] : 0);
		if (chn == 4)
			vpu_pkg_rmw(&r->pkg[i], VPU_MODE1, BIT(19) | BIT(20),
				    en ? BIT(19) | BIT(20) : 0);
	}
}

void vpu_enable_module(struct vpu_regs *r, u32 mods, bool on)
{
	u32 i;

	for (i = 0; i < r->in.num; i++)
		pkg_mode(&r->pkg[i], mods, on ? mods : 0);
}

void vpu_set_input_addr(struct vpu_regs *r, u32 luma, u32 chroma)
{
	u32 i;

	for (i = 0; i < r->in.num; i++) {
		vpu_pkg_wr(&r->pkg[i], VPU_IN_LUMA, luma + r->in.b[i].rstart);
		vpu_pkg_wr(&r->pkg[i], VPU_IN_CHROMA, chroma + r->in.b[i].rstart);
	}
}

/*
 * Deinterlacing: this picture's two fields and the last one's second field. The
 * VPU reads what it found out about each line from one buffer and writes it to
 * the other.
 */
void vpu_set_input_fields(struct vpu_regs *r, u32 old_bottom, u32 top, u32 bottom,
			  u32 chroma, const u32 line[2])
{
	const struct vpu_pkg *p = &r->pkg[0];

	vpu_pkg_rmw(p, VPU_DEINT, 0, 0x4000);
	vpu_pkg_wr(p, VPU_IN_LUMA, old_bottom);
	vpu_pkg_wr(p, VPU_IN_LUMA2, top);
	vpu_pkg_wr(p, VPU_IN_CHROMA, chroma);
	vpu_pkg_wr(p, VPU_IN_CHROMA2, bottom);
	vpu_pkg_wr(p, VPU_DEINT_LINE0, line[0]);
	vpu_pkg_wr(p, VPU_DEINT_LINE1, line[1]);
}

void vpu_set_output_addr(struct vpu_regs *r, u32 chn, const struct vpu_out_cfg *c,
			 const u32 addr[3])
{
	u32 reg = out_regs(chn), i;

	for (i = 0; i < r->in.num; i++) {
		const struct vpu_pkg *p = &r->pkg[i];
		u32 x = r->out[chn].b[i].out_start, luma = x, chroma = x;

		if (c->fmt == VPU_FMT_420_MB) {
			luma = x * 16;
			chroma = x * 8;
		} else if (c->fmt == VPU_FMT_420_TILE) {
			luma = ((x + 63) >> 6) * tile_bytes(c->rate);
			chroma = luma;
		}
		vpu_pkg_wr(p, reg, addr[0] + luma);
		vpu_pkg_wr(p, reg + 8, addr[1] + chroma);
		if (chn == 2)
			vpu_pkg_wr(p, reg + 16, addr[2] +
				   (c->rgb_mode == VPU_RGB_PACKED ? x * 3 : x));
	}
}

void vpu_set_bgm_addr(struct vpu_regs *r, u32 addr)
{
	u32 i;

	for (i = 0; i < r->in.num; i++)
		vpu_pkg_wr(&r->pkg[i], VPU_BGM_ADDR,
			   addr + ALIGN_DOWN(r->out[0].b[i].start >> 3, 2));
}

void vpu_set_cpy_addr(struct vpu_regs *r, u32 addr)
{
	u32 i;

	for (i = 0; i < r->in.num; i++)
		vpu_pkg_wr(&r->pkg[i], VPU_CPY_ADDR, addr + (r->in.b[i].start >> 4));
}

/* How different two pictures must be, in steps of the last ones' difference */
void vpu_set_cpy_level(struct vpu_regs *r, u32 level)
{
	static const u16 th[] = { 375, 625, 875, 1125, 1625, 3000 };
	u32 i, k;

	for (i = 0; i < r->in.num; i++)
		for (k = 0; k < 3; k++)
			vpu_pkg_wr(&r->pkg[i], VPU_CPY_TH + k * 4,
				   (level * th[k * 2] / 1000 & 0xffff) |
				   level * th[k * 2 + 1] / 1000 << 16);
}

void vpu_set_mean_addr(struct vpu_regs *r, u32 luma, u32 chroma, u32 ratio)
{
	u32 i, x;

	for (i = 0; i < r->in.num; i++) {
		x = ALIGN(r->out[0].b[i].start / ratio, 2);
		vpu_pkg_wr(&r->pkg[i], VPU_MEAN_LUMA, luma + x);
		vpu_pkg_wr(&r->pkg[i], VPU_MEAN_CHROMA, chroma + x * 2);
	}
}

void vpu_set_hist_addr(struct vpu_regs *r, u32 addr)
{
	u32 i;

	for (i = 0; i < r->in.num; i++)
		vpu_pkg_wr(&r->pkg[i], VPU_HIST_ADDR, addr);
}

void vpu_set_nr_addr(struct vpu_regs *r, u32 diff)
{
	u32 i;

	for (i = 0; i < r->in.num; i++) {
		vpu_pkg_wr(&r->pkg[i], VPU_NR_DIFF,
			   diff + (i ? r->in.b[0].rw * r->in.h * 2 / 16 : 0));
	}
}

void vpu_set_nr_ref(struct vpu_regs *r, const u32 old[], const u32 new[])
{
	u32 i;

	for (i = 0; i < r->in.num; i++) {
		vpu_pkg_wr(&r->pkg[i], VPU_NR_OLD, old[i]);
		vpu_pkg_wr(&r->pkg[i], VPU_NR_NEW, new[i]);
		vpu_pkg_rmw(&r->pkg[i], VPU_NR, VPU_NR_FIRST,
			    r->nr_frames ? 0 : VPU_NR_FIRST);
	}
	r->nr_frames++;
}

void vpu_set_filter(struct vpu_regs *r, u32 chn, u32 vertical, u32 level)
{
	u32 reg = VPU_FILTERS + chn * VPU_FILTER_CHN_STEP + vertical * 0x400, b, i;

	for (b = 0; b < VPU_BLKS; b++) {
		if (!r->pkg[b].virt)
			continue;
		for (i = 0; i < VPU_FILTER_WORDS; i++) {
			vpu_pkg_wr(&r->pkg[b], reg + i * 4, vpu_scaler_filter[level][i]);
			vpu_pkg_wr(&r->pkg[b], reg + 0x200 + i * 4, vpu_scaler_filter[level][i]);
		}
	}
	r->level[chn][vertical] = level;
}

u32 vpu_auto_filter(u32 in, u32 out, u32 vertical)
{
	u32 i = out ? max(in * 10 / out, 10u) - 10 : 0;

	if (in < 541)
		return vpu_scaler_auto_540[min(i, ARRAY_SIZE(vpu_scaler_auto_540) - 1)][vertical];
	return vpu_scaler_auto_1080[min(i, ARRAY_SIZE(vpu_scaler_auto_1080) - 1)][vertical];
}

/* Masks and logos are on channels 0, 1 and 3 */
static u32 overlay_slot(u32 chn)
{
	return min(chn, 2u);
}

void vpu_set_mask(struct vpu_regs *r, u32 chn, const struct vpu_mask *m)
{
	const struct vpu_split *s = &r->out[chn];
	u32 slot = overlay_slot(chn), reg = VPU_MASK0 + slot * VPU_MASK_STEP, i, k;

	for (i = 0; i < s->num; i++) {
		const struct vpu_pkg *p = &r->pkg[i];
		u32 from = s->b[i].rstart, to = s->b[i].rend, on = 0;

		for (k = 0; k < VPU_RECTS; k++) {
			u32 x0 = m->rect[k].x, x1 = x0 + m->rect[k].w;
			u32 y0 = m->rect[k].y, y1 = y0 + m->rect[k].h;

			if (!m->en[k] || x1 < from || x0 > to)
				continue;
			on |= BIT(k);
			x0 = max(x0, from) - from;
			x1 = min(x1, to) - from;
			vpu_pkg_wr(p, reg + 4 + k * 8, (x0 / 2 & 0x7ff) | (x1 / 2 & 0x7ff) << 16);
			vpu_pkg_wr(p, reg + 8 + k * 8, (y0 / 2 & 0x7ff) | (y1 / 2 & 0x7ff) << 16);
		}
		vpu_pkg_wr(p, reg, !on ? 0 : on | (m->mode & 1) << 8 | (m->size & 1) << 9 |
			   (m->color >> 4 & 0xf) << 24 | (m->color >> 12 & 0xf) << 20 |
			   (m->color >> 20 & 0xf) << 16);
		pkg_mode(p, BIT(13 + slot), on ? BIT(13 + slot) : 0);
	}
}

/* The SDK's numbers of the logo formats; -1 for others */
int vpu_logo_fmt(u32 fmt)
{
	switch (fmt) {
	case 0 ... 3:
		return VPU_FMT_1BPP + fmt;
	case 5:
		return VPU_FMT_4444;
	case 7:
		return VPU_FMT_565;
	case 8:
		return VPU_FMT_1555;
	case 10:
		return VPU_FMT_8888;
	default:
		return -1;
	}
}

u32 vpu_logo_bits(int fmt)
{
	if (fmt <= VPU_FMT_8BPP)
		return 1 << (fmt - VPU_FMT_1BPP);
	return fmt == VPU_FMT_8888 ? 32 : 16;
}

void vpu_set_logo(struct vpu_regs *r, u32 chn, const struct vpu_logo *l)
{
	const struct vpu_split *s = &r->out[chn];
	u32 slot = overlay_slot(chn), all, i, k;
	u32 base = VPU_LOGO0 + slot * VPU_LOGO_CHN_STEP, reg = base + l->idx * VPU_LOGO_STEP;
	int fmt = vpu_logo_fmt(l->fmt);

	for (i = 0; i < s->num; i++) {
		const struct vpu_pkg *p = &r->pkg[i];
		const struct vpu_blk *b = &s->b[i];
		u32 x0 = max(l->x, b->logo_start), x1 = min(l->x + l->w, b->logo_end + 1);
		u32 h = l->y < s->h ? min(l->h, s->h - l->y) : 0;
		u32 depth, sub = 0, bit;

		if (!l->en || fmt < 0 || b->skip || b->logo_end <= b->logo_start ||
		    x1 <= x0 || !h) {
			vpu_pkg_rmw(p, reg, BIT(30), 0);
		} else {
			if (fmt <= VPU_FMT_8BPP) {
				depth = fmt - VPU_FMT_1BPP;
			} else if (fmt == VPU_FMT_8888) {
				depth = 5;
			} else {
				depth = 4;
				sub = fmt == VPU_FMT_565 ? 1 : fmt == VPU_FMT_1555 ? 2 : 3;
			}
			bit = (l->cut_x + x0 - l->x) * vpu_logo_bits(fmt);
			vpu_pkg_wr(p, reg, BIT(30) | (l->rgb_mode & 1) << 29 | depth << 24 |
				   (bit & 7) << 16 | (l->stride & 0xffff));
			vpu_pkg_wr(p, reg + 4, (l->key & 0xffff) | (l->alpha & 0xff) << 16 |
				   sub << 24 | (l->key_en & 1) << 27 | (l->alpha_en & 1) << 28);
			vpu_pkg_wr(p, reg + 8, l->phys + l->cut_y * l->stride + bit / 8);
			vpu_pkg_wr(p, reg + 12, pair(x1 - x0, h));
			vpu_pkg_wr(p, reg + 16, ((x0 - b->logo_start) >> 1 & 0xfff) |
				   (l->y >> 1 & 0xfff) << 16);
		}
		for (k = 0, all = 0; k < VPU_RECTS; k++)
			all |= vpu_pkg_rd(p, base + k * VPU_LOGO_STEP);
		k = slot == 2 ? 19 : 16 + slot;
		pkg_mode(p, BIT(k), all & BIT(30) ? BIT(k) : 0);
	}
}

void vpu_set_palette(struct vpu_regs *r, u32 slot, u32 idx, u32 half, const u32 *color)
{
	u32 reg = VPU_PALETTES + slot * VPU_PALETTE_CHN_STEP + idx * VPU_PALETTE_STEP +
		half * 0x200;
	u32 b, i;

	for (b = 0; b < VPU_BLKS; b++)
		for (i = 0; r->pkg[b].virt && i < 128; i++)
			vpu_pkg_wr(&r->pkg[b], reg + i * 4, color[i]);
}
