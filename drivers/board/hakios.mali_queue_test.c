/* The Mali's queue against a made-up GPU: cc -Wall -Wextra -o /tmp/t drivers/board/hakios.mali_queue_test.c && /tmp/t */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "hakios.mali_queue.h"

static struct mali_jobs q = { .wanted = ~0ull };
static unsigned mode;                           /* mali_direct */
static uint64_t slot[2][2];                     /* the made-up GPU: a slot's running job and its next (0: none) */
static uint8_t over[1 << 22], heap_of[1 << 22], early_of[1 << 22]; /* by seq */
static uint64_t at_once, behind, last_begun;
static bool last_kept;

static bool
on_gpu(void)
{
	return slot[0][0] != 0 || slot[1][0] != 0;
}

/* The GPU begins a job: is all it needs over, whatever the queue thought? */
static void
runs(uint64_t seq, bool fragment)
{
	const uint64_t other = slot[fragment ? 1 : 0][0];

	for (uint64_t s = q.done_seq + 1; s < seq; s++) {
		assert(over[s] || s == other);          /* alone, or beside the one job of the other slot */
	}
	if (other != 0) {
		assert(!fragment);                      /* a fragment chain begins after its vertex chain, always */
		assert(other + 1 == seq && early_of[seq]);
		assert(heap_of[other] != heap_of[seq]); /* the heap it writes is not the one being read */
		at_once++;
	}
}

static bool
start(bool pair)
{
	struct mali_job *j;
	bool second, any = false;

	while (mode != 0 && mq_open(&q) && (j = mq_next(&q, mode == 2, &second)) != NULL) {
		uint64_t *mine = slot[j->fragment ? 0 : 1];

		mq_take(&q, j, pair, 1);
		q.running++;
		assert(q.running <= 2 && j->seq == last_begun + 1 && j->chain == j->seq * 64);
		assert(!j->keep_start || (last_kept && j->paired && j->fragment));
		assert(!last_kept || j->keep_start);    /* caches left dirty are for the very next job */
		last_begun = j->seq;
		last_kept = j->keep_end;
		assert(second == (mine[0] != 0) && mine[1] == 0);
		mine[second] = j->seq;
		behind += second;
		if (!second) {
			runs(j->seq, j->fragment);
		}
		any = true;
	}
	return any;
}

static struct mali_job *
job(uint64_t seq)
{
	return &q.job[(q.head + (seq - q.done_seq - 1)) % MALI_QUEUE];
}

