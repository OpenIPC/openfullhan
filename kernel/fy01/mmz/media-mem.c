/* media-mem.c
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
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/log2.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/semaphore.h>
#include <linux/seq_file.h>
#include <linux/sizes.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <asm/cacheflush.h>

#include "media-mem.h"

#define MMZ_DBG_LEVEL 0x0
#define mmz_trace(level, s, params...) do{ if(level & MMZ_DBG_LEVEL)\
		printk(KERN_INFO "[%s, %d]: " s "\n", __FUNCTION__, __LINE__, params);\
		}while(0)

#define mmz_trace_func() mmz_trace(0x02,"%s", __FILE__)



#define MMZ_GRAIN PAGE_SIZE
#define mmz_align2(x,g) ((((x)+(g)-1)/(g))*(g))
#define mmz_grain_align(x) mmz_align2(x,MMZ_GRAIN)

#define begin_list_for_each_mmz(p,gfp,mmz_name) list_for_each_entry(p,&mmz_list, list) {\
		if (gfp==0 ? 0:(p)->gfp!=(gfp))\
			    continue;\
        if ((mmz_name == NULL) || (*mmz_name == '\0')) {\
            if (anony == 1) {\
                if (strcmp("anonymous", p->name))\
                    continue;\
            } else\
                break;\
        } else {\
            if (strcmp(mmz_name, p->name))\
                continue;\
        }\
		mmz_trace(1, FYL_MMZ_FMT_S, fyl_mmz_fmt_arg(p));
#define end_list_for_each_mmz() }


static unsigned long _strtoul_ex(const char *s, char **ep, unsigned int base)
{
	char *__end_p;
	unsigned long __value;
	
	__value = simple_strtoul(s,&__end_p,base); 

	switch(*__end_p) { 
	case 'm': 
	case 'M':
		__value <<= 10; 
		fallthrough;
	case 'k': 
	case 'K': 
		__value <<= 10; 
		if(ep)
			(*ep) = __end_p + 1;
		break;
	default: 
		break; 
	} 

	return __value;
}


static LIST_HEAD(mmz_list);
static DEFINE_SEMAPHORE(mmz_lock, 1);

static int anony = 0;
module_param(anony, int, S_IRUGO);
static unsigned int mmb_number; /*for mmb id*/

fyl_mmz_t *fyl_mmz_create(const char *name, unsigned long gfp, unsigned long phys_start, unsigned long nbytes)
{
	fyl_mmz_t *p;

	mmz_trace_func();

	if(name == NULL) {
		printk(KERN_ERR "%s: 'name' can not be zero!\n", __FUNCTION__);
		return NULL;
	}

	p = kzalloc(sizeof(*p), GFP_KERNEL);
	if (p == NULL)	{
	    return NULL;
	}

	strscpy(p->name, name);
    p->gfp = gfp;
	p->phys_start = phys_start;
	p->nbytes = nbytes;

	INIT_LIST_HEAD(&p->list);
	INIT_LIST_HEAD(&p->mmb_list);

	p->destructor = kfree;

	return p;
}
EXPORT_SYMBOL(fyl_mmz_create);

fyl_mmz_t *fyl_mmz_create_v2(const char *name, unsigned long gfp, unsigned long phys_start, 
		unsigned long nbytes, unsigned int alloc_type, unsigned long block_align)
{
	fyl_mmz_t *p;

	mmz_trace_func();

	if(name == NULL) {
		printk(KERN_ERR "%s: 'name' can not be zero!\n", __FUNCTION__);
		return NULL;
	}

	p = kzalloc(sizeof(*p), GFP_KERNEL);
	if (p == NULL) {
	    return NULL;
	}

	strscpy(p->name, name);
    
	p->gfp = gfp;
	p->phys_start = phys_start;
	p->nbytes = nbytes;
	p->alloc_type = alloc_type;
	p->block_align = block_align;

	INIT_LIST_HEAD(&p->list);
	INIT_LIST_HEAD(&p->mmb_list);

	p->destructor = kfree;

	return p;
}

