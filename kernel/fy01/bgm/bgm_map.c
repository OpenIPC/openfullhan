// SPDX-License-Identifier: GPL-2.0
/*
 * The map of what moves: a class from 0 (still) to 7 (moving) for each block of
 * 2x2 pixels of the small picture, 16x16 of the encoder's.
 *
 * Input is the hardware's foreground plane: 2 bits a pixel, bit 0 = differs
 * from the background. The rules:
 *
 * - A foreground pixel is solid if at least three of the 3x3 pixels around it
 *   are foreground. A block with a solid pixel moves: class 5 to 7 by the
 *   number of its foreground pixels.
 * - A block between two such blocks, left and right or above and below, is a
 *   hole in something that moves: 5.
 * - The other blocks next to a solid one get 3, those behind them 1.
 * - Foreground pixels that are not solid are probably noise: 2 to 4.
 * - From one map to the next a class rises by at most 2 if the block does not
 *   move, and falls by at most 1 while the block moves and by 3 when it does
 *   not. So the encoder's QP does not jump to and fro.
 *
 * All of it is done on whole words: 16 pixels or 4 blocks at a time. So the time
 * has a limit that depends on the size only; quiet lines take less.
 */
#include <linux/string.h>
#include <linux/types.h>

#include "bgm.h"

#define PIXELS		0x55555555u		/* a bit every two */
#define BYTES(x)	((u32)(x) * 0x01010101u)

/* ---- four small numbers in a word, each below 128 ---- */

/* 0xff where a >= b */
static u32 not_less(u32 a, u32 b)
{
	u32 m = ((a | BYTES(0x80)) - b) & BYTES(0x80);

	return (m >> 7) * 0xff;
}

static u32 choose(u32 mask, u32 a, u32 b)
{
	return (a & mask) | (b & ~mask);
}

static u32 max4(u32 a, u32 b)
{
	return choose(not_less(a, b), a, b);
}

static u32 min4(u32 a, u32 b)
{
	return choose(not_less(a, b), b, a);
}

/* a - b, but not below 0 */
static u32 less4(u32 a, u32 b)
{
	return max4(a, b) - b;
}

/* ---- pixels ---- */

/* One line, and how many of 3 pixels beside each other are set, in two bits */
static void load_line(struct bgm_map_line *l, const u8 *fg, u32 pitch, u32 w)
{
	u32 n = DIV_ROUND_UP(w, 16), i;

	l->px[n] = 0;
	memcpy(l->px + 1, fg, pitch);
	l->px[n] &= ~0u >> (n * 16 - w) * 2;
	l->px[0] = 0;
	l->px[n + 1] = 0;
	for (i = 1; i <= n; i++)
		l->px[i] &= PIXELS;
	for (i = 1; i <= n; i++) {
		u32 c = l->px[i];
		u32 a = c << 2 | l->px[i - 1] >> 30, b = c >> 2 | l->px[i + 1] << 30;

		l->one[i] = a ^ b ^ c;
		l->two[i] = (a & b) | (a & c) | (b & c);
	}
}

/* The pixels of line b with at least three in the 3x3 around them */
static u32 solid(const struct bgm_map_line *a, const struct bgm_map_line *b,
		 const struct bgm_map_line *c, u32 i)
{
	u32 a1 = a->one[i], b1 = b->one[i], c1 = c->one[i];
	u32 a2 = a->two[i], b2 = b->two[i], c2 = c->two[i];
	u32 carry = (a1 & b1) | (a1 & c1) | (b1 & c1);
	u32 any = a2 | b2 | c2;
	u32 four = (a2 & b2) | (a2 & c2) | (b2 & c2) | (carry & any);

	return (four | ((any | carry) & (a1 ^ b1 ^ c1))) & b->px[i];
}

/* Four numbers of 4 bits to four bytes */
static u32 widen(u32 v)
{
	v = (v | v << 8) & 0x00ff00ff;
	return (v | v << 4) & 0x0f0f0f0f;
}

/* A row of blocks from two lines: classes of what moves, and the noise */
static bool sort_blocks(struct bgm_map_work *t, u32 y, u32 w)
{
	const struct bgm_map_line *l0 = &t->line[(y - 1) & 3], *l1 = &t->line[y & 3];
	const struct bgm_map_line *l2 = &t->line[(y + 1) & 3], *l3 = &t->line[(y + 2) & 3];
	u32 *cls = t->cls[y / 2 + 2] + 1, *weak = t->weak[y / 2 + 2] + 1;
	u32 i, k, n, s, cnt, all = 0;

	for (i = 1; i <= DIV_ROUND_UP(w, 16); i++, cls += 2, weak += 2) {
		n = l1->px[i] + l2->px[i];
		if (!n) {
			memset(cls, 0, 8);
			memset(weak, 0, 8);
			continue;
		}
		n = (n & 0x33333333) + (n >> 2 & 0x33333333);
		s = solid(l0, l1, l2, i) | solid(l1, l2, l3, i);
		s = (s | s >> 2) & 0x11111111;
		all |= s;
		for (k = 0; k < 2; k++, n >>= 16, s >>= 16) {
			u32 moves = widen(s & 0xffff) * 0xff;

			cnt = widen(n & 0xffff);
			cls[k] = (min4(cnt, BYTES(3)) + BYTES(4)) & moves;
			weak[k] = min4(cnt + (not_less(cnt, BYTES(1)) & BYTES(1)), BYTES(4)) &
				  ~moves;
		}
	}
	return all;
}

