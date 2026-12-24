/*
 * The panel's refresh from a counter that goes up once a refresh and says nothing in between (the S10's DECON): when the
 * refreshes begin and how far apart they are, from the moments the counter was seen to change. Times in absolute time.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* the changes of one counter, seen by looking at it all the time for a while */
struct refresh_edges {
	uint32_t last;                          /* the counter's last value */
	uint32_t count;                         /* changes seen */
	uint64_t first, latest, shortest, longest;
};

static inline void
refresh_edge(struct refresh_edges *e, uint32_t value, uint64_t now)
{
	if (value == e->last) {
		return;
	}
	e->last = value;
	if (e->count++ == 0) {
		e->first = now;
	} else {
		uint64_t gap = now - e->latest;

		e->shortest = e->count == 2 || gap < e->shortest ? gap : e->shortest;
		e->longest = gap > e->longest ? gap : e->longest;
	}
	e->latest = now;
}

/* The time between two changes, or 0 unless they are a refresh between LOWEST and HIGHEST apart, evenly */
static inline uint64_t
refresh_edges_period(const struct refresh_edges *e, uint64_t lowest, uint64_t highest)
{
	uint64_t period = e->count >= 5 ? (e->latest - e->first) / (e->count - 1) : 0;

	return period >= lowest && period <= highest && e->longest - e->shortest < period / 4 ? period : 0;
}

/*
 * A refresh seen to begin at EDGE, REF having begun one long ago: the period, better known the further apart they are (each is
 * seen some 20 us late: over 32 refreshes and more, a microsecond of the period).
 */
static inline uint64_t
refresh_period(uint64_t ref, uint64_t edge, uint64_t period)
{
	uint64_t n = (edge - ref + period / 2) / period;

	return n >= 32 ? (edge - ref) / n : period;
}

/* The tick after LAST, on its beat: the ones NOW has already passed are left out and counted in MISSED, the beat is kept */
static inline uint64_t
refresh_tick(uint64_t last, uint64_t now, uint64_t period, uint32_t *missed)
{
	uint64_t next = last + period;

	if (last == 0 || next > now + 2 * period) {
		return now + period;
	}
	if (next <= now) {
		uint64_t passed = (now - next) / period + 1;

		*missed += (uint32_t)passed;
		next += passed * period;
	}
	return next;
}
