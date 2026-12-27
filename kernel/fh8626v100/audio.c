// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fullhan FH8626V100 microphone input: the audio controller, the codec
 * behind it and a channel of the DMA controller, which nothing else uses
 *
 * Copyright (C) 2026 OpenIPC
 *
 * The registers and their values come from the Linux 4.19 drivers,
 * Copyright (C) 2026 Difan Zhang.
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#include "fh_audio_uapi.h"

#define ACW_CTRL		0x00
#define ACW_CTRL_ENABLE		GENMASK(29, 28)
#define ACW_TXFIFO_CTRL		0x04
#define ACW_RXFIFO_CTRL		0x08
#define ACW_RXFIFO_ENABLE	0x00010022
#define ACW_RXFIFO_DISABLE	0x00010010
#define ACW_MISC_CTRL		0x0c
#define ACW_CHANNEL_CTRL	0x10
#define ACW_DIG_VOL		0x14
#define ACW_ADC_PATH		0x80
#define ACW_ADC_PATH_MIC	0x01
#define ACW_ADC_PATH_LINE	0x04
#define ACW_ADC_VOL		0x84
#define ACW_ADC_CFG0		0x88
#define ACW_ADC_PWR		0x8c
#define ACW_ADC_PWR_STANDBY	0x02
#define ACW_ADC_PWR_ON		0x03
#define ACW_BIAS_CFG		0x90
#define ACW_DAC_OUTPUT_CTRL	0x94
#define ACW_DAC_CFG0		0x98
#define ACW_DAC_MUTE		0x9c
#define ACW_DAC_CFG1		0xa0
#define ACW_DAC_VOL		0xa4
#define ACW_DAC_CFG2		0xa8
#define ACW_PLL_BASE		0xac
#define ACW_PLL_FAMILY		0xb0
#define ACW_ADC_RATE_DIV	0xb4
#define ACW_DAC_RATE_DIV	0xb8
#define ACW_PLL_FRAC0		0xbc
#define ACW_PLL_FRAC1		0xc0
#define ACW_PLL_FRAC2		0xc4
#define ACW_PLL_CFG0		0xc8
#define ACW_PLL_CFG1		0xcc
#define ACW_PLL_CFG2		0xd0
#define ACW_RXFIFO_DATA		0x200

#define ACW_DMA_REQUEST		0

/* The first of the DesignWare controller's channels */
#define DMAC_SAR		0x000
#define DMAC_DAR		0x008
#define DMAC_LLP		0x010
#define DMAC_CTL_LO		0x018
#define DMAC_CTL_HI		0x01c
#define DMAC_CTL_INT_EN		BIT(0)
#define DMAC_CTL_DST_WIDTH_32	(2 << 1)
#define DMAC_CTL_SRC_WIDTH_32	(2 << 4)
#define DMAC_CTL_SRC_FIX	(2 << 9)
#define DMAC_CTL_DST_BURST_8	(2 << 11)
#define DMAC_CTL_SRC_BURST_8	(2 << 14)
#define DMAC_CTL_P2M		(2 << 20)
#define DMAC_CTL_LLP_EN		GENMASK(28, 27)
#define DMAC_CFG_LO		0x040
#define DMAC_CFG_LO_PRIOR	GENMASK(7, 5)
#define DMAC_CFG_LO_SUSPEND	BIT(8)
#define DMAC_CFG_HI		0x044
#define DMAC_CFG_HI_FIFO_MODE	BIT(1)
#define DMAC_CFG_HI_SRC(n)	((n) << 7)
#define DMAC_CH_ON		(BIT(8) | BIT(0))
#define DMAC_CH_OFF		BIT(8)
#define DMAC_ALL_OFF		GENMASK(15, 8)

/* Five kinds of interrupt in each of the groups */
#define DMAC_STATUS		0x2e8
#define DMAC_MASK		0x310
#define DMAC_CLEAR		0x338
#define DMAC_XFER		0x00
#define DMAC_BLOCK		0x08
#define DMAC_ERROR		0x20
#define DMAC_KINDS		0x28

#define DMAC_CFG		0x398
#define DMAC_CH_EN		0x3a0

struct fh_audio_lli {
	__le32 sar;
	__le32 dar;
	__le32 llp;
	__le32 ctl_lo;
	__le32 ctl_hi;
	__le32 status[3];
};

