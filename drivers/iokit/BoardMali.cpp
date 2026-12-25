/*
 * B2L (Galaxy S10) port of HakiOS's HakiosMali IOKit service, B1L-0029 / GPU step G3 (docs/gpu-plan.md). Taken from
 * Scion-Project/hackios-xnu-kernel drivers/gpu/hakios.mali.cpp under the Apple Public Source License 2.0, as that file
 * is. Changes, marked "B2L": the IOSurfaces are this kernel's B2LSurface (pixels at offset 0 of `memory`, no scan-out
 * pool, no client-memory surfaces, no display use counts); the service keeps HakiOS's class names so that its libdrm
 * (tools/mesa/hakios-drm, matching "HakiosMali") is used unchanged; the test picture request is answered but not shown.
 * HakiOS's own description follows.
 */
/*
 * HakiosMali: the Galaxy S9's Mali-G72 for programs to draw with.
 *
 * Where it comes from: HakiOS's RedwoodMali, the same service for the Infinix Hot 20's Mali-G52,
 * kernel/iokit/Kernel/RedwoodMali.cpp of github.com/oosexgang/hakios-mt6768 at commit 93ea250 (Apple Public Source
 * License 2.0, as every file of that repository's kernel/ is), renamed: RedwoodMali to HakiosMali, its user client
 * HakiosMaliUserClient, redwood_mali_* to hakios_mali_*, its own requests' names kRedwood* to kHakiosMali* (their numbers
 * and structures are the same: a program built for RedwoodMali needs only the service's new name). Nothing in it is
 * the X6826B's: it changes with the GPU only in what drivers/gpu/hakios.mali.c answers it.
 *
 * drivers/gpu/hakios.mali.c brings the GPU up (boot-arg mali=N) and, at its last step, once a job has run through the
 * GPU's page tables, starts this service. A program that opens it speaks the interface of Linux's panfrost DRM driver,
 * the one Mesa's panfrost knows: every request is a call of the user client with the request's number as the selector
 * and its structure passed in and back -- as HakiosGPU (hakios.gpu.cpp) does it for the POCO's Adreno and freedreno.
 * What Linux does with mmap() on the device is the client memory of the type that is the buffer's handle.
 *
 * What there is: parameters, buffers (made, entered into the GPU's address space, told their address, mapped, given
 * back), and job chains, queued and run one at a time by a thread of hakios.mali.c's, with a number to wait for. A
 * buffer is wired kernel memory, zero when made and write-combined, so what the program writes goes to memory where the
 * GPU, which does not look into the processors' caches here, reads it. Requests 0x7c to 0x7f are ours: an IOSurface's
 * memory as a buffer, the job a surface is drawn by, a wait for a job by its number, and a test's pixels shown. Not here
 * yet: an address space for each program, interrupts, buffers shared between programs as file descriptors.
 *
 * Who may open it: whoever asks, as HakiosGPU. The window server's process, backboardd, does not run as root (PixOS
 * found that out on another phone), so nothing here asks for root.
 *
 * The display waits for a surface's pixels before it shows them (MiniIOSurfaceDrawn(), the display's driver): for one
 * the Mali draws into that is HakiosMaliDrawn() here, which waits for the surface's job (`maliSeq`, MiniIOSurface.h).
 * The original's common tree had that wait in MiniIOSurfaceDrawn() itself; this tree's is the Adreno's
 * (hakios.gpu.cpp), or drivers/core/hakios.stubs.cpp's without it, and both ask this one.
 *
 * Status: written and built into the S9's kernel (CONFIG_HAKIOS_MALI); not yet run on the phone.
 */

#include <IOKit/IOLib.h>
#include <sys/proc.h>   /* B1L-0247: proc_selfname */
#include <IOKit/IOLocks.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOSubMemoryDescriptor.h>
#include <kern/clock.h>
#include <mach/mach_time.h>
/* HakiOS port: no B2LPerf counters */
#define b2l_perf_note(kind, ticks, bytes) do { (void)(ticks); } while (0)
#include <mach/vm_param.h>
#include <sys/systm.h>

#include "MiniIOSurface.h"
#include "hakios.mali_scale_job.h"
#define MALI_SEQ_PENDING (~0ull)
/*
 * HakiOS port: the surfaces are HakiOS's MiniIOSurface. Its `memory` is a page of shared state, then the pixels (or the
 * pixels are its maker's memory, `client`); what the GPU is given is that memory whole, and `offset` says where the
 * pixels are in it.
 */
static inline IOMemoryDescriptor * surfMemory(MiniIOSurface * s) { return s->client != NULL ? s->client : s->memory; }
static inline uint64_t surfOffset(MiniIOSurface * s) { return (s->client != NULL ? 0 : PAGE_SIZE) + s->info.offset; }
#if XNU_TARGET_OS_OSX
#define B2L_WINDOW_SERVER(w) (strcmp((w), "backboardd") == 0 || strcmp((w), "WindowServer") == 0)
#else
#define B2L_WINDOW_SERVER(w) (strcmp((w), "backboardd") == 0)
#endif
#include <pexpert/pexpert.h>

/* HakiOS port: Metal's IOAcceleratorES is MiniIOMobileFramebuffer.cpp's (boot-arg metal=1); no live switch of driver */
static inline void b2l_metal_accel_start(void) {}
static inline int b2l_metal_select(__unused const char *gpu) { return ENOTSUP; }
static inline int b2l_restart_backboardd(void) { return ENOTSUP; }
extern "C" void hakios_keep(const char * format, ...) __printflike(1, 2);

extern "C" {
/* drivers/gpu/hakios.mali.c (declared in bsd/sys/hakios.input.h, which is not seen from here) */
bool hakios_mali_ready(void);
bool hakios_mali_parameter(uint32_t which, uint64_t * value);
uint64_t hakios_mali_address(uint64_t size, bool executable);
bool hakios_mali_map(uint64_t gpu, uint64_t phys);
void hakios_mali_mapped(void);
void hakios_mali_unmap(uint64_t gpu, uint64_t size);
void hakios_mali_tag(uint64_t address, uint32_t kind, uint32_t width, uint32_t height, uint32_t row_bytes,
    uint32_t format, uint32_t offset);
uint32_t hakios_mali_submit(uint64_t chain, bool fragment);
uint64_t hakios_mali_enqueue(uint64_t chain, bool fragment, bool paired, bool early);
void hakios_mali_room(uint32_t count);
bool hakios_mali_map_display(uint64_t gpu, uint64_t phys, uint64_t size);
void hakios_mali_unmap_fixed(uint64_t gpu, uint64_t size);
bool hakios_mali_urgent_busy(void);
int hakios_mali_urgent(uint64_t chain, uint64_t timeout_ns, uint64_t * took_ns);
bool hakios_mali_wait(uint64_t seq, uint64_t timeout_ns);
void hakios_thread_ready(uint64_t * since, int * pri, int * base, unsigned * cluster);      /* prof.c */
bool hakios_mali_unmap_later(uint64_t gpu, uint64_t size, uint64_t seq, void * cookie, void (*release)(void * cookie));

void HakiosMaliStart(void);
void MiniIOMobileFramebufferShow(const uint8_t * pixels, uint32_t width, uint32_t height, uint32_t rowBytes);
void FlushPoC_DcacheRegion(vm_offset_t va, size_t length);      /* osfmk/arm64/caches_asm.s */
vm_offset_t phystokv(uint64_t pa);                             /* kCacheClean (0x7a) */
boolean_t pmap_valid_address(uint64_t addr);
ppnum_t pmap_find_phys(pmap_t map, addr64_t va);
pmap_t get_task_pmap(task_t task);

/* what programs have done with the GPU so far, for drivers/gpu/hakios.mali.c to repeat in the log */
uint32_t gMaliClients, gMaliBuffers, gMaliSubmits, gMaliFailed, gMaliShown;
/* B1L-0119: what memory looks like when a buffer is refused */
static uint64_t gMaliLiveBytes;
extern "C" unsigned int vm_page_free_count, vm_page_wire_count;
extern "C" uint32_t memorystatus_get_available_page_count(void);   /* B1L-0302: bsd/sys/kern_memorystatus_xnu.h */
extern "C" uint64_t get_task_phys_footprint(task_t);   /* B1L-0478: osfmk/kern/bsd_kern.c */
extern "C" uint64_t get_task_iokit_mapped(task_t);
extern "C" uint64_t get_task_internal(task_t);
extern "C" int memorystatus_set_memlimits(proc_t p, int32_t active_limit, int32_t inactive_limit, uint8_t options);   /* B1L-0477 */
static inline uint64_t b2l_surface_wired_bytes(void) { return 0; }   /* HakiOS port: not counted */
/* the first buffers ever made, for matching a GPU fault's address to one of them */
struct mali_made { uint64_t address, size; uint32_t asked, flags; };
struct mali_made gMaliMade[32];
}

/* Linux's include/uapi/drm/panfrost_drm.h and drm.h: the requests' numbers and structures. */
enum {
	kDrmGemClose            = 0x09,
	kPanfrostSubmit         = 0x40,
	kPanfrostWaitBO         = 0x41,
	kPanfrostCreateBO       = 0x42,
	kPanfrostMmapBO         = 0x43,
	kPanfrostGetParam       = 0x44,
	kPanfrostGetBOOffset    = 0x45,
	kPanfrostMadvise        = 0x48,
	kHakiosMaliSurfaceSent  = 0x77,         /* ours: the frame announced with kHakiosMaliSurfaceSeq is queued (struct mali_surface_seq) */
	kHakiosMaliSubmitMany   = 0x78,         /* ours: a whole frame's chains in one call (struct mali_submit_many) */
	kHakiosMaliSelectGpu    = 0x79,         /* ours: the GPU driver for the next backboardd, which is restarted (char[16]) */
	kHakiosMaliCacheClean   = 0x7a,         /* ours: clean and invalidate a range of the caller's pages (struct mali_cache_clean) */
	kHakiosMaliImportHost   = 0x7b,         /* ours, as StarbiteMali's IMPORT_HOST: a client's own pages as a buffer */
	kHakiosMaliSurfaceSeq   = 0x7c,         /* ours: a surface's last job, or "drawing, not yet sent" (struct mali_surface_seq) */
	kHakiosMaliWait         = 0x7d,         /* ours: wait for a job by its number (struct mali_wait) */
	kHakiosMaliSurface      = 0x7e,         /* ours, as HakiosGPU's: an IOSurface's memory as a buffer */
	kHakiosMaliShow         = 0x7f,         /* ours, as HakiosGPU's: a test's pixels onto the panel */
};

struct mali_surface {
	uint32_t surface;                       /* the IOSurface's ID */
	uint32_t handle;                        /* kMaliDescribe: no buffer is wanted; else, back: the buffer, */
	uint64_t size;                          /* how big it is, */
	uint32_t offset, rowBytes;              /* where the pixels start in it and how long a row of them is, */
	uint32_t width, height, pixelFormat, planes;    /* and what they are */
};
#define kMaliDescribe           0xffffffffu

/* kHakiosMaliImportHost (mali-metal's newBufferWithBytesNoCopy:): addr and size on 16 KB pages -> handle, va */
struct mali_import_host {
	uint64_t addr, size;
	uint32_t handle, pad;
	uint64_t va;
};

/* kHakiosMaliSubmitMany: `count` chains queued in order, each as one kPanfrostSubmit that names the same buffers; `seq`
 * is the last one's number. Every program's (b2l_many=0: the window server's only, as until 497fb5f2). */
struct mali_chain {
	uint64_t jc;
	uint32_t requirements;
	uint32_t flags;                 /* MALI_CHAIN_EARLY */
};
/* A vertex chain that reads nothing the pass right before it in this request writes, its tiler heap another than that
 * pass's: with mali_direct=2 it runs beside that pass's fragment chain. */
#define MALI_CHAIN_EARLY        1u
struct mali_submit_many {
	uint64_t chains, bo_handles;
	uint32_t count, bo_handle_count;
	uint64_t seq;
};
#define MALI_CHAINS             256

