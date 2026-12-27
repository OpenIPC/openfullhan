// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fullhan FH8852V201 ARC coprocessor: its firmware and the message rings
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/list.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <mach/pmu.h>

#include "fh_media.h"

#define ARC_FIRMWARE		"rtthread_arc_FH8852V201.bin"

/* The top 512 KiB of the DDR, as the ARC addresses them */
#define ARC_MEM_BASE		0xbff80000
#define ARC_MEM_SIZE		SZ_512K
#define ARC_FIRMWARE_MAX	0x75000
#define ARC_FIRMWARE_CLOCK	0x11c

#define ARC_INFO_MAGIC		0x5b5bb5b5
#define ARC_INFO_SIZE		SZ_8K
#define ARC_INFO_RINGS		0x0c
#define ARC_INFO_HEADER		0x80

#define ARC_RING_READ		0x04
#define ARC_RING_WRITE		0x20
#define ARC_RING_DATA		0x40

#define ARC_PACKET_MAGIC	0x6b706278
#define ARC_PACKET_ALIGN	32
#define ARC_PACKET_MAX		512
#define ARC_REQUEST		0xaa
#define ARC_REPLY		0x2b
#define ARC_COMMAND		0x2a
#define ARC_SERVICE_RPC		0
#define ARC_SERVICE_VBUS	0x10000000
#define ARC_RPC_QUEUE(cmd)	((cmd) >> 14 & 0xf)

#define ARC_VBUS_OPEN		1
#define ARC_VBUS_ENABLE		2
#define ARC_VBUS_CALL		4

#define ARC_BOOT_MS		600
#define ARC_REPLY_MS		1000
#define ARC_POLL_MS		40

struct arc_packet {
	u32 magic;
	u16 size;
	u8 type;
	u8 queue;
	u32 sum;
	u32 service;
	u32 sequence;
};

struct arc_ring {
	void __iomem *regs;
	u32 size;
};

/* A request that is not answered yet */
struct arc_wait {
	struct list_head node;
	struct completion done;
	u32 sequence;
	/* Of the reply, or an error */
	int size;
	u32 reply[8];
};

struct fh_arc {
	struct device *dev;
	int irq;
	struct clk *clk;
	void __iomem *mem;
	u32 channel;

	/* Starts and stops; the first of the locks */
	struct mutex lock;
	u32 starts;

	/* What is sent */
	struct mutex send;
	bool running;
	struct arc_ring tx, rx;
	u32 sequence;

	/* The receiver and those who wait for it */
	spinlock_t rx_lock;
	struct list_head waits;

	void (*ready)(void *data);
	void *ready_data;
};

static void arc_ring_copy_in(struct arc_ring *ring, u32 pos, const void *data,
			     u32 size)
{
	u32 first;

	pos %= ring->size;
	first = min(size, ring->size - pos);
	memcpy_toio(ring->regs + ARC_RING_DATA + pos, data, first);
	memcpy_toio(ring->regs + ARC_RING_DATA, data + first, size - first);
}

static void arc_ring_copy_out(struct arc_ring *ring, u32 pos, void *data,
			      u32 size)
{
	u32 first;

	pos %= ring->size;
	first = min(size, ring->size - pos);
	memcpy_fromio(data, ring->regs + ARC_RING_DATA + pos, first);
	memcpy_fromio(data + first, ring->regs + ARC_RING_DATA, size - first);
}

/* Both are whole words here */
static u32 arc_sum(const struct arc_packet *packet, const u32 *data)
{
	const u32 *head = (const u32 *)packet;
	u32 sum = 0, i;

	for (i = 0; i < sizeof(*packet) / 4; i++)
		sum += head[i];
	sum -= packet->sum;
	for (i = 0; i < DIV_ROUND_UP(packet->size, 4); i++)
		sum += data[i];

	return sum;
}

static void arc_receive_packet(struct fh_arc *arc,
			       const struct arc_packet *packet,
			       const u32 *data)
{
	struct arc_wait *wait;

	if (packet->type == ARC_REPLY) {
		list_for_each_entry(wait, &arc->waits, node) {
			if (packet->sequence != wait->sequence)
				continue;
			memcpy(wait->reply, data, sizeof(wait->reply));
			wait->size = packet->size;
			list_del_init(&wait->node);
			complete(&wait->done);
			break;
		}
	} else if (packet->type == ARC_COMMAND &&
		   packet->service == ARC_SERVICE_VBUS &&
		   packet->size >= 8 && !memcmp(data, "HEVC_CB", 8)) {
		if (arc->ready)
			arc->ready(arc->ready_data);
	}
}