/* The ring is this many blocks of about 10 ms */
#define NUM_BLOCKS		64
#define MAX_PERIOD_BLOCKS	32

struct fh_audio {
	struct device *dev;
	struct miscdevice misc;
	void __iomem *regs;
	void __iomem *dmac;
	phys_addr_t phys;
	struct clk_bulk_data clks[5];
	int irq;

	/* The settings, the owner and the hardware */
	struct mutex lock;
	struct file *owner;
	struct fh_audio_config cfg;
	u32 gain;
	u32 boost;

	/* The ring and the one who reads it. Taken inside lock */
	struct mutex read_lock;
	bool running;
	void *mem;
	dma_addr_t dma;
	size_t size;
	__le32 *ring;
	dma_addr_t ring_dma;
	s16 *samples;
	u32 rate;
	u32 period;
	u32 block;
	u64 tail;
	u32 dropped;

	wait_queue_head_t wait;
	spinlock_t irq_lock;
	bool failed;
	u32 index;
	u64 head;
	ktime_t head_time;
};

struct fh_audio_rate {
	u32 rate;
	u8 adc_div;
	bool family_44k;
};

static const struct fh_audio_rate fh_audio_rates[] = {
	{ 8000, 47 },
	{ 11025, 31, true },
	{ 16000, 23 },
	{ 22050, 15, true },
	{ 32000, 11 },
	{ 44100, 7, true },
	{ 48000, 7 },
};

static const struct fh_audio_rate *fh_audio_find_rate(u32 rate)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(fh_audio_rates); i++)
		if (fh_audio_rates[i].rate == rate)
			return &fh_audio_rates[i];

	return NULL;
}

static void fh_audio_set_gain(struct fh_audio *audio)
{
	writel(audio->gain << 2 | audio->boost, audio->regs + ACW_ADC_VOL);
}

static void fh_audio_codec_on(struct fh_audio *audio)
{
	const struct fh_audio_rate *rate = fh_audio_find_rate(audio->rate);
	void __iomem *regs = audio->regs;

	writel(ACW_CTRL_ENABLE, regs + ACW_CTRL);
	writel(0, regs + ACW_TXFIFO_CTRL);
	writel(0, regs + ACW_RXFIFO_CTRL);
	writel(0x22, regs + ACW_MISC_CTRL);
	/* The codec inside the chip */
	writel(0, regs + ACW_CHANNEL_CTRL);
	writel(0, regs + ACW_DIG_VOL);

	/* The output stays silent */
	writel(0x80, regs + ACW_DAC_MUTE);
	writel(1, regs + ACW_DAC_VOL);

	writel(audio->cfg.input == FH_AUDIO_LINE ? ACW_ADC_PATH_LINE :
	       ACW_ADC_PATH_MIC, regs + ACW_ADC_PATH);
	fh_audio_set_gain(audio);
	writel(0, regs + ACW_ADC_CFG0);
	writel(ACW_ADC_PWR_STANDBY, regs + ACW_ADC_PWR);
	writel(ACW_ADC_PWR_ON, regs + ACW_ADC_PWR);
	writel(0x7a, regs + ACW_BIAS_CFG);
	writel(0x03, regs + ACW_DAC_CFG0);
	writel(0x03, regs + ACW_DAC_OUTPUT_CTRL);
	writel(0x10, regs + ACW_DAC_CFG1);
	writel(0x80, regs + ACW_DAC_CFG2);

	writel(0x03, regs + ACW_PLL_BASE);
	msleep(20);
	writel(rate->family_44k ? 0x06 : 0x07, regs + ACW_PLL_FAMILY);
	writel(rate->adc_div, regs + ACW_ADC_RATE_DIV);
	writel(0x07, regs + ACW_DAC_RATE_DIV);
	writel(rate->family_44k ? 0x86 : 0x31, regs + ACW_PLL_FRAC0);
	writel(rate->family_44k ? 0xc2 : 0x26, regs + ACW_PLL_FRAC1);
	writel(rate->family_44k ? 0x26 : 0xe9, regs + ACW_PLL_FRAC2);
	writel(0x21, regs + ACW_PLL_CFG0);
	writel(0x07, regs + ACW_PLL_CFG1);
	writel(0x0d, regs + ACW_PLL_CFG2);
}