/* kHakiosMaliWait: job `seq` (what kPanfrostSubmit gave back in `jc`) done within timeout_ns, or kIOReturnTimeout */
struct mali_wait {
	uint64_t seq;
	int64_t timeout_ns;
};

/* kHakiosMaliSurfaceSeq: the job after which the surface is drawn (HakiosMaliDrawn), or MALI_SEQ_PENDING while the
 * Metal driver's thread has its frame still to send */
struct mali_surface_seq {
	uint32_t surface, pad;
	uint64_t seq;
};
#define MALI_SEQ_PENDING        (~0ull)
/* kHakiosMaliSurfaceSent: every frame announced so is sent; the last job of a program that has the surface (`maliUsed`) is
 * the one to wait for. Once a surface was announced, a submit alone does not change what the display waits for: a program
 * names every surface it has at every submit, so that another frame's submit took PENDING away and a surface was shown
 * before it was drawn, or waited for jobs that never touched it. */

/* kHakiosMaliCacheClean: the caller's range, cleaned to the point of coherency here in one call. EL0's own DC CIVAC traps
 * on this kernel (SCTLR.UCI 0, for the Exynos' IC IVAU): mali-metal's line-by-line clean of 23 MB was 370,000 traps,
 * 0.3 to 5 s a frame (0510). Pages not mapped, or not the kernel's memory, are skipped. */
struct mali_cache_clean {
	uint64_t addr, size;
};

struct mali_show {
	uint64_t pixels;
	uint32_t width, height, rowBytes, pad;
};

struct drm_gem_close {
	uint32_t handle, pad;
};

struct drm_panfrost_submit {
	uint64_t jc;
	uint64_t in_syncs;
	uint32_t in_sync_count;
	uint32_t out_sync;
	uint64_t bo_handles;
	uint32_t bo_handle_count;
	uint32_t requirements;
};
#define PANFROST_JD_REQ_FS      (1u << 0)

struct drm_panfrost_wait_bo {
	uint32_t handle, pad;
	int64_t timeout_ns;
};

struct drm_panfrost_create_bo {
	uint32_t size, flags, handle, pad;
	uint64_t offset;
};
/* its flags: NOEXEC, no code is run from it (its addresses may then cross a 16 MB line); HEAP, the tiler's heap, which
 * Linux grows on a fault and which is made whole here (Mesa's is 128 MB). Both taken from Mesa as 1.1 of the interface
 * has them. */
#define PANFROST_BO_NOEXEC      (1u << 0)
#define PANFROST_BO_HEAP        (1u << 1)

struct drm_panfrost_mmap_bo {
	uint32_t handle, flags;
	uint64_t offset;
};

struct drm_panfrost_get_param {
	uint32_t param, pad;
	uint64_t value;
};

struct drm_panfrost_get_bo_offset {
	uint32_t handle, pad;
	uint64_t offset;
};

struct drm_panfrost_madvise {
	uint32_t handle, madv, retained;
};

#define MALI_BUFFERS            4096
#define MALI_BUFFER_MAX         (256ull << 20)
/* B1L-0037: of a HEAP buffer (Mesa's tiler heap, 128 MB of addresses) only this much is memory; past it the GPU finds no
 * entry, faults, and the job is reset after its second (Linux grows the heap on that fault instead). */
#define MALI_HEAP_BACKED        (16ull << 20)

struct mali_buffer {
	IOMemoryDescriptor * memory;            /* made here, or the pixels of an IOSurface (`surface`) */
	MiniIOSurface * surface;
	uint64_t address, size;
	uint64_t last_seq;                      /* the last job given it (kPanfrostSubmit's bo_handles) */
	uint32_t dontneed;                      /* B1L-0247: Mesa's cache marked it purgeable (PANFROST_MADV_DONTNEED) */
	uint32_t purged;                        /* B1L-0258: its memory was taken back; the handle waits for GEM_CLOSE */
	bool snap;                              /* B1L-0477: `memory` is a copy of the surface's pixels (snapRefresh) */
	uint32_t snapWrites;                    /* the surface's `writes` and `maliSeq` when copied */
	uint64_t snapMali;
	uint32_t flags;                         /* B1L-0478: PANFROST_BO_* it was made with (kept buffers match them) */
	bool host;                              /* kHakiosMaliImportHost: a client's own pages, never kept for reuse */
};

static IOLock * gMaliLock;

/* B1L-0128: the clients' buffer tables, for hakios_mali_scan (a job's faulting address, looked for in its buffers) */
#define B2L_SCAN_CLIENTS 32   /* B1L-0247: 8 -> 32, every client's memory is now reported */
static struct mali_buffer * volatile b2l_scan_tables[B2L_SCAN_CLIENTS];
static char b2l_scan_names[B2L_SCAN_CLIENTS][24];   /* B1L-0247: the process that opened each table */
static task_t b2l_scan_tasks[B2L_SCAN_CLIENTS];      /* B1L-0478: its task (a reference), for the footprint jetsam sees */


/*
 * B1L-0258: memory pressure takes back what Mesa's buffer cache marked purgeable (PANFROST_MADV_DONTNEED), as Linux's
 * panfrost shrinker does (panfrost_gem_shrinker.c): pages and GPU addresses go, the handle stays until GEM_CLOSE, and
 * the next PANFROST_MADV_WILLNEED answers retained = 0, on which Mesa frees the buffer (pan_bo.c,
 * panfrost_bo_cache_fetch). Only buffers no job still uses (done without waiting) and that are not an IOSurface's.
 * With gMaliLock held. Stops once `want` bytes are back; returns what came back.
 */
static uint64_t keptTrim(struct mali_buffer * owner, bool all);   /* B1L-0478 */

static uint64_t
b2l_mali_purge(uint64_t want)
{
	uint64_t back = keptTrim(NULL, true);   /* B1L-0478: the kept buffers first */
	uint32_t n = 0;
	for (int c = 0; c < B2L_SCAN_CLIENTS && back < want; c++) {
		struct mali_buffer * table = b2l_scan_tables[c];
		if (table == NULL) {
			continue;
		}
		for (uint32_t h = 0; h < MALI_BUFFERS && back < want; h++) {
			struct mali_buffer * b = &table[h];
			if (b->memory == NULL || b->surface != NULL || !b->dontneed || b->purged) {
				continue;
			}
			/* B1L-0317: still mapped in the program (Mesa's cache keeps its mapping since B1L-0306; each IOMemoryMap
			 * holds a reference). Released here, its pages and kernel addresses stayed held by that map, and Mesa's
			 * later unmap found no buffer behind the handle (clientMemoryForType), so the map was never removed:
			 * 0316 leaked wired memory and shared-range addresses until 5850 creations failed. */
			if (b->memory->getRetainCount() > 1) {
				continue;
			}
			if (b->last_seq != 0 && !hakios_mali_wait(b->last_seq, 0)) {
				continue;
			}
			hakios_mali_unmap(b->address, b->size);
			OSAddAtomic64(-(SInt64)b->size, (volatile SInt64 *)&gMaliLiveBytes);
			b->memory->release();
			back += b->size;
			n++;
			bzero(b, sizeof(*b));
			b->purged = 1;
		}
	}
	static uint32_t said;
	if (n != 0 && said < 40) {
		said++;
		IOLog("HakiosMali: B1L-0258: %u purgeable buffers taken back, %llu MB (free now %llu MB, available %llu MB)\n",
		    n, back >> 20, (uint64_t)vm_page_free_count * PAGE_SIZE >> 20,
		    (uint64_t)memorystatus_get_available_page_count() * PAGE_SIZE >> 20);   /* B1L-0302: available too */
	}
	return back;
}

/* * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * */

/*
 * Whether the Mali is done with a surface's pixels, waiting for at most so many milliseconds: what the display asks
 * before it shows a surface (MiniIOSurfaceDrawn()). The surface's `maliSeq` is the last job that names it (0: none, so
 * nothing to wait for), or MALI_SEQ_PENDING while the program drawing into it has not sent its frame yet: that is waited
 * out first, asking again every 200 us, and then the job.
 */
#define MALI_ASK_AGAIN_US       200

/*
 * The GPU here is not coherent with the processors (COHERENCY_ENABLE = 31, drivers/gpu/hakios.mali.c): it reads and
 * writes memory, never the processors' caches. The buffers this client makes are mapped write-combining and need
 * nothing; an IOSurface's pixels are ordinary cached memory, written by programs (CoreAnimation's layers drawn by the
 * processor, uploads) and read by the processor (the display, which copies them to the panel; a program reading back).
 * So their cache lines are written back and invalidated, to the point of coherency, around the GPU's use of them:
 *   - before a job that names one is queued (what a processor wrote, in memory for the GPU to read);
 *   - after a job that wrote one is waited for, by the display (HakiosMaliDrawn()) or by the program (WAIT_BO): what
 *     the GPU wrote is not hidden behind lines the processor fetched before.
 * Through the kernel's own mapping of the pixels (kpixels): the data caches are physically tagged, so that covers every
 * mapping of the same pages. An upstream port on a non-coherent Mali (the Infinix Hot 20's G52) saw some frames drawn
 * wrong and nothing here did this. Boot-arg mali_flush=0: not done (for measuring what it costs).
 */
static uint32_t gMaliFlush = 1;
static uint32_t gMaliFlushLazy = 1; /* HakiOS port: MiniIOSurface counts locks and unlocks (lockCommon) */     /* B1L-0351: boot-arg b2l_flush_lazy=0: before every job, as until 0350 */
static uint32_t gMaliSnap = 0; /* HakiOS port: off */          /* B1L-0477: boot-arg b2l_snap=0: the window server reads the surfaces themselves */
static uint32_t gMaliMany = 1;          /* boot-arg b2l_many: who may use kHakiosMaliSubmitMany */
static uint32_t gMaliFairMs = 30;       /* B1L-0478: boot-args b2l_fair_ms, b2l_late_free, b2l_keep (see below) */
static uint32_t gMaliLate = 1;
static uint32_t gMaliKeep = 1;
static uint32_t gMaliSnapsMade, gMaliSnapsRefreshed, gMaliSnapsKept;

static void flushSurface(MiniIOSurface * s);
static bool gScaleOn;                   /* boot-arg fb_gpu=1: HakiosMaliScale() below stretches the frames */

/* The frames the stretch takes: of the display's size alone, the identity's or fb_size='s (MiniIOMobileFramebuffer.cpp).
 * mm-scalejob's job for each is the one for 828x1792 but for these two words of its texture: the bytes of the picture, and
 * its height and width less one (its output for the four sizes compared). */
#define SCALE_SLICE_WORD        155
#define SCALE_SIZE_WORD         161
static uint32_t gScaleWidth;            /* boot-arg fb_size */
static bool
scales(MiniIOSurface * s)
{
	const uint32_t w = s->info.width, h = s->info.height;

	switch (gScaleWidth) {
	case 1170:
		return w == 1170 && h == 2532;
	case 1242:
		return w == 1242 && h == 2688;
	case 1440:
		return w == 1440 && h == 3040;
	default:
		return w == MALI_SCALE_SRC_W && h == MALI_SCALE_SRC_H;
	}
}

void
HakiosMaliScaleOn(void)
{
	gScaleOn = true;
}

/*
 * B1L-0097: before a job, what the processors wrote, out to memory. backboardd's panel-sized render targets are drawn
 * by the GPU only: once out (the zeroes they were made with), nothing of theirs is ever dirty in a cache again -- the
 * display's copy only reads them, after HakiosMaliDrawn() has invalidated them. 17 MB cleaned at every submit was up
 * to 2.9 s of processor every 10 s (B1L-0095).
 *
 * B1L-0351: any other surface is cleaned only if a processor may have been in it since it last was. A processor gets to
 * the pixels between IOSurfaceLock and IOSurfaceUnlock, which always trap here (cpuUsed), by the kernel's copy to the
 * panel (cpuUsed as well), or by mapping the Mali buffer made of them (cpuMapped). Up to 31 cleanings a frame of the
 * same unchanged surfaces were 11.8 ms of it (0349). The cleaning also invalidated, which a reader of what the GPU drew
 * relied on: where one was skipped, the next read-only lock does it (HakiosMaliCpuReads).
 * shortcut: a program that writes without locking is not seen, boot-arg b2l_flush_lazy=0 if one turns up.
 */
