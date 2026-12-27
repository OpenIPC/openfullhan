// SPDX-License-Identifier: GPL-2.0
/*
 * The encoder block itself: its firmware, clocks, reset and interrupt, and one
 * job at a time.
 *
 * The block has a CPU of its own that runs a firmware from its RAM. A job is
 * copied into that RAM; a doorbell starts it and an interrupt says that it is
 * done. This has run in qemu-bench only, which does not run the firmware.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/platform_device.h>

#include "veu.h"

#define FW_NAME			"fullhan/fy01-veu.bin"
#define FW_SIZE			25868		/* the only one that is known */

/* From the start of the block */
#define TOP_IDLE_REQ		0x00030
#define TOP_IDLE_STATE		0x00034
#define STAT_H264_BITS		0x04048		/* residual, headers */
#define SMART_TABLES		0x05040
#define SMART_PER_COL		0x360
#define LAMBDA_TABLE		0x46000
#define STAT_MADP		0x47320
#define STAT_MADI		0x47324
#define STAT_DISTORTION		0x47930		/* 64 bits */
#define STAT_H265_BITS		0x47d40
#define STAT_H265_BLOCKS	0x47d54
#define STAT_H264_BLOCKS	0x47f74
#define MBOX_STATUS		0x80000		/* write 1 to clear */
#define MBOX_DOORBELL		0x80014
#define MBOX_IRQ_ENABLE		0x80018
#define MBOX_BOOT		0x80020		/* four words */
#define MBOX_RUN		0x80030
#define ARC_RAM			0xc0000
#define JOB			(ARC_RAM + 0x9000)

#define ST_DONE			BIT(0)
#define ST_RUNS			BIT(1)
#define ST_NAL_HEADER		BIT(8)
#define DOORBELL_JOB		BIT(0)

/* In the job, what comes back */
#define J_BASE			0x170
#define J_UNITS			0x260
#define J_OVERFLOW		0x264
#define J_PADDING		0x27c
#define J_DOUBT			0x2ec
#define J_NAL_OFF		0x2f0
#define J_NAL_FIELDS		0x2f4

/* System registers of this part of the chip */
#define APB_CLK			0x0
#define APB_RESET		0x4
#define APB_RESET2		0x8

/* The chip's clock controller */
#define TOP_VEU_SYS		0x22c
#define TOP_418			0x418
#define TOP_448			0x448

#define BOOT_TIMEOUT		msecs_to_jiffies(1000)
#define JOB_TIMEOUT		msecs_to_jiffies(250)
#define VEU_CLK_RATE		360000000

enum reset { RESET_AFTER_JOB, RESET_FULL };

static struct {
	struct device *dev;
	void __iomem *regs;
	void __iomem *apb;
	void __iomem *top;
	int irq;
	struct clk *clk_sys, *clk_ahb;	/* NULL without a clock driver */

	struct completion runs, done;
	bool up;		/* opened */
	bool broken;		/* and then did not start again after a reset */

	/* For the interrupt: where the stream of the running job may be */
	spinlock_t lock;
	void __iomem *strm;
	u32 strm_phys, strm_size;
	bool h265;

	enum veu_tables lambda;		/* what the table in the block is for */

	/* For /proc */
	bool busy;
	u32 chn;
	ktime_t start;
} hw;

/* ---- tables ---- */

/* 2^((qp - 12) / 3) * factor / 100, rounded up */
static u32 lambda_of(u32 qp, u32 factor)
{
	static const u32 third[] = { 1u << 20, 1321123, 1664511 };	/* 2^(i/3) */
	u64 v = (u64)third[qp % 3] * factor << (qp / 3);

	/* 100, and 2^(12/3) */
	return (div_u64(v, 100 << 4) + BIT(20) - 1) >> 20;
}

static u32 lambda(enum veu_tables kind, u32 qp)
{
	static const u8 p_roots[] = {		/* QP 31 to 44 */
		32, 37, 43, 49, 56, 64, 72, 81, 91, 101, 113, 125, 138, 152,
	};
	u32 v;

	if (kind == VEU_TABLES_H264 || (kind == VEU_TABLES_H265_P && qp >= 45))
		v = max(lambda_of(qp, 1360), 14u);
	else if (kind == VEU_TABLES_H265_P && qp >= 31)
		v = p_roots[qp - 31] * p_roots[qp - 31];
	else if (kind == VEU_TABLES_H265_P && qp >= 20)
		v = lambda_of(qp, 992);
	else
		v = lambda_of(qp, 912);
	return min(v, 65535u);
}

/*
 * Every fourth word also has a square root, rounded up. It is that of the
 * lambda of a quarter of the QP: odd, but so Molchip's driver leaves the table.
 */