/* ---- blocks ---- */

static u32 left(const u32 *v)
{
	return v[0] << 8 | v[-1] >> 24;
}

static u32 right(const u32 *v)
{
	return v[0] >> 8 | v[1] << 24;
}

/* 1 for each block that has one of the 3x3 blocks around it in from */
static void spread(u32 (*to)[BGM_MAP_ROW], u32 (*from)[BGM_MAP_ROW], u32 words)
{
	u32 i, k, v;

	for (i = 1; i <= words; i++) {
		for (k = 0, v = 0; k < 3; k++)
			v |= from[k][i] | left(&from[k][i]) | right(&from[k][i]);
		to[1][i] = v;
	}
}

static u32 follow(u32 now, u32 before)
{
	u32 calm = min4(max4(now, less4(before, BYTES(3))), before + BYTES(2));

	return choose(not_less(now, BYTES(5)), max4(now, less4(before, BYTES(1))), calm);
}

static void finish_row(struct bgm_map_work *t, u32 row, u32 words, const u32 *before, u32 *out)
{
	const u32 *cls = t->cls[row], *up = t->cls[row - 1], *down = t->cls[row + 1];
	u32 i, v, hole;

	for (i = 1; i <= words; i++) {
		/* 5 to 7 have bit 2, and nothing else has it */
		hole = (left(&cls[i]) & right(&cls[i])) | (up[i] & down[i]);
		hole = (hole >> 2 & BYTES(1)) * 5;
		v = (t->near[1][row][i] & BYTES(1)) | (t->near[0][row][i] << 1 & BYTES(2));
		v = max4(max4(v, t->weak[row][i]), hole);
		v = choose(not_less(cls[i], BYTES(1)), cls[i], v);
		out[i - 1] = follow(v, before[i - 1]);
	}
}

/*
 * before: the last map of the same size, or NULL. fg: lines of pitch bytes,
 * which is w / 4 rounded up.
 */
void bgm_map_make(struct bgm_map_work *t, const u8 *fg, u32 pitch, u32 w, u32 h,
		  const u8 *before, u8 *map)
{
	const u32 cols = w / 2, rows = h / 2, words = DIV_ROUND_UP(cols, 4);
	u32 y, k, old[BGM_MAP_ROW] = {}, out[BGM_MAP_ROW];

	/* Nothing moves in the two rows of border on each side */
	memset(t->line, 0, sizeof(t->line));
	memset(t->cls, 0, sizeof(t->cls[0]) * (rows + 4));
	memset(t->weak, 0, sizeof(t->weak[0]) * (rows + 4));
	for (k = 0; k < 3; k++)
		memset(t->near[k], 0, sizeof(t->near[0][0]) * (rows + 4));
	memset(t->moves, 0, rows + 4);
	memset(t->has, 0, rows + 4);
	load_line(&t->line[0], fg, pitch, w);
	for (y = 0; y < h; y += 2) {
		/* Four lines are there at a time: y - 1 to y + 2 */
		for (k = 1; k < 3; k++) {
			if (y + k < h)
				load_line(&t->line[(y + k) & 3], fg + (y + k) * pitch, pitch, w);
			else
				memset(&t->line[(y + k) & 3], 0, sizeof(t->line[0]));
		}
		t->moves[y / 2 + 2] = sort_blocks(t, y, w);
	}

	for (y = 1; y < rows + 3; y++)
		if (t->moves[y - 1] || t->moves[y] || t->moves[y + 1]) {
			for (k = 1; k <= words; k++)
				t->near[2][y][k] = t->cls[y][k] >> 2 & BYTES(1);
			t->has[y] = true;
		}
	for (y = 1; y < rows + 3; y++)
		if (t->has[y])
			spread(&t->near[0][y - 1], &t->near[2][y - 1], words);
	for (y = 2; y < rows + 2; y++) {
		if (t->has[y - 1] || t->has[y] || t->has[y + 1])
			spread(&t->near[1][y - 1], &t->near[0][y - 1], words);
		if (before)
			memcpy(old, before + (y - 2) * cols, cols);
		finish_row(t, y, words, old, out);
		memcpy(map + (y - 2) * cols, out, cols);
	}
}
