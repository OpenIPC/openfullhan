// SPDX-License-Identifier: GPL-2.0-only
/*
 * The microphone through libacw_mpi, called as majestic does:
 * acw-test RATE FRAMES [OUTPUT.s16 [SLEEP_MS]]
 * It then takes the input away from a thread that waits for a frame.
 * SLEEP_MS pauses once, half way.
 *
 * Copyright (C) 2026 OpenIPC
 */
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "acw/acw_mpi.h"

static atomic_int errors, stopping;

static uint64_t now_us(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000ull + t.tv_nsec / 1000;
}

static void *reader(void *arg)
{
	static int16_t pcm[1920];
	FH_AC_FRAME frame = { 0, (FH_UINT8 *)pcm };
	int ret;

	(void)arg;
	while (!(ret = FH_AC_AI_GetFrameWithPts(&frame, NULL)))
		;
	if (!stopping || frame.len)
		errors++;
	printf("reader let go: %d, %u bytes\n", ret, frame.len);

	return NULL;
}

int main(int argc, char **argv)
{
	unsigned int rate = argc > 1 ? atoi(argv[1]) : 8000;
	unsigned int frames = argc > 2 ? atoi(argv[2]) : 25;
	FILE *out = argc > 3 ? fopen(argv[3], "wb") : NULL;
	unsigned int slow = argc > 4 ? atoi(argv[4]) : 0;
	static int16_t pcm[1921];
	FH_AC_FRAME frame = { 0, (FH_UINT8 *)pcm };
	FH_AC_CONFIG config = { FH_AC_MIC_IN, rate, 16, 0, 1, rate / 25, 62 };
	unsigned int i, n, bytes = rate / 25 * 2, gaps = 0;
	uint64_t pts, last = 0, first = 0, t0;
	int ret, min = 32767, max = -32768, worst = 0, lag = 0;
	pthread_t thread;

	if (bytes > sizeof(pcm) - 2)
		return 1;
	ret = FH_AC_Init();
	if (!ret)
		ret = FH_AC_Set_Config(&config);
	if (!ret)
		ret = FH_AC_AI_Enable();
	if (!ret)
		ret = FH_AC_AI_MICIN_SetVol(2);
	if (!ret)
		ret = FH_AC_AI_SetVol(62);
	if (ret) {
		printf("start: %d\n", ret);
		return 1;
	}

	t0 = now_us();
	for (i = 0; i < frames; i++) {
		if (slow && i == frames / 2)
			usleep(slow * 1000);
		pcm[bytes / 2] = 0x5a5a;
		ret = FH_AC_AI_GetFrameWithPts(&frame, &pts);
		if (ret || frame.len != bytes || pcm[bytes / 2] != 0x5a5a) {
			printf("frame %u: %d, %u bytes\n", i, ret, frame.len);
			return 1;
		}
		if (!i)
			first = pts;
		else if (llabs((long long)(pts - last - 40000)) > 5000)
			gaps++;
		else if (abs((int)(pts - last - 40000)) > worst)
			worst = abs((int)(pts - last - 40000));
		last = pts;
		if ((int)(now_us() - pts) > lag)
			lag = now_us() - pts;
		for (n = 0; n < bytes / 2; n++) {
			if (pcm[n] < min)
				min = pcm[n];
			if (pcm[n] > max)
				max = pcm[n];
		}
		if (out)
			fwrite(pcm, 1, bytes, out);
	}
	printf("%u Hz: %u frames of %u bytes in %u ms, %d to %d\n", rate, i,
	       bytes, (unsigned int)((now_us() - t0) / 1000), min, max);
	printf("first at %d us of the start, %u gaps, jitter %d us, up to %d us old\n",
	       (int)(first - t0), gaps, worst, lag);
	if (out)
		fclose(out);

	pthread_create(&thread, NULL, reader, NULL);
	usleep(100000);
	stopping = 1;
	if (FH_AC_AI_Disable())
		errors++;
	pthread_join(thread, NULL);

	stopping = 0;
	if (FH_AC_AI_Enable())
		errors++;
	pthread_create(&thread, NULL, reader, NULL);
	usleep(100000);
	stopping = 1;
	if (FH_AC_DeInit())
		errors++;
	pthread_join(thread, NULL);
	printf("%d errors\n", errors);

	return !!errors;
}
