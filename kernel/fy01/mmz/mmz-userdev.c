/* userdev.c
*
* Copyright (c) 2006 Hisilicon Co., Ltd. 
*
* This program is free software; you can redistribute it and/or modify
* it under the terms of the GNU General Public License as published by
* the Free Software Foundation; either version 2 of the License, or
* (at your option) any later version.
*
* This program is distributed in the hope that it will be useful,
* but WITHOUT ANY WARRANTY; without even the implied warranty of
* MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
* GNU General Public License for more details.
*
* You should have received a copy of the GNU General Public License
* along with this program; if not, write to the Free Software
* Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307  USA
*
*/

#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/mman.h>
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/semaphore.h>
#include <linux/slab.h>
#include <linux/smp.h>
#include <linux/uaccess.h>
#include <asm/cacheflush.h>

#include "media-mem.h"
#include "mmz-userdev.h"

#define error(s...) do{ printk(KERN_ERR "mmz_userdev:%s: ", __FUNCTION__); printk(s); }while(0)
#define warning(s...) do{ printk(KERN_WARNING "mmz_userdev:%s: ", __FUNCTION__); printk(s); }while(0)

struct mmz_userdev_info {
	pid_t pid;
	pid_t mmap_pid;
	struct semaphore sem;
	struct list_head list;
};

/*
 * Clean and invalidate a user mapping of this file. The caller may have
 * unmapped it behind our back, so look before touching it.
 */
static int mmz_flush_user_range(struct file *file, unsigned long start, unsigned long size)
{
	struct mm_struct *mm = current->mm;
	struct vm_area_struct *vma;
	unsigned int ua_flags;
	int ret = -EFAULT;

	if (!size)
		return 0;

	mmap_read_lock(mm);
	vma = vma_lookup(mm, start);
	if (vma && vma->vm_file == file && size <= vma->vm_end - start) {
		ua_flags = uaccess_save_and_enable();
		__cpuc_flush_dcache_area((void *)start, size);
		uaccess_restore(ua_flags);
		ret = 0;
	}
	mmap_read_unlock(mm);

	return ret;
}

static int mmz_flush_dcache_mmb(struct file *file, struct mmb_info *pmi)
{
	if (!pmi->mapped || !pmi->map_cached)
		return -EINVAL;

	return mmz_flush_user_range(file, (unsigned long)pmi->mapped, pmi->size);
}

static void mmz_flush_cpu(void *unused)
{
	__cpuc_flush_kern_all();
}

static void mmz_flush_dcache_all(void)
{
	on_each_cpu(mmz_flush_cpu, NULL, 1);
}

static int mmz_userdev_open(struct inode *inode, struct file *file)
{
	struct mmz_userdev_info *pmu;

	pmu = kmalloc(sizeof(*pmu), GFP_KERNEL);
	if(pmu ==NULL) {
		error("alloc mmz_userdev_info failed!\n");
		return -ENOMEM;
	}
	pmu->pid = current->pid;
	pmu->mmap_pid = 0;
    sema_init(&pmu->sem, 1);
	INIT_LIST_HEAD(&pmu->list);

	file->private_data = (void*)pmu;

	return 0;
}

static int ioctl_mmb_alloc(struct file *file, unsigned int iocmd, 
    struct mmb_info *pmi)
{
	struct mmz_userdev_info *pmu = file->private_data;
	struct mmb_info *new_mmbinfo;
	fyl_mmb_t *mmb;

	mmb = fyl_mmb_alloc(pmi->mmb_name, pmi->size, pmi->align, pmi->gfp, 
        pmi->mmz_name);
	if(mmb ==NULL) {
		error("fyl_mmb_alloc(%s, %lu, 0x%08lX, %lu, %s) failed!\n", 
				pmi->mmb_name, pmi->size, pmi->align, pmi->gfp, pmi->mmz_name);
		return -ENOMEM;
	}

	new_mmbinfo = kmalloc(sizeof(*new_mmbinfo), GFP_KERNEL);
	if(new_mmbinfo ==NULL) {
		fyl_mmb_free(mmb);
		error("alloc mmb_info failed!\n");
		return -ENOMEM;
	}

	memcpy(new_mmbinfo, pmi, sizeof(*new_mmbinfo));
	new_mmbinfo->phys_addr = fyl_mmb_phys(mmb);
	new_mmbinfo->mmb = mmb;
	new_mmbinfo->prot = PROT_READ;
	new_mmbinfo->flags = MAP_SHARED;
	new_mmbinfo->mapped = NULL;
	list_add_tail(&new_mmbinfo->list, &pmu->list);

	pmi->phys_addr = new_mmbinfo->phys_addr;

