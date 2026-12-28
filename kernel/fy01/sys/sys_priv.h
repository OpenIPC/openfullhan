/* SPDX-License-Identifier: GPL-2.0 */
/* Shared between sys's own files */
#ifndef __FY_SYS_PRIV_H__
#define __FY_SYS_PRIV_H__

#include "sys.h"

#define sys_err(fmt, ...)	FY_LOG(FY_LOG_ERR, FY_ID_SYS, fmt, ##__VA_ARGS__)
#define SYS_ERR(code)		FY_ERR(FY_ID_SYS, FY_ERR_##code)

/* Forget every binding, but not the senders and receivers */
void sys_bind_reset(void);
/* At unload, when no module can use sys any more */
void sys_bind_free(void);
void sys_bind_show(struct seq_file *m);

int sys_memconf_init(void);
void sys_memconf_exit(void);
int sys_memconf_set(const struct mpp_chn *chn, const char *name);

#endif