static void fh_audio_codec_off(struct fh_audio *audio)
{
	writel(ACW_RXFIFO_DISABLE, audio->regs + ACW_RXFIFO_CTRL);
	writel(ACW_ADC_PWR_STANDBY, audio->regs + ACW_ADC_PWR);
	writel(0, audio->regs + ACW_CTRL);
	readl(audio->regs + ACW_CTRL);
}

static int fh_audio_dmac_off(struct fh_audio *audio)
{
	u32 val;
	int i;

	for (i = 0; i < DMAC_KINDS; i += 8)
		writel(DMAC_ALL_OFF, audio->dmac + DMAC_MASK + i);
	writel(0, audio->dmac + DMAC_CFG);

	return readl_poll_timeout(audio->dmac + DMAC_CFG, val, !(val & 1),
				  10, 10000);
}

static void fh_audio_dma_start(struct fh_audio *audio)
{
	struct fh_audio_lli *lli = audio->mem;
	void __iomem *dmac = audio->dmac;
	u32 next;
	int i;

	for (i = 0; i < NUM_BLOCKS; i++) {
		next = (i + 1) % NUM_BLOCKS * sizeof(*lli);
		lli[i].sar = cpu_to_le32(audio->phys + ACW_RXFIFO_DATA);
		lli[i].dar = cpu_to_le32(audio->ring_dma +
					 i * audio->block * sizeof(__le32));
		lli[i].llp = cpu_to_le32(audio->dma + next);
		lli[i].ctl_lo = cpu_to_le32(DMAC_CTL_INT_EN |
					    DMAC_CTL_DST_WIDTH_32 |
					    DMAC_CTL_SRC_WIDTH_32 |
					    DMAC_CTL_SRC_FIX |
					    DMAC_CTL_DST_BURST_8 |
					    DMAC_CTL_SRC_BURST_8 |
					    DMAC_CTL_P2M | DMAC_CTL_LLP_EN);
		lli[i].ctl_hi = cpu_to_le32(audio->block);
	}

	writel(1, dmac + DMAC_CFG);
	for (i = 0; i < DMAC_KINDS; i += 8)
		writel(1, dmac + DMAC_CLEAR + i);
	writel(DMAC_CFG_LO_PRIOR, dmac + DMAC_CFG_LO);
	writel(DMAC_CFG_HI_FIFO_MODE | DMAC_CFG_HI_SRC(ACW_DMA_REQUEST),
	       dmac + DMAC_CFG_HI);
	writel(audio->dma, dmac + DMAC_LLP);
	writel(DMAC_CTL_LLP_EN, dmac + DMAC_CTL_LO);
	writel(0, dmac + DMAC_CTL_HI);
	writel(DMAC_CH_ON, dmac + DMAC_MASK + DMAC_BLOCK);
	writel(DMAC_CH_ON, dmac + DMAC_MASK + DMAC_XFER);
	writel(DMAC_CH_ON, dmac + DMAC_MASK + DMAC_ERROR);
	writel(DMAC_CH_ON, dmac + DMAC_CH_EN);
}

static int fh_audio_dma_stop(struct fh_audio *audio)
{
	void __iomem *dmac = audio->dmac;
	u32 val;

	writel(readl(dmac + DMAC_CFG_LO) | DMAC_CFG_LO_SUSPEND,
	       dmac + DMAC_CFG_LO);
	writel(DMAC_CH_OFF, dmac + DMAC_CH_EN);
	readl_poll_timeout(dmac + DMAC_CH_EN, val, !(val & 1), 10, 10000);

	return fh_audio_dmac_off(audio);
}

