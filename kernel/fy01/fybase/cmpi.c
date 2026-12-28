// SPDX-License-Identifier: GPL-2.0
/* The MPP's module registry, /proc/umap and small helpers */
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>

#include "fybase_priv.h"
#include "media-mem.h"

/* ---- module registry ---- */

static LIST_HEAD(mod_list);
/* The list; taken inside the log's readers, so never held over a callback */
static DEFINE_SPINLOCK(mod_lock);
/* Changes of the list and the modules' init and exit */
static DEFINE_MUTEX(mod_mutex);

static int log_mod_init(void *data)
{
	return 0;
}

static void log_mod_exit(void)
{
}

static u32 log_mod_ver(void)
{
	return FY_VERSION_MAGIC;
}

static bool is_log_only(const struct umap_module *m)
{
	return m->init == log_mod_init;
}

struct umap_module *CMPI_GetModuleById(u32 id)
{
	struct umap_module *m, *found = NULL;
	unsigned long flags;

	spin_lock_irqsave(&mod_lock, flags);
	list_for_each_entry(m, &mod_list, list) {
		if (m->id == id) {
			found = m;
			break;
		}
	}
	spin_unlock_irqrestore(&mod_lock, flags);
	return found;
}
EXPORT_SYMBOL(CMPI_GetModuleById);

/* A copy, for the module may go as soon as the lock is dropped */
bool CMPI_CopyModuleName(u32 id, char *name, size_t len)
{
	struct umap_module *m;
	unsigned long flags;
	bool found = false;

	spin_lock_irqsave(&mod_lock, flags);
	list_for_each_entry(m, &mod_list, list) {
		if (m->id == id) {
			strscpy(name, m->name, len);
			found = true;
			break;
		}
	}
	spin_unlock_irqrestore(&mod_lock, flags);
	return found;
}

void *CMPI_GetModuleFuncById(u32 id)
{
	struct umap_module *m = CMPI_GetModuleById(id);

	return m ? m->export_funcs : NULL;
}
EXPORT_SYMBOL(CMPI_GetModuleFuncById);

void CMPI_StopModules(void)
{
	struct umap_module *m;

	mutex_lock(&mod_mutex);
	list_for_each_entry(m, &mod_list, list)
		if (m->notify)
			m->notify(MOD_NOTICE_STOP);
	mutex_unlock(&mod_mutex);
}
EXPORT_SYMBOL(CMPI_StopModules);

int CMPI_QueryModules(void)
{
	struct umap_module *m;
	int ret = 0;

	mutex_lock(&mod_mutex);
	list_for_each_entry(m, &mod_list, list) {
		enum mod_state state = MOD_STATE_BUSY;

		if (!m->query_state)
			continue;
		m->query_state(&state);
		if (state != MOD_STATE_FREE) {
			FY_LOG(FY_LOG_INFO, FY_ID_CMPI, "MOD [%s] is busy!\n", m->name);
			ret = FY_FAILURE;
			break;
		}
	}
	mutex_unlock(&mod_mutex);
	return ret;
}
EXPORT_SYMBOL(CMPI_QueryModules);

int CMPI_InitModules(void)
{
	struct umap_module *m;
	int ret = 0;

	mutex_lock(&mod_mutex);
	list_for_each_entry(m, &mod_list, list) {
		if (m->inited)
			continue;
		if (m->init(m->data) < 0) {
			FY_LOG(FY_LOG_ERR, FY_ID_CMPI, "MOD [%s] init failed!\n", m->name);
			ret = FY_FAILURE;
			break;
		}
		m->inited = 1;
	}
	mutex_unlock(&mod_mutex);
	return ret;
}
EXPORT_SYMBOL(CMPI_InitModules);

void CMPI_ExitModules(void)
{
	struct umap_module *m;

	mutex_lock(&mod_mutex);
	list_for_each_entry(m, &mod_list, list) {
		if (!m->inited)
			continue;
		m->exit();
		m->inited = 0;
		FY_LOG(FY_LOG_DEBUG, FY_ID_CMPI, "MOD [%s] exit OK!\n", m->name);
	}
	mutex_unlock(&mod_mutex);
}
EXPORT_SYMBOL(CMPI_ExitModules);

static void mod_add(struct umap_module *m)
{
	unsigned long flags;

	spin_lock_irqsave(&mod_lock, flags);
	list_add(&m->list, &mod_list);
	spin_unlock_irqrestore(&mod_lock, flags);
}

static void mod_del(struct umap_module *m)
{
	unsigned long flags;

	spin_lock_irqsave(&mod_lock, flags);
	list_del(&m->list);
	spin_unlock_irqrestore(&mod_lock, flags);
	if (is_log_only(m))
		kfree(m);
}

