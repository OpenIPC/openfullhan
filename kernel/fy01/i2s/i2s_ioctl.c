// SPDX-License-Identifier: GPL-2.0-only
/*
 * /dev/i2s-0 to -3, and the I2S's registers.
 *
 * Every error is -EAGAIN and an unknown command is no error, as in i2s.ko.
 */
#include <linux/bitfield.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include "i2s.h"
#include "regs_i2s.h"

struct i2s_file {
	struct i2s_dev *i2s;
	int events;		/* that poll() has told of */
};

static u32 rd(struct i2s_dev *i2s, u32 reg)
{
	return readl(i2s->base + reg);
}

static void wr(struct i2s_dev *i2s, u32 reg, u32 val)
{
	writel(val, i2s->base + reg);
}

static void update(struct i2s_dev *i2s, u32 reg, u32 mask, u32 val)
{
	wr(i2s, reg, (rd(i2s, reg) & ~mask) | val);
}

static void set_thresholds(struct i2s_dev *i2s)
{
	u32 val = i2s->chn_num == 20 ? FIFO_THRESHOLD_20CHN : FIFO_THRESHOLD;

	if (i2s->mode == I2S_MODE_RX)
		wr(i2s, I2S_CTL3, val);
	else
		wr(i2s, I2S_CTL4, val << 8 | TX_FULL);
}

int i2s_hw_reset(struct i2s_dev *i2s)
{
	static const u8 bit[I2S_DEVS] = { 11, 12, 13, 19 };
	u32 mask = BIT(bit[i2s->id]);
	int ret = regmap_update_bits(i2s->apb, AP_APB_RESET, mask, mask);

	return ret ?: regmap_update_bits(i2s->apb, AP_APB_RESET, mask, 0);
}

/* The settings that i2s.ko starts with, too */
void i2s_hw_init(struct i2s_dev *i2s)
{
	static const struct {
		u32 fs;
		u8 chn_num, width, slave, mode;
	} def[I2S_DEVS] = {
		{ 8000, 16, 16, 1, I2S_MODE_RX },
		{ 8000, 16, 16, 1, I2S_MODE_TX },
		{ 8000, 2, 8, 1, I2S_MODE_RX },
		{ 48000, 2, 32, 0, I2S_MODE_TX },
	};
	struct umap_dev *u;

	i2s->fs = def[i2s->id].fs;
	i2s->slave = def[i2s->id].slave;
	i2s->period = I2S_MAX_PERIOD;
	spin_lock_bh(&i2s->lock);
	i2s->chn_num = def[i2s->id].chn_num;
	i2s->chn_width = def[i2s->id].width;
	i2s->mode = def[i2s->id].mode;
	i2s->node = 0;
	i2s->vol_step = 0;
	spin_unlock_bh(&i2s->lock);

	u = i2s_umap_get(i2s->id);
	memset(u, 0, sizeof(*u));
	i2s_umap_put();

	update(i2s, I2S_CTL0, CTL0_SLAVE | CTL0_MODE | CTL0_SHORT_FRAME | CTL0_SCK |
	       FIELD_PREP(CTL0_DUMMY, 3),
	       (i2s->slave ? CTL0_SLAVE : 0) | FIELD_PREP(CTL0_MODE, i2s->mode) |
	       CTL0_SHORT_FRAME | CTL0_SCK);
	set_thresholds(i2s);
	wr(i2s, I2S_CTL1, CTL1_DEFAULT);
	wr(i2s, I2S_CTL6, i2s_bus_width(i2s) / 2);
	if (i2s->shared)
		wr(i2s, I2S_CTL7, CTL7_SHARED);
}

static void set_slave(struct i2s_dev *i2s, u32 slave)
{
	i2s->slave = slave;
	update(i2s, I2S_CTL0, CTL0_SLAVE, slave ? CTL0_SLAVE : 0);
	if (slave)
		wr(i2s, I2S_CTL5, 0);
	i2s_umap_get(i2s->id)->slave = slave;
	i2s_umap_put();
}

