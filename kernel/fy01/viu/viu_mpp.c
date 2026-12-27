// SPDX-License-Identifier: GPL-2.0
/*
 * The viu module in the MPP: its parameters, /dev/vi and its place in fybase's
 * list of modules.
 */
#include <linux/fs.h>
#include <linux/module.h>
#include <linux/poll.h>

#include "viu_mpp.h"

uint vi_vb_source;
module_param(vi_vb_source, uint, 0644);
MODULE_PARM_DESC(vi_vb_source, "video buffers from: 0: common pools, 2: attached pools");

uint userpic_mode = 1;
module_param(userpic_mode, uint, 0644);
MODULE_PARM_DESC(userpic_mode, "userpic mode [0: scale by channel, 1: fixed size]");

uint buff_size = 0x198000;
module_param(buff_size, uint, 0644);
MODULE_PARM_DESC(buff_size, "the largest picture in bytes; read at SYS_Init");

uint admode;
module_param(admode, uint, 0644);
MODULE_PARM_DESC(admode, "set up the AD: 28xx (TP2828) or 6124; 0: do not");

/* ---- /dev/vi, for libmpi ---- */

#define IOC_SET_DEV_ATTR	_IOW('I', 0x00, struct viu_dev_attr)
#define IOC_GET_DEV_ATTR	_IOR('I', 0x02, struct viu_dev_attr)
#define IOC_BIND_CHN		_IOW('I', 0x06, struct viu_bind)
#define IOC_UNBIND_CHN		_IO('I', 0x07)
#define IOC_GET_CHN_BIND	_IOR('I', 0x08, struct viu_bind)
#define IOC_SET_CHN_ATTR	_IOW('I', 0x09, struct viu_chn_attr)
#define IOC_GET_CHN_ATTR	_IOR('I', 0x0a, struct viu_chn_attr)
#define IOC_SET_MINOR_ATTR	_IOW('I', 0x0b, struct viu_chn_attr)
#define IOC_GET_MINOR_ATTR	_IOR('I', 0x0c, struct viu_chn_attr)
#define IOC_CLEAR_MINOR_ATTR	_IOW('I', 0x0d, u32)
#define IOC_ENABLE_CHN		_IOW('I', 0x0e, u32)
#define IOC_DISABLE_CHN		_IOW('I', 0x0f, u32)
#define IOC_ENABLE_CHN_IRQ	_IO('I', 0x10)
#define IOC_DISABLE_CHN_IRQ	_IO('I', 0x11)
#define IOC_SET_DEPTH		_IOW('I', 0x12, u32)
#define IOC_GET_DEPTH		_IOWR('I', 0x13, u32)
#define IOC_GET_FRAME		_IOWR('I', 0x14, struct viu_get_frame_arg)
#define IOC_RELEASE_FRAME	_IOW('I', 0x15, struct video_frame_info)
#define IOC_SET_USER_PIC	_IOW('I', 0x16, struct viu_user_pic)
#define IOC_ENABLE_USER_PIC	_IO('I', 0x17)
#define IOC_DISABLE_USER_PIC	_IO('I', 0x18)
#define IOC_QUERY		_IOR('I', 0x21, struct viu_chn_stat)
#define IOC_BIND_FD_CHN		_IOW('I', 0x22, u32)
#define IOC_BIND_FD_DEV		_IOW('I', 0x23, u32)
#define IOC_GET_LUMA		_IOR('I', 0x2d, struct viu_luma)
#define IOC_SET_SKIP_MODE	_IOW('I', 0x2e, u32)
#define IOC_GET_SKIP_MODE	_IOR('I', 0x2f, u32)
#define IOC_ATTACH_POOL		_IOW('I', 0x36, u32)
#define IOC_DETACH_POOLS	_IO('I', 0x37)
#define IOC_DETACH_POOL		_IOW('I', 0x38, u32)
#define IOC_SET_MODE_PARAM	_IOW('I', 0x39, struct viu_mode_param)
#define IOC_GET_MODE_PARAM	_IOR('I', 0x3a, struct viu_mode_param)
#define IOC_SET_BLOCK		_IOW('I', 0x3d, struct viu_block)
#define IOC_GET_BLOCK		_IOR('I', 0x3e, struct viu_block)
#define IOC_SET_DLL		_IOW('I', 0x41, struct viu_dll_ctrl)
#define IOC_GET_DLL		_IOR('I', 0x42, struct viu_dll_status)
#define IOC_SET_EC		_IOW('I', 0x43, u32)
#define IOC_GET_EC		_IOR('I', 0x44, u32)
#define IOC_ENABLE_DEV		_IOW('I', 0x45, u32)
#define IOC_DISABLE_DEV		_IOW('I', 0x46, u32)
#define IOC_SOFT_RESET		_IO('I', 0x47)
#define IOC_GET_CHN_STATUS	_IOR('I', 0x48, u32)
#define IOC_QUERY_MINOR		_IOR('I', 0x49, struct viu_chn_stat)
#define IOC_SET_VB_CNT		_IOW('I', 0x4a, u32)
#define IOC_ADV			_IOWR('I', 0xfe, u32[2])

