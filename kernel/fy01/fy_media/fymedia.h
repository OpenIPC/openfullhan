#ifndef _LINUX_FYMEDIA_DEVICE_H_
#define _LINUX_FYMEDIA_DEVICE_H_

#include <linux/module.h>
#include <linux/major.h>
#include <linux/device.h>

#define FYMEDIA_DEVICE_MAJOR  218
#define FYMEDIA_DYNAMIC_MINOR 255

struct fymedia_device;

struct fymedia_ops {
    //pm methos
    int (*pm_prepare)(struct fymedia_device *);
    void (*pm_complete)(struct fymedia_device *);
    
    int (*pm_suspend)(struct fymedia_device *);
    int (*pm_resume)(struct fymedia_device *);
    
    int (*pm_freeze)(struct fymedia_device *);
    int (*pm_thaw)(struct fymedia_device *);
    int (*pm_poweroff)(struct fymedia_device *);
    int (*pm_restore)(struct fymedia_device *);

    int (*pm_suspend_late)(struct fymedia_device *);
    int (*pm_resume_early)(struct fymedia_device *);
    int (*pm_freeze_late)(struct fymedia_device *);
    int (*pm_thaw_early)(struct fymedia_device *);
    int (*pm_poweroff_late)(struct fymedia_device *);
    int (*pm_restore_early)(struct fymedia_device *);

    int (*pm_suspend_noirq)(struct fymedia_device *);
    int (*pm_resume_noirq)(struct fymedia_device *);

    int (*pm_freeze_noirq)(struct fymedia_device *);
    int (*pm_thaw_noirq)(struct fymedia_device *);
    int (*pm_poweroff_noirq)(struct fymedia_device *);
    int (*pm_restore_noirq)(struct fymedia_device *);
};

struct fymedia_driver{
    struct device_driver driver;
    struct fymedia_ops *ops;
	char name[];
};

#define to_fymedia_driver(drv)	\
    container_of((drv), struct fymedia_driver, driver)

struct fymedia_device  {
	struct list_head list;

#define MAX_LEN 32	
    char devfs_name[MAX_LEN];
    
	int minor;

    struct device device;

	struct module *owner;

	const struct file_operations *fops;
	
	struct fymedia_ops *drvops;

    /*for internal use*/
	struct fymedia_driver *driver;
};


#define to_fymedia_device(dev) \
    container_of((dev), struct fymedia_device, device)

int fymedia_register(struct fymedia_device *pdev);

int fymedia_unregister(struct fymedia_device *pdev);

#define MODULE_ALIAS_FYMEDIA(minor) \
	MODULE_ALIAS("fymedia-char-major-" __stringify(FYMEDIA_DEVICE_MAJOR) \
	"-" __stringify(minor))

#endif /*_LINUX_FYMEDIA_DEVICE_H_*/
