/*
 * A sampling profiler for one process (boot-arg hakios_prof=NAME, e.g. backboardd): about 1000 times a second each other
 * CPU running a thread of that process is interrupted (cpu_xcall) and the PC it was at is counted -- the user PC, or
 * the kernel PC when the thread was in the kernel. Every hakios_prof_secs (default 10) the log gets the 60 commonest PCs
 * ("dprof: PC count": a user PC marked u, the return address beside it l, a kernel PC k, its caller's c) and the
 * process's images outside the shared cache with their load addresses and the cache's slide, so the PCs can be named
 * on the host (ipsw dyld a2s for the cache, nm for our own libraries). A cross-call waits while the CPU has interrupts
 * off, so time spent so (a switch, a spin lock's hold) is counted where they come on again: current_thread() called
 * from _enable_preemption() or ml_set_interrupts_enabled() high in the list is that, not those functions' own cost. After Data A Live's pandora_prof.c (ShueiTsuki/data-a-live), without its call stacks.
 */
#include <kern/processor.h>
#include <kern/recount.h>
#include <kern/thread.h>
#include <kern/task.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/misc_protos.h>
#include <kern/kalloc.h>
#include <arm/cpu_data_internal.h>
#include <arm/machine_routines.h>
#include <mach/arm/thread_status.h>
#include <arm64/proc_reg.h>
#include <kdp/kdp_dyld.h>
#include <vm/vm_map.h>
#include <vm/vm_map_xnu.h>
#include <pexpert/pexpert.h>
#include <string.h>

extern char *proc_name_address(void *p);
extern lck_mtx_t tasks_threads_lock;
extern void hakios_tl(const char *format, ...) __printflike(1, 2);
extern kern_return_t cpu_xcall(int cpu_number, broadcastFunc func, void *param);

#define PROF_CPUS       8
#define PROF_SLOTS      8192u           /* distinct PCs a period */

static struct {
	uint64_t pc;
	uint32_t count;
} *prof_pcs;
static uint64_t prof_samples, prof_user, prof_lost;
static task_t prof_task;
/* boot-arg hakios_prof_main=1: the process's main thread alone (its first: the task's oldest thread) -- SpringBoard's
 * turn of 200 ms when an application opens, without its other threads' samples beside it */
static uint32_t prof_main_only;
static thread_t prof_main;
static char prof_name[17];
static bool prof_always;                 /* started by the boot-arg */
static uint32_t prof_once;               /* the USB console's "prof NAME": one report, then the thread ends */
static int prof_param = 1;
static LCK_GRP_DECLARE(prof_grp, "hakios_prof");
static LCK_SPIN_DECLARE(prof_lock, &prof_grp);

static void
prof_count(uint64_t pc)
{
	uint32_t h = (uint32_t)((pc >> 2) * 2654435761u);

	lck_spin_lock(&prof_lock);
	for (uint32_t i = 0; i < 16; i++) {
		uint32_t k = (h + i) % PROF_SLOTS;

		if (prof_pcs[k].pc == pc || prof_pcs[k].pc == 0) {
			prof_pcs[k].pc = pc;
			prof_pcs[k].count++;
			lck_spin_unlock(&prof_lock);
			return;
		}
	}
	prof_lost++;
	lck_spin_unlock(&prof_lock);
}

/*
 * Boot-arg hakios_pmu=1 (or 2) beside hakios_prof=NAME: the core's own counters (the ARMv8 PMU, as Linux's perf reads
 * them) read at each sample as well, and what they counted since the last sample of the same CPU added to the thread
 * found there both times -- when it has not been switched out between them (its c_switch the same) and the samples are
 * at most 3 ms apart: what that thread did in that time. Each report then has a line a thread: its cycles (on the big
 * cores and on the small ones), instructions, and per thousand instructions the events of the set -- 1: L1D refills,
 * L2 refills, last-level misses (reads), and the cycles the back end and the front end stalled; 2: L1I refills, data
 * and instruction TLB walks, mispredicted branches, L3 refills, memory accesses. Why the window server's or
 * SpringBoard's main thread takes 250 ms to open an application on a 2.4 GHz Cortex-A78: few instructions a cycle
 * (waiting on memory) or many instructions (work done that need not be).
 */