struct viu_get_frame_arg {
	struct video_frame_info frame;
	s32 ms;
	u32 master;
};
static_assert(sizeof(struct viu_get_frame_arg) == 0x98);

/* Only the delay is used */
struct viu_dll_ctrl {
	u32 unused[7];
	u32 delay;
};

struct viu_dll_status {
	u32 unused[7];
	u32 delay;
	u32 unused2[4];
};

/* What a file is for; private_data is this as a number, 0 before it is set */
#define FILE_BOUND		BIT(16)
#define FILE_NO_CHN		0xff

static int bind_file(struct file *file, unsigned int cmd, u32 id)
{
	unsigned long val;

	if (cmd == IOC_BIND_FD_CHN) {
		if (id >= VIU_MAX_CHN)
			return VIU_ERR(INVALID_CHNID);
		val = FILE_BOUND | id / VIU_MAX_WAY << 8 | id;
	} else {
		if (id >= VIU_MAX_DEV)
			return VIU_ERR(INVALID_DEVID);
		val = FILE_BOUND | id << 8 | FILE_NO_CHN;
	}
	return cmpxchg(&file->private_data, NULL, (void *)val) ? VIU_ERR(BINDED) : 0;
}

/* With viu_mutex held */
static int viu_config_ioctl(unsigned int cmd, u32 dev, u32 chn, void *arg)
{
	struct viu_dll_ctrl *dll = arg;
	struct viu_dll_status *dll_status = arg;
	u32 *val = arg;

	if (cmd == IOC_SET_MODE_PARAM)
		return viu_set_mode_param(arg);
	if (cmd == IOC_GET_MODE_PARAM) {
		viu_get_mode_param(arg);
		return 0;
	}
	if (!viu_ready())
		return VIU_ERR(SYS_NOTREADY);

	switch (cmd) {
	case IOC_SET_DEV_ATTR:
		return viu_set_dev_attr(dev, arg);
	case IOC_GET_DEV_ATTR:
		return viu_get_dev_attr(dev, arg);
	case IOC_ENABLE_DEV:
		return viu_enable_dev(*val);
	case IOC_DISABLE_DEV:
		return viu_disable_dev(*val);
	case IOC_SET_DLL:
		return viu_set_delay(dev, dll->delay);
	case IOC_GET_DLL:
		return viu_get_delay(dev, &dll_status->delay);
	case IOC_BIND_CHN:
		return viu_bind_chn(chn, arg);
	case IOC_UNBIND_CHN:
		return viu_unbind_chn(chn);
	case IOC_GET_CHN_BIND:
		return viu_get_chn_bind(chn, arg);
	case IOC_SET_CHN_ATTR:
		return viu_set_chn_attr(chn, VIU_LLD_OPT_MASTER, arg);
	case IOC_GET_CHN_ATTR:
		return viu_get_chn_attr(chn, VIU_LLD_OPT_MASTER, arg);
	case IOC_SET_MINOR_ATTR:
		return viu_set_chn_attr(chn, VIU_LLD_OPT_SLAVE, arg);
	case IOC_GET_MINOR_ATTR:
		return viu_get_chn_attr(chn, VIU_LLD_OPT_SLAVE, arg);
	case IOC_CLEAR_MINOR_ATTR:
		return viu_clear_minor(chn);
	case IOC_ENABLE_CHN:
		return viu_enable_chn(*val);
	case IOC_DISABLE_CHN:
		return viu_disable_chn(*val);
	case IOC_ENABLE_CHN_IRQ:
		return viu_set_chn_irq(chn, true);
	case IOC_DISABLE_CHN_IRQ:
		return viu_set_chn_irq(chn, false);
	case IOC_SET_USER_PIC:
		return viu_userpic_set(arg);
	case IOC_ENABLE_USER_PIC:
		return viu_enable_userpic(chn, true);
	case IOC_DISABLE_USER_PIC:
		return viu_enable_userpic(chn, false);
	case IOC_QUERY:
		return viu_query(chn, VIU_LLD_OPT_MASTER, arg);
	case IOC_QUERY_MINOR:
		return viu_query(chn, VIU_LLD_OPT_SLAVE, arg);
	case IOC_GET_CHN_STATUS:
		return viu_get_chn_status(chn, val);
	case IOC_GET_LUMA:
		return viu_get_luma(chn, arg);
	case IOC_SET_SKIP_MODE:
		return viu_set_skip_mode(chn, *val);
	case IOC_GET_SKIP_MODE:
		return viu_get_skip_mode(chn, val);
	case IOC_ATTACH_POOL:
		return viu_attach_pool(chn, *val);
	case IOC_DETACH_POOLS:
		return viu_detach_pool(chn, VB_INVALID, true);
	case IOC_DETACH_POOL:
		return viu_detach_pool(chn, *val, false);
	case IOC_SET_BLOCK:
		return viu_set_block(chn, arg);
	case IOC_GET_BLOCK:
		return viu_get_block(chn, arg);
	case IOC_SET_EC:
		return viu_set_ec(*val);
	case IOC_GET_EC:
		*val = viu_get_ec();
		return 0;
	case IOC_SOFT_RESET:
		return viu_cmd(VIU_CMD_SOFT_RESET, NULL);
	case IOC_SET_VB_CNT:
		return viu_set_vb_cnt(chn, *val);
	case IOC_ADV:
		return 0;
	default:
		viu_log(ERR, "unknown command 0x%08x", cmd);
		return VIU_ERR(NOT_SUPPORT);
	}
}