int fyl_mmz_destroy(fyl_mmz_t *zone)
{
	if(zone == NULL)
		return -1;
	if(zone->destructor)
		zone->destructor(zone);
	return 0;
}
EXPORT_SYMBOL(fyl_mmz_destroy);

static int _check_mmz(fyl_mmz_t *zone)
{
	fyl_mmz_t *p;

	unsigned long new_start=zone->phys_start;
	unsigned long new_end=zone->phys_start+zone->nbytes;

	if (zone->nbytes == 0)
		return -1;

	if (new_end < new_start) {
		printk(KERN_ERR "MMZ: parameter is not correct! Address exceeds 0xFFFFFFFF\n");
		return -1;
	}

	if (region_intersects(new_start, zone->nbytes, IORESOURCE_SYSTEM_RAM,
			      IORES_DESC_NONE) != REGION_DISJOINT) {
		printk(KERN_ERR "ERROR: Conflict MMZ:\n");
		printk(KERN_ERR FYL_MMZ_FMT_S "\n", fyl_mmz_fmt_arg(zone));
		printk(KERN_ERR "MMZ conflict to kernel memory\n");
		return -1;
	}

	list_for_each_entry(p,&mmz_list, list) {
		unsigned long start, end;
		start = p->phys_start;
		end   = p->phys_start + p->nbytes;

		if(new_start >= end)
			continue;
		else if (new_start < start && new_end <= start)
			continue;

		printk(KERN_ERR "ERROR: Conflict MMZ:\n");
		printk(KERN_ERR "MMZ new:   " FYL_MMZ_FMT_S "\n", fyl_mmz_fmt_arg(zone));
		printk(KERN_ERR "MMZ exist: " FYL_MMZ_FMT_S "\n", fyl_mmz_fmt_arg(p));
		printk(KERN_ERR "Add new MMZ failed!\n");
		return -1;
	}

	return 0;
}

int fyl_mmz_register(fyl_mmz_t *zone)
{
	int ret = 0;

	if(zone == NULL)
		return -1;

	mmz_trace(1, FYL_MMZ_FMT_S, fyl_mmz_fmt_arg(zone));

	down(&mmz_lock);

	ret = _check_mmz(zone);
	if (ret) {
		up(&mmz_lock);
		return ret;
	}

	INIT_LIST_HEAD(&zone->mmb_list);

	list_add_tail(&zone->list, &mmz_list);

	up(&mmz_lock);

	return 0;
}

int fyl_mmz_unregister(fyl_mmz_t *zone)
{
	int losts = 0;
	fyl_mmb_t *p;

	if(zone == NULL)
		return -1;

	mmz_trace_func();

	down(&mmz_lock);
	list_for_each_entry(p,&zone->mmb_list, list) {
		printk(KERN_WARNING "          MB Lost: " FYL_MMB_FMT_S "\n", fyl_mmb_fmt_arg(p));
		losts++;
	}

	if(losts) {
		printk(KERN_ERR "%d mmbs not free, mmz<%s> can not be deregistered!\n", losts, zone->name);
		up(&mmz_lock);
		return -1;
	}

	list_del(&zone->list);
	up(&mmz_lock);

	return 0;
}

/*
 * The free gap in a zone for "size" bytes: the smallest that is large enough,
 * the lowest of equals, filled from its low end; or, with HIGH_TO_LOW, the
 * highest one, filled from its high end. mmb_list is sorted by address.
 * Returns the address, 0 if there is none.
 */
static unsigned long _find_fixed_region(unsigned long *region_len, fyl_mmz_t *mmz,
		unsigned long size, unsigned long align, unsigned int order)
{
	u64 zone_end = (u64)mmz->phys_start + mmz->nbytes;
	u64 from = mmz->phys_start;
	u64 best_len = U64_MAX, best = 0;
	fyl_mmb_t *p = list_first_entry(&mmz->mmb_list, typeof(*p), list);

	align = mmz_grain_align(align);
	if (!align)
		return 0;

	for (;;) {
		bool last = list_entry_is_head(p, &mmz->mmb_list, list);
		u64 to = last ? zone_end : p->phys_addr;
		u64 start = DIV_ROUND_UP_ULL(from, align) * align;

		if (start + size <= to) {
			if (order == HIGH_TO_LOW) {
				best = div_u64(to - size, align) * align;
			} else if (to - start < best_len) {
				best_len = to - start;
				best = start;
			}
		}
		if (last)
			break;
		from = mmz_grain_align((u64)p->phys_addr + p->length);
		p = list_next_entry(p, list);
	}

	*region_len = size;
	return best;
}

