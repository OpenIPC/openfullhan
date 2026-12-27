// SPDX-License-Identifier: GPL-2.0
/*
 * Jobs for the picture scaler (VPPU, two channels) and its copy engine (VDMA).
 *
 * A job is a list of commands that run one after the other. Commands of
 * different jobs run at the same time if they need different channels. This
 * replaces the job queue of Molchip's vppu_interface.c, which had no locking
 * between its callers, its thread and its interrupts.
 */

#include <linux/completion.h>
#include <linux/dma-mapping.h>
#include <linux/slab.h>
#include <linux/wait.h>

#include "vppu_common.h"
#include "vppu_drv.h"
#include "vdma_drv.h"
#include "vppu_mpp.h"

#define JOB_TIMEOUT		(10 * HZ)

enum vppu_chan_id { CHAN_VPPU0, CHAN_VPPU1, CHAN_VDMA, CHAN_CNT };

struct vppu_task {
	struct list_head node;
	enum vppu_chan_id chan;
	bool is_uv;			/* vdma: the second plane */
	/* The buffer of a wide resize goes with the resize's last command */
	void *seam;
	dma_addr_t seam_phys;
	size_t seam_size;
	union {
		vppu_cmdset_t ch0;
		g2d_cmdset_t ch1;
		vdma_cmdset_t vdma;
	};
};

enum vppu_job_state { JOB_FREE, JOB_FILLING, JOB_STARTED, JOB_DONE };

struct vppu_job {
	enum vppu_job_state state;
	u8 project;
	bool failed;			/* a command was refused */
	u32 id;
	u32 task_cnt;
	struct list_head tasks;
	struct list_head node;		/* in started_jobs */
	struct vppu_task *running;
	struct completion done;
	u64 hw_time;
	const void *owner;
};

struct vppu_chan {
	enum vppu_chan_id id;
	void *cmd;			/* the command that the hardware reads */
	dma_addr_t cmd_phys;
	struct vppu_job *job;

	/* Under chan_lock, shared with the interrupt */
	bool busy;
	bool finished;
	ktime_t start;
	ktime_t end;
};

static DEFINE_MUTEX(job_lock);
static DEFINE_SPINLOCK(chan_lock);
static DECLARE_WAIT_QUEUE_HEAD(idle_wait);
static struct vppu_job jobs[JOB_NUM];
static LIST_HEAD(started_jobs);
static struct vppu_chan chans[CHAN_CNT];
static u32 vdma_cmd[VDMA_MEM_OFFSET / sizeof(u32)];
static struct device *vppu_dev;
static vppu_context_t vppu_context;

vppu_context_t *vppu_get_context(void)
{
	return &vppu_context;
}

u32 readreg(u32 addr)
{
	return readl((void __iomem *)addr);
}

void writereg(u32 addr, u32 val)
{
	writel(val, (void __iomem *)addr);
}

/* ---- running commands ---- */

static void chan_start(struct vppu_chan *c, struct vppu_job *job)
{
	struct vppu_task *t = list_first_entry(&job->tasks, struct vppu_task, node);
	unsigned long flags;

	list_del(&t->node);
	job->running = t;
	c->job = job;

	switch (c->id) {
	case CHAN_VPPU0:
		memset(c->cmd, 0, VPPU_CMD_CHN0_CMDOFFSET);
		vppu_set_ch0_param(&t->ch0, 0, 0);
		vppu_set_ch0_param(&t->ch0, (u32)c->cmd, 1);
		usleep_range(100, 150);	/* as in Molchip's module; why is not known */
		break;
	case CHAN_VPPU1:
		memset(c->cmd, 0, VPPU_CMD_CHN1_CMDOFFSET);
		vppu_set_ch1_param(&t->ch1, 0, 0);
		vppu_set_ch1_param(&t->ch1, (u32)c->cmd, 1);
		usleep_range(100, 150);
		break;
	default:
		memset(c->cmd, 0, VDMA_MEM_OFFSET);
		vdma_set_param(&t->vdma, (u32)c->cmd, t->is_uv);
		break;
	}

	spin_lock_irqsave(&chan_lock, flags);
	c->busy = true;
	c->finished = false;
	c->start = ktime_get();
	if (c->id == CHAN_VDMA)
		vdma_proc((u32)c->cmd);
	else
		vppu_proc(c->id, 1, c->cmd_phys);
	spin_unlock_irqrestore(&chan_lock, flags);
}