static void
flushBeforeJob(MiniIOSurface * s)
{
	if (s == NULL) {
		return;
	}
	if (s->flushOnce) {
		if (s->flushedOnce) {
			return;
		}
		s->flushedOnce = true;
		flushSurface(s);
		return;
	}
	uint32_t now = __atomic_load_n(&s->cpuUses, __ATOMIC_SEQ_CST) + 1;

	if (gMaliFlushLazy && !__atomic_load_n(&s->cpuMapped, __ATOMIC_SEQ_CST) &&
	    __atomic_load_n(&s->cleanedAt, __ATOMIC_ACQUIRE) == now) {
		__atomic_store_n(&s->cleanSkipped, true, __ATOMIC_RELEASE);
		return;
	}
	flushSurface(s);
	__atomic_store_n(&s->cleanedAt, now, __ATOMIC_RELEASE);     /* only once done: another submit must not go ahead of it */
}

void
HakiosMaliCpuReads(MiniIOSurface * s)
{
	if (__atomic_exchange_n(&s->cleanSkipped, false, __ATOMIC_ACQ_REL)) {
		flushSurface(s);
	}
}

static void
flushSurface(MiniIOSurface * s)
{
	/* (a surface of fb_zc's scan-out pool is write-combined everywhere: no line of it is in a cache) */
	if (false /* HakiOS port: surfaces are cached */) {
		return;   /* B1L-0096: write-combined everywhere (the panel, the scan-out surfaces): no line of it is cached */
	}
	uintptr_t k = s != NULL ? (uintptr_t) s->kpixels : 0;     /* B2L */
	if (gMaliFlush && k != 0 && s->info.allocSize != 0) {
		uint64_t t0 = mach_absolute_time();   /* B1L-0095 */
		FlushPoC_DcacheRegion((vm_offset_t) k, s->info.allocSize);
		b2l_perf_note(B2L_PERF_FLUSH, mach_absolute_time() - t0, s->info.allocSize);
	}
}

/*
 * B1L-0477, after HakiOS's gpu_client_snapshot (BoardGPU.cpp) and "keep the last snapshot while its maker writes the
 * next one" (02f5fc1e): an icon or widget surface another program draws, read by the window server from a copy taken
 * when its writer had let go, not from the pixels themselves. iconservicesagent and SpringBoard draw the next picture
 * into the same surfaces while backboardd's job may still be on its way: icons came out striped, rows of two pictures.
 * Copied again before a job only once a new picture is whole (a write lock let go of, or the writer's GPU job done);
 * while it is being drawn the last copy stays. With the lock held. True if the copy is up to date or kept.
 */
static bool
snapRefresh(struct mali_buffer * b)
{
	MiniIOSurface * s = b->surface;
	uint64_t ms = __atomic_load_n(&s->maliSeq, __ATOMIC_ACQUIRE);
	uint32_t writes = __atomic_load_n(&s->writes, __ATOMIC_ACQUIRE);

	if (b->snapWrites == writes && b->snapMali == ms) {
		return true;
	}
	if (b->snapWrites == ~0u) {
		/* B1L-0479: no copy kept yet (a blank one made flashes): the first waits up to 5 ms for its writer */
		uint64_t deadline;
		clock_interval_to_deadline(5, kMillisecondScale, &deadline);
		while ((__atomic_load_n(&s->writers, __ATOMIC_ACQUIRE) > 0 ||
		    (ms = __atomic_load_n(&s->maliSeq, __ATOMIC_ACQUIRE)) == MALI_SEQ_PENDING) && mach_absolute_time() < deadline) {
			delay_for_interval(100, NSEC_PER_USEC);
		}
		writes = __atomic_load_n(&s->writes, __ATOMIC_ACQUIRE);
		if (ms != 0 && ms != MALI_SEQ_PENDING) {
			(void) hakios_mali_wait(ms, 5 * NSEC_PER_MSEC);
		}
	}
	/* shortcut: a writer that dies holding its lock leaves `writers` up and the copy is never redone; reboot if seen */
	if (__atomic_load_n(&s->writers, __ATOMIC_ACQUIRE) > 0 || ms == MALI_SEQ_PENDING || (ms != 0 && !hakios_mali_wait(ms, 0))) {
		gMaliSnapsKept++;
		return true;
	}
	uintptr_t k = (uintptr_t) s->kpixels;
	IOBufferMemoryDescriptor * copy = OSDynamicCast(IOBufferMemoryDescriptor, b->memory);
	if (k == 0 || copy == NULL) {
		return false;
	}
	if (ms != 0) {
		flushSurface(s);        /* what the GPU drew, not lines a processor read before it */
	}
	size_t n = (size_t) (s->info.allocSize < b->size ? s->info.allocSize : b->size);
	memcpy(copy->getBytesNoCopy(), (const void *) k, n);
	FlushPoC_DcacheRegion((vm_offset_t) copy->getBytesNoCopy(), n);    /* the GPU reads memory, not this cache */
	b->snapWrites = writes;
	b->snapMali = ms;
	gMaliSnapsRefreshed++;
	return true;
}

bool
HakiosMaliDrawn(MiniIOSurface * surface, uint64_t milliseconds)
{
	uint64_t seq = surface->maliSeq, interval, deadline, now, left = 0;

	if (seq == 0 || !hakios_mali_ready()) {
		return true;
	}
	nanoseconds_to_absolutetime(milliseconds * NSEC_PER_MSEC, &interval);
	deadline = mach_absolute_time() + interval;
	while ((seq = surface->maliSeq) == MALI_SEQ_PENDING && mach_absolute_time() < deadline) {
		delay_for_interval(MALI_ASK_AGAIN_US, NSEC_PER_USEC);
	}
	if (seq == MALI_SEQ_PENDING) {
		return false;
	}
	if (seq == 0) {
		return true;
	}
	now = mach_absolute_time();
	if (now < deadline) {
		absolutetime_to_nanoseconds(deadline - now, &left);
	}
	if (!hakios_mali_wait(seq, left)) {
		return false;
	}
	if (gScaleOn && (MiniIOSurfaceScanoutAddress(surface) != 0 || scales(surface))) {
		if (MiniIOSurfaceScanoutAddress(surface) != 0) {
			flushBeforeJob(surface);        /* (DECON reads memory next: what a processor drew since the last job) */
		}
		/* (else the GPU does, HakiosMaliScale(); a processor that does calls HakiosMaliCpuReads() first) */
		__atomic_store_n(&surface->cleanSkipped, true, __ATOMIC_RELEASE);
		return true;
	}
	flushSurface(surface);                  /* what the GPU drew, not lines the processor read before it */
	return true;
}

/*
 * The frame S (828x1792 BGRA, pixels at `surfOffset`) stretched over the panel's buffer at DST by the GPU, with the one
 * job mm-scalejob made on the Mac (hakios.mali_scale_job.h): no processor touches a pixel. The surfaces and buffers stay
 * in the GPU's tables, at addresses programs are never given: a window server's few surfaces come in turn. A surface
 * there is held, so its memory is nobody else's. Only the presenter calls this. Not possible, or not done in time:
 * another answer than kScaleDone, and the processors draw the frame.
 */
#define SCALE_DST_GPU   0x100000000ull          /* above mali_va's 4 GB */
#define SCALE_DST_STEP  0x2000000ull
#define SCALE_SRC_GPU   0x110000000ull
#define SCALE_SRC_STEP  0x2000000ull           /* (1440x3040 is 17 MB) */
#define SCALE_SLOTS     4

int
HakiosMaliScale(MiniIOSurface * s, uint64_t dst, uint32_t width, uint32_t height, uint32_t rowBytes, uint64_t milliseconds,
    uint64_t * gpuNs, uint64_t * waited)
{
	static struct { MiniIOSurface * surface; uint64_t used; } from[SCALE_SLOTS];
	static uint64_t to[SCALE_SLOTS];
	static IOBufferMemoryDescriptor * memory;
	static uint64_t turn;
	static uint32_t maps;
	const uint64_t bytes = (surfOffset(s) + (uint64_t) s->info.height * s->info.bytesPerRow + 4095) & ~4095ull;
	const uint64_t frame = ((uint64_t) height * rowBytes + 4095) & ~4095ull;
	unsigned in = SCALE_SLOTS, out = 0;

	if (!hakios_mali_ready() || surfMemory(s) == NULL || s->info.pixelFormat != 'BGRA' || s->info.planeCount != 0 ||
	    !scales(s) || width != MALI_SCALE_DST_W ||
	    height != MALI_SCALE_DST_H || rowBytes != MALI_SCALE_DST_W * 4 || ((surfOffset(s) | s->info.bytesPerRow) & 63) != 0 ||
	    bytes > SCALE_SRC_STEP || bytes > surfMemory(s)->getLength()) {
		return kScaleCannot;
	}
	if (hakios_mali_urgent_busy()) {
		return kScaleLate;              /* (one given up on is still running: its surface and job stay as they are) */
	}
	if (memory == NULL) {
		memory = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, kIODirectionInOut, PAGE_SIZE, PAGE_SIZE);
		if (memory == NULL) {
			return kScaleCannot;
		}
		for (uint64_t at = 0; at < PAGE_SIZE; at += 4096) {
			if (!hakios_mali_map(MALI_SCALE_GPU + at, memory->getPhysicalSegment(at, NULL, kIOMemoryMapperNone))) {
				OSSafeReleaseNULL(memory);
				return kScaleCannot;
			}
		}
	}
	while (out < SCALE_SLOTS && to[out] != 0 && to[out] != dst) {
		out++;
	}
	if (out == SCALE_SLOTS) {
		return kScaleCannot;
	}
	if (to[out] == 0) {
		if (!hakios_mali_map_display(SCALE_DST_GPU + out * SCALE_DST_STEP, dst, frame)) {
			return kScaleCannot;
		}
		to[out] = dst;
	}
	for (unsigned i = 0, oldest = 0; i < SCALE_SLOTS && in == SCALE_SLOTS; i++) {
		if (from[i].surface == s) {
			in = i;
		}
		oldest = from[i].used < from[oldest].used ? i : oldest;
		if (i == SCALE_SLOTS - 1 && in == SCALE_SLOTS) {
			const uint64_t gpu = SCALE_SRC_GPU + oldest * SCALE_SRC_STEP;
			MiniIOSurface * held = MiniIOSurfaceCopy(s->sid);
			bool mapped = held == s;

			if (from[oldest].surface != NULL) {
				hakios_mali_unmap_fixed(gpu, SCALE_SRC_STEP);
				MiniIOSurfaceDrop(from[oldest].surface);
				from[oldest].surface = NULL;
				from[oldest].used = 0;
			}
			for (uint64_t at = 0; at < bytes && mapped; at += 4096) {
				addr64_t phys = surfMemory(s)->getPhysicalSegment(at, NULL, kIOMemoryMapperNone);

				mapped = phys != 0 && hakios_mali_map(gpu + at, phys);
			}
			if (!mapped) {
				hakios_mali_unmap_fixed(gpu, SCALE_SRC_STEP);
				if (held != NULL) {
					MiniIOSurfaceDrop(held);
				}
				return kScaleCannot;
			}
			hakios_mali_mapped();
			from[oldest].surface = s;
			in = oldest;
			if (maps++ < 8 || maps % 100 == 0) {
				IOLog("HakiosMali: the panel's stretch reads surface %u through slot %u (%u entered so far)\n", s->sid, in, maps);
			}
		}
	}
	from[in].used = ++turn;

	flushBeforeJob(s);                      /* (what a processor drew of it) */
	uint32_t * job = (uint32_t *) memory->getBytesNoCopy();
	const uint64_t source = SCALE_SRC_GPU + in * SCALE_SRC_STEP + surfOffset(s), target = SCALE_DST_GPU + out * SCALE_DST_STEP;

	static_assert(sizeof(mali_scale_job) <= 4096, "the job is one page");
	memcpy(job, mali_scale_job, sizeof(mali_scale_job));    /* (whole: the GPU writes the last run's end into its header) */
	job[MALI_SCALE_SRC_WORD] = (uint32_t) source;
	job[MALI_SCALE_SRC_WORD + 1] = (uint32_t) (source >> 32);
	job[MALI_SCALE_SRC_WORD + 2] = s->info.bytesPerRow;
	job[SCALE_SLICE_WORD] = s->info.bytesPerRow * s->info.height;
	job[SCALE_SIZE_WORD] = (s->info.height - 1) << 16 | (s->info.width - 1);
	job[MALI_SCALE_DST_WORD] = (uint32_t) target;
	job[MALI_SCALE_DST_WORD + 1] = (uint32_t) (target >> 32);
	FlushPoC_DcacheRegion((vm_offset_t) job, sizeof(mali_scale_job));

	const uint64_t asked = mach_absolute_time();
	const int how = hakios_mali_urgent(MALI_SCALE_GPU, milliseconds * NSEC_PER_MSEC, gpuNs);

	*waited = mach_absolute_time() - asked;
	switch (how) {
	case 0:
		return kScaleDone;
	case 1:
		return kScaleLate;
	default:
		return kScaleFailed;
	}
}

/* * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * */

class HakiosMali : public IOService
{
	OSDeclareDefaultStructors(HakiosMali);

public:
	virtual bool start(IOService * provider) APPLE_KEXT_OVERRIDE;
};

OSDefineMetaClassAndStructors(HakiosMali, IOService);

bool
HakiosMali::start(IOService * provider)
{
	if (!IOService::start(provider)) {
		return false;
	}
	setProperty(kIOUserClientClassKey, "HakiosMaliUserClient");
	setName("HakiosMali");
	registerService();
	return true;
}

void
HakiosMaliStart(void)
{
	IOService * provider = IOService::getPlatform();
	HakiosMali * gpu;

	gMaliLock = IOLockAlloc();
	(void)PE_parse_boot_argn("fb_size", &gScaleWidth, sizeof(gScaleWidth));
	(void)PE_parse_boot_argn("mali_flush", &gMaliFlush, sizeof(gMaliFlush));
	(void)PE_parse_boot_argn("b2l_flush_lazy", &gMaliFlushLazy, sizeof(gMaliFlushLazy));
	(void)PE_parse_boot_argn("b2l_snap", &gMaliSnap, sizeof(gMaliSnap));
	(void)PE_parse_boot_argn("b2l_late_free", &gMaliLate, sizeof(gMaliLate));
	(void)PE_parse_boot_argn("b2l_fair_ms", &gMaliFairMs, sizeof(gMaliFairMs));
	(void)PE_parse_boot_argn("b2l_many", &gMaliMany, sizeof(gMaliMany));
	(void)PE_parse_boot_argn("b2l_keep", &gMaliKeep, sizeof(gMaliKeep));
	IOLog("B2L MALI: B1L-0351 surfaces cleaned %s\n", gMaliFlushLazy ? "after the processor's use" : "before every job");
	gpu = OSTypeAlloc(HakiosMali);
	if (gpu == NULL || provider == NULL || !gpu->init() || !gpu->attach(provider)) {
		OSSafeReleaseNULL(gpu);
		IOLog("HakiosMali: cannot create the service\n");
		return;
	}
	if (!gpu->start(provider)) {
		gpu->detach(provider);
		IOLog("HakiosMali: the service did not start\n");
	}
	gpu->release();
	IOLog("HakiosMali: the GPU is there for programs to draw with\n");
	b2l_metal_accel_start();        /* B1L-0044: Metal's IOAcceleratorES, now that the GPU's service is up */
}

/* * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * */

class HakiosMaliUserClient : public IOUserClient
{
	OSDeclareDefaultStructors(HakiosMaliUserClient);

	struct mali_buffer *    fBuffers;               /* handle n is fBuffers[n - 1] */
	uint32_t                fNextBuffer;
	uint32_t                fSubmits, fFailed, fRequests;
	uint64_t                fLastSeq;               /* B1L-0478: this client's last job (fairness) */
	bool                    fWindowServer;

	struct mali_buffer * buffer(uint32_t handle);
	void freeBuffer(struct mali_buffer * b);
	IOReturn createBO(struct drm_panfrost_create_bo * request);
	struct mali_buffer * newBuffer(IOMemoryDescriptor * memory, uint64_t from, uint64_t size, uint32_t * handle,
	    uint32_t flags, uint64_t backed = ~0ull, uint64_t reuse = 0);
	IOReturn surfaceBuffer(struct mali_surface * request);

public:
	virtual bool start(IOService * provider) APPLE_KEXT_OVERRIDE;
	virtual IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
	virtual void free(void) APPLE_KEXT_OVERRIDE;
	virtual IOReturn clientMemoryForType(UInt32 type, IOOptionBits * options, IOMemoryDescriptor ** memory) APPLE_KEXT_OVERRIDE;
	virtual IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments * args,
	    IOExternalMethodDispatch * dispatch, OSObject * target, void * reference) APPLE_KEXT_OVERRIDE;
};

OSDefineMetaClassAndStructors(HakiosMaliUserClient, IOUserClient);

bool
HakiosMaliUserClient::start(IOService * provider)
{
	if (!hakios_mali_ready() || !IOUserClient::start(provider)) {
		IOLog("HakiosMali: a client could not be started\n");
		return false;
	}
	IOLog("HakiosMali: a client opened the GPU\n");
	OSIncrementAtomic((SInt32 *) &gMaliClients);
	{
		/*
		 * B1L-0477: the daemons that draw icons and live icons were given limits of a few tens of MB for an iPhone's
		 * GPU; the Mali buffers mapped into them count in their footprint (Mesa's caches, ~20 MB more). 0476:
		 * iconservicesagent killed at its limit (jetsam reason 7) in the middle of the icons -- the clear icons came out
		 * empty, two or three drawn. Raised, still fatal, only for them: a lower limit is never set here.
		 */
		char who[32];
		proc_selfname(who, sizeof(who));
		fWindowServer = B2L_WINDOW_SERVER(who);   /* B1L-0478 */
		if (strcmp(who, "iconservicesagent") == 0 || strcmp(who, "chronod") == 0) {
			int err = memorystatus_set_memlimits(current_proc(), 384, 384, 0x01 | 0x02);
			IOLog("B2L MALI: B1L-0477 memory limit of %s raised to 384 MB -> %d\n", who, err);
		}
	}
	fBuffers = IONewZero(struct mali_buffer, MALI_BUFFERS);
	for (int i = 0; fBuffers != NULL && i < B2L_SCAN_CLIENTS; i++) {   /* B1L-0128 */
		if (OSCompareAndSwapPtr(NULL, fBuffers, (void * volatile *) &b2l_scan_tables[i])) {
			proc_selfname(b2l_scan_names[i], sizeof(b2l_scan_names[i]));   /* B1L-0247 */
			task_reference(current_task());
			b2l_scan_tasks[i] = current_task();   /* B1L-0478 */
			break;
		}
	}
	return fBuffers != NULL;
}

struct mali_buffer *
HakiosMaliUserClient::buffer(uint32_t handle)
{
	if (handle == 0 || handle > MALI_BUFFERS || fBuffers[handle - 1].memory == NULL) {
		return NULL;
	}
	return &fBuffers[handle - 1];
}

/* B1L-0478: what a closed buffer held, given back by the Mali worker once its last job is done (hakios_mali_unmap_later) */
struct mali_late_free {
	IOMemoryDescriptor * memory;
	MiniIOSurface * surface;
	uint64_t size;
};
/*
 * B1L-0478, after HakiOS's gpu_fair_ms (BoardGPU.cpp): jobs run one at a time from one queue, so a program that queues
 * frame after frame (widgets, the wallpaper, icon rendering) has the window server's frames wait behind all of them.
 * Every client but backboardd submits only once its last job is done, or after this many ms. Boot-arg b2l_fair_ms (0: off).
 * Once a frame, with kHakiosMaliSubmitMany: chain by chain, each of a frame's chains waited behind all that backboardd
 * had queued meanwhile (an opened planet's submits: 3 ms each, 30 at worst, five a frame).
 */
static uint64_t gMaliFairWaits, gMaliFairWaitedUs;
          /* boot-arg b2l_late_free=0: closing waits for the buffer's job, as until 0477 */

static void
maliLateRelease(void * cookie)
{
	struct mali_late_free * f = (struct mali_late_free *) cookie;

	OSAddAtomic64(-(SInt64)f->size, (volatile SInt64 *)&gMaliLiveBytes);
	f->memory->release();
	if (f->surface != NULL) {
		MiniIOSurfaceDrop(f->surface);
	}
	IOFreeType(f, struct mali_late_free);
}

/*
 * B1L-0478 (M2), after HakiOS's kept buffers (BoardGPU.cpp `keep`, 8eed281: creation 2-3.5 ms -> 0.2 ms): a closed buffer
 * of 256 KB or more, no longer mapped in its program, keeps its pages and its GPU addresses here, and the same program's
 * next buffer of that size takes it instead of new wired memory mapped 4 KB at a time (CREATE_BO was 2 ms on average,
 * up to 29 ms, in 0477). Kept at most 60 s, within 256 MB in all; given back under memory pressure (b2l_mali_purge) and
 * when the program goes. Only to the program that made it: what it held is that program's own. Boot-arg b2l_keep=0: off.
 */
#define MALI_KEEP               64
#define MALI_KEEP_BYTES         (256ull << 20)
#define MALI_KEEP_MIN           (256ull << 10)
#define MALI_KEEP_SECS          60
static struct mali_kept {
	struct mali_buffer * owner;             /* the client's table */
	IOMemoryDescriptor * memory;
	uint64_t address, size, seq, when;
	uint32_t flags;
} gMaliKept[MALI_KEEP];
static uint64_t gMaliKeptBytes, gMaliKeptHits, gMaliKeptMisses, gMaliKeptKept;

/* With the lock held: the kept buffer given back for good (by the worker, hakios_mali_unmap_later). */
static void
keptRelease(uint32_t i)
{
	struct mali_kept * k = &gMaliKept[i];
	struct mali_late_free * f = IOMallocType(struct mali_late_free);

	f->memory = k->memory;
	f->surface = NULL;
	f->size = k->size;
	gMaliKeptBytes -= k->size;
	if (!hakios_mali_unmap_later(k->address, k->size, k->seq, f, maliLateRelease)) {
		IOFreeType(f, struct mali_late_free);
		(void) hakios_mali_wait(k->seq, 3ull * NSEC_PER_SEC);
		hakios_mali_unmap(k->address, k->size);
		OSAddAtomic64(-(SInt64)k->size, (volatile SInt64 *)&gMaliLiveBytes);
		k->memory->release();
	}
	bzero(k, sizeof(*k));
}

/* With the lock held: those of `owner`, all of them, or those older than 60 s given back; the bytes. */
static uint64_t
keptTrim(struct mali_buffer * owner, bool all)
{
	uint64_t now = mach_absolute_time(), limit, back = 0;

	nanoseconds_to_absolutetime((uint64_t) MALI_KEEP_SECS * NSEC_PER_SEC, &limit);
	for (uint32_t i = 0; i < MALI_KEEP; i++) {
		struct mali_kept * k = &gMaliKept[i];
		if (k->memory != NULL && (all || (owner != NULL && k->owner == owner) || now - k->when > limit)) {
			back += k->size;
			keptRelease(i);
		}
	}
	return back;
}