static irqreturn_t fh_audio_irq(int irq, void *data)
{
	struct fh_audio *audio = data;
	void __iomem *dmac = audio->dmac;
	u32 block, error, pos, index;

	block = readl(dmac + DMAC_STATUS + DMAC_BLOCK) & 1;
	error = (readl(dmac + DMAC_STATUS + DMAC_ERROR) |
		 readl(dmac + DMAC_STATUS + DMAC_XFER)) & 1;
	if (!block && !error)
		return IRQ_NONE;

	writel(1, dmac + DMAC_CLEAR + DMAC_BLOCK);
	writel(1, dmac + DMAC_CLEAR + DMAC_ERROR);
	writel(1, dmac + DMAC_CLEAR + DMAC_XFER);

	spin_lock(&audio->irq_lock);
	if (error) {
		audio->failed = true;
	} else {
		pos = (readl(dmac + DMAC_DAR) - (u32)audio->ring_dma) /
		      sizeof(__le32);
		index = pos / audio->block % NUM_BLOCKS;
		audio->head += (index + NUM_BLOCKS - audio->index) %
			       NUM_BLOCKS * audio->block;
		audio->index = index;
		audio->head_time = ktime_sub_us(ktime_get(),
				div_u64((u64)(pos % audio->block) *
					USEC_PER_SEC, audio->rate));
	}
	spin_unlock(&audio->irq_lock);
	wake_up_interruptible(&audio->wait);

	return IRQ_HANDLED;
}

static void fh_audio_free(struct fh_audio *audio)
{
	dma_free_coherent(audio->dev, audio->size, audio->mem, audio->dma);
	kfree(audio->samples);
	audio->mem = NULL;
}

static int fh_audio_start(struct fh_audio *audio)
{
	u32 block, lli_size = NUM_BLOCKS * sizeof(struct fh_audio_lli);
	int ret;

	if (audio->running)
		return 0;

	/* Whole bursts of the DMA */
	block = round_down(audio->cfg.rate / 100, 8);
	audio->samples = kmalloc_array(audio->cfg.period, sizeof(s16),
				       GFP_KERNEL);
	if (!audio->samples)
		return -ENOMEM;
	audio->size = PAGE_ALIGN(lli_size +
				 NUM_BLOCKS * block * sizeof(__le32));
	audio->mem = dma_alloc_coherent(audio->dev, audio->size, &audio->dma,
					GFP_KERNEL);
	if (!audio->mem) {
		kfree(audio->samples);
		return -ENOMEM;
	}
	audio->ring = audio->mem + lli_size;
	audio->ring_dma = audio->dma + lli_size;
	audio->rate = audio->cfg.rate;
	audio->period = audio->cfg.period;
	audio->block = block;
	audio->tail = 0;
	audio->dropped = 0;
	audio->failed = false;
	audio->index = 0;
	audio->head = 0;

	ret = clk_bulk_prepare_enable(ARRAY_SIZE(audio->clks), audio->clks);
	if (ret)
		goto free;
	ret = fh_audio_dmac_off(audio);
	if (ret) {
		dev_err(audio->dev, "the DMA controller is busy\n");
		goto disable_clks;
	}

	enable_irq(audio->irq);
	fh_audio_codec_on(audio);
	writel(ACW_RXFIFO_DISABLE, audio->regs + ACW_RXFIFO_CTRL);
	fh_audio_dma_start(audio);
	writel(ACW_RXFIFO_ENABLE, audio->regs + ACW_RXFIFO_CTRL);
	WRITE_ONCE(audio->running, true);

	return 0;

disable_clks:
	clk_bulk_disable_unprepare(ARRAY_SIZE(audio->clks), audio->clks);
free:
	fh_audio_free(audio);
	return ret;
}

static void fh_audio_stop(struct fh_audio *audio)
{
	int ret;

	if (!audio->running)
		return;

	WRITE_ONCE(audio->running, false);
	wake_up_all(&audio->wait);

	fh_audio_codec_off(audio);
	ret = fh_audio_dma_stop(audio);
	disable_irq(audio->irq);
	clk_bulk_disable_unprepare(ARRAY_SIZE(audio->clks), audio->clks);

	mutex_lock(&audio->read_lock);
	if (ret) {
		dev_err(audio->dev, "the DMA does not stop, its memory is lost\n");
		kfree(audio->samples);
		audio->mem = NULL;
	} else {
		fh_audio_free(audio);
	}
	mutex_unlock(&audio->read_lock);
}

static u64 fh_audio_head(struct fh_audio *audio, ktime_t *time)
{
	unsigned long flags;
	u64 head;

	spin_lock_irqsave(&audio->irq_lock, flags);
	head = audio->head;
	*time = audio->head_time;
	spin_unlock_irqrestore(&audio->irq_lock, flags);

	return head;
}

