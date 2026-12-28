/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The base of Molchip's media processing platform (MPP) on FY01: the module
 * registry, /proc/umap, the log and the video buffer pools.
 *
 * Molchip ships fybase.ko without source. This is new code with the same
 * interface: the function names and arguments the other MPP modules call, and
 * the ioctls of /dev/vb and /dev/logfy that the SDK's libmpi uses.
 */
#ifndef __FYBASE_H__
#define __FYBASE_H__

#include <linux/ioctl.h>
#include <linux/list.h>
#include <linux/module.h>
#include <linux/seq_file.h>
#include <linux/types.h>

#include "fymedia.h"

/* Module IDs, as in the SDK's fy_common.h */
#define FY_ID_CMPI		0
#define FY_ID_VB		1
#define FY_ID_SYS		2
#define FY_ID_USR		43
#define FY_ID_LOG_BUTT		69

/* Every module's version check returns this */
#define FY_VERSION_MAGIC	20150804

#define FY_FAILURE		(-1)

/* Error codes, as in the SDK's fy_errno.h: 0xa0000000 | module << 16 | 4 << 13 | code */
#define FY_ERR(mod, code)	((s32)(0xa0008000u | (mod) << 16 | (code)))
#define FY_ERR_ILLEGAL_PARAM	3
#define FY_ERR_UNEXIST		5
#define FY_ERR_NULL_PTR		6
#define FY_ERR_NOT_PERM		9
#define FY_ERR_NOMEM		12
#define FY_ERR_NOBUF		13
#define FY_ERR_NOTREADY		16
#define FY_ERR_BUSY		18

/* ---- log ---- */

enum {
	FY_LOG_EMERG, FY_LOG_ALERT, FY_LOG_CRIT, FY_LOG_ERR,
	FY_LOG_WARN, FY_LOG_NOTICE, FY_LOG_INFO, FY_LOG_DEBUG,
};

__printf(3, 4) int FY_LOG(int level, u32 mod, const char *fmt, ...);
int CMPI_LogSetLevel(u32 mod, u32 level);
int CMPI_LogGetLevel(u32 mod, u32 *level);

/* ---- module registry ---- */

#define MAX_MOD_NAME		16

enum mod_notice { MOD_NOTICE_STOP = 0x11 };
enum mod_state { MOD_STATE_FREE = 0x11, MOD_STATE_BUSY = 0x22 };

struct umap_module {
	struct list_head list;
	struct module *owner;

	char name[MAX_MOD_NAME];
	u32 id;

	int (*init)(void *data);
	void (*exit)(void);
	void (*query_state)(enum mod_state *state);
	void (*notify)(enum mod_notice id);
	u32 (*ver_checker)(void);
	u32 inited;

	void *export_funcs;
	void *data;
	const char *version;
};

bool CMPI_CopyModuleName(u32 id, char *name, size_t len);
struct umap_module *CMPI_GetModuleById(u32 id);
void *CMPI_GetModuleFuncById(u32 id);
void CMPI_StopModules(void);
int CMPI_QueryModules(void);
int CMPI_InitModules(void);
void CMPI_ExitModules(void);
int CMPI_RegisterModule(struct umap_module *m);
void CMPI_UnRegisterModule(u32 id);
/* Name a module for the log only, before (or without) registering it */
int CMPI_RegisterLogModule(u32 id, const char *name, u32 level);
void CMPI_UnRegisterLogModule(u32 id);

/* ---- devices and /proc/umap ---- */

struct cmpi_proc_item {
	char name[32];
	struct proc_dir_entry *entry;
	int (*show)(struct seq_file *m, void *v);
	ssize_t (*write)(struct file *file, const char __user *buf,
			 size_t count, loff_t *ppos);
	void *data;
};

int CMPI_RegisterDevice(struct fymedia_device *dev);
int CMPI_UnRegisterDevice(struct fymedia_device *dev);
/* show() gets the item as m->private; set ->write afterwards if needed */
struct cmpi_proc_item *CMPI_CreateProc(const char *name,
				       int (*show)(struct seq_file *, void *),
				       void *data);
void CMPI_RemoveProc(const char *name);

/* ---- helpers ---- */

/*
 * Run an ioctl handler on a kernel copy of its argument, copied in and out as
 * the command's direction says.
 */
int CMPI_UserCopy(struct file *file, unsigned int cmd, unsigned long arg,
		  int (*func)(struct file *file, unsigned int cmd, void *karg));

/* Media memory; mmz may be NULL for the unnamed zone. Free with the address. */
u32 CMPI_MmzMalloc(const char *mmz, const char *name, u32 size);
int CMPI_MmzMallocNocache(const char *mmz, const char *name, u32 *phys,
			  void **virt, u32 size);
int CMPI_MmzMallocCached(const char *mmz, const char *name, u32 *phys,
			 void **virt, u32 size);
int CMPI_MmzFree(u32 phys, void *virt);

/* ---- video buffer pools ---- */

#define VB_MAX_POOLS		256
#define VB_MAX_COMM_POOLS	16
#define VB_MAX_USER		26
#define VB_UID_MPI		14
#define VB_INVALID		(~0u)
#define POOL_OWNER_COMMON	(-1)
#define POOL_OWNER_PRIVATE	(-2)

