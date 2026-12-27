// SPDX-License-Identifier: GPL-2.0-only
/*
 * libvmm: memory the media blocks reach
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "types/type_def.h"
#include "dsp/fh_common.h"
#include "fh_media_uapi.h"
#include "map.h"

#define EXPORT __attribute__((visibility("default")))

/* A buffer goes away with the file it was allocated through */
struct buffer {
	struct buffer *next;
	int fd;
	uint32_t addr;
	void *virt;
	size_t size;
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct buffer *buffers;

static void buffer_put(struct buffer *b)
{
	if (b->virt != MAP_FAILED)
		munmap(b->virt, b->size);
	if (b->fd >= 0)
		close(b->fd);
	free(b);
}

EXPORT FH_SINT32 buffer_malloc_withname(FH_MEM_INFO *mem, FH_UINT32 size,
					FH_UINT32 align, const char *name)
{
	struct fh_media_buf buf = { .size = size };
	struct buffer *b;

	(void)name;
	if (!mem || !size || align > 4096)
		return PARAM_ERR;
	b = calloc(1, sizeof(*b));
	if (!b)
		return MEM_NULL;

	b->virt = MAP_FAILED;
	b->fd = open("/dev/fh_media", O_RDWR | O_CLOEXEC);
	if (b->fd < 0 || ioctl(b->fd, FH_MEDIA_ALLOC, &buf))
		goto fail;
	b->addr = buf.addr;
	b->size = buf.size;
	b->virt = map_shared(b->fd, b->size, PROT_READ | PROT_WRITE, b->addr);
	if (b->virt == MAP_FAILED)
		goto fail;

	pthread_mutex_lock(&lock);
	b->next = buffers;
	buffers = b;
	pthread_mutex_unlock(&lock);
	mem->base = b->addr;
	mem->vbase = b->virt;
	mem->size = size;

	return RETURN_OK;

fail:
	perror("libvmm: /dev/fh_media");
	buffer_put(b);

	return MEM_NULL;
}

EXPORT FH_SINT32 buffer_malloc(FH_MEM_INFO *mem, FH_UINT32 size,
			       FH_UINT32 align)
{
	return buffer_malloc_withname(mem, size, align, NULL);
}

EXPORT FH_SINT32 FH_SYS_VmmFree(FH_UINT32 addr)
{
	struct buffer **p, *b;

	pthread_mutex_lock(&lock);
	for (p = &buffers; *p && (*p)->addr != addr; p = &(*p)->next)
		;
	b = *p;
	if (b)
		*p = b->next;
	pthread_mutex_unlock(&lock);
	if (!b)
		return PARAM_ERR;
	buffer_put(b);

	return RETURN_OK;
}

EXPORT int bufferInit(unsigned char *buf, unsigned int len)
{
	(void)buf;
	(void)len;

	return 0;
}
