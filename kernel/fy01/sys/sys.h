/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The system module of Molchip's MPP on FY01: starting and stopping the
 * modules, which channel feeds which, the media clock, and which memory zone
 * each channel uses.
 *
 * Molchip ships sys.ko without source. This is new code with the same
 * interface, for the other MPP modules and for the SDK's libmpi (/dev/sys).
 */
#ifndef __FY_SYS_H__
#define __FY_SYS_H__

#include <linux/types.h>

#include "fybase.h"

/* Module IDs, as in the SDK's fy_common.h */
#define FY_ID_VDEC		5
#define FY_ID_VPSS		7
#define FY_ID_VOU		15
#define FY_ID_VIU		16
#define FY_ID_BUTT		63

#define SYS_MMZ_NAME_LEN	33	/* with the NUL */

/* The SDK's MPP_CHN_S */
struct mpp_chn {
	u32 mod;
	u32 dev;
	u32 chn;
};

#define BIND_MAX_DEST		8

/* The channels that one channel feeds, the newest first */
struct mpp_bind_dest {
	u32 cnt;
	struct mpp_chn chn[BIND_MAX_DEST];
};

#define MPP_DATA_BUTT		5	/* the largest data type taken */

/* What a sender and a receiver tell each other about their data */
#define BIND_FORMAT_LEN		64

struct bind_sender_info {
	u32 mod;
	u32 max_dev;
	u32 max_chn;
	/* Optional: the channel's destinations are now these */
	void (*notify)(u32 dev, u32 chn, struct mpp_bind_dest *dest);
	/* Optional: the data type and format the channel sends */
	void (*get_format)(u32 dev, u32 chn, u32 *type, void *format);
};

struct bind_receiver_info {
	u32 mod;
	u32 max_dev;
	u32 max_chn;
	int (*send)(u32 dev, u32 chn, u32 block, u32 type, void *data);
	/* Optional; the MPP never calls it */
	void (*reset)(u32 dev, u32 chn, void *priv);
	/* Optional: 0 if the channel can take this */
	int (*check_format)(u32 dev, u32 chn, u32 type, void *format);
};

int SYS_BIND_RegisterSender(const struct bind_sender_info *info);
int SYS_BIND_UnRegisterSender(u32 mod);
int SYS_BIND_RegisterReceiver(const struct bind_receiver_info *info);
int SYS_BIND_UnRegisterReceiver(u32 mod);
/* Give data to every channel bound to this one; the receivers' results ORed */
int SYS_BIND_SendData(u32 mod, u32 dev, u32 chn, u32 block, u32 type, void *data);

int SYS_Bind(const struct mpp_chn *src, const struct mpp_chn *dest);
int SYS_UnBind(const struct mpp_chn *src, const struct mpp_chn *dest);
int SYS_GetBindbyDest(const struct mpp_chn *dest, struct mpp_chn *src);
/* Sets src's dev or chn to 0 where the module has only one */
int SYS_GetBindbySrc(struct mpp_chn *src, struct mpp_bind_dest *dest);

const char *SYS_GetModName(u32 mod);

/* Microseconds since boot, and the same on the clock that user space set */
u64 SYS_GetTimeStamp(void);
u64 SYS_GetSyncTimeStamp(void);

struct sys_conf {
	u32 align_width;
};

int Sys_GetConfig(struct sys_conf *conf);
int SYS_GetStride(u32 width, u32 *stride);

/* A channel's memory zone: its number, its name, or a copy of its name */
int Sys_GetMemConf(const struct mpp_chn *chn, u32 *zone);
int Sys_GetChanMMzName(const struct mpp_chn *chn, const char **name);
int SYS_GetMmzName(const struct mpp_chn *chn, char name[SYS_MMZ_NAME_LEN]);

struct sys_ddr_name {
	u32 cnt;
	const char *name;
};

/* What CMPI_GetModuleFuncById(FY_ID_SYS) points to */
struct sys_export_funcs {
	u64 (*GetTimeStamp)(void);
	void (*SyncTimeStamp)(u64 base, u32 init);
	u32 (*GetChipVersion)(void);
	int (*GetStride)(u32, u32 *);
	int (*RegisterSender)(const struct bind_sender_info *);
	int (*UnRegisterSender)(u32);
	int (*RegisterReceiver)(const struct bind_receiver_info *);
	int (*UnRegisterReceiver)(u32);
	int (*SendData)(u32, u32, u32, u32, u32, void *);
	int (*GetBindbySrc)(struct mpp_chn *, struct mpp_bind_dest *);
	int (*GetBindbyDest)(const struct mpp_chn *, struct mpp_chn *);
	int (*GetMmzName)(const struct mpp_chn *, char *);
	int (*GetChanMmzName)(const struct mpp_chn *, const char **);
	int (*GetMemIndex)(u32 phys, u32 *index);
	int (*GetMemDdr)(const struct mpp_chn *, struct sys_ddr_name *);
	u64 (*GetSchedClock)(void);
	int (*GetFullChipId)(u32 *id);
};

#endif
