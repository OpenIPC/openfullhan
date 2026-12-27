// SPDX-License-Identifier: GPL-2.0
/*
 * What the encoder takes from the background model: how much of a picture
 * moves, for AVBR, and for smart channels a class for each block and whether
 * there is a new background.
 *
 * There is one question at a time for a channel, just before its picture is
 * coded. A model that does not answer in time does not hold the encoder up: the
 * picture goes on without data, and there is no other question before the
 * answer has come. The question holds the memory for the map until then.
 */
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/string.h>

#include "veu.h"

#define ANSWER_TIMEOUT	msecs_to_jiffies(100)
#define MAPS		5		/* in the channel's memory, used in turn */
#define NO_CLASS	0xff
#define SEQ_BITS	24

static DEFINE_SPINLOCK(ask_lock);

/* Called by the model, once for each question that it took */
static void answer(u32 value, const struct veu_bgm_answer *a)
{
	struct veu_mem *mem = NULL;
	struct veu_ask *ask;
	unsigned long flags;

	if (value >> SEQ_BITS >= VEU_MAX_CHN)
		return;
	ask = &veu_chns[value >> SEQ_BITS].ask;
	spin_lock_irqsave(&ask_lock, flags);
	if (ask->mem && ask->value == value) {
		mem = ask->mem;
		ask->mem = NULL;
		ask->data = a;
		if (a) {
			ask->permille = min(a->permille, 1000u);
			ask->renewals = a->renewals;
		}
		complete(&ask->done);
	}
	spin_unlock_irqrestore(&ask_lock, flags);
	if (!mem)
		return;
	veu_mem_put(mem);
	module_put(THIS_MODULE);
}

static u32 map_size(const struct veu_chn *c)
{
	return ALIGN(veu_ctu_cols(c->mem_w) * DIV_ROUND_UP(c->mem_h, 64) * 16, 1024);
}

/* Ask, and wait for a short time. False if there is no answer or no data. */
static bool ask_model(struct veu_chn *c, u64 pts, void __iomem **map)
{
	struct veu_ask *ask = &c->ask;
	struct veu_bgm_question q = {
		.answer = answer, .w = c->cur_w, .h = c->cur_h, .pts = pts,
	};
	u32 off = c->layout.maps + ask->slot * map_size(c);
	bool taken = false, data;

	spin_lock_irq(&ask_lock);
	if (!ask->mem) {
		/* The model has the last question no more */
		ask->seq++;
		ask->value = c->id << SEQ_BITS | (ask->seq & (BIT(SEQ_BITS) - 1));
		ask->mem = veu_mem_get(c->mem);
		ask->data = false;
		reinit_completion(&ask->done);
		taken = true;
	}
	spin_unlock_irq(&ask_lock);
	if (!taken)
		return false;

	__module_get(THIS_MODULE);
	ask->slot = (ask->slot + 1) % MAPS;
	q.value = ask->value;
	q.map.phys = c->mem->phys + off;
	q.map.user = c->mem->user + off;
	q.map.size = map_size(c);
	q.map.virt = (void __force *)(c->mem->virt + off);
	*map = c->mem->virt + off;
	/* To see whether a map came with the answer */
	memset_io(*map, NO_CLASS, c->cur_w / 16);

	if (SYS_BIND_SendData(FY_ID_VENC, 0, c->id, 0, VEU_BGM_QUESTION, &q))
		answer(q.value, NULL);		/* nobody has it */
	wait_for_completion_timeout(&ask->done, ANSWER_TIMEOUT);

	spin_lock_irq(&ask_lock);
	data = !ask->mem && ask->data;
	spin_unlock_irq(&ask_lock);
	return data;
}

/*
 * The classes of a picture into c->buf->classes[c->map_now]; all moving if they
 * are not known, which is how a picture of a normal channel is coded.
 */
void veu_smart_ask(struct veu_chn *c, u64 pts, u32 *moving, u32 *still)
{
	u32 blocks = c->cur_w * c->cur_h / 256, i;
	u8 *classes = c->buf->classes[c->map_now];
	void __iomem *map;

	*moving = 0;
	*still = 0;
	c->bg_data = false;
	memset(classes, VEU_CLASS_MOVING, blocks);
	if (!c->smart && c->rc.cfg.mode != VRC_AVBR)
		return;

	c->bg_data = ask_model(c, pts, &map);
	if (!c->bg_data) {
		c->count.no_data++;
		return;
	}
	*moving = c->ask.permille * blocks / 1000;
	*still = blocks - *moving;
	if (!c->smart || readb(map) == NO_CLASS)
		return;
	memcpy_fromio(classes, map, blocks);
	for (i = 0; i < blocks; i++)
		classes[i] &= 7;
}

/*
 * I pictures come with a new background, not with every GOP. A GOP starts with
 * a refresh picture instead, which refers to the last I picture only. Without
 * data the GOPs are normal ones.
 */
enum vrc_type veu_smart_type(struct veu_chn *c)
{
	if (!c->bg_data)
		return c->n >= c->rc.cfg.gop ? VRC_I : VRC_P;
	if (!c->renewals_known) {
		c->renewals = c->ask.renewals;
		c->renewals_known = true;
	}
	/* The numbers of the pictures have 16 bits */
	if (c->ask.renewals != c->renewals || c->n >= 32000)
		return VRC_I;
	return c->n % c->rc.cfg.gop ? VRC_P : VRC_REFRESH;
}

/* The classes that the next picture compares with are those of this one */
void veu_smart_done(struct veu_chn *c, bool intra)
{
	c->map_now ^= 1;
	if (intra) {
		c->renewals = c->ask.renewals;
		c->renewals_known = c->bg_data;
	}
}

/* ---- classes in the CTU table ---- */

/* Of four blocks: the mean of the means of the diagonals, each rounded down */
static u32 mean(u32 a, u32 b, u32 c, u32 d)
{
	return ((a + d) / 2 + (b + c) / 2) / 2;
}

/* The CTU's 16 blocks, then those of 32x32, then itself */
void veu_smart_classes(const struct veu_chn *c, const u8 *map, u32 col, u32 row, u8 cls[21])
{
	u32 w = c->cur_w / 16, h = c->cur_h / 16, i, x, y;

	for (i = 0; i < 16; i++) {
		x = min(col * 4 + i % 4, w - 1);
		y = min(row * 4 + i / 4, h - 1);
		cls[i] = map[y * w + x];
	}
	for (i = 0; i < 4; i++) {
		x = i / 2 * 8 + i % 2 * 2;
		cls[16 + i] = mean(cls[x], cls[x + 1], cls[x + 4], cls[x + 5]);
	}
	cls[20] = mean(cls[16], cls[17], cls[18], cls[19]);
}

/* What does not move gets a higher QP: it is in the reference already */
u32 veu_smart_qp(s32 qp, u32 cls)
{
	s32 top = min(qp + 8, 38);

	if (top > qp)
		qp += (top - qp) * (7 - (s32)cls) / 7;
	return qp;
}
