// SPDX-License-Identifier: GPL-2.0
/*
 * The picture controls: noise reduction, sharpness (APC), purple fringes, local
 * chroma, colour. What the numbers do is not documented; the defaults are what
 * Molchip's vpu.ko (GPL v2) sets.
 */
#include <linux/bits.h>
#include <linux/kernel.h>

#include "vpu_hw.h"
#include "vpu_err.h"

/* Bits src.. of a parameter word are the field shift.. of a register */
struct tune_field {
	u8 word, src;
	u16 reg;
	u8 shift, width;
};

struct tune_map {
	const struct tune_field *f;
	u32 cnt, words;
	bool check;		/* the vendor's module checks the ranges */
};

static const struct tune_field nr_fields[] = {
	{ 0, 0, 0x1d4, 0, 8 }, { 1, 0, 0x170, 24, 8 }, { 2, 0, 0x1a8, 10, 10 },
	{ 3, 0, 0x1a8, 20, 10 }, { 4, 0, 0x1ac, 16, 11 }, { 5, 0, 0x1b0, 0, 11 },
	{ 6, 0, 0x1b4, 0, 12 }, { 7, 0, 0x1b4, 16, 12 }, { 8, 0, 0x174, 0, 9 },
	{ 9, 0, 0x1d4, 20, 9 }, { 10, 0, 0x188, 0, 10 }, { 11, 0, 0x1d4, 8, 8 },
};

/* The last two words hold two numbers each */
static const struct tune_field apc_fields[] = {
	{ 0, 0, 0x280, 0, 8 }, { 1, 0, 0x280, 8, 8 },
	{ 2, 0, 0x2bc, 16, 8 }, { 2, 16, 0x2bc, 24, 8 },
	{ 3, 0, 0x29c, 16, 8 }, { 3, 16, 0x29c, 24, 8 },
};

static const struct tune_field purple_fields[] = {
	{ 0, 0, 0x2c4, 0, 1 }, { 1, 0, 0x2c4, 2, 1 }, { 2, 0, 0x2c4, 4, 4 },
	{ 3, 0, 0x2c4, 8, 2 }, { 4, 0, 0x2c8, 0, 8 }, { 5, 0, 0x2c8, 8, 8 },
	{ 6, 0, 0x2cc, 0, 10 }, { 7, 0, 0x2cc, 10, 10 }, { 8, 0, 0x2cc, 20, 10 },
	{ 9, 0, 0x2d0, 0, 10 }, { 10, 0, 0x2d0, 10, 10 }, { 11, 0, 0x2d0, 20, 10 },
	{ 12, 0, 0x2d4, 0, 10 }, { 13, 0, 0x2d4, 10, 10 }, { 14, 0, 0x2d4, 20, 10 },
	{ 15, 0, 0x2d8, 0, 10 }, { 16, 0, 0x2d8, 10, 10 }, { 17, 0, 0x2dc, 0, 10 },
	{ 18, 0, 0x2dc, 10, 10 },
};

#define LC_FIELDS(w, r)								\
	{ (w), 0, (r), 0, 17 }, { (w) + 1, 0, (r), 18, 14 },			\
	{ (w) + 2, 0, (r) + 4, 0, 17 }, { (w) + 3, 0, (r) + 4, 20, 2 },		\
	{ (w) + 4, 0, (r) + 4, 24, 2 }, { (w) + 5, 0, (r) + 4, 28, 2 },		\
	{ (w) + 6, 0, (r) + 8, 0, 15 }, { (w) + 7, 0, (r) + 8, 16, 15 }

static const struct tune_field lc_fields[] = {
	LC_FIELDS(0, 0x2f0), LC_FIELDS(8, 0x2fc), LC_FIELDS(16, 0x308),
};

static const struct tune_field ie_fields[] = {
	{ 0, 0, 0x370, 0, 8 }, { 1, 0, 0x370, 8, 8 }, { 2, 0, 0x374, 0, 9 },
	{ 3, 0, 0x374, 16, 9 }, { 4, 0, 0x378, 0, 10 },
};

