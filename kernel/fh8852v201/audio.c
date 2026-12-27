// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fullhan FH8852V201 microphone and speaker: the ARC's firmware runs the
 * codec, and has the samples in its memory
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <linux/clk.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <mach/pmu.h>

#include "fh_audio_uapi.h"
#include "fh_media.h"

#define AC_CONTROL(op)		(0x01040000 | (op))
#define AC_GET			0x01008000
#define AC_PUT			0x01008002
#define AC_INIT			4
#define AC_CONFIG		5
#define AC_IN_START		6
#define AC_IN_STOP		7
#define AC_OUT_START		8
#define AC_OUT_STOP		10
#define AC_IN_LEVEL		15
#define AC_IN_BOOST		16
#define AC_OUT_LEVEL		17
#define AC_CONFIG_NEW		4
#define AC_BITS			16

#define AC_ERR_BUSY		0x80130007
#define AC_ERR_OFF		0x8013000f
#define AC_ERR_NONE		0x80130014

#define AC_MIN_PERIOD		32
#define AC_MAX_PERIOD		2048
/* Samples the ARC keeps for the speaker, which it plays by the period */
#define AC_OUT_ROOM		4096

enum { AUDIO_IN, AUDIO_OUT, AUDIO_DIRS };

struct audio_dir {
	struct file *owner;
	struct fh_audio_config cfg;
	u32 level;
	bool configured, running;
};

struct fh_audio {
	struct fh_arc *arc;
	struct clk *clk;
	struct miscdevice misc;

	struct mutex lock;
	struct audio_dir dir[AUDIO_DIRS];
	bool boosted;
	u32 boost;
	/* The ARC's start that knows all this, 0 for none */
	u32 starts;
	u32 swap;

	/* The memory samples are handed over in, and when they are played */
	struct mutex put;
	ktime_t played;
};

static int audio_error(u32 result)
{
	switch (result) {
	case 0:
		return 0;
	case AC_ERR_BUSY:
		return -EBUSY;
	case AC_ERR_OFF:
		return -EPIPE;
	case AC_ERR_NONE:
		return -ETIMEDOUT;
	default:
		return -EINVAL;
	}
}

static int audio_control(struct fh_audio *audio, u32 op, u32 arg)
{
	u32 msg[] = { AC_CONTROL(op), 0, arg };
	u32 reply[2];
	int ret;

	ret = fh_arc_rpc(audio->arc, msg, sizeof(msg), reply, sizeof(reply),
			 false);

	return ret ? ret : audio_error(reply[1]);
}

static int audio_configure(struct fh_audio *audio, unsigned int d)
{
	const struct audio_dir *dir = &audio->dir[d];
	u32 msg[] = {
		AC_CONTROL(AC_CONFIG), 0, dir->cfg.input + 2 * d,
		dir->cfg.rate, AC_BITS, 0, 1, dir->cfg.period, dir->level,
		AC_CONFIG_NEW,
	};
	u32 reply[2];
	int ret;

	ret = fh_arc_rpc(audio->arc, msg, sizeof(msg), reply, sizeof(reply),
			 false);

	return ret ? ret : audio_error(reply[1]);
}

static int audio_start(struct fh_audio *audio, unsigned int d)
{
	return audio_control(audio, d ? AC_OUT_START : AC_IN_START, 0);
}

static int audio_init(struct fh_audio *audio)
{
	u32 msg[] = { AC_CONTROL(AC_INIT), 0, 0, 0, 0, 0 };
	u32 reply[6];
	int ret;

	/* The third word: 0 for the chip's own codec */
	ret = fh_arc_rpc(audio->arc, msg, sizeof(msg), reply, sizeof(reply),
			 false);
	if (!ret)
		ret = audio_error(reply[1]);
	if (ret)
		return ret;

	/* The memory's address, its size and that of the part at its end */
	if (reply[5] < FH_AUDIO_MAX_PUT || reply[5] > reply[4] ||
	    !fh_arc_mem(audio->arc, reply[3], reply[4]))
		return -EPROTO;
	audio->swap = reply[3] + reply[4] - reply[5];

	return 0;
}

