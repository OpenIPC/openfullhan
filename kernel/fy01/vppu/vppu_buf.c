// SPDX-License-Identifier: GPL-2.0
/*
 * The two work buffers. Scaling by more than 4 is done in steps, and the
 * picture between two steps is here.
 *
 * vppu.ko gives every job the start of the buffer, so jobs that run at the
 * same time write over each other's pictures. Here each job has its own part.
 */

#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/wait.h>

#include "vppu_mpp.h"

/* How long to wait for other jobs to give their part back */
#define BUF_WAIT_MS		200

struct buf_part {
	struct list_head node;
	u32 job;
	u32 offset;
	u32 size;
	bool reuse;
};

static struct vppu_buf {
	u32 phys;
	u32 size;
	struct list_head parts;		/* by offset */
} bufs[BUF_CNT];

static DEFINE_MUTEX(buf_lock);
static DECLARE_WAIT_QUEUE_HEAD(buf_wait);

static u32 part_get(struct vppu_buf *b, u32 job, u32 size, bool reuse, bool *others)
{
	struct list_head *pos = &b->parts;
	struct buf_part *p, *next;
	u32 offset = 0;

	list_for_each_entry(p, &b->parts, node) {
		if (p->job != job)
			*others = true;
		if (!reuse || !p->reuse || p->job != job)
			continue;
		next = list_next_entry(p, node);
		if (p->size >= size ||
		    p->offset + size <= (list_is_last(&p->node, &b->parts) ?
					 b->size : next->offset)) {
			p->size = max(p->size, size);
			return b->phys + p->offset;
		}
	}

	list_for_each_entry(p, &b->parts, node) {
		if (p->offset - offset >= size)
			break;
		offset = p->offset + p->size;
		pos = &p->node;
	}
	if (offset > b->size || b->size - offset < size)
		return 0;

	p = kzalloc_obj(*p);
	if (!p)
		return 0;
	p->job = job;
	p->offset = offset;
	p->size = size;
	p->reuse = reuse;
	list_add(&p->node, pos);
	return b->phys + offset;
}

u32 vppu_buf_get(enum vppu_buf_id id, u32 job, u32 size, bool reuse)
{
	struct vppu_buf *b = &bufs[id];
	unsigned long end = jiffies + msecs_to_jiffies(BUF_WAIT_MS);
	DEFINE_WAIT_FUNC(wait, woken_wake_function);
	u32 phys;

	if (!size || size > b->size)
		return 0;
	size = ALIGN(size, 8);

	add_wait_queue(&buf_wait, &wait);
	for (;;) {
		bool others = false;

		mutex_lock(&buf_lock);
		phys = part_get(b, job, size, reuse, &others);
		mutex_unlock(&buf_lock);
		if (phys || !others || time_after_eq(jiffies, end))
			break;
		wait_woken(&wait, TASK_UNINTERRUPTIBLE, end - jiffies);
	}
	remove_wait_queue(&buf_wait, &wait);
	return phys;
}

void vppu_buf_free(u32 job)
{
	struct buf_part *p, *tmp;
	bool freed = false;
	int i;

	mutex_lock(&buf_lock);
	for (i = 0; i < BUF_CNT; i++) {
		if (!bufs[i].phys)
			continue;
		list_for_each_entry_safe(p, tmp, &bufs[i].parts, node) {
			if (p->job != job)
				continue;
			list_del(&p->node);
			kfree(p);
			freed = true;
		}
	}
	mutex_unlock(&buf_lock);
	if (freed)
		wake_up_all(&buf_wait);
}

void vppu_buf_info(enum vppu_buf_id id, u32 *phys, u32 *size)
{
	*phys = bufs[id].phys;
	*size = bufs[id].size;
}

int vppu_buf_init(u32 tde_size, u32 vgs_size)
{
	static const char * const names[BUF_CNT] = { "vppu_tde", "vppu_vgs" };
	int i;

	bufs[BUF_TDE].size = tde_size;
	bufs[BUF_VGS].size = vgs_size;
	for (i = 0; i < BUF_CNT; i++) {
		INIT_LIST_HEAD(&bufs[i].parts);
		bufs[i].phys = 0;
	}
	for (i = 0; i < BUF_CNT; i++) {
		if (!bufs[i].size)
			continue;
		bufs[i].phys = CMPI_MmzMalloc(NULL, names[i], bufs[i].size);
		if (!bufs[i].phys) {
			pr_err("vppu: no media memory for %s, %u bytes\n", names[i], bufs[i].size);
			vppu_buf_exit();
			return -ENOMEM;
		}
	}
	return 0;
}

void vppu_buf_exit(void)
{
	int i;

	for (i = 0; i < BUF_CNT; i++) {
		if (bufs[i].phys)
			CMPI_MmzFree(bufs[i].phys, NULL);
		bufs[i].phys = 0;
	}
}