#define PMU_THREADS     48
static uint32_t pmu_set;
static uint32_t pmu_ready[PROF_CPUS];
static struct {
	thread_t thread;
	uint32_t c_switch;
	uint64_t at, cyc, ev[6];
} pmu_last[PROF_CPUS];
static struct {
	uint64_t tid, cycBig, cycSmall, ev[6], samples;
} pmu_threads[PMU_THREADS];

static void
pmu_program(void)
{
	static const uint32_t sets[2][6] = {
		{ 0x08, 0x03, 0x17, 0x37, 0x24, 0x23 },      /* INST_RETIRED, L1D_CACHE_REFILL, L2D_CACHE_REFILL, LL_CACHE_MISS_RD, STALL_BACKEND, STALL_FRONTEND */
		{ 0x08, 0x01, 0x34, 0x35, 0x10, 0x2a },      /* INST_RETIRED, L1I_CACHE_REFILL, DTLB_WALK, ITLB_WALK, BR_MIS_PRED, L3D_CACHE_REFILL */
	};
	const uint32_t *e = sets[pmu_set == 2 ? 1 : 0];

	__builtin_arm_wsr64("PMCNTENCLR_EL0", 0xffffffffull);
	__builtin_arm_wsr64("PMINTENCLR_EL1", 0xffffffffull);
	__builtin_arm_wsr64("PMEVTYPER0_EL0", e[0]);
	__builtin_arm_wsr64("PMEVTYPER1_EL0", e[1]);
	__builtin_arm_wsr64("PMEVTYPER2_EL0", e[2]);
	__builtin_arm_wsr64("PMEVTYPER3_EL0", e[3]);
	__builtin_arm_wsr64("PMEVTYPER4_EL0", e[4]);
	__builtin_arm_wsr64("PMEVTYPER5_EL0", e[5]);
	__builtin_arm_wsr64("PMCCFILTR_EL0", 0);
	/* E (enable), LC (a 64-bit cycle counter) */
	__builtin_arm_wsr64("PMCR_EL0", (__builtin_arm_rsr64("PMCR_EL0") & ~0xffull) | 1u | (1u << 6));
	__builtin_arm_wsr64("PMCNTENSET_EL0", 0x8000003full);
	__builtin_arm_isb(15);
}

static void
pmu_sample(thread_t th, int cpu, bool big)
{
	uint64_t cyc, ev[6], now = mach_absolute_time();

	if (cpu < 0 || cpu >= PROF_CPUS) {
		return;
	}
	if (!pmu_ready[cpu]) {
		pmu_program();
		pmu_ready[cpu] = 1;
		pmu_last[cpu].thread = THREAD_NULL;
	}
	cyc = __builtin_arm_rsr64("PMCCNTR_EL0");
	ev[0] = __builtin_arm_rsr64("PMEVCNTR0_EL0");
	ev[1] = __builtin_arm_rsr64("PMEVCNTR1_EL0");
	ev[2] = __builtin_arm_rsr64("PMEVCNTR2_EL0");
	ev[3] = __builtin_arm_rsr64("PMEVCNTR3_EL0");
	ev[4] = __builtin_arm_rsr64("PMEVCNTR4_EL0");
	ev[5] = __builtin_arm_rsr64("PMEVCNTR5_EL0");
	static uint64_t within;
	if (within == 0) {
		nanoseconds_to_absolutetime(3 * NSEC_PER_MSEC, &within);
	}
	if (pmu_last[cpu].thread == th && pmu_last[cpu].c_switch == th->c_switch && now - pmu_last[cpu].at < within) {
		uint64_t tid = thread_tid(th);

		lck_spin_lock(&prof_lock);
		for (unsigned i = 0; i < PMU_THREADS; i++) {
			if (pmu_threads[i].tid == tid || pmu_threads[i].tid == 0) {
				pmu_threads[i].tid = tid;
				if (big) {
					pmu_threads[i].cycBig += cyc - pmu_last[cpu].cyc;
				} else {
					pmu_threads[i].cycSmall += cyc - pmu_last[cpu].cyc;
				}
				for (unsigned k = 0; k < 6; k++) {
					pmu_threads[i].ev[k] += (uint32_t)(ev[k] - pmu_last[cpu].ev[k]);   /* (32-bit counters) */
				}
				pmu_threads[i].samples++;
				break;
			}
		}
		lck_spin_unlock(&prof_lock);
	}
	pmu_last[cpu].thread = th;
	pmu_last[cpu].c_switch = th->c_switch;
	pmu_last[cpu].at = now;
	pmu_last[cpu].cyc = cyc;
	for (unsigned k = 0; k < 6; k++) {
		pmu_last[cpu].ev[k] = ev[k];
	}
}

