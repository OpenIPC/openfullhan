// SPDX-License-Identifier: GPL-2.0
/* sys: see sys.h. /dev/sys, the media clock and /proc/umap/sys */
#include <linux/delay.h>
#include <linux/init.h>
#include <linux/math64.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/sched/clock.h>
#include <linux/uaccess.h>
#include <asm/cacheflush.h>

#include "sys_priv.h"
#include "media-mem.h"

#define CHIP_VERSION	0x10001
#define CHIP_ID		0x59473031	/* "YG01" */
#define CUSTOM_CODE	0x5947		/* "YG" */

enum { SYS_STATE_LOADED, SYS_STATE_UP, SYS_STATE_DOWN };

static u32 sys_state = SYS_STATE_LOADED;
static struct sys_conf sys_conf = { .align_width = 16 };
static bool sys_conf_set;
/* One ioctl at a time: they start and stop the whole MPP */
static DEFINE_MUTEX(sys_mutex);

/* ---- the media clock ---- */

static DEFINE_SPINLOCK(pts_lock);
static u64 pts_base, pts_local_base, pts_last;

static u64 sys_sched_clock(void)
{
	return sched_clock();
}

u64 SYS_GetTimeStamp(void)
{
	return div_u64(sched_clock(), 1000);
}
EXPORT_SYMBOL(SYS_GetTimeStamp);

/* Never goes back, except when it is set with init */
u64 SYS_GetSyncTimeStamp(void)
{
	unsigned long flags;
	u64 pts;

	spin_lock_irqsave(&pts_lock, flags);
	pts = SYS_GetTimeStamp() - pts_local_base + pts_base;
	if (pts_last && pts < pts_last)
		pts = pts_last + 10;
	pts_last = pts;
	spin_unlock_irqrestore(&pts_lock, flags);
	return pts;
}
EXPORT_SYMBOL(SYS_GetSyncTimeStamp);

static void sys_sync_timestamp(u64 base, u32 init)
{
	unsigned long flags;

	spin_lock_irqsave(&pts_lock, flags);
	pts_base = base;
	pts_local_base = SYS_GetTimeStamp();
	if (init)
		pts_last = 0;
	spin_unlock_irqrestore(&pts_lock, flags);
}

/* ---- configuration ---- */

int Sys_GetConfig(struct sys_conf *conf)
{
	if (!conf)
		return SYS_ERR(NULL_PTR);
	if (!sys_conf_set) {
		sys_err("not configured\n");
		return SYS_ERR(NOT_PERM);
	}
	*conf = sys_conf;
	return 0;
}
EXPORT_SYMBOL(Sys_GetConfig);

/* Also with the default alignment, before anyone configures one */
int SYS_GetStride(u32 width, u32 *stride)
{
	if (!stride)
		return FY_FAILURE;
	*stride = roundup(width, sys_conf.align_width);
	return 0;
}
EXPORT_SYMBOL(SYS_GetStride);

/* As Molchip's, only after an EXIT, which libmpi's users do first */
static int sys_set_config(const struct sys_conf *conf)
{
	if (sys_state != SYS_STATE_DOWN) {
		sys_err("busy\n");
		return SYS_ERR(NOT_PERM);
	}
	if (!conf->align_width || conf->align_width > 1024 || conf->align_width % 16) {
		sys_err("bad alignment %u\n", conf->align_width);
		return SYS_ERR(ILLEGAL_PARAM);
	}
	sys_conf = *conf;
	sys_conf_set = true;
	return 0;
}

static int sys_start(void)
{
	if (sys_state == SYS_STATE_UP)
		return 0;
	if (!sys_conf_set) {
		sys_err("not configured\n");
		return SYS_ERR(NOTREADY);
	}
	sys_sync_timestamp(SYS_GetTimeStamp(), 0);
	/* As Molchip's: up all the same, for what does work */
	if (CMPI_InitModules())
		pr_err("sys: not all MPP modules started\n");
	sys_state = SYS_STATE_UP;
	return 0;
}

