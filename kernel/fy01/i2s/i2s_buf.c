// SPDX-License-Identifier: GPL-2.0-only
/*
 * The buffers that libmpi queues, and the copying between them and the ring
 * that the DMA uses. Only this code runs after an interrupt.
 *
 * With mixed data a buffer has the frames as they are on the bus. With channel
 * data (recording only) each channel has its own buffers.
 */
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/slab.h>
#include <linux/swab.h>
#include <asm/cacheflush.h>

#include "i2s.h"
#include "media-mem.h"
#include "sys.h"

/*
 * Bytes of media memory from phys on. User space gives these addresses, and
 * the copying must not leave its memory.
 */
static u32 media_room(u32 phys)
{
	unsigned long offset;
	fyl_mmb_t *mmb = fyl_mmb_getby_phys_2(phys, &offset);

	return mmb && offset < mmb->length ? mmb->length - offset : 0;
}

/* ---- queues ---- */

static void buf_free(struct i2s_buf *b)
{
	iounmap((void __iomem *)b->virt);
	kfree(b);
}

static void unmap_work(struct work_struct *work)
{
	struct i2s_dev *i2s = container_of(work, struct i2s_dev, unmap_work);
	struct i2s_buf *b, *n;
	LIST_HEAD(done);

	spin_lock_bh(&i2s->lock);
	list_splice_init(&i2s->done, &done);
	spin_unlock_bh(&i2s->lock);
	list_for_each_entry_safe(b, n, &done, list)
		buf_free(b);
}

static struct i2s_queue *queue_of(struct i2s_dev *i2s, u32 chn)
{
	if (i2s->format == I2S_FMT_MIX)
		return &i2s->mix;
	return chn < i2s->chn_num ? &i2s->chn[chn] : NULL;
}

int i2s_buf_enqueue(struct i2s_dev *i2s, u32 chn, u32 phys, u32 size)
{
	struct i2s_queue *q = queue_of(i2s, chn);
	u32 step = i2s_step(i2s, i2s->period);
	struct i2s_buf *b;
	int ret = 0;

	if (!q) {
		dev_err(i2s->dev, "no channel %u\n", chn);
		return -EINVAL;
	}
	if (!step || !size || size % step) {
		dev_err(i2s->dev, "a buffer of %#x bytes, with %#x a period\n", size, step);
		return -EINVAL;
	}
	if (size > media_room(phys)) {
		dev_err(i2s->dev, "no media memory for %#x bytes at %#x\n", size, phys);
		return -EINVAL;
	}

	b = kzalloc(sizeof(*b), GFP_KERNEL);
	if (!b)
		return -ENOMEM;
	b->phys = phys;
	b->size = size;
	/* User space may have it cached; the copying cleans the cache */
	b->virt = (u8 *)ioremap_cache(phys, size);
	if (!b->virt) {
		kfree(b);
		return -ENOMEM;
	}

	spin_lock_bh(&i2s->lock);
	if (q->count + !!q->cur < I2S_MAX_BUFS) {
		list_add_tail(&b->list, &q->idle);
		q->count++;
	} else {
		ret = -ENOSPC;
	}
	spin_unlock_bh(&i2s->lock);
	if (ret) {
		dev_err(i2s->dev, "too many buffers\n");
		buf_free(b);
	}
	return ret;
}

static void queue_flush(struct i2s_dev *i2s, struct i2s_queue *q)
{
	if (q->cur)
		list_add_tail(&q->cur->list, &i2s->done);
	q->cur = NULL;
	list_splice_tail_init(&q->idle, &i2s->done);
	q->count = 0;
	q->stamps = 0;
}

/* Give up all buffers. Their memory is the caller's when this returns. */
void i2s_buf_flush(struct i2s_dev *i2s)
{
	int i;

	spin_lock_bh(&i2s->lock);
	queue_flush(i2s, &i2s->mix);
	for (i = 0; i < I2S_MAX_CHN; i++)
		queue_flush(i2s, &i2s->chn[i]);
	spin_unlock_bh(&i2s->lock);
	schedule_work(&i2s->unmap_work);
	flush_work(&i2s->unmap_work);
}

