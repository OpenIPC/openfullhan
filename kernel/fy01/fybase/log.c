// SPDX-License-Identifier: GPL-2.0
/*
 * The MPP's log: a ring of entries that the modules and libmpi write and
 * /dev/logfy hands out as text, one entry a read. Works like Android's logger.
 */
#include <linux/log2.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/poll.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/timekeeping.h>
#include <linux/uaccess.h>
#include <linux/uio.h>
#include <linux/wait.h>

#include "fybase_priv.h"

#define LOG_NAME	"logfy"
#define LOG_MAX_TEXT	1024
#define LOG_PREFIX_MAX	96

struct log_entry {
	u16 len;		/* of the text after this header */
	u16 hdr_size;
	u16 level;
	u16 mod;
	s32 pid;
	s32 tid;
	u32 sec;
	u32 usec;
};

struct log_reader {
	struct mutex lock;
	u32 pos;
	char text[LOG_MAX_TEXT];
	char out[LOG_PREFIX_MAX + LOG_MAX_TEXT];
};

/* What /dev/logfy's level ioctls take */
struct log_level_arg {
	u32 mod;		/* or, if out of range, the name below; "all" too */
	u32 level;
	char name[16];
};

#define LOG_IOC_SET_LEVEL	0
#define LOG_IOC_GET_LEVEL	1
#define LOG_IOC_GET_SIZE	_IO('L', 4)
#define LOG_IOC_FLUSH		_IO('L', 5)
#define LOG_IOC_GET_VERSION	_IO('L', 6)
#define LOG_VERSION		0x201

/*
 * head and wpos count bytes and run on; a power-of-two size turns them into
 * places in buf. A reader whose place has been overwritten goes on at head.
 */
static struct {
	spinlock_t lock;
	wait_queue_head_t wq;
	char *buf;
	u32 size;
	u32 head;
	u32 wpos;
	u32 phys;		/* if buf is in an mmz */
	char text[LOG_MAX_TEXT];
} ring = {
	.lock = __SPIN_LOCK_UNLOCKED(ring.lock),
	.wq = __WAIT_QUEUE_HEAD_INITIALIZER(ring.wq),
};

static u8 log_level[FY_ID_LOG_BUTT];

static void ring_write(u32 pos, const void *src, u32 len)
{
	u32 at = pos & (ring.size - 1);
	u32 n = min(len, ring.size - at);

	memcpy(ring.buf + at, src, n);
	memcpy(ring.buf, src + n, len - n);
}

static void ring_read(u32 pos, void *dst, u32 len)
{
	u32 at = pos & (ring.size - 1);
	u32 n = min(len, ring.size - at);

	memcpy(dst, ring.buf + at, n);
	memcpy(dst + n, ring.buf, len - n);
}

/* Call with ring.lock held */
static void ring_add(struct log_entry *e, const char *text)
{
	u32 need = sizeof(*e) + e->len;

	while (ring.wpos + need - ring.head >= ring.size) {
		struct log_entry old;

		ring_read(ring.head, &old, sizeof(old));
		ring.head += sizeof(old) + old.len;
	}
	ring_write(ring.wpos, e, sizeof(*e));
	ring_write(ring.wpos + sizeof(*e), text, e->len);
	ring.wpos += need;
}

static void entry_init(struct log_entry *e, u32 level, u32 mod)
{
	struct timespec64 ts;

	ktime_get_real_ts64(&ts);
	*e = (struct log_entry) {
		.hdr_size = sizeof(*e),
		.level = level,
		.mod = mod,
		.pid = task_tgid_nr(current),
		.tid = task_pid_nr(current),
		.sec = ts.tv_sec,
		.usec = ts.tv_nsec / NSEC_PER_USEC,
	};
}

