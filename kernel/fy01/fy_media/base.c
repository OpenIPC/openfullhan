#include <linux/module.h>
#include <linux/init.h>
#include <linux/dma-mapping.h>
#include <linux/err.h>
#include <linux/slab.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/major.h>
#include <linux/stat.h>
#include <linux/init.h>
#include <linux/kmod.h>


#include "base.h"

/*****************************************************************************/
/**** fymedia bus  ****/
/*****************************************************************************/

static void fymedia_bus_release(struct device *dev)
{
}

static struct device fymedia_bus = {
	.init_name	= "fymedia",
	.release    = fymedia_bus_release
};

/*sysfs modalias store/show*/
static ssize_t modalias_show(struct device *dev, struct device_attribute *a,
							char *buf)
{
	struct fymedia_device *pdev = to_fymedia_device(dev);

	return sysfs_emit(buf, "fymedia:%s\n", pdev->devfs_name);
}
static DEVICE_ATTR_RO(modalias);

static struct attribute *fymedia_dev_attrs[] = {
	&dev_attr_modalias.attr,
	NULL
};
ATTRIBUTE_GROUPS(fymedia_dev);


/*bus match & uevent*/
static int fymedia_match(struct device *dev, const struct device_driver *drv)
{
	struct fymedia_device *pdev = to_fymedia_device(dev);
	return (strncmp(pdev->devfs_name, drv->name, sizeof(pdev->devfs_name)) == 0);
}


static int fymedia_uevent(const struct device *dev, struct kobj_uevent_env *env)
{
	const struct fymedia_device *pdev = container_of_const(dev, struct fymedia_device, device);

	return add_uevent_var(env, "MODALIAS=fymedia:%s", pdev->devfs_name);
}

/*****************************************************************************/
//pm methods
static int fymedia_pm_prepare(struct device *dev)
{
    struct fymedia_device *pdev = to_fymedia_device(dev);
    struct fymedia_driver *pdrv = to_fymedia_driver(dev->driver);
    
    if (!pdrv->ops || !pdrv->ops->pm_prepare)
    {
        return 0;
    }
    
    return pdrv->ops->pm_prepare(pdev);
}


static void fymedia_pm_complete(struct device *dev)
{
    struct fymedia_device *pdev = to_fymedia_device(dev);
    struct fymedia_driver *pdrv = to_fymedia_driver(dev->driver);
    
    if (!pdrv->ops || !pdrv->ops->pm_complete)
    {
        return ;
    }
    
    pdrv->ops->pm_complete(pdev);
}

static int fymedia_pm_suspend(struct device *dev)
{
    struct fymedia_device *pdev = to_fymedia_device(dev);
    struct fymedia_driver *pdrv = to_fymedia_driver(dev->driver);

    if (!pdrv->ops || !pdrv->ops->pm_suspend)
    {
        return 0;
    }
    
    return pdrv->ops->pm_suspend(pdev);
}


static int fymedia_pm_resume(struct device *dev)
{
    struct fymedia_device *pdev = to_fymedia_device(dev);
    struct fymedia_driver *pdrv = to_fymedia_driver(dev->driver);
    
    if (!pdrv->ops || !pdrv->ops->pm_resume)
    {
        return 0;
    }
    
    return pdrv->ops->pm_resume(pdev);
}


static int fymedia_pm_freeze(struct device *dev)
{
    struct fymedia_device *pdev = to_fymedia_device(dev);
    struct fymedia_driver *pdrv = to_fymedia_driver(dev->driver);
    
    if (!pdrv->ops || !pdrv->ops->pm_freeze)
    {
        return 0;
    }
    
    return pdrv->ops->pm_freeze(pdev);
}


static int fymedia_pm_thaw(struct device *dev)
{
    struct fymedia_device *pdev = to_fymedia_device(dev);
    struct fymedia_driver *pdrv = to_fymedia_driver(dev->driver);
    
    if (!pdrv->ops || !pdrv->ops->pm_thaw)
    {
        return 0;
    }
    
    return pdrv->ops->pm_thaw(pdev);
}


static int fymedia_pm_poweroff(struct device *dev)
{
    struct fymedia_device *pdev = to_fymedia_device(dev);
    struct fymedia_driver *pdrv = to_fymedia_driver(dev->driver);
    
    if (!pdrv->ops || !pdrv->ops->pm_poweroff)
    {
        return 0;
    }
    
    return pdrv->ops->pm_poweroff(pdev);
}


static int fymedia_pm_restore(struct device *dev)
{
    struct fymedia_device *pdev = to_fymedia_device(dev);
    struct fymedia_driver *pdrv = to_fymedia_driver(dev->driver);
    
    if (!pdrv->ops || !pdrv->ops->pm_restore)
    {
        return 0;
    }
    
    return pdrv->ops->pm_restore(pdev);
}
static int fymedia_pm_suspend_noirq(struct device *dev)
{
    struct fymedia_device *pdev = to_fymedia_device(dev);
    struct fymedia_driver *pdrv = to_fymedia_driver(dev->driver);
    
    if (!pdrv->ops || !pdrv->ops->pm_suspend_noirq)
    {
        return 0;
    }
    
    return pdrv->ops->pm_suspend_noirq(pdev);
}

static int fymedia_pm_resume_noirq(struct device *dev)
{
    struct fymedia_device *pdev = to_fymedia_device(dev);
    struct fymedia_driver *pdrv = to_fymedia_driver(dev->driver);
    
    if (!pdrv->ops || !pdrv->ops->pm_resume_noirq)
    {
        return 0;
    }
    
    return pdrv->ops->pm_resume_noirq(pdev);
}