static void arc_receive(struct fh_arc *arc)
{
	struct arc_ring *ring = &arc->rx;
	u32 data[ARC_PACKET_MAX / 4];
	struct arc_packet packet;
	u32 rd, wr, used, slot;
	unsigned long flags;

	spin_lock_irqsave(&arc->rx_lock, flags);
	rd = readl(ring->regs + ARC_RING_READ);
	wr = readl(ring->regs + ARC_RING_WRITE);
	if (rd >= ring->size || wr >= ring->size ||
	    !IS_ALIGNED(rd | wr, ARC_PACKET_ALIGN)) {
		dev_err_ratelimited(arc->dev, "ARC ring %#x %#x\n", rd, wr);
		goto unlock;
	}

	while (rd != wr) {
		used = (wr + ring->size - rd) % ring->size;
		arc_ring_copy_out(ring, rd, &packet, sizeof(packet));
		slot = ALIGN(sizeof(packet) + packet.size, ARC_PACKET_ALIGN);
		if (packet.magic != ARC_PACKET_MAGIC || slot > used) {
			dev_err_ratelimited(arc->dev, "ARC packet lost\n");
			rd = wr;
			break;
		}

		if (packet.size <= sizeof(data)) {
			memset(data, 0, sizeof(data));
			arc_ring_copy_out(ring, rd + sizeof(packet), data,
					  packet.size);
			if (arc_sum(&packet, data) == packet.sum)
				arc_receive_packet(arc, &packet, data);
			else
				dev_err_ratelimited(arc->dev,
						    "ARC packet damaged\n");
		}
		rd = (rd + slot) % ring->size;
	}
	writel(rd, ring->regs + ARC_RING_READ);

unlock:
	spin_unlock_irqrestore(&arc->rx_lock, flags);
}

static irqreturn_t arc_irq(int irq, void *data)
{
	fh_pmu_arxc_write_ARM_INT_RAWSTAT(0);
	arc_receive(data);

	return IRQ_HANDLED;
}

static int arc_send(struct fh_arc *arc, const struct arc_packet *packet,
		    const void *data)
{
	u32 slot = ALIGN(sizeof(*packet) + packet->size, ARC_PACKET_ALIGN);
	struct arc_ring *ring = &arc->tx;
	u32 rd = readl(ring->regs + ARC_RING_READ);
	u32 wr = readl(ring->regs + ARC_RING_WRITE);

	if (rd >= ring->size || wr >= ring->size)
		return -EIO;
	if (slot >= ring->size - (wr + ring->size - rd) % ring->size)
		return -EBUSY;

	arc_ring_copy_in(ring, wr, packet, sizeof(*packet));
	arc_ring_copy_in(ring, wr + sizeof(*packet), data, packet->size);
	wmb();
	writel((wr + slot) % ring->size, ring->regs + ARC_RING_WRITE);
	wmb();
	fh_pmu_arxc_write_A625_INT_RAWSTAT(1);

	return 0;
}

/* Others may be waiting for an answer at the same time */
static int arc_request(struct fh_arc *arc, u32 service, u8 queue,
		       const u32 *data, u32 size, bool killable,
		       struct arc_wait *wait)
{
	unsigned long end = jiffies + msecs_to_jiffies(ARC_REPLY_MS);
	struct arc_packet packet = {
		.magic = ARC_PACKET_MAGIC,
		.size = size,
		.type = ARC_REQUEST,
		.queue = queue,
		.service = service,
	};
	int ret = -ENODEV;
	long left;

	memset(wait, 0, sizeof(*wait));
	init_completion(&wait->done);
	INIT_LIST_HEAD(&wait->node);

	mutex_lock(&arc->send);
	if (arc->running) {
		if (!++arc->sequence)
			arc->sequence = 1;
		packet.sequence = arc->sequence;
		packet.sum = arc_sum(&packet, data);
		wait->sequence = packet.sequence;
		spin_lock_irq(&arc->rx_lock);
		list_add_tail(&wait->node, &arc->waits);
		spin_unlock_irq(&arc->rx_lock);
		ret = arc_send(arc, &packet, data);
	}
	mutex_unlock(&arc->send);

	while (!ret) {
		if (killable)
			left = wait_for_completion_killable_timeout(&wait->done,
						msecs_to_jiffies(ARC_POLL_MS));
		else
			left = wait_for_completion_timeout(&wait->done,
						msecs_to_jiffies(ARC_POLL_MS));
		if (left > 0)
			break;
		if (left < 0) {
			ret = left;
			break;
		}
		arc_receive(arc);
		if (!completion_done(&wait->done) && time_after(jiffies, end))
			ret = -ETIMEDOUT;
	}