/* With the lock held. */
void
HakiosMaliUserClient::freeBuffer(struct mali_buffer * b)
{
	if (gMaliKeep && b->surface == NULL && !b->host && !b->purged && b->size >= MALI_KEEP_MIN && b->size <= MALI_KEEP_BYTES / 2 &&
	    b->memory->getLength() >= b->size && b->memory->getRetainCount() == 1) {
		/* B1L-0478: kept (M2); the oldest make way */
		while (gMaliKeptBytes + b->size > MALI_KEEP_BYTES) {
			uint32_t old = MALI_KEEP;
			for (uint32_t i = 0; i < MALI_KEEP; i++) {
				if (gMaliKept[i].memory != NULL && (old == MALI_KEEP || gMaliKept[i].when < gMaliKept[old].when)) {
					old = i;
				}
			}
			if (old == MALI_KEEP) {
				break;
			}
			keptRelease(old);
		}
		uint32_t slot = MALI_KEEP;
		for (uint32_t i = 0; i < MALI_KEEP && slot == MALI_KEEP; i++) {
			if (gMaliKept[i].memory == NULL) {
				slot = i;
			}
		}
		if (slot != MALI_KEEP && gMaliKeptBytes + b->size <= MALI_KEEP_BYTES) {
			gMaliKept[slot] = (struct mali_kept) { fBuffers, b->memory, b->address, b->size, b->last_seq,
				                               mach_absolute_time(), b->flags };
			gMaliKeptBytes += b->size;
			gMaliKeptKept++;
			bzero(b, sizeof(*b));
			return;
		}
	}
	if (gMaliLate) {
		struct mali_late_free * f = IOMallocType(struct mali_late_free);

		f->memory = b->memory;
		f->surface = b->surface;
		f->size = b->size;
		if (hakios_mali_unmap_later(b->address, b->size, b->last_seq, f, maliLateRelease)) {
			bzero(b, sizeof(*b));
			return;
		}
		IOFreeType(f, struct mali_late_free);   /* (the list is full: as before) */
	}
	/* not while a job queued or running may still use it (jobs are run in a queue) */
	if (b->last_seq != 0 && !hakios_mali_wait(b->last_seq, 3ull * NSEC_PER_SEC)) {
		/* B1L-0037: a job that may still use it: the memory is kept (leaked) and stays in the GPU's tables, never
		 * given back to the kernel while the GPU can write it */
		IOLog("HakiosMali: a buffer of %llu bytes still in a job's hands: kept\n", b->size);
		bzero(b, sizeof(*b));
		return;
	}
	hakios_mali_unmap(b->address, b->size);
	OSAddAtomic64(-(SInt64)b->size, (volatile SInt64 *)&gMaliLiveBytes);   /* B1L-0119 */
	b->memory->release();
	if (b->surface != NULL) {
		MiniIOSurfaceDrop(b->surface);
	}
	bzero(b, sizeof(*b));
}

/*
 * A handle and GPU addresses for `size` bytes of `memory` from byte `from` on, every page entered into the GPU's tables.
 * `flags` are Linux's PANFROST_BO_*: without NOEXEC the GPU may run code from it, and its addresses do not cross a 16 MB
 * line (hakios_mali_address()).
 * With the lock held; NULL: no handle, no addresses, or a page that would not go in. The caller sets `memory` (and
 * `surface`) of what comes back.
 */
struct mali_buffer *
HakiosMaliUserClient::newBuffer(IOMemoryDescriptor * memory, uint64_t from, uint64_t size, uint32_t * handle,
    uint32_t flags, uint64_t backed, uint64_t reuse)
{
	struct mali_buffer * b = NULL;
	bool mapped = true;

	for (uint32_t n = 0; n < MALI_BUFFERS; n++) {
		uint32_t i = (fNextBuffer + n) % MALI_BUFFERS;

		if (fBuffers[i].memory == NULL && !fBuffers[i].purged) {   /* B1L-0258: a purged handle is still Mesa's */
			b = &fBuffers[i];
			*handle = i + 1;
			fNextBuffer = i + 1;
			break;
		}
	}
	if (b == NULL) {
		IOLog("HakiosMali: no handles left\n");
		return NULL;
	}
	if (reuse != 0) {
		b->address = reuse;     /* B1L-0478: a kept buffer, still in the GPU's tables */
		b->size = size;
		return b;
	}
	b->address = hakios_mali_address(size, !(flags & PANFROST_BO_NOEXEC));
	/* every 4 KB of it: the GPU's pages, a quarter of the kernel's 16 KB ones */
	for (uint64_t offset = 0; offset < size && offset < backed && mapped && b->address != 0; offset += 4096) {
		IOByteCount length = 0;
		addr64_t phys = memory->getPhysicalSegment(from + offset, &length, kIOMemoryMapperNone);

		/* (hakios_mali_map() takes only memory the kernel manages: pmap_valid_address()) */
		mapped = phys != 0 && hakios_mali_map(b->address + offset, phys);
	}
	if (b->address == 0 || !mapped) {
		if (b->address != 0) {
			hakios_mali_unmap(b->address, size);
		}
		bzero(b, sizeof(*b));
		IOLog("HakiosMali: a buffer of %llu bytes cannot be entered into the GPU's address space\n", size);
		return NULL;
	}
	hakios_mali_mapped();
	if (gMaliBuffers < 32) {
		gMaliMade[gMaliBuffers] = (struct mali_made) { b->address, size, (uint32_t) size, flags };
	}
	OSIncrementAtomic((SInt32 *) &gMaliBuffers);
	OSAddAtomic64((SInt64)size, (volatile SInt64 *)&gMaliLiveBytes);   /* B1L-0119 */
	b->size = size;
	return b;
}

/*
 * B1L-0300 (measure): where a buffer's creation spends its time, by size, said every 10 s:
 * purge (taking back purgeable buffers), alloc (the IOBufferMemoryDescriptor), map (its pages into the GPU's tables).
 */
static volatile SInt64 b2l_cr_n[5], b2l_cr_bytes[5], b2l_cr_purge[5], b2l_cr_alloc[5], b2l_cr_map[5], b2l_cr_contig[5];
static volatile UInt64 b2l_cr_since;

static void
b2l_create_note(uint64_t size, uint64_t t0, uint64_t t1, uint64_t t2, uint64_t t3, bool contig)
{
	unsigned k = size < (64ull << 10) ? 0 : size <= (256ull << 10) ? 1 : size < (1ull << 20) ? 2 : size < (4ull << 20) ? 3 : 4;
	static const char *const name[5] = { "<64K", "64-256K", "<1M", "1-4M", ">=4M" };

	OSAddAtomic64(1, &b2l_cr_n[k]);
	OSAddAtomic64((SInt64)size, &b2l_cr_bytes[k]);
	OSAddAtomic64((SInt64)(t1 - t0), &b2l_cr_purge[k]);
	OSAddAtomic64((SInt64)(t2 - t1), &b2l_cr_alloc[k]);
	OSAddAtomic64((SInt64)(t3 - t2), &b2l_cr_map[k]);
	if (contig) {
		OSAddAtomic64(1, &b2l_cr_contig[k]);
	}
	uint64_t ns, was = (uint64_t)b2l_cr_since;
	absolutetime_to_nanoseconds(t3 - was, &ns);
	if (was == 0) {
		(void)OSCompareAndSwap64(0, t3, &b2l_cr_since);
		return;
	}
	if (ns < 10000000000ull || !OSCompareAndSwap64(was, t3, &b2l_cr_since)) {
		return;
	}
	for (unsigned i = 0; i < 5; i++) {
		uint64_t n = (uint64_t)OSAddAtomic64(-(SInt64)b2l_cr_n[i], &b2l_cr_n[i]);
		uint64_t by = (uint64_t)OSAddAtomic64(-(SInt64)b2l_cr_bytes[i], &b2l_cr_bytes[i]);
		uint64_t pu, al, ma, co = (uint64_t)OSAddAtomic64(-(SInt64)b2l_cr_contig[i], &b2l_cr_contig[i]);
		absolutetime_to_nanoseconds((uint64_t)OSAddAtomic64(-(SInt64)b2l_cr_purge[i], &b2l_cr_purge[i]), &pu);
		absolutetime_to_nanoseconds((uint64_t)OSAddAtomic64(-(SInt64)b2l_cr_alloc[i], &b2l_cr_alloc[i]), &al);
		absolutetime_to_nanoseconds((uint64_t)OSAddAtomic64(-(SInt64)b2l_cr_map[i], &b2l_cr_map[i]), &ma);
		if (n != 0) {
			printf("B2L CREATE: 10 s %s: %llu x, %llu MB, purge %llu ms, alloc %llu ms, map %llu ms, physmask %llu\n",
			    name[i], n, by >> 20, pu / 1000000, al / 1000000, ma / 1000000, co);
		}
	}
}

/* Prepared memory's lines out of the processors' caches, by page. False if a page of it has no address. */
static bool
cleanPages(IOMemoryDescriptor * memory, uint64_t size)
{
	for (uint64_t at = 0; at < size; at += PAGE_SIZE) {
		addr64_t phys = memory->getPhysicalSegment(at, NULL, kIOMemoryMapperNone);

		if (phys == 0) {
			return false;
		}
		FlushPoC_DcacheRegion(phystokv(phys), PAGE_SIZE);
	}
	return true;
}

/*
 * A buffer's memory without a kernel address: every other one of IOKit's comes out of one range of kernel addresses
 * (KMEM_RANGE_ID_DATA_SHARED), and once that is full or in pieces a buffer is refused with memory free. The kernel does
 * not read these. Its pages are wired, and cleaned: the GPU reads memory, not the cache they were zeroed through.
 */
static IOBufferMemoryDescriptor *
unmappedMemory(uint64_t size)
{
	static uint32_t made;
	IOBufferMemoryDescriptor * memory = IOBufferMemoryDescriptor::inTaskWithOptions(NULL, kIODirectionInOut |
	    kIOMemoryPageable | kIOMemoryKernelUserShared | kIOMapWriteCombineCache, (vm_size_t) size, PAGE_SIZE);

	if (memory != NULL && memory->prepare() != kIOReturnSuccess) {
		OSSafeReleaseNULL(memory);
	}
	if (memory != NULL && !cleanPages(memory, size)) {
		OSSafeReleaseNULL(memory);              /* (free() completes what was prepared) */
	}
	if (made++ < 8 || made % 100 == 0) {
		printf("HakiosMali: a buffer of %llu bytes without a kernel address: %s (%u asked so far; free %llu MB, GPU buffers "
		    "alive %llu MB)\n", size, memory != NULL ? "made" : "refused", made,
		    (uint64_t)vm_page_free_count * PAGE_SIZE >> 20, gMaliLiveBytes >> 20);
	}
	return memory;
}

