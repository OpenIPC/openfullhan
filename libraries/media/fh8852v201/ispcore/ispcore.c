// SPDX-License-Identifier: GPL-2.0-only
/*
 * libispcore: programs built for the SDK link it, its work is in libisp.
 *
 * Copyright (C) 2026 OpenIPC
 */
#include <stdio.h>

#include "isp/isp_api.h"

__attribute__((visibility("default")))
FH_CHAR *FH_ISPCORE_Version(FH_UINT32 print_enable)
{
	static char version[] = "OpenIPC libispcore for FH8852V201";

	if (print_enable)
		puts(version);
	return version;
}
