// SPDX-License-Identifier: GPL-2.0-only
/*
 * FH_SYS_*: start, end and what feeds what
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>

#include "dsp.h"

int media_open(void)
{
	return open("/dev/fh_media", O_RDWR | O_CLOEXEC);
}

int media_ioctl(int fd, unsigned long cmd, void *arg)
{
	int ret;

	do {
		ret = ioctl(fd, cmd, arg);
	} while (ret < 0 && errno == EINTR);

	return ret < 0 ? -errno : 0;
}

EXPORT FH_SINT32 FH_SYS_Init(void)
{
	return RETURN_OK;
}

EXPORT FH_SINT32 FH_SYS_Exit(void)
{
	bgm_exit();
	vpss_exit();
	venc_exit();

	return RETURN_OK;
}

EXPORT FH_SINT32 FH_SYS_BindVpu2Enc(FH_UINT32 srcchn, FH_UINT32 dstchn)
{
	if (srcchn >= NUM_VPSS || dstchn >= NUM_VENC)
		return CHAN_ERR;

	return vpss_bind(srcchn, dstchn);
}

EXPORT FH_SINT32 FH_SYS_UnBindbySrc(FH_UINT32 srcchn)
{
	if (srcchn >= NUM_VPSS)
		return CHAN_ERR;
	vpss_unbind_all(srcchn);

	return RETURN_OK;
}

EXPORT FH_SINT32 FH_SYS_UnBindbyDst(FH_UINT32 dstchn)
{
	if (dstchn >= NUM_VENC)
		return CHAN_ERR;
	vpss_unbind(dstchn);

	return RETURN_OK;
}

EXPORT FH_SINT32 FH_SYS_GetVersion(FH_VERSION_INFO *info)
{
	if (!info)
		return PARAM_NULL;
	memset(info, 0, sizeof(*info));

	return RETURN_OK;
}