	fyl_mmb_get(mmb);

	return 0;
}

static int ioctl_mmb_alloc_v2(struct file *file, unsigned int iocmd, struct mmb_info *pmi)
{
	struct mmz_userdev_info *pmu = file->private_data;
	struct mmb_info *new_mmbinfo;
	fyl_mmb_t *mmb;

	mmb = fyl_mmb_alloc_v2(pmi->mmb_name, pmi->size, pmi->align, pmi->gfp, pmi->mmz_name, pmi->order);
	if(mmb ==NULL) {
		error("fyl_mmb_alloc(%s, %lu, 0x%08lX, %lu, %s) failed!\n", 
				pmi->mmb_name, pmi->size, pmi->align, pmi->gfp, pmi->mmz_name);
		return -ENOMEM;
	}

	new_mmbinfo = kmalloc(sizeof(*new_mmbinfo), GFP_KERNEL);
	if(new_mmbinfo ==NULL) {
		fyl_mmb_free(mmb);
		error("alloc mmb_info failed!\n");
		return -ENOMEM;
	}

	memcpy(new_mmbinfo, pmi, sizeof(*new_mmbinfo));
	new_mmbinfo->phys_addr = fyl_mmb_phys(mmb);
	new_mmbinfo->mmb = mmb;
	new_mmbinfo->prot = PROT_READ;
	new_mmbinfo->flags = MAP_SHARED;
	new_mmbinfo->mapped = NULL;
	list_add_tail(&new_mmbinfo->list, &pmu->list);

	pmi->phys_addr = new_mmbinfo->phys_addr;

	fyl_mmb_get(mmb);

	return 0;
}

static struct mmb_info* get_mmbinfo(unsigned long addr, struct mmz_userdev_info *pmu)
{
	struct mmb_info *p;

	list_for_each_entry(p, &pmu->list, list) {
		if(p->phys_addr ==addr)
			return p;
	}

	return NULL;
}

static struct mmb_info* get_mmbinfo_safe(unsigned long addr, struct mmz_userdev_info *pmu)
{
	struct mmb_info *p;

	p = get_mmbinfo(addr, pmu);

	if( p ==NULL) {
		error("mmb(0x%08lX) not found!\n", addr);
		return NULL;
	}

	return p;
}

static int ioctl_mmb_user_unmap(struct file *file, unsigned int iocmd, struct mmb_info *pmi);

static int _usrdev_mmb_free(struct mmb_info *p)
{
	int ret = 0;

	list_del(&p->list);
	fyl_mmb_put(p->mmb);
	ret = fyl_mmb_free(p->mmb);
	kfree(p);

	return ret;
}

static int ioctl_mmb_free(struct file *file, unsigned int iocmd, struct mmb_info *pmi)
{
	int ret = 0;
	struct mmz_userdev_info *pmu = file->private_data;
	struct mmb_info *p;

	if ( (p=get_mmbinfo_safe(pmi->phys_addr, pmu)) ==NULL)
		return -EPERM;

	if(p->delayed_free) {
		warning("mmb<%s> is delayed_free, can not free again!\n", p->mmb->name);
		return -EBUSY;
	}

	if(p->map_ref>0 || p->mmb_ref>0) {
		warning("mmb<%s> is still used!\n", p->mmb->name);
		p->delayed_free = 1;
		return -EBUSY;
	}

	ret = _usrdev_mmb_free(p);
	
	return ret;
}

static int ioctl_mmb_attr(struct file *file, unsigned int iocmd, struct mmb_info *pmi)
{
	struct mmz_userdev_info *pmu = file->private_data;
	struct mmb_info *p;

	if ( (p=get_mmbinfo_safe(pmi->phys_addr, pmu)) ==NULL)
		return -EPERM;

	memcpy(pmi, p, sizeof(*pmi));
	return 0;
}

static int ioctl_mmb_user_remap(struct file *file, unsigned int iocmd, 
    struct mmb_info *pmi, int cached)
{
	struct mmz_userdev_info *pmu = file->private_data;
	struct mmb_info *p;

	unsigned long addr, len, prot, flags;

	if ( (p=get_mmbinfo_safe(pmi->phys_addr, pmu)) ==NULL)
		return -EPERM;
	
	if( p->mapped && p->map_ref>0) {
		if(cached != p->map_cached) {
			error("mmb<%s> already mapped %s, can not be remap to %s.\n", p->mmb->name, 
					p->map_cached ? "cached" : "non-cached",
					cached ? "cached" : "non-cached");
			return -EINVAL;
		}

		p->map_ref++;
		p->mmb_ref++;

		fyl_mmb_get(p->mmb);

		pmi->mapped = p->mapped;

		return 0;
	}

