// SPDX-License-Identifier: GPL-2.0-only
/*
 * TP28xx: commands to a camera (pan, tilt, zoom, its menu) on the coax cable,
 * in the lines of the picture that nobody sees. The register values are those
 * of tp2830.ko (GPL) in Molchip's SDK release.
 */
#include <linux/array_size.h>
#include <linux/bitops.h>
#include <linux/bitrev.h>
#include <linux/delay.h>

#include "tp2830.h"

/* protocols of a camera, PTZ_ in the SDK's tp2802.h */
enum {
	PTZ_TVI,
	PTZ_HDA_1080P,
	PTZ_HDA_720P,
	PTZ_HDA_CVBS,
	PTZ_HDC,
	PTZ_HDA_3M18,
	PTZ_HDA_3M25,
	PTZ_HDA_4M25,
	PTZ_HDA_4M15,
	PTZ_HDC_QHD,
	PTZ_10,				/* not in the header: */
	PTZ_HDC_FIFO,
	PTZ_HDC_QHD_FIFO,
	PTZ_HDC_8M,
};

#define DATA_FIRST	0x55		/* registers of the data to send */
#define DATA_LAST	0x6c
#define DATA_FIFO	0x6e

/* Rows of these tables: TVI, TVI with bit f5 (74.25 MHz), then the protocols from 1 on */
#define PTZ_ROWS	14
#define PTZ_REGS	13

static const u8 ptz_2826_reg[PTZ_REGS] = {
	0x6f, 0x70, 0x71, 0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8
};

static const u8 ptz_2826[PTZ_ROWS][PTZ_REGS] = {
	{ 0x42, 0x00, 0x00, 0x00, 0x00, 0x0b, 0x0c, 0x0d, 0x0e, 0x19, 0x78, 0x21 },
	{ 0x42, 0x00, 0x00, 0x00, 0x00, 0x0b, 0x0c, 0x0d, 0x0e, 0x33, 0xf0, 0x21 },
	{ 0x42, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x0f, 0x10, 0x11, 0x26, 0xf0, 0x57 },
	{ 0x42, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x0f, 0x00, 0x00, 0x26, 0xe0, 0xef },
	{ 0x42, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x00, 0x00, 0x4a, 0xf0, 0x6f },
	{ 0x42, 0x00, 0x00, 0x00, 0x00, 0x10, 0x11, 0x12, 0x13, 0x15, 0xb8, 0xa2 },
	{ 0x42, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x11, 0x12, 0x2c, 0xf0, 0x57 },
	{ 0x42, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x11, 0x12, 0x19, 0xd0, 0x17 },
	{ 0x42, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x12, 0x16, 0x19, 0xd0, 0x17 },
	{ 0x42, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x12, 0x16, 0x2c, 0xf0, 0x97 },
	{ 0x42, 0x00, 0x00, 0x00, 0x00, 0x16, 0x17, 0x18, 0x19, 0x2a, 0xff, 0x1a },
	{ },	/* PTZ_10: none */
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x1a, 0x1b, 0x1c, 0x1d, 0x36, 0x50, 0x62 },
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x1a, 0x1b, 0x1c, 0x1d, 0x36, 0x50, 0x5a },
};

static const u8 ptz_2827c[PTZ_ROWS][PTZ_REGS] = {
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x0b, 0x0c, 0x0d, 0x0e, 0x19, 0x78, 0x21 },
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x0b, 0x0c, 0x0d, 0x0e, 0x33, 0xf0, 0x21 },
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x0e, 0x0f, 0x10, 0x11, 0x26, 0xf0, 0x57 },
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x0e, 0x0f, 0x00, 0x00, 0x26, 0xe0, 0xef },
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x00, 0x00, 0x4a, 0xf0, 0x6f },
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x10, 0x11, 0x12, 0x13, 0x15, 0xb8, 0xa2 },
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x11, 0x12, 0x2c, 0xf0, 0x57 },
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x11, 0x12, 0x19, 0xd0, 0x17 },
	{ 0x46, 0x5f, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x12, 0x16, 0x16, 0xd0, 0x57 },
	{ 0x46, 0x5f, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x12, 0x16, 0x2c, 0xf0, 0x97 },
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x16, 0x17, 0x18, 0x19, 0x2a, 0xf0, 0x1a },
	{ 0x4a, 0x5d, 0x00, 0x00, 0x00, 0x10, 0x11, 0x12, 0x13, 0x15, 0xb8, 0x9f },
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x1a, 0x1b, 0x1c, 0x1d, 0x36, 0x50, 0x62 },
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x1a, 0x1b, 0x1c, 0x1d, 0x36, 0x50, 0x5a },
};