int i2s_buf_time_stamp(struct i2s_dev *i2s, struct i2s_time_stamp *ts)
{
	struct i2s_queue *q = queue_of(i2s, ts->chn);
	const struct i2s_stamp *s;

	if (!q) {
		dev_err(i2s->dev, "no channel %u\n", ts->chn);
		return -EINVAL;
	}
	ts->state = 0;
	ts->phys = 0;
	ts->pts = 0;
	spin_lock_bh(&i2s->lock);
	if (q->stamps) {
		s = &q->stamp[q->first];
		ts->state = 1;
		ts->phys = s->phys;
		ts->pts = s->pts;
		q->first = (q->first + 1) % I2S_MAX_BUFS;
		q->stamps--;
	}
	spin_unlock_bh(&i2s->lock);
	return 0;
}

void i2s_buf_info(struct i2s_dev *i2s, struct i2s_info *info)
{
	const struct i2s_buf *b;
	int i;

	spin_lock_bh(&i2s->lock);
	info->node = i2s->node;
	info->need_buf = 1;
	b = i2s->mix.cur;
	if (b) {
		info->mix_buf = b->phys;
		info->mix_ptr = b->phys + b->pos;
	}
	for (i = 0; i < I2S_MAX_CHN && i2s->format == I2S_FMT_CHN; i++) {
		const struct i2s_buf *c = i2s->chn[i].cur;

		if (!c)
			continue;
		info->chn_buf[i] = c->phys;
		info->chn_ptr[i] = c->phys + c->pos;
		b = c;
	}
	if (b) {
		info->cur_size = b->pos;
		info->buf_size = b->size;
		info->need_buf = 0;
	}
	spin_unlock_bh(&i2s->lock);
}

/* ---- after a period; the lock is held ---- */

static struct i2s_buf *queue_next(struct i2s_queue *q)
{
	struct i2s_buf *b = q->cur;

	if (b)
		return b;
	b = list_first_entry_or_null(&q->idle, struct i2s_buf, list);
	if (b) {
		list_del(&b->list);
		q->count--;
		b->pts = SYS_GetSyncTimeStamp();
		q->cur = b;
	}
	return b;
}

/* This many bytes are done; put the buffer away when it is full */
static void queue_advance(struct i2s_dev *i2s, struct i2s_queue *q, u32 len)
{
	struct i2s_buf *b = q->cur;

	b->pos += len;
	/* The period or the number of channels may have changed since */
	if (b->pos < b->size && b->size - b->pos >= len)
		return;
	if (i2s->mode == I2S_MODE_RX) {
		u32 last = (q->first + q->stamps) % I2S_MAX_BUFS;

		q->stamp[last].phys = b->phys;
		q->stamp[last].pts = b->pts;
		if (q->stamps < I2S_MAX_BUFS)
			q->stamps++;
		else
			q->first = (q->first + 1) % I2S_MAX_BUFS;
	}
	q->cur = NULL;
	list_add_tail(&b->list, &i2s->done);
	atomic_inc(&i2s->events);
}

/* The hardware has the first of two samples in a word's high half */
static void copy_swap(struct i2s_dev *i2s, void *to, const void *from, u32 len)
{
	const u32 *s = from;
	u32 *d = to, i;

	if (i2s->chn_num >= 16 || i2s->chn_width == 16) {
		for (i = 0; i < len / 4; i++)
			d[i] = ror32(s[i], 16);
	} else if (i2s->chn_width == 32) {
		memcpy(to, from, len);
	} else {
		for (i = 0; i < len / 4; i++)
			d[i] = swab32(s[i]);
	}
}

/*
 * Against a pop when the sound starts: raise the volume of each frame's second
 * sample from nothing, in as many steps as AI2S_SET_VOLUME_CNT said. It waits
 * for sound; only with 16 or 20 channels, as in i2s.ko.
 */
static void fade_in(struct i2s_dev *i2s, void *data, u32 len)
{
	u32 frame = i2s_bus_width(i2s) / 8, i;

	if (i2s->chn_num < 16 || i2s->vol_step >= i2s->vol_steps || len < frame ||
	    !((s16 *)data)[1])
		return;
	for (i = 0; i + frame <= len && i2s->vol_step < i2s->vol_steps; i += frame) {
		s16 *sample = data + i + 2;

		*sample = (int)i2s->vol_step++ * *sample / (int)i2s->vol_steps;
	}
}

static u8 *ring_node(struct i2s_dev *i2s, u32 node)
{
	return i2s->ring + node * i2s->run_period;
}

static void ring_sync(struct i2s_dev *i2s, u32 node, enum dma_data_direction dir)
{
	dma_addr_t at = i2s->ring_dma + node * i2s->run_period;

	if (dir == DMA_FROM_DEVICE)
		dma_sync_single_for_cpu(i2s->dev, at, i2s->run_period, dir);
	else
		dma_sync_single_for_device(i2s->dev, at, i2s->run_period, dir);
}

