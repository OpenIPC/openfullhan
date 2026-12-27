// SPDX-License-Identifier: GPL-2.0-only
/*
 * The rate control of a smart sequence against made-up pictures, on any host,
 * next to a plain GOP of the same scene:
 * cc -Ikernel/fh8626v100 -Ilibraries/include/fh8852v200
 *	-Ilibraries/media/fh8626v100/dsp tests/fh8852v201/smart-rc-test.c
 *	libraries/media/fh8626v100/dsp/rc.c -lm
 *
 * Copyright (C) 2026 OpenIPC
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dsp.h"

#define FPS		25
#define PICTURES	(80 * FPS)
#define WINDOW		(2 * FPS)
#define SETTLE		(8 * FPS)

/* In the middle third, but for the last two, which stay */
enum event { NOTHING, BURST, NO_MODEL, QUARTER, OTHER_GOP };

struct scene {
	const char *name;
	int kbits, gop;
	/* Bits at QP 0; a key picture's grow with the time since the IDR one */
	double p, i, key, drift, slope;
	enum event event;
};

struct result {
	double mean, window, no_idr;	/* of the bitrate */
	double jump;			/* the largest step of the P pictures */
	int idr_step;			/* in the second behind an IDR picture */
	double idr;			/* the largest one, in seconds */
	int low, high;
};

static double noise(void)
{
	return 0.85 + 0.3 * rand() / RAND_MAX;
}

static struct result run(const struct scene *s, bool vbr, bool smart, int ask)
{
	struct rc_config cfg = {
		.bitrate = s->kbits * 1000, .fps = FPS, .gop = s->gop,
		.init_qp = 32, .min_qp = { 10, 10 }, .max_qp = { 48, 48 },
		.ip_delta = 2, .vbr = vbr,
	};
	static double bits[PICTURES], rest[PICTURES];
	int next = 0, since = 0, last = -1, before = 0;
	struct result r = { .low = 99 };
	struct rc rc = { 0 };
	double sum = 0, sum_rest = 0;

	srand(1);
	rc_configure(&rc, &cfg);
	for (int n = 0; n < PICTURES; n++) {
		bool middle = n >= PICTURES / 3 && n < PICTURES * 2 / 3;
		double k = s->event == BURST && middle ? 4 : 1, cost;
		bool model = smart && !(s->event == NO_MODEL && middle);
		enum rc_type type = RC_P;
		int qp;

		if (n == PICTURES / 3 && s->event == QUARTER)
			cfg.bitrate /= 4;
		if (n == PICTURES / 3 && s->event == OTHER_GOP)
			cfg.gop /= 2;
		if (n == PICTURES / 3 && s->event >= QUARTER)
			rc_configure(&rc, &cfg);

		if (model ? n >= next || (ask && n % ask == ask / 2) :
			    since % cfg.gop == 0) {
			type = RC_IDR;
			since = 0;
			next = n + 160 + rand() % 220;
		} else if (model && since % cfg.gop == 0) {
			type = RC_KEY;
		}
		/* The model's first result comes behind the first picture */
		if (smart)
			rc_smart(&rc, model && n > 0);
		qp = rc_qp(&rc, type);
		cost = type == RC_P ? s->p * k : type == RC_IDR ? s->i :
		       fmin(s->key * k + s->drift * since, s->i);
		bits[n] = cost * noise() * exp2(-qp / s->slope) + 400;
		rest[n] = type == RC_IDR ? 0 : bits[n];
		rc_update(&rc, type, qp, bits[n]);

		bits[n] /= cfg.bitrate;
		rest[n] /= cfg.bitrate;
		sum += bits[n];
		sum_rest += rest[n];
		if (n >= WINDOW) {
			sum -= bits[n - WINDOW];
			sum_rest -= rest[n - WINDOW];
		}
		if (n >= SETTLE) {
			r.mean += bits[n];
			r.window = fmax(r.window, sum);
			r.no_idr = fmax(r.no_idr, sum_rest);
			if (type == RC_IDR)
				r.idr = fmax(r.idr, bits[n]);
			if (type == RC_P) {
				r.jump = fmax(r.jump, abs(qp - last));
				if (since == FPS - 1 && abs(qp - before) >
				    r.idr_step)
					r.idr_step = abs(qp - before);
				r.low = fmin(r.low, qp);
				r.high = fmax(r.high, qp);
			}
		}
		if (type == RC_IDR)
			before = last;
		if (type == RC_P)
			last = qp;
		since++;
	}
	r.mean /= (PICTURES - SETTLE) / FPS / 100.0;
	r.window /= 2 / 100.0;
	r.no_idr /= 2 / 100.0;

	return r;
}

static void show(const char *name, const struct result *r)
{
	printf("  %-6s %4.0f%%  2 s %4.0f%%, without IDR %4.0f%%, IDR %.2f s;"
	       "  QP %d-%d, step %.0f, behind an IDR %d\n", name, r->mean,
	       r->window, r->no_idr, r->idr, r->low, r->high, r->jump,
	       r->idr_step);
}

int main(void)
{
	static const struct scene scenes[] = {
		{ "still", 1500, 50, 1e5, 2e7, 2e5, 0, 6, NOTHING },
		{ "still, small", 256, 25, 3e4, 4e6, 6e4, 0, 6, NOTHING },
		{ "a man walks", 1500, 50, 1e6, 2e7, 2.5e6, 5e3, 6, BURST },
		{ "busy", 1500, 50, 3e6, 2e7, 6e6, 2e4, 6, BURST },
		{ "busy, steep", 1500, 50, 3e6, 2e7, 6e6, 2e4, 5, BURST },
		{ "busy, flat", 1500, 25, 8e5, 5e6, 2e6, 5e3, 8, BURST },
		{ "small", 256, 25, 5e5, 4e6, 1e6, 5e3, 6, BURST },
		{ "short gop", 1000, 5, 1e6, 5e6, 2e6, 1e3, 6, BURST },
		{ "model gone", 1500, 50, 1e6, 2e7, 2.5e6, 5e3, 6, NO_MODEL },
		{ "rate / 4", 1500, 50, 3e6, 2e7, 6e6, 2e4, 6, QUARTER },
		{ "GOP / 2", 1500, 50, 3e6, 2e7, 6e6, 2e4, 6, OTHER_GOP },
	};
	int bad = 0;

	for (unsigned int i = 0; i < 2 * sizeof(scenes) / sizeof(scenes[0]);
	     i++) {
		const struct scene *s = &scenes[i / 2];
		struct result plain = run(s, i % 2, false, 0);
		struct result smart = run(s, i % 2, true, 0);
		struct result asked = run(s, i % 2, true, 3 * FPS);
		bool ok = smart.mean < 106 && asked.mean < 108 &&
			  smart.no_idr <= fmax(plain.window, 100) + 2 &&
			  smart.idr < (s->event == NO_MODEL ? 1.2 : 0.8) &&
			  (s->event == NO_MODEL || smart.idr_step <= 3) &&
			  (smart.mean > 85 || smart.idr > 0.5);

		printf("%s, %s, GOP %d: %s\n", s->name, i % 2 ? "vbr" : "cbr",
		       s->gop, ok ? "ok" : "BAD");
		show("plain", &plain);
		show("smart", &smart);
		show("asked", &asked);
		bad += !ok;
	}

	return !!bad;
}