	if(p->phys_addr & ~PAGE_MASK)
		return -EINVAL;

	addr = 0;


	len = PAGE_ALIGN(p->size);

	prot = pmi->prot;
	flags = pmi->flags;
	if(prot ==0)
		prot = p->prot;
	if(flags ==0)
		flags = p->flags;
	pmu->mmap_pid = current->pid;
	p->map_cached = cached;


	addr = vm_mmap(file, addr, len, prot, flags, p->phys_addr);

	pmu->mmap_pid = 0;


	if(IS_ERR_VALUE(addr)) {
		error("vm_mmap(file, 0, %lu, 0x%08lX, 0x%08lX, 0x%08lX) return 0x%08lX\n", 
				len, prot, flags, p->phys_addr, addr);
		return addr;
	}

	p->mapped = (void*)addr;
	p->prot = prot;
	p->flags = flags;

	p->map_ref++;
	p->mmb_ref++;

	fyl_mmb_get(p->mmb);

	pmi->mapped = p->mapped;

	return 0;
}

static int ioctl_mmb_user_unmap(struct file *file, unsigned int iocmd, 
    struct mmb_info *pmi)
{
	int ret;
	unsigned long addr, len;
	struct mmb_info *p;
	struct mmz_userdev_info *pmu = file->private_data;

	if ( (p=get_mmbinfo_safe(pmi->phys_addr, pmu)) ==NULL)
		return -EPERM;
	
	if(!p->mapped) {
		printk(KERN_WARNING "mmb(0x%08lX) have'nt been user-mapped yet!\n", p->phys_addr);
		pmi->mapped = NULL;
		return -EIO;
	}

	if(!(p->map_ref>0 && p->mmb_ref>0)) {
		error("mmb<%s> has invalid refer: map_ref = %d, mmb_ref = %d.\n", p->mmb->name, p->map_ref, p->mmb_ref);
		return -EIO;
	}

	p->map_ref--;
	p->mmb_ref--;
	fyl_mmb_put(p->mmb);

	if(p->map_ref >0)
		return 0;

	addr = (unsigned long)p->mapped;
	len  = PAGE_ALIGN(p->size);


	if (p->map_cached)
		mmz_flush_user_range(file, addr, len);
	ret = vm_munmap(addr, len);


	if(!ret) {
		p->mapped = NULL;
		pmi->mapped = NULL;
	}

	if(p->delayed_free && p->map_ref==0 && p->mmb_ref==0) {
		_usrdev_mmb_free(p);
	}

	return ret;
}


static int mmz_userdev_ioctl_m(struct file *file, unsigned int cmd, 
    struct mmb_info *pmi)

{
	int ret = 0;

	switch(_IOC_NR(cmd)) {
		case _IOC_NR(IOC_MMB_ALLOC):
			ret = ioctl_mmb_alloc(file, cmd, pmi);
			break;
		case _IOC_NR(IOC_MMB_ALLOC_V2):
			ret = ioctl_mmb_alloc_v2(file, cmd, pmi);
			break;	
		case _IOC_NR(IOC_MMB_ATTR):
			ret = ioctl_mmb_attr(file, cmd, pmi);
			break;
		case _IOC_NR(IOC_MMB_FREE):
			ret = ioctl_mmb_free(file, cmd, pmi);
			break;

		case _IOC_NR(IOC_MMB_USER_REMAP):
			ret = ioctl_mmb_user_remap(file, cmd, pmi, 0);
			break;
		case _IOC_NR(IOC_MMB_USER_REMAP_CACHED):
			ret = ioctl_mmb_user_remap(file, cmd, pmi, 1);
			break;
		case _IOC_NR(IOC_MMB_USER_UNMAP):
			ret = ioctl_mmb_user_unmap(file, cmd, pmi);
			break;

		default:
			error("invalid ioctl cmd = %08X\n", cmd);
			ret = -EINVAL;
			break;
	}

	return ret;
}


static int mmz_userdev_ioctl_r(struct file *file, unsigned int cmd, struct mmb_info *pmi)

{
	switch(_IOC_NR(cmd)) {
		case _IOC_NR(IOC_MMB_ADD_REF):
			pmi->mmb_ref++;
			fyl_mmb_get(pmi->mmb);
			break;
		case _IOC_NR(IOC_MMB_DEC_REF):
			if(pmi->mmb_ref <=0) {
				error("mmb<%s> mmb_ref is %d!\n", pmi->mmb->name, pmi->mmb_ref);
				return -EPERM;
			}
			pmi->mmb_ref--;
			fyl_mmb_put(pmi->mmb);
			if(pmi->delayed_free && pmi->map_ref==0 && pmi->mmb_ref==0) {
				_usrdev_mmb_free(pmi);
			}
			break;
		default:
			return -EINVAL;
			break;
	}

	return 0;
}