static u32 lambda_word(enum veu_tables kind, u32 qp)
{
	u32 v = lambda(kind, qp), other, root;

	if (qp % 4)
		return v;
	other = lambda(kind, qp / 4);
	root = int_sqrt(other);
	if (root * root < other)
		root++;
	return root << 16 | v;
}

/*
 * These give each QP another one for 7 classes of texture. The jobs have that
 * switched off, and the table says "the same QP". Molchip's writes both parts
 * before each picture; whether they survive the reset after a job is not known.
 */
static void write_smart_tables(u32 cols, u32 lo, u32 hi)
{
	void __iomem *t = hw.regs + SMART_TABLES + cols * SMART_PER_COL + 416;
	u32 qp, i, v;

	for (qp = 0; qp <= VEU_QP_MAX; qp++) {
		v = clamp(qp, lo, hi) * 0x01010101;
		writel(v, t + qp * 8);
		writel(v & 0xffffff, t + qp * 8 + 4);
	}
	t += 416;
	/*
	 * What Molchip's writes for each QP and class; the meaning is not known.
	 * It leaves the first word of each record alone.
	 */
	for (qp = 0; qp <= VEU_QP_MAX; qp++) {
		for (i = 0; i < 7; i++, t += 16) {
			writel(clamp(qp, 1u, 50u) * 0x01010101, t + 4);
			writel(0x08050800, t + 8);
			writel(8, t + 12);
		}
	}
}

void veu_hw_tables(enum veu_tables lambda, u32 cols, u32 qp_min, u32 qp_max)
{
	u32 qp;

	if (hw.lambda != lambda) {
		for (qp = 0; qp <= VEU_QP_MAX; qp++)
			writel(lambda_word(lambda, qp), hw.regs + LAMBDA_TABLE + qp * 4);
		hw.lambda = lambda;
	}
	write_smart_tables(cols, qp_min, qp_max);
}

/* ---- interrupt ---- */

/*
 * On real hardware the firmware asks for the 16 bytes in front of each slice's
 * data: zeros, a start code and the header of the NAL unit. It gives the offset
 * from the job's base address in bytes, and the fields of the header: bits 7:0
 * type, 15:8 nal_ref_idc (H.264), 16 forbidden_zero_bit. Without an answer the
 * stream has no start codes.
 *
 * NOT TESTED with the firmware: qemu-bench never asks. A test raised the
 * request by hand; Molchip's driver wrote the same bytes then.
 */
static void write_nal_header(void)
{
	u32 off = readl(hw.regs + JOB + J_NAL_OFF);
	u32 fields = readl(hw.regs + JOB + J_NAL_FIELDS);
	u32 phys = (readl(hw.regs + JOB + J_BASE) << 10) + off;
	u8 b[16] = {};
	u32 at;

	if (hw.h265) {
		b[13] = 1;
		b[14] = (fields >> 16 & 1) << 7 | (fields & 0x3f) << 1;
		b[15] = 1;			/* the lowest temporal layer */
	} else {
		b[14] = 1;
		b[15] = (fields >> 16 & 1) << 7 | (fields >> 8 & 3) << 5 | (fields & 0x1f);
	}

	spin_lock(&hw.lock);
	at = phys - hw.strm_phys;
	if (hw.strm && phys >= hw.strm_phys && at <= hw.strm_size - sizeof(b) && !(at & 3)) {
		memcpy_toio(hw.strm + at, b, sizeof(b));
		/* In memory before the firmware sees that the request is gone */
		wmb();
	} else {
		dev_err_ratelimited(hw.dev, "NAL header wanted at 0x%08x, outside the stream\n",
				    phys);
	}
	spin_unlock(&hw.lock);
}

static irqreturn_t veu_irq(int irq, void *data)
{
	u32 st = readl(hw.regs + MBOX_STATUS);

	if (!st)
		return IRQ_NONE;
	if (st & ST_NAL_HEADER)
		write_nal_header();
	writel(st, hw.regs + MBOX_STATUS);
	if (st & ST_RUNS)
		complete(&hw.runs);
	if (st & ST_DONE)
		complete(&hw.done);
	return IRQ_HANDLED;
}

/* ---- reset and start ---- */

/*
 * NOT TESTED on hardware, and qemu-bench takes anything. This is the order in
 * which Molchip's driver writes the registers. It does not load the firmware
 * again after a job, so the block's RAM has to survive that kind.
 */