static int sys_stop(void)
{
	int i;

	if (sys_state == SYS_STATE_DOWN)
		return 0;
	/* As Molchip's: the modules get this notice only in the first EXIT */
	if (sys_state == SYS_STATE_LOADED)
		CMPI_StopModules();
	for (i = 0; i < 10 && CMPI_QueryModules(); i++)
		msleep(50);
	/* What they still do after they say that they are free */
	if (i < 9)
		msleep(50);
	CMPI_ExitModules();
	sys_state = SYS_STATE_DOWN;
	return 0;
}

/* ---- cached mappings of media memory ---- */

/* For libmpi's FY_MPI_SYS_MmapCache; the uncached ones use /dev/mem */
static int sys_mmap(struct file *file, struct vm_area_struct *vma)
{
	unsigned long size = vma->vm_end - vma->vm_start, offset;
	fyl_mmb_t *mmb;

	if (vma->vm_pgoff > PHYS_PFN(U32_MAX))
		return -EINVAL;
	mmb = fyl_mmb_getby_phys_2(PFN_PHYS(vma->vm_pgoff), &offset);
	if (!mmb || size > PAGE_ALIGN(mmb->length) - offset)
		return -EPERM;
	return remap_pfn_range(vma, vma->vm_start, vma->vm_pgoff, size, vma->vm_page_prot);
}

static bool maps_to(struct vm_area_struct *vma, unsigned long virt, u32 phys)
{
	struct follow_pfnmap_args args = { .vma = vma, .address = virt };
	bool same;

	if (follow_pfnmap_start(&args))
		return false;
	same = args.pfn == PHYS_PFN(phys) && offset_in_page(virt) == offset_in_page(phys);
	follow_pfnmap_end(&args);
	return same;
}

struct sys_ioc_flush {
	u32 phys;
	u32 virt;
	u32 size;
};

static int sys_flush_cache(const struct sys_ioc_flush *f)
{
	struct mm_struct *mm = current->mm;
	struct vm_area_struct *vma;
	unsigned int ua_flags;
	int ret = SYS_ERR(ILLEGAL_PARAM);

	if (!f->size || f->virt % 4 || f->phys + f->size - 1 < f->phys)
		goto out;

	mmap_read_lock(mm);
	vma = vma_lookup(mm, f->virt);
	if (vma && (vma->vm_flags & VM_WRITE) && f->size <= vma->vm_end - f->virt &&
	    maps_to(vma, f->virt, f->phys) &&
	    maps_to(vma, f->virt + f->size - 1, f->phys + f->size - 1)) {
		ua_flags = uaccess_save_and_enable();
		__cpuc_flush_dcache_area((void *)f->virt, f->size);
		uaccess_restore(ua_flags);
		ret = 0;
	}
	mmap_read_unlock(mm);
out:
	if (ret)
		sys_err("cannot flush %#x mapped at %#x, %u bytes\n", f->phys, f->virt, f->size);
	return ret;
}

/* ---- /dev/sys ---- */

struct sys_ioc_bind {
	struct mpp_chn src;
	struct mpp_chn dest;
};
static_assert(sizeof(struct sys_ioc_bind) == 0x18);

struct sys_ioc_mem_conf {
	struct mpp_chn chn;
	char mmz[36];
};
static_assert(sizeof(struct sys_ioc_mem_conf) == 0x30);