/* just for test */

static long mmz_userdev_ioctl(struct file *file, unsigned int cmd, unsigned long arg)

{
	int ret = 0;
	struct mmz_userdev_info *pmu = file->private_data;

	down(&pmu->sem);

	if(_IOC_TYPE(cmd) == 'm') {

		struct mmb_info mi;

		if(_IOC_SIZE(cmd) > MMB_INFO_USER_SIZE || arg==0) {
			error("_IOC_SIZE(cmd)=%d, arg==0x%08lX\n", _IOC_SIZE(cmd), arg);
			ret = -EINVAL;
			goto __error_exit;
		}
		memset(&mi, 0, sizeof(mi));
		if (copy_from_user(&mi, (void*)arg, _IOC_SIZE(cmd)))
		{
			printk("\nmmz_userdev_ioctl: copy_from_user error.\n");
			ret = -EFAULT;
			goto __error_exit;
		}
		mi.mmb_name[FYL_MMB_NAME_LEN] = 0;
		mi.mmz_name[FYL_MMZ_NAME_LEN] = 0;
		mi.reserved = 0;
		mi.delayed_free = 0;
		mi.map_cached = 0;
		ret = mmz_userdev_ioctl_m(file, cmd, &mi);
		

		if(!ret && (cmd&IOC_OUT))
		{
			if (copy_to_user((void*)arg, &mi, _IOC_SIZE(cmd)))
			{
				printk("\nmmz_userdev_ioctl: copy_to_user error.\n");
				ret = -EFAULT;
				goto __error_exit;
			}
		}

	} else if(_IOC_TYPE(cmd) == 'r') {
		struct mmb_info *pmi;
		if ( (pmi=get_mmbinfo_safe(arg, pmu)) ==NULL) {
			ret = -EPERM;
			goto __error_exit;
		}

        ret = mmz_userdev_ioctl_r(file, cmd, pmi);
		

	} else if(_IOC_TYPE(cmd) == 'c') {

		struct mmb_info *pmi;
		if (arg == 0){
			mmz_flush_dcache_all();	
			goto __error_exit;
		}
		if ( (pmi=get_mmbinfo_safe(arg, pmu)) ==NULL) {
			ret = -EPERM;
			goto __error_exit;
		}

		switch(_IOC_NR(cmd)) {
			case _IOC_NR(IOC_MMB_FLUSH_DCACHE):
				ret = mmz_flush_dcache_mmb(file, pmi);
				break;
			default:
				ret = -EINVAL;
				break;
		}

	} else if (_IOC_TYPE(cmd) == 'd') {
		fyl_mmb_t *mmb;
		struct mmb_info *pmi, *p;
		struct dirty_area area;
		unsigned long offset, orig_addr;

		if (_IOC_SIZE(cmd) != sizeof(area) || arg == 0) {
			error("_IOC_SIZE(cmd)=%d, arg==0x%08lx\n", _IOC_SIZE(cmd), arg);
			ret = -EINVAL;
			goto __error_exit;
		}
		memset(&area, 0, sizeof(area));
		if (copy_from_user(&area, (void *)arg, _IOC_SIZE(cmd))) {
			printk(KERN_WARNING "\nmmz_userdev_ioctl: copy_from_user error.\n");
			ret = -EFAULT;
			goto __error_exit;
		}
		/* only the caller's own blocks: another's could go away meanwhile */
		pmi = NULL;
		list_for_each_entry(p, &pmu->list, list) {
			if (area.dirty_phys_start - p->phys_addr < p->mmb->length) {
				pmi = p;
				break;
			}
		}
		if (pmi == NULL) {
			error("dirty_phys_addr=0x%08lx\n", area.dirty_phys_start);
			ret = -EPERM;
			goto __error_exit;
		}
		mmb = pmi->mmb;
		offset = area.dirty_phys_start - pmi->phys_addr;
		if (area.dirty_virt_start != (unsigned long)pmi->mapped + offset) {
			printk(KERN_WARNING \
				"dirty_virt_start addr was not consistent with dirty_phys_start addr!\n");
			ret = -EFAULT;
			goto __error_exit;
		}
		if (!pmi->mapped || area.dirty_size > mmb->length - offset) {
			printk(KERN_WARNING "\ndirty area overflow!\n");
			ret = -EFAULT;
			goto __error_exit;
		}

		/*cache line aligned*/
		orig_addr = area.dirty_phys_start;
		area.dirty_phys_start &= ~(CACHE_LINE_SIZE - 1);
		area.dirty_virt_start &= ~(CACHE_LINE_SIZE - 1);
		area.dirty_size = (area.dirty_size + (orig_addr - area.dirty_phys_start)
			+ (CACHE_LINE_SIZE - 1)) & ~(CACHE_LINE_SIZE - 1);

		ret = mmz_flush_user_range(file, area.dirty_virt_start, area.dirty_size);

	} else {
		ret = -EINVAL;
	}

__error_exit:

	up(&pmu->sem);

	return ret;
}