static bool fh_audio_ready(struct fh_audio *audio)
{
	ktime_t time;

	return !READ_ONCE(audio->running) || READ_ONCE(audio->failed) ||
	       fh_audio_head(audio, &time) - audio->tail >= audio->period;
}

static int fh_audio_read(struct fh_audio *audio, struct fh_audio_frame *frame)
{
	u32 i, pos, size = NUM_BLOCKS * audio->block;
	unsigned int ms = audio->period * 1000 / audio->rate + 1000;
	u64 head, lost;
	ktime_t time;
	long ret;

	do {
		ret = wait_event_interruptible_timeout(audio->wait,
				fh_audio_ready(audio), msecs_to_jiffies(ms));
		if (ret < 0)
			return ret;
		if (!READ_ONCE(audio->running))
			return -EPIPE;
		if (READ_ONCE(audio->failed))
			return -EIO;
		if (!ret)
			return -ETIMEDOUT;

		head = fh_audio_head(audio, &time);
		if (head - audio->tail > size - 2 * audio->block) {
			lost = head - audio->tail - audio->period;
			audio->tail += lost;
			audio->dropped += lost;
		}

		/* 24 bits, the top byte is not theirs */
		div_u64_rem(audio->tail, size, &pos);
		for (i = 0; i < audio->period; i++) {
			audio->samples[i] = le32_to_cpu(audio->ring[pos]) >> 8;
			if (++pos == size)
				pos = 0;
		}
		frame->time_us = ktime_to_us(time) -
				 div_u64((head - audio->tail) * USEC_PER_SEC,
					 audio->rate);
		head = fh_audio_head(audio, &time);
	} while (head - audio->tail > size - audio->block);

	if (copy_to_user(u64_to_user_ptr(frame->data), audio->samples,
			 audio->period * sizeof(s16)))
		return -EFAULT;
	audio->tail += audio->period;
	frame->dropped = audio->dropped;

	return 0;
}

static int fh_audio_get(struct fh_audio *audio, struct file *filp,
			void __user *arg)
{
	struct fh_audio_frame frame;
	int ret;

	if (copy_from_user(&frame, arg, sizeof(frame)))
		return -EFAULT;
	if (READ_ONCE(audio->owner) != filp)
		return -EPERM;

	ret = mutex_lock_interruptible(&audio->read_lock);
	if (ret)
		return ret;
	ret = audio->running ? fh_audio_read(audio, &frame) : -EPIPE;
	mutex_unlock(&audio->read_lock);
	if (ret)
		return ret;

	return copy_to_user(arg, &frame, sizeof(frame)) ? -EFAULT : 0;
}

static int fh_audio_config(struct fh_audio *audio, struct file *filp,
			   void __user *arg)
{
	struct fh_audio_config cfg;

	if (copy_from_user(&cfg, arg, sizeof(cfg)))
		return -EFAULT;
	if (cfg.input > FH_AUDIO_LINE || !fh_audio_find_rate(cfg.rate) ||
	    !cfg.period || cfg.period > cfg.rate / 100 * MAX_PERIOD_BLOCKS)
		return -EINVAL;
	if (audio->owner && audio->owner != filp)
		return -EBUSY;
	if (audio->running)
		return -EBUSY;

	audio->cfg = cfg;
	WRITE_ONCE(audio->owner, filp);

	return 0;
}

static int fh_audio_level(struct fh_audio *audio, void __user *arg,
			  u32 *level, u32 max)
{
	u32 val;

	if (get_user(val, (u32 __user *)arg))
		return -EFAULT;
	if (val > max)
		return -EINVAL;

	*level = val;
	if (audio->running)
		fh_audio_set_gain(audio);

	return 0;
}

