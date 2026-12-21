/*
 * The Galaxy S10 microphone's sums (s10_mic.c), apart so that workbench/s10_mic_calc_test.c can check them: the
 * codec's FLL settings, where WDMA1 writes, and what a reader of the ring is given.
 */
#ifndef HAKIOS_S10_MIC_CALC_H
#define HAKIOS_S10_MIC_CALC_H

#include <stdbool.h>
#include <stdint.h>

#define MIC_PERIOD_BYTES        3840u           /* 960 frames, 20 ms; under 4096: STATUS's RBUF_CNT has 12 bits */
#define MIC_RING_BYTES          (16u * MIC_PERIOD_BYTES)
#define MIC_RING_FRAMES         (MIC_RING_BYTES / 4)    /* 320 ms of 2 x 16 bits */
#define MIC_KEEP                1920u           /* 40 ms: how far behind WDMA1 a reader is kept (as board/mic.c) */
#define MIC_MOST                4800u           /* 100 ms: more than this waiting, and the oldest is skipped */

/* The frame WDMA1 writes next, or MIC_RING_FRAMES when STATUS says it is not running or is out of the ring. */
static inline uint32_t
mic_position(uint32_t status)
{
	uint32_t offset = ((status >> 12) & 0xffffu) << 4;
	uint32_t at = offset - offset % MIC_PERIOD_BYTES + (status & 0xfffu);

	return (status >> 31) && at < MIC_RING_BYTES ? at / 4 : MIC_RING_FRAMES;
}

/*
 * How many of the `want` frames a reader at *last is given with WDMA1 at `at`; *last is moved past what is skipped.
 * Nothing until MIC_KEEP frames wait (first, and again after it ran dry): Darwin fills in silence meanwhile.
 */
static inline uint32_t
mic_ready(uint32_t *last, uint32_t at, uint32_t want, bool *primed)
{
	uint32_t waiting = (at + MIC_RING_FRAMES - *last) % MIC_RING_FRAMES;

	if (waiting > MIC_MOST) {
		*last = (at + MIC_RING_FRAMES - MIC_KEEP) % MIC_RING_FRAMES;
		waiting = MIC_KEEP;
	}
	if (!*primed && waiting < MIC_KEEP) {
		return 0;
	}
	*primed = waiting >= want;
	return waiting < want ? waiting : want;
}

struct mic_fll {
	uint32_t refdiv, fbdiv, n, theta, lambda, gains, hp, fast, lockdet;
};

/* FLL1 (a Cirrus FLLHJ) from fin to fout, as Samsung's madera.c madera_fllhj_apply(); false: no setting */
static inline bool
mic_fll_settings(uint32_t fin, uint32_t fout, struct mic_fll *f)
{
	uint32_t fref, ratio, least, most, a, b;
	bool fraction;

	*f = (struct mic_fll){ .lockdet = 8, .fbdiv = 1 };
	while (f->refdiv < 3 && fin >> f->refdiv > 13000000u) {
		f->refdiv++;
	}
	fref = fin >> f->refdiv;
	if (fref < 1152000u) {
		return false;                   /* (the low references' settings are not here: MCLK1 is 26 MHz) */
	}
	fraction = fout % fref != 0;
	f->gains = 0x21f0;
	if (fraction) {
		f->hp = 3;
		f->fast = 3;
		fout *= 6;
	}
	least = fraction ? 4 : 1;
	most = fraction ? 255 : 1023;
	ratio = fout / fref;
	while (fraction && ratio / f->fbdiv > most && f->fbdiv < 512) {
		f->fbdiv *= 2;
	}
	for (a = fout, b = f->fbdiv * fref; b != 0;) {
		uint32_t rest = a % b;

		a = b;
		b = rest;
	}
	f->lambda = f->fbdiv * fref / a;
	f->n = fout / a / f->lambda;
	f->theta = fout / a % f->lambda;
	return f->n >= least && f->n <= most && f->lambda <= 0xffff && f->theta <= 0xffff;
}

#endif