/* The next command for this channel: vgs before tde, then by age */
static struct vppu_job *chan_next_job(enum vppu_chan_id id)
{
	struct vppu_job *job;
	int project;

	for (project = PROJECT_TYPE_MAX - 1; project >= 0; project--) {
		list_for_each_entry(job, &started_jobs, node) {
			if (job->project != project || job->running)
				continue;
			if (list_first_entry(&job->tasks, struct vppu_task, node)->chan == id)
				return job;
		}
	}
	return NULL;
}

static void schedule_chans(void)
{
	struct vppu_job *job;
	int i;

	for (i = 0; i < CHAN_CNT; i++) {
		if (chans[i].job)
			continue;
		job = chan_next_job(i);
		if (job)
			chan_start(&chans[i], job);
	}
}

static void task_free(struct vppu_task *t)
{
	if (t && t->seam)
		dma_free_coherent(vppu_dev, t->seam_size, t->seam, t->seam_phys);
	kfree(t);
}

static void chan_finish(struct vppu_chan *c)
{
	struct vppu_job *job = c->job;

	job->hw_time = ktime_us_delta(c->end, c->start);
	task_free(job->running);
	job->running = NULL;
	c->job = NULL;
	if (list_empty(&job->tasks)) {
		list_del_init(&job->node);
		job->state = JOB_DONE;
		complete(&job->done);
	}
}

static irqreturn_t vppu_irq(int irq, void *priv)
{
	struct vppu_chan *c = priv;
	irqreturn_t ret = IRQ_HANDLED;
	u32 status;

	spin_lock(&chan_lock);
	if (c->id == CHAN_VDMA) {
		status = 0;
		vdma_int_status();
		vdma_int_clr();
	} else {
		status = vppu_int_status(c->id) & (c->id ? 0x6 : 0xe);
		vppu_int_clr(c->id);
	}
	if (c->busy) {
		c->busy = false;
		c->finished = true;
		c->end = ktime_get();
		ret = IRQ_WAKE_THREAD;
	}
	spin_unlock(&chan_lock);

	if (status)
		dev_err_ratelimited(vppu_dev, "ch%d: error, status 0x%x\n", c->id, status);
	return ret;
}

static irqreturn_t vppu_irq_thread(int irq, void *priv)
{
	struct vppu_chan *c = priv;
	bool finished;

	mutex_lock(&job_lock);
	spin_lock_irq(&chan_lock);
	finished = c->finished;
	c->finished = false;
	spin_unlock_irq(&chan_lock);
	if (finished && c->job)
		chan_finish(c);
	schedule_chans();
	mutex_unlock(&job_lock);
	return IRQ_HANDLED;
}

/* The hardware did not answer: reset the channel and let the others go on */
static void chan_abort(struct vppu_chan *c)
{
	spin_lock_irq(&chan_lock);
	c->busy = false;
	c->finished = false;
	switch (c->id) {
	case CHAN_VPPU0:
		vppu_ch0_reset();
		vppu_int_clr(0);
		break;
	case CHAN_VPPU1:
		vppu_ch1_reset();
		vppu_int_clr(1);
		break;
	default:
		vdma_module_reset();
		vdma_int_clr();
		break;
	}
	spin_unlock_irq(&chan_lock);
	c->job = NULL;
}

/* ---- jobs ---- */

static struct vppu_job *job_find(u32 id)
{
	int i;

	for (i = 0; i < JOB_NUM; i++) {
		if (jobs[i].state != JOB_FREE && jobs[i].id == id)
			return &jobs[i];
	}
	return NULL;
}

static struct vppu_job *job_new(u32 id, u8 project)
{
	int i;

	for (i = 0; i < JOB_NUM; i++) {
		struct vppu_job *job = &jobs[i];

		if (job->state != JOB_FREE)
			continue;
		memset(job, 0, sizeof(*job));
		INIT_LIST_HEAD(&job->tasks);
		INIT_LIST_HEAD(&job->node);
		init_completion(&job->done);
		job->state = JOB_FILLING;
		job->id = id;
		job->project = project;
		return job;
	}
	return NULL;
}

static void job_drop(struct vppu_job *job)
{
	struct vppu_task *t, *tmp;
	int i;

	for (i = 0; i < CHAN_CNT; i++) {
		if (chans[i].job == job)
			chan_abort(&chans[i]);
	}
	task_free(job->running);
	list_for_each_entry_safe(t, tmp, &job->tasks, node)
		task_free(t);
	list_del(&job->node);
	vppu_buf_free(job->id);
	job->state = JOB_FREE;
	wake_up_all(&idle_wait);
}