static int _do_mmb_alloc(fyl_mmb_t *mmb)
{
	fyl_mmb_t *p=NULL;
	mmz_trace_func();

	/* add mmb sorted */
	list_for_each_entry(p,&mmb->zone->mmb_list, list) {
		if(mmb->phys_addr < p->phys_addr)
			break;
		if(mmb->phys_addr == p->phys_addr){
			printk(KERN_ERR "ERROR: media-mem allocator bad in %s! (%s, %d)",
					mmb->zone->name,  __FUNCTION__, __LINE__);
		}
	}
	list_add(&mmb->list, p->list.prev);

	mmz_trace(1,FYL_MMB_FMT_S,fyl_mmb_fmt_arg(mmb));

	return 0;
}

static fyl_mmb_t *__mmb_alloc(const char *name, unsigned long size, unsigned long align, 
		unsigned long gfp, const char *mmz_name, fyl_mmz_t *_user_mmz)
{
	fyl_mmz_t *mmz;
	fyl_mmb_t *mmb;

	unsigned long start;
	unsigned long region_len;

	unsigned long fixed_start=0;
	unsigned long fixed_len=~1;
	fyl_mmz_t *fixed_mmz=NULL;

	mmz_trace_func();

	if(size == 0 || size > 0x40000000UL)
		return NULL;
	if(align == 0)
		align = MMZ_GRAIN;

	size = mmz_grain_align(size);

	mmz_trace(1,"size=%luKB, align=%lu", size/SZ_1K, align);

	begin_list_for_each_mmz(mmz, gfp, mmz_name)
		if(_user_mmz!=NULL && _user_mmz!=mmz)
			continue;
		start = _find_fixed_region(&region_len, mmz, size, align, LOW_TO_HIGH);
		if( (fixed_len > region_len) && (start!=0)) {
			fixed_len = region_len;
			fixed_start = start;
			fixed_mmz = mmz;
		}
	end_list_for_each_mmz()

	if(fixed_mmz == NULL) {
		return NULL;
	}

	mmb = kzalloc(sizeof(*mmb), GFP_KERNEL);
	if (mmb == NULL){
		return NULL;
	}

	mmb->zone = fixed_mmz;
	mmb->phys_addr = fixed_start;
	mmb->length = size;
	mmb->id = ++mmb_number;
	strscpy(mmb->name, name ? name : "<null>");

	if(_do_mmb_alloc(mmb)) {
		kfree(mmb);
		mmb = NULL;
	}

	return mmb;
}

static fyl_mmb_t *__mmb_alloc_v2(const char *name, unsigned long size, unsigned long align, unsigned long gfp, 
			const char *mmz_name, fyl_mmz_t *_user_mmz, unsigned int order)
{
	fyl_mmz_t *mmz;
	fyl_mmb_t *mmb;

	unsigned long start = 0;
	unsigned long region_len = 0;

	unsigned long fixed_start=0;
	unsigned long fixed_len=~1;
	fyl_mmz_t *fixed_mmz=NULL;

	mmz_trace_func();

	if(size == 0 || size > 0x40000000UL)
		return NULL;
	if(align == 0)
		align = 1;
		
	size = mmz_grain_align(size);

	mmz_trace(1,"size=%luKB, align=%lu", size/SZ_1K, align);

	begin_list_for_each_mmz(mmz, gfp, mmz_name)
		if(_user_mmz!=NULL && _user_mmz!=mmz)
			continue;
			
		if(mmz->alloc_type == SLAB_ALLOC){
			size = roundup_pow_of_two(size);
		}
		else if(mmz->alloc_type == EQ_BLOCK_ALLOC && mmz->block_align){
			size = mmz_align2(size,mmz->block_align);
		}	
			
			
		start = _find_fixed_region(&region_len, mmz, size, align, order);
		if( (fixed_len > region_len) && (start!=0)) {
			fixed_len = region_len;
			fixed_start = start;
			fixed_mmz = mmz;
		}
	end_list_for_each_mmz()

	if(fixed_mmz == NULL) {
		return NULL;
	}

	mmb = kzalloc(sizeof(*mmb), GFP_KERNEL);
	if (mmb == NULL) {
	    return NULL;
	}

	mmb->zone = fixed_mmz;
	mmb->phys_addr = fixed_start;
	mmb->length = size;
	mmb->order = order;
	mmb->id = ++mmb_number;
	strscpy(mmb->name, name ? name : "<null>");

	if(_do_mmb_alloc(mmb)) {
		kfree(mmb);
		mmb = NULL;
	}

	return mmb;
}