static void
pmu_report(void)
{
	static const char *names[2][6] = {
		{ "inst", "L1D", "L2", "LLC", "stallBE", "stallFE" },
		{ "inst", "L1I", "dTLBwalk", "iTLBwalk", "brMiss", "L3" },
	};
	const unsigned set = pmu_set == 2 ? 1 : 0;

	lck_spin_lock(&prof_lock);
	for (unsigned i = 0; i < PMU_THREADS && pmu_threads[i].tid != 0; i++) {
		const uint64_t cyc = pmu_threads[i].cycBig + pmu_threads[i].cycSmall, inst = pmu_threads[i].ev[0] ? pmu_threads[i].ev[0] : 1;

		if (cyc < 20000000) {                  /* (under ~10 ms of a big core: not worth a line) */
			continue;
		}
		/* per thousand instructions, and the stalls in tenths of a per cent of the cycles (set 1) */
		hakios_tl("dpmu: tid %llu: %llu Mcycles (%llu on small cores), %llu Minst, IPC %llu.%02llu; per 1000 inst %s %llu, %s %llu, %s %llu; "
		    "%s %llu, %s %llu%s (%llu samples)\n", pmu_threads[i].tid, cyc / 1000000, pmu_threads[i].cycSmall / 1000000,
		    pmu_threads[i].ev[0] / 1000000, inst * 100 / (cyc ? cyc : 1) / 100, inst * 100 / (cyc ? cyc : 1) % 100,
		    names[set][1], pmu_threads[i].ev[1] * 1000 / inst, names[set][2], pmu_threads[i].ev[2] * 1000 / inst,
		    names[set][3], pmu_threads[i].ev[3] * 1000 / inst,
		    names[set][4], set == 0 ? pmu_threads[i].ev[4] * 1000 / (cyc ? cyc : 1) : pmu_threads[i].ev[4] * 1000 / inst,
		    names[set][5], set == 0 ? pmu_threads[i].ev[5] * 1000 / (cyc ? cyc : 1) : pmu_threads[i].ev[5] * 1000 / inst,
		    set == 0 ? " (stalls per 1000 cycles)" : "", pmu_threads[i].samples);
	}
	bzero(pmu_threads, sizeof(pmu_threads));
	lck_spin_unlock(&prof_lock);
}

static void
prof_sample_cpu(void *arg __unused)
{
	thread_t th = current_thread();
	cpu_data_t *cd = getCpuDatap();
	const arm_saved_state_t *st;

	/* (an idle processor's own thread is kernel_task's too: no work) */
	if (th == THREAD_NULL || (th->state & TH_IDLE) || get_threadtask(th) != prof_task || (st = (const arm_saved_state_t *)cd->cpu_int_state) == NULL ||
	    (prof_main_only && th != prof_main)) {
		return;
	}
	if (pmu_set != 0) {
		pmu_sample(th, cpu_number(), cd->cpu_cluster_type != CLUSTER_TYPE_E);
	}
	if (PSR64_IS_USER(get_saved_state_cpsr(st))) {
		prof_count(get_saved_state_pc(st) & 0x0000ffffffffffffull);   /* (the PAC bits off) */
		/* ... and who called the leaf it is in (its return address, LR): marked 2 */
		prof_count((get_saved_state_lr(st) & 0x0000fffffffffffcull) | 2);
		prof_user++;
	} else {
		prof_count(get_saved_state_pc(st) | 1);                         /* (odd: a kernel PC) */
		/* ... and its caller's return address, marked 3: a leaf's own PC (current_thread(), a lock's
		 * spin) says only that it is called often, not by whom */
		uint64_t lr = get_saved_state_lr(st), pc = get_saved_state_pc(st), fp = get_saved_state_fp(st);

		if (pc - lr + 1024 < 2048 && fp >= th->kernel_stack && fp + 16 <= th->kernel_stack + kernel_stack_size) {
			/* (LR left by a call that function made itself: its caller is in its frame) */
			lr = ((const uint64_t *)fp)[1] | 0xffff800000000000ull;
		}
		prof_count((lr & ~3ull) | 3);
	}
	prof_samples++;
}