static int job_get_filling(u32 id, u8 project, struct vppu_job **out)
{
	struct vppu_job *job;

	if (project >= PROJECT_NUM)
		return ERR_INVALID_PARA;
	job = job_find(id);
	if (!job)
		job = job_new(id, project);
	if (!job || job->state != JOB_FILLING)
		return ERR_INVALID_PARA;
	*out = job;
	return 0;
}

static struct vppu_task *task_add(struct vppu_job *job, enum vppu_chan_id chan,
				  const void *cmdset, size_t size)
{
	struct vppu_task *t;

	if (job->task_cnt >= PROC_NUM)
		return NULL;
	t = kzalloc(offsetof(struct vppu_task, ch0) + size, GFP_KERNEL);
	if (!t)
		return NULL;
	t->chan = chan;
	memcpy(&t->ch0, cmdset, size);
	list_add_tail(&t->node, &job->tasks);
	job->task_cnt++;
	return t;
}

/* A job that lost a command cannot run any more */
static int job_result(struct vppu_job *job, int ret)
{
	if (ret)
		job->failed = true;
	return job->failed ? ret ?: ERR_INVALID_PARA : 0;
}

static int add_ch1(struct vppu_job *job, const g2d_cmdset_t *cmdset)
{
	if (vppu_check_ch1_cfg_data((g2d_cmd_t *)&cmdset->g2dcmd))
		return ERR_INVALID_PARA;
	return task_add(job, CHAN_VPPU1, cmdset, sizeof(*cmdset)) ? 0 : ERR_NO_MEM;
}

static int add_vdma(struct vppu_job *job, const vdma_cmdset_t *cmdset)
{
	struct vppu_task *t;

	if (vdma_check_cfg_data((vdma_cmdset_t *)cmdset))
		return ERR_INVALID_PARA;
	if (!task_add(job, CHAN_VDMA, cmdset, sizeof(*cmdset)))
		return ERR_NO_MEM;
	if (cmdset->vdmacmd.format > FORMAT_YVU422SP)
		return 0;
	t = task_add(job, CHAN_VDMA, cmdset, sizeof(*cmdset));
	if (!t)
		return ERR_NO_MEM;
	t->is_uv = true;
	return 0;
}

int vppu_job_add_ch0(const vppu_cmdset_t *cmdset)
{
	struct vppu_job *job;
	int ret;

	mutex_lock(&job_lock);
	ret = job_get_filling(cmdset->job_id, cmdset->project, &job);
	if (!ret) {
		if (vppu_check_ch0_cfg_data((vppu_cmd_t *)&cmdset->vppucmd) ||
		    !vppu_ch0_room_ok(&cmdset->vppucmd))
			ret = ERR_INVALID_PARA;
		else if (!task_add(job, CHAN_VPPU0, cmdset, sizeof(*cmdset)))
			ret = ERR_NO_MEM;
		ret = job_result(job, ret);
	}
	mutex_unlock(&job_lock);
	return ret;
}

int vppu_job_add_vdma(const vdma_cmdset_t *cmdset)
{
	struct vppu_job *job;
	int ret;

	mutex_lock(&job_lock);
	ret = job_get_filling(cmdset->job_id, cmdset->project, &job);
	if (!ret) {
		if (vppu_vdma_room_ok(&cmdset->vdmacmd))
			ret = add_vdma(job, cmdset);
		else
			ret = ERR_INVALID_PARA;
		ret = job_result(job, ret);
	}
	mutex_unlock(&job_lock);
	return ret;
}

/* ---- resizing to more than 2048 pixels ---- */

#define SEAM_WIDTH		32

/*
 * The scaler's line is 2048 pixels, so the picture is made as two halves. At
 * the seam their filters have no pixels from the other side: a strip around it
 * is made first, on its own, and put back at the end.
 */
