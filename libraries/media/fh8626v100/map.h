/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * mmap() of the driver, past an mmap() the program itself exports
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef MAP_H
#define MAP_H

#include <stdint.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

static inline void *map_shared(int fd, size_t size, int prot, uint32_t addr)
{
	return (void *)syscall(SYS_mmap2, NULL, size, prot, MAP_SHARED, fd,
			       addr >> 12);
}

#endif
