// SPDX-License-Identifier: GPL-2.0
/*
 * Loads and starts the vision DSP of Molchip FY01 and passes requests to it.
 *
 * After drivers/misc/mc_vdsp.c of Molchip's Linux 4.9. The program for the DSP is
 * written to its memories through sysfs (dram0, dram1, iram, sram), then "poweron" and
 * "enable" start it. /dev/mc_vdsp gives a buffer to mmap and passes two addresses per
 * request; the DSP answers with an interrupt.
 */
#include <linux/completion.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/list.h>
#include <linux/mfd/syscon.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/poll.h>
#include <linux/regmap.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#define VDSP_LPCR	0x00
#define  LPCR_NOTIFY		BIT(0)
#define VDSP_CTLR	0x20
#define  CTLR_RESET		(BIT(24) | BIT(23))
#define VDSP_CORR	0x24
#define  CORR_STALL		BIT(2)
#define  CORR_VECTOR		BIT(3)
#define VDSP_INTR	0x30
#define VDSP_VECR	0x40
#define VDSP_SRCR	0x44
#define VDSP_RELR	0x48

/* The buffer to mmap: 960x540, 24 bits */
#define VDSP_BUF_SIZE	PAGE_ALIGN(960 * 540 * 3)
#define VDSP_QUEUE_LEN	50

struct vdsp_user_request {
	u32 src;
	u32 dst;
	u32 info;	/* a pointer, not used */
};

#define VDSP_QUERY	_IOWR('v', 101, __u32)
#define VDSP_REQUEST	_IOWR('v', 102, __u32)

struct vdsp_request {
	struct list_head list;
	struct completion done;
	u32 src;
	u32 dst;
};

enum { MEM_DRAM1, MEM_DRAM0, MEM_IRAM, MEM_SRAM, MEM_COUNT };

struct vdsp {
	struct miscdevice misc;
	struct regmap *map;
	void *buf;
	dma_addr_t buf_dma;
	void __iomem *mem[MEM_COUNT];
	size_t mem_size[MEM_COUNT];
	struct mutex mutex;		/* power state and the memories */
	bool power;
	bool running;
	spinlock_t lock;		/* what follows */
	struct list_head queue;
	unsigned int queued;
	bool busy;
	struct vdsp_request *active;	/* NULL while busy: its process is gone */
	wait_queue_head_t idle;
};

static struct vdsp *file_vdsp(struct file *file)
{
	return container_of(file->private_data, struct vdsp, misc);
}

/* Called with the lock held */
static void vdsp_start_next(struct vdsp *v)
{
	struct vdsp_request *req = list_first_entry_or_null(&v->queue, struct vdsp_request, list);

	if (v->busy || !req)
		return;
	list_del_init(&req->list);
	v->queued--;
	v->busy = true;
	v->active = req;
	regmap_write(v->map, VDSP_SRCR, req->src);
	regmap_write(v->map, VDSP_RELR, req->dst);
	regmap_write(v->map, VDSP_LPCR, LPCR_NOTIFY);
}

static irqreturn_t vdsp_irq(int irq, void *data)
{
	struct vdsp *v = data;

	regmap_write(v->map, VDSP_INTR, 0);

	spin_lock(&v->lock);
	if (v->busy) {
		if (v->active)
			complete(&v->active->done);
		v->active = NULL;
		v->busy = false;
		vdsp_start_next(v);
	} else {
		dev_warn_ratelimited(v->misc.parent, "interrupt when no active requests\n");
	}
	spin_unlock(&v->lock);
	wake_up(&v->idle);
	return IRQ_HANDLED;
}

static int vdsp_request(struct vdsp *v, const struct vdsp_user_request *u)
{
	struct vdsp_request req = { .src = u->src, .dst = u->dst };
	int ret = 0;

	init_completion(&req.done);
	spin_lock_irq(&v->lock);
	if (v->queued >= VDSP_QUEUE_LEN) {
		ret = -ENOSPC;
	} else {
		list_add_tail(&req.list, &v->queue);
		v->queued++;
		vdsp_start_next(v);
	}
	spin_unlock_irq(&v->lock);
	if (ret)
		return ret;

	/* A DSP that does not answer must not leave a process that cannot be killed */
	ret = wait_for_completion_killable(&req.done);
	if (ret) {
		spin_lock_irq(&v->lock);
		if (v->active == &req) {
			v->active = NULL;
		} else if (!list_empty(&req.list)) {
			list_del(&req.list);
			v->queued--;
		}
		spin_unlock_irq(&v->lock);
	}
	return ret;
}

