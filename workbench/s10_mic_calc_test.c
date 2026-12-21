/* The Galaxy S10 microphone's sums (drivers/board/s10_mic_calc.h): the FLL's settings, WDMA1's position, the reader. */
#include <assert.h>
#include <stdio.h>

#include "../drivers/board/s10_mic_calc.h"

int
main(void)
{
	struct mic_fll f;
	uint32_t last = 0;
	bool primed = false;

	/* 26 MHz to 49.152 MHz: the setting must give the rate back exactly (N + THETA / LAMBDA, times 6 in fast mode) */
	assert(mic_fll_settings(26000000, 49152000, &f) && f.refdiv == 1 && f.theta < f.lambda);
	assert((uint64_t)13000000 * f.fbdiv * (f.n * (uint64_t)f.lambda + f.theta) == (uint64_t)49152000 * 6 * f.lambda);
	assert(!mic_fll_settings(32768, 49152000, &f));

	/* STATUS: running [31], the offset in 16 bytes [27:12], the count [11:0] */
	assert(mic_position(0) == MIC_RING_FRAMES);
	assert(mic_position(1u << 31 | (MIC_PERIOD_BYTES * 2 / 16) << 12 | 400) == (MIC_PERIOD_BYTES * 2 + 400) / 4);
	assert(mic_position(1u << 31 | (MIC_RING_BYTES / 16) << 12) == MIC_RING_FRAMES);

	assert(mic_ready(&last, MIC_KEEP - 1, 480, &primed) == 0 && !primed && last == 0);      /* not yet 40 ms */
	assert(mic_ready(&last, MIC_KEEP, 480, &primed) == 480 && primed);
	last = MIC_RING_FRAMES - 100;                                                           /* over the ring's end */
	assert(mic_ready(&last, 380, 480, &primed) == 480 && last == MIC_RING_FRAMES - 100);
	assert(mic_ready(&last, 200, 480, &primed) == 300 && !primed);                          /* dry: what there is */
	assert(mic_ready(&last, 200, 480, &primed) == 0);                                       /* ... then 40 ms again */
	last = 0;
	assert(mic_ready(&last, MIC_MOST + 1, 480, &primed) == 480 && last == MIC_MOST + 1 - MIC_KEEP);
	puts("s10_mic_calc_test: passed");
	return 0;
}