/*
 * A mapping keeps its memory: fork() and mremap() make ones that p->mapped does
 * not know of, and those outlive IOC_MMB_USER_UNMAP and IOC_MMB_FREE.
 */
static void mmz_vma_open(struct vm_area_struct *vma)
{
	fyl_mmb_get(vma->vm_private_data);
}

static void mmz_vma_close(struct vm_area_struct *vma)
{
	fyl_mmb_put(vma->vm_private_data);
}

static const struct vm_operations_struct mmz_vm_ops = {
	.open	= mmz_vma_open,
	.close	= mmz_vma_close,
};

static int mmz_userdev_mmap(struct file *file, struct vm_area_struct *vma)
{
	struct mmb_info *p;
	struct mmz_userdev_info *pmu = file->private_data;
	unsigned long offset = vma->vm_pgoff << PAGE_SHIFT;

	if(current->pid != pmu->mmap_pid) {
		error("do not call mmap() yourself!\n");
		return -EPERM;
	}

	p = get_mmbinfo(offset, pmu);
	if( p ==NULL) {
		error("I'm confused, mmb(0x%08lX) not found?!\n", offset);
		return -EPERM;
	}
	if(p->mapped) {
		error("I'm confused, mmb(0x%08lX) have been mapped yet?!\n", offset);
		return -EIO;
	}

	if (vma->vm_end - vma->vm_start > PAGE_ALIGN(p->size))
		return -EINVAL;

	if (p->map_cached && !(file->f_flags & O_SYNC))
		vma->vm_page_prot = __pgprot(pgprot_val(vma->vm_page_prot) | L_PTE_PRESENT | L_PTE_YOUNG | L_PTE_DIRTY | L_PTE_MT_DEV_CACHED);
	else
		/* strongly ordered, as the vendor's */
		vma->vm_page_prot = pgprot_noncached(vma->vm_page_prot);

	/* Remap-pfn-range will mark the range VM_IO and VM_RESERVED */
	if (remap_pfn_range(vma,
			    vma->vm_start,
			    vma->vm_pgoff,
			    vma->vm_end-vma->vm_start,
			    vma->vm_page_prot))
		return -EAGAIN;

	vma->vm_private_data = p->mmb;
	vma->vm_ops = &mmz_vm_ops;
	mmz_vma_open(vma);

	return 0;
}


static int mmz_userdev_release(struct inode *inode, struct file *file)
{
	struct mmz_userdev_info *pmu = file->private_data;
	struct mmb_info *p, *n;

	list_for_each_entry_safe(p, n, &pmu->list, list) {
		printk(KERN_ERR "MMB LEAK(pid=%d): 0x%08lX, %lu bytes, '%s'\n", \
				pmu->pid, fyl_mmb_phys(p->mmb), \
				fyl_mmb_length(p->mmb),
				fyl_mmb_name(p->mmb));
		/* we do not need to release mapped-area here, system will do it for us */
		if(p->mapped)
			printk(KERN_WARNING "mmz_userdev_release: mmb<0x%08lX> mapped to userspace 0x%p will be force unmaped!\n", p->phys_addr, p->mapped);
		for(; p->mmb_ref>0; p->mmb_ref--)
			fyl_mmb_put(p->mmb);
		_usrdev_mmb_free(p);
	}

	file->private_data = NULL;
	kfree(pmu);

	return 0;
}


static const struct file_operations mmz_userdev_fops = {
	.owner	= THIS_MODULE,
	.open	= mmz_userdev_open,
	.release= mmz_userdev_release,
    .unlocked_ioctl = mmz_userdev_ioctl,
	.mmap	= mmz_userdev_mmap,
};

static struct miscdevice mmz_userdev = {
	.minor	= MISC_DYNAMIC_MINOR,
	.fops	= &mmz_userdev_fops, 
	.name	= "mmz_userdev"
};


int __init mmz_userdev_init(void)
{
	return misc_register(&mmz_userdev);
}

void mmz_userdev_exit(void)
{
	misc_deregister(&mmz_userdev);
}
