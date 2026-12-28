// SPDX-License-Identifier: GPL-2.0
/*
 * Video buffers: pools of equal blocks of media memory that the MPP's modules
 * and user space pass around. A block counts its uses per user (a module, or
 * VB_UID_MPI for user space) and goes back to its pool with the last one.
 */
#include <linux/mutex.h>
#include <linux/overflow.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>

#include "fybase_priv.h"

#define VB_ERR(code)		FY_ERR(FY_ID_VB, FY_ERR_##code)
#define VB_BLK_ALIGN		256
/* libmpi's limit too */
#define VB_MAX_BLKS		12000
#define VB_MMZ_NAME_LEN		32

#define vb_log(level, fmt, ...) \
	FY_LOG(FY_LOG_##level, FY_ID_VB, "%s: " fmt "\n", __func__, ##__VA_ARGS__)

enum vb_kind {
	VB_REAL,	/* owns its memory */
	VB_EXT,		/* the caller lends blocks, which leave when they are free */
	VB_EXT2,	/* the caller lends blocks, which stay until it removes them */
};

struct vb_blk {
	struct list_head list;
	u32 id;
	u32 phys;
	void *virt;
	u32 size;
	u32 total;
	u32 users[VB_MAX_USER];
};

struct vb_pool {
	u32 id;
	enum vb_kind kind;
	u32 is_comm;
	u32 is_user;
	s32 owner;
	u32 blk_cnt;
	u32 blk_size;
	u32 size;
	u32 phys;
	void *virt;
	u32 free_cnt;
	u32 min_free;
	struct list_head free;
	struct list_head busy;
	struct list_head comm;
	struct vb_reg_info reg;
	char mmz[VB_MMZ_NAME_LEN + 1];
	struct vb_blk blks[] __counted_by(blk_cnt);
};

/*
 * vb_mutex: starting, stopping, making and destroying pools, and the
 * configuration. vb_lock: the pool table and everything in the pools.
 */
static DEFINE_MUTEX(vb_mutex);
static DEFINE_SPINLOCK(vb_lock);
static struct vb_pool *pools[VB_MAX_POOLS];
static LIST_HEAD(comm_pools);
static bool vb_up;

static struct vb_conf vb_conf;
static bool vb_has_conf;
static struct vb_conf mod_conf[VB_MAX_USER];
static bool mod_up[VB_MAX_USER];
/* Between SYS init and exit the pools must stay */
static bool sys_up;

/* ---- looking things up; call with vb_lock held ---- */

static struct vb_pool *pool_get(u32 id)
{
	return vb_up && id < VB_MAX_POOLS ? pools[id] : NULL;
}

static struct vb_blk *blk_get(u32 blk)
{
	struct vb_pool *p = pool_get(blk >> 16);

	return p && (blk & 0xffff) < p->blk_cnt ? &p->blks[blk & 0xffff] : NULL;
}

static u32 blk_handle(const struct vb_pool *p, const struct vb_blk *b)
{
	return p->id << 16 | b->id;
}

static bool blk_has(const struct vb_blk *b, u32 phys)
{
	return phys >= b->phys && phys - b->phys < b->size;
}

static struct vb_blk *list_find(struct list_head *head, u32 phys)
{
	struct vb_blk *b;

	list_for_each_entry(b, head, list)
		if (blk_has(b, phys))
			return b;
	return NULL;
}

/* A real pool's block, or a lent one that is in use */
static struct vb_blk *blk_find(struct vb_pool *p, u32 phys)
{
	if (p->kind != VB_REAL)
		return list_find(&p->busy, phys);
	if (phys < p->phys || phys - p->phys >= p->size)
		return NULL;
	return &p->blks[(phys - p->phys) / p->blk_size];
}

static u32 blk_take(struct vb_pool *p, struct vb_blk *b, u32 uid)
{
	b->users[uid]++;
	b->total++;
	list_move(&b->list, &p->busy);
	p->free_cnt--;
	p->min_free = min(p->min_free, p->free_cnt);
	return blk_handle(p, b);
}

/* ---- making and destroying pools ---- */

static struct vb_pool *pool_alloc(enum vb_kind kind, u32 cnt, u32 is_user, s32 owner)
{
	struct vb_pool *p = kvzalloc(struct_size(p, blks, cnt), GFP_KERNEL);
	u32 i;

	if (!p)
		return NULL;
	p->blk_cnt = cnt;
	p->free_cnt = cnt;
	p->min_free = cnt;
	p->kind = kind;
	p->is_user = is_user;
	p->owner = owner;
	INIT_LIST_HEAD(&p->free);
	INIT_LIST_HEAD(&p->busy);
	INIT_LIST_HEAD(&p->comm);
	for (i = 0; i < cnt; i++) {
		p->blks[i].id = i;
		list_add(&p->blks[i].list, &p->free);
	}
	return p;
}

static int pool_publish(struct vb_pool *p, u32 *id)
{
	u32 i;

	spin_lock_bh(&vb_lock);
	for (i = 0; i < VB_MAX_POOLS; i++) {
		if (pools[i])
			continue;
		p->id = i;
		pools[i] = p;
		if (p->is_comm)
			list_add(&p->comm, &comm_pools);
		break;
	}
	spin_unlock_bh(&vb_lock);

	if (i == VB_MAX_POOLS) {
		vb_log(ERR, "too many pools!");
		return VB_ERR(NOMEM);
	}
	*id = i;
	vb_log(DEBUG, "created pool %u!", i);
	return 0;
}

/* Call with vb_mutex held and vb_up */
static int pool_create(u32 *id, u32 cnt, u32 blk_size, u32 is_comm, u32 is_user,
		       const char *mmz, s32 owner, const char *name,
		       enum vb_remap remap)
{
	struct vb_pool *p;
	u32 size, i;
	int ret;

	lockdep_assert_held(&vb_mutex);
	if (!id || !name)
		return VB_ERR(NULL_PTR);
	if (!cnt || cnt > VB_MAX_BLKS || !blk_size || is_comm > 1 || remap > VB_REMAP_CACHED)
		return VB_ERR(ILLEGAL_PARAM);
	if (blk_size > ALIGN_DOWN(U32_MAX, VB_BLK_ALIGN))
		return VB_ERR(NOMEM);
	blk_size = ALIGN(blk_size, VB_BLK_ALIGN);
	if (check_mul_overflow(cnt, blk_size, &size))
		return VB_ERR(NOMEM);
	if (mmz && !*mmz)
		mmz = NULL;

	p = pool_alloc(VB_REAL, cnt, is_user, owner);
	if (!p)
		return VB_ERR(NOMEM);
	if (remap == VB_REMAP_NONE)
		p->phys = CMPI_MmzMalloc(mmz, name, size);
	else if (remap == VB_REMAP_NOCACHE)
		CMPI_MmzMallocNocache(mmz, name, &p->phys, &p->virt, size);
	else
		CMPI_MmzMallocCached(mmz, name, &p->phys, &p->virt, size);
	if (!p->phys) {
		vb_log(EMERG, "no %u blocks of %u bytes in mmz %s!", cnt, blk_size, mmz ?: "");
		kvfree(p);
		return VB_ERR(NOMEM);
	}

	p->is_comm = is_comm;
	p->blk_size = blk_size;
	p->size = size;
	if (mmz)
		strscpy(p->mmz, mmz);
	for (i = 0; i < cnt; i++) {
		p->blks[i].phys = p->phys + i * blk_size;
		p->blks[i].virt = p->virt ? p->virt + i * blk_size : NULL;
		p->blks[i].size = blk_size;
	}

	ret = pool_publish(p, id);
	if (ret) {
		CMPI_MmzFree(p->phys, p->virt);
		kvfree(p);
	}
	return ret;
}

static int pool_create_ext(u32 *id, enum vb_kind kind, u32 cnt, u32 is_user,
			   s32 owner, const struct vb_reg_info *reg)
{
	struct vb_pool *p;
	int ret;

	if (!id)
		return VB_ERR(ILLEGAL_PARAM);
	/* A handle has 16 bits for the block */
	if (!cnt || cnt > 0xffff)
		return VB_ERR(ILLEGAL_PARAM);

	mutex_lock(&vb_mutex);
	if (!vb_up) {
		ret = VB_ERR(NOTREADY);
		goto out;
	}
	p = pool_alloc(kind, cnt, is_user, owner);
	if (!p) {
		ret = VB_ERR(NOMEM);
		goto out;
	}
	if (reg)
		p->reg = *reg;
	ret = pool_publish(p, id);
	if (ret)
		kvfree(p);
out:
	mutex_unlock(&vb_mutex);
	return ret;
}

/* Call with vb_mutex held. Blocks still in use go too, their users lose them. */
static void pool_destroy(u32 id)
{
	struct vb_pool *p;

	lockdep_assert_held(&vb_mutex);
	spin_lock_bh(&vb_lock);
	p = pools[id];
	pools[id] = NULL;
	if (p)
		list_del(&p->comm);
	spin_unlock_bh(&vb_lock);
	if (!p)
		return;

	if (p->blk_cnt != p->free_cnt)
		vb_log(ERR, "pool %u goes with %u of its %u blocks in use!",
		       id, p->blk_cnt - p->free_cnt, p->blk_cnt);
	if (p->phys)
		CMPI_MmzFree(p->phys, p->virt);
	vb_log(DEBUG, "destroyed pool %u!", id);
	kvfree(p);
}

int VB_CreatePool(u32 *pool, u32 cnt, u32 blk_size, const char *mmz,
		  const char *name, enum vb_remap remap)
{
	int ret = VB_ERR(NOTREADY);

	mutex_lock(&vb_mutex);
	if (vb_up)
		ret = pool_create(pool, cnt, blk_size, 0, 0, mmz,
				  POOL_OWNER_PRIVATE, name, remap);
	mutex_unlock(&vb_mutex);
	return ret;
}
EXPORT_SYMBOL(VB_CreatePool);

int VB_CreatePoolExt(u32 *pool, u32 cnt, u32 is_user, s32 owner,
		     const struct vb_reg_info *reg)
{
	if (!reg)
		return VB_ERR(ILLEGAL_PARAM);
	return pool_create_ext(pool, VB_EXT, cnt, is_user, owner, reg);
}
EXPORT_SYMBOL(VB_CreatePoolExt);

int VB_CreatePoolExt2(u32 *pool, u32 cnt, u32 is_user, s32 owner)
{
	return pool_create_ext(pool, VB_EXT2, cnt, is_user, owner, NULL);
}
EXPORT_SYMBOL(VB_CreatePoolExt2);

int VB_DestroyPool(u32 pool)
{
	int ret = FY_FAILURE;

	mutex_lock(&vb_mutex);
	if (vb_pool_exists(pool)) {
		pool_destroy(pool);
		ret = 0;
	}
	mutex_unlock(&vb_mutex);
	return ret;
}
EXPORT_SYMBOL(VB_DestroyPool);

/* ---- lending blocks to a pool ---- */

static bool range_ok(u32 phys, u32 size)
{
	return phys && size && size - 1 <= U32_MAX - phys;
}

/* The block is in use by uid from the start. Not for VB_EXT2: a free entry there may be lent */
u32 VB_AddBlkToPool(u32 pool, u32 phys, u32 size, u32 uid)
{
	struct vb_pool *p;
	struct vb_blk *b;
	u32 ret = VB_INVALID;

	if (uid >= VB_MAX_USER || !range_ok(phys, size))
		return VB_INVALID;

	spin_lock_bh(&vb_lock);
	p = pool_get(pool);
	if (p && p->kind == VB_EXT && p->free_cnt && !list_find(&p->busy, phys)) {
		b = list_first_entry(&p->free, struct vb_blk, list);
		b->phys = phys;
		b->size = size;
		ret = blk_take(p, b, uid);
	}
	spin_unlock_bh(&vb_lock);
	if (ret == VB_INVALID)
		vb_log(ERR, "cannot add a block to pool %u", pool);
	return ret;
}
EXPORT_SYMBOL(VB_AddBlkToPool);

/* The block is free, for VB_GetBlk... to hand out */
int VB_AddBlkToPoolExt2(u32 pool, u32 phys, void *virt, u32 size, u32 uid)
{
	struct vb_pool *p;
	struct vb_blk *b;
	int ret = FY_FAILURE;

	if (uid >= VB_MAX_USER || !range_ok(phys, size))
		return FY_FAILURE;

	spin_lock_bh(&vb_lock);
	p = pool_get(pool);
	if (p && p->kind == VB_EXT2 && !list_find(&p->free, phys) &&
	    !list_find(&p->busy, phys)) {
		list_for_each_entry(b, &p->free, list) {
			if (b->phys)
				continue;
			b->phys = phys;
			b->virt = virt;
			b->size = size;
			ret = 0;
			break;
		}
	}
	spin_unlock_bh(&vb_lock);
	if (ret)
		vb_log(ERR, "cannot add a block to pool %u", pool);
	return ret;
}
EXPORT_SYMBOL(VB_AddBlkToPoolExt2);

int VB_RemoveBlkFromPoolExt2(u32 pool, u32 phys, u32 uid)
{
	struct vb_pool *p;
	struct vb_blk *b;
	int ret;

	spin_lock_bh(&vb_lock);
	p = pool_get(pool);
	if (!p) {
		ret = VB_ERR(NULL_PTR);
	} else if (p->kind != VB_EXT2) {
		ret = VB_ERR(NOT_PERM);
	} else {
		b = list_find(&p->free, phys);
		if (b) {
			b->phys = 0;
			b->virt = NULL;
			b->size = 0;
			ret = 0;
		} else {
			ret = VB_ERR(ILLEGAL_PARAM);
		}
	}
	spin_unlock_bh(&vb_lock);
	return ret;
}
EXPORT_SYMBOL(VB_RemoveBlkFromPoolExt2);

/* ---- getting and releasing blocks ---- */

/* The smallest that fits */
static struct vb_blk *ext2_best(struct vb_pool *p, u32 size)
{
	struct vb_blk *b, *best = NULL;

	list_for_each_entry(b, &p->free, list) {
		if (!b->phys || b->size < size)
			continue;
		if (b->size == size)
			return b;
		if (!best || b->size < best->size)
			best = b;
	}
	return best;
}

static u32 real_take(struct vb_pool *p, u32 uid)
{
	if (!p || p->kind != VB_REAL || list_empty(&p->free))
		return VB_INVALID;
	return blk_take(p, list_first_entry(&p->free, struct vb_blk, list), uid);
}

u32 VB_GetBlkByPoolId(u32 pool, u32 uid)
{
	u32 ret;

	if (uid >= VB_MAX_USER)
		return VB_INVALID;
	spin_lock_bh(&vb_lock);
	ret = real_take(pool_get(pool), uid);
	spin_unlock_bh(&vb_lock);
	return ret;
}
EXPORT_SYMBOL(VB_GetBlkByPoolId);

u32 VB_GetBlkBySizeAndPoolId(u32 pool, u32 size, u32 uid)
{
	struct vb_pool *p;
	struct vb_blk *b;
	u32 ret = VB_INVALID;

	if (uid >= VB_MAX_USER)
		return VB_INVALID;
	spin_lock_bh(&vb_lock);
	p = pool_get(pool);
	if (p && p->kind == VB_EXT2) {
		b = ext2_best(p, size);
		if (b)
			ret = blk_take(p, b, uid);
	} else if (p && size <= p->blk_size) {
		ret = real_take(p, uid);
	}
	spin_unlock_bh(&vb_lock);
	if (ret == VB_INVALID)
		vb_log(WARN, "no free buffer of %u bytes in pool %u!", size, pool);
	return ret;
}
EXPORT_SYMBOL(VB_GetBlkBySizeAndPoolId);

/* The common pool of this owner and mmz with the smallest blocks that do */
static u32 comm_take(u32 size, u32 uid, const char *mmz, s32 owner)
{
	struct vb_pool *p, *best = NULL;
	u32 ret;

	if (uid >= VB_MAX_USER)
		return VB_INVALID;
	spin_lock_bh(&vb_lock);
	list_for_each_entry(p, &comm_pools, comm) {
		if (p->owner != owner || !p->free_cnt || p->blk_size < size ||
		    strcmp(p->mmz, mmz ?: ""))
			continue;
		if (!best || p->blk_size <= best->blk_size)
			best = p;
		if (p->blk_size == size)
			break;
	}
	ret = real_take(best, uid);
	spin_unlock_bh(&vb_lock);
	return ret;
}

u32 VB_GetBlkBySize(u32 size, u32 uid, const char *mmz)
{
	u32 ret = comm_take(size, uid, mmz, POOL_OWNER_COMMON);

	if (ret == VB_INVALID)
		vb_log(WARN, "no free common buffer of %u bytes for user %u!", size, uid);
	return ret;
}
EXPORT_SYMBOL(VB_GetBlkBySize);

u32 VB_GetBlkBySizeAndModule(u32 size, u32 uid, const char *mmz)
{
	return comm_take(size, uid, mmz, uid);
}
EXPORT_SYMBOL(VB_GetBlkBySizeAndModule);

/* Molchip's does nothing either */
int VB_PutBlk(u32 pool, u32 phys)
{
	return 0;
}
EXPORT_SYMBOL(VB_PutBlk);

int VB_UserAdd(u32 pool, u32 phys, u32 uid)
{
	struct vb_pool *p;
	struct vb_blk *b;
	int ret = 0;

	if (uid >= VB_MAX_USER)
		return VB_ERR(ILLEGAL_PARAM);
	spin_lock_bh(&vb_lock);
	p = pool_get(pool);
	b = p ? blk_find(p, phys) : NULL;
	if (!p) {
		ret = VB_ERR(NULL_PTR);
	} else if (!b) {
		ret = VB_ERR(ILLEGAL_PARAM);
	} else if (!b->total) {
		ret = VB_ERR(NOT_PERM);
	} else {
		b->users[uid]++;
		b->total++;
	}
	spin_unlock_bh(&vb_lock);
	if (ret)
		vb_log(WARN, "user %u cannot take 0x%08x in pool %u", uid, phys, pool);
	return ret;
}
EXPORT_SYMBOL(VB_UserAdd);

int VB_UserSub(u32 pool, u32 phys, u32 uid)
{
	struct vb_reg_info reg = {};
	struct vb_pool *p;
	struct vb_blk *b;
	int ret = 0;

	if (uid >= VB_MAX_USER)
		return VB_ERR(ILLEGAL_PARAM);
	spin_lock_bh(&vb_lock);
	p = pool_get(pool);
	if (!p) {
		ret = VB_ERR(NULL_PTR);
		goto out;
	}
	b = blk_find(p, phys);
	if (!b || !b->total) {
		ret = VB_ERR(ILLEGAL_PARAM);
		goto out;
	}
	if (!b->users[uid]) {
		/* Somebody's, but not uid's: a real pool lets that pass */
		if (p->kind != VB_REAL)
			ret = VB_ERR(ILLEGAL_PARAM);
		goto out;
	}

	b->users[uid]--;
	if (--b->total)
		goto out;
	list_move(&b->list, &p->free);
	p->free_cnt++;
	if (p->kind == VB_EXT) {
		b->phys = 0;
		b->size = 0;
		reg = p->reg;
	}
out:
	spin_unlock_bh(&vb_lock);
	if (reg.release)
		reg.release(reg.mod, reg.dev, reg.chn, phys);
	if (ret)
		vb_log(ERR, "user %u does not have 0x%08x in pool %u", uid, phys, pool);
	return ret;
}
EXPORT_SYMBOL(VB_UserSub);

/* ---- handles ---- */

static u32 phys_to_handle(u32 phys, bool ext_only)
{
	struct vb_blk *b;
	u32 i, ret = VB_INVALID;

	spin_lock_bh(&vb_lock);
	for (i = 0; i < VB_MAX_POOLS; i++) {
		struct vb_pool *p = pool_get(i);

		if (!p || (ext_only && p->kind == VB_REAL))
			continue;
		b = blk_find(p, phys);
		if (b) {
			ret = blk_handle(p, b);
			break;
		}
	}
	spin_unlock_bh(&vb_lock);
	return ret;
}

u32 VB_Phy2Handle(u32 phys)
{
	return phys_to_handle(phys, false);
}
EXPORT_SYMBOL(VB_Phy2Handle);

u32 VB_Phy2Handle_Virt(u32 phys)
{
	return phys_to_handle(phys, true);
}
EXPORT_SYMBOL(VB_Phy2Handle_Virt);

/* A copy, so that the block may go; false if there is none */
static bool blk_read(u32 blk, struct vb_blk *copy)
{
	struct vb_blk *b;

	spin_lock_bh(&vb_lock);
	b = blk_get(blk);
	if (b)
		*copy = *b;
	spin_unlock_bh(&vb_lock);
	return b;
}

u32 VB_Handle2Phys(u32 blk)
{
	struct vb_blk b;

	return blk_read(blk, &b) ? b.phys : VB_INVALID;
}
EXPORT_SYMBOL(VB_Handle2Phys);

/* NULL also if the pool is not mapped */
void *VB_Handle2Kern(u32 blk)
{
	struct vb_blk b;

	return blk_read(blk, &b) ? b.virt : NULL;
}
EXPORT_SYMBOL(VB_Handle2Kern);

u32 VB_Handle2BlkSize(u32 blk)
{
	struct vb_blk b;

	return blk_read(blk, &b) ? b.size : VB_INVALID;
}
EXPORT_SYMBOL(VB_Handle2BlkSize);

u32 VB_Handle2PoolId(u32 blk)
{
	return vb_ready() ? blk >> 16 : VB_INVALID;
}
EXPORT_SYMBOL(VB_Handle2PoolId);

u32 VB_Handle2BlkId(u32 blk)
{
	return vb_ready() ? blk & 0xffff : VB_INVALID;
}
EXPORT_SYMBOL(VB_Handle2BlkId);

/* FY01's MPP has no supplements */
void *VB_Handle2Supplement(u32 blk)
{
	return NULL;
}
EXPORT_SYMBOL(VB_Handle2Supplement);

int VB_IsSupplementSupport(u32 mask)
{
	return 0;
}
EXPORT_SYMBOL(VB_IsSupplementSupport);

int VB_IsBlkValid(u32 pool, u32 phys)
{
	struct vb_pool *p;
	int ret;

	spin_lock_bh(&vb_lock);
	p = pool_get(pool);
	ret = p && blk_find(p, phys);
	spin_unlock_bh(&vb_lock);
	return ret;
}
EXPORT_SYMBOL(VB_IsBlkValid);

/* ---- statistics ---- */

int VB_GetPoolInfo(struct vb_pool_info *info)
{
	struct vb_pool *p;

	if (!info)
		return VB_ERR(NULL_PTR);
	spin_lock_bh(&vb_lock);
	p = pool_get(info->pool);
	if (p) {
		info->pool_size = p->size;
		info->blk_size = p->blk_size;
		info->phys = p->phys;
		info->is_user = p->is_user;
	}
	spin_unlock_bh(&vb_lock);
	return p ? 0 : FY_FAILURE;
}
EXPORT_SYMBOL(VB_GetPoolInfo);

int VB_InquirePool(u32 pool, struct vb_pool_status *st)
{
	struct vb_pool *p;

	if (!st)
		return VB_ERR(NULL_PTR);
	if (pool >= VB_MAX_POOLS)
		return VB_ERR(ILLEGAL_PARAM);
	spin_lock_bh(&vb_lock);
	p = pool_get(pool);
	if (p) {
		st->is_comm = p->is_comm;
		st->blk_cnt = p->blk_cnt;
		st->free_cnt = p->free_cnt;
	}
	spin_unlock_bh(&vb_lock);
	return p ? 0 : FY_FAILURE;
}
EXPORT_SYMBOL(VB_InquirePool);

/* How many different users a block has */
u32 VB_InquireUserCnt(u32 blk)
{
	struct vb_blk b;
	u32 i, n = 0;

	if (!blk_read(blk, &b))
		return VB_INVALID;
	for (i = 0; i < VB_MAX_USER; i++)
		n += !!b.users[i];
	return n;
}
EXPORT_SYMBOL(VB_InquireUserCnt);

u32 VB_InquireOneUserCnt(u32 blk, u32 uid)
{
	struct vb_blk b;

	if (uid >= VB_MAX_USER || !blk_read(blk, &b))
		return 0;
	return b.users[uid];
}
EXPORT_SYMBOL(VB_InquireOneUserCnt);

/* How many blocks a user has */
u32 VB_InquireBlkCnt(u32 uid, int comm_only)
{
	struct vb_blk *b;
	u32 i, n = 0;

	if (uid >= VB_MAX_USER)
		return 0;
	spin_lock_bh(&vb_lock);
	for (i = 0; i < VB_MAX_POOLS; i++) {
		struct vb_pool *p = pool_get(i);

		if (!p || (comm_only && !p->is_comm))
			continue;
		list_for_each_entry(b, &p->busy, list)
			n += !!b->users[uid];
	}
	spin_unlock_bh(&vb_lock);
	return n;
}
EXPORT_SYMBOL(VB_InquireBlkCnt);

static int pool_count(u32 pool, u32 uid, u32 *cnt)
{
	struct vb_pool *p;
	struct vb_blk *b;
	int ret = 0;

	if (pool >= VB_MAX_POOLS || !cnt)
		return VB_ERR(ILLEGAL_PARAM);
	spin_lock_bh(&vb_lock);
	p = pool_get(pool);
	if (!p) {
		ret = vb_up ? VB_ERR(UNEXIST) : VB_ERR(NOTREADY);
	} else if (uid == VB_MAX_USER) {
		*cnt = p->blk_cnt - p->free_cnt;
	} else {
		*cnt = 0;
		list_for_each_entry(b, &p->busy, list)
			*cnt += b->users[uid];
	}
	spin_unlock_bh(&vb_lock);
	return ret;
}

int VB_InquirePoolBusyBlkCnt(u32 pool, u32 *cnt)
{
	return pool_count(pool, VB_MAX_USER, cnt);
}
EXPORT_SYMBOL(VB_InquirePoolBusyBlkCnt);

/* How many uses a user has of a pool's blocks */
int VB_InquirePoolUserCnt(u32 pool, u32 uid, u32 *cnt)
{
	return uid < VB_MAX_USER ? pool_count(pool, uid, cnt) : VB_ERR(ILLEGAL_PARAM);
}
EXPORT_SYMBOL(VB_InquirePoolUserCnt);

/* ---- what /dev/vb does ---- */

bool vb_ready(void)
{
	return READ_ONCE(vb_up);
}

bool vb_pool_exists(u32 pool)
{
	bool ret;

	spin_lock_bh(&vb_lock);
	ret = pool_get(pool);
	spin_unlock_bh(&vb_lock);
	return ret;
}

int vb_check_blk(u32 blk)
{
	struct vb_blk b;

	if (!vb_ready())
		return VB_ERR(NOTREADY);
	if (blk >> 16 >= VB_MAX_POOLS)
		return VB_ERR(ILLEGAL_PARAM);
	if (!vb_pool_exists(blk >> 16))
		return VB_ERR(UNEXIST);
	return blk_read(blk, &b) ? 0 : VB_ERR(ILLEGAL_PARAM);
}

int vb_set_conf(const struct vb_conf *conf)
{
	int ret = 0;

	mutex_lock(&vb_mutex);
	if (vb_up) {
		vb_log(ERR, "VB is initialized!");
		ret = VB_ERR(BUSY);
	} else {
		vb_conf = *conf;
		/* Molchip's ignores the number asked for as well */
		vb_conf.max_pools = VB_MAX_POOLS;
		vb_has_conf = true;
	}
	mutex_unlock(&vb_mutex);
	return ret;
}

int vb_get_conf(struct vb_conf *conf)
{
	int ret = 0;

	mutex_lock(&vb_mutex);
	if (vb_has_conf)
		*conf = vb_conf;
	else
		ret = VB_ERR(NOTREADY);
	mutex_unlock(&vb_mutex);
	return ret;
}

int vb_set_mod_conf(u32 uid, const struct vb_conf *conf)
{
	int ret = 0;

	if (uid >= VB_MAX_USER)
		return FY_FAILURE;
	mutex_lock(&vb_mutex);
	if (vb_up)
		mod_conf[uid] = *conf;
	else
		ret = VB_ERR(BUSY);
	mutex_unlock(&vb_mutex);
	return ret;
}

int vb_get_mod_conf(u32 uid, struct vb_conf *conf)
{
	if (uid >= VB_MAX_USER)
		return FY_FAILURE;
	mutex_lock(&vb_mutex);
	*conf = mod_conf[uid];
	mutex_unlock(&vb_mutex);
	return 0;
}

static void destroy_owned(s32 owner)
{
	u32 i;

	/* vb_mutex keeps the pools, so their owners can be read without vb_lock */
	for (i = 0; i < VB_MAX_POOLS; i++)
		if (pools[i] && pools[i]->owner == owner)
			pool_destroy(i);
}

static int create_comm(const struct vb_conf *conf, s32 owner, const char *name,
		       enum vb_remap remap)
{
	char mmz[VB_MMZ_NAME_LEN + 1];
	u32 i, id;
	int ret;

	for (i = 0; i < VB_MAX_COMM_POOLS; i++) {
		if (!conf->comm[i].blk_size || !conf->comm[i].blk_cnt)
			continue;
		memcpy(mmz, conf->comm[i].mmz, VB_MMZ_NAME_LEN);
		mmz[VB_MMZ_NAME_LEN] = 0;
		ret = pool_create(&id, conf->comm[i].blk_cnt, conf->comm[i].blk_size,
				  1, 0, mmz, owner, name, remap);
		if (ret) {
			destroy_owned(owner);
			return VB_ERR(NOMEM);
		}
	}
	return 0;
}

int vb_start(void)
{
	int ret = 0;

	mutex_lock(&vb_mutex);
	if (!vb_has_conf) {
		vb_log(ERR, "please configure VB first!");
		ret = VB_ERR(NOTREADY);
	} else if (!vb_up) {
		vb_up = true;
		ret = create_comm(&vb_conf, POOL_OWNER_COMMON, "VbPool", VB_REMAP_NOCACHE);
		if (ret)
			vb_up = false;
	}
	mutex_unlock(&vb_mutex);
	return ret;
}

int vb_stop(void)
{
	int ret = 0;
	u32 i;

	mutex_lock(&vb_mutex);
	if (!vb_up)
		goto out;
	for (i = 0; i < VB_MAX_USER; i++) {
		if (mod_up[i]) {
			vb_log(ERR, "user %u's pools must go first!", i);
			ret = VB_ERR(NOT_PERM);
			goto out;
		}
	}
	if (sys_up) {
		vb_log(ERR, "please exit sys first!");
		ret = VB_ERR(NOT_PERM);
		goto out;
	}
	for (i = 0; i < VB_MAX_POOLS; i++)
		pool_destroy(i);
	spin_lock_bh(&vb_lock);
	vb_up = false;
	spin_unlock_bh(&vb_lock);
	memset(&vb_conf, 0, sizeof(vb_conf));
	vb_has_conf = false;
out:
	mutex_unlock(&vb_mutex);
	return ret;
}

int vb_start_mod(u32 uid)
{
	int ret = 0;

	if (uid >= VB_MAX_USER)
		return FY_FAILURE;
	mutex_lock(&vb_mutex);
	if (!vb_has_conf) {
		ret = VB_ERR(NOTREADY);
	} else if (!vb_up) {
		ret = FY_FAILURE;
	} else if (!mod_up[uid]) {
		ret = create_comm(&mod_conf[uid], uid, "ModVb", VB_REMAP_NONE);
		mod_up[uid] = !ret;
	}
	mutex_unlock(&vb_mutex);
	return ret;
}

int vb_stop_mod(u32 uid)
{
	int ret = 0;
	u32 i;

	if (uid >= VB_MAX_USER)
		return VB_ERR(ILLEGAL_PARAM);
	mutex_lock(&vb_mutex);
	if (!vb_up)
		goto out;
	spin_lock_bh(&vb_lock);
	for (i = 0; i < VB_MAX_POOLS; i++)
		if (pools[i] && pools[i]->owner == uid &&
		    pools[i]->free_cnt != pools[i]->blk_cnt)
			ret = VB_ERR(NOT_PERM);
	spin_unlock_bh(&vb_lock);
	if (ret) {
		vb_log(ERR, "user %u's blocks are in use!", uid);
		goto out;
	}
	destroy_owned(uid);
	mod_up[uid] = false;
out:
	mutex_unlock(&vb_mutex);
	return ret;
}

int vb_user_create(u32 *pool, u32 cnt, u32 blk_size, u32 is_comm,
		   const char *mmz, const char *name)
{
	int ret = VB_ERR(NOTREADY);

	if (!cnt || !blk_size)
		return VB_ERR(ILLEGAL_PARAM);
	mutex_lock(&vb_mutex);
	if (vb_up)
		ret = pool_create(pool, cnt, blk_size, is_comm, 1, mmz,
				  POOL_OWNER_PRIVATE, name, VB_REMAP_NONE);
	mutex_unlock(&vb_mutex);
	return ret;
}

int vb_user_destroy(u32 pool)
{
	struct vb_pool *p;
	int ret = 0;

	mutex_lock(&vb_mutex);
	spin_lock_bh(&vb_lock);
	p = pool_get(pool);
	if (!vb_up)
		ret = VB_ERR(NOTREADY);
	else if (pool >= VB_MAX_POOLS)
		ret = VB_ERR(ILLEGAL_PARAM);
	else if (!p)
		ret = VB_ERR(UNEXIST);
	else if (!p->is_user || p->free_cnt != p->blk_cnt)
		ret = VB_ERR(NOT_PERM);
	spin_unlock_bh(&vb_lock);
	if (ret)
		vb_log(ERR, "cannot destroy pool %u", pool);
	else
		pool_destroy(pool);
	mutex_unlock(&vb_mutex);
	return ret;
}

int vb_user_get(u32 pool, u32 blk_size, const char *mmz, u32 *blk)
{
	*blk = VB_INVALID;
	if (!vb_ready())
		return VB_ERR(NOTREADY);
	if (pool == VB_INVALID) {
		*blk = VB_GetBlkBySize(blk_size, VB_UID_MPI, mmz);
	} else {
		if (pool >= VB_MAX_POOLS)
			return VB_ERR(ILLEGAL_PARAM);
		if (!vb_pool_exists(pool))
			return VB_ERR(UNEXIST);
		*blk = VB_GetBlkBySizeAndPoolId(pool, blk_size, VB_UID_MPI);
	}
	return *blk == VB_INVALID ? VB_ERR(NOBUF) : 0;
}

int vb_user_ref(u32 blk, bool add)
{
	int ret = vb_check_blk(blk);
	u32 phys;

	if (ret)
		return ret;
	phys = VB_Handle2Phys(blk);
	return add ? VB_UserAdd(blk >> 16, phys, VB_UID_MPI) :
		     VB_UserSub(blk >> 16, phys, VB_UID_MPI);
}

/* ---- /proc/umap/vb ---- */

/* The users' names; those with '#' do not occur on FY01 and get no column */
static const char * const user_name[VB_MAX_USER] = {
	"   VIU", "   VOU", "  #VGS", "  VENC", "  VDEC", "  #VDA", "#H264E",
	" JPEGE", "#MPEGE", "#H264D", " JPEGD", "#MPEGD", "  VPSS", "  #GRP",
	"   MPI", " #PCIV", "   #AI", " #AENC", "   #RC", " #VFMW", "  USER",
	"#H265E", "   BGM", "  BGMX", " BGMSW", "  VPPU",
};

static void show_pool(struct seq_file *m, struct vb_pool *p)
{
	u32 i, free = 0, sum[VB_MAX_USER] = {};
	struct vb_blk *b;

	/* A lent pool's empty places are not free blocks */
	list_for_each_entry(b, &p->free, list)
		free += p->kind != VB_EXT2 || b->phys;

	seq_printf(m, "\n-----%s-------------------------------------------------------------------------\n",
		   p->mmz);
	seq_puts(m, "PoolId    PhysAddr    VirtAddr    IsComm    Owner     BlkSz    BlkCnt      Free       MinFree\n");
	seq_printf(m, "%6u  0x%-8x  0x%-8p%10u%9d%10u%10u%8u(%u)%10u\n", p->id,
		   p->phys, p->virt, p->is_comm, p->owner, p->blk_size,
		   p->blk_cnt, free, p->free_cnt, p->min_free);
	if (free == p->blk_cnt)
		return;

	seq_puts(m, " BLK");
	for (i = 0; i < VB_MAX_USER; i++)
		if (!strchr(user_name[i], '#'))
			seq_printf(m, "   %s", user_name[i]);
	seq_puts(m, "\n");
	list_for_each_entry(b, &p->busy, list) {
		seq_printf(m, "%4u", b->id);
		for (i = 0; i < VB_MAX_USER; i++) {
			if (strchr(user_name[i], '#'))
				continue;
			seq_printf(m, "%9u", b->users[i]);
			sum[i] += !!b->users[i];
		}
		seq_puts(m, "\n");
	}
	seq_puts(m, "Sum ");
	for (i = 0; i < VB_MAX_USER; i++)
		if (!strchr(user_name[i], '#'))
			seq_printf(m, "%9u", sum[i]);
	seq_puts(m, "\n");
}

static int vb_proc_show(struct seq_file *m, void *v)
{
	u32 i, cnt = 0;

	mutex_lock(&vb_mutex);
	seq_puts(m, "\n[VB] Version:[openfullhan]\n\n");
	seq_puts(m, "-----VB PUB CONFIG-------------------------------------------------------------\n");
	seq_printf(m, "Max Count of Pools: %10u\n\n", vb_conf.max_pools);
	if (!vb_up)
		goto out;

	for (i = 0; i < VB_MAX_POOLS; i++)
		cnt += pools[i] ? pools[i]->blk_cnt : 0;
	seq_printf(m, "Vb Total Cnt: %10u\n\n", cnt);

	seq_puts(m, "-----COMMON POOL CONFIG--------------------------------------------------------\n");
#define SHOW_CONF(title, val)						\
	do {								\
		seq_puts(m, title);					\
		for (i = 0; i < VB_MAX_COMM_POOLS; i++)			\
			if (vb_conf.comm[i].blk_cnt || vb_conf.comm[i].blk_size) \
				seq_printf(m, "%12u", val);		\
	} while (0)
	SHOW_CONF("PoolId", i);
	SHOW_CONF("\nSize  ", vb_conf.comm[i].blk_size);
	SHOW_CONF("\nCount ", vb_conf.comm[i].blk_cnt);
	seq_puts(m, "\n\n");

	for (i = 0; i < VB_MAX_POOLS; i++) {
		spin_lock_bh(&vb_lock);
		if (pools[i])
			show_pool(m, pools[i]);
		spin_unlock_bh(&vb_lock);
	}
	seq_puts(m, "\n");
out:
	mutex_unlock(&vb_mutex);
	return 0;
}

/* ---- the module ---- */

static int vb_mod_init(void *data)
{
	sys_up = true;
	return 0;
}

static void vb_mod_exit(void)
{
	sys_up = false;
}

static u32 vb_mod_ver(void)
{
	return FY_VERSION_MAGIC;
}

static struct vb_export_funcs vb_funcs = {
	.AddBlkToPool		= VB_AddBlkToPool,
	.CreatePool		= VB_CreatePool,
	.CreatePoolExt		= VB_CreatePoolExt,
	.DestroyPool		= VB_DestroyPool,
	.GetBlkByPoolId		= VB_GetBlkByPoolId,
	.GetBlkBySize		= VB_GetBlkBySize,
	.GetBlkBySizeAndModule	= VB_GetBlkBySizeAndModule,
	.GetBlkBySizeAndPoolId	= VB_GetBlkBySizeAndPoolId,
	.GetPoolInfo		= VB_GetPoolInfo,
	.Handle2BlkId		= VB_Handle2BlkId,
	.Handle2BlkSize		= VB_Handle2BlkSize,
	.Handle2Kern		= VB_Handle2Kern,
	.Handle2Phys		= VB_Handle2Phys,
	.Handle2PoolId		= VB_Handle2PoolId,
	.Handle2Supplement	= VB_Handle2Supplement,
	.InquireBlkCnt		= VB_InquireBlkCnt,
	.InquireOneUserCnt	= VB_InquireOneUserCnt,
	.InquirePool		= VB_InquirePool,
	.InquirePoolBusyBlkCnt	= VB_InquirePoolBusyBlkCnt,
	.InquirePoolUserCnt	= VB_InquirePoolUserCnt,
	.InquireUserCnt		= VB_InquireUserCnt,
	.IsBlkValid		= VB_IsBlkValid,
	.IsSupplementSupport	= VB_IsSupplementSupport,
	.Phy2Handle		= VB_Phy2Handle,
	.PutBlk			= VB_PutBlk,
	.UserAdd		= VB_UserAdd,
	.UserSub		= VB_UserSub,
	.Phy2Handle_Virt	= VB_Phy2Handle_Virt,
	.CreatePoolExt2		= VB_CreatePoolExt2,
	.AddBlkToPoolExt2	= VB_AddBlkToPoolExt2,
	.RemoveBlkFromPoolExt2	= VB_RemoveBlkFromPoolExt2,
};

static struct umap_module vb_module = {
	.owner		= THIS_MODULE,
	.name		= "vb",
	.id		= FY_ID_VB,
	.init		= vb_mod_init,
	.exit		= vb_mod_exit,
	.ver_checker	= vb_mod_ver,
	.export_funcs	= &vb_funcs,
};

static struct fymedia_device vb_dev = {
	.devfs_name	= "vb",
	.minor		= VB_MINOR,
	.owner		= THIS_MODULE,
	.fops		= &vb_fops,
};

int vb_init(void)
{
	if (CMPI_RegisterModule(&vb_module))
		return -ENODEV;
	if (!CMPI_CreateProc("vb", vb_proc_show, NULL))
		goto err_mod;
	if (CMPI_RegisterDevice(&vb_dev))
		goto err_proc;
	return 0;

err_proc:
	CMPI_RemoveProc("vb");
err_mod:
	CMPI_UnRegisterModule(FY_ID_VB);
	return -ENODEV;
}

void vb_exit(void)
{
	CMPI_UnRegisterDevice(&vb_dev);
	CMPI_RemoveProc("vb");
	CMPI_UnRegisterModule(FY_ID_VB);
	/* Nobody is left who could use them */
	memset(mod_up, 0, sizeof(mod_up));
	vb_stop();
}
