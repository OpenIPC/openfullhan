// SPDX-License-Identifier: GPL-2.0
/* fybase: see fybase.h */
#include <linux/init.h>

#include "fybase_priv.h"

static unsigned int logbuflen = 256 * 1024;
module_param(logbuflen, uint, 0444);
MODULE_PARM_DESC(logbuflen, "length of the log buffer, rounded up to a power of two");

static unsigned int logbuffmmz;
module_param(logbuffmmz, uint, 0444);
MODULE_PARM_DESC(logbuffmmz, "allocate the log buffer in an mmz");

static int __init fybase_init(void)
{
	int ret;

	ret = cmpi_proc_init();
	if (ret)
		return ret;
	ret = cmpi_log_init(logbuflen, logbuffmmz);
	if (ret)
		goto err_proc;
	ret = vb_init();
	if (ret)
		goto err_log;
	return 0;

err_log:
	cmpi_log_exit();
err_proc:
	cmpi_proc_exit();
	return ret;
}

static void __exit fybase_exit(void)
{
	vb_exit();
	cmpi_log_exit();
	cmpi_proc_exit();
}

module_init(fybase_init);
module_exit(fybase_exit);
MODULE_DESCRIPTION("Molchip FY01 MPP base: module registry, log, video buffers");
MODULE_LICENSE("GPL");