static const u8 ptz_2829_reg[PTZ_REGS] = {
	0x6f, 0x70, 0x71, 0x72, 0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8
};

/* here PTZ_10 has no row: rows 11 to 13 are those of PTZ_HDC_FIFO to PTZ_HDC_8M */
static const u8 ptz_2829[PTZ_ROWS][PTZ_REGS] = {
	{ 0x42, 0x40, 0x20, 0x00, 0x00, 0x00, 0x0b, 0x0c, 0x0d, 0x0e, 0x19, 0x78, 0x21 },
	{ 0x42, 0x40, 0x20, 0x00, 0x00, 0x00, 0x0b, 0x0c, 0x0d, 0x0e, 0x33, 0xf0, 0x21 },
	{ 0x42, 0x40, 0x20, 0x00, 0x00, 0x00, 0x0e, 0x0f, 0x10, 0x11, 0x26, 0xf0, 0x57 },
	{ 0x42, 0x40, 0x20, 0x00, 0x00, 0x00, 0x0e, 0x0f, 0x00, 0x00, 0x26, 0xe0, 0xef },
	{ 0x42, 0x40, 0x20, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x00, 0x00, 0x4a, 0xf0, 0x6f },
	{ 0x4a, 0x5d, 0xa0, 0x00, 0x00, 0x00, 0x10, 0x11, 0x12, 0x13, 0x15, 0xb8, 0x9f },
	{ 0x42, 0x40, 0x20, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x11, 0x12, 0x2c, 0xf0, 0x57 },
	{ 0x42, 0x40, 0x20, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x11, 0x12, 0x19, 0xd0, 0x17 },
	{ 0x46, 0x5f, 0x20, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x12, 0x16, 0x16, 0xd0, 0x57 },
	{ 0x46, 0x5f, 0x20, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x12, 0x16, 0x2c, 0xf0, 0x97 },
	{ 0x4a, 0x5d, 0xa0, 0x01, 0x00, 0x00, 0x16, 0x17, 0x18, 0x19, 0x2a, 0xf0, 0x17 },
	{ 0x4a, 0x5f, 0xa0, 0x00, 0x00, 0x00, 0x1a, 0x1b, 0x1c, 0x1d, 0x36, 0x50, 0x5f },
	{ 0x4a, 0x5f, 0xa0, 0x01, 0x00, 0x00, 0x1a, 0x1b, 0x1c, 0x1d, 0x36, 0x50, 0x57 },
	{ 0x4a, 0x5f, 0xa0, 0x01, 0x00, 0x00, 0x1a, 0x1b, 0x1c, 0x1d, 0x36, 0x50, 0x57 },
};

static const u8 ptz_2831[PTZ_ROWS][PTZ_REGS] = {
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x00, 0x0b, 0x0c, 0x0d, 0x0e, 0x19, 0x78, 0x21 },
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x00, 0x0b, 0x0c, 0x0d, 0x0e, 0x33, 0xdf, 0x21 },
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x0f, 0x10, 0x11, 0x26, 0xf0, 0x57 },
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x0f, 0x00, 0x00, 0x26, 0xe0, 0xef },
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x00, 0x00, 0x4a, 0xf0, 0x6f },
	{ 0x4a, 0x5d, 0x80, 0x00, 0x00, 0x00, 0x10, 0x11, 0x12, 0x13, 0x15, 0xb8, 0x9f },
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x11, 0x12, 0x2c, 0xf0, 0x57 },
	{ 0x42, 0x40, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x11, 0x12, 0x19, 0xd0, 0x17 },
	{ 0x46, 0x5f, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x12, 0x16, 0x19, 0xd0, 0x17 },
	{ 0x46, 0x5f, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x10, 0x12, 0x16, 0x2d, 0x50, 0x97 },
	{ 0x4a, 0x5d, 0x80, 0x01, 0x00, 0x00, 0x16, 0x17, 0x18, 0x19, 0x2a, 0xf0, 0x17 },
	{ 0x4a, 0x5f, 0x80, 0x00, 0x00, 0x00, 0x1a, 0x1b, 0x1c, 0x1d, 0x36, 0x50, 0x5f },
	{ 0x4a, 0x5f, 0x80, 0x01, 0x00, 0x00, 0x1a, 0x1b, 0x1c, 0x1d, 0x36, 0x50, 0x57 },
	{ 0x4a, 0x5f, 0x80, 0x01, 0x00, 0x00, 0x1a, 0x1b, 0x1c, 0x1d, 0x2c, 0x50, 0x57 },
};

