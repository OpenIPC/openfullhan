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
#define ARC_SERVICE_VBUS	0x10000000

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

struct fh_arc {
	struct device *dev;
	int irq;
	struct clk *clk;
	void __iomem *mem;
	bool running;
	u32 channel;

	struct mutex lock;
	struct arc_ring tx, rx;
	u32 sequence;

	/* The receiver and what it is waiting for */
	spinlock_t rx_lock;
	struct completion replied;
	u32 expected;
	int replied_size;
	u32 reply[ARC_PACKET_MAX / 4];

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
	if (packet->type == ARC_REPLY) {
		if (arc->expected && packet->sequence == arc->expected) {
			memcpy(arc->reply, data, packet->size);
			arc->replied_size = packet->size;
			arc->expected = 0;
			complete(&arc->replied);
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

/* The second word of a reply is its result. Called with the lock held. */
static int arc_request(struct fh_arc *arc, u8 queue, u32 *data, u32 size)
{
	unsigned long end = jiffies + msecs_to_jiffies(ARC_REPLY_MS);
	struct arc_packet packet = {
		.magic = ARC_PACKET_MAGIC,
		.size = size,
		.type = ARC_REQUEST,
		.queue = queue,
		.service = ARC_SERVICE_VBUS,
	};
	unsigned long flags;
	int ret;

	if (!++arc->sequence)
		arc->sequence = 1;
	packet.sequence = arc->sequence;
	packet.sum = arc_sum(&packet, data);

	spin_lock_irqsave(&arc->rx_lock, flags);
	reinit_completion(&arc->replied);
	arc->expected = packet.sequence;
	spin_unlock_irqrestore(&arc->rx_lock, flags);

	ret = arc_send(arc, &packet, data);
	if (ret)
		goto forget;

	while (!wait_for_completion_timeout(&arc->replied,
					    msecs_to_jiffies(ARC_POLL_MS))) {
		arc_receive(arc);
		if (completion_done(&arc->replied))
			break;
		if (time_after(jiffies, end)) {
			ret = -ETIMEDOUT;
			goto forget;
		}
	}

	if (arc->replied_size < 8)
		return -EPROTO;

	return (int)arc->reply[1] < 0 ? -EREMOTEIO : (int)arc->reply[1];

forget:
	spin_lock_irqsave(&arc->rx_lock, flags);
	arc->expected = 0;
	spin_unlock_irqrestore(&arc->rx_lock, flags);
	dev_err_ratelimited(arc->dev, "no answer from the ARC: %d\n", ret);

	return ret;
}

int fh_arc_call(struct fh_arc *arc, u32 cmd, const u32 *data, u32 size)
{
	u32 msg[ARC_PACKET_MAX / 4];
	int ret;

	if (WARN_ON(size > sizeof(msg) - 12))
		return -EINVAL;

	mutex_lock(&arc->lock);
	ret = -ENODEV;
	if (arc->running) {
		msg[0] = arc->channel;
		msg[1] = ARC_VBUS_CALL;
		msg[2] = cmd;
		memcpy(msg + 3, data, size);
		ret = arc_request(arc, 1, msg, size + 12);
		if (ret > 0)
			ret = 0;
	}
	mutex_unlock(&arc->lock);

	return ret;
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
	ret = arc_request(arc, 0, open, sizeof(open));
	if (ret < 0)
		return ret;
	arc->channel = ret;

	enable[0] = arc->channel;
	enable[1] = ARC_VBUS_ENABLE;
	ret = arc_request(arc, 0, enable, sizeof(enable));

	return min(ret, 0);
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
	ret = arc_open_encoder(arc);
	if (ret)
		goto free;

	arc->running = true;
	goto unlock;

free:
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
		free_irq(arc->irq, arc);
		fh_pmu_arxc_reset(ARC_MEM_BASE);
		clk_disable_unprepare(arc->clk);
		arc->running = false;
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
	init_completion(&arc->replied);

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