/* The ARC is started again when the encoder is stuck, and knows nothing then */
static int audio_ready(struct fh_audio *audio)
{
	unsigned int d;
	u32 starts;
	int ret;

	ret = fh_arc_start(audio->arc);
	if (ret)
		return ret;
	starts = fh_arc_starts(audio->arc);
	if (starts == audio->starts)
		return 0;

	ret = audio_init(audio);
	for (d = 0; !ret && d < AUDIO_DIRS; d++) {
		if (audio->dir[d].configured)
			ret = audio_configure(audio, d);
		if (!ret && audio->dir[d].running)
			ret = audio_start(audio, d);
	}
	if (!ret && audio->boosted)
		ret = audio_control(audio, AC_IN_BOOST, audio->boost);
	if (!ret)
		audio->starts = starts;

	return ret;
}

static int audio_claim(struct fh_audio *audio, struct file *file,
		       unsigned int d)
{
	struct audio_dir *dir = &audio->dir[d];

	if (dir->owner && dir->owner != file)
		return -EBUSY;
	if (!dir->owner) {
		memset(dir, 0, sizeof(*dir));
		dir->owner = file;
	}

	return 0;
}

static int audio_stop(struct fh_audio *audio, unsigned int d)
{
	struct audio_dir *dir = &audio->dir[d];

	if (!dir->running)
		return 0;
	dir->running = false;
	if (fh_arc_starts(audio->arc) != audio->starts)
		return 0;

	return audio_control(audio, d ? AC_OUT_STOP : AC_IN_STOP, 0);
}

static int audio_config(struct fh_audio *audio, struct file *file,
			unsigned int d, void __user *arg)
{
	struct audio_dir *dir = &audio->dir[d];
	struct fh_audio_config cfg;
	int ret;

	if (copy_from_user(&cfg, arg, sizeof(cfg)))
		return -EFAULT;
	if (cfg.input > FH_AUDIO_LINE || cfg.rate < 8000 || cfg.rate > 48000 ||
	    cfg.period < AC_MIN_PERIOD || cfg.period > AC_MAX_PERIOD ||
	    cfg.period % 2)
		return -EINVAL;
	ret = audio_claim(audio, file, d);
	if (ret)
		return ret;
	if (dir->running)
		return -EBUSY;

	dir->configured = false;
	ret = audio_ready(audio);
	if (ret)
		return ret;
	dir->cfg = cfg;
	ret = audio_configure(audio, d);
	dir->configured = !ret;

	return ret;
}

static int audio_level(struct fh_audio *audio, struct file *file,
		       unsigned int d, bool boost, void __user *arg)
{
	struct audio_dir *dir = &audio->dir[d];
	u32 level;
	int ret;

	if (get_user(level, (u32 __user *)arg))
		return -EFAULT;
	if (level > (boost ? FH_AUDIO_MAX_BOOST : FH_AUDIO_MAX_LEVEL))
		return -EINVAL;
	ret = audio_claim(audio, file, d);
	if (!ret)
		ret = audio_ready(audio);
	if (ret)
		return ret;

	if (boost) {
		audio->boost = level;
		audio->boosted = true;
		return audio_control(audio, AC_IN_BOOST, level);
	}
	dir->level = level;
	if (!dir->configured)
		return 0;

	return audio_control(audio, d ? AC_OUT_LEVEL : AC_IN_LEVEL, level);
}

/* Whether samples can be asked for or given now */
static int audio_running(struct fh_audio *audio, struct file *file,
			 unsigned int d)
{
	struct audio_dir *dir = &audio->dir[d];
	int ret = -EPIPE;

	mutex_lock(&audio->lock);
	if (dir->owner == file && dir->running)
		ret = audio_ready(audio);
	mutex_unlock(&audio->lock);

	return ret;
}