int CMPI_RegisterModule(struct umap_module *m)
{
	struct umap_module *old;
	int ret = FY_FAILURE;

	if (WARN_ON(!m || m->id >= FY_ID_LOG_BUTT || !m->owner || !m->init ||
		    !m->exit || !m->ver_checker))
		return FY_FAILURE;
	if (m->ver_checker() != FY_VERSION_MAGIC) {
		pr_err("fybase: module %s is of another MPP version\n", m->name);
		return FY_FAILURE;
	}

	mutex_lock(&mod_mutex);
	old = CMPI_GetModuleById(m->id);
	if (old && !is_log_only(old)) {
		pr_err("fybase: module %s: ID %u is taken by %s\n", m->name, m->id, old->name);
		goto out;
	}
	if (m->init(m->data) < 0) {
		pr_err("fybase: module %s failed to start\n", m->name);
		goto out;
	}
	if (old)
		mod_del(old);
	m->inited = 1;
	mod_add(m);
	ret = 0;
out:
	mutex_unlock(&mod_mutex);
	return ret;
}
EXPORT_SYMBOL(CMPI_RegisterModule);

void CMPI_UnRegisterModule(u32 id)
{
	struct umap_module *m;

	mutex_lock(&mod_mutex);
	m = CMPI_GetModuleById(id);
	if (m) {
		if (m->inited) {
			m->exit();
			m->inited = 0;
		}
		mod_del(m);
	}
	mutex_unlock(&mod_mutex);
}
EXPORT_SYMBOL(CMPI_UnRegisterModule);

int CMPI_RegisterLogModule(u32 id, const char *name, u32 level)
{
	struct umap_module *m;

	if (id >= FY_ID_LOG_BUTT)
		return FY_FAILURE;

	mutex_lock(&mod_mutex);
	if (!CMPI_GetModuleById(id)) {
		m = kzalloc_obj(*m);
		if (!m) {
			mutex_unlock(&mod_mutex);
			return FY_FAILURE;
		}
		m->owner = THIS_MODULE;
		strscpy(m->name, name);
		m->id = id;
		m->init = log_mod_init;
		m->exit = log_mod_exit;
		m->ver_checker = log_mod_ver;
		m->inited = 1;
		mod_add(m);
	}
	mutex_unlock(&mod_mutex);
	return CMPI_LogSetLevel(id, level);
}
EXPORT_SYMBOL(CMPI_RegisterLogModule);

void CMPI_UnRegisterLogModule(u32 id)
{
	struct umap_module *m;

	mutex_lock(&mod_mutex);
	m = CMPI_GetModuleById(id);
	if (m && is_log_only(m))
		mod_del(m);
	mutex_unlock(&mod_mutex);
}
EXPORT_SYMBOL(CMPI_UnRegisterLogModule);

/* ---- devices ---- */

int CMPI_RegisterDevice(struct fymedia_device *dev)
{
	if (!dev || dev->minor < 0 || dev->minor >= 64)
		return FY_FAILURE;
	return fymedia_register(dev);
}
EXPORT_SYMBOL(CMPI_RegisterDevice);

int CMPI_UnRegisterDevice(struct fymedia_device *dev)
{
	return fymedia_unregister(dev);
}
EXPORT_SYMBOL(CMPI_UnRegisterDevice);

/* ---- /proc/umap ---- */

static struct proc_dir_entry *proc_dir;
static struct cmpi_proc_item proc_items[48];
static DEFINE_MUTEX(proc_mutex);

static int cmpi_proc_open(struct inode *inode, struct file *file)
{
	struct cmpi_proc_item *item = pde_data(inode);

	if (!item->show)
		return -ENOSYS;
	return single_open(file, item->show, item);
}

static ssize_t cmpi_proc_write(struct file *file, const char __user *buf,
			       size_t count, loff_t *ppos)
{
	struct cmpi_proc_item *item = pde_data(file_inode(file));

	if (!item->write)
		return -ENOSYS;
	return item->write(file, buf, count, ppos);
}