static void
prof_images(task_t task)
{
	struct user64_dyld_all_image_infos infos;
	vm_map_t map = get_task_map_reference(task);

	if (map == VM_MAP_NULL) {
		return;
	}
	if (task->all_image_info_addr != 0 &&
	    vm_map_read_user(map, task->all_image_info_addr, &infos, sizeof(infos)) == KERN_SUCCESS && infos.infoArray != 0) {
		hakios_tl("dprof: images %u, shared cache at %#llx slide %#llx, kernel slide %#lx\n", infos.infoArrayCount,
		    infos.sharedCacheBaseAddress, infos.sharedCacheSlide, (unsigned long)vm_kernel_slide);
		for (uint32_t i = 0; i < infos.infoArrayCount && i < 1024; i++) {
			struct user64_dyld_image_info img;
			char path[160];

			if (vm_map_read_user(map, infos.infoArray + i * sizeof(img), &img, sizeof(img)) != KERN_SUCCESS) {
				break;
			}
			if (infos.sharedCacheBaseAddress && img.imageLoadAddress >= infos.sharedCacheBaseAddress &&
			    img.imageLoadAddress < infos.sharedCacheBaseAddress + (8ULL << 30)) {
				continue;
			}
			bzero(path, sizeof(path));
			(void)vm_map_read_user(map, img.imageFilePath, path, sizeof(path) - 1);
			hakios_tl("dprof: image %#llx %s\n", img.imageLoadAddress, path);
		}
	}
	vm_map_deallocate(map);
}

static void
prof_report(void)
{
	static struct {
		uint64_t pc;
		uint32_t count;
	} top[100];
	uint64_t samples, user;
	boolean_t istate;

	bzero(top, sizeof(top));
	/*
	 * (prof_count() takes the lock in a cross-call's interrupt: one that reached this processor while
	 * this thread held it with interrupts on -- sent before the thread moved here -- would spin on it for
	 * good)
	 */
	istate = ml_set_interrupts_enabled(FALSE);
	lck_spin_lock(&prof_lock);
	for (uint32_t k = 0; k < PROF_SLOTS; k++) {
		uint32_t c = prof_pcs[k].count;

		if (c == 0) {
			continue;
		}
		for (unsigned t = 0; t < 100; t++) {
			if (c > top[t].count) {
				memmove(&top[t + 1], &top[t], (99 - t) * sizeof(top[0]));
				top[t].pc = prof_pcs[k].pc;
				top[t].count = c;
				break;
			}
		}
	}
	samples = prof_samples;
	user = prof_user;
	prof_samples = prof_user = 0;
	lck_spin_unlock(&prof_lock);
	ml_set_interrupts_enabled(istate);
	hakios_tl("dprof: %s: %llu samples (%llu in user code), %llu lost, kernel slide %#lx\n", prof_name, samples, user, prof_lost,
	    (unsigned long)vm_kernel_slide);
	for (unsigned t = 0; t < 100 && top[t].count; t++) {
		hakios_tl("dprof: %c %#llx %u\n", "ulkc"[((top[t].pc & 1) << 1) | ((top[t].pc & 2) >> 1)], top[t].pc & ~3ull,
		    top[t].count);
	}
	/* (the console's "prof NAME": every PC as well, "dprof: all u1a2b3c4d*2 ..." -- a program whose time is spread over
	 * thousands of them has a tenth of its samples in the 100 above. This thread takes the samples: none come now) */
	if (prof_once) {
		char line[176];
		int at = 0;

		for (uint32_t k = 0; k < PROF_SLOTS; k++) {
			uint64_t pc = prof_pcs[k].pc;

			if (prof_pcs[k].count != 0) {
				at += scnprintf(line + at, sizeof(line) - (size_t)at, " %c%llx*%u",
				    "ulkc"[((pc & 1) << 1) | ((pc & 2) >> 1)], pc & ~3ull, prof_pcs[k].count);
			}
			if (at > (int)sizeof(line) - 32 || (at != 0 && k == PROF_SLOTS - 1)) {
				hakios_tl("dprof: all%s\n", line);
				at = 0;
			}
		}
	}
	istate = ml_set_interrupts_enabled(FALSE);
	lck_spin_lock(&prof_lock);
	bzero(prof_pcs, PROF_SLOTS * sizeof(prof_pcs[0]));
	lck_spin_unlock(&prof_lock);
	ml_set_interrupts_enabled(istate);
}