static int viu_do_ioctl(struct file *file, unsigned int cmd, void *arg)
{
	unsigned long bound = (unsigned long)READ_ONCE(file->private_data);
	u32 chn = bound & 0xff, dev = bound >> 8 & 0xff;
	struct viu_get_frame_arg *get = arg;
	int ret;

	if (cmd == IOC_BIND_FD_CHN || cmd == IOC_BIND_FD_DEV)
		return bind_file(file, cmd, *(u32 *)arg);
	if (!bound)
		return VIU_ERR(NOTBIND);

	switch (cmd) {
	/* Without the mutex: the first one waits */
	case IOC_GET_FRAME:
		return viu_get_frame(chn, &get->frame, get->ms, get->master);
	case IOC_RELEASE_FRAME:
		return viu_release_frame(chn, arg);
	case IOC_SET_DEPTH:
		return viu_set_depth(chn, *(u32 *)arg);
	case IOC_GET_DEPTH:
		return viu_get_depth(chn, arg);
	default:
		mutex_lock(&viu_mutex);
		ret = viu_config_ioctl(cmd, dev, chn, arg);
		mutex_unlock(&viu_mutex);
		return ret;
	}
}

static long viu_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return CMPI_UserCopy(file, cmd, arg, viu_do_ioctl);
}

static int viu_open(struct inode *inode, struct file *file)
{
	file->private_data = NULL;
	return 0;
}

/* As in viu.ko: never ready */
static __poll_t viu_poll(struct file *file, poll_table *wait)
{
	return 0;
}

static const struct file_operations viu_fops = {
	.owner = THIS_MODULE,
	.open = viu_open,
	.unlocked_ioctl = viu_ioctl,
	.poll = viu_poll,
};

static struct fymedia_device viu_device = {
	.minor = FY_ID_VIU,
	.devfs_name = "vi",
	.owner = THIS_MODULE,
	.fops = &viu_fops,
};

/* ---- the MPP's module ---- */

static int viu_mod_init(void *data)
{
	int ret;

	mutex_lock(&viu_mutex);
	ret = viu_drv_init();
	mutex_unlock(&viu_mutex);
	return ret;
}

static void viu_mod_exit(void)
{
	mutex_lock(&viu_mutex);
	viu_drv_exit();
	mutex_unlock(&viu_mutex);
}

static u32 viu_mod_version(void)
{
	return FY_VERSION_MAGIC;
}

static struct umap_module viu_module = {
	.owner = THIS_MODULE,
	.name = "vi",
	.id = FY_ID_VIU,
	.init = viu_mod_init,
	.exit = viu_mod_exit,
	.ver_checker = viu_mod_version,
};

static int __init viu_mpp_init(void)
{
	struct cmpi_proc_item *proc;
	int ret = mc_viu_init();

	if (ret)
		return ret;
	viu_drv_setup();

	ret = -EBUSY;
	if (CMPI_RegisterModule(&viu_module))
		goto err_lld;
	proc = CMPI_CreateProc("vi", viu_proc_show, NULL);
	if (!proc)
		goto err_module;
	proc->write = viu_proc_write;
	if (CMPI_RegisterDevice(&viu_device))
		goto err_proc;
	return 0;

err_proc:
	CMPI_RemoveProc("vi");
err_module:
	CMPI_UnRegisterModule(FY_ID_VIU);
err_lld:
	mc_viu_exit();
	return ret;
}

static void __exit viu_mpp_exit(void)
{
	CMPI_UnRegisterDevice(&viu_device);
	CMPI_RemoveProc("vi");
	CMPI_UnRegisterModule(FY_ID_VIU);
	/* Without a SYS_Exit before */
	viu_mod_exit();
	mc_viu_exit();
}

module_init(viu_mpp_init);
module_exit(viu_mpp_exit);