static void rx_mix(struct i2s_dev *i2s, const void *data)
{
	struct i2s_buf *b = queue_next(&i2s->mix);
	u32 len = i2s->run_period;

	if (!b)
		return;
	if (len <= b->size - b->pos) {
		copy_swap(i2s, b->virt + b->pos, data, len);
		fade_in(i2s, b->virt + b->pos, len);
		__cpuc_flush_dcache_area(b->virt + b->pos, len);
	}
	queue_advance(i2s, &i2s->mix, len);
}

/* Two channels' samples are swapped on the bus: 1, 0, 3, 2... */
static void rx_chns(struct i2s_dev *i2s, const u8 *data)
{
	u32 bytes = i2s_chn_bytes(i2s), frame = bytes * i2s->chn_num;
	u32 frames = i2s->run_period / frame, len = frames * bytes, chn, i;

	for (chn = 0; chn < i2s->chn_num; chn++) {
		struct i2s_queue *q = &i2s->chn[chn];
		struct i2s_buf *b = queue_next(q);
		u32 at = chn ^ 1;
		const u8 *s;
		u8 *d;

		if (!b)
			continue;
		if (at >= i2s->chn_num)
			at = chn;
		s = data + at * bytes;
		d = b->virt + b->pos;
		if (len <= b->size - b->pos) {
			if (bytes == 2) {
				for (i = 0; i < frames; i++, s += frame)
					((u16 *)d)[i] = *(const u16 *)s;
			} else {
				for (i = 0; i < frames; i++, s += frame)
					memcpy(d + i * bytes, s, bytes);
			}
			__cpuc_flush_dcache_area(d, len);
		}
		queue_advance(i2s, q, len);
	}
}

/* One period is being played, one is ready; fill the third */
static void tx_mix(struct i2s_dev *i2s, u32 node)
{
	struct i2s_buf *b = i2s->format == I2S_FMT_MIX ? queue_next(&i2s->mix) : NULL;
	u32 len = i2s->run_period;
	void *to = ring_node(i2s, node);

	if (!b || len > b->size - b->pos) {
		if (i2s->dirty[node]) {
			memset(to, 0, len);
			ring_sync(i2s, node, DMA_TO_DEVICE);
			i2s->dirty[node] = false;
		}
		i2s->vol_step = 0;
		if (b)
			queue_advance(i2s, &i2s->mix, len);
		return;
	}
	/* What user space wrote uncached must not hide behind old lines */
	__cpuc_flush_dcache_area(b->virt + b->pos, len);
	copy_swap(i2s, to, b->virt + b->pos, len);
	fade_in(i2s, to, len);
	ring_sync(i2s, node, DMA_TO_DEVICE);
	i2s->dirty[node] = true;
	queue_advance(i2s, &i2s->mix, len);
}

static void i2s_tasklet(struct tasklet_struct *t)
{
	struct i2s_dev *i2s = from_tasklet(i2s, t, tasklet);
	int events = atomic_read(&i2s->events);
	int n;

	spin_lock(&i2s->lock);
	for (n = atomic_xchg(&i2s->periods, 0); n > 0; n--) {
		u32 node = i2s->node;

		i2s->node = (node + 1) % I2S_NODES;
		if (i2s->mode == I2S_MODE_TX) {
			tx_mix(i2s, (node + 2) % I2S_NODES);
			continue;
		}
		ring_sync(i2s, node, DMA_FROM_DEVICE);
		if (i2s->format == I2S_FMT_CHN)
			rx_chns(i2s, ring_node(i2s, node));
		else
			rx_mix(i2s, ring_node(i2s, node));
	}
	spin_unlock(&i2s->lock);

	if (atomic_read(&i2s->events) != events) {
		schedule_work(&i2s->unmap_work);
		wake_up_interruptible(&i2s->wait);
	}
}

void i2s_buf_init(struct i2s_dev *i2s)
{
	int i;

	spin_lock_init(&i2s->lock);
	INIT_LIST_HEAD(&i2s->mix.idle);
	for (i = 0; i < I2S_MAX_CHN; i++)
		INIT_LIST_HEAD(&i2s->chn[i].idle);
	INIT_LIST_HEAD(&i2s->done);
	INIT_WORK(&i2s->unmap_work, unmap_work);
	tasklet_setup(&i2s->tasklet, i2s_tasklet);
	init_waitqueue_head(&i2s->wait);
}
