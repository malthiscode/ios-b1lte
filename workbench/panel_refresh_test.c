/* The panel's refresh from a counter alone (drivers/iokit/PanelRefresh.h). */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "../drivers/iokit/PanelRefresh.h"

#define US 26ull        /* the S10's counter: 26 MHz */

int
main(void)
{
	const uint64_t period = 16683 * US, begin = 1000000;
	struct refresh_edges e = { .last = 7 };
	uint64_t found, start, ref;
	uint32_t missed = 0;

	/* looked at every 25 us for 120 ms */
	for (uint64_t t = begin + 1; t < begin + 120000 * US; t += 25 * US) {
		refresh_edge(&e, 7 + (uint32_t)((t - begin) / period), t);
	}
	found = refresh_edges_period(&e, 7700 * US, 22000 * US);
	assert(e.count == 7 && llabs((long long)(found - period)) < 10 * (long long)US);

	/* then one refresh in 4, 8, 16, 32 and on in 64 seen: never further than 200 us from where it was expected */
	start = ref = e.latest;
	for (uint64_t n = 7, step = 4; n < 100000; step = step < 64 ? step * 2 : 64) {
		uint64_t edge = begin + (n + step) * period + (uint64_t)rand() % (25 * US);

		assert(llabs((long long)(start + step * found - edge)) < 200 * (long long)US);
		found = refresh_period(ref, edge, found);
		start = edge;
		n += step;
	}
	assert(llabs((long long)(found - period)) <= 1);

	/* a counter that stands still, and one that goes up anyhow */
	struct refresh_edges still = { .last = 1 }, uneven = { .last = 0 };
	const uint64_t at[] = { 1, 17, 25, 50, 66, 83 };

	for (unsigned i = 0; i < 6; i++) {
		refresh_edge(&still, 1, at[i] * 1000 * US);
		refresh_edge(&uneven, i + 1, at[i] * 1000 * US);
	}
	assert(refresh_edges_period(&still, 7700 * US, 22000 * US) == 0);
	assert(refresh_edges_period(&uneven, 7700 * US, 22000 * US) == 0);

	/* the timer: late by less than a tick, by three, from a stop, from a clock gone wrong */
	assert(refresh_tick(1000, 1050, 100, &missed) == 1100 && missed == 0);
	assert(refresh_tick(1000, 1100, 100, &missed) == 1200 && missed == 1);
	assert(refresh_tick(1000, 1370, 100, &missed) == 1400 && missed == 4);
	assert(refresh_tick(0, 5000, 100, &missed) == 5100 && missed == 4);
	assert(refresh_tick(9000, 5000, 100, &missed) == 5100 && missed == 4);
	puts("panel_refresh_test: passed");
	return 0;
}