fyl_mmb_t *fyl_mmb_alloc(const char *name, unsigned long size, unsigned long align, 
		unsigned long gfp, const char *mmz_name)
{
	fyl_mmb_t *mmb;

	down(&mmz_lock);
	mmb = __mmb_alloc(name, size, align, gfp, mmz_name, NULL);
	up(&mmz_lock);

	return mmb;
}
EXPORT_SYMBOL(fyl_mmb_alloc);

fyl_mmb_t *fyl_mmb_alloc_v2(const char *name, unsigned long size, unsigned long align, 
		unsigned long gfp, const char *mmz_name, unsigned int order)
{
	fyl_mmb_t *mmb;

	down(&mmz_lock);
	mmb = __mmb_alloc_v2(name, size, align, gfp, mmz_name, NULL, order);
	up(&mmz_lock);

	return mmb;
}
EXPORT_SYMBOL(fyl_mmb_alloc_v2);

fyl_mmb_t *fyl_mmb_alloc_in(const char *name, unsigned long size, unsigned long align, 
		fyl_mmz_t *_user_mmz)
{
	fyl_mmb_t *mmb;

	if(_user_mmz==NULL)
		return NULL;

	down(&mmz_lock);
	mmb = __mmb_alloc(name, size, align, _user_mmz->gfp, _user_mmz->name, _user_mmz);
	up(&mmz_lock);

	return mmb;
}

fyl_mmb_t *fyl_mmb_alloc_in_v2(const char *name, unsigned long size, unsigned long align, 
		fyl_mmz_t *_user_mmz, unsigned int order)
{
	fyl_mmb_t *mmb;

	if(_user_mmz==NULL)
		return NULL;

	down(&mmz_lock);
	mmb = __mmb_alloc_v2(name, size, align, _user_mmz->gfp, _user_mmz->name, _user_mmz, order);
	up(&mmz_lock);

	return mmb;
}

static void *_mmb_map2kern(fyl_mmb_t *mmb, int cached)
{
	if(mmb->flags & FYL_MMB_MAP2KERN) {
		if((cached*FYL_MMB_MAP2KERN_CACHED) != (mmb->flags&FYL_MMB_MAP2KERN_CACHED)) {
			printk(KERN_ERR "mmb<%s> already kernel-mapped %s, can not be re-mapped as %s.\n",
					mmb->name,
					(mmb->flags&FYL_MMB_MAP2KERN_CACHED) ? "cached" : "non-cached",
					(cached) ? "cached" : "non-cached" );
			return NULL;
		}

		mmb->map_ref++;

		return mmb->kvirt;
	}

	if(cached) {
		mmb->flags |= FYL_MMB_MAP2KERN_CACHED;
		mmb->kvirt = ioremap_cache(mmb->phys_addr, mmb->length);
	} else {
		mmb->flags &= ~FYL_MMB_MAP2KERN_CACHED;
		mmb->kvirt = ioremap(mmb->phys_addr, mmb->length);
	}

	if(mmb->kvirt) {
	       	mmb->flags |= FYL_MMB_MAP2KERN;
		mmb->map_ref++;
	}

	return mmb->kvirt;
}

