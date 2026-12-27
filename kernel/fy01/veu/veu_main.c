// SPDX-License-Identifier: GPL-2.0
/* The encoder's device, its place in the MPP, and the module */
#include <linux/miscdevice.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/slab.h>

#include "veu.h"
#include "video_frame.h"

#define VEU_IOC_BIND		_IOW('E', 0x26, u32)	/* the file to a channel */

u32 veu_max_chn = VEU_MAX_CHN;
module_param_named(maxchn, veu_max_chn, uint, 0444);
MODULE_PARM_DESC(maxchn, "channels, 1 to 64");

struct veu_file {
	struct veu_chn *c;	/* set once */
};

static u32 users;		/* under veu_mutex */

/* ---- /dev/hhe ---- */

static int veu_open(struct inode *inode, struct file *file)
{
	struct veu_file *vf = kzalloc(sizeof(*vf), GFP_KERNEL);
	int ret = 0;

	if (!vf)
		return -ENOMEM;
	mutex_lock(&veu_mutex);
	if (!users)
		ret = veu_hw_start();
	if (!ret)
		users++;
	mutex_unlock(&veu_mutex);
	if (ret) {
		kfree(vf);
		return ret;
	}
	file->private_data = vf;
	return nonseekable_open(inode, file);
}

/* A channel goes with the last file that is bound to it, all with the last file */
static int veu_release(struct inode *inode, struct file *file)
{
	struct veu_file *vf = file->private_data;

	mutex_lock(&veu_mutex);
	if (vf->c && !--vf->c->files)
		veu_chn_destroy(vf->c->id);
	if (!--users) {
		veu_chn_drop_all();
		veu_hw_stop();
	}
	mutex_unlock(&veu_mutex);
	kfree(vf);
	return 0;
}

static int veu_bind_file(struct veu_file *vf, u32 __user *arg)
{
	int ret = 0;
	u32 chn;

	if (get_user(chn, arg))
		return -EFAULT;
	if (chn >= veu_max_chn)
		return ERR_NOT_SUPPORT;		/* as Molchip's */
	mutex_lock(&veu_mutex);
	if (vf->c) {
		ret = ERR_NOT_SUPPORT;
	} else {
		veu_chns[chn].files++;
		WRITE_ONCE(vf->c, &veu_chns[chn]);
	}
	mutex_unlock(&veu_mutex);
	return ret;
}

static long veu_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct veu_file *vf = file->private_data;
	struct veu_chn *c = READ_ONCE(vf->c);
	long ret;

	if (cmd == VEU_IOC_BIND)
		return veu_bind_file(vf, (u32 __user *)arg);
	ret = veu_mem_ioctl(cmd, arg);
	if (ret != -ENOIOCTLCMD)
		return ret;
	if (!c)
		return ERR_NOT_SUPPORT;
	return veu_chn_ioctl(file, c->id, cmd, arg);
}

static __poll_t veu_poll(struct file *file, poll_table *wait)
{
	struct veu_file *vf = file->private_data;
	struct veu_chn *c = READ_ONCE(vf->c);
	__poll_t ret = 0;

	if (!c)
		return EPOLLERR;
	poll_wait(file, &c->wait, wait);
	spin_lock_bh(&c->lock);
	if (!c->created || !c->started)
		ret = EPOLLERR;
	else if (c->strm.cnt)
		ret = EPOLLIN | EPOLLRDNORM;
	spin_unlock_bh(&c->lock);
	return ret;
}

static const struct file_operations veu_fops = {
	.owner = THIS_MODULE,
	.open = veu_open,
	.release = veu_release,
	.unlocked_ioctl = veu_ioctl,
	.poll = veu_poll,
};

static struct miscdevice veu_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "hhe",
	.fops = &veu_fops,
};

/* ---- /dev/media_process ---- */

/*
 * Molchip has the stream buffers in a module of its own. libmpi opens its
 * device before it sets up the encoder's memory, and asks it for nothing.
 */
static long helper_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return (s32)0x80fe8008;		/* not supported */
}

static const struct file_operations helper_fops = {
	.owner = THIS_MODULE,
	.open = nonseekable_open,
	.unlocked_ioctl = helper_ioctl,
};

static struct miscdevice helper_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "media_process",
	.fops = &helper_fops,
};

/* ---- the background model ---- */

static DEFINE_MUTEX(bg_mutex);
static const struct veu_background *background;