static int add_ch1_wide(struct vppu_job *job, const g2d_cmdset_t *cmdset)
{
	const vppu_argb_info_t *img = &cmdset->g2dcmd.argb_layer_osd1.img_info;
	const vppu_argb_info_t *over = &cmdset->g2dcmd.argb_layer_osd2.img_info;
	const vppu_wout_info_t *out = &cmdset->g2dcmd.ch1_wout0_info;
	u32 src_w = img->src_roi.w, dst_w = img->dst_roi.w;
	u32 mid = img->dst_roi.x + dst_w / 2;
	u32 over_end = over->dst_roi.x + over->dst_roi.w;
	u32 strip_src, strip_dst;
	g2d_cmdset_t *part;
	vdma_cmdset_t copy = {};
	struct vppu_task *last;
	dma_addr_t seam_phys;
	size_t seam_size = SEAM_WIDTH * img->dst_roi.h * 4;
	void *seam;
	int ret = ERR_INVALID_PARA;

	if (cmdset->project != PROJECT_TYPE_TDE || img->osd_fbc_en || out->wout_fbc_en ||
	    out->wout_roi.w != out->display_pitch ||
	    src_w % G2D_RESIZE_ALIGN_BASE || dst_w % G2D_RESIZE_ALIGN_BASE) {
		d_printk(DBG_INF_ERR, "wide resize: not possible from %u to %u, pitch %u\n",
			 src_w, dst_w, out->display_pitch);
		return ret;
	}
	if (dst_w >= src_w) {
		strip_dst = dst_w / (G2D_RESIZE_ALIGN_BASE / 2);
		strip_src = strip_dst * src_w / dst_w;
	} else {
		strip_src = src_w / (G2D_RESIZE_ALIGN_BASE / 2);
		strip_dst = strip_src * dst_w / src_w;
	}
	if (dst_w * strip_src != src_w * strip_dst) {
		d_printk(DBG_INF_ERR, "wide resize: %u to %u is not an even ratio\n", src_w, dst_w);
		return ret;
	}

	if (!seam_size)
		return ret;
	seam = dma_alloc_coherent(vppu_dev, seam_size, &seam_phys, GFP_KERNEL);
	part = kmalloc_obj(*part);
	if (!seam || !part) {
		ret = ERR_NO_MEM;
		goto out;
	}

	/* The strip */
	*part = *cmdset;
	part->g2dcmd.argb_layer_osd1.img_info.src_roi.x += src_w / 2 - strip_src;
	part->g2dcmd.argb_layer_osd1.img_info.src_roi.w = strip_src * 2;
	part->g2dcmd.argb_layer_osd1.img_info.dst_roi.x += dst_w / 2 - strip_dst;
	part->g2dcmd.argb_layer_osd1.img_info.dst_roi.w = strip_dst * 2;
	ret = add_ch1(job, part);
	if (ret)
		goto out;

	/* Keep its middle */
	copy.job_id = cmdset->job_id;
	copy.project = cmdset->project;
	copy.vdmacmd.format = out->format;
	copy.vdmacmd.src_size = (img_size_t){ out->wout_roi.w, out->wout_roi.h };
	copy.vdmacmd.src_roi = (img_roi_t){ mid - SEAM_WIDTH / 2, img->dst_roi.y,
					    SEAM_WIDTH, img->dst_roi.h };
	copy.vdmacmd.src_pitch = out->wout_roi.w;
	copy.vdmacmd.dst_size = (img_size_t){ SEAM_WIDTH, img->dst_roi.h };
	copy.vdmacmd.dst_roi = (img_roi_t){ 0, 0, SEAM_WIDTH, img->dst_roi.h };
	copy.vdmacmd.dst_pitch = SEAM_WIDTH;
	copy.vdmacmd.srcaddr = out->wout_img_addr;
	copy.vdmacmd.dstaddr = seam_phys;
	ret = add_vdma(job, &copy);
	if (ret)
		goto out;

	/* The left half */
	*part = *cmdset;
	part->g2dcmd.argb_layer_osd1.img_info.src_roi.w = src_w / 2;
	part->g2dcmd.argb_layer_osd1.img_info.dst_roi.w = dst_w / 2;
	part->g2dcmd.ch1_wout0_info.wout_roi.w = mid;
	if (cmdset->g2dcmd.workmode.layer2_eb) {
		if (over->dst_roi.x >= mid)
			part->g2dcmd.workmode.layer2_eb = 0;
		else if (over_end > mid)
			part->g2dcmd.argb_layer_osd2.img_info.dst_roi.w = mid - over->dst_roi.x;
	}
	ret = add_ch1(job, part);
	if (ret)
		goto out;

	/* The right half */
	*part = *cmdset;
	part->g2dcmd.argb_layer_osd1.img_info.src_roi.x += src_w / 2;
	part->g2dcmd.argb_layer_osd1.img_info.src_roi.w = src_w / 2;
	part->g2dcmd.argb_layer_osd1.img_info.dst_roi.x = 0;
	part->g2dcmd.argb_layer_osd1.img_info.dst_roi.w = dst_w / 2;
	part->g2dcmd.ch1_wout0_info.wout_roi.x += mid;
	part->g2dcmd.ch1_wout0_info.wout_roi.w -= mid;
	if (cmdset->g2dcmd.workmode.layer2_eb) {
		if (over->dst_roi.x >= mid) {
			part->g2dcmd.argb_layer_osd2.img_info.dst_roi.x -= mid;
		} else if (over_end > mid) {
			part->g2dcmd.argb_layer_osd2.img_info.dst_roi.x = 0;
			part->g2dcmd.argb_layer_osd2.img_info.dst_roi.w = over_end - mid;
		} else {
			part->g2dcmd.workmode.layer2_eb = 0;
		}
	}
	ret = add_ch1(job, part);
	if (ret)
		goto out;

	/* The middle of the strip goes back */
	swap(copy.vdmacmd.src_size, copy.vdmacmd.dst_size);
	swap(copy.vdmacmd.src_roi, copy.vdmacmd.dst_roi);
	swap(copy.vdmacmd.src_pitch, copy.vdmacmd.dst_pitch);
	swap(copy.vdmacmd.srcaddr, copy.vdmacmd.dstaddr);
	ret = add_vdma(job, &copy);
	if (!ret) {
		last = list_last_entry(&job->tasks, struct vppu_task, node);
		last->seam = seam;
		last->seam_phys = seam_phys;
		last->seam_size = seam_size;
		seam = NULL;
	}
out:
	if (seam)
		dma_free_coherent(vppu_dev, seam_size, seam, seam_phys);
	kfree(part);
	return ret;
}