static const struct tune_map tune_maps[] = {
	[VPU_TUNE_NR]	  = { nr_fields, ARRAY_SIZE(nr_fields), 12, true },
	[VPU_TUNE_APC]	  = { apc_fields, ARRAY_SIZE(apc_fields), 4, true },
	[VPU_TUNE_PURPLE] = { purple_fields, ARRAY_SIZE(purple_fields), 19, false },
	[VPU_TUNE_LC]	  = { lc_fields, ARRAY_SIZE(lc_fields), 24, false },
	[VPU_TUNE_IE]	  = { ie_fields, ARRAY_SIZE(ie_fields), 5, false },
};

int vpu_tune_check(enum vpu_tune t, const u32 *val)
{
	const struct tune_map *m = &tune_maps[t];
	u32 i;

	if (!m->check)
		return 0;
	for (i = 0; i < m->cnt; i++) {
		const struct tune_field *f = &m->f[i];
		u32 v = val[f->word];

		/* A word with two numbers */
		if (t == VPU_TUNE_APC && f->word >= 2)
			v = f->src ? v >> 16 : v & 0xffff;
		if (v >> f->width)
			return ERR_PARAM;
	}
	return 0;
}

void vpu_tune_set(struct vpu_regs *r, enum vpu_tune t, const u32 *val)
{
	const struct tune_map *m = &tune_maps[t];
	u32 b, i;

	for (b = 0; b < r->in.num; b++) {
		if (t == VPU_TUNE_PURPLE)
			vpu_pkg_rmw(&r->pkg[b], VPU_MODE0, 0, VPU_M0_PURPLE);
		for (i = 0; i < m->cnt; i++) {
			const struct tune_field *f = &m->f[i];
			u32 mask = GENMASK(f->width - 1, 0);

			vpu_pkg_rmw(&r->pkg[b], f->reg, mask << f->shift,
				    (val[f->word] >> f->src & mask) << f->shift);
		}
	}
}

void vpu_tune_get(struct vpu_regs *r, enum vpu_tune t, u32 *val)
{
	const struct tune_map *m = &tune_maps[t];
	u32 i;

	for (i = 0; i < m->words; i++)
		val[i] = 0;
	for (i = 0; i < m->cnt; i++) {
		const struct tune_field *f = &m->f[i];

		val[f->word] |= (vpu_pkg_rd(&r->pkg[0], f->reg) >> f->shift &
				 GENMASK(f->width - 1, 0)) << f->src;
	}
}

static void put(const struct vpu_pkg *p, u32 reg, const u32 *val, u32 cnt)
{
	while (cnt--) {
		vpu_pkg_wr(p, reg, *val++);
		reg += 4;
	}
}

static void default_nr(const struct vpu_pkg *p, bool interlaced, u32 w)
{
	static const u32 val[] = {
		0x20207776, 0x00000040, 0x00060606, 0x0280f050, 0x05014014,
		0x0000d03c, 0x000d3030, 0x7003ff8f, 0x15004458, 0, 0, 0, 0, 0,
		0x0541503c, 0x0054003c, 0x003c0054, 0x00540054, 0x15150781,
		0x00d8000c, 0x0a000000, 0x00400008, 0x00b40060, 0x58300000,
		0x40281b00, 0x06011002, 0x0078000c, 0x13000000, 0x00400008,
		0x00b00060, 0x4d1a0000, 0x48330e00,
	};

	put(p, VPU_NR, val, ARRAY_SIZE(val));
	if (interlaced)
		vpu_pkg_wr(p, 0x1d4, 0x06001010);
	vpu_pkg_wr(p, 0x1f0, (w & 0x7fff) << 1 | (w / 2) << 16);
	vpu_pkg_wr(p, 0x1f4, 0);
	vpu_pkg_wr(p, 0x204, 0);
}

static void default_apc(const struct vpu_pkg *p, bool interlaced)
{
	static const u32 val[] = {
		0x00010606, 0x01000404, 0x7e780a0a, 0x007e7e7e, 0x06000000,
		0x0a140204, 0x0a141325, 0x0e0e1325, 0x03ff0000, 0x00800404,
		0x7f7b0606, 0x007f7f7f, 0x05000000, 0x0a140204, 0x0a141325,
		0x04041325, 0x03ff0000,
	};

	put(p, VPU_APC, val, ARRAY_SIZE(val));
	if (interlaced) {
		vpu_pkg_wr(p, 0x29c, 0x00001325);
		vpu_pkg_wr(p, 0x2bc, 0x18181325);
	}
}

