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
	unsigned int stride;
	uint64_t time_us;
};

int media_open(void);
int media_ioctl(int fd, unsigned long cmd, void *arg);

void vpss_exit(void);
int vpss_bind(unsigned int chn, unsigned int venc);
void vpss_unbind(unsigned int venc);
void vpss_unbind_all(unsigned int chn);
unsigned int vpss_stride(uint32_t luma);

void bgm_exit(void);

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

/* JPEG. A lower QP is a better picture, as in H.264. */
#define JPEG_MAX_QP	98

struct jpeg_rc {
	unsigned int bitrate;	/* 0 keeps the QP */
	double fps;
	int min_qp, max_qp;
	int qp;
	double cost;		/* bits at QP 0 */
	double debt;		/* bits over the target */
};

void jpeg_quant(int qp, uint8_t quant[128]);
void jpeg_set_size(uint8_t *p, size_t len, unsigned int width,
		   unsigned int height);
int jpeg_rc_qp(struct jpeg_rc *rc);
void jpeg_rc_update(struct jpeg_rc *rc, int qp, unsigned int bits);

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

enum rc_type { RC_P, RC_IDR, RC_KEY, RC_TYPES };

struct rc {
	struct rc_config cfg;
	double cost[RC_TYPES];	/* bits at QP 0 */
	double debt;		/* bits over the target */
	/* Of a smart sequence: what its IDR pictures took beforehand */
	bool smart;
	double loan;
	double qp;		/* of the P pictures */
	bool running;
};

void rc_configure(struct rc *rc, const struct rc_config *cfg);
/*
 * Whether the GOPs are of a key picture and P pictures, with an IDR picture
 * now and then. Said before each picture, if ever.
 */
void rc_smart(struct rc *rc, bool smart);
int rc_qp(struct rc *rc, enum rc_type type);
void rc_update(struct rc *rc, enum rc_type type, int qp, unsigned int bits);

#endif
