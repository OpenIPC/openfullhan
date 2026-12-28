/* SPDX-License-Identifier: GPL-2.0 */
/* Shared between fybase's own files */
#ifndef __FYBASE_PRIV_H__
#define __FYBASE_PRIV_H__

#include "fybase.h"

/* Minors on fy_media's major */
#define VB_MINOR	9
#define LOG_MINOR	34

int cmpi_proc_init(void);
void cmpi_proc_exit(void);

int cmpi_log_init(u32 len, bool in_mmz);
void cmpi_log_exit(void);

int vb_init(void);
void vb_exit(void);

/* /dev/vb's configuration, laid out as the SDK's VB_CONF_S */
struct vb_conf {
	u32 max_pools;
	struct {
		u32 blk_size;
		u32 blk_cnt;
		char mmz[32];
	} comm[VB_MAX_COMM_POOLS];
};

int vb_set_conf(const struct vb_conf *conf);
int vb_get_conf(struct vb_conf *conf);
int vb_set_mod_conf(u32 uid, const struct vb_conf *conf);
int vb_get_mod_conf(u32 uid, struct vb_conf *conf);
int vb_start(void);
int vb_stop(void);
int vb_start_mod(u32 uid);
int vb_stop_mod(u32 uid);

/* Pools that user space makes */
int vb_user_create(u32 *pool, u32 cnt, u32 blk_size, u32 is_comm,
		   const char *mmz, const char *name);
int vb_user_destroy(u32 pool);
int vb_user_get(u32 pool, u32 blk_size, const char *mmz, u32 *blk);
int vb_user_ref(u32 blk, bool add);
/* 0, or an error: not ready, no such pool, no such block */
int vb_check_blk(u32 blk);
bool vb_ready(void);
bool vb_pool_exists(u32 pool);

extern const struct file_operations vb_fops;

#endif
