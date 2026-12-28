/* linux/include/asm-arm/arch-hi3510_v100_m01/media-mem.h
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



#ifndef __ASM_ARCH_MEDIA_MEM_H
#define __ASM_ARCH_MEDIA_MEM_H

#include <linux/seq_file.h>

#define FYL_MMZ_NAME_LEN 32
#define	CACHE_LINE_SIZE (0x20)

struct fyl_media_memory_zone {
	char name[FYL_MMZ_NAME_LEN+1];

	unsigned long gfp;

	unsigned long phys_start;
	unsigned long nbytes;

	struct list_head list;

	struct list_head mmb_list;
	
	unsigned int alloc_type;
	unsigned long block_align;

	void (*destructor)(const void *);
};
typedef struct fyl_media_memory_zone fyl_mmz_t;

#define FYL_MMZ_FMT_S "PHYS(0x%08lX, 0x%08lX), GFP=%lu, nBYTES=%luKB,	NAME=\"%s\""
#define fyl_mmz_fmt_arg(p) (p)->phys_start,(p)->phys_start+(p)->nbytes-1,(p)->gfp,(p)->nbytes/SZ_1K,(p)->name

#define FYL_MMB_NAME_LEN 16
struct fyl_media_memory_block {
	unsigned int id;
	char name[FYL_MMB_NAME_LEN+1];
	struct fyl_media_memory_zone *zone;
	struct list_head list;

	unsigned long phys_addr;
	void *kvirt;
	unsigned long length;

	unsigned long flags;
	
	unsigned int order;
	
	int phy_ref;
	int map_ref;
};
typedef struct fyl_media_memory_block fyl_mmb_t;

#define fyl_mmb_kvirt(p)	({fyl_mmb_t *__mmb=(p); BUG_ON(__mmb==NULL); __mmb->kvirt;})
#define fyl_mmb_phys(p)		({fyl_mmb_t *__mmb=(p); BUG_ON(__mmb==NULL); __mmb->phys_addr;})
#define fyl_mmb_length(p)	({fyl_mmb_t *__mmb=(p); BUG_ON(__mmb==NULL); __mmb->length;})
#define fyl_mmb_name(p)		({fyl_mmb_t *__mmb=(p); BUG_ON(__mmb==NULL); __mmb->name;})
#define fyl_mmb_zone(p)		({fyl_mmb_t *__mmb=(p); BUG_ON(__mmb==NULL); __mmb->zone;})

#define FYL_MMB_MAP2KERN	(1<<0)
#define FYL_MMB_MAP2KERN_CACHED	(1<<1)
#define FYL_MMB_RELEASED	(1<<2)

#define FYL_MMB_FMT_S "phys(0x%08lX, 0x%08lX), kvirt=0x%p, flags=0x%08lX, length=%luKB,	name=\"%s\""
#define fyl_mmb_fmt_arg(p) (p)->phys_addr,mmz_grain_align((p)->phys_addr+(p)->length)-1,(p)->kvirt,(p)->flags,(p)->length/SZ_1K,(p)->name

#define DEFAULT_ALLOC 0
#define SLAB_ALLOC 1
#define EQ_BLOCK_ALLOC 2

#define LOW_TO_HIGH 0
#define HIGH_TO_LOW 1

/*
 * APIs
 */

extern fyl_mmz_t *fyl_mmz_create(const char *name, unsigned long gfp, unsigned long phys_start, 
			unsigned long nbytes);
extern fyl_mmz_t *fyl_mmz_create_v2(const char *name, unsigned long gfp, unsigned long phys_start, 
			unsigned long nbytes,  unsigned int alloc_type, unsigned long block_align);	
					
extern int fyl_mmz_destroy(fyl_mmz_t *zone);

extern int fyl_mmz_register(fyl_mmz_t *zone);
extern int fyl_mmz_unregister(fyl_mmz_t *zone);
extern fyl_mmz_t *fyl_mmz_find(unsigned long gfp, const char *mmz_name);

extern fyl_mmb_t *fyl_mmb_alloc(const char *name, unsigned long size, unsigned long align, 
		unsigned long gfp, const char *mmz_name);
extern fyl_mmb_t *fyl_mmb_alloc_v2(const char *name, unsigned long size, unsigned long align, 
		unsigned long gfp, const char *mmz_name, unsigned int order);		
		
extern int fyl_mmb_free(fyl_mmb_t *mmb);
extern fyl_mmb_t *fyl_mmb_getby_phys(unsigned long addr);
extern fyl_mmb_t *fyl_mmb_getby_phys_2(unsigned long addr, unsigned long *Outoffset);
extern fyl_mmb_t *fyl_mmb_get_phys(unsigned long addr, unsigned long *room);
extern fyl_mmb_t *fyl_mmb_getby_kvirt(void *virt);

extern fyl_mmb_t *fyl_mmb_alloc_in(const char *name, unsigned long size, unsigned long align, 
		fyl_mmz_t *_user_mmz);
extern fyl_mmb_t *fyl_mmb_alloc_in_v2(const char *name, unsigned long size, unsigned long align, 
		fyl_mmz_t *_user_mmz, unsigned int order);		
		

#define fyl_mmb_freeby_phys(phys_addr) fyl_mmb_free(fyl_mmb_getby_phys(phys_addr))
#define fyl_mmb_freeby_kvirt(kvirt) fyl_mmb_free(fyl_mmb_getby_kvirt(kvirt))

extern void* fyl_mmb_map2kern(fyl_mmb_t *mmb);
extern void* fyl_mmb_map2kern_cached(fyl_mmb_t *mmb);
extern int fyl_mmb_flush_dcache_byaddr(void *kvirt, unsigned long phys_addr, unsigned long length);
extern int fyl_mmb_invalid_cache_byaddr(void *kvirt, unsigned long phys_addr, unsigned long length);

extern int fyl_mmb_unmap(fyl_mmb_t *mmb);
extern int fyl_mmb_get(fyl_mmb_t *mmb);
extern int fyl_mmb_put(fyl_mmb_t *mmb);

extern int fyl_mmz_get_zone_names(char *names[], int max);

/* for mmz userdev */
int mmz_userdev_init(void);
void mmz_userdev_exit(void);

#endif

