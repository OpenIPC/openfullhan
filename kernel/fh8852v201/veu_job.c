// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fullhan FH8852V201 video encoder (VEU): the job it runs, the message its
 * ARC prepares the job's block table from, and the quantiser tables
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <linux/kernel.h>
#include <linux/string.h>

#include "veu_job.h"

#define F(off)			f[(off) / 4]
#define KIB(addr)		((addr) >> 10)

#define VEU_SRAM_CTU		0xe70470bc
/* The picture is in lines, not in blocks of 16x16 */
#define VEU_INPUT_SCAN		(1 << 4)
#define VEU_QP_MAX		51
/* From here on H.265's P pictures use the lambdas of its I pictures */
#define VEU_QP_FLAT		40

void veu_layout(struct veu_layout *l, u32 width, u32 height, bool smart)
{
	u32 blocks32 = DIV_ROUND_UP(width, 32) * DIV_ROUND_UP(height, 32);
	u32 blocks8 = DIV_ROUND_UP(height, 32) * 4;
	u32 row8 = DIV_ROUND_UP(width, 32) * 4;
	u32 luma = width * (height + VEU_RING_LEAD * 16);
	u32 pos;

	l->ctu_size = blocks32 * 48;
	l->confidence_size = ALIGN(row8, 8) * blocks8;
	l->texture_size = ALIGN(row8, 32) * blocks8;
	l->roi_size = DIV_ROUND_UP(width, 64) * DIV_ROUND_UP(height, 64) * 16;
	l->sad_size = DIV_ROUND_UP(width, 256) * DIV_ROUND_UP(height, 128);

	l->chroma = ALIGN(luma, 1024);
	l->ctu = l->chroma + ALIGN(luma / 2, 1024);
	pos = l->ctu + ALIGN(l->ctu_size, 1024);
	l->confidence[0] = pos;
	pos += ALIGN(l->confidence_size, 1024);
	l->confidence[1] = pos;
	pos += ALIGN(l->confidence_size, 1024);
	l->texture[0] = pos;
	pos += ALIGN(l->texture_size, 1024);
	l->texture[1] = pos;
	pos += ALIGN(l->texture_size, 1024);
	l->roi = pos;
	pos += ALIGN(l->roi_size, 1024);
	l->sad_count = pos;
	pos += ALIGN(l->sad_size, 1024);
	l->sad_area = pos;
	pos += ALIGN(l->sad_size, 1024);
	l->kept = pos;
	l->kept_chroma = pos;
	if (smart) {
		l->kept_chroma += ALIGN(width * height, 1024);
		pos = l->kept_chroma + ALIGN(width * height / 2, 1024);
	}
	l->size = pos;
}

/* The kept picture is what a key picture and the one after it refer to */
static bool veu_from_kept(const struct veu_picture *p)
{
	return p->smart && (p->idr || p->key || p->number == 1);
}

u32 veu_ring_next(const struct veu_picture *p)
{
	u32 rows = p->height / 16 + VEU_RING_LEAD;

	if (p->idr || veu_from_kept(p))
		return rows - VEU_RING_LEAD;

	return (p->ring + rows - VEU_RING_LEAD) % rows;
}

static void veu_job_h264(u32 *f, const struct veu_picture *p)
{
	u32 rows = p->height / 16;

	F(0x050) = (p->idr ? 0x23 : 0x13) | p->qp << 8;
	F(0x070) = 0x0007014c;
	F(0x0b8) = 0xfedcba98;
	F(0x1dc) = KIB(p->coefficients);
	F(0x304) = 0x10000f07;
	F(0x340) = 0x0000ff00;
	F(0x354) = 0x11110618;
	F(0x360) = KIB(p->stream);
	F(0x370) = rows | rows << 16;
	F(0x380) = (p->idr_id & 0xffff) << 16;
	F(0x388) = p->cabac ? 0xa : 0x2;

	if (p->transform_8x8) {
		F(0x140) = 2;
		F(0x300) = 3;
	}

	if (p->idr) {
		F(0x35c) = 0x00020000;
	} else {
		F(0x144) = p->number * 2;
		F(0x148) = (p->number - 1) * 2;
		F(0x384) = (p->number & 0xffff) | p->number << 17;
	}

	/* An IDR picture that is a long-term reference, one of two to choose */
	if (p->smart)
		F(0x388) |= p->idr ? 0x200 : 0x201;
	if (p->key) {
		F(0x148) = 0;
		F(0x270) = 0x9;
		F(0x388) |= 0x10;
	}
}