int vppu_job_add_ch1(const g2d_cmdset_t *cmdset)
{
	const vppu_rgbsc_info_t *sc = &cmdset->g2dcmd.ch1_rgbsc_info;
	u32 dst_w = cmdset->g2dcmd.argb_layer_osd1.img_info.dst_roi.w;
	struct vppu_job *job;
	int ret;

	mutex_lock(&job_lock);
	ret = job_get_filling(cmdset->job_id, cmdset->project, &job);
	if (!ret) {
		if (!vppu_ch1_room_ok(&cmdset->g2dcmd))
			ret = ERR_INVALID_PARA;
		else if (dst_w > VPPU_CH1_RGBSC_MAX_WIDTH && sc->rgbsc_en == 1 &&
			 !sc->rgbsc_after_blending)
			ret = add_ch1_wide(job, cmdset);
		else
			ret = add_ch1(job, cmdset);
		ret = job_result(job, ret);
	}
	mutex_unlock(&job_lock);
	return ret;
}

int vppu_job_run(u32 job_id, u64 *hw_time)
{
	struct vppu_job *job;
	int ret = 0;

	mutex_lock(&job_lock);
	job = job_find(job_id);
	if (!job || job->state != JOB_FILLING)
		ret = ERR_INVALID_PARA;
	else if (job->failed)
		ret = ERR_UNSUPPORTED;
	if (ret) {
		mutex_unlock(&job_lock);
		return ret;
	}
	job->state = JOB_STARTED;
	list_add_tail(&job->node, &started_jobs);
	schedule_chans();
	mutex_unlock(&job_lock);

	wait_for_completion_timeout(&job->done, JOB_TIMEOUT);

	mutex_lock(&job_lock);
	if (job->state != JOB_DONE) {
		dev_err(vppu_dev, "job 0x%x: no answer from the hardware\n", job_id);
		ret = ERR_JOB_TIMEOUT;
	}
	*hw_time = job->hw_time;
	job_drop(job);
	schedule_chans();
	mutex_unlock(&job_lock);
	return ret;
}

int vppu_job_cancel(u32 job_id)
{
	struct vppu_job *job;
	int ret = 0;

	mutex_lock(&job_lock);
	job = job_find(job_id);
	if (!job)
		ret = ERR_INVALID_PARA;
	else if (job->state != JOB_FILLING)
		ret = ERR_UNSUPPORTED;
	else
		job_drop(job);
	mutex_unlock(&job_lock);
	return ret;
}

static bool project_is_idle(u8 project)
{
	bool idle = true;
	int i;

	mutex_lock(&job_lock);
	for (i = 0; i < JOB_NUM; i++) {
		if (jobs[i].state > JOB_FILLING && jobs[i].project == project)
			idle = false;
	}
	mutex_unlock(&job_lock);
	return idle;
}

