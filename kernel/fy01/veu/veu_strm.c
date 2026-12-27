// SPDX-License-Identifier: GPL-2.0
/*
 * The stream buffer of a channel: a ring of coded frames, released in the order
 * they were coded in.
 */
#include <linux/align.h>
#include <linux/minmax.h>

#include "veu.h"

#define FRAME_ALIGN	1024	/* the hardware's addresses are in KiB */

void veu_strm_reset(struct veu_strm *s)
{
	s->wr = 0;
	s->head = 0;
	s->cnt = 0;
	s->max_used = 0;
}

struct veu_frame *veu_strm_oldest(struct veu_strm *s)
{
	return s->cnt ? &s->frames[s->head] : NULL;
}

u32 veu_strm_room(struct veu_strm *s, u32 least, u32 good, u32 *off)
{
	u32 rd, end, start;

	if (!s->cnt) {
		*off = 0;
		return s->size >= least ? s->size : 0;
	}
	rd = s->frames[s->head].off;
	if (s->wr <= rd) {
		*off = s->wr;
		return rd - s->wr >= least ? rd - s->wr : 0;
	}
	end = s->size - s->wr;
	start = rd;
	if (end >= good || (end >= least && end >= start)) {
		*off = s->wr;
		return end;
	}
	*off = 0;
	return start >= least ? start : 0;
}

void veu_strm_add(struct veu_strm *s, const struct veu_frame *f)
{
	s->frames[(s->head + s->cnt) % VEU_FRAMES] = *f;
	s->cnt++;
	s->wr = min(ALIGN(f->off + f->len, FRAME_ALIGN), s->size);
	s->max_used = max(s->max_used, veu_strm_used(s));
}

bool veu_strm_release(struct veu_strm *s)
{
	if (!s->cnt)
		return false;
	s->head = (s->head + 1) % VEU_FRAMES;
	if (!--s->cnt)
		s->wr = 0;
	return true;
}

/* With the gaps between the frames */
u32 veu_strm_used(const struct veu_strm *s)
{
	u32 rd;

	if (!s->cnt)
		return 0;
	rd = s->frames[s->head].off;
	return s->wr > rd ? s->wr - rd : s->size - rd + s->wr;
}