static task_t
prof_find(void)
{
	task_t found = TASK_NULL, task;

	lck_mtx_lock(&tasks_threads_lock);
	queue_iterate(&tasks, task, task_t, tasks) {
		void *p = get_bsdtask_info(task);
		char pid[12] = "";

		/* (by number too: several processes can have one name, and the first be asleep) */
		if (p != NULL) {
			snprintf(pid, sizeof(pid), "%d", proc_pid(p));
		}
		if (p != NULL && (strncmp(proc_name_address(p), prof_name, 16) == 0 || strcmp(pid, prof_name) == 0)) {
			task_reference(task);
			found = task;
			task_lock(task);
			prof_main = queue_empty(&task->threads) ? THREAD_NULL : (thread_t)queue_first(&task->threads);
			task_unlock(task);
			break;
		}
	}
	lck_mtx_unlock(&tasks_threads_lock);
	return found;
}

static void
prof_thread(__unused void *arg, __unused wait_result_t wr)
{
	uint32_t secs = 10;

	PE_parse_boot_argn("hakios_prof_secs", &secs, sizeof(secs));
	secs = MAX(secs, 1);    /* (0 would be a division by zero below, as a product that wrapped to 0 in 32 bits) */
	PE_parse_boot_argn("hakios_pmu", &pmu_set, sizeof(pmu_set));
	PE_parse_boot_argn("hakios_prof_main", &prof_main_only, sizeof(prof_main_only));
	for (uint64_t tick = 1;; tick++) {
		delay(1000);
		if (prof_task == TASK_NULL || !prof_task->active) {
			if (tick % 1000 == 0) {
				if (prof_task != TASK_NULL) {
					task_deallocate(prof_task);
				}
				prof_task = prof_find();
				if (prof_once && prof_task == TASK_NULL) {
					hakios_tl("dprof: %s: no such process\n", prof_name);
					os_atomic_store(&prof_once, 0, release);
					return;
				}
			}
			continue;
		}
		for (int cpu = 0; cpu < PROF_CPUS && cpu <= ml_get_max_cpu_number(); cpu++) {
			cpu_data_t *cd = cpu_datap(cpu);
			thread_t t = cd != NULL ? cd->cpu_active_thread : THREAD_NULL;

			if (cpu == cpu_number() || t == THREAD_NULL || get_threadtask(t) != prof_task ||
			    (cpu_to_processor(cpu) != PROCESSOR_NULL && t == cpu_to_processor(cpu)->idle_thread)) {
				continue;
			}
			(void)cpu_xcall(cpu, prof_sample_cpu, &prof_param);
		}
		if (tick % (secs * 1000ull) == 0) {
			prof_images(prof_task);
			prof_report();
			if (pmu_set != 0) {
				pmu_report();
			}
			if (prof_once) {
				task_deallocate(prof_task);
				prof_task = TASK_NULL;
				os_atomic_store(&prof_once, 0, release);
				return;
			}
		}
	}
}

/*
 * hakios_prof=all: no PCs, only who is on each CPU, a thousand times a second -- the process each CPU's active thread
 * belongs to (the idle thread counted as "idle") -- and every hakios_prof_secs the processes that had the most of them:
 * which process keeps the cores busy, before asking what in it does.
 */
#define ALL_SLOTS       64

