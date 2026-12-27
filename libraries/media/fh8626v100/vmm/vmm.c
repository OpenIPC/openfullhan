// SPDX-License-Identifier: GPL-2.0-only
/*
 * libvmm: programs built for the SDK link it. The memory comes from
 * /dev/fh_media in each library.
 *
 * Copyright (C) 2026 OpenIPC
 */
__attribute__((visibility("default")))
int bufferInit(unsigned char *buf, unsigned int len)
{
	(void)buf;
	(void)len;
	return 0;
}