/* With the lock held. */
IOReturn
HakiosMaliUserClient::createBO(struct drm_panfrost_create_bo * request)
{
	uint64_t size = round_page_64(request->size);
	uint64_t backed = size;
	IOBufferMemoryDescriptor * memory;
	struct mali_buffer * b;

	if (size == 0 || size > MALI_BUFFER_MAX) {
		return kIOReturnBadArgument;
	}
	if ((request->flags & PANFROST_BO_HEAP) && backed > MALI_HEAP_BACKED) {
		backed = MALI_HEAP_BACKED;      /* B1L-0037: not 128 MB of wired memory for the tiler */
		/* B1L-0495: nor 128 MB of the one 4 GB address space every program shares. The GPU faults at the end of what
		 * is backed, so addresses past it were never used (no MMU fault in 0492's log); a guard as big as the memory
		 * is left unmapped after it. With 128 MB each, about twenty programs' heaps filled the space and the next
		 * program had no GPU (Weather, 0494: "a buffer of 134217728 bytes cannot be entered", then a SIGTRAP). */
		size = MIN(size, 2 * MALI_HEAP_BACKED);
	} else if (backed >= (8ull << 20)) {
		/* B1L-0331: size classes. Full-screen targets come in many sizes (26.2, 27.9, 28.0, 30.3, 30.6, 35.0,
		 * 36.2 MB in 0325-0327) and each freed one left a hole the next, slightly bigger, could not use: refusals
		 * with 500-950 MB free. Rounded up to 4 MB, a hole fits every buffer of its class and below (<= 4 MB wasted). */
		backed = (backed + (4ull << 20) - 1) & ~((4ull << 20) - 1);
	}
	/* B1L-0104: by pages, not from the kernel's shared data heap: buffers of 9 to 36 MB failed there (15 a boot at
	 * B1L-0103, among them the 1088x2304 RGBA16Float textures of the Control Center's Liquid Glass) while the
	 * IOSurfaces of the same heap still came. Any page the GPU's 40-bit addresses reach will do. */
	memory = NULL;
	if (gMaliKeep && !(request->flags & PANFROST_BO_HEAP) && size >= MALI_KEEP_MIN) {
		/* B1L-0478 (M2): this program's kept buffer of the same kind, at most a quarter bigger, its last job done */
		(void) keptTrim(NULL, false);
		uint32_t best = MALI_KEEP;
		for (uint32_t i = 0; i < MALI_KEEP; i++) {
			struct mali_kept * k = &gMaliKept[i];
			if (k->memory != NULL && k->owner == fBuffers && k->flags == request->flags && k->size >= size &&
			    k->size - size <= size / 4 && k->memory->getLength() >= backed &&
			    (best == MALI_KEEP || k->size < gMaliKept[best].size) && (k->seq == 0 || hakios_mali_wait(k->seq, 0))) {
				best = i;
			}
		}
		if (best != MALI_KEEP) {
			struct mali_kept k = gMaliKept[best];
			b = newBuffer(k.memory, 0, k.size, &request->handle, request->flags, backed, k.address);
			if (b != NULL) {
				bzero(&gMaliKept[best], sizeof(gMaliKept[best]));
				gMaliKeptBytes -= k.size;
				gMaliKeptHits++;
				b->memory = k.memory;
				b->flags = request->flags;
				request->offset = b->address;
				if (gMaliKeptHits % 1000 == 1) {
					IOLog("B2L MALI: B1L-0478 kept buffers: %llu given again, %llu made new, %llu kept, %llu MB kept now\n",
					    gMaliKeptHits, gMaliKeptMisses, gMaliKeptKept, gMaliKeptBytes >> 20);
				}
				return kIOReturnSuccess;
			}
		}
		gMaliKeptMisses++;
	}
	uint64_t b2l_t0 = mach_absolute_time(), b2l_t1 = 0;   /* B1L-0300 */
	bool b2l_contig = false;
	/* B1L-0258: with less than 256 MB available, take back purgeable buffers first (twice what this one needs).
	 * B1L-0302: available as memorystatus counts it (free + reclaimable), not free alone: iOS keeps only 30-44 MB free,
	 * so every creation purged, and Mesa's cached big buffers were taken back and made again (1.3 GB per 10 s in 0301). */
	if ((uint64_t)memorystatus_get_available_page_count() * PAGE_SIZE < (256ull << 20)) {
		(void)b2l_mali_purge(2 * backed + (32ull << 20));
	}
	b2l_t1 = mach_absolute_time();   /* B1L-0300 */
	for (int attempt = 0; attempt < 2 && memory == NULL; attempt++) {
	if (attempt == 1 && b2l_mali_purge(~0ull) == 0) {
		break;   /* nothing to take back: the failure stands */
	}
	if (backed >= (1ull << 20)) {
		memory = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, kIODirectionInOut |
		    kIOMemoryKernelUserShared | kIOMapWriteCombineCache, (vm_size_t) backed, 0x000000FFFFFFF000ULL);
		b2l_contig = memory != NULL;   /* B1L-0300 */
	}
	if (memory == NULL) {
		memory = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, kIODirectionInOut | kIOMemoryKernelUserShared |
		    kIOMapWriteCombineCache, (vm_size_t) backed, PAGE_SIZE);
	}
	}   /* B1L-0258: attempts */
	/* B1L-0476: refused with 34 MB free but 1.4 GB the system can take back (backboardd's burst of full-screen targets in
	 * 0475): give the pageout daemon a moment, without the lock every client's GPU work needs, and try again. */
	for (int wait = 0; memory == NULL && wait < 8 &&
	    (uint64_t)memorystatus_get_available_page_count() * PAGE_SIZE > backed + (64ull << 20); wait++) {
		IOLockUnlock(gMaliLock);
		IOSleep(5);
		IOLockLock(gMaliLock);
		memory = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, kIODirectionInOut | kIOMemoryKernelUserShared |
		    kIOMapWriteCombineCache, (vm_size_t) backed, PAGE_SIZE);
		if (memory != NULL) {
			IOLog("B2L MALI: buffer of %llu MB made after %d waits of 5 ms\n", backed >> 20, wait + 1);
		}
	}
	if (memory == NULL && (uint64_t)memorystatus_get_available_page_count() * PAGE_SIZE > backed + (64ull << 20)) {
		memory = unmappedMemory(backed);
	}
	if (memory == NULL) {
		IOLog("HakiosMali: no memory for a buffer of %llu bytes (B1L-0119: free %llu MB, wired %llu MB, GPU buffers "
		    "alive %llu MB, IOSurfaces %llu MB)\n", size, (uint64_t)vm_page_free_count * PAGE_SIZE >> 20,
		    (uint64_t)vm_page_wire_count * PAGE_SIZE >> 20, gMaliLiveBytes >> 20, b2l_surface_wired_bytes() >> 20);
		return kIOReturnNoMemory;
	}
	uint64_t b2l_t2 = mach_absolute_time();   /* B1L-0300 */
	b = newBuffer(memory, 0, size, &request->handle, request->flags, backed);
	if (b == NULL) {
		memory->release();
		return kIOReturnNoMemory;
	}
	b2l_create_note(size, b2l_t0, b2l_t1, b2l_t2, mach_absolute_time(), b2l_contig);   /* B1L-0300 */
	b->memory = memory;
	b->flags = request->flags;   /* B1L-0478 */
	request->offset = b->address;
	if (backed < size) {
		IOLog("HakiosMali: heap of %llu MB addresses, %llu MB of memory behind them\n", size >> 20, backed >> 20);
	}
	hakios_mali_tag(b->address, 1, 0, 0, 0, 0, 0);
	return kIOReturnSuccess;
}

/*
 * The pixels of an IOSurface as a buffer, from the page after the surface's shared state on (MiniIOSurface.h): what the
 * window server draws into, and what is shown. The surface is held for as long as the buffer is there; a surface that is
 * a buffer of this client's already is that buffer again. Asked only to describe (kMaliDescribe), no buffer is made. As
 * HakiosGPU's.
 */
IOReturn
HakiosMaliUserClient::surfaceBuffer(struct mali_surface * request)
{
	MiniIOSurface * s = MiniIOSurfaceCopy(request->surface);
	struct mali_buffer * b = NULL;
	IOMemoryDescriptor * memory;
	uint64_t size;

	if (s == NULL) {
		return kIOReturnNotFound;
	}
	if (surfMemory(s) == NULL || s->clientReadOnly) {     /* (the GPU may write what it is given) */
		MiniIOSurfaceDrop(s);
		return kIOReturnUnsupported;
	}
	/* HakiOS port: the surface's memory whole, the pixels `offset` into it */
	size = round_page_64((s->client != NULL ? 0 : PAGE_SIZE) + (uint64_t) s->info.allocSize);
	if (size > surfMemory(s)->getLength()) {
		size = surfMemory(s)->getLength() & ~(uint64_t) PAGE_MASK;
	}
	memory = IOSubMemoryDescriptor::withSubRange(surfMemory(s), 0, size, kIODirectionInOut);
	if (memory == NULL || size == 0 || size > MALI_BUFFER_MAX) {
		OSSafeReleaseNULL(memory);
		MiniIOSurfaceDrop(s);
		return kIOReturnNoMemory;
	}
	request->size = size;
	request->offset = surfOffset(s);
	request->rowBytes = s->info.bytesPerRow;
	request->width = s->info.width;
	request->height = s->info.height;
	request->pixelFormat = s->info.pixelFormat;
	request->planes = s->info.planeCount;
	if (request->handle == kMaliDescribe) {
		request->handle = 0;
		memory->release();
		MiniIOSurfaceDrop(s);
		return kIOReturnSuccess;
	}
	for (uint32_t i = 0; i < MALI_BUFFERS; i++) {
		if (fBuffers[i].memory != NULL && fBuffers[i].surface == s) {
			b = &fBuffers[i];
			request->handle = i + 1;
			break;
		}
	}
	if (b != NULL) {
		memory->release();
		MiniIOSurfaceDrop(s);
		return kIOReturnSuccess;
	}
	char reader[32];
	proc_selfname(reader, sizeof(reader));
	if (gMaliSnap && s->snapSource && strcmp(reader, "backboardd") == 0) {
		/* B1L-0477: the window server reads a copy (snapRefresh) */
		IOBufferMemoryDescriptor * copy = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
		    kIODirectionInOut | kIOMemoryKernelUserShared, size, PAGE_SIZE);

		if (copy != NULL && (b = newBuffer(copy, 0, size, &request->handle, PANFROST_BO_NOEXEC)) != NULL) {
			memory->release();
			b->memory = copy;
			b->surface = s;
			b->snap = true;
			b->snapWrites = ~0u;    /* (copied before its first job) */
			if (gMaliSnapsMade++ < 24 || gMaliSnapsMade % 200 == 0) {
				IOLog("B2L MALI: B1L-0477 surface %u (%ux%u fmt 0x%x) read by backboardd from a copy: %u made, "
				    "%u copies, %u kept while drawn\n", s->sid, s->info.width, s->info.height, s->info.pixelFormat, gMaliSnapsMade,
				    gMaliSnapsRefreshed, gMaliSnapsKept);
			}
			hakios_mali_tag(b->address, 2, s->info.width, s->info.height, s->info.bytesPerRow, s->info.pixelFormat, (uint32_t) surfOffset(s));
			return kIOReturnSuccess;
		}
		OSSafeReleaseNULL(copy);
	}
	b = newBuffer(surfMemory(s), 0, size, &request->handle, PANFROST_BO_NOEXEC);   /* HakiOS port */
	if (b == NULL) {
		memory->release();
		MiniIOSurfaceDrop(s);
		return kIOReturnNoMemory;
	}
	b->memory = memory;
	b->surface = s;
	hakios_mali_tag(b->address, 2, s->info.width, s->info.height, s->info.bytesPerRow, s->info.pixelFormat, (uint32_t) surfOffset(s));
	return kIOReturnSuccess;
}

IOReturn
HakiosMaliUserClient::clientClose(void)
{
	IOLockLock(gMaliLock);
	uint32_t keep = gMaliKeep;
	gMaliKeep = 0;          /* (a client that goes keeps nothing: its own buffers go back) */
	for (uint32_t i = 0; fBuffers != NULL && i < MALI_BUFFERS; i++) {
		if (fBuffers[i].memory != NULL) {
			freeBuffer(&fBuffers[i]);
		}
	}
	gMaliKeep = keep;
	if (fBuffers != NULL) {
		(void) keptTrim(fBuffers, false);   /* B1L-0478 */
	}
	IOLockUnlock(gMaliLock);
	if (fSubmits != 0) {
		IOLog("HakiosMali: a client goes after %u job chains, %u of them unfinished\n", fSubmits, fFailed);
	}
	terminate();
	return kIOReturnSuccess;
}

void
HakiosMaliUserClient::free(void)
{
	if (fBuffers != NULL) {
		for (int i = 0; i < B2L_SCAN_CLIENTS; i++) {   /* B1L-0128 */
			if (b2l_scan_tables[i] == fBuffers) {
				IOLockLock(gMaliLock);   /* (b2l_mali_mem_report reads the task under it) */
				task_t t = b2l_scan_tasks[i];
				b2l_scan_tasks[i] = TASK_NULL;
				b2l_scan_tables[i] = NULL;
				IOLockUnlock(gMaliLock);
				if (t != TASK_NULL) {
					task_deallocate(t);   /* B1L-0478 */
				}
			}
		}
		IODelete(fBuffers, struct mali_buffer, MALI_BUFFERS);
		fBuffers = NULL;
	}
	IOUserClient::free();
}