/* The frame's width, or a master's bit clock: mclk * N / 2D */
static int set_cmd(struct i2s_dev *i2s, u32 cmd)
{
	u32 width = i2s_bus_width(i2s), rate, div = 0;
	struct umap_dev *u;
	int ret = 0;

	if (cmd == I2S_CMD_WIDTH) {
		wr(i2s, I2S_CTL6, width / 2);
	} else if (i2s->slave) {
		dev_err(i2s->dev, "a slave has no clock to set\n");
		ret = -EINVAL;
	} else if (i2s->fs < 1000 || i2s->fs > i2s->mclk / width) {
		dev_err(i2s->dev, "no clock for %u bits at %u Hz\n", width, i2s->fs);
		ret = -EINVAL;
	} else {
		rate = width * i2s->fs;
		div = i2s->mclk / rate;
		wr(i2s, I2S_CTL2, 0);
		wr(i2s, I2S_CLKDIV, div);
		wr(i2s, I2S_CTL5, 0x10);
		wr(i2s, I2S_CLKML, 0x200);
		wr(i2s, I2S_CLKMH, 0);
		wr(i2s, I2S_CLKNL, (i2s->mclk / 2000 << 9) / (rate / 1000));
		wr(i2s, I2S_CLKNH, 0);
		wr(i2s, I2S_CTL6, width / 2);
	}
	u = i2s_umap_get(i2s->id);
	u->clk_div = div;
	u->mclk = i2s->mclk;
	i2s_umap_put();
	return ret;
}

void i2s_stop(struct i2s_dev *i2s)
{
	if (i2s->slave)
		update(i2s, I2S_CTL1, i2s->mode == I2S_MODE_RX ? CTL1_SLAVE_RX : CTL1_SLAVE_TX, 0);
	update(i2s, I2S_CTL0, CTL0_DMA, 0);
	if (!i2s->running)
		return;
	i2s_dma_stop(i2s);
	/* No interrupt schedules it again */
	tasklet_kill(&i2s->tasklet);
	i2s->running = false;
}

static int i2s_start(struct i2s_dev *i2s)
{
	int ret;

	if (i2s->running)
		return 0;
	if (i2s->mode == I2S_MODE_TX) {
		/* Not the sound from before the stop */
		memset(i2s->ring, 0, I2S_NODES * i2s->period);
		memset(i2s->dirty, 0, sizeof(i2s->dirty));
		dma_sync_single_for_device(i2s->dev, i2s->ring_dma, I2S_NODES * i2s->period,
					   DMA_TO_DEVICE);
	}
	ret = i2s_dma_start(i2s);
	if (ret) {
		dev_err(i2s->dev, "cannot start with a period of %#x bytes\n", i2s->period);
		return ret;
	}
	i2s->running = true;
	if (i2s->slave)
		update(i2s, I2S_CTL1, i2s->mode == I2S_MODE_RX ? CTL1_SLAVE_RX : CTL1_SLAVE_TX,
		       i2s->mode == I2S_MODE_RX ? CTL1_SLAVE_RX : CTL1_SLAVE_TX);
	else
		update(i2s, I2S_CTL1, CTL1_SLAVE_TX, CTL1_SLAVE_TX);
	update(i2s, I2S_CTL0, CTL0_DMA, CTL0_DMA);
	i2s_umap_get(i2s->id)->dma_phys = i2s->ring_dma;
	i2s_umap_put();
	return 0;
}

static int set_mode(struct i2s_dev *i2s, u32 mode)
{
	if (mode != I2S_MODE_RX && mode != I2S_MODE_TX)
		return -EINVAL;
	if (mode != i2s->mode)
		i2s_stop(i2s);
	spin_lock_bh(&i2s->lock);
	i2s->mode = mode;
	spin_unlock_bh(&i2s->lock);
	update(i2s, I2S_CTL0, CTL0_MODE, FIELD_PREP(CTL0_MODE, mode));
	set_thresholds(i2s);
	i2s_umap_get(i2s->id)->mode = mode;
	i2s_umap_put();
	return 0;
}

static int set_chns(struct i2s_dev *i2s, u32 num, u32 width)
{
	if (!num || num > I2S_MAX_CHN || width < 8 || width > 32 || width % 4)
		return -EINVAL;
	spin_lock_bh(&i2s->lock);
	i2s->chn_num = num;
	i2s->chn_width = width;
	spin_unlock_bh(&i2s->lock);
	return 0;
}

