#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/kthread.h>
#include <linux/module.h>
#include <linux/clk.h>
#include <linux/interrupt.h>
#include <linux/iommu.h>
#include <linux/device.h>
#include <linux/miscdevice.h>
#include <linux/firmware.h>
#include <linux/kobject.h>
#include <linux/fs.h>
#include <linux/sysfs.h>
#include <linux/proc_fs.h>
#include <linux/debugfs.h>
#include <linux/seq_file.h>
#include <linux/cdev.h>
#include <linux/uaccess.h>
#include <linux/sched.h>
#include <linux/sizes.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#include <linux/of_platform.h>
#include <linux/of_reserved_mem.h>
#include <linux/types.h>
#include <linux/platform_device.h>
#include <linux/delay.h>

#include <linux/io.h>
#include <linux/string.h>

//#define printf printk
#define D_INF_ERR (1)
#define D_INF_INFO (2)
#define D_INF_DETAIL (3)
#define D_INF_DEBUG (4)
#define D_INF_LEVEL_MASK (0x0000000f)

#define D_INF_TRACE_MASK (0x00000010)

#if 0 /*serial*/
#define d_inf(level, fmt, arg...)					\
	do {								\
		pr_info("[viulld]:"fmt, ## arg);	\
	} while (0)

#endif
#if 1  /*dmesg.proc kmsg*/
#define d_inf(level, fmt, arg...)					\
	do {			\
            if((level&D_INF_LEVEL_MASK) == D_INF_ERR){ \
                 printk(KERN_DEBUG "[viulld]:viuerr"fmt, ##arg);\
            }else{\
                if((level&D_INF_LEVEL_MASK)<=D_INF_DETAIL)\
                    printk(KERN_DEBUG "[viulld]:"fmt, ##arg);\
            }\
	} while (0)
#endif
#if 0 /*trace*/
#define d_inf(level, fmt, arg...)					\
	do {			\
		if((level&D_INF_LEVEL_MASK) == D_INF_ERR){ \
			trace_printk("isperr:"fmt,## arg);\
			dev_printk(KERN_ERR, NULL, "viuerr:"fmt, ##arg);\
		}else{\
			trace_printk(fmt ,## arg);\
		}\
	} while (0)
#endif