static long vdsp_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct vdsp *v = file_vdsp(file);
	struct vdsp_user_request u;

	switch (cmd) {
	case VDSP_QUERY:
		return wait_event_interruptible(v->idle, !READ_ONCE(v->busy));
	case VDSP_REQUEST:
		if (copy_from_user(&u, (void __user *)arg, sizeof(u)))
			return -EFAULT;
		return vdsp_request(v, &u);
	default:
		return -EINVAL;
	}
}

static int vdsp_mmap(struct file *file, struct vm_area_struct *vma)
{
	struct vdsp *v = file_vdsp(file);
	unsigned long pages = VDSP_BUF_SIZE >> PAGE_SHIFT;

	/* Offsets behind the buffer mean the buffer once more, as with Molchip's driver */
	if (vma->vm_pgoff >= pages)
		vma->vm_pgoff -= pages;
	return dma_mmap_wc(v->misc.parent, vma, v->buf, v->buf_dma, VDSP_BUF_SIZE);
}

static __poll_t vdsp_poll(struct file *file, poll_table *wait)
{
	poll_wait(file, &file_vdsp(file)->idle, wait);
	return EPOLLIN | EPOLLOUT;
}

static const struct file_operations vdsp_fops = {
	.owner = THIS_MODULE,
	.mmap = vdsp_mmap,
	.poll = vdsp_poll,
	.unlocked_ioctl = vdsp_ioctl,
	.llseek = default_llseek,
};

static ssize_t enable_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct vdsp *v = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", v->running);
}

static ssize_t enable_store(struct device *dev, struct device_attribute *attr,
			    const char *buf, size_t count)
{
	struct vdsp *v = dev_get_drvdata(dev);
	int on, ret = 0;

	if (sscanf(buf, "%1i", &on) != 1)
		return -EINVAL;

	mutex_lock(&v->mutex);
	if (on && !v->power) {
		dev_err(dev, "power the DSP on first\n");
		ret = -EINVAL;
	} else {
		ret = regmap_update_bits(v->map, VDSP_CORR, CORR_STALL, on ? 0 : CORR_STALL);
	}
	if (!ret)
		v->running = on;
	mutex_unlock(&v->mutex);
	return ret ?: count;
}
static DEVICE_ATTR_RW(enable);

static ssize_t poweron_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct vdsp *v = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", v->power);
}

static ssize_t poweron_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	struct vdsp *v = dev_get_drvdata(dev);
	int on, ret;

	if (sscanf(buf, "%1i", &on) != 1)
		return -EINVAL;

	mutex_lock(&v->mutex);
	if (on)
		ret = regmap_update_bits(v->map, VDSP_CTLR, CTLR_RESET, 0);
	else
		ret = regmap_set_bits(v->map, VDSP_CTLR, CTLR_RESET | BIT(3));
	if (!ret)
		v->power = on;
	mutex_unlock(&v->mutex);
	return ret ?: count;
}
static DEVICE_ATTR_RW(poweron);

static struct attribute *vdsp_attrs[] = {
	&dev_attr_enable.attr,
	&dev_attr_poweron.attr,
	NULL
};

static ssize_t vdsp_mem_read(struct file *file, struct kobject *kobj,
			     const struct bin_attribute *attr, char *buf, loff_t pos, size_t count)
{
	struct vdsp *v = dev_get_drvdata(kobj_to_dev(kobj));
	unsigned long m = (unsigned long)attr->private;

	if (pos >= v->mem_size[m])
		return 0;
	/* The instruction memory takes whole words only */
	if (m == MEM_IRAM && ((count | pos) & 3))
		return -EINVAL;
	count = min_t(size_t, count, v->mem_size[m] - pos);
	memcpy_fromio(buf, v->mem[m] + pos, count);
	return count;
}

static ssize_t vdsp_mem_write(struct file *file, struct kobject *kobj,
			      const struct bin_attribute *attr, char *buf, loff_t pos,
			      size_t count)
{
	struct vdsp *v = dev_get_drvdata(kobj_to_dev(kobj));
	unsigned long m = (unsigned long)attr->private;

	if (m == MEM_IRAM && ((count | pos) & 3))
		return -EINVAL;
	if (pos >= v->mem_size[m])
		return -EFBIG;
	count = min_t(size_t, count, v->mem_size[m] - pos);
	mutex_lock(&v->mutex);
	memcpy_toio(v->mem[m] + pos, buf, count);
	mutex_unlock(&v->mutex);
	return count;
}

#define VDSP_MEM(_name, _index)							\
static const struct bin_attribute vdsp_##_name = {				\
	.attr = { .name = #_name, .mode = 0644 },				\
	.private = (void *)_index,						\
	.read = vdsp_mem_read,							\
	.write = vdsp_mem_write,						\
}