static void set_period(struct i2s_dev *i2s, u32 period)
{
	i2s_stop(i2s);
	i2s->period = min(period, I2S_MAX_PERIOD);
	i2s_umap_get(i2s->id)->period = i2s->period;
	i2s_umap_put();
}

static int soft_reset(struct i2s_dev *i2s)
{
	int ret;

	i2s_stop(i2s);
	i2s_buf_flush(i2s);
	ret = i2s_hw_reset(i2s);
	if (ret)
		return ret;
	i2s_hw_init(i2s);
	set_slave(i2s, i2s->slave);
	set_cmd(i2s, I2S_CMD_WIDTH);
	return i2s->slave ? 0 : set_cmd(i2s, I2S_CMD_CLK);
}

static int enqueue(struct i2s_dev *i2s, const void __user *arg)
{
	struct i2s_user_mix_buf mix;
	struct i2s_user_chn_buf chn;

	if (i2s->format == I2S_FMT_MIX) {
		if (copy_from_user(&mix, arg, sizeof(mix)))
			return -EFAULT;
		return i2s_buf_enqueue(i2s, 0, mix.phys, mix.size);
	}
	if (copy_from_user(&chn, arg, sizeof(chn)))
		return -EFAULT;
	return i2s_buf_enqueue(i2s, chn.chn, chn.phys, chn.size);
}

static int get_info(struct i2s_dev *i2s, void __user *arg)
{
	struct i2s_info info;

	memset(&info, 0, sizeof(info));
	info.id = i2s->id;
	info.mclk = i2s->mclk;
	info.fs = i2s->fs;
	info.chn_num = i2s->chn_num;
	info.chn_width = i2s->chn_width;
	info.slave = i2s->slave;
	info.started = i2s->running;
	info.bus_width = i2s_bus_width(i2s);
	info.mode = i2s->mode;
	info.format = i2s->format;
	info.chn_bytes = i2s_chn_bytes(i2s);
	info.bus_bytes = i2s_bus_width(i2s) / 8;
	i2s_buf_info(i2s, &info);
	return copy_to_user(arg, &info, sizeof(info)) ? -EFAULT : 0;
}

static int get_time_stamp(struct i2s_dev *i2s, void __user *arg)
{
	struct i2s_time_stamp ts;
	int ret;

	if (copy_from_user(&ts, arg, sizeof(ts)))
		return -EFAULT;
	ret = i2s_buf_time_stamp(i2s, &ts);
	if (ret)
		return ret;
	return copy_to_user(arg, &ts, sizeof(ts)) ? -EFAULT : 0;
}

static int set_param(struct i2s_dev *i2s, unsigned int cmd, const void __user *arg)
{
	struct i2s_param p;
	int ret;

	if (copy_from_user(&p, arg, sizeof(p)))
		return -EFAULT;
	switch (cmd) {
	case I2S_IOC_SET_FS:
		i2s->fs = p.val;
		i2s_umap_get(i2s->id)->fs = p.val;
		i2s_umap_put();
		return 0;
	case I2S_IOC_SET_CHN_NUM:
		ret = set_chns(i2s, p.val8, i2s->chn_width);
		if (ret)
			return ret;
		set_thresholds(i2s);
		i2s_umap_get(i2s->id)->chn_num = p.val8;
		i2s_umap_put();
		return 0;
	case I2S_IOC_SET_CHN_WIDTH:
		ret = set_chns(i2s, i2s->chn_num, p.val8);
		if (ret)
			return ret;
		i2s_umap_get(i2s->id)->chn_width = p.val8;
		i2s_umap_put();
		return 0;
	case I2S_IOC_SET_CMD:
		return p.val8 <= I2S_CMD_CLK ? set_cmd(i2s, p.val8) : -EINVAL;
	case I2S_IOC_SET_SLAVE:
		if (p.val8 > 1)
			return -EINVAL;
		if (p.val8 != i2s->slave)
			i2s_stop(i2s);
		set_slave(i2s, p.val8);
		return 0;
	case I2S_IOC_SET_MODE:
		return set_mode(i2s, p.val8);
	case I2S_IOC_START:
		if (p.val8 > 1)
			return -EINVAL;
		if (p.val8)
			return i2s_start(i2s);
		i2s_stop(i2s);
		return 0;
	case I2S_IOC_SET_FORMAT:
		if (p.val8 > I2S_FMT_CHN)
			return -EINVAL;
		spin_lock_bh(&i2s->lock);
		i2s->format = p.val8;
		spin_unlock_bh(&i2s->lock);
		i2s_umap_get(i2s->id)->format = p.val8;
		i2s_umap_put();
		return 0;
	case I2S_IOC_SET_PERIOD:
		set_period(i2s, p.val);
		return 0;
	case I2S_IOC_SET_VOLUME:
		spin_lock_bh(&i2s->lock);
		i2s->vol_steps = p.val & 0x7fff;
		i2s->vol_step = 0;
		spin_unlock_bh(&i2s->lock);
		return 0;
	}
	return 0;
}