void *fyl_mmb_map2kern(fyl_mmb_t *mmb)
{
	void *p;
	 
	if(mmb == NULL)
		return NULL;

	down(&mmz_lock);
	p =  _mmb_map2kern(mmb, 0);
	up(&mmz_lock);

	return p;
}
EXPORT_SYMBOL(fyl_mmb_map2kern);

void *fyl_mmb_map2kern_cached(fyl_mmb_t *mmb)
{
	void *p;

	if(mmb == NULL)
		return NULL;

	down(&mmz_lock);
	p = _mmb_map2kern(mmb, 1);
	up(&mmz_lock);

	return p;
}
EXPORT_SYMBOL(fyl_mmb_map2kern_cached);

int fyl_mmb_flush_dcache_byaddr(void *kvirt, unsigned long phys_addr, 
    unsigned long length)
{
	if (NULL == kvirt)
		return -EINVAL;
	
	/* clean and invalidate; the Cortex-A7's L2 is included */
	__cpuc_flush_dcache_area(kvirt, length);

	return 0;
}
EXPORT_SYMBOL(fyl_mmb_flush_dcache_byaddr);

int fyl_mmb_invalid_cache_byaddr(void *kvirt, unsigned long phys_addr, unsigned long length)
{
	if (NULL == kvirt)
		return -EINVAL;

	__cpuc_flush_dcache_area(kvirt, length);

	return 0;
}
EXPORT_SYMBOL(fyl_mmb_invalid_cache_byaddr);


static int _mmb_free(fyl_mmb_t *mmb);

int fyl_mmb_unmap(fyl_mmb_t *mmb)
{
	int ref;

	if(mmb == NULL)
		return -1;

	down(&mmz_lock);

	if (mmb->flags & FYL_MMB_MAP2KERN_CACHED) {
		__cpuc_flush_dcache_area((void *)mmb->kvirt, (size_t)mmb->length);
	}

	if(mmb->flags & FYL_MMB_MAP2KERN) {
		ref = --mmb->map_ref;
		if(mmb->map_ref !=0) {
			up(&mmz_lock);
			return ref;
		}

		iounmap(mmb->kvirt);
	}

	mmb->kvirt = NULL;
	mmb->flags &= ~FYL_MMB_MAP2KERN;
	mmb->flags &= ~FYL_MMB_MAP2KERN_CACHED;

	if((mmb->flags & FYL_MMB_RELEASED) && mmb->phy_ref ==0) {
		_mmb_free(mmb);
	}

	up(&mmz_lock);

	return 0;
}
EXPORT_SYMBOL(fyl_mmb_unmap);

int fyl_mmb_get(fyl_mmb_t *mmb)
{
	int ref;

	if(mmb == NULL)
		return -1;

	down(&mmz_lock);

	if(mmb->flags & FYL_MMB_RELEASED)
		printk(KERN_WARNING "fyl_mmb_get: amazing, mmb<%s> is released!\n", mmb->name);
	ref = ++mmb->phy_ref;

	up(&mmz_lock);

	return ref;
}

static int _mmb_free(fyl_mmb_t *mmb)
{
	if (mmb->flags & FYL_MMB_MAP2KERN_CACHED) {
		__cpuc_flush_dcache_area((void *)mmb->kvirt, (size_t)mmb->length);
	}
	list_del(&mmb->list);
	kfree(mmb);

	return 0;
}

int fyl_mmb_put(fyl_mmb_t *mmb)
{
	int ref;

	if(mmb == NULL)
		return -1;

	down(&mmz_lock);

	if(mmb->flags & FYL_MMB_RELEASED)
		printk(KERN_WARNING "fyl_mmb_put: amazing, mmb<%s> is released!\n", mmb->name);

	ref = --mmb->phy_ref;
	
	if((mmb->flags & FYL_MMB_RELEASED) && mmb->phy_ref ==0 && mmb->map_ref ==0) {
		_mmb_free(mmb);
	}

	up(&mmz_lock);

	return ref;
}
EXPORT_SYMBOL(fyl_mmb_put);

