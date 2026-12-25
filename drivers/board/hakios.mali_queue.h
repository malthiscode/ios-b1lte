/*
 * The order of the Mali's jobs (mali.c), apart from the registers so that a host test can run it
 * (hakios.mali_queue_test.c). One queue, started in its order. A job waits for the end of every job before it, but for
 * two cases (`both`: mali_direct 2), so that two jobs at most are the GPU's:
 *   - the one before runs on the same slot: the slot's _NEXT registers take this one, the GPU starts it at that end;
 *   - an `early` vertex chain, the one before it a fragment chain: they run side by side. The driver says so of a chain
 *     that reads nothing its last pass writes and whose tiler heap is another than its last pass's.
 * A fragment chain never passes its own vertex chain, nor a vertex chain the last fragment chain on its heap: with two
 * heaps by turns that one is two passes back, and over.
 *
 * Two things may run the head: the worker thread (`worker_has`), or the job interrupt, which starts the next job itself
 * (`running`, how many it has there: mali_direct). Never both, and none while `paused` (the page tables, the clock, the kernel's own job).
 * All of it under the one spin lock of mali.c.
 */
#ifndef HAKIOS_MALI_QUEUE_H
#define HAKIOS_MALI_QUEUE_H

#include <stdbool.h>
#include <stdint.h>

#define MALI_QUEUE      512             /* (two frames of the window server's, up to 256 chains each: kHakiosMaliSubmitMany) */

struct mali_job {
	uint64_t chain, seq, queued, began;
	bool fragment, paired;          /* paired: the vertex chain before it is its own pass's, given with it */
	bool early;                     /* a vertex chain that may run beside the fragment chain right before it */
	enum { MJ_WAITS, MJ_ON, MJ_ENDED } state;
	bool keep_start, keep_end;      /* the caches left as they are at its start, at its end (mali_pair) */
};

struct mali_jobs {
	struct mali_job job[MALI_QUEUE];
	unsigned head, count;
	uint64_t queued_seq, done_seq;
	uint64_t wanted;                /* the first job someone sleeps for; ~0: none */
	bool room_wanted;               /* someone sleeps until the queue has room */
	bool paused, worker_has;
	unsigned running;
	bool kept;                      /* the job before left the caches as they were, for the next one */
};

/* who to wake, once the lock is let go */
enum { MQ_WAITERS = 1, MQ_ROOM = 2, MQ_PAUSER = 4, MQ_WORKER = 8 };

static inline uint64_t
mq_put(struct mali_jobs *q, uint64_t chain, bool fragment, bool paired, bool early, uint64_t now)
{
	struct mali_job *j = &q->job[(q->head + q->count) % MALI_QUEUE];

	*j = (struct mali_job) { .chain = chain, .seq = ++q->queued_seq, .queued = now, .fragment = fragment, .paired = paired,
		.early = early };
	q->count++;
	return j->seq;
}

/* The job that begins next, if it may (*SECOND: behind the one its slot runs); NULL: none. */
static inline struct mali_job *
mq_next(struct mali_jobs *q, bool both, bool *second)
{
	const struct mali_job *open = NULL;     /* the one before that is not over */
	unsigned open_at = 0;

	*second = false;
	for (unsigned i = 0; i < q->count; i++) {
		struct mali_job *j = &q->job[(q->head + i) % MALI_QUEUE];

		if (j->state == MJ_ENDED) {
			continue;
		}
		if (j->state == MJ_ON) {
			if (open != NULL) {
				return NULL;            /* two already */
			}
			open = j;
			open_at = i;
			continue;
		}
		if (open == NULL) {
			return j;
		}
		*second = open->fragment == j->fragment;
		return both && (*second || (j->early && open->fragment && open_at + 1 == i)) ? j : NULL;
	}
	return NULL;
}

/* The job mq_next gave, handed to the GPU. */
static inline void
mq_take(struct mali_jobs *q, struct mali_job *j, bool pair, uint64_t now)
{
	const struct mali_job *after = &q->job[(j - q->job + 1) % MALI_QUEUE];
	const bool last = j->seq == q->queued_seq;

	j->state = MJ_ON;
	j->began = now;
	j->keep_start = q->kept;
	j->keep_end = q->kept = pair && !j->fragment && !last && after->paired;
}

/* Whether the interrupt's side may start jobs. */
static inline bool
mq_open(const struct mali_jobs *q)
{
	return !q->paused && !q->worker_has;
}

/* The jobs the GPU has on a slot (the fragments' or the other), the running one first: how many. */
static inline unsigned
mq_on(struct mali_jobs *q, bool fragment, struct mali_job *on[2])
{
	unsigned n = 0;

	for (unsigned i = 0; i < q->count && n < 2; i++) {
		struct mali_job *j = &q->job[(q->head + i) % MALI_QUEUE];

		if (j->state == MJ_WAITS) {
			break;
		}
		if (j->state == MJ_ON && j->fragment == fragment) {
			on[n++] = j;
		}
	}
	return n;
}

/* A job is over, whoever ran it. Numbers are done in order: one that passed another is done with it. */
static inline unsigned
mq_end(struct mali_jobs *q, struct mali_job *j, bool failed)
{
	unsigned wake = 0;

	j->state = MJ_ENDED;
	if (q->worker_has) {
		q->worker_has = false;
	} else {
		q->running--;
	}
	while (q->count != 0 && q->job[q->head].state == MJ_ENDED) {
		q->done_seq = q->job[q->head].seq;
		q->head = (q->head + 1) % MALI_QUEUE;
		q->count--;
	}
	if (failed) {
		q->kept = false;        /* (the GPU was reset: nothing is left in its caches) */
	}
	if (q->done_seq >= q->wanted) {
		q->wanted = ~0ull;      /* (those who wait for a later one ask again) */
		wake |= MQ_WAITERS;
	}
	if (q->room_wanted) {
		q->room_wanted = false;
		wake |= MQ_ROOM;
	}
	return wake;
}

#endif
