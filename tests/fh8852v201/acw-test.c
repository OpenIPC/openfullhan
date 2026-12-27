// SPDX-License-Identifier: GPL-2.0-only
/*
 * The microphone and the speaker at the same time: acw-test RATE SECONDS
 *
 * The speaker gets 440 Hz. For QEMU, whose microphone hears 1 kHz and whose
 * audio is up to 16 % faster than the system clock. The microphone must not
 * wait for the speaker.
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "acw/acw_mpi.h"

#define CHECK(call) do {						\
	int ret_ = (call);						\
	if (ret_) {							\
		printf("FAIL line %d %s: %#x\n", __LINE__, #call, ret_);	\
		exit(1);						\
	}								\
} while (0)

static unsigned int rate, seconds;
static volatile int stopping;

static uint64_t now_us(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000ull + t.tv_nsec / 1000;
}

static void *speaker(void *arg)
{
	static int16_t pcm[1024];
	FH_AC_FRAME frame = { sizeof(pcm), (FH_UINT8 *)pcm };
	unsigned int n = 0, i;
	uint64_t t0 = now_us();
	double took;

	(void)arg;
	while (n < rate * seconds) {
		for (i = 0; i < 1024; i++, n++)
			pcm[i] = 8000 * sin(2 * M_PI * 440 * n / rate);
		CHECK(FH_AC_AO_SendFrame(&frame));
	}
	took = (now_us() - t0) / 1e6;
	printf("speaker: %u samples in %.2f s\n", n, took);
	/* What is in the ARC's memory is not played yet */
	CHECK(took < (n - 6000.0) / rate / 1.16 || took > (double)n / rate + 1);

	return NULL;
}

static void *reader(void *arg)
{
	static int16_t pcm[2048];
	FH_AC_FRAME frame = { 0, (FH_UINT8 *)pcm };

	(void)arg;
	while (!FH_AC_AI_GetFrameWithPts(&frame, NULL))
		;
	CHECK(!stopping || frame.len);

	return NULL;
}

int main(int argc, char **argv)
{
	static int16_t pcm[2049];
	FH_AC_FRAME frame = { 0, (FH_UINT8 *)pcm };
	FH_AC_CONFIG in = { 0 }, out;
	unsigned int i, k, frames, crossings = 0, late = 0, want;
	uint64_t pts, last = 0, t0;
	pthread_t thread;
	double took;

	rate = argc > 1 ? atoi(argv[1]) : 8000;
	seconds = argc > 2 ? atoi(argv[2]) : 3;
	in.io_type = FH_AC_MIC_IN;
	in.sample_rate = rate;
	in.bit_width = 16;
	in.channels = 1;
	in.period_size = rate / 25;
	in.volume = 60;
	out = in;
	out.io_type = FH_AC_SPK_OUT;
	frames = seconds * 25;

	CHECK(!FH_AC_Set_Config(&in));
	CHECK(FH_AC_Init());
	CHECK(FH_AC_Init());
	CHECK(!FH_AC_AI_Enable());
	CHECK(!FH_AC_AI_GetFrame(&frame));
	in.bit_width = 24;
	CHECK(!FH_AC_Set_Config(&in));
	in.bit_width = 16;
	CHECK(FH_AC_Set_Config(&in));
	CHECK(FH_AC_Set_Config(&out));
	CHECK(FH_AC_AI_Enable());
	CHECK(!FH_AC_Set_Config(&in));
	CHECK(FH_AC_AI_MICIN_SetVol(2));
	CHECK(FH_AC_AI_SetVol(80));
	CHECK(FH_AC_AO_Enable());
	CHECK(FH_AC_AO_SetVol(50));
	pthread_create(&thread, NULL, speaker, NULL);

	t0 = now_us();
	for (i = 0; i < frames; i++) {
		pcm[in.period_size] = 0x5a5a;
		CHECK(FH_AC_AI_GetFrameWithPts(&frame, &pts));
		CHECK(frame.len != in.period_size * 2);
		CHECK(pcm[in.period_size] != 0x5a5a);
		CHECK(pts > now_us() || now_us() - pts > 100000);
		late += i && (pts - last < 30000 || pts - last > 45000);
		last = pts;
		for (k = 1; k < in.period_size; k++)
			crossings += pcm[k - 1] < 0 && pcm[k] >= 0;
	}
	took = (now_us() - t0) / 1e6;
	want = frames * 40;
	printf("microphone: %u frames in %.2f s, %u Hz, %u uneven\n", frames,
	       took, crossings * 1000 / want, late);
	CHECK(crossings < want * 96 / 100 || crossings > want);
	CHECK(took > seconds + 0.5 || late > frames / 10);
	pthread_join(thread, NULL);

	/* The input goes from under one that waits for it, and comes back */
	pthread_create(&thread, NULL, reader, NULL);
	usleep(100000);
	stopping = 1;
	CHECK(FH_AC_AI_Disable());
	pthread_join(thread, NULL);
	CHECK(FH_AC_AI_Enable());
	CHECK(FH_AC_AI_GetFrame(&frame));
	CHECK(FH_AC_AO_Disable());
	CHECK(FH_AC_DeInit());
	CHECK(!FH_AC_AI_GetFrame(&frame));
	CHECK(FH_AC_Init());
	CHECK(FH_AC_Set_Config(&in));
	CHECK(FH_AC_DeInit());
	printf("PASSED\n");

	return 0;
}