int fyl_mmb_free(fyl_mmb_t *mmb)
{
	mmz_trace_func();
	if(mmb == NULL)
		return -1;
	mmz_trace(1,FYL_MMB_FMT_S,fyl_mmb_fmt_arg(mmb));
	down(&mmz_lock);

	if(mmb->flags & FYL_MMB_RELEASED) {
		printk(KERN_WARNING "fyl_mmb_free: amazing, mmb<%s> is released before, but still used!\n", mmb->name);

		up(&mmz_lock);
		return 0;
	}

	if(mmb->phy_ref >0) {
		printk(KERN_WARNING "fyl_mmb_free: free mmb<%s> delayed for which ref-count is %d!\n",
				mmb->name, mmb->map_ref);
		mmb->flags |= FYL_MMB_RELEASED;
		up(&mmz_lock);
		return 0;
	}

	if(mmb->flags & FYL_MMB_MAP2KERN) {
		printk(KERN_WARNING "fyl_mmb_free: free mmb<%s> delayed for which is kernel-mapped to 0x%p with map_ref %d!\n",
				mmb->name, mmb->kvirt, mmb->map_ref);
		mmb->flags |= FYL_MMB_RELEASED;
		up(&mmz_lock);
		return 0;
	}
	_mmb_free(mmb);
	up(&mmz_lock);
	return 0;
}
EXPORT_SYMBOL(fyl_mmb_free);

#define MACH_MMB(p, val, member) do{\
	fyl_mmz_t *__mach_mmb_zone__; \
	(p) = NULL;\
	list_for_each_entry(__mach_mmb_zone__,&mmz_list, list) { \
		fyl_mmb_t *__mach_mmb__;\
		list_for_each_entry(__mach_mmb__,&__mach_mmb_zone__->mmb_list, list) { \
			if(__mach_mmb__->member == (val)){ \
				(p) = __mach_mmb__; \
				break;\
			} \
		} \
		if(p)break;\
	} \
}while(0)

fyl_mmb_t *fyl_mmb_getby_phys(unsigned long addr)
{
	fyl_mmb_t *p;
	down(&mmz_lock);
	MACH_MMB(p, addr, phys_addr);
	up(&mmz_lock);
	return p;
}
EXPORT_SYMBOL(fyl_mmb_getby_phys);

fyl_mmb_t *fyl_mmb_getby_kvirt(void *virt)
{
	fyl_mmb_t *p;

	if(virt == NULL)
		return NULL;

	down(&mmz_lock);
	MACH_MMB(p, virt, kvirt);
	up(&mmz_lock);

	return p;
}
EXPORT_SYMBOL(fyl_mmb_getby_kvirt);

#define MACH_MMB_2(p, val, Outoffset) do{\
	fyl_mmz_t *__mach_mmb_zone__; \
	(p) = NULL;\
	list_for_each_entry(__mach_mmb_zone__,&mmz_list, list) { \
		fyl_mmb_t *__mach_mmb__;\
		list_for_each_entry(__mach_mmb__,&__mach_mmb_zone__->mmb_list, list) { \
			if ((__mach_mmb__->phys_addr <= (val)) && ((__mach_mmb__->length + __mach_mmb__->phys_addr) > (val))){ \
				(p) = __mach_mmb__; \
				Outoffset = val - __mach_mmb__->phys_addr;\
				break;\
			}\
		} \
		if(p)break;\
	} \
}while(0)



fyl_mmb_t *fyl_mmb_getby_phys_2(unsigned long addr, unsigned long *Outoffset)
{
	fyl_mmb_t *p;

	down(&mmz_lock);
	MACH_MMB_2(p, addr, *Outoffset);
	up(&mmz_lock);
	return p;
}


EXPORT_SYMBOL(fyl_mmb_getby_phys_2);

/*
 * The allocation with this address, with a reference for the caller, and how
 * many of its bytes follow. Until fyl_mmb_put() the memory is not given away.
 */