#define SYS_IOC_INIT		_IO('Y', 0)
#define SYS_IOC_EXIT		_IO('Y', 1)
#define SYS_IOC_SET_CONF	_IOW('Y', 2, struct sys_conf)
#define SYS_IOC_GET_CONF	_IOR('Y', 3, struct sys_conf)
#define SYS_IOC_INIT_PTS	_IOW('Y', 4, u64)
#define SYS_IOC_SYNC_PTS	_IOW('Y', 5, u64)
#define SYS_IOC_GET_PTS		_IOR('Y', 6, u64)
#define SYS_IOC_BIND		_IOW('Y', 7, struct sys_ioc_bind)
#define SYS_IOC_UNBIND		_IOW('Y', 8, struct sys_ioc_bind)
#define SYS_IOC_GET_BIND	_IOWR('Y', 9, struct sys_ioc_bind)
#define SYS_IOC_SET_MEM_CONF	_IOW('Y', 10, struct sys_ioc_mem_conf)
#define SYS_IOC_GET_MEM_CONF	_IOWR('Y', 11, struct sys_ioc_mem_conf)
#define SYS_IOC_CUSTOM_CODE	_IOR('Y', 12, u32)
#define SYS_IOC_KERNEL_CONF	_IOR('Y', 14, u32[2])
#define SYS_IOC_CHIP_ID		_IOR('Y', 15, u32)
#define SYS_IOC_HEARTBEAT	_IO('Y', 16)
#define SYS_IOC_FLUSH_CACHE	_IOW('Y', 17, struct sys_ioc_flush)

#define ERR_SYS_NOHEARTBEAT	0x40

static int sys_do_ioctl(struct file *file, unsigned int cmd, void *karg)
{
	struct sys_ioc_mem_conf *mc = karg;
	struct sys_ioc_bind *b = karg;

	switch (cmd) {
	case SYS_IOC_INIT:
		return sys_start();
	case SYS_IOC_EXIT:
		return sys_stop();
	case SYS_IOC_SET_CONF:
		return sys_set_config(karg);
	case SYS_IOC_GET_CONF:
		return Sys_GetConfig(karg);
	case SYS_IOC_INIT_PTS:
	case SYS_IOC_SYNC_PTS:
		sys_sync_timestamp(*(u64 *)karg, cmd == SYS_IOC_INIT_PTS);
		return 0;
	case SYS_IOC_GET_PTS:
		*(u64 *)karg = SYS_GetSyncTimeStamp();
		return 0;
	case SYS_IOC_BIND:
		return SYS_Bind(&b->src, &b->dest);
	case SYS_IOC_UNBIND:
		return SYS_UnBind(&b->src, &b->dest);
	case SYS_IOC_GET_BIND:
		return SYS_GetBindbyDest(&b->dest, &b->src);
	case SYS_IOC_SET_MEM_CONF:
		mc->mmz[SYS_MMZ_NAME_LEN - 1] = 0;
		return sys_memconf_set(&mc->chn, mc->mmz);
	case SYS_IOC_GET_MEM_CONF:
		return SYS_GetMmzName(&mc->chn, mc->mmz);
	case SYS_IOC_CUSTOM_CODE:
		*(u32 *)karg = CUSTOM_CODE;
		return 0;
	case SYS_IOC_KERNEL_CONF:
		/* Nothing is reported here; the copy starts as zeros */
		return 0;
	case SYS_IOC_CHIP_ID:
		*(u32 *)karg = CHIP_ID;
		return 0;
	case SYS_IOC_HEARTBEAT:
		return FY_ERR(FY_ID_SYS, ERR_SYS_NOHEARTBEAT);
	case SYS_IOC_FLUSH_CACHE:
		return sys_flush_cache(karg);
	}
	return -ENOTTY;
}

static long sys_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	long ret;

	/* CMPI_UserCopy() would copy whatever size an unknown command names */
	if (_IOC_TYPE(cmd) != 'Y')
		return -ENOTTY;
	if (mutex_lock_interruptible(&sys_mutex))
		return -EINTR;
	ret = CMPI_UserCopy(file, cmd, arg, sys_do_ioctl);
	mutex_unlock(&sys_mutex);
	return ret;
}

static const struct file_operations sys_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= sys_ioctl,
	.mmap		= sys_mmap,
};

static struct miscdevice sys_device = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= "sys",
	.fops	= &sys_fops,
};