IOReturn
HakiosMaliUserClient::clientMemoryForType(UInt32 type, IOOptionBits * options, IOMemoryDescriptor ** memory)
{
	struct mali_buffer * b;
	IOReturn ret = kIOReturnBadArgument;

	IOLockLock(gMaliLock);
	b = buffer(type);
	if (b != NULL) {
		b->memory->retain();
		*memory = b->memory;
		/* (fb_zc: the scan-out pool is no memory of the kernel's, and would be mapped as a device's: write-combined) */
		*options = 0;     /* B2L: no scan-out surfaces */
		/* B1L-0293: our own buffers (wired IOBufferMemoryDescriptors, auto-prepared) are entered in the program's map
		 * at once (IOMemoryDescriptor.cpp, kIOMapPrefault), not a page fault per page at first touch: Mesa maps a
		 * buffer again each time it takes it back from its cache, and backboardd's render thread spent most of its
		 * time in the kernel on those faults (0292: ~30000 a second, in panfrost_bo_create's bzero and
		 * panfrost_emit_const_buf's memcpy). An imported IOSurface's memory is left as it was. */
		if (b->surface == NULL) {
			*options = kIOMapPrefault;
		} else if (!__atomic_exchange_n(&b->surface->cpuMapped, true, __ATOMIC_SEQ_CST)) {
			static unsigned said;   /* B1L-0351 */

			if (said++ < 40) {
				IOLog("B2L MALI: B1L-0351 surface %u mapped as a buffer: cleaned before every job\n", b->surface->sid);
			}
		}
		ret = kIOReturnSuccess;
	}
	IOLockUnlock(gMaliLock);
	return ret;
}

IOReturn
HakiosMaliUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments * args,
    IOExternalMethodDispatch * dispatch, OSObject * target, void * reference)
{
	/* (HakiOS port: no B2LCallTimer) */
	union {
		struct drm_gem_close close;
		struct drm_panfrost_submit submit;
		struct drm_panfrost_wait_bo wait;
		struct drm_panfrost_create_bo create;
		struct drm_panfrost_mmap_bo mmap;
		struct drm_panfrost_get_param param;
		struct drm_panfrost_get_bo_offset offset;
		struct drm_panfrost_madvise madvise;
		struct mali_show show;
		struct mali_surface surface;
		struct mali_wait waitseq;
		struct mali_surface_seq sseq;
		struct mali_import_host import;
		struct mali_cache_clean clean;
		struct mali_submit_many many;
		/* 0507: Mesa 26's drm_panfrost_submit is 48 bytes (jm_ctx_handle + pad after requirements); the 40-byte
		 * union refused every SUBMIT from mali-metal and PanVK (kIOReturnBadArgument). jm_ctx_handle 0 is the
		 * default context, the only one HakiosMali has, so the extra words are only accepted. */
		uint8_t raw[64];
	} r;
	size_t size = args->structureInputSize;
	struct mali_buffer * b;
	IOReturn ret = kIOReturnSuccess;

	if (args->structureInput == NULL || size > sizeof(r) || fBuffers == NULL) {
		return kIOReturnBadArgument;
	}
	if (!hakios_mali_ready()) {
		return kIOReturnNotReady;
	}
	bzero(&r, sizeof(r));
	memcpy(&r, args->structureInput, size);

	/* the two waits, without holding everybody else up */
	if (selector == kHakiosMaliWait || selector == kPanfrostWaitBO) {
		uint64_t seq = r.waitseq.seq;
		int64_t timeout = r.waitseq.timeout_ns;

		if (selector == kPanfrostWaitBO) {
			IOLockLock(gMaliLock);
			b = buffer(r.wait.handle);
			seq = b != NULL ? b->last_seq : 0;
			/* B1L-0291: a buffer taken back by b2l_mali_purge was idle (it waits for that) and stays a handle until
			 * GEM_CLOSE, as on Linux: done, so Mesa's cache asks MADVISE next, sees it gone and frees it, instead of
			 * taking it for busy and asking again (3412 refused waits a boot in 0290) */
			bool purged = b == NULL && r.wait.handle != 0 && r.wait.handle <= MALI_BUFFERS &&
			    fBuffers[r.wait.handle - 1].purged;
			IOLockUnlock(gMaliLock);
			timeout = r.wait.timeout_ns;
			if (b == NULL && !purged) {
				return kIOReturnNotFound;
			}
		}
		ret = seq == 0 || hakios_mali_wait(seq, timeout > 0 ? (uint64_t) timeout : 0) ? kIOReturnSuccess : kIOReturnTimeout;
		if (selector == kPanfrostWaitBO && ret == kIOReturnSuccess && seq != 0) {
			/* the program is about to read what the GPU wrote: a surface's lines invalidated (flushSurface) */
			IOLockLock(gMaliLock);
			b = buffer(r.wait.handle);
			if (b != NULL && b->surface != NULL) {
				flushSurface(b->surface);
			}
			IOLockUnlock(gMaliLock);
		}
		if (args->structureOutput != NULL && args->structureOutputSize >= size) {
			memcpy(args->structureOutput, &r, size);
			args->structureOutputSize = (uint32_t) size;
		}
		return ret;
	}
	if (selector == kHakiosMaliSubmitMany && ((!fWindowServer && gMaliMany == 0) || r.many.count == 0 || r.many.count > MALI_CHAINS)) {
		return kIOReturnUnsupported;
	}
	uint64_t asked = mach_absolute_time(), fair = asked;
	if ((selector == kPanfrostSubmit || selector == kHakiosMaliSubmitMany) && gMaliFairMs != 0 && !fWindowServer && fLastSeq != 0 &&
	    !hakios_mali_wait(fLastSeq, 0)) {
		/* B1L-0478: fairness, before the lock (nobody else waits for this one) */
		uint64_t t0 = mach_absolute_time(), us;
		(void) hakios_mali_wait(fLastSeq, (uint64_t) gMaliFairMs * NSEC_PER_MSEC);
		absolutetime_to_nanoseconds(mach_absolute_time() - t0, &us);
		gMaliFairWaits++;
		gMaliFairWaitedUs += us / 1000;
		if (gMaliFairWaits % 2000 == 1) {
			IOLog("B2L MALI: B1L-0478 fairness: %llu submits waited for their previous job, %llu ms in all\n",
			    gMaliFairWaits, gMaliFairWaitedUs / 1000);
		}
	}
	/* 0512: B2L Diag's driver choice, then backboardd again (outside the lock: launchd's restart draws at once) */
	if (selector == kHakiosMaliSelectGpu) {
		char gpu[16];
		memcpy(gpu, r.raw, sizeof(gpu));
		gpu[sizeof(gpu) - 1] = 0;
		if (b2l_metal_select(gpu) != 0) {
			return kIOReturnBadArgument;
		}
		(void)b2l_restart_backboardd();
		return kIOReturnSuccess;
	}
	/* B2L: the cache clean, outside the lock (23 MB is a few ms of other clients' time) */
	if (selector == kHakiosMaliCacheClean) {
		pmap_t pmap = get_task_pmap(current_task());
		uint64_t at = r.clean.addr, end = r.clean.addr + r.clean.size;

		if (r.clean.size == 0 || end < at || r.clean.size > (1ull << 30) || pmap == NULL) {
			return kIOReturnBadArgument;
		}
		while (at < end) {
			uint64_t next = (at & ~(uint64_t)PAGE_MASK) + PAGE_SIZE;
			uint64_t len = (next < end ? next : end) - at;
			ppnum_t pn = pmap_find_phys(pmap, (addr64_t)at);
			char byte;

			/* Another program's page (a layer's pixels, drawn by its processor) is not in the page tables of a client that
			 * only hands it to the GPU: read a byte of it to enter it, or what was drawn since the import stays in the
			 * cache and the GPU shows the old picture, 64 bytes here and there. Once a page, the import wires it. */
			if (pn == 0 && copyin((user_addr_t)at, &byte, 1) == 0) {
				static SInt64 entered;
				SInt64 count = OSIncrementAtomic64(&entered) + 1;

				pn = pmap_find_phys(pmap, (addr64_t)at);
				if ((count & (count - 1)) == 0) {
					char procname[32] = "?";

					proc_selfname(procname, sizeof(procname));
					IOLog("HakiosMali: cache clean: %lld pages were not in their client's page tables (now %s, %#llx)\n",
					    count, procname, at);
				}
			}
			uint64_t pa = pn != 0 ? ((uint64_t)ptoa(pn) | (at & PAGE_MASK)) : 0;

			if (pa != 0 && pmap_valid_address(pa)) {
				FlushPoC_DcacheRegion(phystokv(pa), (size_t)len);
			}
			at += len;
		}
		return kIOReturnSuccess;
	}
	if (selector == kPanfrostSubmit || selector == kHakiosMaliSubmitMany) {
		hakios_mali_room(selector == kHakiosMaliSubmitMany ? r.many.count : 1);  /* (not with the lock held) */
	}
	fair = mach_absolute_time();
	IOLockLock(gMaliLock);
	uint64_t locked = mach_absolute_time(), late, lateLock;

	absolutetime_to_nanoseconds(locked - asked, &late);
	if (late > NSEC_PER_SEC) {
		/* (as "mali: slow wait": ready long before now is a thread starved, not a lock held) */
		uint64_t ready;
		int pri, base;
		unsigned cluster;

		hakios_thread_ready(&ready, &pri, &base, &cluster);
		absolutetime_to_nanoseconds(locked - fair, &lateLock);
		absolutetime_to_nanoseconds(locked > ready ? locked - ready : 0, &ready);
		IOLog("HakiosMali: slow request %#x: %llu ms before it began, %llu of them for the lock; the thread ready for the "
		    "last %llu ms; priority %d (base %d), cluster %u\n", selector, late / 1000000, lateLock / 1000000,
		    ready / 1000000, pri, base, cluster);
	}
	if (fRequests++ < 4) {                  /* B2L: 4, not 32: every line also lands on the boot console */
		IOLog("HakiosMali: request %#x, %zu bytes\n", selector, size);
	}
	switch (selector) {
	case kPanfrostGetParam:
		if (!hakios_mali_parameter(r.param.param, &r.param.value)) {
			ret = kIOReturnBadArgument;
		}
		break;
	case kPanfrostCreateBO:
		ret = createBO(&r.create);
		break;
	case kPanfrostMmapBO:                   /* the offset is the handle: the program maps client memory of that type */
		ret = buffer(r.mmap.handle) != NULL ? kIOReturnSuccess : kIOReturnNotFound;
		r.mmap.offset = (uint64_t) r.mmap.handle << 12;
		break;
	case kPanfrostGetBOOffset:
		b = buffer(r.offset.handle);
		ret = b != NULL ? kIOReturnSuccess : kIOReturnNotFound;
		r.offset.offset = b != NULL ? b->address : 0;
		break;
	case kPanfrostSubmit:
	case kHakiosMaliSubmitMany: {
		/* queued, not run here: the job's number goes back in `jc`, and every buffer it names
		 * remembers it (kPanfrostWaitBO, and no buffer is freed under a job that uses it) */
		static struct mali_chain chains[MALI_CHAINS];   /* (the lock's holder's) */
		uint64_t seq = 0, handlesAt = r.submit.bo_handles;
		uint32_t count = 1, handleCount = r.submit.bo_handle_count;

		if (selector == kHakiosMaliSubmitMany) {
			count = r.many.count;
			handlesAt = r.many.bo_handles;
			handleCount = r.many.bo_handle_count;
			if (copyin((user_addr_t) r.many.chains, chains, count * sizeof(chains[0])) != 0) {
				ret = kIOReturnVMError;
				break;
			}
		} else {
			chains[0] = (struct mali_chain) { r.submit.jc, r.submit.requirements, 0 };
		}
		fSubmits += count;
		gMaliSubmits += count;
		uint64_t b2l_t0 = mach_absolute_time();   /* B1L-0095: the submit's own processor time */
		/* first what the processors wrote into the surfaces it names, out to memory (flushSurface) */
		for (uint32_t i = 0; i < handleCount && i < 4096; i += 64) {
			uint32_t handles[64];
			uint32_t n = handleCount - i < 64 ? handleCount - i : 64;

			if (copyin((user_addr_t) (handlesAt + i * sizeof(uint32_t)), handles, n * sizeof(uint32_t)) != 0) {
				break;
			}
			for (uint32_t k = 0; k < n; k++) {
				b = buffer(handles[k]);
				if (b != NULL && b->snap) {
					(void) snapRefresh(b);          /* B1L-0477 */
				} else if (gMaliFlush && b != NULL && b->surface != NULL) {
					flushBeforeJob(b->surface);
				}
			}
		}
		bool vertex = false, drew = false;      /* the chain before this one, of the same request: vertex, fragment */
		for (uint32_t i = 0; i < count; i++) {
			if (chains[i].jc != 0) {
				const bool fragment = chains[i].requirements & PANFROST_JD_REQ_FS;

				/* shortcut: a compute chain before a pass without draws counts as its vertex chain; the driver has to say
				 * which chains are one pass's before mali_pair is on by default */
				seq = hakios_mali_enqueue(chains[i].jc, fragment, fragment && vertex,
				    !fragment && drew && (chains[i].flags & MALI_CHAIN_EARLY));
				vertex = !fragment;
				drew = fragment;
			}
		}
		b2l_perf_note(B2L_PERF_SUBMIT, mach_absolute_time() - b2l_t0, 0);
		for (uint32_t i = 0; seq != 0 && i < handleCount && i < 4096; i += 64) {
			uint32_t handles[64];
			uint32_t n = handleCount - i < 64 ? handleCount - i : 64;

			if (copyin((user_addr_t) (handlesAt + i * sizeof(uint32_t)), handles, n * sizeof(uint32_t)) != 0) {
				break;
			}
			for (uint32_t k = 0; k < n; k++) {
				b = buffer(handles[k]);
				if (b != NULL) {
					b->last_seq = seq;
					if (b->surface != NULL && !b->snap) {   /* (B1L-0477: a copy's reader does not draw the surface) */
						b->surface->maliUsed = seq;
						if (!b->surface->maliAnnounced) {
							b->surface->maliSeq = seq;      /* (HakiosMaliDrawn) */
						}
					}
				}
			}
		}
		if (selector == kHakiosMaliSubmitMany) {
			r.many.seq = seq;
		} else {
			r.submit.jc = seq;
		}
		if (seq != 0) {
			fLastSeq = seq;   /* B1L-0478 */
		}
		break;
	}
	case kHakiosMaliSurface:
		ret = surfaceBuffer(&r.surface);
		break;
	case kHakiosMaliImportHost: {
		/* the client's pages, wired by prepare() for as long as the descriptor lives (its free() unwires them) */
		IOMemoryDescriptor * memory = NULL;
		if ((r.import.addr | r.import.size) & PAGE_MASK || r.import.size == 0 || r.import.size > MALI_BUFFER_MAX ||
		    (memory = IOMemoryDescriptor::withAddressRange(r.import.addr, r.import.size, kIODirectionInOut,
		    current_task())) == NULL) {
			ret = kIOReturnBadArgument;
			break;
		}
		if (memory->prepare() != kIOReturnSuccess) {
			/* 0507: read-only pages (Metal's no-copy buffers over constant data) do not wire for writing:
			 * again for the GPU's reads only */
			memory->release();
			memory = IOMemoryDescriptor::withAddressRange(r.import.addr, r.import.size, kIODirectionOut, current_task());
			if (memory == NULL || memory->prepare() != kIOReturnSuccess) {
				OSSafeReleaseNULL(memory);
				ret = kIOReturnNoMemory;
				break;
			}
		}
		/* Pages the client never touched were zeroed by prepare() just now, in the cache, and are not in the client's
		 * page tables: its own cleaning (kHakiosMaliCacheClean) passes them over, and the zeroes could be written back over
		 * what the GPU drew, 64 bytes here and there: 8 black pixels of an RGBA16Float shadow (mali-metal's
		 * mo_shadow_new, the widgets' and Safari's YCbCr and XR surfaces). */
		(void) cleanPages(memory, r.import.size);
		b = newBuffer(memory, 0, r.import.size, &r.import.handle, PANFROST_BO_NOEXEC);
		if (b == NULL) {
			memory->release();
			ret = kIOReturnNoMemory;
			break;
		}
		b->memory = memory;
		b->flags = PANFROST_BO_NOEXEC;
		b->host = true;
		r.import.va = b->address;
		break;
	}
	case kHakiosMaliSurfaceSeq:
	case kHakiosMaliSurfaceSent: {
		MiniIOSurface * surface = MiniIOSurfaceCopy(r.sseq.surface);

		if (surface != NULL) {
			/* drawing begins into a surface the display still holds (queued or being copied): what it
			 * shows would be part this frame, part the next -- counted, the first few by name */
			static uint32_t overDisplayed;

			(void) overDisplayed;   /* B2L: no display use counts on B2LSurface */
			surface->maliAnnounced = true;
			surface->maliSeq = selector == kHakiosMaliSurfaceSent ? surface->maliUsed : r.sseq.seq;
			MiniIOSurfaceDrop(surface);
			wakeup((caddr_t) &surface->maliSeq);
		} else {
			ret = kIOReturnNotFound;
		}
		break;
	}
	case kHakiosMaliShow: {
		struct mali_show * show = (struct mali_show *) &r;
		uint64_t bytes = (uint64_t) show->rowBytes * show->height;
		uint8_t * pixels;

		if (show->width == 0 || show->width > 4096 || show->height == 0 || show->height > 4096 ||
		    show->rowBytes < 4 * show->width || (pixels = (uint8_t *) IOMallocData(bytes)) == NULL) {
			ret = kIOReturnBadArgument;
			break;
		}
		if (copyin((user_addr_t) show->pixels, pixels, bytes) != 0) {
			ret = kIOReturnVMError;
		} else {
			MiniIOMobileFramebufferShow(pixels, show->width, show->height, show->rowBytes);
			gMaliShown++;
		}
		IOFreeData(pixels, bytes);
		break;
	}
	case kPanfrostWaitBO:                   /* (answered above, without the lock) */
		ret = buffer(r.wait.handle) != NULL ? kIOReturnSuccess : kIOReturnNotFound;
		break;
	case kPanfrostMadvise:
		r.madvise.retained = 1;
		/* B1L-0258: a purged buffer stays purged until GEM_CLOSE, as on Linux; Mesa then frees it */
		if (r.madvise.handle != 0 && r.madvise.handle <= MALI_BUFFERS && fBuffers[r.madvise.handle - 1].purged) {
			r.madvise.retained = 0;
			break;
		}
		b = buffer(r.madvise.handle);   /* B1L-0247: counted */
		if (b != NULL) {
			b->dontneed = r.madvise.madv == 1;   /* Linux PANFROST_MADV_DONTNEED */
		}
		break;
	case kDrmGemClose:
		b = buffer(r.close.handle);
		if (b != NULL) {
			freeBuffer(b);
		} else if (r.close.handle != 0 && r.close.handle <= MALI_BUFFERS && fBuffers[r.close.handle - 1].purged) {
			bzero(&fBuffers[r.close.handle - 1], sizeof(fBuffers[0]));   /* B1L-0258: the purged handle, given back */
		} else {
			ret = kIOReturnNotFound;
		}
		break;
	default:
		IOLog("HakiosMali: request %#x (%zu bytes) is not known here\n", selector, size);
		ret = kIOReturnUnsupported;
		break;
	}
	IOLockUnlock(gMaliLock);

	if (args->structureOutput != NULL && args->structureOutputSize >= size) {
		memcpy(args->structureOutput, &r, size);
		args->structureOutputSize = (uint32_t) size;
	}
	return ret;
}