static void veu_reset(enum reset kind)
{
	u32 v;

	/* Let what is on the bus finish */
	writel(2, hw.regs + TOP_IDLE_REQ);
	if (readl_poll_timeout(hw.regs + TOP_IDLE_STATE, v, v, 10, 1000))
		dev_warn_ratelimited(hw.dev, "the encoder's bus does not get idle\n");

	if (kind == RESET_FULL) {
		writel(1, hw.apb + APB_RESET);
		if (!hw.clk_ahb)
			writel(1, hw.apb + APB_CLK);
	}
	writel(1, hw.apb + APB_RESET2);
	/* The clock's source, unless the clock driver takes care of it */
	if (!hw.clk_sys)
		writel(3, hw.top + TOP_VEU_SYS);
	writel(3, hw.top + TOP_418);
	writel(3, hw.top + TOP_448);
	writel(0, hw.apb + APB_RESET);
	/* Not posted any more when the next access to the block comes */
	readl(hw.apb + APB_RESET);

	if (kind == RESET_FULL)
		hw.lambda = VEU_TABLES_NONE;
}

static int boot(void)
{
	static const u32 words[] = { 0x7940266b, 0x0000a00c, 0x0f802020, 0x0000a00c };
	const struct firmware *fw;
	int ret, i;

	ret = request_firmware(&fw, FW_NAME, hw.dev);
	if (ret) {
		dev_err(hw.dev, "no firmware " FW_NAME " (%d). extract-firmware.sh takes it from the SDK's veu.ko\n",
			ret);
		return ret;
	}
	/* It must end before the job */
	if (fw->size < 1024 || fw->size > JOB - ARC_RAM || fw->size % 4) {
		dev_err(hw.dev, FW_NAME " has %zu bytes, that is no firmware\n", fw->size);
		release_firmware(fw);
		return -EINVAL;
	}
	if (fw->size != FW_SIZE)
		dev_warn(hw.dev, FW_NAME " has %zu bytes instead of %u, trying it\n",
			 fw->size, FW_SIZE);

	veu_reset(RESET_FULL);
	writel(0, hw.regs + MBOX_IRQ_ENABLE);
	memcpy_toio(hw.regs + ARC_RAM, fw->data, fw->size);
	release_firmware(fw);

	for (i = 0; i < ARRAY_SIZE(words); i++)
		writel(words[i], hw.regs + MBOX_BOOT + i * 4);
	writel(~0u, hw.regs + MBOX_STATUS);
	reinit_completion(&hw.runs);
	writel(~0u, hw.regs + MBOX_IRQ_ENABLE);
	writel(0x10, hw.regs + MBOX_RUN);
	writel(0, hw.regs + MBOX_RUN);

	if (!wait_for_completion_timeout(&hw.runs, BOOT_TIMEOUT)) {
		dev_err(hw.dev, "the encoder's firmware does not start\n");
		writel(0, hw.regs + MBOX_IRQ_ENABLE);
		return -ETIMEDOUT;
	}
	return 0;
}

/* For the first user of the device */
int veu_hw_start(void)
{
	int ret;

	ret = clk_prepare_enable(hw.clk_sys);
	if (ret)
		return ret;
	ret = clk_prepare_enable(hw.clk_ahb);
	if (ret)
		goto err_sys;
	enable_irq(hw.irq);
	ret = boot();
	if (ret)
		goto err_irq;
	hw.up = true;
	hw.broken = false;
	return 0;

err_irq:
	disable_irq(hw.irq);
	clk_disable_unprepare(hw.clk_ahb);
err_sys:
	clk_disable_unprepare(hw.clk_sys);
	return ret;
}

/* After the last one; no job is running */
void veu_hw_stop(void)
{
	if (!hw.up)
		return;
	hw.up = false;
	writel(0, hw.regs + MBOX_IRQ_ENABLE);
	disable_irq(hw.irq);
	veu_reset(RESET_FULL);
	clk_disable_unprepare(hw.clk_ahb);
	clk_disable_unprepare(hw.clk_sys);
}

/* ---- a job ---- */

/*
 * Where the numbers of blocks are, in the order of the SDK's structures: the
 * offset of a register, plus 1 for its upper half. This is how Molchip's driver
 * hands them on; what the hardware counts there was not checked.
 */
#define NO_COUNT	0xff

static void read_stats(bool h265, struct veu_stats *s)
{
	static const u8 h264_at[] = { 0xd, NO_COUNT, 8, 5, 9, 0xc, 4, 1, 0 };
	static const u8 h265_at[] = { 0x1d, 0x15, 0xd, 5, 0x14, 0xc, 4, 0, NO_COUNT };
	const u8 *at = h265 ? h265_at : h264_at;
	void __iomem *blocks = hw.regs + (h265 ? STAT_H265_BLOCKS : STAT_H264_BLOCKS);
	u32 bits = h265 ? STAT_H265_BITS : STAT_H264_BITS, v, i;

	static_assert(ARRAY_SIZE(h264_at) == VEU_BLOCK_KINDS);
	static_assert(ARRAY_SIZE(h265_at) == VEU_BLOCK_KINDS);

	s->residual_bits = readl(hw.regs + bits);
	s->head_bits = readl(hw.regs + bits + 4);
	s->madi = readl(hw.regs + STAT_MADI);
	s->madp = readl(hw.regs + STAT_MADP);
	s->distortion = readl(hw.regs + STAT_DISTORTION) |
			(u64)readl(hw.regs + STAT_DISTORTION + 4) << 32;
	for (i = 0; i < VEU_BLOCK_KINDS; i++) {
		v = at[i] == NO_COUNT ? 0 : readl(blocks + (at[i] & ~3u));
		s->blocks[i] = at[i] & 1 ? v >> 16 : v;
	}
}

