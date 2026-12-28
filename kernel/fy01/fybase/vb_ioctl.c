// SPDX-License-Identifier: GPL-2.0
/* /dev/vb, for libmpi's FY_MPI_VB_ functions */
#include <linux/build_bug.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include "fybase_priv.h"

struct vb_ioc_arg {
	u32 pool;
	u32 blk_size;
	u32 blk_cnt;
	u32 blk;
	u32 is_comm;
	char mmz[33];
	u32 reserved;
	u32 phys;
};
static_assert(sizeof(struct vb_ioc_arg) == 0x40);

struct vb_ioc_ex_arg {
	u32 pool;
	u32 blk_size;
	u32 blk_cnt;
	u32 blk;
	u32 is_comm;
	char mmz[33];
	char mmb[17];
	u32 reserved[2];
};
static_assert(sizeof(struct vb_ioc_ex_arg) == 0x50);

struct vb_ioc_mod_conf {
	u32 uid;
	struct vb_conf conf;
};
static_assert(sizeof(struct vb_ioc_mod_conf) == 0x288);
static_assert(sizeof(struct vb_pool_info) == 0x18);

#define VB_IOC_CREATE		_IOWR('B', 1, struct vb_ioc_arg)
#define VB_IOC_DESTROY		_IOWR('B', 2, u32)
#define VB_IOC_GETBLK		_IOWR('B', 3, struct vb_ioc_arg)
#define VB_IOC_RELBLK		_IOWR('B', 4, u32)
#define VB_IOC_H2PHYS		_IOWR('B', 5, u32)
#define VB_IOC_H2POOL		_IOWR('B', 6, u32)
#define VB_IOC_USER_CNT		_IOWR('B', 7, u32)
#define VB_IOC_INIT		_IO('B', 8)
#define VB_IOC_EXIT		_IO('B', 9)
#define VB_IOC_GET_CONF		_IOR('B', 10, struct vb_conf)
#define VB_IOC_SET_CONF		_IOW('B', 11, struct vb_conf)
#define VB_IOC_POOL_INFO	_IOWR('B', 12, struct vb_pool_info)
#define VB_IOC_POOL_USED	_IOWR('B', 13, u32)
#define VB_IOC_INIT_MOD		_IOW('B', 14, u32)
#define VB_IOC_EXIT_MOD		_IOW('B', 15, u32)
#define VB_IOC_GET_MOD_CONF	_IOWR('B', 16, struct vb_ioc_mod_conf)
#define VB_IOC_SET_MOD_CONF	_IOW('B', 17, struct vb_ioc_mod_conf)
/* The Ex functions of libmpi, for other processes than the one that did INIT */
#define VB_IOC_CREATE_EX	_IOW('B', 20, struct vb_ioc_ex_arg)
#define VB_IOC_GETBLK_EX	_IOW('B', 22, struct vb_ioc_arg)
#define VB_IOC_RELBLK_EX	_IOW('B', 23, u32)
#define VB_IOC_H2PHYS_EX	_IOW('B', 26, u32)
#define VB_IOC_CREATE_VIRT	_IOWR('B', 27, struct vb_ioc_arg)
#define VB_IOC_ADD_BLK		_IOWR('B', 28, struct vb_ioc_arg)
#define VB_IOC_ADD_USER		_IOWR('B', 29, u32)
#define VB_IOC_SUB_USER		_IOWR('B', 30, u32)

union vb_ioc_any {
	u32 val;
	struct vb_ioc_arg arg;
	struct vb_ioc_ex_arg ex;
	struct vb_pool_info info;
	struct vb_conf conf;
	struct vb_ioc_mod_conf mod;
};

#define VB_ERR(code)	FY_ERR(FY_ID_VB, FY_ERR_##code)

static int vb_create_virt(struct vb_ioc_arg *a)
{
	static const struct vb_reg_info reg = { .mod = FY_ID_USR };

	return VB_CreatePoolExt(&a->pool, a->blk_cnt, 1, POOL_OWNER_PRIVATE, &reg);
}

static int vb_add_blk(struct vb_ioc_arg *a)
{
	if (a->pool >= VB_MAX_POOLS || !a->phys || !a->blk_size)
		return VB_ERR(ILLEGAL_PARAM);
	if (!vb_pool_exists(a->pool))
		return VB_ERR(UNEXIST);
	a->blk = VB_AddBlkToPool(a->pool, a->phys, a->blk_size, VB_UID_MPI);
	return a->blk == VB_INVALID ? VB_ERR(NOBUF) : 0;
}