static void veu_job_h265(u32 *f, const struct veu_picture *p)
{
	u32 cols = DIV_ROUND_UP(p->width, 32);
	u32 rows = DIV_ROUND_UP(p->height, 32);
	u32 blocks = cols * rows;

	F(0x050) = (p->idr ? 0x21 : 0x91) | p->qp << 8;
	F(0x070) = 0x0003014c;

	switch (p->qp) {
	case 0 ... 33:
	case 36:
		F(0x0b8) = 0x77777777;
		break;
	case 34:
		F(0x0b8) = 0x99888777;
		break;
	case 35:
		F(0x0b8) = 0xa9988877;
		break;
	default:
		F(0x0b8) = 0xbaa99887;
		break;
	}

	F(0x140) = 2;
	F(0x1dc) = KIB(p->stream);
	F(0x300) = 0x25005435;
	F(0x304) = (cols - 1) | (rows - 1) << 16;
	F(0x308) = 0x00000210;
	F(0x30c) = blocks | blocks << 14;
	F(0x310) = (p->idr ? 0x5070f000 : 0x50706000) | (blocks - 1);
	F(0x340) = 0x00000003;
	F(0x350) = 0x03300f04;
	F(0x354) = 0x08080000;
	F(0x358) = 0x03030000;
	F(0x35c) = p->idr ? 0x00020707 : 0x00000707;
	F(0x360) = 0x00000303;
	F(0x370) = 0x0001ff00;
	F(0x384) = p->first ? 0 : 0x200;
	F(0x388) = 0x10101010;
	F(0x38c) = 0x00001010;
	F(0x390) = 0x00030000;
	F(0x3a8) = 0x00000001;

	if (p->idr) {
		F(0x3a0) = 0x13;
		F(0x3a4) = p->first ? 0x02ff1033 : 0x00ff1033;
		F(0x3ac) = p->first ? 0 : 0x100;
	} else {
		if (p->qp >= VEU_QP_FLAT)
			F(0x268) = 0x01cc0041;
		F(0x144) = p->number;
		F(0x148) = p->number - 1;
		F(0x3a0) = p->number << 16 | 1;
		F(0x3a4) = 0x00ff1032;
		F(0x3ac) = 0x101;
	}

	if (!p->smart)
		return;
	F(0x070) = 0x0007014c;
	if (!p->first)
		F(0x3a4) = 0x00ff1433;
	if (p->key) {
		F(0x148) = 0;
		F(0x384) = 0x300;
		F(0x3ac) = 0x1110;
	} else if (p->number > 1) {
		F(0x3ac) = 0x111;
	}
}