int veu_hw_run(u32 chn, const u32 *job, bool h265, const struct veu_mem *mem,
	       const struct veu_strm *strm, struct veu_result *res)
{
	int ret = 0;

	if (hw.broken)
		return -ENODEV;

	spin_lock_irq(&hw.lock);
	hw.strm = mem->virt + strm->off;
	hw.strm_phys = mem->phys + strm->off;
	hw.strm_size = strm->size;
	hw.h265 = h265;
	spin_unlock_irq(&hw.lock);
	reinit_completion(&hw.done);
	hw.chn = chn;
	hw.start = ktime_get();
	WRITE_ONCE(hw.busy, true);

	memcpy_toio(hw.regs + JOB, job, 0x3ac);
	/*
	 * The stream's headers and the CTU table went through uncached mappings;
	 * with this they are in memory, as the job is, before the block starts.
	 */
	wmb();
	writel(DOORBELL_JOB, hw.regs + MBOX_DOORBELL);

	if (wait_for_completion_timeout(&hw.done, JOB_TIMEOUT)) {
		res->units = readl(hw.regs + JOB + J_UNITS);
		res->overflow = readl(hw.regs + JOB + J_OVERFLOW);
		res->padding = readl(hw.regs + JOB + J_PADDING);
		res->doubt = readl(hw.regs + JOB + J_DOUBT);
		read_stats(h265, &res->stats);
		veu_reset(RESET_AFTER_JOB);
	} else {
		dev_err_ratelimited(hw.dev, "channel %u: the encoder does not answer, reset\n", chn);
		ret = -ETIMEDOUT;
	}
	WRITE_ONCE(hw.busy, false);
	spin_lock_irq(&hw.lock);
	hw.strm = NULL;
	spin_unlock_irq(&hw.lock);

	/* Start again from nothing, with the firmware loaded anew */
	if (ret && boot())
		hw.broken = true;
	return ret;
}

bool veu_hw_busy(u32 *chn, u32 *us)
{
	if (!READ_ONCE(hw.busy))
		return false;
	*chn = hw.chn;
	*us = ktime_us_delta(ktime_get(), hw.start);
	return true;
}

/* ---- the device ---- */

/* Registers that other drivers may have, too: not claimed */
static void __iomem *map_shared(struct platform_device *pdev, unsigned int i)
{
	struct resource *res = platform_get_resource(pdev, IORESOURCE_MEM, i);

	if (!res)
		return NULL;
	return devm_ioremap(&pdev->dev, res->start, resource_size(res));
}

int veu_hw_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	int ret;

	hw.dev = dev;
	spin_lock_init(&hw.lock);
	init_completion(&hw.runs);
	init_completion(&hw.done);
	hw.lambda = VEU_TABLES_NONE;

	hw.regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(hw.regs))
		return PTR_ERR(hw.regs);
	hw.apb = map_shared(pdev, 1);
	hw.top = map_shared(pdev, 2);
	if (!hw.apb || !hw.top)
		return dev_err_probe(dev, -EINVAL, "reg needs three ranges\n");

	hw.clk_sys = devm_clk_get_optional(dev, "sys");
	if (IS_ERR(hw.clk_sys))
		return dev_err_probe(dev, PTR_ERR(hw.clk_sys), "clock sys\n");
	hw.clk_ahb = devm_clk_get_optional(dev, "ahb");
	if (IS_ERR(hw.clk_ahb))
		return dev_err_probe(dev, PTR_ERR(hw.clk_ahb), "clock ahb\n");
	if (hw.clk_sys) {
		ret = clk_set_rate(hw.clk_sys, VEU_CLK_RATE);
		if (ret)
			return dev_err_probe(dev, ret, "clock sys does not run at %u Hz\n",
					     VEU_CLK_RATE);
	}

	hw.irq = platform_get_irq(pdev, 0);
	if (hw.irq < 0)
		return hw.irq;
	/* Off while the block has no clock: from veu_hw_start() to _stop() */
	return devm_request_irq(dev, hw.irq, veu_irq, IRQF_NO_AUTOEN, "veu", NULL);
}

MODULE_FIRMWARE(FW_NAME);