static const struct proc_ops cmpi_proc_ops = {
	.proc_open	= cmpi_proc_open,
	.proc_read	= seq_read,
	.proc_write	= cmpi_proc_write,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

struct cmpi_proc_item *CMPI_CreateProc(const char *name,
				       int (*show)(struct seq_file *, void *),
				       void *data)
{
	struct cmpi_proc_item *item = NULL;
	int i;

	mutex_lock(&proc_mutex);
	for (i = 0; i < ARRAY_SIZE(proc_items); i++) {
		if (!proc_items[i].entry) {
			item = &proc_items[i];
			break;
		}
	}
	if (item) {
		strscpy(item->name, name);
		item->show = show;
		item->write = NULL;
		item->data = data;
		item->entry = proc_create_data(item->name, 0, proc_dir, &cmpi_proc_ops, item);
		if (!item->entry) {
			pr_err("fybase: cannot create /proc/umap/%s\n", name);
			item = NULL;
		}
	}
	mutex_unlock(&proc_mutex);
	return item;
}
EXPORT_SYMBOL(CMPI_CreateProc);

void CMPI_RemoveProc(const char *name)
{
	int i;

	mutex_lock(&proc_mutex);
	for (i = 0; i < ARRAY_SIZE(proc_items); i++) {
		if (proc_items[i].entry && !strcmp(proc_items[i].name, name)) {
			proc_remove(proc_items[i].entry);
			proc_items[i].entry = NULL;
			break;
		}
	}
	mutex_unlock(&proc_mutex);
}
EXPORT_SYMBOL(CMPI_RemoveProc);

int cmpi_proc_init(void)
{
	proc_dir = proc_mkdir("umap", NULL);
	return proc_dir ? 0 : -ENOMEM;
}

void cmpi_proc_exit(void)
{
	proc_remove(proc_dir);
}

/* ---- helpers ---- */

int CMPI_UserCopy(struct file *file, unsigned int cmd, unsigned long arg,
		  int (*func)(struct file *file, unsigned int cmd, void *karg))
{
	size_t size = _IOC_SIZE(cmd);
	u64 small[16] = {};
	void *buf = small;
	int ret;

	if (size > sizeof(small)) {
		buf = kzalloc(size, GFP_KERNEL);
		if (!buf)
			return -ENOMEM;
	}

	if ((_IOC_DIR(cmd) & _IOC_WRITE) &&
	    copy_from_user(buf, (void __user *)arg, size)) {
		ret = -EFAULT;
		goto out;
	}

	ret = func(file, cmd, buf);
	if (ret == -ENOIOCTLCMD)
		ret = -EINVAL;
	else if (ret >= 0 && (_IOC_DIR(cmd) & _IOC_READ) &&
		 copy_to_user((void __user *)arg, buf, size))
		ret = -EFAULT;
out:
	if (buf != small)
		kfree(buf);
	return ret;
}
EXPORT_SYMBOL(CMPI_UserCopy);

u32 CMPI_MmzMalloc(const char *mmz, const char *name, u32 size)
{
	fyl_mmb_t *mmb = fyl_mmb_alloc(name, size, 0, 0, mmz);

	return mmb ? mmb->phys_addr : 0;
}
EXPORT_SYMBOL(CMPI_MmzMalloc);

int CMPI_MmzFree(u32 phys, void *virt)
{
	fyl_mmb_t *mmb = phys ? fyl_mmb_getby_phys(phys) : NULL;

	if (!mmb)
		return FY_FAILURE;
	/* This also writes a cached mapping back, before the memory's next user */
	if (virt)
		fyl_mmb_unmap(mmb);
	return fyl_mmb_free(mmb);
}
EXPORT_SYMBOL(CMPI_MmzFree);

static int mmz_malloc_map(const char *mmz, const char *name, u32 *phys,
			  void **virt, u32 size, bool cached)
{
	fyl_mmb_t *mmb = fyl_mmb_alloc(name, size, 0, 0, mmz);

	*phys = 0;
	*virt = NULL;
	if (!mmb) {
		FY_LOG(FY_LOG_ERR, FY_ID_CMPI, "Mmz malloc failed!\n");
		return FY_FAILURE;
	}
	*virt = cached ? fyl_mmb_map2kern_cached(mmb) : fyl_mmb_map2kern(mmb);
	if (!*virt) {
		fyl_mmb_free(mmb);
		FY_LOG(FY_LOG_ERR, FY_ID_CMPI, "Mmz remap %s failed!\n",
		       cached ? "cached" : "no cache");
		return FY_FAILURE;
	}
	*phys = mmb->phys_addr;
	return 0;
}

int CMPI_MmzMallocNocache(const char *mmz, const char *name, u32 *phys,
			  void **virt, u32 size)
{
	return mmz_malloc_map(mmz, name, phys, virt, size, false);
}
EXPORT_SYMBOL(CMPI_MmzMallocNocache);

int CMPI_MmzMallocCached(const char *mmz, const char *name, u32 *phys,
			 void **virt, u32 size)
{
	return mmz_malloc_map(mmz, name, phys, virt, size, true);
}
EXPORT_SYMBOL(CMPI_MmzMallocCached);