void veu_job(u32 *f, const struct veu_layout *l, const struct veu_picture *p)
{
	u32 rows = p->height / 16 + VEU_RING_LEAD;
	u32 ref = (rows - 1) | (p->idr ? 0 : p->ring) << 10;
	u32 rec = (rows - 1) | veu_ring_next(p) << 10;
	u32 room = p->stream_size / 16 - p->header_units;
	u32 luma = KIB(p->refs);
	u32 chroma = KIB(p->refs + l->chroma);
	u32 kept = KIB(p->refs + l->kept);
	u32 kept_chroma = KIB(p->refs + l->kept_chroma);
	u32 step = (64 - p->qp) & 0x3f;
	int i;

	memset(f, 0, VEU_JOB_SIZE);

	F(0x004) = 0x173;
	F(0x008) = 0x3fff;
	F(0x040) = (p->width - 1) | (p->height - 1) << 16;
	F(0x04c) = 0x01000100;
	F(0x060) = 0xff;
	F(0x064) = 0x7f00;
	F(0x074) = step * 0x01010100;
	F(0x078) = step * 0x01010101;
	/* The most and the least a block's QP may be: that of the picture */
	F(0x07c) = 0x00016164 | p->qp << 26 | p->qp << 20;
	F(0x080) = 0x00008020 | p->qp << 24 | p->qp << 16;
	F(0x090) = 0xffff0000;
	F(0x094) = 0xffffffff;
	F(0x098) = 0xffffffff;
	F(0x09c) = 0xffffffff;
	F(0x0a0) = 0x0534ffff;
	F(0x0a4) = 0x0000b830;
	F(0x0a8) = 0x0400a020;
	F(0x0ac) = 0x0801c050;
	F(0x0b0) = 0x00200000;
	F(0x0b4) = 0x76543210;
	for (i = 0x0bc; i < 0x0cc; i += 4)
		F(i) = 0x20202020;
	F(0x100) = VEU_INPUT_SCAN;
	F(0x114) = 0x00010241;
	F(0x118) = 0x02004008;
	F(0x11c) = 0x0400c028;
	F(0x120) = 0x07018050;
	F(0x124) = 0x0a024080;
	F(0x128) = 0x0d0300b0;
	F(0x160) = 0x3;
	F(0x174) = KIB(p->luma);
	F(0x178) = KIB(p->chroma);
	F(0x17c) = p->height / 16 - 1;
	F(0x180) = luma;
	F(0x184) = chroma;
	F(0x188) = ref;
	F(0x198) = luma;
	F(0x19c) = chroma;
	F(0x1a0) = ref;
	F(0x1b0) = luma;
	F(0x1b4) = chroma;
	F(0x1b8) = rec;
	F(0x1d0) = KIB(p->refs + l->ctu);
	F(0x1e4) = 0x10000000;
	F(0x1e8) = p->stride / 16;
	F(0x200) = 0x00400000 |
		   (DIV_ROUND_UP(p->width, 32) * 0x1d0 + 0x391f) >> 6;
	F(0x204) = 0x21e3;
	F(0x218) = 0xc;
	F(0x220) = 0x55ababff;
	F(0x224) = 0x55555555;
	F(0x250) = p->header_units;
	F(0x254) = room;
	F(0x258) = p->header_units;
	F(0x25c) = room;
	F(0x26c) = 0x28f5;
	F(0x278) = 0x80;

	if (p->smart) {
		if (veu_from_kept(p)) {
			F(0x180) = kept;
			F(0x184) = kept_chroma;
			F(0x188) = p->height / 16 - 1;
		}
		F(0x198) = kept;
		F(0x19c) = kept_chroma;
		F(0x1a0) = p->height / 16 - 1;
		if (p->idr) {
			F(0x1b0) = kept;
			F(0x1b4) = kept_chroma;
			F(0x1b8) = p->height / 16 - 1;
		}
		if (p->key)
			F(0x214) = 0x100000;
	}

	if (p->idr) {
		F(0x044) = 0xff0;
		F(0x054) = p->first ? 0xff : 0x2ff;
		F(0x15c) = 0x005555ab;
		F(0x268) = 0x01cc0002;
	} else {
		F(0x054) = 0x2f0;
		F(0x15c) = 0x00555555;
		F(0x268) = 0x01cc0043;
	}

	if (p->h265)
		veu_job_h265(f, p);
	else
		veu_job_h264(f, p);
}

static void veu_message_mem(u32 *m, const struct veu_picture *p, u32 offset,
			    u32 size)
{
	m[0] = p->refs + offset;
	m[1] = offset;
	m[2] = size;
	m[3] = p->refs_cpu + offset;
}

/* How the QP moves over four pictures, or two of H.265 */
static u32 veu_wave(u32 n)
{
	return (n & 3) < 2 ? 0xff : 0;
}

