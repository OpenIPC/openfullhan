#ifndef _VOU_OSAL_
#define _VOU_OSAL_

#define REGBUF

#if defined(__KERNEL__)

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
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/random.h>
#include <linux/semaphore.h>

uint64_t get_timestamp(void);

#define printk_none(...)

#define printk_debug(fmt, ...)                                          \
    do {                                                                \
        printk(KERN_DEBUG "vou:"fmt, ##__VA_ARGS__);                    \
    } while(0)

#define printk_notice(fmt, ...)                                         \
    do {                                                                \
        printk(KERN_NOTICE "vou:"fmt, ##__VA_ARGS__);                   \
    } while(0)

#define printk_err(fmt, ...)                                            \
    do {                                                                \
        printk(KERN_ERR "vou:"fmt, ##__VA_ARGS__);                      \
    } while(0)

#define printf(...)

#define REG_TOP_APB_REG_BASE                     0X28000000
#define REG_TOP_CLK_CFG_BASE                     0X28100000
#define REG_ANALOG_BASE                          0X28500000
#define REG_VIO_APB_REG_BASE                     0X34000000
#define REG_VOU_BASE                             0X34100000
#define REG_HDMI_BASE                            0X34200000
#define REG_CVBS_BASE                            0X34E00000
#define REG_VOU_QOS_BASE                         0X2C100B00

#elif defined(X86_PC)

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>

#define get_timestamp() 0
#define jiffies 0
#define msecs_to_jiffies(a) 0
#define time_after(a,b) 0

#define __iomem
#define BIT(__n)       (1<<(__n))

#define ARRAY_SIZE(v) (sizeof(v)/sizeof((v)[0]))

#define msleep(a) usleep(a*1000)
#define get_random_u32 random

#define INT_VOU_DHD_NUM 109
#define INT_VOU_DSD_NUM 110

#define REG_TOP_APB_REG_BASE                     0X28000000
#define REG_TOP_CLK_CFG_BASE                     0X28100000
#define REG_ANALOG_BASE                          0X28500000
#define REG_VIO_APB_REG_BASE                     0X34000000
#define REG_VOU_BASE                             0X34100000
#define REG_HDMI_BASE                            0X34200000
#define REG_CVBS_BASE                            0X34E00000

#include <pthread.h>

#define offsetof(TYPE, MEMBER)	((size_t)&((TYPE *)0)->MEMBER)

#define container_of(ptr, type, member) ({			\
	const typeof( ((type *)0)->member ) *__mptr = (ptr);	\
	(type *)( (char *)__mptr - offsetof(type,member) );})

struct work_struct;

typedef void (*work_func_t)(struct work_struct *work);

struct work_struct {
	pthread_t tid;
	pthread_mutex_t mutex;
	pthread_cond_t  cond;
	work_func_t func;
	bool run;
};

void _init_work(struct work_struct *work, work_func_t func, char *name);
#define INIT_WORK(work, func) _init_work(work, func, #func)
bool schedule_work(struct work_struct *work);

struct mutex {
	pthread_mutex_t native;
};

struct semaphore {
	pthread_mutex_t native;
};

typedef struct {
	pthread_mutex_t native;
} spinlock_t;

int mutex_init(struct mutex *lock);
int mutex_destroy(struct mutex *lock);
int mutex_lock(struct mutex *lock);
int mutex_unlock(struct mutex *lock);
#define mutex_is_locked(m) true

void sema_init(struct semaphore *sem, int val);
#define down_timeout(sem, timeout) down(sem)
int down(struct semaphore *sem);
void up(struct semaphore *sem);

int spin_lock_init(spinlock_t *lock);
int spin_lock_bh(spinlock_t *lock);
int spin_unlock_bh(spinlock_t *lock);

#define printk printf
#define printk_debug printf
#define printk_notice printf
#define printk_err printf
#define printk_none printf

#elif defined(MINICODE)

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>

#define get_timestamp() 0
#define jiffies 0
#define msecs_to_jiffies(a) 0
#define time_after(a,b) 0

#define __iomem
#define BIT(__n)       (1<<(__n))

#define ARRAY_SIZE(v) (sizeof(v)/sizeof((v)[0]))

#define msleep
uint32_t get_random_u32(void);

#include "mmap.h"

#define offsetof(TYPE, MEMBER)	((size_t)&((TYPE *)0)->MEMBER)

#define container_of(ptr, type, member) ({			\
	const typeof( ((type *)0)->member ) *__mptr = (ptr);	\
	(type *)( (char *)__mptr - offsetof(type,member) );})

struct work_struct {};
typedef void (*work_func_t)(struct work_struct *work);

#define _init_work
#define INIT_WORK
#define schedule_work

struct mutex {};
struct semaphore {};
typedef struct {} spinlock_t;

#define mutex_init
#define mutex_destroy
#define mutex_lock
#define mutex_unlock
#define mutex_is_locked(m) true

#define sema_init
#define down_timeout
#define down
#define up

#define spin_lock_init
#define spin_lock_bh
#define spin_unlock_bh

#define printk printf
#define printk_debug printf
#define printk_notice printf
#define printk_err printf
#define printk_none(...)
#define sprintf(...)
#endif