enum vb_remap { VB_REMAP_NONE, VB_REMAP_NOCACHE, VB_REMAP_CACHED };

/* A block's handle is its pool's ID << 16 | its index */
struct vb_pool_status {
	u32 is_comm;
	u32 blk_cnt;
	u32 free_cnt;
};

struct vb_pool_info {
	u32 pool;
	u32 pool_size;
	u32 blk_size;
	u32 phys;
	u32 is_user;
	u32 virt;		/* libmpi's own, never set here */
};

/* Called when the last user of a CreatePoolExt block lets it go */
struct vb_reg_info {
	u32 mod, dev, chn;
	void (*release)(u32 mod, u32 dev, u32 chn, u32 phys);
};

int VB_CreatePool(u32 *pool, u32 cnt, u32 blk_size, const char *mmz,
		  const char *name, enum vb_remap remap);
/* Pools without memory: the caller brings the blocks */
int VB_CreatePoolExt(u32 *pool, u32 cnt, u32 is_user, s32 owner,
		     const struct vb_reg_info *reg);
int VB_CreatePoolExt2(u32 *pool, u32 cnt, u32 is_user, s32 owner);
int VB_DestroyPool(u32 pool);
u32 VB_AddBlkToPool(u32 pool, u32 phys, u32 size, u32 uid);
int VB_AddBlkToPoolExt2(u32 pool, u32 phys, void *virt, u32 size, u32 uid);
int VB_RemoveBlkFromPoolExt2(u32 pool, u32 phys, u32 uid);

u32 VB_GetBlkByPoolId(u32 pool, u32 uid);
u32 VB_GetBlkBySize(u32 size, u32 uid, const char *mmz);
u32 VB_GetBlkBySizeAndModule(u32 size, u32 uid, const char *mmz);
u32 VB_GetBlkBySizeAndPoolId(u32 pool, u32 size, u32 uid);
int VB_PutBlk(u32 pool, u32 phys);
int VB_UserAdd(u32 pool, u32 phys, u32 uid);
int VB_UserSub(u32 pool, u32 phys, u32 uid);

u32 VB_Phy2Handle(u32 phys);
u32 VB_Phy2Handle_Virt(u32 phys);
u32 VB_Handle2Phys(u32 blk);
void *VB_Handle2Kern(u32 blk);
u32 VB_Handle2BlkSize(u32 blk);
u32 VB_Handle2PoolId(u32 blk);
u32 VB_Handle2BlkId(u32 blk);
void *VB_Handle2Supplement(u32 blk);
int VB_IsSupplementSupport(u32 mask);
int VB_IsBlkValid(u32 pool, u32 phys);

int VB_GetPoolInfo(struct vb_pool_info *info);
int VB_InquirePool(u32 pool, struct vb_pool_status *st);
u32 VB_InquireUserCnt(u32 blk);
u32 VB_InquireOneUserCnt(u32 blk, u32 uid);
u32 VB_InquireBlkCnt(u32 uid, int comm_only);
int VB_InquirePoolBusyBlkCnt(u32 pool, u32 *cnt);
int VB_InquirePoolUserCnt(u32 pool, u32 uid, u32 *cnt);

/* What CMPI_GetModuleFuncById(FY_ID_VB) points to */
struct vb_export_funcs {
	u32 (*AddBlkToPool)(u32, u32, u32, u32);
	int (*CreatePool)(u32 *, u32, u32, const char *, const char *, enum vb_remap);
	int (*CreatePoolExt)(u32 *, u32, u32, s32, const struct vb_reg_info *);
	int (*DestroyPool)(u32);
	u32 (*GetBlkByPoolId)(u32, u32);
	u32 (*GetBlkBySize)(u32, u32, const char *);
	u32 (*GetBlkBySizeAndModule)(u32, u32, const char *);
	u32 (*GetBlkBySizeAndPoolId)(u32, u32, u32);
	int (*GetPoolInfo)(struct vb_pool_info *);
	u32 (*Handle2BlkId)(u32);
	u32 (*Handle2BlkSize)(u32);
	void *(*Handle2Kern)(u32);
	u32 (*Handle2Phys)(u32);
	u32 (*Handle2PoolId)(u32);
	void *(*Handle2Supplement)(u32);
	u32 (*InquireBlkCnt)(u32, int);
	u32 (*InquireOneUserCnt)(u32, u32);
	int (*InquirePool)(u32, struct vb_pool_status *);
	int (*InquirePoolBusyBlkCnt)(u32, u32 *);
	int (*InquirePoolUserCnt)(u32, u32, u32 *);
	u32 (*InquireUserCnt)(u32);
	int (*IsBlkValid)(u32, u32);
	int (*IsSupplementSupport)(u32);
	u32 (*Phy2Handle)(u32);
	int (*PutBlk)(u32, u32);
	int (*UserAdd)(u32, u32, u32);
	int (*UserSub)(u32, u32, u32);
	u32 (*Phy2Handle_Virt)(u32);
	int (*CreatePoolExt2)(u32 *, u32, u32, s32);
	int (*AddBlkToPoolExt2)(u32, u32, void *, u32, u32);
	int (*RemoveBlkFromPoolExt2)(u32, u32, u32);
};

#endif