/*
 * B1L-0128: where a faulting job got the address it read. Called from the GPU's fault path (b2l_mali_core.c) while the
 * job is unfinished, so none of its buffers (last_seq == seq) can be freed under this: freeBuffer waits for that job.
 * Every 64-bit word of those buffers that points at most 1 MB below the faulting address is said, with where it is
 * and the words around it: which descriptor carried the wrong address.
 */
extern "C" void
hakios_mali_scan(uint64_t seq, uint64_t address)
{
	unsigned said = 0, scanned = 0;
	/* (no address -- a job that failed without an MMU fault: no word can match, and reading 39 buffers stopped the GPU 1.5 s) */
	if (seq == 0 || address == 0) {
		return;
	}
	for (int c = 0; c < B2L_SCAN_CLIENTS && said < 12; c++) {
		struct mali_buffer * table = b2l_scan_tables[c];
		if (table == NULL) {
			continue;
		}
		for (uint32_t h = 0; h < MALI_BUFFERS && said < 12; h++) {
			struct mali_buffer * b = &table[h];
			if (b->memory == NULL || b->last_seq != seq || b->surface != NULL) {
				continue;
			}
			IOBufferMemoryDescriptor * bmd = OSDynamicCast(IOBufferMemoryDescriptor, b->memory);
			const uint64_t * w = bmd != NULL ? (const uint64_t *) bmd->getBytesNoCopy() : NULL;
			if (w == NULL) {
				continue;
			}
			scanned++;
			uint64_t words = bmd->getLength() / 8;
			for (uint64_t k = 0; k < words && said < 12; k++) {
				uint64_t v = w[k] & 0x0000FFFFFFFFFFC0ULL;
				if (v != 0 && v <= address && address - v < (1ull << 20)) {
					printf("mali:   B1L-0128: job %llu: buffer %u (%#llx bytes at GPU %#llx) holds %#llx at byte %#llx "
					    "(%#llx below the fault); around: %#llx %#llx [%#llx] %#llx %#llx\n", seq, h + 1, b->size,
					    b->address, w[k], k * 8, address - v, k >= 2 ? w[k - 2] : 0, k >= 1 ? w[k - 1] : 0, w[k],
					    k + 1 < words ? w[k + 1] : 0, k + 2 < words ? w[k + 2] : 0);
					said++;
				}
			}
		}
	}
	printf("mali:   B1L-0128: job %llu: %u of its buffers scanned, %u words pointing just below the fault\n", seq,
	    scanned, said);
}

/*
 * B1L-0247 (diagnostic): the GPU memory each client holds, and how much of it Mesa's buffer cache has marked purgeable
 * (kept anyway: kPanfrostMadvise always answers "retained"). Printed by the core's 60 s line (b2l_mali_core.c).
 */
extern "C" void
b2l_mali_mem_report(void)
{
	if (gMaliLock == NULL) {
		return;
	}
	IOLockLock(gMaliLock);
	for (int c = 0; c < B2L_SCAN_CLIENTS; c++) {
		struct mali_buffer * table = b2l_scan_tables[c];
		uint64_t live = 0, purgeable = 0, surfaces = 0, wired = 0;
		uint32_t n = 0;
		if (table == NULL) {
			continue;
		}
		for (uint32_t h = 0; h < MALI_BUFFERS; h++) {
			struct mali_buffer * b = &table[h];
			if (b->memory == NULL) {
				continue;
			}
			n++;
			if (b->surface != NULL) {
				surfaces += b->size;
			} else {
				live += b->size;
				wired += b->memory->getLength();   /* B1L-0478: the tiler heap is 128 MB of addresses, 16 MB of pages */
				if (b->dontneed) {
					purgeable += b->size;
				}
			}
		}
		printf("mali mem: %s: %llu MB in %u buffers (%llu MB of pages), %llu MB of them marked purgeable; IOSurfaces %llu MB\n",
		    b2l_scan_names[c], live >> 20, n, wired >> 20, purgeable >> 20, surfaces >> 20);
		task_t t = b2l_scan_tasks[c];
		if (t != TASK_NULL) {
			/* B1L-0478: what jetsam compares with the limit: every user mapping of an IOKit descriptor counts whole */
			printf("mali mem: %s: footprint %llu MB = mapped from the kernel (iokit) %llu MB + its own memory %llu MB + other\n",
			    b2l_scan_names[c], get_task_phys_footprint(t) >> 20, get_task_iokit_mapped(t) >> 20,
			    get_task_internal(t) >> 20);
		}
	}
	/* B1L-0478 */
	printf("mali mem: kept buffers %llu MB (%llu given again, %llu made new, %llu kept); fairness waits %llu (%llu ms)\n",
	    gMaliKeptBytes >> 20, gMaliKeptHits, gMaliKeptMisses, gMaliKeptKept, gMaliFairWaits, gMaliFairWaitedUs / 1000);
	IOLockUnlock(gMaliLock);
}
