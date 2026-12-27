/*
 * linux/drivers/char/himedia.c
 *
 * Generic misc open routine by Johan Myreen
 *
 * Based on code from Linus
 *
 * Teemu Rantanen's Microsoft Busmouse support and Derrick Cole's
 *   changes incorporated into 0.97pl4
 *   by Peter Cervasio (pete%q106fm.uucp@wupost.wustl.edu) (08SEP92)
 *   See busmouse.c for particulars.
 *
 * Made things a lot mode modular - easy to compile in just one or two
 * of the misc drivers, as they are now completely independent. Linus.
 *
 * Support for loadable modules. 8-Sep-95 Philip Blundell <pjb27@cam.ac.uk>
 *
 * Fixed a failing symbol register to free the device registration
 *		Alan Cox <alan@lxorguk.ukuu.org.uk> 21-Jan-96
 *
 * Dynamic minors and /proc/mice by Alessandro Rubini. 26-Mar-96
 *
 * Renamed to misc and miscdevice to be more accurate. Alan Cox 26-Mar-96
 *
 * Handling of mouse minor numbers for kerneld:
 *  Idea by Jacques Gelinas <jack@solucorp.qc.ca>,
 *  adapted by Bjorn Ekwall <bj0rn@blox.se>
 *  corrected by Alan Cox <alan@lxorguk.ukuu.org.uk>
 *
 * Changes for kmod (from kerneld):
 *	Cyrus Durgin <cider@speakeasy.org>
 *
 * Added devfs support. Richard Gooch <rgooch@atnf.csiro.au>  10-Jan-1998
 * Changed for hisilicon-media devices by Liu Jiandong 10-Dec-2007
 */

#include <linux/module.h>
#include <linux/fs.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/major.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/stat.h>
#include <linux/init.h>
#include <linux/device.h>
#include <linux/tty.h>
#include <linux/kmod.h>

#include "base.h"

static LIST_HEAD(fymedia_list);
static DEFINE_MUTEX(fymedia_sem);

/*
 * Assigned numbers, used for dynamic minors
 */
#define DYNAMIC_MINORS 64 /* like dynamic majors */
static unsigned char fymedia_minors[DYNAMIC_MINORS / 8];

static void fymedia_put_minor(int minor)
{
	if (minor < DYNAMIC_MINORS)
		fymedia_minors[minor >> 3] &= ~(1 << (minor & 7));
}

static int fymedia_open(struct inode * inode, struct file * file)
{
	int minor = iminor(inode);
	struct fymedia_device *c;
	int err = -ENODEV;
	const struct file_operations *new_fops = NULL;
	
	mutex_lock(&fymedia_sem);
	
	list_for_each_entry(c, &fymedia_list, list) {
		if (c->minor == minor) {
			new_fops = fops_get(c->fops);		
			break;
		}
	}

	if (!new_fops) {
		mutex_unlock(&fymedia_sem);
		request_module("char-major-%d-%d", FYMEDIA_DEVICE_MAJOR, minor);
		mutex_lock(&fymedia_sem);

		list_for_each_entry(c, &fymedia_list, list) {
			if (c->minor == minor) {
				new_fops = fops_get(c->fops);
				break;
			}
		}
		
		if (!new_fops)
			goto fail;
	}

	replace_fops(file, new_fops);
	err = 0;
	if (file->f_op->open)
		err = file->f_op->open(inode, file);
fail:
	mutex_unlock(&fymedia_sem);
	return err;
}


static const struct file_operations fymedia_fops = {
	.owner		= THIS_MODULE,
	.open		= fymedia_open,
};

/**
 *	fymedia_register - register a fymedia device
 *	@fymedia: device structure
 *	
 *	Register a fymedia device with the kernel. If the minor
 *	number is set to %FYMEDIA_DYNAMIC_MINOR a minor number is assigned
 *	and placed in the minor field of the structure. For other cases
 *	the minor number requested is used.
 *
 *	The structure passed is linked into the kernel and may not be
 *	destroyed until it has been unregistered.
 *
 *	A zero is returned on success and a negative errno code for
 *	failure.
 */