static int sys_show(struct seq_file *m, void *v)
{
	seq_puts(m, "\n[SYS] Version:[openfullhan]\n\n");
	seq_printf(m, "System State: %u (0: uninitialized; 1: initialized; 2: exited)\n",
		   sys_state);
	seq_printf(m, "System Align: %u\n", sys_conf.align_width);
	seq_printf(m, "System Pts: %llu.\n", SYS_GetTimeStamp());
	sys_bind_show(m);
	return 0;
}

/* ---- the module ---- */

static u32 sys_get_chip_version(void)
{
	return CHIP_VERSION;
}

static int sys_get_full_chip_id(u32 *id)
{
	*id = CHIP_VERSION;
	return 0;
}

static int sys_get_mem_index(u32 phys, u32 *index)
{
	return 0;
}

static int sys_get_mem_ddr(const struct mpp_chn *chn, struct sys_ddr_name *ddr)
{
	ddr->cnt = 0;
	if (Sys_GetChanMMzName(chn, &ddr->name))
		return FY_FAILURE;
	ddr->cnt = 1;
	return 0;
}

static struct sys_export_funcs sys_funcs = {
	.GetTimeStamp		= SYS_GetTimeStamp,
	.SyncTimeStamp		= sys_sync_timestamp,
	.GetChipVersion		= sys_get_chip_version,
	.GetStride		= SYS_GetStride,
	.RegisterSender		= SYS_BIND_RegisterSender,
	.UnRegisterSender	= SYS_BIND_UnRegisterSender,
	.RegisterReceiver	= SYS_BIND_RegisterReceiver,
	.UnRegisterReceiver	= SYS_BIND_UnRegisterReceiver,
	.SendData		= SYS_BIND_SendData,
	.GetBindbySrc		= SYS_GetBindbySrc,
	.GetBindbyDest		= SYS_GetBindbyDest,
	.GetMmzName		= SYS_GetMmzName,
	.GetChanMmzName		= Sys_GetChanMMzName,
	.GetMemIndex		= sys_get_mem_index,
	.GetMemDdr		= sys_get_mem_ddr,
	.GetSchedClock		= sys_sched_clock,
	.GetFullChipId		= sys_get_full_chip_id,
};

static int sys_mod_init(void *data)
{
	return 0;
}

static void sys_mod_exit(void)
{
	sys_bind_reset();
}

static void sys_mod_query(enum mod_state *state)
{
	*state = MOD_STATE_FREE;
}

static u32 sys_mod_ver(void)
{
	return FY_VERSION_MAGIC;
}

static struct umap_module sys_module = {
	.owner		= THIS_MODULE,
	.name		= "sys",
	.id		= FY_ID_SYS,
	.init		= sys_mod_init,
	.exit		= sys_mod_exit,
	.query_state	= sys_mod_query,
	.ver_checker	= sys_mod_ver,
	.export_funcs	= &sys_funcs,
};

static int __init sys_init(void)
{
	int ret;

	ret = sys_memconf_init();
	if (ret)
		return ret;
	if (CMPI_RegisterModule(&sys_module)) {
		ret = -EBUSY;
		goto err_mem;
	}
	if (!CMPI_CreateProc("sys", sys_show, NULL)) {
		ret = -ENOMEM;
		goto err_mod;
	}
	ret = misc_register(&sys_device);
	if (ret)
		goto err_proc;
	return 0;

err_proc:
	CMPI_RemoveProc("sys");
err_mod:
	CMPI_UnRegisterModule(FY_ID_SYS);
err_mem:
	sys_memconf_exit();
	return ret;
}

static void __exit sys_exit(void)
{
	misc_deregister(&sys_device);
	CMPI_RemoveProc("sys");
	CMPI_UnRegisterModule(FY_ID_SYS);
	sys_bind_free();
	sys_memconf_exit();
}

module_init(sys_init);
module_exit(sys_exit);
MODULE_DESCRIPTION("Molchip FY01 MPP system: start and stop, binding, media clock");
MODULE_LICENSE("GPL");