static bool tp_74mhz(const struct tp_chip *c, int ch)
{
	return tp_read(c, 0xf5) >> ch & 1;
}

/* ---- the chips from TP2826 on: a page for each channel ---- */

static void ptz_load(const struct tp_chip *c, const u8 *regs, const u8 *vals, int num)
{
	int i;

	for (i = 0; i < num; i++)
		tp_write(c, regs[i], vals[i]);
}

/* The page of the channel, then the row of a protocol whose number is not special */
static u32 ptz_row(const struct tp_chip *c, int ch, u32 mode)
{
	tp_write(c, TP_PAGE, ch);
	return mode == PTZ_TVI ? tp_74mhz(c, ch) : mode + 1;
}

/* The bursts and the repeated commands of the later chips use these settings too */
static void ptz_setup_2827c(const struct tp_chip *c, int ch, u32 mode)
{
	u32 row = ptz_row(c, ch, mode);

	ptz_load(c, ptz_2826_reg, ptz_2827c[row < PTZ_ROWS ? row : 0], 12);
	tp_update(c, 0x71, 0, 0x20);
}

static void ptz_setup_new(const struct tp_chip *c, int ch, u32 mode)
{
	u32 row;

	if (c->type & FAM_2827C) {
		ptz_setup_2827c(c, ch, mode);
		return;
	}
	row = ptz_row(c, ch, mode);
	if (c->type & FAM_2826) {
		/* it keeps what it has if it does not know the protocol */
		if (mode != PTZ_10 && row < PTZ_ROWS)
			ptz_load(c, ptz_2826_reg, ptz_2826[row], 12);
	} else {
		if (mode == PTZ_10 || mode >= PTZ_ROWS)
			row = 0;
		else if (mode >= PTZ_HDC_FIFO)
			row = mode;
		ptz_load(c, ptz_2829_reg, c->type & FAM_2829 ?
			 ptz_2829[row] : ptz_2831[row], 13);
	}
	tp_update(c, 0x71, 0, 0x20);
}

static void ptz_clear(const struct tp_chip *c)
{
	int reg;

	for (reg = DATA_FIRST; reg <= DATA_LAST; reg++)
		tp_write(c, reg, 0);
}

static void ptz_fifo(const struct tp_chip *c, const u8 *data, int num)
{
	while (num--)
		tp_write(c, DATA_FIFO, *data++);
}

/* the chips' bits go out from the lowest */
static void ptz_fifo_reversed(const struct tp_chip *c, const u8 *data)
{
	int i;

	for (i = 0; i < 8; i++)
		tp_write(c, DATA_FIFO, bitrev8(data[i]));
}

/* Send, and wait until it is done, up to 200 ms */
static void ptz_wait(const struct tp_chip *c, int ch)
{
	int tries;

	for (tries = 0; tries < 100; tries++) {
		if (tp_read(c, 0xb6) & BIT(ch))
			return;
		usleep_range(2000, 3000);
	}
}

static void ptz_start_new(const struct tp_chip *c, int ch)
{
	u8 v;

	tp_write(c, 0xb6, BIT(ch));
	v = tp_update(c, 0x6f, 0, 0x01);
	tp_write(c, 0x6f, v & ~0x01);
	ptz_wait(c, ch);
}

/* ---- how a byte looks on the cable ---- */