	spin_lock_irq(&arc->rx_lock);
	list_del_init(&wait->node);
	spin_unlock_irq(&arc->rx_lock);
	if (ret) {
		if (ret != -ERESTARTSYS)
			dev_err_ratelimited(arc->dev, "no answer from the ARC: %d\n",
					    ret);
		return ret;
	}
	if (wait->size < 0)
		return wait->size;

	return wait->size < 8 ? -EPROTO : 0;
}

/* The second word of a reply is its result */
static int arc_vbus(struct fh_arc *arc, u8 queue, const u32 *data, u32 size)
{
	struct arc_wait wait;
	int ret;

	ret = arc_request(arc, ARC_SERVICE_VBUS, queue, data, size, false,
			  &wait);
	if (ret)
		return ret;

	return (int)wait.reply[1] < 0 ? -EREMOTEIO : (int)wait.reply[1];
}

int fh_arc_call(struct fh_arc *arc, u32 cmd, const u32 *data, u32 size)
{
	u32 msg[ARC_PACKET_MAX / 4];

	if (WARN_ON(size > sizeof(msg) - 12))
		return -EINVAL;

	msg[0] = arc->channel;
	msg[1] = ARC_VBUS_CALL;
	msg[2] = cmd;
	memcpy(msg + 3, data, size);

	return min(arc_vbus(arc, 1, msg, size + 12), 0);
}

/* The first word is the command; the reply has it, a result and what it gives */
int fh_arc_rpc(struct fh_arc *arc, const u32 *msg, u32 size, u32 *reply,
	       u32 reply_size, bool killable)
{
	struct arc_wait wait;
	int ret;

	if (WARN_ON(reply_size > sizeof(wait.reply)))
		return -EINVAL;
	ret = arc_request(arc, ARC_SERVICE_RPC, ARC_RPC_QUEUE(msg[0]), msg,
			  size, killable, &wait);
	if (ret)
		return ret;
	if (wait.size < reply_size)
		return -EPROTO;
	memcpy(reply, wait.reply, reply_size);

	return 0;
}

/* Counts the starts: what the ARC had been told before one is gone */
u32 fh_arc_starts(struct fh_arc *arc)
{
	return READ_ONCE(arc->starts);
}

/* Of the ARC's own memory, by the address it gives */
void __iomem *fh_arc_mem(struct fh_arc *arc, u32 addr, u32 size)
{
	if (addr < ARC_MEM_BASE || size > ARC_MEM_SIZE ||
	    addr - ARC_MEM_BASE > ARC_MEM_SIZE - size)
		return NULL;

	return arc->mem + (addr - ARC_MEM_BASE);
}

/* Called from the interrupt when the job's block table is ready */
void fh_arc_on_ready(struct fh_arc *arc, void (*ready)(void *), void *data)
{
	unsigned long flags;

	spin_lock_irqsave(&arc->rx_lock, flags);
	arc->ready = ready;
	arc->ready_data = data;
	spin_unlock_irqrestore(&arc->rx_lock, flags);
}

static int arc_load(struct fh_arc *arc)
{
	const struct firmware *fw;
	int ret;

	ret = request_firmware(&fw, ARC_FIRMWARE, arc->dev);
	if (ret)
		return ret;

	if (fw->size < SZ_1K || fw->size > ARC_FIRMWARE_MAX || fw->size % 4) {
		dev_err(arc->dev, "%s: %zu bytes\n", ARC_FIRMWARE, fw->size);
		ret = -EINVAL;
		goto release;
	}

	fh_pmu_arxc_reset(ARC_MEM_BASE);
	memcpy_toio(arc->mem, fw->data, fw->size);
	writel(clk_get_rate(arc->clk), arc->mem + ARC_FIRMWARE_CLOCK);
	wmb();
	fh_pmu_arxc_kickoff();

release:
	release_firmware(fw);

	return ret;
}