static long i2s_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct i2s_file *f = file->private_data;
	struct i2s_dev *i2s = f->i2s;
	void __user *uarg = (void __user *)arg;
	int ret = 0;

	mutex_lock(&i2s->mutex);
	switch (cmd) {
	case I2S_IOC_SET_FS ... I2S_IOC_SET_FORMAT:
	case I2S_IOC_SET_PERIOD:
	case I2S_IOC_SET_VOLUME:
		ret = set_param(i2s, cmd, uarg);
		break;
	case I2S_IOC_SOFT_RESET:
		ret = soft_reset(i2s);
		break;
	case I2S_IOC_ENQUEUE:
		ret = enqueue(i2s, uarg);
		break;
	case I2S_IOC_GET_INFO:
		ret = get_info(i2s, uarg);
		break;
	case I2S_IOC_FLUSH:
		i2s_buf_flush(i2s);
		break;
	case I2S_IOC_GET_TIME_STAMP:
		ret = get_time_stamp(i2s, uarg);
		break;
	case I2S_IOC_AENC_ADEC_INFO:
		ret = i2s_umap_set_codec(i2s->id, uarg);
		break;
	case I2S_IOC_CHN_INFO:
		ret = i2s_umap_set_chns(i2s->id, uarg);
		break;
	}
	mutex_unlock(&i2s->mutex);
	return ret ? -EAGAIN : 0;
}

/* True once for each file after one or more buffers are done */
static __poll_t i2s_poll(struct file *file, poll_table *wait)
{
	struct i2s_file *f = file->private_data;
	int events;

	poll_wait(file, &f->i2s->wait, wait);
	events = atomic_read(&f->i2s->events);
	if (xchg(&f->events, events) == events)
		return 0;
	return READ_ONCE(f->i2s->mode) == I2S_MODE_RX ? EPOLLIN | EPOLLRDNORM :
							EPOLLOUT | EPOLLWRNORM;
}

static int i2s_open(struct inode *inode, struct file *file)
{
	struct i2s_dev *i2s = container_of(inode->i_cdev, struct i2s_dev, cdev);
	struct i2s_file *f = kzalloc(sizeof(*f), GFP_KERNEL);

	if (!f)
		return -ENOMEM;
	f->i2s = i2s;
	f->events = atomic_read(&i2s->events);
	file->private_data = f;
	mutex_lock(&i2s->mutex);
	i2s->users++;
	mutex_unlock(&i2s->mutex);
	return 0;
}

/* The buffers' memory goes with its owner */
static int i2s_release(struct inode *inode, struct file *file)
{
	struct i2s_file *f = file->private_data;
	struct i2s_dev *i2s = f->i2s;

	mutex_lock(&i2s->mutex);
	if (!--i2s->users) {
		i2s_stop(i2s);
		i2s_buf_flush(i2s);
	}
	mutex_unlock(&i2s->mutex);
	kfree(f);
	return 0;
}

const struct file_operations i2s_fops = {
	.owner = THIS_MODULE,
	.open = i2s_open,
	.release = i2s_release,
	.unlocked_ioctl = i2s_ioctl,
	.poll = i2s_poll,
};