/* AHD: three bits for each, 110 or 100; from the highest or from the lowest */
static u32 acp_encode(u8 data, bool lowest_first)
{
	u32 out = 0;
	int i;

	if (lowest_first)
		data = bitrev8(data);
	for (i = 7; i >= 0; i--)
		out = out << 3 | (data >> i & 1 ? 6 : 4);
	return out;
}

static void acp_write(const struct tp_chip *c, u8 reg, u8 data, bool lowest_first)
{
	u32 v = acp_encode(data, lowest_first);

	tp_write(c, reg, v >> 16);
	tp_write(c, reg + 1, v >> 8);
	tp_write(c, reg + 2, v);
}

/* CVI: the byte from its lowest bit, a parity bit; -1 is no byte */
static void hdc_write(const struct tp_chip *c, u8 reg, int data, bool qhd)
{
	u8 rev = data < 0 ? 0xff : bitrev8(data);
	u8 parity = data < 0 || hweight8(data) & 1 ? 0xff : 0x7f;

	if (qhd)
		tp_write(c, reg++, 0x00);
	tp_write(c, reg++, data < 0 ? 0x07 : 0x06);
	tp_write(c, reg++, rev);
	tp_write(c, reg++, parity);
	if (!qhd)
		tp_write(c, reg++, 0xff);
	tp_write(c, reg, 0xfc);
}

static void acp_send_new(const struct tp_chip *c, int ch, const u8 *data)
{
	static const u8 none[4];
	const u8 *d;
	int i, pass;

	for (pass = 0; pass < 2; pass++) {
		d = pass ? data : none;
		for (i = 0; i < 4; i++)
			acp_write(c, 0x58 + 6 * i, d[i], false);
		ptz_start_new(c, ch);
	}
}

static void ptz_send_new(const struct tp_chip *c, const struct tp_ptz *p)
{
	static const u8 none[8];
	const u8 *d = p->data;
	int ch = p->ch, i, pass;
	bool fifo, qhd = false;
	u32 mode = p->mode;

	/* CVI: newer chips have a FIFO for the bytes as they come */
	if (c->type & FAM_2831)
		fifo = mode == PTZ_HDC || (mode >= PTZ_HDC_QHD && mode <= PTZ_HDC_8M &&
					   mode != PTZ_10);
	else if (c->type & FAM_2829)
		fifo = mode == PTZ_HDC || mode == PTZ_HDC_QHD ||
		       mode == PTZ_HDC_FIFO || mode == PTZ_HDC_QHD_FIFO;
	else
		fifo = c->type & FAM_2827C && mode == PTZ_10;

	ptz_setup_new(c, ch, mode);
	ptz_clear(c);
	if (fifo) {
		ptz_fifo(c, d, 7);
		ptz_start_new(c, ch);
		return;
	}

	switch (mode) {
	case PTZ_HDA_4M25:
	case PTZ_HDA_4M15:
		if (c->type & FAM_2826) {
			acp_send_new(c, ch, d);
			break;
		}
		ptz_fifo(c, none, 8);
		ptz_start_new(c, ch);
		ptz_fifo_reversed(c, d);
		ptz_start_new(c, ch);
		break;
	case PTZ_HDA_1080P:
	case PTZ_HDA_3M18:
	case PTZ_HDA_3M25:
		acp_send_new(c, ch, d);
		break;
	case PTZ_HDA_720P:
	case PTZ_HDA_CVBS:
		for (pass = 0; pass < 2; pass++) {
			for (i = 0; i < 4; i++)
				acp_write(c, 0x55 + 3 * i, pass ? d[i] : 0, true);
			ptz_start_new(c, ch);
		}
		break;
	case PTZ_HDC_QHD:
	case PTZ_HDC_QHD_FIFO:
		qhd = true;
		fallthrough;
	case PTZ_HDC:
	case PTZ_HDC_FIFO:
		if (c->type & (FAM_2829 | FAM_2831))
			break;		/* has been sent above */
		for (pass = 0; pass < 2; pass++) {
			for (i = 0; i < 4; i++)
				hdc_write(c, 0x56 + 6 * i,
					  pass && i == 3 ? -1 : d[4 * pass + i],
					  qhd);
			ptz_start_new(c, ch);
		}
		break;
	default:			/* TVI: both fields the same */
		for (pass = 0; pass < 4; pass++) {
			tp_write(c, 0x56 + 6 * pass, 0x02);
			for (i = 0; i < 4; i++)
				tp_write(c, 0x57 + 6 * pass + i,
					 d[4 * (pass & 1) + i]);
		}
		ptz_start_new(c, ch);
	}
}