#define dump_layer_level(level, context, devId, layerId, fmt, ...)                                                   \
	do {                                                                                            \
		level("[%d]{%d}"fmt",4b=0x%x/0x%x/0x%x/%s,5p=%s/%s/%s/%s/%s!\n",                       \
				devId, layerId, ##__VA_ARGS__,                                          \
				context->layer[devId][layerId].updated,                                 \
				context->layer[devId][layerId].loaded,                                  \
				context->layer[devId][layerId].locked,                                  \
				context->layer[devId][layerId].eb ? "eb" : "-",                         \
				context->regsets[devId][layerId].initialized ? "on" : "off",            \
				context->regsets[devId][layerId].pending_wait_shadow ? "wait" : "-",    \
				!context->regsets[devId][layerId].pending_wait_shadow ? "-" :           \
				(context->regsets[devId][layerId].wait_shadow_layer_eb ? "on" : "off"), \
				context->regsets[devId][layerId].pending_shadow_update ? "update" : "-",\
				context->regsets[devId][layerId].pending_switch_off ? "close" : "-");   \
	} while(0)

#define dump_layer_e(context, devId, layerId, fmt, ...) do { dump_layer_level(printe, context, devId, layerId, fmt, ##__VA_ARGS__); } while (0)
#define dump_layer_m(context, devId, layerId, fmt, ...) do { dump_layer_level(printm, context, devId, layerId, fmt, ##__VA_ARGS__); } while (0)
#define dump_layer_d(context, devId, layerId, fmt, ...) do { dump_layer_level(printd, context, devId, layerId, fmt, ##__VA_ARGS__); } while (0)

#define ASSERT_DUMP_LAYER(qualif, context, devId, layerId)                                \
	if ( !(qualif) ) {                                                                \
		dump_layer_e(context, devId, layerId, "%s(), %s:%d, assertion failed: '%s'",\
				__FUNCTION__, __FILE__, __LINE__, #qualif );              \
		ASSERT(0);                                                                \
	}

#define printx printk_err
#define printe printk_debug
#define printm printk_debug
#define printd printk_none
#define IN_D do { printd("%s.s\n", __FUNCTION__); } while(0)
#define OUT_D do { printd("%s.e\n", __FUNCTION__); } while(0)

#define ALIGN_TO(x, align) ( (((unsigned int)(x)) + (align) - 1) & (~((align) - 1)) )
#define ALIGN_DOWN_TO(x, align) ( ((unsigned int)(x)) & (~((align) - 1)) )

#ifndef ZERO_FILL_STRUCT
#define ZERO_FILL_STRUCT(v)                                    \
    do {                                                        \
        (void)memset(&(v), 0, sizeof(v));                         \
    } while (0)
#endif /* ZERO_FILL_STRUCT */

#ifndef MEMCPY_STRUCT
#define MEMCPY_STRUCT(to,from)                                    \
    do {                                                        \
        (void)memcpy(&(to), &(from), sizeof(from));                 \
    } while (0)
#endif /* MEMCPY_STRUCT */

#ifndef FREE_POINTER
#define FREE_POINTER(pointer)                                   \
    do {                                                        \
        if (pointer) {                                          \
            free(pointer);                                      \
            pointer = NULL;                                     \
        }                                                       \
    } while (0)
#endif /* FREE_POINTER */


#ifndef ZERO_FILL_POINTER
#define ZERO_FILL_POINTER(v)                                    \
    do {                                                        \
        (void)memset(v, 0, sizeof(*v));                         \
    } while (0)
#endif /* ZERO_FILL_POINTER */


#ifndef MALLOC_POINTER
#define MALLOC_POINTER(v)                                       \
    do {                                                        \
        v = (typeof(v))malloc(sizeof(*v));                      \
    } while (0)
#endif /* MALLOC_POINTER */

#ifndef ASSERT
#define ASSERT(qualif)                                                                          \
    if ( !(qualif) ) {                                                                          \
        printe("%s(), %s:%d, assertion failed: '%s', abort\n", __FUNCTION__, __FILE__, __LINE__, #qualif ); \
        WARN_ON_ONCE(1);                                                                        \
    }
#endif /* ASSERT */

#define CLIP(_x, _min, _max) ((_x) > (_max) ? (_max) : ((_x) < (_min) ? (_min) : (_x)))

#define ABORT(failMsg, ...)                                                                 \
    do {                                                                                        \
        printe("%s(), %s:%d, \"" failMsg "\", abort!\n", __FUNCTION__, __FILE__, __LINE__, ##__VA_ARGS__); \
        WARN_ON_ONCE(1);                                                                        \
    } while(0)

typedef struct {
	void __iomem *topapb;
	void __iomem *topclk;
	void __iomem *analog;
	void __iomem *base;
	void __iomem *vioapb;
	void __iomem *cvbs;
	void __iomem *hdmi;
	void __iomem *qos;
	int irq_dhd;
	int irq_dsd;
} vou_reg_base_t;

typedef struct {
	uint8_t addr;
	uint8_t value;
} i2c_reg_t;

void vou_i2c_write(uint8_t dev_addr, i2c_reg_t *i2c_regs_p, size_t cnt);

uint32_t topapb_read_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset);
void topapb_write_register_bit(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset, uint32_t value, uint32_t start, uint32_t bit);
uint32_t topclk_read_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset);
void topclk_write_register_bit(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset, uint32_t value, uint32_t start, uint32_t bit);
uint32_t analog_read_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset);
void analog_write_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset, uint32_t value);
uint32_t vou_read_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset);
void vou_write_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset, uint32_t value);
uint32_t cvbs_read_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset);
void cvbs_write_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset, uint32_t value);
uint32_t apb_read_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset);
void apb_write_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset, uint32_t value);
uint8_t hdmi_read_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset);
void hdmi_write_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset, uint8_t value);
uint32_t qos_read_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset);

#endif
