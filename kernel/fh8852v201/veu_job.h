/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef FH8852V201_VEU_JOB_H
#define FH8852V201_VEU_JOB_H

#include <linux/types.h>

#define VEU_JOB_SIZE		0x3c0
#define VEU_JOB_WORDS		(VEU_JOB_SIZE / 4)
#define VEU_CTU_WORDS		96
#define VEU_LAMBDAS		52
#define VEU_TABLES_SIZE		0x38e0

/* Results, bytes into the job */
#define VEU_JOB_UNITS		0x260
#define VEU_JOB_OVERFLOW	0x264
#define VEU_JOB_PADDING		0x27c
#define VEU_JOB_NAL		0x2f4

/* The reference ring is this much higher than the picture */
#define VEU_RING_LEAD		8

struct veu_mem {
	u32 phys;
	u32 offset;
	u32 size;
	u32 cpu;
};

struct veu_layout {
	u32 chroma;
	u32 ctu;
	u32 confidence[2];
	u32 texture[2];
	u32 roi;
	u32 sad_count;
	u32 sad_area;
	u32 size;

	u32 ctu_size;
	u32 confidence_size;
	u32 texture_size;
	u32 roi_size;
	u32 sad_size;

	/* A smart sequence's IDR picture */
	u32 kept;
	u32 kept_chroma;
};

struct veu_picture {
	u32 width;		/* multiples of 16 */
	u32 height;
	bool h265;
	bool cabac;		/* H.264 */
	bool transform_8x8;	/* H.264 */
	bool idr;
	bool first;		/* of the sequence of calls */
	u32 qp;
	u32 number;		/* since the last IDR */
	u32 idr_id;
	u32 ring;		/* where the reference starts, in rows of 16 */

	u32 luma;
	u32 chroma;
	u32 stride;
	u32 refs;		/* the channel's memory, a veu_layout */
	u32 refs_cpu;
	u32 stream;
	u32 stream_size;
	u32 header_units;	/* of 16 bytes, before the slice */
	u32 coefficients;	/* H.264: 1 MiB between the two stages */
	u32 sram_cpu;

	bool smart;		/* the IDR picture is kept, and referred to */
	bool key;		/* smart: by this one, to nothing else */
};

void veu_layout(struct veu_layout *l, u32 width, u32 height, bool smart);
u32 veu_ring_next(const struct veu_picture *p);
void veu_job(u32 *f, const struct veu_layout *l, const struct veu_picture *p);
void veu_ctu_message(u32 *m, const struct veu_layout *l,
		     const struct veu_picture *p);
void veu_lambdas(u32 *table, const struct veu_picture *p);
void veu_tables(u8 *table);

#endif