/* ---- the chips before TP2826: ten registers for each channel ---- */

/* protocols 0-9; rows for the chips up to TP2834, then for the later ones */
static const u8 ptz_2822[][7] = {
	{ 0x0b, 0x0c, 0x0d, 0x0e, 0x19, 0x78, 0x21 },	/* TVI */
	{ 0x0b, 0x0c, 0x0d, 0x0e, 0x33, 0xf0, 0x21 },	/* TVI, 74.25 MHz */
	{ 0x0e, 0x0f, 0x10, 0x11, 0x66, 0xf0, 0x17 },	/* AHD 1080p, up to TP2834 */
	{ 0x0e, 0x0f, 0x10, 0x11, 0x26, 0xf0, 0x57 },	/* AHD 1080p */
	{ 0x0e, 0x0f, 0x00, 0x00, 0x26, 0xe0, 0xef },	/* AHD 720p */
	{ 0x0f, 0x10, 0x00, 0x00, 0x48, 0xf0, 0x6f },	/* CVBS */
	{ 0x10, 0x11, 0x12, 0x13, 0x15, 0xb8, 0xa2 },	/* CVI */
	{ 0x10, 0x11, 0x12, 0x13, 0x95, 0xb8, 0x22 },	/* CVI, up to TP2834 */
	{ 0x0f, 0x10, 0x11, 0x12, 0x2c, 0xf0, 0x57 },	/* AHD 3M, 18 fps */
	{ 0x0f, 0x10, 0x11, 0x12, 0x19, 0xf8, 0x17 },	/* AHD 3M */
	{ 0x0f, 0x10, 0x12, 0x16, 0x19, 0xf8, 0x17 },	/* AHD 4M */
	{ 0x0f, 0x10, 0x12, 0x16, 0x2c, 0xf0, 0x57 },	/* AHD 4M, 15 fps */
	{ 0x16, 0x17, 0x18, 0x19, 0x2a, 0xff, 0x1a },	/* CVI 4M */
};

#define OLD_REG(reg, ch)	((reg) + 10 * (ch))

static void ptz_setup_old(const struct tp_chip *c, int ch, u32 mode)
{
	static const s8 row_old[] = { 0, 2, -1, -1, 7, -1, -1, -1, -1, -1 };
	static const s8 row_new[] = { 0, 3, 4, 5, 6, 8, 9, 10, 11, 12 };
	bool before_2853c = c->type & (TP2822 | TP2823 | TP2833 | TP2834);
	int i, row = -1;

	tp_write(c, TP_PAGE, ch < 2 ? 0 : PAGE_DATA);
	if (mode < ARRAY_SIZE(row_new))
		row = before_2853c ? row_old[mode] : row_new[mode];
	if (mode == PTZ_TVI)
		row = tp_74mhz(c, ch);
	if (row >= 0)
		for (i = 0; i < 7; i++)
			tp_write(c, (ch & 1 ? 0xda : 0xc2) + i, ptz_2822[row][i]);
	tp_write(c, 0xb7, 0x0f);
}

static void ptz_start_old(const struct tp_chip *c, int ch)
{
	tp_write(c, 0xb6, BIT(ch));
	tp_write(c, 0xbb, BIT(ch));
	ptz_wait(c, ch);
	tp_update(c, 0xbb, 0x11 << ch, 0);
}

/* TVI on one page: two lines of a start byte and four bytes */
static void tvi_write_old(const struct tp_chip *c, int ch, u8 start, const u8 *d)
{
	int i;

	for (i = 0; i < 10; i++)
		tp_write(c, OLD_REG(0x56, ch) + i, i % 5 ? *d++ : start);
}

static void ptz_clear_third(const struct tp_chip *c, int ch)
{
	if (c->type & FAM_2853C) {
		tp_write(c, 0x7f + 2 * ch, 0);
		tp_write(c, 0x80 + 2 * ch, 0);
	}
}

