// SPDX-License-Identifier: GPL-2.0-only
/*
 * libdsp's rate control against made-up pictures, on any host:
 * cc -Ikernel/fh8626v100 -Ilibraries/include/fh8852v100
 *	-Ilibraries/media/fh8626v100/dsp tests/fh8626v100/rc-test.c
 *	libraries/media/fh8626v100/dsp/rc.c -lm
 *
 * Copyright (C) 2026 OpenIPC
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "dsp.h"

/* Real pictures do not halve every 6 QP exactly */
static double size(double cost, int qp, double slope)
{
	return cost * exp2(-qp / slope) * (0.85 + 0.3 * rand() / RAND_MAX) +
	       200;
}

int main(void)
{
	static const struct {
		const char *name;
		int kbits, gop;
		bool vbr;
		double p, i, slope;
	} run[] = {
		{ "720p busy cbr", 1500, 50, false, 3e6, 2e7, 6 },
		{ "720p busy vbr", 1500, 50, true, 3e6, 2e7, 6 },
		{ "steep", 1500, 50, true, 3e6, 2e7, 5 },
		{ "flat", 1500, 50, true, 8e5, 5e6, 8 },
		{ "small", 256, 25, true, 5e5, 4e6, 6 },
		{ "short gop", 1000, 5, true, 1e6, 5e6, 6 },
	};
	int bad = 0;

	for (unsigned int r = 0; r < sizeof(run) / sizeof(run[0]); r++) {
		struct rc_config cfg = {
			.bitrate = run[r].kbits * 1000, .fps = 25,
			.gop = run[r].gop, .init_qp = 32,
			.min_qp = { 12, 12 }, .max_qp = { 51, 51 },
			.ip_delta = 2, .vbr = run[r].vbr,
		};
		struct rc rc = { 0 };
		double second[60] = { 0 };

		rc_configure(&rc, &cfg);
		printf("%-14s", run[r].name);
		for (int n = 0; n < 60 * 25; n++) {
			/* 4 times as busy from 20 s to 40 s */
			double k = n >= 500 && n < 1000 ? 4 : 1;
			bool idr = n % run[r].gop == 0;
			int qp = rc_qp(&rc, idr);
			double b = size(k * (idr ? run[r].i : run[r].p), qp,
					run[r].slope);

			rc_update(&rc, idr, qp, b);
			second[n / 25] += b / 1000;
		}
		for (int part = 0; part < 3; part++) {
			double sum = 0, top = 0;

			for (int s = part * 20 + 6; s < part * 20 + 20; s++) {
				sum += second[s];
				top = fmax(top, second[s]);
			}
			sum /= 14 * run[r].kbits / 100.0;
			top /= run[r].kbits / 100.0;
			if (sum < 80 || sum > 108)
				bad++;
			printf("  %3.0f%% (top %3.0f%%, change %3.0f%%)", sum,
			       top, second[part * 20] / run[r].kbits * 100);
		}
		printf("\n");
	}

	return !!bad;
}