int vppu_job_wait_all(u8 project)
{
	/* The condition sleeps on job_lock: poll it from a plain loop */
	DEFINE_WAIT_FUNC(wait, woken_wake_function);
	int ret = 0;

	add_wait_queue(&idle_wait, &wait);
	while (!project_is_idle(project)) {
		if (signal_pending(current)) {
			ret = ERR_JOB_TIMEOUT;
			break;
		}
		wait_woken(&wait, TASK_INTERRUPTIBLE, MAX_SCHEDULE_TIMEOUT);
	}
	remove_wait_queue(&idle_wait, &wait);
	return ret;
}

bool vppu_job_exists(u32 job_id)
{
	bool found;

	mutex_lock(&job_lock);
	found = job_find(job_id);
	mutex_unlock(&job_lock);
	return found;
}

void vppu_job_set_owner(u32 job_id, const void *owner)
{
	struct vppu_job *job;

	mutex_lock(&job_lock);
	job = job_find(job_id);
	if (job && !job->owner)
		job->owner = owner;
	mutex_unlock(&job_lock);
}

void vppu_job_cancel_owner(const void *owner)
{
	int i;

	mutex_lock(&job_lock);
	for (i = 0; i < JOB_NUM; i++) {
		if (jobs[i].state == JOB_FILLING && jobs[i].owner == owner)
			job_drop(&jobs[i]);
	}
	mutex_unlock(&job_lock);
}

void vppu_job_get_load(struct vppu_job_load *load)
{
	u32 cnt[CHAN_CNT] = {};
	struct vppu_task *t;
	int i;

	memset(load, 0, sizeof(*load));
	mutex_lock(&job_lock);
	for (i = 0; i < JOB_NUM; i++) {
		if (jobs[i].state == JOB_FREE)
			continue;
		load->jobs++;
		if (jobs[i].running)
			cnt[jobs[i].running->chan]++;
		list_for_each_entry(t, &jobs[i].tasks, node)
			cnt[t->chan]++;
	}
	mutex_unlock(&job_lock);
	load->vppu = cnt[CHAN_VPPU0];
	load->g2d = cnt[CHAN_VPPU1];
	load->vdma = cnt[CHAN_VDMA];
}

/* ---- start and stop ---- */

static void vppu_clocks_off(void *data)
{
	vppu_clk_down();
	vdma_clk_down();
}

int vppu_init(struct platform_device *pdev)
{
	static const char * const irq_names[] = { "vppu-ch0", "vppu-ch1", "vdma" };
	struct device *dev = &pdev->dev;
	int i, irq, ret;

	vppu_dev = dev;
	BUILD_BUG_ON(sizeof(void *) != sizeof(u32));
	for (i = 0; i < CHAN_CNT; i++) {
		size_t size = i ? VPPU_CMD_CHN1_CMDOFFSET : VPPU_CMD_CHN0_CMDOFFSET;

		memset(&chans[i], 0, sizeof(chans[i]));
		chans[i].id = i;
		/* The copy engine gets its command through registers */
		chans[i].cmd = vdma_cmd;
		if (i == CHAN_VDMA)
			break;
		chans[i].cmd = dmam_alloc_coherent(dev, size, &chans[i].cmd_phys, GFP_KERNEL);
		if (!chans[i].cmd)
			return -ENOMEM;
	}

	/* Clocks and reset, before an interrupt can come */
	if (vppu_clk_on() || vdma_clk_on())
		return dev_err_probe(dev, -EIO, "the clocks or the reset failed\n");
	ret = devm_add_action_or_reset(dev, vppu_clocks_off, NULL);
	if (ret)
		return ret;

	for (i = 0; i < CHAN_CNT; i++) {
		irq = platform_get_irq(pdev, i);
		if (irq < 0)
			return irq;
		ret = devm_request_threaded_irq(dev, irq, vppu_irq, vppu_irq_thread, 0,
						irq_names[i], &chans[i]);
		if (ret)
			return ret;
	}
	return 0;
}

void vppu_deinit(void)
{
	int i;

	mutex_lock(&job_lock);
	for (i = 0; i < JOB_NUM; i++) {
		if (jobs[i].state != JOB_FREE)
			job_drop(&jobs[i]);
	}
	mutex_unlock(&job_lock);
}
