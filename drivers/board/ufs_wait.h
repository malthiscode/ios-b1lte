/*
 * How long to sleep between two looks for the loader's answer (board/ufs.c): no interrupt tells it. A request is asleep
 * through most of the time its kind takes, then looks often, so that an answer is seen as soon and with fewer wake-ups.
 */
#pragma once
#include <stdint.h>

#define UFS_WAIT_SIZES  12      /* one block, up to 2, up to 4 ... */

/* the time requests of one kind (read, write, flush) and size take, us: at once down, slowly up, so rather too short */
static uint32_t ufs_wait_usual[4][UFS_WAIT_SIZES];

static inline uint32_t *
ufs_wait_kind(uint32_t op, uint64_t blocks)
{
	uint32_t size = 0;

	while (size < UFS_WAIT_SIZES - 1 && (1ull << size) < blocks) {
		size++;
	}
	return &ufs_wait_usual[op & 3][size];
}

/* WAITED us so far, nothing yet: how long to sleep before the next look */
static inline uint32_t
ufs_wait_nap(uint32_t usual, uint64_t waited)
{
	const uint64_t most = usual / 2;

	if (waited < most && most - waited > 50) {
		return (uint32_t)(most - waited);
	}
	/* an eighth of the wait so far, 50 us to 1 ms, then a 32nd (a write's flush takes up to 400 ms), 10 ms at most */
	return waited < 400 ? 50 : waited < 8000 ? (uint32_t)(waited / 8) : waited < 32000 ? 1000 :
	       waited < 320000 ? (uint32_t)(waited / 32) : 10000;
}

static inline void
ufs_wait_took(uint32_t *usual, uint64_t us)
{
	const uint32_t took = us < 1000000 ? (uint32_t)us : 1000000;

	*usual = took < *usual ? took : *usual + (took - *usual) / 64;
}