int FY_LOG(int level, u32 mod, const char *fmt, ...)
{
	struct log_entry e;
	unsigned long flags;
	va_list args;

	if (mod >= FY_ID_LOG_BUTT || level > READ_ONCE(log_level[mod]))
		return 0;

	entry_init(&e, level, mod);
	spin_lock_irqsave(&ring.lock, flags);
	if (ring.buf) {
		va_start(args, fmt);
		e.len = vscnprintf(ring.text, sizeof(ring.text), fmt, args);
		va_end(args);
		ring_add(&e, ring.text);
	}
	spin_unlock_irqrestore(&ring.lock, flags);
	wake_up_interruptible(&ring.wq);
	return e.len;
}
EXPORT_SYMBOL(FY_LOG);

int CMPI_LogSetLevel(u32 mod, u32 level)
{
	if (mod >= FY_ID_LOG_BUTT || level > FY_LOG_DEBUG)
		return FY_FAILURE;
	WRITE_ONCE(log_level[mod], level);
	return 0;
}

int CMPI_LogGetLevel(u32 mod, u32 *level)
{
	if (mod >= FY_ID_LOG_BUTT || !level)
		return FY_FAILURE;
	*level = READ_ONCE(log_level[mod]);
	return 0;
}

static int set_level_by_name(const char *name, u32 level)
{
	char mod[MAX_MOD_NAME];
	int i;

	if (level > FY_LOG_DEBUG)
		return -EINVAL;
	if (!strcmp(name, "all")) {
		memset(log_level, level, sizeof(log_level));
		return 0;
	}
	for (i = 0; i < FY_ID_LOG_BUTT; i++) {
		if (CMPI_CopyModuleName(i, mod, sizeof(mod)) && !strcmp(mod, name))
			return CMPI_LogSetLevel(i, level);
	}
	return -EINVAL;
}

/* Forget what is in the ring; its readers follow by themselves */
static void ring_flush(void)
{
	spin_lock_irq(&ring.lock);
	ring.head = ring.wpos;
	spin_unlock_irq(&ring.lock);
}

/* ---- /dev/logfy ---- */

static int logger_open(struct inode *inode, struct file *file)
{
	struct log_reader *r;

	file->private_data = NULL;
	if (file->f_mode & FMODE_READ) {
		r = kvzalloc_obj(*r);
		if (!r)
			return -ENOMEM;
		mutex_init(&r->lock);
		spin_lock_irq(&ring.lock);
		r->pos = ring.head;
		spin_unlock_irq(&ring.lock);
		file->private_data = r;
	}
	return nonseekable_open(inode, file);
}

static int logger_release(struct inode *inode, struct file *file)
{
	kvfree(file->private_data);
	return 0;
}

/* Call with ring.lock held */
static bool reader_has_entry(struct log_reader *r)
{
	if ((s32)(r->pos - ring.head) < 0)
		r->pos = ring.head;
	return r->pos != ring.wpos;
}

static bool log_readable(struct log_reader *r)
{
	bool ret;

	spin_lock_irq(&ring.lock);
	ret = reader_has_entry(r);
	spin_unlock_irq(&ring.lock);
	return ret;
}

static ssize_t logger_read(struct file *file, char __user *buf, size_t count,
			   loff_t *ppos)
{
	struct log_reader *r = file->private_data;
	struct log_entry e;
	char mod[MAX_MOD_NAME];
	struct tm tm;
	ssize_t ret;
	int n;

	if (mutex_lock_interruptible(&r->lock))
		return -EINTR;
	for (;;) {
		spin_lock_irq(&ring.lock);
		if (reader_has_entry(r))
			break;
		spin_unlock_irq(&ring.lock);

		mutex_unlock(&r->lock);
		if (file->f_flags & O_NONBLOCK)
			return -EAGAIN;
		if (wait_event_interruptible(ring.wq, log_readable(r)))
			return -EINTR;
		if (mutex_lock_interruptible(&r->lock))
			return -EINTR;
	}
	ring_read(r->pos, &e, sizeof(e));
	if (count < sizeof(e) + e.len) {
		spin_unlock_irq(&ring.lock);
		ret = -EINVAL;
		goto out;
	}
	ring_read(r->pos + sizeof(e), r->text, e.len);
	r->pos += sizeof(e) + e.len;
	spin_unlock_irq(&ring.lock);

	time64_to_tm(e.sec, 0, &tm);
	if (!CMPI_CopyModuleName(e.mod, mod, sizeof(mod)))
		strscpy(mod, "(null)");
	n = scnprintf(r->out, LOG_PREFIX_MAX,
		      "<%d>[%6s][%04ld-%02d-%02d %02d:%02d:%02d.%06d] ",
		      e.level, mod, tm.tm_year + 1900, tm.tm_mon + 1,
		      tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, e.usec);
	memcpy(r->out + n, r->text, e.len);
	/* The prefix is longer than the header that count was checked against */
	ret = min_t(size_t, n + e.len, count);
	if (copy_to_user(buf, r->out, ret))
		ret = -EFAULT;
out:
	mutex_unlock(&r->lock);
	return ret;
}