static int audio_get(struct fh_audio *audio, struct file *file,
		     void __user *arg)
{
	u32 msg[] = { AC_GET, 0 }, reply[6], bytes;
	struct fh_audio_frame frame;
	void __iomem *from;
	u64 stamp, age;
	void *pcm;
	int ret;

	if (copy_from_user(&frame, arg, sizeof(frame)))
		return -EFAULT;
	ret = audio_running(audio, file, AUDIO_IN);
	if (ret)
		return ret;
	bytes = audio->dir[AUDIO_IN].cfg.period * 2;

	/* It waits for a period, and may hold up a write for as long */
	ret = fh_arc_rpc(audio->arc, msg, sizeof(msg), reply, sizeof(reply),
			 true);
	if (!ret)
		ret = audio_error(reply[1]);
	if (ret)
		return ret;
	from = fh_arc_mem(audio->arc, reply[3], bytes);
	if (reply[2] != bytes || !from)
		return -EPROTO;

	pcm = kmalloc(bytes, GFP_KERNEL);
	if (!pcm)
		return -ENOMEM;
	memcpy_fromio(pcm, from, bytes);
	if (copy_to_user(u64_to_user_ptr(frame.data), pcm, bytes))
		ret = -EFAULT;
	kfree(pcm);

	/* From the PMU's microseconds to the clock the pictures are on */
	stamp = reply[4] | (u64)reply[5] << 32;
	age = fh_get_pts64() - stamp;
	frame.time_us = ktime_to_us(ktime_get()) - (age < USEC_PER_SEC ? age : 0);
	frame.dropped = 0;
	frame.reserved = 0;
	if (!ret && copy_to_user(arg, &frame, sizeof(frame)))
		ret = -EFAULT;

	return ret;
}

/*
 * The ARC answers reads and writes in turn: a write that waited for room
 * there would keep the microphone waiting as well. So it waits here.
 */
static int audio_pace(struct fh_audio *audio)
{
	const struct fh_audio_config *cfg = &audio->dir[AUDIO_OUT].cfg;
	u32 period = cfg->period;
	u32 ahead = max(AC_OUT_ROOM - FH_AUDIO_MAX_PUT / 2 - period, period);
	s64 wait;

	if (!cfg->rate)
		return -EPIPE;
	wait = ktime_us_delta(audio->played, ktime_get()) -
	       div_u64((u64)ahead * USEC_PER_SEC, cfg->rate);
	if (wait > 0)
		schedule_timeout_killable(usecs_to_jiffies(wait));

	return fatal_signal_pending(current) ? -ERESTARTSYS : 0;
}

static void audio_paced(struct fh_audio *audio, u32 samples)
{
	ktime_t now = ktime_get();

	if (ktime_before(audio->played, now))
		audio->played = now;
	audio->played = ktime_add_us(audio->played,
				     div_u64((u64)samples * USEC_PER_SEC,
					     audio->dir[AUDIO_OUT].cfg.rate));
}

static int audio_put(struct fh_audio *audio, struct file *file,
		     void __user *arg)
{
	struct fh_audio_samples samples;
	u32 msg[4], reply[2];
	void *pcm;
	int ret;

	if (copy_from_user(&samples, arg, sizeof(samples)))
		return -EFAULT;
	if (!samples.size || samples.size % 2 ||
	    samples.size > FH_AUDIO_MAX_PUT || samples.reserved)
		return -EINVAL;
	pcm = memdup_user(u64_to_user_ptr(samples.data), samples.size);
	if (IS_ERR(pcm))
		return PTR_ERR(pcm);

	mutex_lock(&audio->put);
	ret = audio_pace(audio);
	if (!ret)
		ret = audio_running(audio, file, AUDIO_OUT);
	if (!ret) {
		msg[0] = AC_PUT;
		msg[1] = 0;
		msg[2] = samples.size;
		msg[3] = audio->swap;
		memcpy_toio(fh_arc_mem(audio->arc, audio->swap, samples.size),
			    pcm, samples.size);
		wmb();
		ret = fh_arc_rpc(audio->arc, msg, sizeof(msg), reply,
				 sizeof(reply), true);
		if (!ret)
			ret = audio_error(reply[1]);
		if (!ret)
			audio_paced(audio, samples.size / 2);
	}
	mutex_unlock(&audio->put);
	kfree(pcm);

	return ret;
}

