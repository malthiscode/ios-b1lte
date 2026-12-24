/* The sleeps while the loader serves a request (drivers/board/ufs_wait.h): as soon seen as before, with fewer wake-ups. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "../drivers/board/ufs_wait.h"

#define SPIN 100        /* kern.hakios.ufs_spin_us */
#define WAKE 40         /* a sleep's own cost, us */

/* a request answered after TOOK us: when it is seen, the sleeps it took counted */
static uint64_t
request(uint32_t *usual, uint64_t took, int before, uint64_t *sleeps)
{
	uint64_t t = SPIN;

	if (took <= SPIN) {
		t = took;
	}
	while (t < took) {
		t += WAKE + (before ? (t < 400 ? 50 : t < 8000 ? t / 8 : 1000) : ufs_wait_nap(*usual, t));
		(*sleeps)++;
	}
	if (!before) {
		ufs_wait_took(usual, t);
	}
	return t;
}

int
main(void)
{
	static const struct { uint32_t least, most; } kinds[] = {
		{ 60, 90 }, { 150, 400 }, { 300, 600 }, { 1000, 2000 }, { 200, 5000 }, { 4000, 12000 }, { 300000, 450000 },
	};

	for (unsigned k = 0; k < sizeof(kinds) / sizeof(kinds[0]); k++) {
		uint32_t usual = 0;
		uint64_t old_us = 0, new_us = 0, old_sleeps = 0, new_sleeps = 0, all = 0;

		for (unsigned i = 0; i < 20000; i++) {
			uint64_t took = kinds[k].least + (uint64_t)rand() % (kinds[k].most - kinds[k].least);

			all += took;
			old_us += request(&usual, took, 1, &old_sleeps);
			new_us += request(&usual, took, 0, &new_sleeps);
		}
		printf("%6u to %6u us: seen %5.1f %% late (before %5.1f), %6.2f sleeps (before %6.2f)\n", kinds[k].least, kinds[k].most,
		    100.0 * (double)(new_us - all) / (double)all, 100.0 * (double)(old_us - all) / (double)all,
		    (double)new_sleeps / 20000, (double)old_sleeps / 20000);
		assert(new_sleeps <= old_sleeps);
		assert(new_us <= old_us + old_us / 50);         /* never 2 % slower */
	}
	assert(ufs_wait_kind(1, 1) == &ufs_wait_usual[1][0] && ufs_wait_kind(1, 9) == &ufs_wait_usual[1][4]);
	assert(ufs_wait_kind(1, 1ull << 40) == &ufs_wait_usual[1][UFS_WAIT_SIZES - 1]);
	puts("ufs_wait_test: passed");
	return 0;
}