static int arc_find_rings(struct fh_arc *arc)
{
	unsigned long end = jiffies + msecs_to_jiffies(ARC_BOOT_MS);
	void __iomem *info;
	u32 addr, pos;

	while (!(addr = fh_pmu_arxc_read_ARM_INT_RAWSTAT())) {
		if (time_after(jiffies, end)) {
			dev_err(arc->dev, "the ARC does not start\n");
			return -ETIMEDOUT;
		}
		msleep(20);
	}

	if (addr < ARC_MEM_BASE ||
	    addr - ARC_MEM_BASE > ARC_MEM_SIZE - ARC_INFO_SIZE)
		goto bad;
	info = arc->mem + (addr - ARC_MEM_BASE);
	if (readl(info) != ARC_INFO_MAGIC)
		goto bad;

	/* The shell's two rings come first */
	pos = ARC_INFO_HEADER + readw(info + ARC_INFO_RINGS) +
	      readw(info + ARC_INFO_RINGS + 2);
	arc->tx.size = readw(info + ARC_INFO_RINGS + 4);
	arc->rx.size = readw(info + ARC_INFO_RINGS + 6);
	if (arc->tx.size <= ARC_RING_DATA + ARC_PACKET_ALIGN ||
	    arc->rx.size <= ARC_RING_DATA + ARC_PACKET_ALIGN ||
	    !IS_ALIGNED(arc->tx.size | arc->rx.size | pos, ARC_PACKET_ALIGN) ||
	    pos + arc->tx.size + arc->rx.size > ARC_INFO_SIZE)
		goto bad;
	arc->tx.regs = info + pos;
	arc->rx.regs = arc->tx.regs + arc->tx.size;
	arc->tx.size -= ARC_RING_DATA;
	arc->rx.size -= ARC_RING_DATA;

	return 0;

bad:
	dev_err(arc->dev, "not the ARC's firmware: %#x\n", addr);

	return -EPROTO;
}

static int arc_open_encoder(struct fh_arc *arc)
{
	u32 open[7] = { 0, ARC_VBUS_OPEN };
	u32 enable[2];
	int ret;

	memcpy(open + 2, "v_venc", 6);
	ret = arc_vbus(arc, 0, open, sizeof(open));
	if (ret < 0)
		return ret;
	arc->channel = ret;

	enable[0] = arc->channel;
	enable[1] = ARC_VBUS_ENABLE;
	ret = arc_vbus(arc, 0, enable, sizeof(enable));

	return min(ret, 0);
}

static void arc_set_running(struct fh_arc *arc, bool running)
{
	struct arc_wait *wait, *next;

	mutex_lock(&arc->send);
	arc->running = running;
	mutex_unlock(&arc->send);
	if (running)
		return;

	spin_lock_irq(&arc->rx_lock);
	list_for_each_entry_safe(wait, next, &arc->waits, node) {
		wait->size = -EPIPE;
		list_del_init(&wait->node);
		complete(&wait->done);
	}
	spin_unlock_irq(&arc->rx_lock);
}

/* Started by its first user: the file system may not be there before */
int fh_arc_start(struct fh_arc *arc)
{
	int ret = 0;

	mutex_lock(&arc->lock);
	if (arc->running)
		goto unlock;

	ret = clk_prepare_enable(arc->clk);
	if (ret)
		goto unlock;
	ret = arc_load(arc);
	if (ret)
		goto disable;
	ret = arc_find_rings(arc);
	if (ret)
		goto halt;

	fh_pmu_arxc_write_ARM_INT_RAWSTAT(0);
	ret = request_irq(arc->irq, arc_irq, 0, "fh_arc", arc);
	if (ret)
		goto halt;
	arc_set_running(arc, true);
	ret = arc_open_encoder(arc);
	if (ret)
		goto free;

	WRITE_ONCE(arc->starts, arc->starts + 1);
	goto unlock;

free:
	arc_set_running(arc, false);
	free_irq(arc->irq, arc);
halt:
	fh_pmu_arxc_reset(ARC_MEM_BASE);
disable:
	clk_disable_unprepare(arc->clk);
unlock:
	mutex_unlock(&arc->lock);

	return ret;
}

/* The next start loads it again */
void fh_arc_stop(struct fh_arc *arc)
{
	mutex_lock(&arc->lock);
	if (arc->running) {
		arc_set_running(arc, false);
		free_irq(arc->irq, arc);
		fh_pmu_arxc_reset(ARC_MEM_BASE);
		clk_disable_unprepare(arc->clk);
	}
	mutex_unlock(&arc->lock);
}

int fh_arc_probe(struct fh_media *media, struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct fh_arc *arc;

	arc = devm_kzalloc(dev, sizeof(*arc), GFP_KERNEL);
	if (!arc)
		return -ENOMEM;

	arc->dev = dev;
	mutex_init(&arc->lock);
	spin_lock_init(&arc->rx_lock);
	mutex_init(&arc->send);
	INIT_LIST_HEAD(&arc->waits);

	arc->irq = platform_get_irq_byname(pdev, "arc");
	if (arc->irq < 0)
		return arc->irq;
	arc->mem = devm_ioremap(dev, ARC_MEM_BASE, ARC_MEM_SIZE);
	if (!arc->mem)
		return -ENOMEM;
	arc->clk = devm_clk_get(dev, "arc_clk");
	if (IS_ERR(arc->clk))
		return PTR_ERR(arc->clk);

	media->arc = arc;

	return 0;
}

MODULE_FIRMWARE(ARC_FIRMWARE);