static void
prof_all_thread(__unused void *arg, __unused wait_result_t wr)
{
	static struct {
		char name[17];
		uint32_t count;
	} seen[ALL_SLOTS];
	uint32_t secs = 10, total = 0;

	PE_parse_boot_argn("hakios_prof_secs", &secs, sizeof(secs));
	secs = MAX(secs, 1);    /* (0 would be a division by zero below, as a product that wrapped to 0 in 32 bits) */
	for (uint64_t tick = 1;; tick++) {
		delay(1000);
		for (int cpu = 0; cpu < PROF_CPUS && cpu <= ml_get_max_cpu_number(); cpu++) {
			cpu_data_t *cd = cpu_datap(cpu);
			thread_t t = cd != NULL ? cd->cpu_active_thread : THREAD_NULL;
			const char *name = "?";
			char own[17];

			if (cpu == cpu_number() || t == THREAD_NULL) {
				continue;
			}
			if (cpu_to_processor(cpu) != PROCESSOR_NULL && t == cpu_to_processor(cpu)->idle_thread) {
				name = "idle";
			} else {
				task_t task = get_threadtask(t);
				void *p = task != TASK_NULL ? get_bsdtask_info(task) : NULL;

				if (task == kernel_task) {
					name = "kernel_task";
				} else if (p != NULL) {
					strlcpy(own, proc_name_address(p), sizeof(own));
					name = own;
				}
			}
			total++;
			for (unsigned i = 0; i < ALL_SLOTS; i++) {
				if (seen[i].count == 0 || strncmp(seen[i].name, name, 16) == 0) {
					if (seen[i].count == 0) {
						strlcpy(seen[i].name, name, sizeof(seen[i].name));
					}
					seen[i].count++;
					break;
				}
			}
		}
		if (tick % (secs * 1000ull) == 0 && total != 0) {
			char line[400];
			int at = 0;

			for (unsigned n = 0; n < 12; n++) {
				unsigned best = ALL_SLOTS;

				for (unsigned i = 0; i < ALL_SLOTS; i++) {
					if (seen[i].count != 0 && (best == ALL_SLOTS || seen[i].count > seen[best].count)) {
						best = i;
					}
				}
				if (best == ALL_SLOTS) {
					break;
				}
				at += snprintf(line + at, sizeof(line) - (size_t)at, " %s %u%%", seen[best].name,
				    seen[best].count * 100 / total);
				seen[best].count = 0;
			}
			hakios_tl("dprof: who is on the CPUs (%u samples):%s\n", total, line);
			bzero(seen, sizeof(seen));
			total = 0;
		}
	}
}

void hakios_prof_start(void);

