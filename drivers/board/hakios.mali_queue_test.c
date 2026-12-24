/* The Mali's queue against a made-up GPU: cc -Wall -Wextra -o /tmp/t drivers/board/hakios.mali_queue_test.c && /tmp/t */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "hakios.mali_queue.h"

static struct mali_jobs q = { .wanted = ~0ull };
static uint64_t on_gpu, last_ran, last_chain;     /* the job on the GPU (0: none) */
static bool direct, last_kept;

static void
begins(struct mali_job *j)
{
	assert(on_gpu == 0);                            /* one at a time */
	assert(j->seq == last_ran + 1);                 /* in the order given, each once */
	assert(j->chain == j->seq * 64);
	assert(!j->keep_start || (last_kept && j->paired && j->fragment));
	assert(!last_kept || j->keep_start);            /* caches left dirty are for the very next job */
	on_gpu = j->seq;
	last_chain = j->chain;
	last_kept = j->keep_end;
}

static void
start(bool pair)
{
	struct mali_job *j = mq_start(&q, direct, pair, 1);

	if (j != NULL) {
		begins(j);
	}
}

int
main(void)
{
	uint64_t direct_jobs = 0, worker_jobs = 0, asked = 0;

	srand(27);
	for (long turn = 0; turn < 5000000; turn++) {
		bool pair = rand() % 2;

		switch (rand() % 8) {
		case 0: case 1:                                         /* a pass: a vertex chain, then its fragment chain */
			if (q.count + 2 <= MALI_QUEUE) {
				mq_put(&q, (q.queued_seq + 1) * 64, false, false, 1);
				start(pair);
				mq_put(&q, (q.queued_seq + 1) * 64, true, true, 1);
				start(pair);
			}
			break;
		case 2: case 3: case 4:                                 /* the job on the GPU ends, one in 64 with a fault */
			if (on_gpu != 0) {
				bool failed = rand() % 64 == 0;

				assert(q.running != q.worker_has);
				direct_jobs += q.running;
				worker_jobs += q.worker_has;
				last_ran = on_gpu;
				on_gpu = 0;
				last_kept = last_kept && !failed;
				unsigned wake = mq_end(&q, failed);
				assert(q.done_seq == last_ran);
				if (asked != 0 && q.done_seq >= asked) {
					assert(wake & MQ_WAITERS);      /* no one is left asleep */
					asked = 0;
				}
				start(pair);
			}
			break;
		case 5:                                                 /* the worker, when the interrupt does not run them */
			if (!direct && !q.paused && !q.running && !q.worker_has && q.count != 0) {
				q.worker_has = true;
				begins(mq_take(&q, pair, 1));
			}
			break;
		case 6:                                                 /* a pause: over only once nothing runs */
			if (!q.paused) {
				q.paused = true;
			} else if (on_gpu == 0) {
				if (rand() % 4 == 0) {
					direct = !direct;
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
		assert(!direct || q.count == 0 || on_gpu != 0 || q.paused);
	}
	assert(direct_jobs > 100000 && worker_jobs > 10000);
	printf("in order: %llu jobs started by the interrupt, %llu by the worker\n", (unsigned long long)direct_jobs,
	    (unsigned long long)worker_jobs);
	return 0;
}