int fymedia_register(struct fymedia_device *fymedia)
{
	struct fymedia_device  *ptmp;
    struct fymedia_driver  *pdrv;

	int err = 0;
	
	mutex_lock(&fymedia_sem);

	/*check if registered*/
	list_for_each_entry(ptmp, &fymedia_list, list) {
		if (ptmp->minor == fymedia->minor) {
			mutex_unlock(&fymedia_sem);
			return -EBUSY;
		}
	}

    /*check minor*/
	if (fymedia->minor == FYMEDIA_DYNAMIC_MINOR) {
		int i = DYNAMIC_MINORS;
		
		while (--i >= 0)
			if ( (fymedia_minors[i>>3] & (1 << (i&7))) == 0)
				break;
		if (i<0) {
			mutex_unlock(&fymedia_sem);
			return -EBUSY;
		}
		
		fymedia->minor = i;
	}

	if (fymedia->minor < DYNAMIC_MINORS)
		fymedia_minors[fymedia->minor >> 3] |= 1 << (fymedia->minor & 7);

    /*device register*/
    err = fymedia_device_register(fymedia);
    if (err < 0) {
        fymedia_put_minor(fymedia->minor);
		goto out;
    }


    /*driver register*/
	pdrv = fymedia_driver_register(
	    fymedia->devfs_name, fymedia->owner, fymedia->drvops);
	if (IS_ERR(pdrv)) {

        fymedia_device_unregister(fymedia);

		fymedia_put_minor(fymedia->minor);

		err = PTR_ERR(pdrv);
		goto out;
	}

	fymedia->driver = pdrv;
	
	/*
	 * Add it to the front, so that later devices can "override"
	 * earlier defaults
	 */
	list_add(&fymedia->list, &fymedia_list);

 out:
	mutex_unlock(&fymedia_sem);
	return err;
}
EXPORT_SYMBOL(fymedia_register);

/**
 *	fymedia_unregister - unregister a fymedia device
 *	@fymedia: device to unregister
 *
 *	Unregister a fymedia device that was previously
 *	successfully registered with fymedia_register(). Success
 *	is indicated by a zero return, a negative errno code
 *	indicates an error.
 */

int fymedia_unregister(struct fymedia_device * fymedia)
{
	struct fymedia_device  *ptmp,*_ptmp;

	if (list_empty(&fymedia->list))
		return -EINVAL;

	mutex_lock(&fymedia_sem);

	list_for_each_entry_safe(ptmp, _ptmp, &fymedia_list, list) {
	
	    /*if found, unregister device & driver*/
		if (ptmp->minor == fymedia->minor) {

            list_del(&fymedia->list);

        	fymedia_driver_unregister(fymedia->driver);

        	fymedia->driver = NULL;

            fymedia_device_unregister(fymedia);

        	fymedia_put_minor(fymedia->minor);

        	break;
		}
	}
    
	mutex_unlock(&fymedia_sem);
	
	return 0;
}
EXPORT_SYMBOL(fymedia_unregister);


static int __init fymedia_init(void)
{
	int ret;
	// 1
	ret = fymedia_bus_init();
	if(ret)
		goto err0;

	// 2
	ret = -EIO;

	if (register_chrdev(FYMEDIA_DEVICE_MAJOR, "fymedia", &fymedia_fops))
		goto err1;

	return 0;
	
	// 3
err1:
	fymedia_bus_exit();
err0:	
	return ret;
}


static void __exit fymedia_exit(void)
{
	unregister_chrdev(FYMEDIA_DEVICE_MAJOR, "fymedia");
	
	fymedia_bus_exit();
}

module_init(fymedia_init);
module_exit(fymedia_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Hisilicon");
MODULE_DESCRIPTION("Media device bus of Molchip's MPP");

