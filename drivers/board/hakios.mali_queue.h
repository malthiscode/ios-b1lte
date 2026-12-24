/*
 * The order of the Mali's jobs (mali.c), apart from the registers so that a host test can run it
 * (hakios.mali_queue_test.c). One queue, its head the job on the GPU, one job at a time whatever the slot: a pass's
 * fragment chain reads the tiler heap its vertex chain wrote, and every pass of a program writes the same heap.
 *
 * Two things may run the head: the worker thread (`worker_has`), or the job interrupt, which starts the next job itself
 * (`running`: mali_direct). Never both, and none while `paused` (the page tables, the clock, the kernel's own job).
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
	bool keep_start, keep_end;      /* the caches left as they are at its start, at its end (mali_pair) */
};

struct mali_jobs {
	struct mali_job job[MALI_QUEUE];
	unsigned head, count;
	uint64_t queued_seq, done_seq;
	uint64_t wanted;                /* the first job someone sleeps for; ~0: none */
	bool room_wanted;               /* someone sleeps until the queue has room */
	bool paused, worker_has, running;
	bool kept;                      /* the job before left the caches as they were, for the next one */
};

/* who to wake, once the lock is let go */
enum { MQ_WAITERS = 1, MQ_ROOM = 2, MQ_PAUSER = 4, MQ_WORKER = 8 };

static inline uint64_t
mq_put(struct mali_jobs *q, uint64_t chain, bool fragment, bool paired, uint64_t now)
{
	struct mali_job *j = &q->job[(q->head + q->count) % MALI_QUEUE];

	*j = (struct mali_job) { .chain = chain, .seq = ++q->queued_seq, .queued = now, .fragment = fragment, .paired = paired };
	q->count++;
	return j->seq;
}

/* The head, about to run. */
static inline struct mali_job *
mq_take(struct mali_jobs *q, bool pair, uint64_t now)
{
	struct mali_job *j = &q->job[q->head];

	j->began = now;
	j->keep_start = q->kept;
	j->keep_end = q->kept = pair && !j->fragment && q->count > 1 && q->job[(q->head + 1) % MALI_QUEUE].paired;
	return j;
}

/* The job the interrupt's side may start now, taken; NULL: none. */
static inline struct mali_job *
mq_start(struct mali_jobs *q, bool allowed, bool pair, uint64_t now)
{
	if (!allowed || q->paused || q->worker_has || q->running || q->count == 0) {
		return NULL;
	}
	q->running = true;
	return mq_take(q, pair, now);
}

/* The head is over, whoever ran it. */
static inline unsigned
mq_end(struct mali_jobs *q, bool failed)
{
	unsigned wake = 0;

	q->done_seq = q->job[q->head].seq;
	q->head = (q->head + 1) % MALI_QUEUE;
	q->count--;
	q->running = q->worker_has = false;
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