/* One entry a call: a byte with the level, one with the module, the text */
static ssize_t logger_write_iter(struct kiocb *iocb, struct iov_iter *from)
{
	size_t len = iov_iter_count(from);
	struct log_entry e;
	u8 head[2];
	char *text;

	if (len < sizeof(head) || !copy_from_iter_full(head, sizeof(head), from))
		return -EFAULT;
	len = min_t(size_t, len - sizeof(head), LOG_MAX_TEXT);
	if (!len || head[1] >= FY_ID_LOG_BUTT || head[0] > READ_ONCE(log_level[head[1]]))
		return 0;

	text = kmalloc(len, GFP_KERNEL);
	if (!text)
		return -ENOMEM;
	if (!copy_from_iter_full(text, len, from)) {
		kfree(text);
		return -EFAULT;
	}

	entry_init(&e, head[0], head[1]);
	e.len = len;
	spin_lock_irq(&ring.lock);
	ring_add(&e, text);
	spin_unlock_irq(&ring.lock);
	wake_up_interruptible(&ring.wq);
	kfree(text);
	return len;
}

static __poll_t logger_poll(struct file *file, poll_table *wait)
{
	struct log_reader *r = file->private_data;
	__poll_t mask = EPOLLOUT | EPOLLWRNORM;

	if (!r)
		return mask;
	poll_wait(file, &ring.wq, wait);
	if (log_readable(r))
		mask |= EPOLLIN | EPOLLRDNORM;
	return mask;
}

static long logger_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *uarg = (void __user *)arg;
	struct log_level_arg a;
	char name[MAX_MOD_NAME];

	switch (cmd) {
	case LOG_IOC_SET_LEVEL:
		if (!(file->f_mode & FMODE_WRITE))
			return -EBADF;
		if (copy_from_user(&a, uarg, sizeof(a)))
			return -EFAULT;
		if (a.mod < FY_ID_LOG_BUTT)
			return CMPI_LogSetLevel(a.mod, a.level) ? -EINVAL : 0;
		a.name[sizeof(a.name) - 1] = 0;
		return set_level_by_name(a.name, a.level);
	case LOG_IOC_GET_LEVEL:
		if (copy_from_user(&a, uarg, sizeof(a)))
			return -EFAULT;
		if (CMPI_LogGetLevel(a.mod, &a.level))
			return -EINVAL;
		if (CMPI_CopyModuleName(a.mod, name, sizeof(name)))
			strscpy_pad(a.name, name);
		return copy_to_user(uarg, &a, sizeof(a)) ? -EFAULT : 0;
	case LOG_IOC_GET_SIZE:
		return ring.size;
	case LOG_IOC_FLUSH:
		if (!(file->f_mode & FMODE_WRITE))
			return -EBADF;
		ring_flush();
		return 0;
	case LOG_IOC_GET_VERSION:
		return LOG_VERSION;
	}
	return -EOPNOTSUPP;
}

static const struct file_operations logger_fops = {
	.owner		= THIS_MODULE,
	.open		= logger_open,
	.release	= logger_release,
	.read		= logger_read,
	.write_iter	= logger_write_iter,
	.poll		= logger_poll,
	.unlocked_ioctl	= logger_ioctl,
};