fyl_mmb_t *fyl_mmb_get_phys(unsigned long addr, unsigned long *room)
{
	unsigned long offset = 0;
	fyl_mmb_t *p;

	down(&mmz_lock);
	MACH_MMB_2(p, addr, offset);
	if (p && (p->flags & FYL_MMB_RELEASED))
		p = NULL;
	if (p) {
		p->phy_ref++;
		*room = p->length - offset;
	}
	up(&mmz_lock);
	return p;
}
EXPORT_SYMBOL(fyl_mmb_get_phys);

/* names[] are FYL_MMZ_NAME_LEN + 1 long; the anonymous zone's comes as "" */
int fyl_mmz_get_zone_names(char *names[], int max)
{
	fyl_mmz_t *p;
	int n = 0;

	down(&mmz_lock);
	list_for_each_entry(p, &mmz_list, list) {
		if (n >= max)
			break;
		strcpy(names[n++], strcmp(p->name, "anonymous") ? p->name : "");
	}
	up(&mmz_lock);

	return n;
}
EXPORT_SYMBOL(fyl_mmz_get_zone_names);

fyl_mmz_t *fyl_mmz_find(unsigned long gfp, const char *mmz_name)
{
	fyl_mmz_t *p;

	down(&mmz_lock);
	begin_list_for_each_mmz(p, gfp, mmz_name)
		up(&mmz_lock);
		return p;
	end_list_for_each_mmz()
	up(&mmz_lock);

	return NULL;
}

/*
 * name,gfp,phys_start,nbytes,alloc_type;...
 * All param in hex mode, except name.
 */
static int media_mem_parse_cmdline(char *s)
{
	fyl_mmz_t *zone = NULL;
	char *line;

	while( (line = strsep(&s,":")) !=NULL) {
		int i;
		char *argv[6];

		/*
		 * FIXME: We got 4 args in "line", formated "argv[0],argv[1],argv[2],argv[3],argv[4]".
		 * eg: "<mmz_name>,<gfp>,<phys_start_addr>,<size>,<alloc_type>"
		 * For more convenient, "hard code" are used such as "arg[0]", i.e.
		 */
		for (i=0; (argv[i] = strsep(&line, ",")) != NULL;)
			if (++i == ARRAY_SIZE(argv)) break;
		
		if (i == 4) {
			zone = fyl_mmz_create("null",0,0,0);
			if (zone == NULL)
				continue;
        	strscpy(zone->name, argv[0]);
			zone->gfp = _strtoul_ex(argv[1], NULL, 0);
			zone->phys_start = _strtoul_ex(argv[2], NULL, 0);
			zone->nbytes = _strtoul_ex(argv[3], NULL, 0);
		} else if (i == 6) {
			zone = fyl_mmz_create_v2("null",0,0,0,0,0);
			if (zone == NULL)
				continue;
        	strscpy(zone->name, argv[0]);
			zone->gfp = _strtoul_ex(argv[1], NULL, 0);
			zone->phys_start = _strtoul_ex(argv[2], NULL, 0);
			zone->nbytes = _strtoul_ex(argv[3], NULL, 0);
			zone->alloc_type = _strtoul_ex(argv[4], NULL, 0);
			zone->block_align = _strtoul_ex(argv[5], NULL, 0);
		} else {
			printk(KERN_ERR "MMZ: your parameter num is not correct!\n");	
			continue;
		}
		/* the last page of the address space stays out */
		if (zone->nbytes > PAGE_SIZE && zone->phys_start + zone->nbytes == 0)
			zone->nbytes -= PAGE_SIZE;
		if (fyl_mmz_register(zone)) {
			printk(KERN_WARNING "Add MMZ failed: " FYL_MMZ_FMT_S "\n", fyl_mmz_fmt_arg(zone));
			fyl_mmz_destroy(zone);
		}

		zone = NULL;
	}

	return 0;
}


#define MEDIA_MEM_NAME  "media-mem"