int
main(void)
{
	uint64_t asked = 0, by_worker = 0, faults = 0;
	unsigned heap = 0;

	srand(27);
	for (long turn = 0; turn < 6000000; turn++) {
		const bool pair = rand() % 2;
		unsigned wake = 0;

		switch (rand() % 8) {
		case 0: case 1:                                         /* a pass; one in 8 with a compute chain before it */
			if (q.count + 3 <= MALI_QUEUE && q.queued_seq + 3 < sizeof(over)) {
				const bool compute = rand() % 8 == 0;
				/* what the driver may say: right after a fragment chain, on the other heap */
				const bool early = !compute && rand() % 8 != 0 && q.queued_seq != 0 && heap_of[q.queued_seq] != 2;

				heap ^= 1;
				if (compute) {
					heap_of[q.queued_seq + 1] = 2;
					mq_put(&q, (q.queued_seq + 1) * 64, false, false, false, 1);
				}
				heap_of[q.queued_seq + 1] = heap_of[q.queued_seq + 2] = (uint8_t)heap;
				early_of[q.queued_seq + 1] = early;
				mq_put(&q, (q.queued_seq + 1) * 64, false, false, early, 1);
				start(pair);
				mq_put(&q, (q.queued_seq + 1) * 64, true, true, false, 1);
				start(pair);
			}
			break;
		case 2: case 3: case 4: {                               /* the GPU gets on, one time in 64 with a fault */
			if (!on_gpu()) {
				break;
			}
			if (rand() % 64 == 0) {
				struct mali_job *lost[2];
				unsigned n = 0;

				for (int s = 0; s < 2; s++) {
					struct mali_job *on[2];
					unsigned here = q.worker_has ? 0 : mq_on(&q, s == 0, on);

					assert(q.worker_has || here == (slot[s][0] != 0) + (slot[s][1] != 0));
					for (unsigned i = 0; i < here; i++) {
						assert(on[i]->seq == slot[s][i]);
						lost[n++] = on[i];
					}
				}
				if (q.worker_has) {
					lost[n++] = job(q.done_seq + 1);
				}
				assert(n == 1 || n == 2);
				slot[0][0] = slot[0][1] = slot[1][0] = slot[1][1] = 0;
				for (unsigned i = 0; i < n; i++) {
					over[lost[i]->seq] = 1;
					wake |= mq_end(&q, lost[i], true);
				}
				last_kept = false;
				faults++;
			} else {
				const int s = slot[0][0] != 0 && (slot[1][0] == 0 || rand() % 2) ? 0 : 1;
				/* the interrupt may come after both of a slot's jobs are over */
				const int ends = slot[s][1] != 0 && rand() % 4 == 0 ? 2 : 1;
				struct mali_job *on[2];
				const bool worker = q.worker_has;

				if (worker) {
					on[0] = job(q.done_seq + 1);
					by_worker++;
				} else {
					assert(mq_on(&q, s == 0, on) >= (unsigned)ends);
				}
				for (int i = 0; i < ends; i++) {
					assert(on[i]->seq == slot[s][0]);
					over[slot[s][0]] = 1;
					slot[s][0] = slot[s][1];
					slot[s][1] = 0;
					if (slot[s][0] != 0) {
						runs(slot[s][0], s == 0);       /* the hardware starts it, not the queue */
					}
				}
				for (int i = 0; i < ends; i++) {
					wake |= mq_end(&q, on[i], false);
				}
			}
			for (uint64_t s = q.done_seq; s != 0 && s + 4 > q.done_seq; s--) {
				assert(over[s]);                /* done means over, and all before it */
			}
			if (asked != 0 && q.done_seq >= asked) {
				assert(wake & MQ_WAITERS);      /* no one is left asleep */
				asked = 0;
			}
			start(pair);
			break;
		}
		case 5:                                                 /* the worker, when the interrupt does not run them */
			if (mode == 0 && !q.paused && q.running == 0 && !q.worker_has && q.count != 0) {
				bool second;
				struct mali_job *j = mq_next(&q, false, &second);

				assert(j == &q.job[q.head] && !second && j->seq == last_begun + 1);
				q.worker_has = true;
				mq_take(&q, j, pair, 1);
				assert(!last_kept || j->keep_start);
				last_kept = j->keep_end;
				last_begun = j->seq;
				slot[j->fragment ? 0 : 1][0] = j->seq;
				runs(j->seq, j->fragment);
			}
			break;
		case 6:                                                 /* a pause: over only once nothing runs */
			if (!q.paused) {
				q.paused = true;
			} else if (!on_gpu()) {
				assert(q.running == 0);
				if (rand() % 4 == 0) {
					mode = (unsigned)rand() % 8 == 0 ? 0 : 1 + (unsigned)rand() % 2;
				}
				q.paused = false;
				start(pair);
			}
			break;
		case 7:
			if (asked == 0 && q.queued_seq > q.done_seq) {
				asked = q.done_seq + 1 + (uint64_t)rand() % (q.queued_seq - q.done_seq);
				q.wanted = asked < q.wanted ? asked : q.wanted;
			}
			break;
		}
		/* nothing stands still: a job waits only for one that runs, for a pause, or for the worker */
		assert(mode == 0 || q.count == 0 || on_gpu() || q.paused);
	}
	assert(at_once > 100000 && behind > 10000 && by_worker > 10000 && faults > 10000);
	printf("in order: %llu jobs, %llu begun beside another, %llu behind one on its slot, %llu by the worker, %llu faults\n",
	    (unsigned long long)q.done_seq, (unsigned long long)at_once, (unsigned long long)behind,
	    (unsigned long long)by_worker, (unsigned long long)faults);
	return 0;
}
