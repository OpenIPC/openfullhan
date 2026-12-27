/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Inside libdsp
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef DSP_H
#define DSP_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "dsp/fh_system_mpi.h"
#include "dsp/fh_venc_mpi.h"
#include "dsp/fh_vpu_mpi.h"
#include "fh_media_uapi.h"

#define EXPORT __attribute__((visibility("default")))

#define NUM_VPSS	FH_VPU_CHANNELS
#define NUM_VENC	MAX_ENC_CHANNO

/* A picture in memory the blocks reach */
struct picture {
	uint32_t luma;
	uint32_t chroma;
	unsigned int width;
	unsigned int height;
	uint64_t time_us;
};

int media_open(void);
int media_ioctl(int fd, unsigned long cmd, void *arg);

void vpss_exit(void);
int vpss_bind(unsigned int chn, unsigned int venc);
void vpss_unbind(unsigned int venc);
void vpss_unbind_all(unsigned int chn);

void venc_exit(void);
int venc_encode(unsigned int chn, const struct picture *pic);

/* H.264 headers */
struct h264_seq {
	unsigned int width, height;
	unsigned int coded_width, coded_height;
	unsigned int fps_num, fps_den;
	unsigned int level;
};

unsigned int h264_level(const struct h264_seq *seq);
size_t h264_sps(const struct h264_seq *seq, uint8_t *out, size_t size);
size_t h264_pps(uint8_t *out, size_t size);
void h264_slice(struct fh_enc_frame *frame);

/* Rate control. Bits a second; a bitrate of 0 is a fixed QP. */
struct rc_config {
	unsigned int bitrate;
	double fps;
	unsigned int gop;
	int init_qp;
	int min_qp[2], max_qp[2];	/* P, I */
	int ip_delta;
	/* Unused bits are not made up for later */
	bool vbr;
};

struct rc {
	struct rc_config cfg;
	double cost[2];		/* bits at QP 0, P and I */
	double debt;		/* bits over the target */
	double qp;		/* of the P pictures */
	bool running;
};

void rc_configure(struct rc *rc, const struct rc_config *cfg);
int rc_qp(struct rc *rc, bool idr);
void rc_update(struct rc *rc, bool idr, int qp, unsigned int bits);

#endif