static int mmz_read_proc(struct seq_file *sfile)
{
	fyl_mmz_t *p;
	int len = 0;
	unsigned int zone_number = 0;
	unsigned int block_number = 0;
	unsigned int used_size = 0;
	unsigned int free_size = 0;
	unsigned int mmz_total_size = 0;

	mmz_trace_func();

	down(&mmz_lock);
	list_for_each_entry(p,&mmz_list, list) {
		fyl_mmb_t *mmb;
		seq_printf(sfile, "+---ZONE: " FYL_MMZ_FMT_S "\n", fyl_mmz_fmt_arg(p));
		mmz_total_size += p->nbytes / 1024;
		++zone_number;

		list_for_each_entry(mmb,&p->mmb_list, list) {
			seq_printf(sfile, "   |-MMB: " FYL_MMB_FMT_S "\n", fyl_mmb_fmt_arg(mmb));
			used_size += mmb->length / 1024;
			++block_number;
		}
	}

	if (0 != mmz_total_size) {
		free_size = mmz_total_size - used_size;
		seq_printf(sfile, "\n---MMZ_USE_INFO:\n total size=%dKB(%dMB),"
				"used=%dKB(%dMB + %dKB),remain=%dKB(%dMB + %dKB),"
				"zone_number=%d,block_number=%d\n",
				mmz_total_size, mmz_total_size / 1024,
				used_size, used_size / 1024, used_size % 1024,
				free_size, free_size / 1024, free_size % 1024,
				zone_number, block_number);
		mmz_total_size = 0;
		zone_number = 0;
		block_number = 0;
	}
	up(&mmz_lock);

	return len;
}

static ssize_t mmz_write_proc(struct file *file, const char __user *buffer,
		                           size_t count, loff_t *data)
{
	char buf[256];

	if(count >= sizeof(buf)) {
		printk(KERN_ERR "MMZ: your parameter string is too long!\n");
		return -EIO;
	}

	memset(buf, 0, sizeof(buf));
	if (copy_from_user(buf, buffer, count))
		return -EFAULT;
	strim(buf);
	media_mem_parse_cmdline(buf);

	return count;
}

#define MMZ_PROC_ROOT  NULL

static int mmz_seq_show(struct seq_file *sfile, void *v)
{
	return mmz_read_proc(sfile);
}

static int mmz_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, mmz_seq_show, NULL);
}

static const struct proc_ops mmz_proc_ops = {
	.proc_open = mmz_proc_open,
	.proc_read = seq_read,
	.proc_write = mmz_write_proc,
	.proc_lseek = seq_lseek,
	.proc_release = single_release
};

static int __init media_mem_proc_init(void)
{
	struct proc_dir_entry *p;

    p = proc_create(MEDIA_MEM_NAME, 0, MMZ_PROC_ROOT, &mmz_proc_ops); 
    if (!p){
        printk(KERN_ERR "Create mmz proc fail!\n");
        return -ENOMEM;
    }
    return 0;
}

static void media_mem_proc_exit(void)
{
	remove_proc_entry(MEDIA_MEM_NAME, MMZ_PROC_ROOT);
}

#define MMZ_SETUP_CMDLINE_LEN 256

static char setup_zones[MMZ_SETUP_CMDLINE_LEN+1];
module_param_string(mmz, setup_zones, MMZ_SETUP_CMDLINE_LEN+1, 0600);
MODULE_PARM_DESC(mmz,"mmz=name,0,start,size,type,eqsize:[others]");

static void mmz_free_zones(void)
{
	fyl_mmz_t *p, *n;

	list_for_each_entry_safe(p, n, &mmz_list, list) {
		if (!fyl_mmz_unregister(p))
			fyl_mmz_destroy(p);
	}
}

static int __init media_mem_init(void)
{
	int ret;

	ret = media_mem_parse_cmdline(setup_zones);
	if (ret)
		goto err_zones;

	ret = media_mem_proc_init();
	if (ret)
		goto err_zones;

	ret = mmz_userdev_init();
	if (ret)
		goto err_proc;

	return 0;

err_proc:
	media_mem_proc_exit();
err_zones:
	mmz_free_zones();
	return ret;
}

static void __exit media_mem_exit(void)
{
	mmz_userdev_exit();
	media_mem_proc_exit();
	mmz_free_zones();
}

module_init(media_mem_init);
module_exit(media_mem_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Hisilicon");
MODULE_DESCRIPTION("Media memory zones of Molchip's MPP");
