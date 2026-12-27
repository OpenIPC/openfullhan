// SPDX-License-Identifier: GPL-2.0
/*
 * /dev/bgmcv, which the SDK's libmpi opens before it starts a background model.
 *
 * Molchip's bgm_cv.ko drives a second block of picture operators, for the map
 * of moving parts that the encoder needs. Here bgm.ko makes that map itself.
 * Nothing in libmpi uses the calls of this device, so they are all refused.
 */
#include <linux/fs.h>
#include <linux/ioctl.h>
#include <linux/miscdevice.h>
#include <linux/module.h>

#define BGMCV_IOC_TYPE		0x51
#define BGMCV_ERR_NOT_SUPPORT	((int)0x803d8008)

static long bgmcv_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return _IOC_TYPE(cmd) == BGMCV_IOC_TYPE ? BGMCV_ERR_NOT_SUPPORT : -ENOTTY;
}

static const struct file_operations bgmcv_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = bgmcv_ioctl,
};

static struct miscdevice bgmcv_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "bgmcv",
	.fops = &bgmcv_fops,
};
module_misc_device(bgmcv_dev);

MODULE_DESCRIPTION("Molchip FY01 background model, the device of its second block");
MODULE_LICENSE("GPL");