int veu_register_background(const struct veu_background *bg)
{
	int ret = 0;

	if (!bg || !bg->get)
		return -EINVAL;
	mutex_lock(&bg_mutex);
	if (background)
		ret = -EBUSY;
	else
		background = bg;
	mutex_unlock(&bg_mutex);
	return ret;
}
EXPORT_SYMBOL_GPL(veu_register_background);

void veu_unregister_background(const struct veu_background *bg)
{
	mutex_lock(&bg_mutex);
	if (background == bg)
		background = NULL;
	mutex_unlock(&bg_mutex);
}
EXPORT_SYMBOL_GPL(veu_unregister_background);

bool veu_motion(u32 chn, u64 pts, u32 *moving, u32 *still)
{
	struct veu_background_info info = {};
	bool known = false;

	if (!READ_ONCE(background))
		return false;
	mutex_lock(&bg_mutex);
	if (background && !background->get(chn, pts, &info)) {
		*moving = info.moving;
		*still = info.still;
		known = true;
	}
	mutex_unlock(&bg_mutex);
	return known;
}

/* ---- binding ---- */

/* Nothing is sent; Molchip's gives its pictures to the background model so */
static void veu_get_format(u32 dev, u32 chn, u32 *type, void *format)
{
	*type = MPP_DATA_VPSS_FRAME;
}

static int veu_register_bind(void)
{
	const struct bind_sender_info sender = {
		.mod = FY_ID_VENC,
		.max_dev = 1,
		.max_chn = veu_max_chn,
		.get_format = veu_get_format,
	};
	const struct bind_receiver_info receiver = {
		.mod = FY_ID_VENC,
		.max_dev = 1,
		.max_chn = veu_max_chn,
		.send = veu_receive,
	};

	if (SYS_BIND_RegisterSender(&sender))
		return -EBUSY;
	if (SYS_BIND_RegisterReceiver(&receiver)) {
		SYS_BIND_UnRegisterSender(FY_ID_VENC);
		return -EBUSY;
	}
	return 0;
}

static void veu_unregister_bind(void)
{
	/* Returns when nobody is in veu_receive() any more */
	SYS_BIND_UnRegisterReceiver(FY_ID_VENC);
	SYS_BIND_UnRegisterSender(FY_ID_VENC);
}

/* ---- the driver ---- */

static int veu_probe(struct platform_device *pdev)
{
	int ret;

	ret = veu_hw_probe(pdev);
	if (ret)
		return ret;
	ret = veu_enc_start();
	if (ret)
		return ret;
	ret = veu_register_bind();
	if (ret)
		goto err_thread;
	ret = -ENOMEM;
	if (!proc_create_single("driver/hhe", 0444, NULL, veu_proc_show))
		goto err_bind;
	ret = misc_register(&helper_misc);
	if (ret)
		goto err_proc;
	ret = misc_register(&veu_misc);
	if (ret)
		goto err_helper;
	return 0;

err_helper:
	misc_deregister(&helper_misc);
err_proc:
	remove_proc_entry("driver/hhe", NULL);
err_bind:
	veu_unregister_bind();
err_thread:
	veu_enc_stop();
	return ret;
}

/* No file is open: they hold the module */
static void veu_remove(struct platform_device *pdev)
{
	misc_deregister(&veu_misc);
	misc_deregister(&helper_misc);
	remove_proc_entry("driver/hhe", NULL);
	veu_unregister_bind();
	veu_enc_stop();
}

static const struct of_device_id veu_match[] = {
	{ .compatible = "molchip,fy01-veu" },
	{ }
};
MODULE_DEVICE_TABLE(of, veu_match);

static struct platform_driver veu_driver = {
	.probe = veu_probe,
	.remove = veu_remove,
	.driver = {
		.name = "veu",
		.of_match_table = veu_match,
		/* There is one encoder, and its state is global */
		.suppress_bind_attrs = true,
	},
};

static int __init veu_init(void)
{
	int ret;

	if (veu_max_chn < 1 || veu_max_chn > VEU_MAX_CHN) {
		pr_err("veu: maxchn is %u, not 1 to %u\n", veu_max_chn, VEU_MAX_CHN);
		return -EINVAL;
	}
	veu_chn_setup();
	CMPI_RegisterLogModule(FY_ID_VENC, "venc", FY_LOG_ERR);
	ret = platform_driver_register(&veu_driver);
	if (ret)
		CMPI_UnRegisterLogModule(FY_ID_VENC);
	return ret;
}

static void __exit veu_exit(void)
{
	platform_driver_unregister(&veu_driver);
	CMPI_UnRegisterLogModule(FY_ID_VENC);
}

module_init(veu_init);
module_exit(veu_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("H.264 and H.265 encoder of Molchip FY01");