void veu_ctu_message(u32 *m, const struct veu_layout *l,
		     const struct veu_picture *p)
{
	u32 cur = p->number & 1, ref = p->idr ? cur : !cur, n = p->number;
	u32 slice, wave[4] = { };
	int i;

	memset(m, 0, VEU_CTU_WORDS * 4);

	m[0] = p->width;
	m[1] = p->height;
	m[2] = 0x20;
	m[3] = p->qp;
	for (i = 0; i < 16; i++) {
		m[4 + i] = 8;
		m[20 + i] = 38;
	}
	m[37] = 1;
	m[38] = VEU_SRAM_CTU;
	m[39] = VEU_SRAM_CTU;
	m[40] = 4;
	m[41] = p->sram_cpu;
	veu_message_mem(m + 42, p, l->ctu, l->ctu_size);
	veu_message_mem(m + 46, p, l->confidence[cur], l->confidence_size);
	veu_message_mem(m + 50, p, l->confidence[ref], l->confidence_size);
	veu_message_mem(m + 54, p, l->roi, l->roi_size);
	m[59] = p->smart && !p->idr;
	m[61] = 1;
	m[62] = 1;
	m[63] = p->h265;

	if (p->h265)
		slice = DIV_ROUND_UP(p->width, 32) *
			DIV_ROUND_UP(p->height, 32) /
			DIV_ROUND_UP(p->width, 64) * 4;
	else
		slice = p->height / 16;
	m[71] = slice;
	m[72] = slice;

	veu_message_mem(m + 73, p, l->texture[cur], l->texture_size);
	m[77] = p->h265 ? 0x20202020 : 0x20201818;
	m[78] = 0x20202020;
	m[79] = 0x20202020;
	m[80] = 0x20202020;

	if (!p->idr && !p->key) {
		for (i = 0; i < 4; i++)
			wave[i] = p->h265 ? veu_wave(2 * (n + i / 2)) :
					    veu_wave(n + i);
	}
	m[82] = (p->h265 ? 0 : 1) | wave[0] << 8 | wave[1] << 16 | wave[2] << 24;
	m[83] = wave[3] | 0x20200000;
	m[84] = 0x00200000;
	m[86] = 0x00080000;
	m[87] = 0x4;
	veu_message_mem(m + 88, p, l->sad_count, l->sad_size);
	veu_message_mem(m + 92, p, l->sad_area, l->sad_size);
}

/* Lambda in 16ths and its root, by QP */
void veu_lambdas(u32 *table, const struct veu_picture *p)
{
	static const u32 lambda[VEU_LAMBDAS] = {
		14, 14, 14, 14, 14, 14, 14, 14,
		14, 14, 14, 14, 14, 18, 22, 28,
		35, 44, 55, 69, 87, 109, 138, 173,
		218, 275, 346, 436, 549, 691, 871, 1097,
		1382, 1741, 2194, 2764, 3482, 4387, 5527, 6964,
		8774, 11054, 13927, 17547, 22107, 27853, 35093, 44214,
		55706, 65535, 65535, 65535,
	};
	static const u8 root[VEU_LAMBDAS] = {
		4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
		5, 5, 6, 6, 7, 8, 9, 10, 11, 12, 14, 15, 17,
		19, 21, 24, 27, 30, 34, 38, 42, 47, 53, 60, 67, 75,
		84, 94, 106, 119, 133, 149, 167, 188, 211, 237, 255, 255, 255,
	};
	u32 scale = p->h265 && !p->idr && p->qp < VEU_QP_FLAT ? 130 : 100;
	int i;

	for (i = 0; i < VEU_LAMBDAS; i++)
		table[i] = root[i] << 16 |
			   min_t(u32, (lambda[i] * scale + 50) / 100, 0xffff);
}

/* By QP: the QP itself, the eight up to it, the eight after, and the limits */
void veu_tables(u8 *table)
{
	int qp, i;

	memset(table, 0, VEU_TABLES_SIZE);
	for (qp = 0; qp <= VEU_QP_MAX; qp++) {
		u8 *limits = table + 0x340 + qp * 0x80;
		u8 low = clamp(qp, 1, 50);

		memset(table + qp * 8, qp, 8);
		for (i = 0; i < 8; i++) {
			table[0x1a0 + qp * 8 + i] = max(qp - 7 + i, 0);
			table[0x1d40 + qp * 8 + i] = min(qp + 1 + i,
							 VEU_QP_MAX);
		}
		for (i = 0; i < 8; i++) {
			limits[i * 16] = 0xff;
			limits[i * 16 + 1] = low;
			limits[i * 16 + 2] = low;
			limits[i * 16 + 3] = 0xff;
			limits[i * 16 + 7] = i < 2 ? 5 : 0;
			limits[i * 16 + 12] = 30;
			limits[0x1ba0 + i * 16] = 0xff;
			limits[0x1ba0 + i * 16 + 3] = 0xff;
			limits[0x1ba0 + i * 16 + 12] = 30;
		}
	}
}