static void default_purple(const struct vpu_pkg *p, bool interlaced)
{
	static const u32 val[] = {
		0x00000005, 0x00007e10, 0x02d11494, 0x01606c22, 0x000fffff,
		0x0007fc08, 0x00032014,
	};
	static const u32 val_i[] = { 0x00007b20, 0x03a160c8, 0x01c0882b };

	put(p, VPU_PURPLE, val, ARRAY_SIZE(val));
	if (interlaced)
		put(p, VPU_PURPLE + 4, val_i, ARRAY_SIZE(val_i));
}

/* w is the width of the block's input */
void vpu_tune_default(const struct vpu_pkg *p, enum vpu_tune t, bool interlaced, u32 w)
{
	static const u32 ie[] = { 0x10, 0x7f0000, 0x7a };
	static const u32 lc[9];

	switch (t) {
	case VPU_TUNE_NR:
		default_nr(p, interlaced, w);
		break;
	case VPU_TUNE_APC:
		default_apc(p, interlaced);
		break;
	case VPU_TUNE_PURPLE:
		default_purple(p, interlaced);
		break;
	case VPU_TUNE_LC:
		put(p, VPU_LC, lc, ARRAY_SIZE(lc));
		break;
	case VPU_TUNE_IE:
		put(p, VPU_IE, ie, ARRAY_SIZE(ie));
		break;
	}
}

void vpu_set_chroma(struct vpu_regs *r, u32 val)
{
	u32 b;

	for (b = 0; b < r->in.num; b++)
		vpu_pkg_wr(&r->pkg[b], VPU_CHROMA, val & 0x1ff);
}

static void set_gamma(const struct vpu_pkg *p, const u32 *val)
{
	put(p, VPU_GAMMA0, val, VPU_GAMMA_WORDS / 2);
	put(p, VPU_GAMMA1, val + VPU_GAMMA_WORDS / 2, VPU_GAMMA_WORDS / 2);
}

void vpu_set_gamma(struct vpu_regs *r, const u32 *val)
{
	u32 b;

	for (b = 0; b < r->in.num; b++)
		set_gamma(&r->pkg[b], val);
}

void vpu_default_gamma(const struct vpu_pkg *p)
{
	set_gamma(p, vpu_gamma_default);
}

/* Where the histogram looks, and the limits of its steps of brightness */
void vpu_default_hist(const struct vpu_pkg *p, u32 blks, u32 w, u32 h)
{
	static const u32 step[] = {
		0x00200010, 0x00400030, 0x00600050, 0x00800070, 0x00a00090,
		0x00c000b0, 0x00e000d0, 0x010000f0, 0x02c401e2, 0x048803a6,
		0x064c056a, 0x0810072e, 0x09d408f2, 0x0b980ab6, 0x0d5c0c7a,
		0x0f200e3e,
	};
	u32 from = blks > 1 ? 0x50 : 0;

	vpu_pkg_wr(p, VPU_HIST, from);
	vpu_pkg_wr(p, VPU_HIST + 4, ((w - from) * 4 & 0x3ff) | (h & 0xff) << 18);
	put(p, VPU_HIST + 8, step, ARRAY_SIZE(step));
}

/* Contrast, brightness, sharpness, saturation: 0 to 255 */
void vpu_set_pic_effect(struct vpu_regs *r, const u32 val[4])
{
	u32 b;

	for (b = 0; b < r->in.num; b++) {
		const struct vpu_pkg *p = &r->pkg[b];

		/* The hardware's brightness is signed */
		vpu_pkg_rmw(p, VPU_IE, 0xffff, val[0] | (val[1] ^ 0x80) << 8);
		vpu_pkg_wr(p, VPU_APC, val[2] | val[2] << 8);
		vpu_pkg_wr(p, VPU_IE_SATURATION, val[3] * 1023 / 255);
	}
}

void vpu_get_pic_effect(struct vpu_regs *r, u32 val[4])
{
	const struct vpu_pkg *p = &r->pkg[0];
	u32 ie = vpu_pkg_rd(p, VPU_IE);

	val[0] = ie & 0xff;
	val[1] = (ie >> 8 & 0xff) ^ 0x80;
	val[2] = vpu_pkg_rd(p, VPU_APC) & 0xff;
	val[3] = min(((vpu_pkg_rd(p, VPU_IE_SATURATION) & 0x3ff) + 1) * 255 / 1023, 255u);
}