static void ptz_send_old(const struct tp_chip *c, const struct tp_ptz *p)
{
	const u8 *d = p->data;
	int ch = p->ch, i, pass, page, data;
	u32 v;

	ptz_setup_old(c, ch, p->mode);
	tp_write(c, TP_PAGE, 0);
	ptz_clear_third(c, ch);
	for (page = 0; page < 2; page++) {
		if (page)
			tp_write(c, TP_PAGE, PAGE_DATA);
		tp_write(c, OLD_REG(0x56, ch), 0);
		tp_write(c, OLD_REG(0x57, ch), 0);
		tp_write(c, OLD_REG(0x5b, ch), 0);
		tp_write(c, OLD_REG(0x5c, ch), 0);
	}

	switch (p->mode) {
	case PTZ_TVI:
		for (page = 0; page < 2; page++) {
			tp_write(c, TP_PAGE, page ? PAGE_DATA : 0);
			tvi_write_old(c, ch, 0x02, d);
		}
		ptz_start_old(c, ch);
		break;
	case PTZ_HDA_1080P:
	case PTZ_HDA_3M18:
	case PTZ_HDA_3M25:
	case PTZ_HDA_4M25:
	case PTZ_HDA_4M15:
		for (pass = 0; pass < 2; pass++) {
			for (i = 0; i < 4; i++) {
				if (!(i & 1))
					tp_write(c, TP_PAGE, i ? PAGE_DATA : 0);
				acp_write(c, OLD_REG(i & 1 ? 0x5d : 0x58, ch),
					  pass ? d[i] : 0, false);
			}
			ptz_start_old(c, ch);
		}
		break;
	case PTZ_HDA_720P:
	case PTZ_HDA_CVBS:
		/* bytes 0 and 2 have their first part in registers of their own */
		tp_write(c, TP_PAGE, 0);
		for (pass = 0; pass < 2; pass++) {
			for (i = 0; i < 4; i++) {
				v = acp_encode(pass ? d[i] : 0, true);
				if (i & 1) {
					tp_write(c, OLD_REG(i == 1 ? 0x58 : 0x5d, ch), v >> 16);
					tp_write(c, OLD_REG(i == 1 ? 0x59 : 0x5e, ch), v >> 8);
					tp_write(c, OLD_REG(i == 1 ? 0x5a : 0x5f, ch), v);
				} else {
					tp_write(c, 0x7f + i / 2 + 2 * ch, v >> 16);
					tp_write(c, OLD_REG(i ? 0x5b : 0x56, ch), v >> 8);
					tp_write(c, OLD_REG(i ? 0x5c : 0x57, ch), v);
				}
			}
			ptz_start_old(c, ch);
		}
		break;
	case PTZ_HDC:
	case PTZ_HDC_QHD:
		for (i = 0; i < 8; i++) {
			data = i == 7 ? -1 : d[i];
			if (!(i & 1))
				tp_write(c, TP_PAGE, i & 2 ? PAGE_DATA : 0);
			hdc_write(c, OLD_REG(i & 1 ? 0x5b : 0x56, ch), data,
				  p->mode == PTZ_HDC_QHD);
			if ((i & 3) == 3)
				ptz_start_old(c, ch);
		}
		break;
	}
}

/* TVI only */
static void ptz_send_2802(const struct tp_chip *c, const struct tp_ptz *p)
{
	int ch = p->ch;

	tp_write(c, TP_PAGE, 0);
	tp_update(c, 0xbb, 0x11 << ch, 0);
	if (tp_74mhz(c, ch)) {
		tp_write(c, 0x53, 0x33);
		tp_write(c, 0x54, 0xf0);
	} else {
		tp_write(c, 0x53, 0x19);
		tp_write(c, 0x54, 0x78);
	}
	tp_update(c, 0xbb, BIT(ch), 0);
	tvi_write_old(c, ch, 0x02, p->data);
	tp_write(c, 0xbb, BIT(ch));
}

void tp_ptz_send(const struct tp_chip *c, const struct tp_ptz *p)
{
	if (c->type & FROM_2826)
		ptz_send_new(c, p);
	else if (c->type == TP2802)
		ptz_send_2802(c, p);
	else
		ptz_send_old(c, p);
}