static int audio_switch(struct fh_audio *audio, struct file *file,
			unsigned int d, bool on)
{
	struct audio_dir *dir = &audio->dir[d];
	int ret;

	if (dir->owner != file || !dir->configured)
		return -EINVAL;
	if (!on)
		return audio_stop(audio, d);
	if (dir->running)
		return 0;
	ret = audio_ready(audio);
	if (!ret)
		ret = audio_start(audio, d);
	dir->running = !ret;

	return ret;
}

static long audio_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct fh_audio *audio = container_of(file->private_data,
					      struct fh_audio, misc);
	void __user *user = (void __user *)arg;
	long ret;

	switch (cmd) {
	case FH_AUDIO_GET:
		return audio_get(audio, file, user);
	case FH_AUDIO_PUT:
		return audio_put(audio, file, user);
	}

	mutex_lock(&audio->lock);
	switch (cmd) {
	case FH_AUDIO_CONFIG:
		ret = audio_config(audio, file, AUDIO_IN, user);
		break;
	case FH_AUDIO_OUT_CONFIG:
		ret = audio_config(audio, file, AUDIO_OUT, user);
		break;
	case FH_AUDIO_START:
	case FH_AUDIO_STOP:
		ret = audio_switch(audio, file, AUDIO_IN, cmd == FH_AUDIO_START);
		break;
	case FH_AUDIO_OUT_START:
	case FH_AUDIO_OUT_STOP:
		ret = audio_switch(audio, file, AUDIO_OUT,
				   cmd == FH_AUDIO_OUT_START);
		break;
	case FH_AUDIO_GAIN:
		ret = audio_level(audio, file, AUDIO_IN, false, user);
		break;
	case FH_AUDIO_OUT_GAIN:
		ret = audio_level(audio, file, AUDIO_OUT, false, user);
		break;
	case FH_AUDIO_BOOST:
		ret = audio_level(audio, file, AUDIO_IN, true, user);
		break;
	default:
		ret = -ENOTTY;
	}
	mutex_unlock(&audio->lock);

	return ret;
}

static int audio_release(struct inode *inode, struct file *file)
{
	struct fh_audio *audio = container_of(file->private_data,
					      struct fh_audio, misc);
	unsigned int d;

	mutex_lock(&audio->lock);
	for (d = 0; d < AUDIO_DIRS; d++) {
		if (audio->dir[d].owner != file)
			continue;
		audio_stop(audio, d);
		memset(&audio->dir[d], 0, sizeof(audio->dir[d]));
	}
	mutex_unlock(&audio->lock);

	return 0;
}

static const struct file_operations audio_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = audio_ioctl,
	.release = audio_release,
};

int fh_audio_probe(struct fh_media *media, struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct fh_audio *audio;
	int ret;

	audio = devm_kzalloc(dev, sizeof(*audio), GFP_KERNEL);
	if (!audio)
		return -ENOMEM;

	audio->arc = media->arc;
	mutex_init(&audio->lock);
	mutex_init(&audio->put);
	audio->clk = devm_clk_get(dev, "ac_clk");
	if (IS_ERR(audio->clk))
		return PTR_ERR(audio->clk);
	/* The ARC's firmware expects it on from its first command */
	ret = clk_prepare_enable(audio->clk);
	if (ret)
		return ret;

	audio->misc.minor = MISC_DYNAMIC_MINOR;
	audio->misc.name = "fh_audio";
	audio->misc.fops = &audio_fops;
	audio->misc.parent = dev;
	ret = misc_register(&audio->misc);
	if (ret) {
		clk_disable_unprepare(audio->clk);
		return ret;
	}
	media->audio = audio;

	return 0;
}

void fh_audio_remove(struct fh_media *media)
{
	misc_deregister(&media->audio->misc);
	clk_disable_unprepare(media->audio->clk);
}