/* Returns the ioctl's result; *out is how much of k to give back */
static int vb_do_ioctl(unsigned int cmd, union vb_ioc_any *k, size_t *out)
{
	int ret;

	*out = 0;
	switch (cmd) {
	case VB_IOC_CREATE:
		*out = sizeof(k->arg);
		k->arg.mmz[sizeof(k->arg.mmz) - 1] = 0;
		return vb_user_create(&k->arg.pool, k->arg.blk_cnt, k->arg.blk_size,
				      k->arg.is_comm, k->arg.mmz, "UserPool");
	case VB_IOC_CREATE_EX:
		*out = sizeof(k->ex);
		k->ex.mmz[sizeof(k->ex.mmz) - 1] = 0;
		k->ex.mmb[sizeof(k->ex.mmb) - 1] = 0;
		return vb_user_create(&k->ex.pool, k->ex.blk_cnt, k->ex.blk_size,
				      k->ex.is_comm, k->ex.mmz, k->ex.mmb);
	case VB_IOC_CREATE_VIRT:
		*out = sizeof(k->arg);
		return vb_create_virt(&k->arg);
	case VB_IOC_DESTROY:
		return vb_user_destroy(k->val);
	case VB_IOC_GETBLK:
	case VB_IOC_GETBLK_EX:
		*out = sizeof(k->arg);
		k->arg.mmz[sizeof(k->arg.mmz) - 1] = 0;
		return vb_user_get(k->arg.pool, k->arg.blk_size, k->arg.mmz, &k->arg.blk);
	case VB_IOC_ADD_BLK:
		*out = sizeof(k->arg);
		return vb_add_blk(&k->arg);
	case VB_IOC_RELBLK:
	case VB_IOC_RELBLK_EX:
	case VB_IOC_SUB_USER:
		return vb_user_ref(k->val, false);
	case VB_IOC_ADD_USER:
		return vb_user_ref(k->val, true);
	case VB_IOC_H2PHYS:
	case VB_IOC_H2PHYS_EX:
		*out = sizeof(k->val);
		ret = vb_check_blk(k->val);
		k->val = ret ? 0 : VB_Handle2Phys(k->val);
		return ret == VB_ERR(NOTREADY) || !ret ? ret : FY_FAILURE;
	case VB_IOC_H2POOL:
		if (vb_check_blk(k->val))
			return FY_FAILURE;
		*out = sizeof(k->val);
		k->val >>= 16;
		return 0;
	case VB_IOC_USER_CNT:
		if (vb_check_blk(k->val))
			return FY_FAILURE;
		*out = sizeof(k->val);
		k->val = VB_InquireUserCnt(k->val);
		return 0;
	case VB_IOC_POOL_USED:
		if (VB_InquirePoolUserCnt(k->val, VB_UID_MPI, &k->val))
			return FY_FAILURE;
		*out = sizeof(k->val);
		return 0;
	case VB_IOC_POOL_INFO:
		*out = sizeof(k->info);
		return VB_GetPoolInfo(&k->info);
	case VB_IOC_INIT:
		return vb_start();
	case VB_IOC_EXIT:
		return vb_stop();
	case VB_IOC_SET_CONF:
		return vb_set_conf(&k->conf);
	case VB_IOC_GET_CONF:
		ret = vb_get_conf(&k->conf);
		*out = ret ? 0 : sizeof(k->conf);
		return ret;
	case VB_IOC_INIT_MOD:
		return vb_start_mod(k->val);
	case VB_IOC_EXIT_MOD:
		return vb_stop_mod(k->val);
	case VB_IOC_SET_MOD_CONF:
		return vb_set_mod_conf(k->mod.uid, &k->mod.conf);
	case VB_IOC_GET_MOD_CONF:
		ret = vb_get_mod_conf(k->mod.uid, &k->mod.conf);
		*out = ret ? 0 : sizeof(k->mod);
		return ret;
	}
	FY_LOG(FY_LOG_ERR, FY_ID_VB, "ioctl cmd[%x] does NOT exist!\n", cmd);
	return FY_FAILURE;
}

static long vb_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *uarg = (void __user *)arg;
	union vb_ioc_any *k;
	size_t out;
	int ret;

	if (_IOC_SIZE(cmd) > sizeof(*k))
		return FY_FAILURE;
	k = kzalloc_obj(*k);
	if (!k)
		return -ENOMEM;
	if ((_IOC_DIR(cmd) & _IOC_WRITE) && copy_from_user(k, uarg, _IOC_SIZE(cmd))) {
		ret = -EFAULT;
	} else {
		ret = vb_do_ioctl(cmd, k, &out);
		if (out && copy_to_user(uarg, k, out))
			ret = -EFAULT;
	}
	kfree(k);
	return ret;
}

const struct file_operations vb_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= vb_ioctl,
};