/* 16 bytes for a TVI camera's own update */
void tp_ptz_burst(const struct tp_chip *c, const struct tp_ptz *p)
{
	int ch = p->ch, i, line;

	if (c->type & FROM_2826) {
		ptz_setup_2827c(c, ch, PTZ_TVI);
		tp_write(c, 0x55, 0x00);
		tp_write(c, 0x5b, 0x00);
		for (line = 0; line < 4; line++) {
			tp_write(c, 0x56 + 6 * line, 0x03);
			for (i = 0; i < 4; i++)
				tp_write(c, 0x57 + 6 * line + i,
					 p->data[4 * line + i]);
		}
		ptz_start_new(c, ch);
	} else if (c->type != TP2802) {
		ptz_setup_old(c, ch, PTZ_TVI);
		tp_update(c, 0xbb, 0x11 << ch, 0);
		tp_write(c, TP_PAGE, 0);
		ptz_clear_third(c, ch);
		tvi_write_old(c, ch, 0x03, p->data);
		tp_write(c, TP_PAGE, PAGE_DATA);
		tvi_write_old(c, ch, 0x03, p->data + 8);
		tp_write(c, 0xbb, BIT(ch));
	}
}

/* An AHD camera takes some commands only when they come four times */
void tp_ptz_repeat(const struct tp_chip *c, const struct tp_ptz *p)
{
	static const u8 none[8];
	int ch = p->ch, i;
	u32 mode = p->mode;

	if (!(c->type & FROM_2826))
		return;
	if (c->type & FAM_2826)
		ptz_setup_new(c, ch, mode);
	else
		ptz_setup_2827c(c, ch, mode);
	ptz_clear(c);
	if (c->type & FAM_2826) {
		if (mode != PTZ_HDA_1080P &&
		    (mode < PTZ_HDA_3M18 || mode > PTZ_HDA_4M15))
			return;
		acp_send_new(c, ch, p->data);
		for (i = 0; i < 3; i++)
			ptz_start_new(c, ch);
	} else if (mode == PTZ_HDA_4M25 || mode == PTZ_HDA_4M15) {
		ptz_fifo(c, none, 8);
		ptz_start_new(c, ch);
		for (i = 0; i < 4; i++) {
			ptz_fifo_reversed(c, p->data);
			ptz_start_new(c, ch);
		}
	}
}

/* ---- what a camera answers ---- */

/*
 * A Pelco byte in 48 samples, the first one in the highest bit: a run of more
 * than two ones is a 1, a shorter one is a 0.
 */
static u8 pelco_decode(const u8 *samples)
{
	bool in_run = true;
	int i, ones = 0, bits = 0;
	u8 out = 0;

	for (i = 0; i < 48 && bits < 8; i++) {
		if (samples[i / 8] << (i % 8) & 0x80) {
			ones++;
			in_run = true;
			continue;
		}
		if (in_run) {
			out = out << 1 | (ones > 2);
			bits++;
			ones = 0;
		}
		in_run = false;
	}
	if (bits < 8 && in_run && ones > 2)
		out = out << 1 | 1;
	return out;
}

/*
 * p->mode: 0 and 1 are 16 bytes of TVI, 2-4 are four Pelco bytes, others are
 * 7 bytes from the FIFO. The chips before TP2826 have 8 bytes of TVI only.
 * The rest of p->data stays as it is.
 */
void tp_ptz_receive(const struct tp_chip *c, struct tp_ptz *p)
{
	u8 samples[6];
	int i, n;

	if (!(c->type & FROM_2826)) {
		tp_write(c, TP_PAGE, 0);
		for (i = 0; i < 8; i++)
			p->data[i] = tp_read(c, OLD_REG(0x8c, p->ch) + i + i / 4);
		return;
	}
	tp_write(c, TP_PAGE, p->ch);
	if (p->mode < 2) {
		for (i = 0; i < 16; i++)
			p->data[i] = tp_read(c, 0x8c + i + i / 4 * 2);
	} else if (p->mode < 5) {
		for (n = 0; n < 4; n++) {
			for (i = 0; i < 6; i++)
				samples[i] = tp_read(c, 0x8a + 6 * n + i);
			p->data[n] = pelco_decode(samples);
		}
	} else {
		for (i = 0; i < 7; i++)
			p->data[i] = tp_read(c, 0xa3);
	}
}