static struct fymedia_device log_dev = {
	.devfs_name	= LOG_NAME,
	.minor		= LOG_MINOR,
	.owner		= THIS_MODULE,
	.fops		= &logger_fops,
};

/* ---- /proc/umap/logfy ---- */

static int log_proc_show(struct seq_file *m, void *v)
{
	char name[MAX_MOD_NAME];
	int i;

	seq_puts(m, "\n[LOG] Version:[openfullhan]\n\n");
	seq_puts(m, "-----LOG BUFFER STATE----------------------------------------------------------\n");
	seq_puts(m, "MaxLen  WritePos\n");
	seq_printf(m, "%3d(KB) %8d\n\n", ring.size >> 10, READ_ONCE(ring.wpos) & (ring.size - 1));
	seq_puts(m, "-----CURRENT LOG LEVEL---------------------------------------------------------\n");
	for (i = 0; i < FY_ID_LOG_BUTT; i++) {
		if (CMPI_CopyModuleName(i, name, sizeof(name)))
			seq_printf(m, "%s\t:  %d\n", name, log_level[i]);
	}
	return 0;
}

/* "vb=6;sys=4", "all=3" or "clear"; what is right in it is done even if not all is */
static ssize_t log_proc_write(struct file *file, const char __user *buf,
			      size_t count, loff_t *ppos)
{
	char line[65], *p = line, *cmd, *val;
	ssize_t ret = count;
	unsigned int level;

	if (!count || count >= sizeof(line))
		return -EINVAL;
	if (copy_from_user(line, buf, count))
		return -EFAULT;
	line[count] = 0;
	line[strcspn(line, "\n")] = 0;

	while ((cmd = strsep(&p, ";"))) {
		val = cmd;
		cmd = strsep(&val, "=");
		cmd = strim(cmd);
		if (!*cmd)
			continue;
		if (!val) {
			if (strncmp(cmd, "clea", 4))
				ret = -EINVAL;
			else
				ring_flush();
			continue;
		}
		/* libmpi's "wait=" is for itself */
		if (!strcmp(cmd, "wait"))
			continue;
		if (kstrtouint(strim(val), 10, &level) || set_level_by_name(cmd, level))
			ret = -EINVAL;
	}
	return ret;
}

static void log_free(void)
{
	void *buf;

	spin_lock_irq(&ring.lock);
	buf = ring.buf;
	ring.buf = NULL;
	spin_unlock_irq(&ring.lock);

	if (ring.phys)
		CMPI_MmzFree(ring.phys, buf);
	else
		kvfree(buf);
}

int cmpi_log_init(u32 len, bool in_mmz)
{
	struct cmpi_proc_item *item;
	u32 size, phys = 0;
	void *buf;

	memset(log_level, FY_LOG_ERR, sizeof(log_level));

	/* Room for a few of the longest entries at least */
	size = roundup_pow_of_two(clamp(len, SZ_4K, SZ_16M));
	if (!in_mmz)
		buf = kvzalloc(size, GFP_KERNEL);
	else if (CMPI_MmzMallocCached(NULL, LOG_NAME, &phys, &buf, size))
		buf = NULL;
	if (!buf)
		return -ENOMEM;

	spin_lock_irq(&ring.lock);
	ring.buf = buf;
	ring.size = size;
	ring.phys = phys;
	ring.head = ring.wpos = 0;
	spin_unlock_irq(&ring.lock);

	if (CMPI_RegisterDevice(&log_dev))
		goto err_buf;
	item = CMPI_CreateProc(LOG_NAME, log_proc_show, NULL);
	if (!item)
		goto err_dev;
	item->write = log_proc_write;
	pr_info("fybase: %u KB log in %s\n", size >> 10, in_mmz ? "mmz" : "kernel memory");
	return 0;

err_dev:
	CMPI_UnRegisterDevice(&log_dev);
err_buf:
	log_free();
	return -ENODEV;
}

void cmpi_log_exit(void)
{
	CMPI_RemoveProc(LOG_NAME);
	CMPI_UnRegisterDevice(&log_dev);
	log_free();
}
