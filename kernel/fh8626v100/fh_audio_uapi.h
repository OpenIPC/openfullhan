/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
/*
 * /dev/fh_audio, the FH8626V100 microphone input
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef FH_AUDIO_UAPI_H
#define FH_AUDIO_UAPI_H

#include <linux/ioctl.h>
#include <linux/types.h>

/*
 * 16-bit mono. The input is the file's from the first call to
 * FH_AUDIO_CONFIG until the file is closed.
 */
#define FH_AUDIO_MIC		0
#define FH_AUDIO_LINE		1

struct fh_audio_config {
	__u32 input;
	__u32 rate;
	__u32 period;		/* samples a FH_AUDIO_GET returns, up to 0.32 s */
};

#define FH_AUDIO_MAX_GAIN	30
#define FH_AUDIO_MAX_BOOST	3

/*
 * Waits for a period. The oldest samples go when nobody takes them for
 * half a second.
 */
struct fh_audio_frame {
	__u64 data;		/* where to: period samples */
	__u64 time_us;		/* out: CLOCK_MONOTONIC, of the first sample */
	__u32 dropped;		/* out: samples lost since the start */
	__u32 reserved;
};

#define FH_AUDIO_CONFIG		_IOW('F', 0x60, struct fh_audio_config)
#define FH_AUDIO_START		_IO('F', 0x61)
#define FH_AUDIO_STOP		_IO('F', 0x62)
#define FH_AUDIO_GAIN		_IOW('F', 0x63, __u32)
#define FH_AUDIO_BOOST		_IOW('F', 0x64, __u32)
#define FH_AUDIO_GET		_IOWR('F', 0x65, struct fh_audio_frame)

#endif