void
hakios_prof_start(void)
{
	thread_t thread;

	if (!PE_parse_boot_arg_str("hakios_prof", prof_name, sizeof(prof_name)) || prof_name[0] == 0) {
		return;
	}
	prof_always = true;
	if (strcmp(prof_name, "all") == 0) {
		if (kernel_thread_start_priority(prof_all_thread, NULL, BASEPRI_KERNEL, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
		return;
	}
	prof_pcs = kalloc_data(PROF_SLOTS * sizeof(prof_pcs[0]), Z_WAITOK | Z_ZERO);
	if (prof_pcs != NULL && kernel_thread_start_priority(prof_thread, NULL, BASEPRI_KERNEL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}

/* The USB console's "prof NAME" or "prof PID": one report of it (kernel_task as well), hakios_prof_secs after it is found. */
void hakios_prof_run(const char *name);

void
hakios_prof_run(const char *name)
{
	thread_t thread;

	/* (the boot-arg's profiler never ends: it keeps the samples) */
	if (name[0] == 0 || prof_always || !os_atomic_cmpxchg(&prof_once, 0, 1, acq_rel)) {
		return;
	}
	if (prof_pcs == NULL) {
		prof_pcs = kalloc_data(PROF_SLOTS * sizeof(prof_pcs[0]), Z_WAITOK | Z_ZERO);
	}
	strlcpy(prof_name, name, sizeof(prof_name));
	if (prof_pcs != NULL && kernel_thread_start_priority(prof_thread, NULL, BASEPRI_KERNEL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		os_atomic_store(&prof_once, 0, release);
	}
}

/* When the current thread last became ready to run, its priorities and its cluster: what a late waker says of itself. */
void hakios_thread_ready(uint64_t *since, int *pri, int *base, unsigned *cluster);

void
hakios_thread_ready(uint64_t *since, int *pri, int *base, unsigned *cluster)
{
	thread_t self = current_thread();

	*since = self->last_made_runnable_time;
	*pri = self->sched_pri;
	*base = self->base_pri;
	*cluster = getCpuDatap()->cpu_cluster_id;
}

/*
 * The console's "top", after the processes: what each core did since the last top -- its time not idle, in interrupts,
 * and how often it went to sleep -- and the kernel's threads that used most. The cores' time beside the processes' says
 * what no process alive is charged with: one that ended since, and the idle threads' own work.
 */
void b2l_ktop(void (*out)(const char *, ...), uint64_t span_ns);
extern void bsd_getthreadname(void *uth, char *buffer);

#define KTOP_THREADS    512
#define KTOP_LINES      14

void
b2l_ktop(void (*out)(const char *, ...), uint64_t span_ns)
{
	/* (the USB console's thread alone calls it) */
	static struct ktop_thread { uint64_t tid, time; uint32_t c_switch; } last[KTOP_THREADS], now[KTOP_THREADS];
	static struct { uint64_t idle, interrupts, sleeps; } cores[PROF_CPUS];
	static unsigned nlast;
	static uint64_t at;
	struct { uint64_t time, continuation; uint32_t c_switch; char name[MAXTHREADNAMESIZE]; } best[KTOP_LINES] = { 0 };
	const ml_topology_info_t *topology = ml_get_topology_info();
	const uint64_t before = at;
	unsigned n = 0;
	thread_t thread;

	at = mach_absolute_time();
	for (unsigned i = 0; i < topology->num_cpus && i < PROF_CPUS; i++) {
		processor_t processor = cpu_to_processor((int)topology->cpus[i].cpu_id);
		struct recount_usage usage = { 0 };
		uint64_t idle = 0, busy, in_interrupts;

		if (processor == PROCESSOR_NULL) {
			continue;
		}
		recount_processor_usage(&processor->pr_recount, &usage, &idle);
		const uint64_t interrupts = processor->pr_recount.rpr_interrupt_duration_mach;
		const uint64_t sleeps = os_atomic_load(&processor->pr_recount.rpr_idle_count, relaxed);
		const uint64_t span = at - before, slept = idle - cores[i].idle;

		absolutetime_to_nanoseconds(span > slept ? span - slept : 0, &busy);
		absolutetime_to_nanoseconds(interrupts - cores[i].interrupts, &in_interrupts);
		if (span_ns != 0 && before != 0) {
			out("usb: core %u (%#x): busy %llu ms (%llu%%), %llu ms in interrupts, asleep %llu times a second\n", i,
			    topology->cpus[i].phys_id, busy / NSEC_PER_MSEC, busy * 100 / span_ns, in_interrupts / NSEC_PER_MSEC,
			    (sleeps - cores[i].sleeps) * NSEC_PER_SEC / span_ns);
		}
		cores[i].idle = idle;
		cores[i].interrupts = interrupts;
		cores[i].sleeps = sleeps;
	}

	task_lock(kernel_task);
	queue_iterate(&kernel_task->threads, thread, thread_t, task_threads) {
		struct recount_usage usage = { 0 };
		uint64_t time;
		uint32_t switches;
		unsigned k, l;

		if ((thread->options & TH_OPT_IDLE_THREAD) || n >= KTOP_THREADS) {
			continue;
		}
		recount_thread_usage(thread, &usage);
		now[n].tid = thread_tid(thread);
		now[n].time = time = recount_usage_time_mach(&usage);
		now[n].c_switch = switches = thread->c_switch;
		n++;
		for (k = 0; k < nlast; k++) {
			if (last[k].tid == now[n - 1].tid) {
				time -= last[k].time;
				switches -= last[k].c_switch;
				break;
			}
		}
		for (l = KTOP_LINES; l > 0 && best[l - 1].time < time; l--) {
		}
		if (l < KTOP_LINES) {
			memmove(&best[l + 1], &best[l], (KTOP_LINES - 1 - l) * sizeof(best[0]));
			bzero(&best[l], sizeof(best[l]));
			best[l].time = time;
			best[l].c_switch = switches;
			best[l].continuation = (uint64_t)VM_KERNEL_STRIP_PTR(thread->continuation);
			bsd_getthreadname(get_bsdthread_info(thread), best[l].name);
		}
	}
	task_unlock(kernel_task);
	memcpy(last, now, n * sizeof(now[0]));
	nlast = n;
	for (unsigned l = 0; span_ns != 0 && l < KTOP_LINES && best[l].time != 0; l++) {
		uint64_t ns;

		absolutetime_to_nanoseconds(best[l].time, &ns);
		out("usb: kernel thread %-28s %#llx: %llu ms (%llu%%), on %llu times a second\n", best[l].name[0] ? best[l].name : "?",
		    best[l].continuation, ns / NSEC_PER_MSEC, ns * 100 / span_ns, best[l].c_switch * NSEC_PER_SEC / span_ns);
	}
}