static long fh_audio_ioctl(struct file *filp, unsigned int cmd,
			   unsigned long data)
{
	struct fh_audio *audio = container_of(filp->private_data,
					      struct fh_audio, misc);
	void __user *arg = (void __user *)data;
	long ret = 0;

	if (cmd == FH_AUDIO_GET)
		return fh_audio_get(audio, filp, arg);

	mutex_lock(&audio->lock);
	if (cmd == FH_AUDIO_CONFIG) {
		ret = fh_audio_config(audio, filp, arg);
	} else if (audio->owner != filp) {
		ret = -EPERM;
	} else {
		switch (cmd) {
		case FH_AUDIO_START:
			ret = fh_audio_start(audio);
			break;
		case FH_AUDIO_STOP:
			fh_audio_stop(audio);
			break;
		case FH_AUDIO_GAIN:
			ret = fh_audio_level(audio, arg, &audio->gain,
					     FH_AUDIO_MAX_GAIN);
			break;
		case FH_AUDIO_BOOST:
			ret = fh_audio_level(audio, arg, &audio->boost,
					     FH_AUDIO_MAX_BOOST);
			break;
		default:
			ret = -ENOTTY;
		}
	}
	mutex_unlock(&audio->lock);

	return ret;
}

static int fh_audio_release(struct inode *inode, struct file *filp)
{
	struct fh_audio *audio = container_of(filp->private_data,
					      struct fh_audio, misc);

	mutex_lock(&audio->lock);
	if (audio->owner == filp) {
		fh_audio_stop(audio);
		WRITE_ONCE(audio->owner, NULL);
	}
	mutex_unlock(&audio->lock);

	return 0;
}

static const struct file_operations fh_audio_fops = {
	.owner = THIS_MODULE,
	.release = fh_audio_release,
	.unlocked_ioctl = fh_audio_ioctl,
};

static int fh_audio_probe(struct platform_device *pdev)
{
	static const char * const clks[] = {
		"ac", "i2s", "mclk", "pclk", "dmac"
	};
	struct device *dev = &pdev->dev;
	struct fh_audio *audio;
	struct resource *res;
	unsigned int i;
	int ret;

	audio = devm_kzalloc(dev, sizeof(*audio), GFP_KERNEL);
	if (!audio)
		return -ENOMEM;

	audio->dev = dev;
	audio->gain = 23;
	audio->boost = 2;
	mutex_init(&audio->lock);
	mutex_init(&audio->read_lock);
	spin_lock_init(&audio->irq_lock);
	init_waitqueue_head(&audio->wait);
	platform_set_drvdata(pdev, audio);

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;

	res = platform_get_resource_byname(pdev, IORESOURCE_MEM, "acw");
	audio->regs = devm_ioremap_resource(dev, res);
	if (IS_ERR(audio->regs))
		return PTR_ERR(audio->regs);
	audio->phys = res->start;
	audio->dmac = devm_platform_ioremap_resource_byname(pdev, "dmac");
	if (IS_ERR(audio->dmac))
		return PTR_ERR(audio->dmac);

	for (i = 0; i < ARRAY_SIZE(clks); i++)
		audio->clks[i].id = clks[i];
	ret = devm_clk_bulk_get(dev, ARRAY_SIZE(audio->clks), audio->clks);
	if (ret)
		return dev_err_probe(dev, ret, "no clocks\n");

	audio->irq = platform_get_irq_byname(pdev, "dmac");
	if (audio->irq < 0)
		return audio->irq;
	ret = devm_request_irq(dev, audio->irq, fh_audio_irq, IRQF_NO_AUTOEN,
			       "fh_audio", audio);
	if (ret)
		return ret;

	audio->misc.minor = MISC_DYNAMIC_MINOR;
	audio->misc.name = "fh_audio";
	audio->misc.fops = &fh_audio_fops;
	audio->misc.parent = dev;

	return misc_register(&audio->misc);
}

static void fh_audio_remove(struct platform_device *pdev)
{
	struct fh_audio *audio = platform_get_drvdata(pdev);

	misc_deregister(&audio->misc);
}

static const struct of_device_id fh_audio_of_match[] = {
	{ .compatible = "fullhan,fh8626v100-audio" },
	{ }
};
MODULE_DEVICE_TABLE(of, fh_audio_of_match);

static struct platform_driver fh_audio_driver = {
	.probe = fh_audio_probe,
	.remove = fh_audio_remove,
	.driver = {
		.name = "fh_audio",
		.of_match_table = fh_audio_of_match,
		/* Open files point at the device */
		.suppress_bind_attrs = true,
	},
};
module_platform_driver(fh_audio_driver);

MODULE_DESCRIPTION("Fullhan FH8626V100 microphone input");
MODULE_LICENSE("GPL");