static int fymedia_pm_freeze_noirq(struct device *dev)
{
    struct fymedia_device *pdev = to_fymedia_device(dev);
    struct fymedia_driver *pdrv = to_fymedia_driver(dev->driver);
    
    if (!pdrv->ops || !pdrv->ops->pm_freeze_noirq)
    {
        return 0;
    }
    
    return pdrv->ops->pm_freeze_noirq(pdev);
}

static int fymedia_pm_thaw_noirq(struct device *dev)
{
    struct fymedia_device *pdev = to_fymedia_device(dev);
    struct fymedia_driver *pdrv = to_fymedia_driver(dev->driver);
    
    if (!pdrv->ops || !pdrv->ops->pm_thaw_noirq)
    {
        return 0;
    }
    
    return pdrv->ops->pm_thaw_noirq(pdev);
}


static int fymedia_pm_poweroff_noirq(struct device *dev)
{
    struct fymedia_device *pdev = to_fymedia_device(dev);
    struct fymedia_driver *pdrv = to_fymedia_driver(dev->driver);
    
    if (!pdrv->ops || !pdrv->ops->pm_poweroff_noirq)
    {
        return 0;
    }
    
    return pdrv->ops->pm_poweroff_noirq(pdev);
}


static int fymedia_pm_restore_noirq(struct device *dev)
{
    struct fymedia_device *pdev = to_fymedia_device(dev);
    struct fymedia_driver *pdrv = to_fymedia_driver(dev->driver);
    
    if (!pdrv->ops || !pdrv->ops->pm_restore_noirq)
    {
        return 0;
    }
    
    return pdrv->ops->pm_restore_noirq(pdev);
}


static const struct dev_pm_ops fymedia_bus_pm_ops = {
	.prepare        = fymedia_pm_prepare,
	.complete       = fymedia_pm_complete,
	
	//with irq
	.suspend        = fymedia_pm_suspend,
	.resume         = fymedia_pm_resume,
	
	.freeze         = fymedia_pm_freeze,
	.thaw           = fymedia_pm_thaw,
	.poweroff       = fymedia_pm_poweroff,
	.restore        = fymedia_pm_restore,
	
	//with noirq
	.suspend_noirq  = fymedia_pm_suspend_noirq,
	.resume_noirq   = fymedia_pm_resume_noirq,
	.freeze_noirq   = fymedia_pm_freeze_noirq,
	.thaw_noirq     = fymedia_pm_thaw_noirq,
	.poweroff_noirq = fymedia_pm_poweroff_noirq,
	.restore_noirq  = fymedia_pm_restore_noirq,
};


static const struct bus_type fymedia_bus_type = {
	.name		= "fymedia",
	.dev_groups	= fymedia_dev_groups,
	.match		= fymedia_match,
	.uevent		= fymedia_uevent,
	.pm		    = &fymedia_bus_pm_ops,
};


int fymedia_bus_init(void)
{
	int ret;
	ret = device_register(&fymedia_bus);
	if (ret) {
		put_device(&fymedia_bus);
		return ret;
	}

	ret = bus_register(&fymedia_bus_type);
	if (ret) 
		goto error;

	return 0;
error:
	
	device_unregister(&fymedia_bus);
	return ret;
}


void fymedia_bus_exit(void)
{
	bus_unregister(&fymedia_bus_type);
	device_unregister(&fymedia_bus);
}

/* the driver that registered it owns the structure */
static void fymedia_device_release(struct device *dev)
{
}

int fymedia_device_register(struct fymedia_device *pdev)
{
	int ret;

	/* a driver may register the same structure again */
	memset(&pdev->device, 0, sizeof(pdev->device));
	ret = dev_set_name(&pdev->device, "%s", pdev->devfs_name);
	if (ret)
		return ret;

    pdev->device.devt    = MKDEV(FYMEDIA_DEVICE_MAJOR, pdev->minor);
	pdev->device.release = fymedia_device_release;
	pdev->device.bus     = &fymedia_bus_type;
	
	ret = device_register(&pdev->device);
	if (ret)
		put_device(&pdev->device);
	return ret;
}


void fymedia_device_unregister(struct fymedia_device *pdev)
{
	device_unregister(&pdev->device);
}


struct fymedia_driver *fymedia_driver_register(const char *name,
        struct module *owner,  struct fymedia_ops *ops)
{
	int ret;
	struct fymedia_driver *pdrv;
    
	if( (name == NULL)||(owner == NULL) /*||(ops == NULL)*/)
		return ERR_PTR(-EINVAL);

	pdrv = kzalloc(sizeof(struct fymedia_driver) + strlen(name) + 1, GFP_KERNEL);
	if (!pdrv) 
        return ERR_PTR(-ENOMEM);
	
	/*init driver object*/
	strcpy(pdrv->name, name);
	
	pdrv->ops  = ops;

	pdrv->driver.name  = pdrv->name;
	pdrv->driver.owner = owner;
	pdrv->driver.bus   = &fymedia_bus_type;

	ret = driver_register(&pdrv->driver);
	if(ret){
		kfree(pdrv);
		return ERR_PTR(ret);
	}

	return pdrv;
}

void fymedia_driver_unregister(struct fymedia_driver *pdrv)
{
    if (pdrv) {
	    driver_unregister(&pdrv->driver);
	    kfree(pdrv);
	}
}

//end!
/*****************************************************************************/