VDSP_MEM(dram1, MEM_DRAM1);
VDSP_MEM(dram0, MEM_DRAM0);
VDSP_MEM(iram, MEM_IRAM);
VDSP_MEM(sram, MEM_SRAM);

static const struct bin_attribute *const vdsp_mems[] = {
	[MEM_DRAM1] = &vdsp_dram1,
	[MEM_DRAM0] = &vdsp_dram0,
	[MEM_IRAM] = &vdsp_iram,
	[MEM_SRAM] = &vdsp_sram,
	NULL
};

static const struct attribute_group vdsp_group = {
	.attrs = vdsp_attrs,
	.bin_attrs = vdsp_mems,
};

static const struct attribute_group *vdsp_groups[] = { &vdsp_group, NULL };

static const struct regmap_config vdsp_regmap = {
	.reg_bits = 32,
	.val_bits = 32,
	.reg_stride = 4,
};

static int vdsp_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct resource *res = NULL;
	struct vdsp *v;
	int i, irq, ret;

	v = devm_kzalloc(dev, sizeof(*v), GFP_KERNEL);
	if (!v)
		return -ENOMEM;
	platform_set_drvdata(pdev, v);
	mutex_init(&v->mutex);
	spin_lock_init(&v->lock);
	INIT_LIST_HEAD(&v->queue);
	init_waitqueue_head(&v->idle);

	/* The clock driver uses the same block of registers */
	v->map = syscon_regmap_lookup_by_phandle(dev->of_node, "mc,syscon");
	if (IS_ERR(v->map)) {
		void __iomem *base = devm_platform_ioremap_resource(pdev, 0);

		if (IS_ERR(base))
			return PTR_ERR(base);
		v->map = devm_regmap_init_mmio(dev, base, &vdsp_regmap);
		if (IS_ERR(v->map))
			return PTR_ERR(v->map);
	}

	for (i = 0; i < MEM_COUNT; i++) {
		const char *name = vdsp_mems[i]->attr.name;

		res = platform_get_resource_byname(pdev, IORESOURCE_MEM, name);
		v->mem[i] = devm_ioremap_resource(dev, res);
		if (IS_ERR(v->mem[i]))
			return dev_err_probe(dev, PTR_ERR(v->mem[i]), "no memory %s\n", name);
		v->mem_size[i] = resource_size(res);
	}

	v->buf = dmam_alloc_attrs(dev, VDSP_BUF_SIZE, &v->buf_dma, GFP_KERNEL,
				  DMA_ATTR_WRITE_COMBINE);
	if (!v->buf)
		return -ENOMEM;

	/* Held in reset and stalled; it starts at the beginning of sram, the last memory */
	ret = regmap_write(v->map, VDSP_RELR, v->buf_dma);
	ret = ret ?: regmap_write(v->map, VDSP_VECR, res->start);
	ret = ret ?: regmap_set_bits(v->map, VDSP_CORR, CORR_STALL | CORR_VECTOR);
	ret = ret ?: regmap_set_bits(v->map, VDSP_CTLR, CTLR_RESET | BIT(3));
	if (ret)
		return ret;

	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	ret = devm_request_irq(dev, irq, vdsp_irq, IRQF_SHARED, "mc_vdsp", v);
	if (ret)
		return ret;

	v->misc.minor = MISC_DYNAMIC_MINOR;
	v->misc.name = "mc_vdsp";
	v->misc.fops = &vdsp_fops;
	v->misc.parent = dev;
	return misc_register(&v->misc);
}

static void vdsp_remove(struct platform_device *pdev)
{
	struct vdsp *v = platform_get_drvdata(pdev);

	misc_deregister(&v->misc);
	/* Its buffer goes away: stop the DSP */
	regmap_set_bits(v->map, VDSP_CORR, CORR_STALL);
	regmap_set_bits(v->map, VDSP_CTLR, CTLR_RESET | BIT(3));
}

static const struct of_device_id vdsp_match[] = {
	{ .compatible = "mc,mc-vdsp" },
	{ }
};
MODULE_DEVICE_TABLE(of, vdsp_match);

static struct platform_driver vdsp_driver = {
	.driver = {
		.name = "mc_vdsp",
		.of_match_table = vdsp_match,
		.dev_groups = vdsp_groups,
		/* An open device would outlive an unbind through sysfs */
		.suppress_bind_attrs = true,
	},
	.probe = vdsp_probe,
	.remove = vdsp_remove,
};
module_platform_driver(vdsp_driver);

MODULE_DESCRIPTION("Molchip FY01 vision DSP");
MODULE_LICENSE("GPL");
