// SPDX-License-Identifier: GPL-2.0
/* Which memory zone each channel of each module takes its memory from */
#include <linux/slab.h>
#include <linux/string.h>

#include "sys_priv.h"
#include "media-mem.h"

#define MAX_ZONES	16

static char zone_names[MAX_ZONES][SYS_MMZ_NAME_LEN];
static u32 zone_cnt;

/* The channels of each module, all others have none */
static struct {
	u32 devs;
	u32 chns;
	u8 *zone;
} mem_mods[FY_ID_BUTT] = {
	[3]  = { 1, 1 },	/* rgn */
	[5]  = { 1, 64 },	/* vdec */
	[7]  = { 256, 5 },	/* vpss */
	[8]  = { 1, 32 },	/* venc */
	[11] = { 1, 32 },	/* jpege */
	[15] = { 3, 36 },	/* vo */
	[16] = { 2, 8 },	/* vi */
	[21] = { 10, 16 },	/* ai */
	[22] = { 10, 16 },	/* ao */
	[23] = { 1, 32 },	/* aenc */
	[24] = { 1, 32 },	/* adec */
	[29] = { 1, 96 },	/* ive */
};

static u8 *chn_zone(const struct mpp_chn *chn)
{
	if (chn->mod >= FY_ID_BUTT || chn->dev >= mem_mods[chn->mod].devs ||
	    chn->chn >= mem_mods[chn->mod].chns) {
		sys_err("no such channel: module %u, dev %u, chn %u\n",
			chn->mod, chn->dev, chn->chn);
		return NULL;
	}
	return &mem_mods[chn->mod].zone[chn->dev * mem_mods[chn->mod].chns + chn->chn];
}

int Sys_GetMemConf(const struct mpp_chn *chn, u32 *zone)
{
	const u8 *z;

	if (!chn || !zone)
		return SYS_ERR(NULL_PTR);
	z = chn_zone(chn);
	if (!z)
		return SYS_ERR(ILLEGAL_PARAM);
	*zone = READ_ONCE(*z);
	return 0;
}
EXPORT_SYMBOL(Sys_GetMemConf);

int Sys_GetChanMMzName(const struct mpp_chn *chn, const char **name)
{
	u32 zone;
	int ret = Sys_GetMemConf(chn, &zone);

	if (!ret)
		*name = zone_names[zone];
	return ret;
}
EXPORT_SYMBOL(Sys_GetChanMMzName);

int SYS_GetMmzName(const struct mpp_chn *chn, char name[SYS_MMZ_NAME_LEN])
{
	u32 zone;
	int ret = Sys_GetMemConf(chn, &zone);

	if (!ret)
		strscpy(name, zone_names[zone], SYS_MMZ_NAME_LEN);
	return ret;
}
EXPORT_SYMBOL(SYS_GetMmzName);

int sys_memconf_set(const struct mpp_chn *chn, const char *name)
{
	u8 *z = chn_zone(chn);
	u32 i;

	if (!z)
		return SYS_ERR(ILLEGAL_PARAM);
	for (i = 0; i < zone_cnt; i++) {
		if (!strcmp(name, zone_names[i])) {
			WRITE_ONCE(*z, i);
			return 0;
		}
	}
	sys_err("no memory zone %s\n", name);
	return SYS_ERR(ILLEGAL_PARAM);
}

int sys_memconf_init(void)
{
	char *names[MAX_ZONES];
	u32 i, len = 0, def = 0;
	u8 *zone;

	for (i = 0; i < MAX_ZONES; i++)
		names[i] = zone_names[i];
	zone_cnt = fyl_mmz_get_zone_names(names, MAX_ZONES);
	/* mmz calls the anonymous zone "" here */
	for (i = 0; i < zone_cnt; i++) {
		if (!zone_names[i][0]) {
			def = i;
			break;
		}
	}

	for (i = 0; i < FY_ID_BUTT; i++)
		len += mem_mods[i].devs * mem_mods[i].chns;
	zone = kmalloc(len, GFP_KERNEL);
	if (!zone)
		return -ENOMEM;
	memset(zone, def, len);
	for (i = 0; i < FY_ID_BUTT; i++) {
		mem_mods[i].zone = zone;
		zone += mem_mods[i].devs * mem_mods[i].chns;
	}
	return 0;
}

void sys_memconf_exit(void)
{
	kfree(mem_mods[0].zone);
}
