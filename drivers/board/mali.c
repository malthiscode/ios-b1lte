/*
 * B2L (Samsung Galaxy S10, Exynos 9820, Mali-G76 MP12) port of HakiOS's Mali driver, B1L-0029 / GPU step G3
 * (docs/gpu-plan.md). Taken from Scion-Project/hackios-xnu-kernel drivers/gpu/hakios.mali.c under the Apple Public
 * Source License 2.0, as that file is. Changes for the S10, all marked "B2L":
 *   - the GPU at 0x18500000 (S10 DTB mali@18500000), GPU_ID >> 16 0x7211 (G76, Bifrost v7, Job Manager);
 *   - pd-embedded_g3d: PMU 0x15860000 + 0x2104 bit 0 (DTB gpu_pmu_status_reg_offset/mask). The domain must be on as
 *     S-Boot leaves it (seen in B1L-0016); this port never powers it, never touches a PLL or a PMIC rail (the G3D's
 *     DVFS goes through ACPM, step G4), so steps 2-3 only check;
 *   - on by default up to step 9 (the service), boot-arg b2l_mali=0 off, mali=N still stops at step N;
 *   - no loader log, no MFC/DPU carve-outs, no TMU hook.
 * HakiOS's own description follows.
 */
/*
 * The GPU of the Galaxy S9 (starlte, Exynos 9810), a Mali-G72 MP18, brought up from the kernel step by step and then
 * handed to HakiosMali (drivers/gpu/hakios.mali.cpp), the IOKit service Mesa's panfrost draws through. Only with
 * boot-arg mali=N: every address below belongs to this phone, and nothing is touched without it.
 *
 * WHERE IT COMES FROM. This is HakiOS's Mali driver for the Infinix Hot 20 (X6826B: MediaTek MT6768, a Mali-G52 MC2),
 * kernel/bsd/dev/redwood_mali.c of github.com/oosexgang/hakios-mt6768 at commit 93ea250, under the Apple Public Source
 * License 2.0 as every file of that repository's kernel/ is (its NOTICE), and as this tree's drivers/ are. It is renamed
 * (redwood_ to hakios_, kern.redwood to kern.hakios) and MediaTek's power and clocks are replaced by the Exynos 9810's.
 * What is the original's: the GPU's reset and cores, address space 0 and the GPU's own page tables, the two first jobs,
 * Linux panfrost's parameters, the GPU addresses and what is remembered of each buffer, the queue of job chains, the
 * waits, the kept lines and the minute's report. On the X6826B it drew iOS's window server through Mesa's panfrost and a
 * Metal driver (that repository's README, "GPU: works"). Here it has not run.
 *
 * THE GPU. A Bifrost Mali needs no firmware: bringing it up is a supply, a clock and power, then its own registers,
 * which are Linux panfrost's (drivers/gpu/drm/panfrost/panfrost_regs.h) and the same on the G72 as on the G52 for all
 * that is used here.
 *   registers     0x17500000, 0x5000 bytes (the device tree's mali@17500000). GPU_ID >> 16 reads 0x6221: architecture
 *                 6.2, revision 2, product 1, the G72 ("tHEx"); Mesa's panfrost knows it by that number
 *   interrupts    SPI 282 job, 281 MMU, 283 GPU: GIC INTIDs 314, 313 and 315 on the GIC-400 (the S9+ port's device tree
 *                 has the same three). Not used: as the original did, the driver asks the registers (a moment of
 *                 polling, then asleep 200 us at a time)
 *   supply        the S2MPS18's BUCK6, vdd_g3d: B6CTRL (0x2A) [7:6] its on mode -- 10 on this phone, the G3D power
 *                 pin's (the device tree's g3d_en): the PMU's power-on of the domain turns it on -- and B6OUT (0x2B)
 *                 its voltage, 300 mV + 6.25 mV a step, 950 mV (0x68) the regulator's most. Reached only through ACPM
 *                 (drivers/core/hakios.exynos_acpm.c). S-BOOT LEAVES IT AT 644 mV WITH THE GPU AT 260 MHz, and on the
 *                 S9+ that is a combination the GPU does not work on: panfrost had DATA_INVALID_FAULTs every few seconds,
 *                 and two kernels whose panfrost reset and read the GPU before the rail was raised never came back (the
 *                 SoC hung). So step 2 writes B6OUT = 0x68 (950 mV, that port's value at every rate) and reads it back
 *                 BEFORE THE GPU'S REGISTERS ARE FIRST TOUCHED, which is step 4
 *   power         the domain pd-embedded_g3d of the PMU (0x14060000): its configuration at 0x14064040, [3:0] = 0xF asks
 *                 for it on; its status at 0x14064044, [3:0] = 0xF when it is. A read of the GPU while it is off is a
 *                 bus hang, not an error
 *   clock         PLL_G3D of CMU_G3D (0x17400000, outside the domain: it keeps its settings when the domain is off).
 *                 PLL_CON0 at +0x140: S [2:0], P [13:8], M [25:16], MUX_SEL bit 4 (the G3D's clock from the PLL, not
 *                 the 26 MHz oscillator), MUX_BUSY bit 7, STABLE bit 29, ENABLE bit 31; 26 MHz x M / (P x 2^S). PLL_CON2
 *                 at +0x148 must hold 0x30000003 while the PLL locks (S-Boot's 0x10000001 keeps it from ever reaching
 *                 STABLE); PLL_LOCKTIME at +0x0, P x 150. The PLL is a PLL_1018X, and Samsung's CAL gives that kind
 *                 its limits (pll_spec.c): P 1-63, M 64-1023, S 0-6, 26 MHz / P from 2 to 8 MHz, the VCO (26 MHz x M
 *                 / P) from 600 to 1200 MHz. The rates this driver sets are three of the stock GPU table's six (the
 *                 phone's gpu_dvfs_table: 572, 546, 455, 338, 299, 260), the three the S9+ port runs: 260 MHz (M 160,
 *                 P 4, S 2: S-Boot's own, a VCO of 1040), 455 (M 140, P 4, S 1: 910) and 572 (M 176, P 4, S 1: 1144).
 *                 The S9+ port's own M/P/S for the two (455, 26, 0 and 286, 13, 0) put the VCO at 455 and 572 MHz,
 *                 below the PLL's 600, and 455's reference at 1 MHz, below its 2: the same rates, in the PLL's range
 *                 here. (The kernel's own PLL_G3D table, 860, 320 and 650 MHz, is in the range as well; the APM
 *                 firmware sets the GPU's rates under Android, and its table is not in the source.)
 *                 The G3D's own mux at +0x100 (bit 4: CMU's clock), and its bus dividers: MUX_CLK_G3D_BUSD +0x1000,
 *                 DIV_CLK_G3D_BUSD +0x1800, DIV_CLK_G3D_BUSP +0x1804 (bit 16 busy)
 *   coherency     none: the GPU does not look into the processors' caches. COHERENCY_ENABLE = 31 (none) after every
 *                 reset; the processor cleans its cache to memory around what the GPU reads and writes of the kernel's
 *                 (job pages, page tables), and the buffers of programs are write-combined, as in the original
 *
 * THE SEQUENCE, as the mainline Linux port to the S9+ runs it (panfrost from S-Boot's state, the same SoC and almost the
 * same board), and Samsung's CAL before it:
 *   the rail      B6OUT = 950 mV through ACPM, read back, 200 us; before anything else
 *   a rate        PLL_CON2 = 0x30000003; PLL_LOCKTIME = P x 150; PLL_CON0 MUX_SEL cleared and MUX_BUSY waited for (the
 *                 G3D on the oscillator first, as a step of its own: cleared together with ENABLE, the G3D is left with
 *                 no clock at all for a moment); ENABLE and the dividers cleared, then M/P/S, then ENABLE; STABLE (20
 *                 ms); MUX_SEL set and MUX_BUSY waited for again. Nothing, if the PLL already runs at the rate wanted
 *   power on      (only if the domain is off) PLL_CON2 = 0x30000003, PLL_CON0 |= MUX_SEL, +0x100 |= bit 4, the PMU's
 *                 configuration [3:0] = 0xF, its status waited for; then SMC 0x82000410 (1, 0x17410204, 0), the DTZPC
 *                 restore -- without it the first access to the GPU is refused by the bus, an SError -- 0 back for
 *                 success; then the bus dividers: +0x1000 = 0, +0x1800 = 0 (BUSD = the PLL's), +0x1804 = 3 (BUSP = BUSD
 *                 / 4), and the busy bit waited for. A domain the boot left on is used as it is: no SMC, no dividers
 *   power off     the five low-power settings of Samsung's pmucal_lpm_init (masked: PMU +0x4690 [1:0] = 2, +0x4680 bit
 *                 1 = 0, +0x4684 [11:0] = 0x363, +0x15A8 bit 0 = 1, +0x15AC bit 0 = 1) -- without them the S9+'s domain
 *                 stopped half off (STATUS 0x002F000E) and the next access was an SError --; SMC 0x82000410 (0,
 *                 0x17410204, 0), the DTZPC SAVE; the configuration [3:0] = 0 and the status waited for; then +0x100 and
 *                 PLL_CON0 MUX_SEL cleared and PLL_CON2 = 0x10000001. A domain that does not go off is switched on
 *                 again and its protection restored, and left on; one that never came on gets no save (its protection
 *                 controller is inside it), only the configuration [3:0] = 0
 * Under this port Carbon Hypervisor has EL2 and passes an SMC it does not know on to EL3.
 *
 * Sources. The S9+ port: github.com/SheroAbi/galaxy-s9plus-mainline-linux, src/soc/s9p-g3d.c (the rail, the rates, the
 * PLL's switch), src/soc/s9p-g3d-pd.c (the domain on and off, the SMCs, the dividers, the low-power settings),
 * src/soc/s9p-acpm.c (ACPM), src/soc/s9p-clkgate.c, src/mainline-dts/exynos9810-star2lte.dts (the GPU's, the domain's
 * and the clock's nodes) and its docs/04-drivers.md, 06-known-issues.md, 07-validation.md -- GPL-2.0 (the device tree
 * GPL-2.0 OR BSD-3-Clause): read for these facts, not one line copied. Samsung's GPL-2.0 kernel of the Exynos 9810
 * (github.com/ExyHyperBrick/android_kernel_samsung_exynos9810, branch lineage-24.0, forked to Scion-Project: the G3D's
 * CAL and power domain, cal-if.c, the S2MPS18's registers, the Mali's platform code) and Samsung's device tree (the
 * phone's own, and Silicium's starlte.dts), through a fact sheet. Linux panfrost (panfrost_gpu.c, panfrost_regs.h) for
 * what it does at a reset and at power-up.
 *
 * WHAT CHANGED FROM THE ORIGINAL, AND WHY
 *   - MediaTek's clock mux, SPM power domains, bus protection and MFG clock gate are gone; the Exynos 9810's sequence is
 *     steps 2 and 3, and step 1 looks before anything is written.
 *   - The original's steps ran all at once with mali=1; here mali=N makes the first N of nine, each said before it is
 *     made, and the domain is switched off again if the steps end short of serving and it was this driver that
 *     switched it on (with a soft reset first once the GPU has answered).
 *   - Its page tables assume 35 bits of GPU address (the G52's MMU_FEATURES, 0x2823). Step 4 reads the G72's and refuses
 *     to go on with fewer, or with fewer than 36 bits of physical address: the S9's memory reaches 0x8FFFFFFFF. On a GPU
 *     of 40 bits or more the walk is given a level 0 above them, as kbase and panfrost walk a G72 (the page tables).
 *   - Step 4 refuses a GPU that is not a G72, or whose shader cores do not fit the 32 bits of affinity the jobs are given.
 *   - COHERENCY_ENABLE = 31 after every reset, the one of a hung job's recovery included (a reset may clear it).
 *   - A reset is panfrost's: the reset interrupt cleared first, a hard reset when the soft one does not finish, and the
 *     one setting panfrost makes on a G72 after it: L2_MMU_CONFIG's limits on outstanding external reads and writes
 *     ([25:24], [27:26]) cleared. The cores come up as panfrost brings them: the L2 first and waited for, then the
 *     shader cores, then the tiler.
 *   - A physical address is checked to be memory the kernel manages (pmap_valid_address()) before the kernel's address
 *     of it is asked for and the cache cleaned over it -- a table of the GPU's, found through an entry -- and before a
 *     page is entered into the GPU's tables. phystokv() panics on an address outside, and PixOS, on another phone,
 *     panicked flushing the cache over an address it had not checked.
 *   - The page of the first jobs is taken out of the GPU's tables before it is freed (the original left its entry).
 *   - NR_CORE_GROUPS is the number of L2 caches present, as Linux panfrost answers it, not a fixed 1.
 *   - Programs' buffers get GPU addresses between 32 MB and 4 GB, given back when a buffer is freed, and a buffer of code
 *     never crosses a 16 MB line: Linux panfrost's range and rule, which Mesa's panfrost assumes (a Bifrost blend
 *     shader's address is 32 bits, its upper half the fragment shader's). The original gave 32 GB from 16 MB, never an
 *     address twice, whatever the buffer (hakios.mali_va.h, checked by tools/mali-va-test.sh).
 *   - The steps' lines go to the loader's log as they are said (say()), as this tree's drivers do: the end of a run
 *     that dies in a step is what is kept. The minute's report and the per-job lines stay in the kernel's log only.
 *   - Waits are bounded by the clock, not by a count of delay()s (which may each sleep far longer than asked).
 *
 * THE STEPS. mali=N makes the first N and stops; 0, or no mali= at all, leaves the GPU alone. A step says what it will
 * touch before it does, and one that does not find what it needs ends the sequence:
 *   1  reads   the PMU's G3D configuration and status; CMU_G3D (PLL_G3D and the rate it gives, the muxes, the bus
 *              dividers); through ACPM the S2MPS18's B6CTRL and B6OUT. Nothing is written; THE GPU IS NOT READ (the
 *              rail is as S-Boot left it)
 *   2  writes  B6OUT = 950 mV through ACPM, read back (or the steps end: the GPU is not touched at the boot's voltage);
 *              PLL_G3D to the rate (mali_mhz, 260 MHz unless said) by the switch above; then, if the domain is off,
 *              its power-on
 *   3  asks    if step 2 switched the domain on: EL3, through Carbon, for the DTZPC restore, SMC 0x82000410 (1,
 *              0x17410204, 0); then the bus dividers. A domain the boot left on: nothing
 *   4  reads   GPU_ID (a G72, or nothing more is done), MMU_FEATURES (35 bits of GPU address at least), the cores
 *   5  writes  a reset (soft; hard if that does not finish); COHERENCY_ENABLE = 31; L2_MMU_CONFIG's limits cleared
 *   6  writes  the L2, then the shader cores, then the tiler powered up
 *   7  runs    one job, the smallest there is (write a value into memory), through address space 0 in identity mode
 *   8  runs    the same job through the GPU's own page tables, at a GPU address of their making
 *   9  serves  HakiosMali started: programs can open the GPU (the original's "step 6 of 6" and RedwoodMaliStart())
 * sysctl kern.hakios.mali says the last step done: 9 is the GPU there for programs.
 *
 * Boot-args:
 *   mali=N           the first N of the GPU's nine steps of bring-up (9: all, then served); 0 or none: left alone
 *   mali_mhz=MHZ     the GPU's clock: 260 (S-Boot's, the default), 455 or 572, the S9+ port's three rates
 *   mali_pll=0       PLL_G3D left as the boot left it (the step stops if it does not run)
 *   mali_acpm=0      the rail not raised: the GPU is touched at the boot's voltage, which hung the S9+ (a test only)
 *   mali_fastmap=0   the GPU walks its tables through its own caches, and every buffer entered is an UPDATE of AS 0
 *   mali_trace=1     a line for every job: "tl: j SEQ f|v q QUEUED b BEGAN e ENDED", in microseconds
 *   mali_gov=1       the GPU's clock follows its load (gov_window()): 260, 455 or 572 MHz, the lowest at which the
 *                    last 16 ms would have kept it busy half the time at most -- up at once, down after five such
 *                    windows in a row --, and no more than 455 from 85 C on the G3D's sensor, 260 from 95 (tmu=1 or
 *                    more; 5 C back). The rail stays at step 2's 950 mV, which the S9+ port runs all three at. Needs
 *                    mali_pll and mali_acpm (both on by default)
 *   mali_nap_us=US   a job not done after its first 200 us of polling is looked at every US microseconds (50 unless
 *                    said; 200 before): the GPU's interrupts are not used, and a job's end was seen 100 us late on
 *                    average, a frame of CoreAnimation's being a dozen jobs and more
 *
 * The user client is opened by the window server's process, backboardd, which does not run as root (PixOS learned that
 * on another phone): nothing here or in hakios.mali.cpp asks for root.
 *
 * Status: written, not yet run on the phone. The S9+ port's sequence has run panfrost on the same SoC from S-Boot's
 * state; what is ours (the steps, the jobs, the tables) has run only on the X6826B's G52.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/sysctl.h>
#include <stdarg.h>
#include <sys/systm.h>
#include <vm/vm_kern_xnu.h>

#include "hakios.mali_queue.h"
#include "hakios.mali_va.h"

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern uint64_t kvtophys(vm_offset_t va);                       /* pmap_paddr_t */
extern void FlushPoC_DcacheRegion(vm_offset_t va, size_t length);   /* osfmk/arm64/caches_asm.s */
extern vm_offset_t phystokv(uint64_t pa);
extern boolean_t pmap_valid_address(uint64_t addr);             /* memory the kernel manages */
/* B2L: no carve-outs, no ACPM PMIC access, no TMU hook in this port */
static inline int hakios_mfc_carved(__unused uint64_t phys) { return 0; }
/* B1L-0042: the firmware's DisplayReserved carve-out (B2L.h: B2L_FB_RESERVED_BASE/SIZE) is the panel's scan-out memory,
 * the IOSurface the window server presents (B2LFramebuffer.cpp): the GPU draws into it in place, instead of every other
 * frame being copied out by the processor (17 MB, 150-350 ms each, B1L-0041) */
#ifndef B2L_FB_RESERVED_BASE
#define B2L_FB_RESERVED_BASE 0xCA000000ULL
#define B2L_FB_RESERVED_SIZE 0x01400000ULL
#endif
static inline int hakios_scanout_carved(uint64_t phys)
{ return phys >= B2L_FB_RESERVED_BASE && phys < B2L_FB_RESERVED_BASE + B2L_FB_RESERVED_SIZE; }
#define HAKIOS_ACPM_PMIC_PMIC 0
static inline bool hakios_acpm_init(__unused int (*f)(const char *, ...)) { return false; }
static inline int hakios_acpm_pmic_read(__unused uint32_t t, __unused uint32_t r, __unused uint8_t *v) { return -1; }
static inline int hakios_acpm_pmic_write(__unused uint32_t t, __unused uint32_t r, __unused uint8_t v) { return -1; }
extern vm_offset_t pe_arm_get_soc_base_phys(void);
extern void HakiosMaliStart(void);                              /* iokit/BoardMali.cpp */
extern uint32_t gMaliClients, gMaliBuffers, gMaliSubmits, gMaliFailed, gMaliShown;   /* BoardMali.cpp */
extern struct mali_made { uint64_t address, size; uint32_t asked, flags; } gMaliMade[32];
extern void hakios_mali_scan(uint64_t seq, uint64_t address);
extern void b2l_mali_mem_report(void);

/* (every line of the steps to the loader's log as well, as the other drivers do: see hakios.buttons.c) */

#include "log.h"
HAKIOS_DEFINE_SAY(ml_get_interrupts_enabled())   /* HakiOS port: the steps in the loader's log as well, kept at a panic */

#define STARLTE_SOC_BASE        0x10000000UL    /* where the loader's platform "starlte" says the SoC's registers begin */
#define B2L_SOC_PMU_PA          0x15860000ULL   /* HakiOS port: the S10's PMU */
#define B2L_SOC_MALI_PA         0x18500000ULL   /* Mali-G76 MP12 (mali@18500000) */
/* B2L: S10 pd-embedded_g3d@15862100 (reg 0x20), status +4 bit 0 */
#define PMU_PHYS                B2L_SOC_PMU_PA
#define PMU_SIZE                0x3000
#define PMU_G3D_CONFIGURATION   0x2100
#define PMU_G3D_STATUS          0x2104
#define G3D_ON                  0x1u
#define G3D_WAIT_US             100000u         /* (the S9+ port waits 10 ms) */
/* the G3D's low-power settings of Samsung's pmucal_lpm_init, made before the domain is switched off: offset, mask, value */
static const struct { uint32_t at, mask, value; const char *name; } g3d_lpm[] = {
	{ 0x4690, 0x3u, 0x2u, "MEMORY_EMBEDDED_G3D_OPTION" },
	{ 0x4680, 0x2u, 0x0u, "PWR_EMBEDDED_G3D_OPTION" },
	{ 0x4684, 0xfffu, 0x363u, "PWR_EMBEDDED_G3D_DURATION" },
	{ 0x15a8, 0x1u, 0x1u, "SCI_CRPPORTPWRDN" },
	{ 0x15ac, 0x1u, 0x1u, "PWR_EMBEDDED_G3D" },
};

#define CMU_G3D_PHYS            0x17400000UL
#define CMU_G3D_SIZE            0x2000          /* the bus dividers are at +0x1800 */
#define PLL_LOCKTIME            0x000
#define MUX_G3D_USER            0x100           /* PLL_CON0_MUX_CLKCMU_EMBEDDED_G3D_USER: MUX_SEL set on, cleared off */
#define PLL_CON0                0x140           /* PLL_G3D */
#define PLL_CON2                0x148           /* PLL_CON2_LOCK while the PLL locks and the domain is on, _OFF after */
#define MUX_CLK_G3D_BUSD        0x1000
#define DIV_CLK_G3D_BUSD        0x1800
#define DIV_CLK_G3D_BUSP        0x1804
#define CLK_CON_BUSY            (1u << 16)
#define MUX_SEL                 (1u << 4)       /* PLL_CON0: the PLL's output, not the oscillator; +0x100: CMU's clock */
#define MUX_BUSY                (1u << 7)       /* PLL_CON0: the mux still moving */
#define PLL_ENABLE              (1u << 31)
#define PLL_STABLE              (1u << 29)
#define PLL_PMS                 ((0x3ffu << 16) | (0x3fu << 8) | 7u)
#define PLL_CON2_LOCK           0x30000003u
#define PLL_CON2_OFF            0x10000001u
#define PLL_FIN_KHZ             26000ull
#define PLL_LOCK_FACTOR         150u            /* PLL_LOCKTIME = P x 150 */
#define PLL_STABLE_US           20000u
#define MUX_BUSY_US             1000u
/*
 * the rates (mali_mhz): the S9+ port's three, M, P, S on the 26 MHz oscillator, each inside PLL_1018X's limits (26 / P
 * from 2 to 8 MHz, 26 x M / P from 600 to 1200 MHz: Samsung's pll_spec.c)
 */
static const struct g3d_rate { uint32_t mhz, m, p, s; } g3d_rates[] = {
	{ 260, 160, 4, 2 },                     /* S-Boot's own: the VCO at 1040 MHz */
	{ 455, 140, 4, 1 },                     /* 910 */
	{ 572, 176, 4, 1 },                     /* 1144 */
};
static uint32_t mali_mhz = 260;
static bool pll_quiet;                          /* the governor's switches: a line only when one fails */
static uint32_t mali_pll = 0;                   /* B2L: never (G4 uses ACPM) */

#define DTZPC_SMC               0x82000410u     /* Samsung's SiP call, SMC_CMD_PREPARE_PD_ONOFF */
#define DTZPC_SAVE              0u              /* before the domain's power goes */
#define DTZPC_RESTORE           1u              /* after it has come */
#define DTZPC_G3D               0x17410204u

#define MALI_PHYS               B2L_SOC_MALI_PA    /* B2L: S10 mali@18500000 */
#define MALI_SIZE               0x5000
#define MALI_G72                0x7211u         /* B2L: the G76 (name kept) */

SYSCTL_DECL(_kern_hakios);      /* HakiOS port: the node is board/battery.c's */

static vm_offset_t pmu, cmu_g3d, mali;
static uint32_t reached, gpu_id, shader_mask, l2_mask, last_step, step;
static bool powered_here;               /* step 2 switched the domain on: off again if the steps end short */
static bool gpu_answered;               /* step 4 read a G72: a soft reset before the power goes */
/*
 * The supply, through ACPM (drivers/core/hakios.exynos_acpm.c): the S2MPS18's BUCK6 (vdd_g3d). Only B6OUT is ever
 * written, never above 0x68 (950 mV, the regulator's most in the phone's device tree), and read back; B6CTRL is read,
 * for the log. Put back as found when this driver switches the domain off again. Boot-arg mali_acpm=0: none of it.
 */
#define B6CTRL                  0x2a            /* [7:6]: 11 always on, 10 the G3D power pin's (g3d_en), 00 off */
#define B6OUT                   0x2b            /* 300 mV + 6.25 mV a step */
#define B6OUT_950MV             0x68
#define B6OUT_MOST              0x68
#define RAIL_SETTLE_US          200
#define RAIL_TRIES              10              /* 100 ms apart: the APM may not answer at once */
static uint32_t mali_acpm = 0;                  /* B2L: no PMIC writes */
static bool acpm_ok, rail_changed, b6out_known;  /* b6out_known: B6OUT was read before it was written */
static uint8_t b6out_found;

SYSCTL_UINT(_kern_hakios, OID_AUTO, mali, CTLFLAG_RD | CTLFLAG_LOCKED, &reached, 0,
    "how far the Mali came up: 9 is the GPU there for programs (drivers/gpu/hakios.mali.c)");
/*
 * B1L-0093: the last 32 job chains the GPU did not finish, by the number the queue gave them (the one user space's
 * hakios.drm.c gets back from a submit) and their GPU address, so the driver can say which of its batches -- which
 * shaders -- it was:
 * sysctl kern.hakios.mali_failures (read only), `count` failures so far, entry count % 32 the next to be written.
 */
struct b2l_mali_failures {
	uint32_t count, pad;
	struct { uint64_t seq, chain; uint32_t status, fragment; } e[32];
};
static struct b2l_mali_failures b2l_failures;
SYSCTL_OPAQUE(_kern_hakios, OID_AUTO, mali_failures, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, &b2l_failures,
    sizeof(b2l_failures), "S", "the last 32 job chains the GPU did not finish (B1L-0093)");

/*
 * What a program said about the GPU (the original's userland/src/mali_test.c writes it): repeated in the log once a
 * minute, so that it lands in the end of a run's log, which is the part that is kept.
 */
static uint32_t user_said;
SYSCTL_UINT(_kern_hakios, OID_AUTO, mali_user, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, &user_said, 0,
    "what user space found: 1 a job ran, 2 no service, 3 no client, 4 no buffer, 5 no mapping, 6 the job did nothing");

/*
 * What gl_test drew, for the log's end as well: who drew it (1 the Mali, 2 the processor) times 1000 plus the share of
 * the picture inside the triangle in percent; and the middle pixel, red in the low byte.
 */
/*
 * kern.hakios.say: a line from a program, into the kernel's log (a job's own output is kept nowhere):
 * sysctlbyname("kern.hakios.say", NULL, NULL, line, strlen(line)).
 */
#define KEPT_LINES 96
static char kept_lines[KEPT_LINES][200];
static uint32_t kept_next;
static LCK_GRP_DECLARE(kept_lock_group, "hakios-said");
static LCK_MTX_DECLARE(kept_lock, &kept_lock_group);

/* A line from the kernel itself, kept and said again every minute as kern.hakios.say's "!" ones are. */
void
hakios_keep(const char *format, ...)
{
	char line[200];
	va_list ap;

	va_start(ap, format);
	vsnprintf(line, sizeof(line), format, ap);
	va_end(ap);
	printf("%s\n", line);
	lck_mtx_lock(&kept_lock);
	strlcpy(kept_lines[kept_next % KEPT_LINES], line, sizeof(kept_lines[0]));
	kept_next++;
	lck_mtx_unlock(&kept_lock);
}

static int
say_line(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	char line[512];
	size_t length = req->newlen;

	if (req->newptr == USER_ADDR_NULL) {
		return 0;
	}
	if (length > sizeof(line) - 1) {
		length = sizeof(line) - 1;
	}
	if (SYSCTL_IN(req, line, length) != 0) {
		return EINVAL;
	}
	line[length] = 0;
	say("%s%s", line, length != 0 && line[length - 1] == '\n' ? "" : "\n");   /* HakiOS port: kept at a panic too */
	if (line[0] == '!') {                   /* kept, and said again every minute (mali_thread) */
		lck_mtx_lock(&kept_lock);
		strlcpy(kept_lines[kept_next % KEPT_LINES], line + 1, sizeof(kept_lines[0]));
		kept_next++;
		lck_mtx_unlock(&kept_lock);
	}
	return 0;
}
/* What holds the kernel's shared data addresses (IOSurfaces, GPU buffers, ramfs): one line, also said every minute. */
extern void hakios_data_range_text(char *out, size_t length);     /* osfmk/vm/vm_kern.c */
static int
data_range_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	char text[256];

	hakios_data_range_text(text, sizeof(text));
	return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, data_range, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0,
    data_range_sysctl, "A", "the kernel's shared data addresses: in use, the largest hole, the tags that hold the most");

/* B1L-0486: the id of the surface the panel still shows after a flip that did not wait, 0 once it took the new one
 * (B2LFramebuffer.cpp); the Metal driver reads it before drawing into a display surface */
static uint32_t b2l_fb_zc_busy(void) { return 0; }    /* HakiOS port: no zero-copy scan-out flip yet */
static int
b2l_zc_busy_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	uint32_t v = b2l_fb_zc_busy();
	return SYSCTL_OUT(req, &v, sizeof(v));
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, zc_busy, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, NULL, 0,
    b2l_zc_busy_sysctl, "IU", "B1L-0486: surface still on the panel, 0 when none");
SYSCTL_PROC(_kern_hakios, OID_AUTO, say, CTLTYPE_STRING | CTLFLAG_WR | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, NULL, 0,
    say_line, "A", "");

static uint32_t gl_said, gl_middle;
/*
 * sysctl kern.hakios.bind_cpu=N: the calling thread runs on logical processor N from now on (-1: on any). The
 * scheduler of this kernel does not tell big cores from small ones, and on the X6826B CoreAnimation's render thread
 * spent 14 to 18 ms a frame wherever it happened to be (the original's run 147, 26 October). The Metal driver puts
 * that thread and its own worker on the big cores.
 */
extern void *cpu_to_processor(int cpu);
extern void *thread_bind(void *processor);
extern int thread_block(void *continuation);
extern unsigned int real_ncpus;

static int
bind_cpu(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	int cpu = -1, error;

	error = SYSCTL_IN(req, &cpu, sizeof(cpu));
	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if (cpu >= (int)real_ncpus) {
		return EINVAL;
	}
	(void)thread_bind(cpu < 0 ? NULL : cpu_to_processor(cpu));
	(void)thread_block(NULL);             /* over to it now */
	return 0;
}
/*
 * B1L-0077: sysctl kern.hakios.pac_watch. Writing 1 makes the calling thread the one whose PAC traps the arm64e
 * emulation counts (by kind, and by PC for the first 64 distinct PCs), from zero; writing 0 stops. Reading returns
 * 138 words: 9 kinds (b2l_arm64e_compat.c), 64 PCs, 64 counts, and the traps that found no PC slot.
 */
/* HakiOS port: no PAC trap counters in this kernel */
static void b2l_arm64e_watch(__unused void *thread) {}
static void b2l_arm64e_watch_read(uint64_t *out) { bzero(out, 138 * sizeof(uint64_t)); }
static int
pac_watch(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	uint64_t words[138];
	int on = 0, error;

	if (req->oldptr != USER_ADDR_NULL) {
		b2l_arm64e_watch_read(words);
		error = SYSCTL_OUT(req, words, sizeof(words));
		if (error != 0) {
			return error;
		}
	} else if (req->newptr == USER_ADDR_NULL) {
		return SYSCTL_OUT(req, NULL, sizeof(words));
	}
	if (req->newptr != USER_ADDR_NULL) {
		error = SYSCTL_IN(req, &on, sizeof(on));
		if (error != 0) {
			return error;
		}
		b2l_arm64e_watch(on ? (void *)current_thread() : NULL);
	}
	return 0;
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, pac_watch, CTLTYPE_OPAQUE | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, NULL, 0,
    pac_watch, "S", "B2L: PAC traps of one thread");

SYSCTL_PROC(_kern_hakios, OID_AUTO, bind_cpu, CTLTYPE_INT | CTLFLAG_WR | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, NULL, 0,
    bind_cpu, "I", "bind the calling thread to a logical processor");

SYSCTL_UINT(_kern_hakios, OID_AUTO, mali_gl, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, &gl_said, 0, "");
SYSCTL_UINT(_kern_hakios, OID_AUTO, mali_gl_middle, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, &gl_middle, 0, "");
SYSCTL_UINT(_kern_hakios, OID_AUTO, mali_id, CTLFLAG_RD | CTLFLAG_LOCKED, &gpu_id, 0, "GPU_ID");

static inline uint32_t
rd(vm_offset_t base, uint32_t at)
{
	if (base == 0) {
		return 0;               /* B2L: CMU_G3D is never mapped here */
	}
	return *(volatile uint32_t *)(base + at);
}

static inline void
wr(vm_offset_t base, uint32_t at, uint32_t value)
{
	if (base == 0) {
		return;
	}
	*(volatile uint32_t *)(base + at) = value;
	__asm__ volatile ("dsb sy");
}

/* Until (register & mask) == want, for at most `us` microseconds by the clock (delay() may sleep far longer than asked). */
static bool
wait_for(vm_offset_t base, uint32_t at, uint32_t mask, uint32_t want, uint32_t us)
{
	uint64_t deadline;

	nanoseconds_to_absolutetime((uint64_t)us * NSEC_PER_USEC, &deadline);
	deadline += mach_absolute_time();
	while ((rd(base, at) & mask) != want) {
		if (mach_absolute_time() >= deadline) {
			return (rd(base, at) & mask) == want;
		}
	}
	return true;
}

/* `us` microseconds, by the clock */
static void
pause_us(uint32_t us)
{
	uint64_t deadline;

	nanoseconds_to_absolutetime((uint64_t)us * NSEC_PER_USEC, &deadline);
	deadline += mach_absolute_time();
	while (mach_absolute_time() < deadline) {
	}
}

/* ---- the GPU's registers (Linux drivers/gpu/drm/panfrost/panfrost_regs.h) ---- */

#define GPU_ID              0x000
#define GPU_L2_FEATURES     0x004
#define GPU_CORE_FEATURES   0x008
#define GPU_TILER_FEATURES  0x00c
#define GPU_MEM_FEATURES    0x010
#define GPU_MMU_FEATURES    0x014       /* [7:0] bits of GPU address, [15:8] bits of physical address */
#define GPU_AS_PRESENT      0x018
#define GPU_JS_PRESENT      0x01c
#define GPU_INT_RAWSTAT     0x020
#define GPU_INT_CLEAR       0x024
#define GPU_INT_MASK        0x028
#define GPU_CMD             0x030
#define THREAD_MAX_THREADS  0x0a0
#define SHADER_PRESENT      0x100
#define SHADER_PRESENT_HI   0x104
#define TILER_PRESENT       0x110
#define L2_PRESENT          0x120
#define GPU_STATUS          0x034
#define SHADER_READY        0x140
#define TILER_READY         0x150
#define L2_READY            0x160
#define SHADER_PWRON        0x180
#define TILER_PWRON         0x190
#define L2_PWRON            0x1a0
#define COHERENCY_FEATURES  0x300
#define COHERENCY_ENABLE    0x304
#define COHERENCY_NONE      31u
#define THREAD_TLS_ALLOC    0x310
#define IRQ_RESET_COMPLETED (1u << 8)
#define GPU_CMD_SOFT_RESET  1u
#define GPU_CMD_HARD_RESET  2u
#define GPU_CMD_CYCLE_COUNT_START 5u   /* B1L-0503: the GPU's own clock counter, to measure its clock */
#define CYCLE_COUNT_LO      0x090
#define CYCLE_COUNT_HI      0x094
#define GPU_JM_CONFIG       0xf00
#define GPU_SHADER_CONFIG   0xf04
#define GPU_TILER_CONFIG    0xf08
#define GPU_L2_MMU_CONFIG   0xf0c
#define L2_MMU_LIMIT_EXTERNAL (0xfu << 24)    /* outstanding external reads [25:24], writes [27:26]: 0, no limit */
#define RESET_WAIT_US       100000
#define CORES_WAIT_US       50000

#define JOB_INT_RAWSTAT     0x1000
#define JOB_INT_CLEAR       0x1004
#define JOB_INT_MASK        0x1008
#define JOB_INT_JS_STATE    0x1010      /* as the last JOB_INT_CLEAR found the slots: bit n runs, bit n + 16 has a next */
#define JS1                 0x1880      /* job slot 1, where compute-like jobs go */
#define JS_HEAD_LO          0x00
#define JS_TAIL_LO          0x08
#define JS_STATUS           0x24
#define JS_HEAD_NEXT_LO     0x40
#define JS_HEAD_NEXT_HI     0x44
#define JS_AFFINITY_NEXT_LO 0x50
#define JS_AFFINITY_NEXT_HI 0x54
#define JS_CONFIG_NEXT      0x58
#define JS_COMMAND_NEXT     0x60
#define JS_CONFIG_START     (3u << 8)
#define JS_CONFIG_END       (3u << 12)
#define JS_CONFIG           (JS_CONFIG_START | JS_CONFIG_END | (8u << 16))  /* AS 0, caches flushed both ends */

#define AS0                 0x2400
#define AS_TRANSTAB_LO      0x00
#define AS_TRANSTAB_HI      0x04
#define AS_MEMATTR_LO       0x08
#define AS_MEMATTR_HI       0x0c
#define AS_COMMAND          0x18
#define AS_FAULTSTATUS      0x1c
#define AS_STATUS           0x28
#define AS_ACTIVE           1u
#define AS_WAIT_US          50000
#define AS_TRANSCFG_LO      0x30
#define AS_TRANSCFG_HI      0x34

/*
 * A reset as Linux panfrost makes one (panfrost_gpu_soft_reset(), panfrost_gpu_init_quirks()): interrupts masked, the
 * reset's own interrupt cleared, a soft reset, and a hard one (GPU_CMD = 2) when that does not finish; everything
 * cleared. Then what a reset clears put back: COHERENCY_ENABLE, which says the GPU is to expect no coherency from the
 * rest of the chip (the original left it as the reset made it), and the one setting panfrost makes on a G72 after a
 * reset: L2_MMU_CONFIG's limits on outstanding external reads and writes cleared (the G72 has the two-bit fields).
 * False if no reset finished.
 */
static bool
gpu_reset(void)
{
	wr(mali, GPU_INT_MASK, 0);
	wr(mali, GPU_INT_CLEAR, IRQ_RESET_COMPLETED);
	wr(mali, GPU_CMD, GPU_CMD_SOFT_RESET);
	if (!wait_for(mali, GPU_INT_RAWSTAT, IRQ_RESET_COMPLETED, IRQ_RESET_COMPLETED, RESET_WAIT_US)) {
		say("mali: the soft reset did not finish (GPU_INT_RAWSTAT %#x): a hard reset\n", rd(mali, GPU_INT_RAWSTAT));
		wr(mali, GPU_CMD, GPU_CMD_HARD_RESET);
		if (!wait_for(mali, GPU_INT_RAWSTAT, IRQ_RESET_COMPLETED, IRQ_RESET_COMPLETED, RESET_WAIT_US)) {
			return false;
		}
	}
	wr(mali, GPU_INT_CLEAR, 0xffffffffu);
	wr(mali, COHERENCY_ENABLE, COHERENCY_NONE);
	if ((gpu_id >> 16) == 0x7211) {
		/*
		 * B1L-0037, the Mali-G76 (tNOx) as Samsung's kbase r26p0 sets it after a reset (backend/gpu/
		 * mali_kbase_pm_driver.c, mali_kbase_l2_mmu_config.c) and Linux panfrost_gpu_init_quirks(): its three-bit
		 * outstanding read/write limits (bits 12-14, 15-17) at 0 and nothing else of L2_MMU_CONFIG touched; the
		 * IDVS group size 0xf (JM_CONFIG bits 16+, BASE_HW_FEATURE_IDVS_GROUP_SIZE); SC_TLS_HASH_ENABLE (bit 17 of
		 * SHADER_CONFIG, BASE_HW_FEATURE_TLS_HASHING).
		 */
		wr(mali, GPU_L2_MMU_CONFIG, rd(mali, GPU_L2_MMU_CONFIG) & ~(0x3fu << 12));
		wr(mali, GPU_JM_CONFIG, rd(mali, GPU_JM_CONFIG) | (0xfu << 16));
		wr(mali, GPU_SHADER_CONFIG, rd(mali, GPU_SHADER_CONFIG) | (1u << 17));
	} else {
		wr(mali, GPU_L2_MMU_CONFIG, rd(mali, GPU_L2_MMU_CONFIG) & ~L2_MMU_LIMIT_EXTERNAL);
	}
	return true;
}

/*
 * The cores, as panfrost powers them (panfrost_gpu_power_on()): the L2 and waited for, then the shader cores, then the
 * tiler. False, and which did not come, if one did not.
 */
static bool
gpu_cores_on(const char **which)
{
	uint32_t tiler = rd(mali, TILER_PRESENT);

	wr(mali, L2_PWRON, l2_mask);
	if (!wait_for(mali, L2_READY, l2_mask, l2_mask, CORES_WAIT_US)) {
		*which = "the L2";
		return false;
	}
	wr(mali, SHADER_PWRON, shader_mask);
	if (!wait_for(mali, SHADER_READY, shader_mask, shader_mask, CORES_WAIT_US)) {
		*which = "the shader cores";
		return false;
	}
	wr(mali, TILER_PWRON, tiler);
	if (!wait_for(mali, TILER_READY, tiler, tiler, CORES_WAIT_US)) {
		*which = "the tiler";
		return false;
	}
	return true;
}

/* ---- one job ---- */

/*
 * The smallest job there is, in a page of the kernel's own: a job header saying "write value", and its payload --
 * where, what kind of value (a 32-bit immediate), and the value -- the "where" being the same page 0x800 further on.
 * `gpu` is the address the GPU knows the page by: its physical address in identity mode, or wherever the page tables
 * put it. The processor's caches are cleaned either side, since the GPU here does not look into them.
 */
static bool
run_write_job(vm_offset_t page, uint64_t gpu, const char *what)
{
	volatile uint32_t *job = (volatile uint32_t *)page, *target = (volatile uint32_t *)(page + 0x800);
	bool ok;

	bzero((void *)page, PAGE_SIZE);
	job[4] = (2u << 1) | 1u | (1u << 16);   /* write value; 64-bit pointers; job index 1 */
	job[8] = (uint32_t)(gpu + 0x800);
	job[9] = (uint32_t)((gpu + 0x800) >> 32);
	job[10] = 6;                            /* a 32-bit immediate */
	job[12] = 0xc0ffee01u;
	FlushPoC_DcacheRegion(page, PAGE_SIZE);

	wr(mali, JOB_INT_MASK, 0);
	wr(mali, JOB_INT_CLEAR, 0xffffffffu);
	wr(mali, JS1 + JS_HEAD_NEXT_LO, (uint32_t)gpu);
	wr(mali, JS1 + JS_HEAD_NEXT_HI, (uint32_t)(gpu >> 32));
	wr(mali, JS1 + JS_AFFINITY_NEXT_LO, shader_mask);
	wr(mali, JS1 + JS_AFFINITY_NEXT_HI, 0);
	wr(mali, JS1 + JS_CONFIG_NEXT, JS_CONFIG);
	wr(mali, JS1 + JS_COMMAND_NEXT, 1);     /* start */
	(void)wait_for(mali, JOB_INT_RAWSTAT, (1u << 1) | (1u << 17), 1u << 1, 100000);

	FlushPoC_DcacheRegion(page, PAGE_SIZE);
	ok = *target == 0xc0ffee01u;
	say("mali: %u: %s: interrupts %#x, slot status %#x, MMU fault %#x, job status %#x, the word %#x%s\n", step, what,
	    rd(mali, JOB_INT_RAWSTAT), rd(mali, JS1 + JS_STATUS), rd(mali, AS0 + AS_FAULTSTATUS), job[0], *target,
	    ok ? " -- the GPU ran it" : " -- NOT WRITTEN");
	wr(mali, JOB_INT_CLEAR, 0xffffffffu);
	return ok;
}

static void
as0_update(uint64_t transtab, uint32_t transcfg)
{
	(void)wait_for(mali, AS0 + AS_STATUS, AS_ACTIVE, 0, AS_WAIT_US);   /* no command while one runs (panfrost) */
	wr(mali, AS0 + AS_TRANSTAB_LO, (uint32_t)transtab);
	wr(mali, AS0 + AS_TRANSTAB_HI, (uint32_t)(transtab >> 32));
	wr(mali, AS0 + AS_TRANSCFG_LO, transcfg);
	wr(mali, AS0 + AS_TRANSCFG_HI, 0);
	wr(mali, AS0 + AS_MEMATTR_LO, 0x88888888u);     /* every attribute: write-back, the GPU's own caches */
	wr(mali, AS0 + AS_MEMATTR_HI, 0x88888888u);
	wr(mali, AS0 + AS_COMMAND, 1);                  /* update */
	(void)wait_for(mali, AS0 + AS_STATUS, AS_ACTIVE, 0, AS_WAIT_US);
}

/* ---- the GPU's own page tables ---- */

/*
 * The format Linux's panfrost gives a Bifrost GPU: ordinary AArch64 stage-1 tables with 4 KB pages (AS_TRANSCFG mode
 * 6). They translate 35 bits of address (the G52's MMU_FEATURES were 0x2823; step 4 checks the G72 has at least as
 * many), which makes three levels: the top table (pt_top) is indexed by bits 34..30, then 29..21, then 20..12. A page's
 * entry is its address, the access flag, inner shareable, readable and writable (AP 01), memory attribute 0, and the
 * low bits 11 ("page").
 *
 * Where the GPU's walk starts. On the G52 the GPU itself had 35 bits of address, AS_TRANSCFG's INA_BITS [10:6] said 55 -
 * 35 = 20, and the walk began at pt_top. A G72 is expected to have 48 (the G71's and G72's MMU_FEATURES read 0x2830
 * elsewhere), and on it both of Linux's drivers walk four levels from level 0: Samsung's kbase always (its tables start
 * at MIDGARD_MMU_TOPLEVEL 0, INA_BITS left 0), panfrost with INA_BITS = 55 - 48. Neither has the GPU start at level 1 on
 * a GPU of 48 bits, so nothing says that a G72 honours INA_BITS = 20 that way. On a GPU of more than 39 bits, then, the
 * tables get the level 0 that both drivers give it: one more page (pt_root), its entry 0 pointing at pt_top (every GPU
 * address here is below 2^35, so its other 511 stay empty), AS_TRANSTAB at it, and INA_BITS = 55 - the GPU's bits, as
 * panfrost writes. pt_transtab is what AS_TRANSTAB holds, either way.
 */
#define PTE_TABLE           3ull
#define PTE_PAGE            3ull
#define PTE_AF              (1ull << 10)
#define PTE_SH_INNER        (3ull << 8)
#define PTE_AP_RW           (1ull << 6)
#define PTE_ADDRESS         0x0000fffffffff000ull
#define GPU_VA_BITS         35u
#define GPU_PA_BITS_NEEDED  36u         /* the S9's memory: 0x80000000-0xFFFFFFFF and 0x880000000-0x8FFFFFFFF */
#define TRANSCFG_AARCH64    6u                          /* [3:0]: AArch64 tables, 4 KB pages (2 is identity) */
#define TRANSCFG_INA(bits)  ((55u - (bits)) << 6)       /* [10:6]: 55 - the bits of input address */
#define TRANSCFG_WALK_WB    ((2u << 24) | (1u << 30))   /* the walk's reads write-back, read-allocate (kbase's) */
#define TRANSCFG_WALK_NC    (1u << 24)                  /* ... not cached */
#define PT_FOUR_LEVELS_BITS 40u                         /* from here on, a GPU's walk is given level 0 as well */
/*
 * Boot-arg mali_fastmap (1 unless =0): the GPU walks its tables without caching them, so an entry the processor has
 * written (and cleaned to memory) is what the next walk reads -- and a buffer newly entered needs no command to the MMU
 * at all, an empty entry being one no TLB keeps. Each new buffer used to be an UPDATE of address space 0 and a wait for
 * it: 2.4 ms a buffer, 320 buffers every five seconds in the window server (the original's run 139, 26 October). Taking
 * a buffer out still updates.
 */
static int mali_fastmap = 1;

static uint64_t *pt_top, *pt_root;      /* pt_root: level 0, on a GPU of more than 39 bits (above) */
static uint64_t pt_top_phys, pt_root_phys, pt_transtab;
static uint32_t pt_gpu_bits = GPU_VA_BITS;  /* the GPU's own, from step 4 (48 at most is used) */

static inline bool
pt_four_levels(void)
{
	return pt_gpu_bits >= PT_FOUR_LEVELS_BITS;
}

/* AS_TRANSCFG for the tables: AArch64, 4 KB pages, the input bits the walk starts from, how it reads */
static inline uint32_t
pt_transcfg(void)
{
	return TRANSCFG_AARCH64 | TRANSCFG_INA(pt_four_levels() ? pt_gpu_bits : GPU_VA_BITS) |
	       (mali_fastmap ? TRANSCFG_WALK_NC : TRANSCFG_WALK_WB);
}
static uint32_t pt_refused;             /* addresses not taken into, or not followed through, the tables */

/*
 * The kernel's address of the table an entry points to; NULL for an empty entry, and for one whose address is not
 * memory the kernel manages (said, the first few times). The check comes before phystokv(), which panics on an address
 * outside the kernel's memory, and before the cache is cleaned over the table's entries: PixOS, on another phone,
 * panicked cleaning the cache over an address it had not checked. The tables are all the kernel's own pages, so this
 * should never refuse; if it does, an entry has been overwritten.
 */
static uint64_t *
table_of(uint64_t entry)
{
	uint64_t phys = entry & PTE_ADDRESS;

	if (!(entry & 1)) {
		return NULL;
	}
	if (phys == 0 || !pmap_valid_address(phys)) {
		if (pt_refused++ < 4) {
			printf("mali: a table entry %#llx points outside the kernel's memory: not followed\n", entry);
		}
		return NULL;
	}
	return (uint64_t *)phystokv(phys);
}

static uint64_t *
pt_page(uint64_t *phys)
{
	vm_offset_t page = 0;

	if (kmem_alloc(kernel_map, &page, PAGE_SIZE, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		return NULL;
	}
	*phys = kvtophys(page);
	if (*phys == 0 || !pmap_valid_address(*phys)) {
		kmem_free(kernel_map, page, PAGE_SIZE);
		return NULL;
	}
	FlushPoC_DcacheRegion(page, PAGE_SIZE);  /* its zeroes in memory, where the GPU's walk reads them */
	return (uint64_t *)page;
}

/* The table below `entry`, made if there is none yet. */
static uint64_t *
pt_below(uint64_t *entry)
{
	uint64_t phys;
	uint64_t *table;

	if (*entry & 1) {
		return table_of(*entry);
	}
	table = pt_page(&phys);
	if (table == NULL) {
		return NULL;
	}
	*entry = phys | PTE_TABLE;
	FlushPoC_DcacheRegion((vm_offset_t)entry, sizeof(*entry));
	return table;
}

/* One 4 KB page of physical memory, already checked, at GPU address `gpu` (with the lock held, or before anyone else runs). */
static bool
enter_page(uint64_t gpu, uint64_t phys)
{
	uint64_t *middle, *bottom, *entry;

	if (gpu >= (1ull << GPU_VA_BITS)) {
		return false;
	}
	if (pt_top == NULL && (pt_top = pt_page(&pt_top_phys)) == NULL) {
		return false;
	}
	if (pt_four_levels() && pt_root == NULL) {
		/* level 0 above it: entry 0 covers GPU addresses 0 to 2^39, and every one here is below 2^35 */
		if ((pt_root = pt_page(&pt_root_phys)) == NULL) {
			return false;
		}
		pt_root[0] = pt_top_phys | PTE_TABLE;
		FlushPoC_DcacheRegion((vm_offset_t)pt_root, sizeof(pt_root[0]));
	}
	pt_transtab = pt_root != NULL ? pt_root_phys : pt_top_phys;
	if ((middle = pt_below(&pt_top[(gpu >> 30) & 31])) == NULL || (bottom = pt_below(&middle[(gpu >> 21) & 511])) == NULL) {
		return false;
	}
	entry = &bottom[(gpu >> 12) & 511];
	*entry = (phys & PTE_ADDRESS) | PTE_AF | PTE_SH_INNER | PTE_AP_RW | PTE_PAGE;
	FlushPoC_DcacheRegion((vm_offset_t)entry, sizeof(*entry));
	return true;
}

/* The same for a program's memory: only what a program may be given. */
static bool
map_page(uint64_t gpu, uint64_t phys)
{
	if (phys == 0 || (!pmap_valid_address(phys) && !hakios_scanout_carved(phys) && !hakios_mfc_carved(phys))) {
		/*
		 * the GPU is given memory the kernel manages, and nothing else (a register block, memory of the firmware's) --
		 * but for the scan-out pool of the DPU driver (fb_zc: the display surfaces the window server draws into)
		 */
		if (pt_refused++ < 4) {
			printf("mali: physical address %#llx is not memory the kernel manages: not entered at %#llx\n", phys, gpu);
		}
		return false;
	}
	return enter_page(gpu, phys);
}

/* The entries of `size` bytes from GPU address `gpu` emptied, as far as there are tables (with the lock held). */
static void
unmap_pages(uint64_t gpu, uint64_t size)
{
	if (pt_top == NULL) {
		return;
	}
	for (uint64_t at = gpu; at < gpu + size; at += 4096) {        /* the GPU's pages, not the kernel's 16 KB */
		uint64_t *table = table_of(pt_top[(at >> 30) & 31]), *entry;

		if (table == NULL) {
			continue;
		}
		table = table_of(table[(at >> 21) & 511]);
		if (table == NULL) {
			continue;
		}
		entry = &table[(at >> 12) & 511];
		*entry = 0;
		FlushPoC_DcacheRegion((vm_offset_t)entry, sizeof(*entry));
	}
}

/* ---- the Exynos 9810's side: the supply, the clock, power, the TrustZone protection controller ---- */

/* PLL_G3D as it is, said; its PLL_CON0 back. */
static uint32_t
pll_say(const char *when)
{
	uint32_t con0 = rd(cmu_g3d, PLL_CON0);
	uint32_t m = (con0 >> 16) & 0x3ff, p = (con0 >> 8) & 0x3f, s = con0 & 7;
	uint32_t khz = p != 0 ? (uint32_t)(PLL_FIN_KHZ * m / ((uint64_t)p << s)) : 0;

	say("mali: %u: PLL_G3D %s: PLL_CON0 %#x: M %u, P %u, S %u, %u.%03u MHz from 26 MHz; %s, %s; the G3D on %s%s; "
	    "PLL_CON2 %#x\n", step, when, con0, m, p, s, khz / 1000, khz % 1000, (con0 & PLL_ENABLE) ? "enabled" :
	    "not enabled", (con0 & PLL_STABLE) ? "stable" : "NOT STABLE", (con0 & MUX_SEL) ? "the PLL" : "the oscillator",
	    (con0 & MUX_BUSY) ? " (the mux still moving)" : "", rd(cmu_g3d, PLL_CON2));
	return con0;
}

static bool
pll_is(const struct g3d_rate *r)
{
	uint32_t con0 = rd(cmu_g3d, PLL_CON0);

	return ((con0 >> 16) & 0x3ff) == r->m && ((con0 >> 8) & 0x3f) == r->p && (con0 & 7) == r->s &&
	       (con0 & (PLL_ENABLE | PLL_STABLE | MUX_SEL)) == (PLL_ENABLE | PLL_STABLE | MUX_SEL);
}

/*
 * PLL_G3D to rate `r`, as the S9+ port switches it (s9p-g3d.c): PLL_CON2 = 0x30000003 (with S-Boot's 0x10000001 the PLL
 * never locks), the lock time; the G3D over to the oscillator and the mux waited for, as a step of its own; the PLL
 * stopped and its dividers cleared, then M/P/S, then ENABLE; STABLE waited for; the G3D back on the PLL and the mux
 * waited for. On a failure the PLL as it was found, on the oscillator if it does not lock again.
 */
static bool
pll_switch(const struct g3d_rate *r)
{
	uint32_t old_con0 = rd(cmu_g3d, PLL_CON0), old_locktime = rd(cmu_g3d, PLL_LOCKTIME), v;
	const char *failed;

	if (!pll_quiet) {
		say("mali: %u: PLL_G3D to %u MHz (M %u, P %u, S %u): PLL_CON2 = %#x, PLL_LOCKTIME = %u, the G3D on the "
		    "oscillator, the PLL relocked, the G3D back on it\n", step, r->mhz, r->m, r->p, r->s, PLL_CON2_LOCK,
		    r->p * PLL_LOCK_FACTOR);
	}
	wr(cmu_g3d, PLL_CON2, PLL_CON2_LOCK);
	wr(cmu_g3d, PLL_LOCKTIME, r->p * PLL_LOCK_FACTOR);
	wr(cmu_g3d, PLL_CON0, rd(cmu_g3d, PLL_CON0) & ~MUX_SEL);
	if (!wait_for(cmu_g3d, PLL_CON0, MUX_BUSY, 0, MUX_BUSY_US)) {
		failed = "the mux did not move to the oscillator";
		goto restore;
	}
	v = rd(cmu_g3d, PLL_CON0) & ~(PLL_ENABLE | PLL_PMS);
	wr(cmu_g3d, PLL_CON0, v);
	v |= r->m << 16 | r->p << 8 | r->s;
	wr(cmu_g3d, PLL_CON0, v);
	wr(cmu_g3d, PLL_CON0, v | PLL_ENABLE);
	if (!wait_for(cmu_g3d, PLL_CON0, PLL_STABLE, PLL_STABLE, PLL_STABLE_US)) {
		failed = "the PLL did not lock";
		goto restore;
	}
	wr(cmu_g3d, PLL_CON0, rd(cmu_g3d, PLL_CON0) | MUX_SEL);
	if (!wait_for(cmu_g3d, PLL_CON0, MUX_BUSY, 0, MUX_BUSY_US) || !pll_is(r)) {
		failed = "the mux did not move back to the PLL";
		goto restore;
	}
	if (!pll_quiet) {
		(void)pll_say("switched");
	}
	return true;

restore:
	(void)pll_say(failed);
	say("mali: %u: %s: PLL_G3D put back as it was found (PLL_CON0 %#x)\n", step, failed, old_con0);
	wr(cmu_g3d, PLL_CON0, rd(cmu_g3d, PLL_CON0) & ~MUX_SEL);
	if (wait_for(cmu_g3d, PLL_CON0, MUX_BUSY, 0, MUX_BUSY_US)) {
		wr(cmu_g3d, PLL_CON0, rd(cmu_g3d, PLL_CON0) & ~PLL_ENABLE);
		wr(cmu_g3d, PLL_LOCKTIME, old_locktime);
		wr(cmu_g3d, PLL_CON0, old_con0 & ~MUX_SEL);
		if (!(old_con0 & PLL_ENABLE) || wait_for(cmu_g3d, PLL_CON0, PLL_STABLE, PLL_STABLE, PLL_STABLE_US)) {
			wr(cmu_g3d, PLL_CON0, old_con0);
			(void)wait_for(cmu_g3d, PLL_CON0, MUX_BUSY, 0, MUX_BUSY_US);
		}
	}
	(void)pll_say("put back");
	return false;
}

/* The rail's voltage, said; its B6OUT in `out`. False if ACPM did not answer. */
static bool
rail_read(const char *when, uint8_t *out)
{
	uint8_t ctrl = 0, vsel = 0;
	int error = hakios_acpm_pmic_read(HAKIOS_ACPM_PMIC_PMIC, B6CTRL, &ctrl);

	if (error == 0) {
		error = hakios_acpm_pmic_read(HAKIOS_ACPM_PMIC_PMIC, B6OUT, &vsel);
	}
	if (error != 0) {
		say("mali: %u: ACPM: BUCK6 (vdd_g3d) %s: NOT READ, error %d\n", step, when, error);
		return false;
	}
	say("mali: %u: ACPM: BUCK6 (vdd_g3d) %s: B6CTRL %#x ([7:6] = %u: %s), B6OUT %#x = %u mV\n", step, when, ctrl,
	    (ctrl >> 6) & 3, (ctrl >> 6) == 3 ? "always on" : (ctrl >> 6) == 2 ? "the G3D power pin's" : (ctrl >> 6) == 1 ?
	    "on in standby" : "OFF", vsel, 300 + vsel * 25 / 4);
	*out = vsel;
	return true;
}

/*
 * B6OUT = `vsel`, and read back. The only PMIC register this driver writes, never above 950 mV: nothing else, ever.
 * Tried RAIL_TRIES times, 100 ms apart (the S9+ port found the APM not answering yet early in the boot).
 */
static bool
rail_set(uint8_t vsel)
{
	uint8_t now = 0;

	if (vsel > B6OUT_MOST) {
		return false;
	}
	for (int attempt = 1; attempt <= RAIL_TRIES; attempt++) {
		int error = hakios_acpm_pmic_write(HAKIOS_ACPM_PMIC_PMIC, B6OUT, vsel);

		if (error == 0) {
			error = hakios_acpm_pmic_read(HAKIOS_ACPM_PMIC_PMIC, B6OUT, &now);
		}
		if (error == 0 && now == vsel) {
			pause_us(RAIL_SETTLE_US);
			return true;
		}
		say("mali: %u: ACPM: B6OUT = %#x, attempt %d of %d: %s %#x\n", step, vsel, attempt, RAIL_TRIES,
		    error ? "error" : "it reads", error ? (unsigned)error : now);
		delay_for_interval(100, NSEC_PER_MSEC);
	}
	return false;
}

/* One SMC to EL3 (through Carbon at EL2): x0 back. */
static uint64_t
smc(uint64_t function, uint64_t first, uint64_t second, uint64_t third)
{
	register uint64_t x0 __asm__("x0") = function;
	register uint64_t x1 __asm__("x1") = first;
	register uint64_t x2 __asm__("x2") = second;
	register uint64_t x3 __asm__("x3") = third;

	__asm__ volatile ("smc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3) : :
            "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
	return x0;
}

/*
 * The domain off again (see the header's "power off"): a GPU that has answered is reset first, so that nothing of it is
 * running when the power goes. A domain that does not go off is switched on again with its protection restored, and
 * left on: it is not one the GPU can be read in, half off. The rail is put back as found once the domain is off.
 */
static void
g3d_off(void)
{
	uint64_t answer;

	if (gpu_answered) {
		say("mali: before the power goes: a reset\n");
		if (!gpu_reset()) {
			say("mali: the reset did not finish (GPU_INT_RAWSTAT %#x): the power goes anyway\n", rd(mali, GPU_INT_RAWSTAT));
		}
		gpu_answered = false;
	}
	if ((rd(pmu, PMU_G3D_STATUS) & G3D_ON) != G3D_ON) {
		/* (never on: its protection controller is in it, and EL3 is not to save it from a block without power) */
		say("mali: the G3D domain is not on (status %#x): no DTZPC save; its configuration [3:0] = 0\n",
		    rd(pmu, PMU_G3D_STATUS));
		wr(pmu, PMU_G3D_CONFIGURATION, rd(pmu, PMU_G3D_CONFIGURATION) & ~G3D_ON);
		(void)wait_for(pmu, PMU_G3D_STATUS, G3D_ON, 0, G3D_WAIT_US);
		goto clocks;
	}
	say("mali: switching the G3D domain off again, as it was found: first Samsung's low-power settings for it\n");
	for (unsigned i = 0; i < sizeof(g3d_lpm) / sizeof(g3d_lpm[0]); i++) {
		uint32_t was = rd(pmu, g3d_lpm[i].at);

		wr(pmu, g3d_lpm[i].at, (was & ~g3d_lpm[i].mask) | g3d_lpm[i].value);
		say("mali: PMU +%#x %s: %#x -> %#x\n", g3d_lpm[i].at, g3d_lpm[i].name, was, rd(pmu, g3d_lpm[i].at));
	}
	answer = smc(DTZPC_SMC, DTZPC_SAVE, DTZPC_G3D, 0);
	say("mali: SMC %#x (%u, %#x): the DTZPC save, returned %#llx\n", DTZPC_SMC, DTZPC_SAVE, DTZPC_G3D, answer);
	if ((uint32_t)answer != 0) {
		say("mali: the protection was not saved: the domain is left ON\n");
		powered_here = false;
		return;
	}
	wr(pmu, PMU_G3D_CONFIGURATION, rd(pmu, PMU_G3D_CONFIGURATION) & ~G3D_ON);
	if (!wait_for(pmu, PMU_G3D_STATUS, G3D_ON, 0, G3D_WAIT_US)) {
		say("mali: the domain did not go off: status %#x after %u ms; switching it on again\n", rd(pmu, PMU_G3D_STATUS),
		    G3D_WAIT_US / 1000);
		wr(pmu, PMU_G3D_CONFIGURATION, rd(pmu, PMU_G3D_CONFIGURATION) | G3D_ON);
		if (wait_for(pmu, PMU_G3D_STATUS, G3D_ON, G3D_ON, G3D_WAIT_US)) {
			answer = smc(DTZPC_SMC, DTZPC_RESTORE, DTZPC_G3D, 0);
			say("mali: on again; the DTZPC restore returned %#llx; the domain is left ON\n", answer);
		} else {
			say("mali: NOT ON AGAIN EITHER: status %#x; nothing of the G3D is to be touched\n", rd(pmu, PMU_G3D_STATUS));
		}
		powered_here = false;
		return;
	}
clocks:
	wr(cmu_g3d, MUX_G3D_USER, rd(cmu_g3d, MUX_G3D_USER) & ~MUX_SEL);
	wr(cmu_g3d, PLL_CON0, rd(cmu_g3d, PLL_CON0) & ~MUX_SEL);
	wr(cmu_g3d, PLL_CON2, PLL_CON2_OFF);
	say("mali: the G3D domain: configuration %#x, status %#x; CMU_G3D +0x100 %#x, PLL_CON0 %#x, PLL_CON2 %#x\n",
	    rd(pmu, PMU_G3D_CONFIGURATION), rd(pmu, PMU_G3D_STATUS), rd(cmu_g3d, MUX_G3D_USER), rd(cmu_g3d, PLL_CON0),
	    rd(cmu_g3d, PLL_CON2));
	if (rail_changed) {
		say("mali: BUCK6 back as it was found: B6OUT %#x (%u mV)\n", b6out_found, 300 + b6out_found * 25 / 4);
		if (b6out_found <= B6OUT_MOST && rail_set(b6out_found)) {
			rail_changed = false;
		} else {
			say("mali: B6OUT not put back (it reads otherwise, or ACPM did not answer)\n");
		}
	}
	powered_here = false;
}

/* ---- the steps ---- */

/* 1: what the boot has left, read only; not the GPU itself. */
static bool
step_look(void)
{
	uint32_t status;

	say("mali: 1: mapping the PMU (%#lx), CMU_G3D (%#lx) and the GPU (%#lx); nothing is written in this step\n", PMU_PHYS,
	    CMU_G3D_PHYS, MALI_PHYS);
	pmu = ml_io_map(PMU_PHYS, PMU_SIZE);
	cmu_g3d = 0;            /* B2L: the 9820's CMU_G3D is not mapped (no PLL work here) */
	mali = ml_io_map(MALI_PHYS, MALI_SIZE);
	if (pmu == 0 || mali == 0) {
		say("mali: 1: cannot map them\n");
		return false;
	}
	say("mali: 1: reading the PMU's G3D configuration (%#lx) and status (%#lx)\n", PMU_PHYS + PMU_G3D_CONFIGURATION,
	    PMU_PHYS + PMU_G3D_STATUS);
	status = rd(pmu, PMU_G3D_STATUS);
	say("mali: 1: G3D configuration %#x, status %#x: the domain is %s\n", rd(pmu, PMU_G3D_CONFIGURATION), status,
	    (status & G3D_ON) == G3D_ON ? "on" : (status & G3D_ON) == 0 ? "off" : "NEITHER ON NOR OFF");
	say("mali: 1: reading CMU_G3D (outside the domain: it answers with the domain off)\n");
	(void)pll_say("as found");
	say("mali: 1: CMU_G3D +0x100 %#x (the G3D on %s), MUX_CLK_G3D_BUSD %#x, DIV_CLK_G3D_BUSD %#x, DIV_CLK_G3D_BUSP %#x\n",
	    rd(cmu_g3d, MUX_G3D_USER), (rd(cmu_g3d, MUX_G3D_USER) & MUX_SEL) ? "CMU's clock" : "the oscillator",
	    rd(cmu_g3d, MUX_CLK_G3D_BUSD), rd(cmu_g3d, DIV_CLK_G3D_BUSD), rd(cmu_g3d, DIV_CLK_G3D_BUSP));
	say("mali: 1: the GPU's own registers are not read before step 2 has raised its supply (S-Boot's 260 MHz at 644 mV "
	    "hung the S9+'s SoC when its GPU was read and reset)\n");
	if (mali_acpm && (acpm_ok = hakios_acpm_init(say))) {
		b6out_known = rail_read("as found", &b6out_found);
	} else if (mali_acpm) {
		say("mali: 1: no ACPM: the rail cannot be raised, and step 2 will stop there\n");
	}
	return true;
}

/* 2: B2L: the boot's domain must be on; nothing is written. */
static bool
step_power(void)
{
	uint32_t status = rd(pmu, PMU_G3D_STATUS);

	if ((status & G3D_ON) != G3D_ON) {
		say("mali: 2: pd-embedded_g3d is off (status %#x): this port does not power it; not going on\n", status);
		return false;
	}
	say("mali: 2: pd-embedded_g3d on as S-Boot left it (status %#x); clock and rail as found (DVFS by ACPM later)\n", status);
	return true;
}

/* 3: after a power-on of ours, the G3D's TrustZone protection controller set up again by EL3, and the bus dividers. */
static bool
step_dtzpc(void)
{
	uint64_t answer;

	if (!powered_here) {
		say("mali: 3: the boot left the domain on: its protection and bus dividers stand (the S9+ port restores them only "
		    "after a power-on of its own); nothing done\n");
		return true;
	}
	say("mali: 3: about to make SMC %#x (%u, %#x, 0): the DTZPC restore, after the G3D's power-on; Carbon, at EL2, passes "
	    "it on to EL3\n", DTZPC_SMC, DTZPC_RESTORE, DTZPC_G3D);
	answer = smc(DTZPC_SMC, DTZPC_RESTORE, DTZPC_G3D, 0);
	say("mali: 3: SMC %#x returned %#llx\n", DTZPC_SMC, answer);
	if ((uint32_t)answer != 0) {
		say("mali: 3: not 0: %s; the GPU is not read (it would be an SError)\n", (uint32_t)answer == 0xffffffffu ?
		    "the call is not known to whoever answered it (SMCCC's NOT_SUPPORTED)" : "a refusal");
		return false;
	}
	say("mali: 3: the bus dividers: MUX_CLK_G3D_BUSD = 0, DIV_CLK_G3D_BUSD = 0 (the PLL's rate), DIV_CLK_G3D_BUSP = 3 (a "
	    "quarter of it); were %#x, %#x, %#x\n", rd(cmu_g3d, MUX_CLK_G3D_BUSD), rd(cmu_g3d, DIV_CLK_G3D_BUSD),
	    rd(cmu_g3d, DIV_CLK_G3D_BUSP));
	wr(cmu_g3d, MUX_CLK_G3D_BUSD, 0);
	wr(cmu_g3d, DIV_CLK_G3D_BUSD, 0);
	wr(cmu_g3d, DIV_CLK_G3D_BUSP, 3);
	if (!wait_for(cmu_g3d, DIV_CLK_G3D_BUSP, CLK_CON_BUSY, 0, MUX_BUSY_US)) {
		say("mali: 3: DIV_CLK_G3D_BUSP still busy: %#x\n", rd(cmu_g3d, DIV_CLK_G3D_BUSP));
		return false;
	}
	return true;
}

/* 4: which GPU, and what it has. */
static bool
step_gpu(void)
{
	uint32_t mmu, va_bits, pa_bits, shaders_hi, as_present, js_present, tiler;

	say("mali: 4: reading GPU_ID at %#lx, the first read of the GPU: should the run end here, the domain says on and the "
	    "GPU does not answer (its supply, its clock, or its protection)\n", MALI_PHYS);
	gpu_id = rd(mali, GPU_ID);
	say("mali: 4: GPU_ID %#x: architecture %u.%u revision %u, product %u, version r%up%u, status %u\n", gpu_id,
	    gpu_id >> 28, (gpu_id >> 24) & 0xf, (gpu_id >> 20) & 0xf, (gpu_id >> 16) & 0xf, (gpu_id >> 12) & 0xf,
	    (gpu_id >> 4) & 0xff, gpu_id & 0xf);
	if ((gpu_id >> 16) != MALI_G72) {
		if (((gpu_id >> 16) & 0xf00f) != 0x7001) {   /* B2L: Bifrost v7 */
			say("mali: 4: not a Mali-G72 (GPU_ID >> 16 should be %#x): nothing more is done with it\n", MALI_G72);
			return false;
		}
		say("mali: 4: a G72 of another revision than the %#x expected: going on\n", MALI_G72);
	}
	mmu = rd(mali, GPU_MMU_FEATURES);
	va_bits = mmu & 0xff;
	pa_bits = (mmu >> 8) & 0xff;
	say("mali: 4: MMU_FEATURES %#x: %u bits of GPU address, %u of physical (the page tables want %u and %u; the G52 "
	    "the driver was written for had 0x2823)\n", mmu, va_bits, pa_bits, GPU_VA_BITS, GPU_PA_BITS_NEEDED);
	if (va_bits < GPU_VA_BITS) {
		say("mali: 4: fewer than %u bits of GPU address: the page tables here start at bit 34; not going on\n", GPU_VA_BITS);
		return false;
	}
	if (pa_bits < GPU_PA_BITS_NEEDED) {
		say("mali: 4: fewer than %u bits of physical address, and this phone's memory reaches 0x8FFFFFFFF: not going on\n",
		    GPU_PA_BITS_NEEDED);
		return false;
	}
	pt_gpu_bits = va_bits > 48 ? 48 : va_bits;
	say("mali: 4: the GPU's tables will be walked %s; AS_TRANSCFG %#x\n", pt_four_levels() ?
	    "from level 0, four levels, as kbase and panfrost have a GPU of this many bits walk them" :
	    "from level 1, three levels, as on the G52", pt_transcfg());
	shader_mask = rd(mali, SHADER_PRESENT);
	shaders_hi = rd(mali, SHADER_PRESENT_HI);
	tiler = rd(mali, TILER_PRESENT);
	l2_mask = rd(mali, L2_PRESENT);
	as_present = rd(mali, GPU_AS_PRESENT);
	js_present = rd(mali, GPU_JS_PRESENT);
	say("mali: 4: shader cores %#x (%u of them; above bit 31 %#x), tiler %#x, L2 %#x; address spaces %#x, job slots %#x\n",
	    shader_mask, __builtin_popcount(shader_mask), shaders_hi, tiler, l2_mask, as_present, js_present);
	say("mali: 4: L2_FEATURES %#x, CORE_FEATURES %#x, TILER_FEATURES %#x, MEM_FEATURES %#x, THREAD_MAX_THREADS %u, "
	    "THREAD_TLS_ALLOC %u, COHERENCY_FEATURES %#x\n", rd(mali, GPU_L2_FEATURES), rd(mali, GPU_CORE_FEATURES),
	    rd(mali, GPU_TILER_FEATURES), rd(mali, GPU_MEM_FEATURES), rd(mali, THREAD_MAX_THREADS), rd(mali, THREAD_TLS_ALLOC),
	    rd(mali, COHERENCY_FEATURES));
	if (shader_mask == 0 || shaders_hi != 0) {
		say("mali: 4: shader cores %#x:%08x: the jobs are given 32 bits of affinity; not going on\n", shaders_hi, shader_mask);
		return false;
	}
	if (!(as_present & 1) || (js_present & 3) != 3 || tiler == 0 || l2_mask == 0) {
		say("mali: 4: no address space 0, job slots 0 and 1, tiler or L2: not going on\n");
		return false;
	}
	gpu_answered = true;
	return true;
}

/* 5: a reset, no coherency, and panfrost's setting after a reset. */
static bool
step_reset(void)
{
	say("mali: 5: JM_CONFIG %#x, SHADER_CONFIG %#x, TILER_CONFIG %#x, L2_MMU_CONFIG %#x before the reset\n",
	    rd(mali, GPU_JM_CONFIG), rd(mali, GPU_SHADER_CONFIG), rd(mali, GPU_TILER_CONFIG), rd(mali, GPU_L2_MMU_CONFIG));
	say("mali: 5: writing GPU_INT_MASK = 0, GPU_CMD = 1 (soft reset; 2, hard, if it does not finish), then "
	    "COHERENCY_ENABLE = %u (none) and L2_MMU_CONFIG &= ~%#x\n", COHERENCY_NONE, L2_MMU_LIMIT_EXTERNAL);
	if (!gpu_reset()) {
		say("mali: 5: GPU_ID %#x, but it did not finish a reset (GPU_INT_RAWSTAT %#x)\n", gpu_id, rd(mali, GPU_INT_RAWSTAT));
		return false;
	}
	say("mali: 5: reset; COHERENCY_ENABLE reads %#x, L2_MMU_CONFIG %#x, JM_CONFIG %#x, SHADER_CONFIG %#x\n",
	    rd(mali, COHERENCY_ENABLE), rd(mali, GPU_L2_MMU_CONFIG), rd(mali, GPU_JM_CONFIG), rd(mali, GPU_SHADER_CONFIG));
	return true;
}

/* 6: the cores. */
static bool
step_cores(void)
{
	uint32_t tiler = rd(mali, TILER_PRESENT);
	const char *which = NULL;

	say("mali: 6: writing L2_PWRON %#x, then SHADER_PWRON %#x, then TILER_PWRON %#x, each waited for\n", l2_mask,
	    shader_mask, tiler);
	if (!gpu_cores_on(&which)) {
		say("mali: 6: %s did not power up: L2 ready %#x, shaders %#x, tiler %#x\n", which, rd(mali, L2_READY),
		    rd(mali, SHADER_READY), rd(mali, TILER_READY));
		return false;
	}
	say("mali: 6: GPU_ID %#x (Mali-G72 r%up%u), %u shader cores %#x, tiler %#x, L2 %#x: all powered\n", gpu_id,
	    (gpu_id >> 12) & 0xf, (gpu_id >> 4) & 0xff, __builtin_popcount(shader_mask), shader_mask, tiler, l2_mask);
	return true;
}

/*
 * 7 and 8: two jobs, first in identity mode, which needs no tables and so says whether the job manager works at all;
 * then the same job at a GPU address the tables give the page, which says whether they do. Afterwards address space 0
 * stays on the tables, which is how anything that draws will need it, and the page's entry is taken out of them again.
 */
#define FIRST_JOB_GPU       0x00100000ull

static vm_offset_t job_page;

static bool
step_job_identity(void)
{
	if (kmem_alloc(kernel_map, &job_page, PAGE_SIZE, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		job_page = 0;
		say("mali: 7: no page for the first jobs\n");
		return false;
	}
	say("mali: 7: address space 0 in identity mode (AS_TRANSCFG 2); one job on slot 1 at %#llx\n", kvtophys(job_page));
	as0_update(0, 2);                       /* identity: a GPU address is the physical one */
	return run_write_job(job_page, kvtophys(job_page), "first job, identity mode");
}

static bool
step_job_tables(void)
{
	if (!map_page(FIRST_JOB_GPU, kvtophys(job_page))) {
		say("mali: 8: no memory for page tables\n");
		return false;
	}
	say("mali: 8: the page at GPU address %#llx in the GPU's tables (AS_TRANSTAB %#llx, %s levels, AS_TRANSCFG %#x), "
	    "address space 0 on them; the same job again\n", FIRST_JOB_GPU, pt_transtab, pt_four_levels() ? "four" : "three",
	    pt_transcfg());
	as0_update(pt_transtab, pt_transcfg());
	return run_write_job(job_page, FIRST_JOB_GPU, "second job, through the GPU's page tables");
}

static bool b2l_gic_spi(unsigned intid, bool on);
static uint32_t mali_irq;
#define MALI_JOB_INTID  320

/* 9: there for programs. */
static bool
step_serve(void)
{
	say("mali: 9: HakiosMali started: programs can draw with the GPU (Mesa's panfrost; drivers/gpu/hakios.mali.cpp)\n");
	reached = 9;                            /* (the user client asks hakios_mali_ready()) */
	{
		/* HakiOS port: boot-arg mali_irq=N (2 by default): asleep until the GPU's interrupt; 1 looks for 200 us first, which
		 * cost 8 % of a processor more at 3400 jobs a second and won no frame */
		uint32_t want = 2;

		(void)PE_parse_boot_argn("mali_irq", &want, sizeof(want));
		if (want >= 1 && want <= 2 && b2l_gic_spi(MALI_JOB_INTID, true)) {
			mali_irq = want;
		}
		say("mali: a job's end %s\n", mali_irq == 0 ? "polled" : "on the interrupt (GIC INTID 320)");
	}
	HakiosMaliStart();
	return true;
}

static const struct {
	const char *name;
	bool (*make)(void);
} steps[] = {
	{ "what the boot left, read only", step_look },
	{ "the supply, the clock, power", step_power },
	{ "after a power-on: the DTZPC restore, the bus dividers", step_dtzpc },
	{ "GPU_ID and what the GPU has", step_gpu },
	{ "a reset", step_reset },
	{ "the cores", step_cores },
	{ "a job in identity mode", step_job_identity },
	{ "a job through page tables", step_job_tables },
	{ "HakiosMali", step_serve },
};
#define STEPS ((uint32_t)(sizeof(steps) / sizeof(steps[0])))

/* ---- what the service that programs talk to uses (drivers/gpu/hakios.mali.cpp) ---- */

/*
 * Linux's panfrost interface, as far as Mesa's panfrost needs it to draw, is answered by the IOKit service HakiosMali;
 * this is its half in the hardware: parameters, GPU addresses, pages entered into and taken out of the tables, and
 * jobs. One address space (0) for everyone, and one job at a time -- simple, and enough to see Mesa draw; overlapping
 * jobs and per-client address spaces come after.
 */
#define MMU_INT_RAWSTAT     0x2000
#define MMU_INT_CLEAR       0x2004
static LCK_GRP_DECLARE(mali_lock_group, "hakios-mali");
static LCK_MTX_DECLARE(mali_lock, &mali_lock_group);
/*
 * Held while a job runs, and by what must not change the address space under one (an UPDATE when entries are taken
 * out); taken before mali_lock, never after. mali_lock itself is no longer held for the length of a job: making a
 * buffer had to wait for the job running to finish (2.5 ms a buffer, 26 October).
 */
static LCK_MTX_DECLARE(mali_job_lock, &mali_lock_group);
/* It taken and given back: the jobs the interrupt starts by itself (mali_direct) stop before the next one meanwhile. */
static void job_lock(void);
static void job_unlock(void);
static bool direct_irq(void);

/*
 * Until a job is done, without keeping a core busy: a moment of polling for the short ones, then asleep 200 us at a
 * time. The wait used to spin (delay(10) in a loop) for as long as the GPU worked -- a whole core of the four lost to
 * every frame's rendering.
 */
static int mali_wait_event;
static uint32_t mali_irq;               /* B1L-0385: kern.hakios.mali_irq, below */
static uint64_t ends_polling, ends_slept, irqs;   /* B1L-0385: for the `mali: GPU busy` line */
static uint64_t irq_at, irq_late;       /* a job's interrupt, and the time from it to the worker's run: in "busy" too */
extern wait_result_t assert_wait_deadline(event_t event, wait_interrupt_t interruptible, uint64_t deadline);
extern kern_return_t clear_wait(thread_t thread, wait_result_t result);
static uint32_t mali_nap_us = 50;       /* boot-arg mali_nap_us (10 to 1000) */
static LCK_MTX_DECLARE(mali_wait_lock, &mali_lock_group);

/* A job stands still at an address the tables do not have until the GPU is reset: seen here, it is over at once. */
static bool
mmu_faulted(void)
{
	return rd(mali, MMU_INT_RAWSTAT) != 0;
}

static bool
wait_job(uint32_t at, uint32_t mask, uint32_t want, uint32_t ms)
{
	uint64_t deadline;
	uint32_t irq = mali_irq;

	for (int i = 0; irq != 2 && i < 20; i++) {
		if ((rd(mali, at) & mask) == want) {
			ends_polling++;
			return true;
		}
		delay(10);
	}
	clock_interval_to_deadline(ms, NSEC_PER_MSEC, &deadline);
	while (mach_absolute_time() < deadline) {
		uint32_t ends = rd(mali, at) & mask;

		if (ends == want) {
			const uint64_t at_irq = __atomic_exchange_n(&irq_at, 0, __ATOMIC_ACQUIRE), now = mach_absolute_time();

			irq_late += at_irq != 0 && now > at_irq ? now - at_irq : 0;
			ends_slept++;
			return true;
		}
		if (ends != 0 || mmu_faulted()) {
			return false;           /* the slot's failure bit: over at once, no end will come */
		}
		uint64_t nap;

		if (irq != 0) {
			/* asleep until the job interrupt; 2 ms at most, so that a lost one costs that and not the job */
			clock_interval_to_deadline(2, NSEC_PER_MSEC, &nap);
			(void)assert_wait_deadline((event_t)&mali_wait_event, THREAD_UNINT, nap);
			if ((rd(mali, at) & mask) == want) {
				clear_wait(current_thread(), THREAD_AWAKENED);
				ends_slept++;
				return true;
			}
			(void)thread_block(NULL);     /* (declared above as bind_cpu has it) */
			continue;
		}
		clock_interval_to_deadline(mali_nap_us, NSEC_PER_USEC, &nap);
		lck_mtx_lock(&mali_wait_lock);
		(void)lck_mtx_sleep_deadline(&mali_wait_lock, LCK_SLEEP_DEFAULT, (event_t)&mali_wait_event, THREAD_UNINT, nap);
		lck_mtx_unlock(&mali_wait_lock);
	}
	return (rd(mali, at) & mask) == want;
}

/*
 * B1L-0385: kern.hakios.mali_irq (0 at boot): 0, a job's end is polled as above; 1, the same 200 us of polling, then
 * asleep until the GPU's job interrupt instead of naps; 2, asleep on the interrupt at once (no polling: a core less
 * spent). The interrupt: the S10's DTS (mali@18500000, "JOB" = SPI 0x120), GIC INTID 320, turned on in the GIC only
 * while this is set; sleh_irq calls b2l_mali_job_irq(). The header's SPI 282 is the S9+'s 9810, not this SoC.
 */
void b2l_mali_job_irq(void);
/* HakiOS port: the line attached through HakiOS's GIC code (osfmk/arm64/gic_v3_irq.c, a GIC-400 here), level-triggered */
extern kern_return_t gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *context, uint32_t intid), void *context);
extern void gic_v3_spi_detach(uint32_t intid);
static void
mali_job_line(__unused void *context, __unused uint32_t intid)
{
	b2l_mali_job_irq();
}
static bool
b2l_gic_spi(unsigned intid, bool on)
{
	if (!on) {
		gic_v3_spi_detach(intid);
		return true;
	}
	return gic_v3_spi_attach(intid, false, mali_job_line, NULL) == KERN_SUCCESS;
}
void
b2l_mali_job_irq(void)
{
	irqs++;
	if (direct_irq()) {
		return;
	}
	if (mali != 0) {
		wr(mali, JOB_INT_MASK, 0);      /* the line stays up until the job's bits are cleared: masked until the next job */
	}
	__atomic_store_n(&irq_at, mach_absolute_time(), __ATOMIC_RELEASE);
	wakeup((caddr_t)&mali_wait_event);
}

static int
sysctl_mali_irq SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	int want = (int)mali_irq, error = sysctl_handle_int(oidp, &want, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if (want < 0 || want > 2) {
		return EINVAL;
	}
	if (reached < 9 || mali == 0) {
		return ENODEV;
	}
	job_lock();           /* no job runs while the line changes */
	wr(mali, JOB_INT_MASK, 0);
	if (want == 0) {
		mali_irq = 0;
		(void)b2l_gic_spi(MALI_JOB_INTID, false);
	} else if (mali_irq == 0 && !b2l_gic_spi(MALI_JOB_INTID, true)) {
		error = EIO;
	} else {
		mali_irq = (uint32_t)want;
	}
	job_unlock();
	printf("mali: B1L-0385: mali_irq = %u: a job's end %s\n", mali_irq,
	    mali_irq == 0 ? "polled" : mali_irq == 1 ? "polled 200 us, then on the interrupt" : "on the interrupt");
	return error;
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, mali_irq, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, NULL, 0,
    sysctl_mali_irq, "I", "B1L-0385: a job's end: 0 polled, 1 polled then interrupt, 2 interrupt");

#define AS_LOCKADDR_LO      0x10
#define AS_LOCKADDR_HI      0x14
#define AS_COMMAND_LOCK     2
#define AS_COMMAND_FLUSH_PT 4
#define JS0                 0x1800      /* fragment jobs; everything else goes to slot 1 */
/* The GPU addresses programs' buffers get: 32 MB to 4 GB, given out and taken back (hakios.mali_va.h says why). */
static struct mali_va mali_va;          /* with mali_lock held */

/*
 * The last buffers handed GPU addresses, and whether they have been taken out of the tables since: a translation fault
 * is a job writing into a buffer already freed or past the end of one, and this says which. An address freed is given
 * out again, but not soon (above): the newest buffer at an address is the one asked about. With mali_lock held.
 */
#define MALI_RECENT 4096
static struct {
	uint64_t address, size;
	uint32_t freed, kind;                   /* kind: 0 not said, 1 a panfrost BO, 2 an IOSurface */
	uint32_t width, height, row_bytes, format, offset;
} mali_recent[MALI_RECENT];
static uint32_t mali_recent_next;

/* B1L-0126: every buffer taken out of the tables, longer than mali_recent remembers them (Mesa makes and frees many),
 * with when and after which queued job: a fault on an address of a buffer freed long ago is a stale descriptor, one
 * freed after the faulting job was queued is a buffer the job used without naming it. */
#define MALI_FREED 16384
static struct {
	uint64_t address, size, when, queued;
	uint32_t kind, width, height, format;
} mali_freed[MALI_FREED];
static uint32_t mali_freed_next;
static uint64_t mali_diag_queued;   /* mq.queued_seq, for this file's earlier half */
static uint64_t mali_diag_fault_seq;   /* the job that faulted, when known */

/* What a buffer just made is, for describe_address. */
void
hakios_mali_tag(uint64_t address, uint32_t kind, uint32_t width, uint32_t height, uint32_t row_bytes,
    uint32_t format, uint32_t offset)
{
	lck_mtx_lock(&mali_lock);
	for (int i = 0; i < MALI_RECENT; i++) {
		if (mali_recent[i].address == address && mali_recent[i].size != 0 && !mali_recent[i].freed) {
			mali_recent[i].kind = kind;
			mali_recent[i].width = width;
			mali_recent[i].height = height;
			mali_recent[i].row_bytes = row_bytes;
			mali_recent[i].format = format;
			mali_recent[i].offset = offset;
		}
	}
	lck_mtx_unlock(&mali_lock);
}

static void
say_kind(int i)
{
	if (mali_recent[i].kind == 2) {
		printf("mali:     an IOSurface %ux%u, %u bytes a row, format %#x, from byte %u\n", mali_recent[i].width,
		    mali_recent[i].height, mali_recent[i].row_bytes, mali_recent[i].format, mali_recent[i].offset);
	} else {
		printf("mali:     %s\n", mali_recent[i].kind == 1 ? "a panfrost BO" : "made by nothing that said");
	}
}

static void
describe_address(uint64_t address)
{
	int below = -1;

	/* newest first: an address given out again belongs to its last buffer */
	for (uint32_t n = 0; n < MALI_RECENT; n++) {
		int i = (int)((mali_recent_next - 1 - n) % MALI_RECENT);

		if (mali_recent[i].size == 0) {
			continue;
		}
		if (address >= mali_recent[i].address && address < mali_recent[i].address + mali_recent[i].size) {
			printf("mali:   the fault is %#llx into a buffer of %#llx bytes at %#llx, %s\n",
			    address - mali_recent[i].address, mali_recent[i].size, mali_recent[i].address,
			    mali_recent[i].freed ? "FREED already" : "still there (a page not entered?)");
			say_kind(i);
			return;
		}
		if (mali_recent[i].address <= address && (below < 0 || mali_recent[i].address > mali_recent[below].address ||
		    (mali_recent[i].address == mali_recent[below].address && !mali_recent[i].freed))) {
			below = i;
		}
	}
	if (below >= 0) {
		printf("mali:   the fault is %#llx past the end of a buffer of %#llx bytes at %#llx (%s)\n",
		    address - (mali_recent[below].address + mali_recent[below].size), mali_recent[below].size,
		    mali_recent[below].address, mali_recent[below].freed ? "freed" : "live");
		say_kind(below);
	} else {
		printf("mali:   the fault is in no buffer of the last %u\n", MALI_RECENT);
	}
	{   /* B1L-0126 */
		uint64_t now = mach_absolute_time(), ns = 0;
		bool found = false;
		for (uint32_t n = 0; n < MALI_FREED && n < mali_freed_next; n++) {
			uint32_t i = (mali_freed_next - 1 - n) % MALI_FREED;
			if (address >= mali_freed[i].address && address < mali_freed[i].address + mali_freed[i].size) {
				absolutetime_to_nanoseconds(now - mali_freed[i].when, &ns);
				printf("mali:   B1L-0126: in a buffer FREED %llu ms ago (%#llx bytes at %#llx, kind %u %ux%u fmt %#x), freed "
				    "with %llu jobs queued; now %llu queued, the faulting job %llu: %s\n", ns / 1000000ull,
				    mali_freed[i].size, mali_freed[i].address, mali_freed[i].kind, mali_freed[i].width,
				    mali_freed[i].height, mali_freed[i].format, mali_freed[i].queued, mali_diag_queued,
				    mali_diag_fault_seq, mali_diag_fault_seq != 0 && mali_freed[i].queued >= mali_diag_fault_seq ?
				    "freed AFTER the job was queued (a buffer it did not name)" :
				    "freed BEFORE the job was queued (a stale address in what the job was given)");
				found = true;
				break;
			}
		}
		if (!found) {
			printf("mali:   B1L-0126: the address is in none of the last %u buffers freed (%u freed so far): never "
			    "given out, or freed longer ago\n", MALI_FREED, mali_freed_next);
		}
	}
}

/* The last job that did not finish, to be repeated where the end of the log keeps it. */
static struct {
	uint32_t count, slot, raw, status, mmu, fault, fault_address;
	uint64_t chain, transtab, walk[3];      /* the tables the GPU had, and their entries for the fault's address */
} last_failure;

bool
hakios_mali_map(uint64_t gpu, uint64_t phys)
{
	bool done;

	lck_mtx_lock(&mali_lock);
	done = map_page(gpu, phys);
	lck_mtx_unlock(&mali_lock);
	return done;
}

/* The display's own frame buffers (`size` bytes in one piece from `phys`, outside the kernel's memory), for the kernel's
 * own jobs alone (HakiosMaliScale, BoardMali.cpp): never for a program's buffer. */
bool
hakios_mali_map_display(uint64_t gpu, uint64_t phys, uint64_t size)
{
	bool done = phys != 0 && (phys & 4095) == 0;

	lck_mtx_lock(&mali_lock);
	for (uint64_t at = 0; at < size && done; at += 4096) {
		done = enter_page(gpu + at, phys + at);
	}
	lck_mtx_unlock(&mali_lock);
	return done;
}

/* Fixed addresses (under 32 MB or over 4 GB: not mali_va's) emptied, and forgotten by the GPU's MMU. */
void
hakios_mali_unmap_fixed(uint64_t gpu, uint64_t size)
{
	job_lock();
	lck_mtx_lock(&mali_lock);
	unmap_pages(gpu, size);
	as0_update(pt_transtab, pt_transcfg());
	lck_mtx_unlock(&mali_lock);
	job_unlock();
}

bool
hakios_mali_ready(void)
{
	return reached >= STEPS;
}

/* Linux's DRM_PANFROST_PARAM_*, in its order, from the registers they come from. */
bool
hakios_mali_parameter(uint32_t which, uint64_t *value)
{
	static const uint16_t simple[] = {
		[5] = 0xe00,    /* STACK_PRESENT (none on Bifrost: reads 0) */
		[6] = 0x018, [7] = 0x01c, [8] = 0x004, [9] = 0x008, [10] = 0x00c, [11] = 0x010, [12] = 0x014,
		[13] = 0x0ac, [14] = 0x0a0, [15] = 0x0a4, [16] = 0x0a8, [17] = 0x300,
		[18] = 0x0b0, [19] = 0x0b4, [20] = 0x0b8, [21] = 0x0bc,
	};

	if (!hakios_mali_ready()) {
		return false;
	}
	switch (which) {
	case 0:
		*value = gpu_id >> 16;
		return true;
	case 1:
		*value = gpu_id & 0xffff;
		return true;
	case 2:
	case 3:
	case 4:
		*value = rd(mali, 0x100 + (which - 2) * 0x10) | ((uint64_t)rd(mali, 0x104 + (which - 2) * 0x10) << 32);
		return true;
	case 38:                                /* NR_CORE_GROUPS: as Linux panfrost counts them, one per L2 */
		*value = __builtin_popcount(l2_mask) != 0 ? (uint64_t)__builtin_popcount(l2_mask) : 1;
		return true;
	case 39:
		/*
		 * THREAD_TLS_ALLOC (0x310). Answered 0 on the G52, panfrost sized the stack of a spilling shader by
		 * THREAD_MAX_THREADS instead, and the GPU, which gives each core more stacks than that, wrote past the end of
		 * it (25 October: every write fault of the uber shaders, up to 0x15870 past a 0x60000 buffer). Never less than
		 * that fallback, whatever the register says.
		 */
		*value = rd(mali, THREAD_TLS_ALLOC);
		if (*value < rd(mali, THREAD_MAX_THREADS)) {
			*value = rd(mali, THREAD_MAX_THREADS);
		}
		{
			static int said;
			if (!said++) {
				printf("mali: THREAD_TLS_ALLOC %#x, THREAD_MAX_THREADS %#x, SHADER_PRESENT %#x\n", rd(mali, THREAD_TLS_ALLOC),
				    rd(mali, THREAD_MAX_THREADS), rd(mali, SHADER_PRESENT));
			}
		}
		return true;
	case 40:
		/*
		 * AFBC_FEATURES: 0. Mesa reads 0 as AFBC SUPPORTED, not as none (Mesa 25.0.7 pan_props.c,
		 * panfrost_query_afbc(): architecture 5 or later and the register 0), as Linux panfrost answers
		 * on a GPU without the register. So panfrost renders into AFBC textures here (a G72 has AFBC;
		 * seen under drm-shim as the G72, tools/mali-drmshim-check.sh: the triangle's render target is
		 * written AFBC). PAN_MESA_DEBUG=noafbc in a program's environment turns it off, for telling
		 * an AFBC fault from any other on the phone.
		 */
		*value = 0;
		return true;
	default:
		if (which >= 22 && which <= 37) {
			*value = rd(mali, 0x0c0 + (which - 22) * 4);
			return true;
		}
		if (which < sizeof(simple) / sizeof(simple[0]) && simple[which] != 0) {
			*value = rd(mali, simple[which]);
			return true;
		}
		return false;
	}
}

/*
 * `size` bytes of GPU addresses between 32 MB and 4 GB (hakios.mali_va.h). `executable`: a buffer the GPU may run code
 * from (Linux's flags without PANFROST_BO_NOEXEC), kept off 16 MB lines. 0: none left, or a size of nothing.
 */
uint64_t
hakios_mali_address(uint64_t size, bool executable)
{
	uint64_t address;

	lck_mtx_lock(&mali_lock);
	address = mali_va_alloc(&mali_va, size, executable);
	if (address != 0) {
		mali_recent[mali_recent_next % MALI_RECENT].address = address;
		mali_recent[mali_recent_next % MALI_RECENT].size = size;
		mali_recent[mali_recent_next % MALI_RECENT].freed = 0;
		mali_recent[mali_recent_next % MALI_RECENT].kind = 0;
		mali_recent_next++;
	}
	lck_mtx_unlock(&mali_lock);
	return address;
}

/* B1L-0126: a buffer's addresses, remembered as freed (for naming a later fault). With mali_lock held. */
static void
mali_note_freed(uint64_t gpu, uint64_t size)
{
	{
		uint32_t f = mali_freed_next % MALI_FREED;
		mali_freed[f].address = gpu;
		mali_freed[f].size = size;
		mali_freed[f].when = mach_absolute_time();
		mali_freed[f].queued = mali_diag_queued;
		mali_freed[f].kind = mali_freed[f].width = mali_freed[f].height = mali_freed[f].format = 0;
		for (int i = 0; i < MALI_RECENT; i++) {
			if (mali_recent[i].address == gpu && mali_recent[i].size != 0 && !mali_recent[i].freed) {
				mali_freed[f].kind = mali_recent[i].kind;
				mali_freed[f].width = mali_recent[i].width;
				mali_freed[f].height = mali_recent[i].height;
				mali_freed[f].format = mali_recent[i].format;
			}
		}
		mali_freed_next++;
	}
	for (int i = 0; i < MALI_RECENT; i++) {
		if (mali_recent[i].address == gpu && mali_recent[i].size != 0) {
			mali_recent[i].freed = 1;
		}
	}
}

void
hakios_mali_unmap(uint64_t gpu, uint64_t size)
{
	lck_mtx_lock(&mali_lock);
	mali_note_freed(gpu, size);
	unmap_pages(gpu, size);
	lck_mtx_unlock(&mali_lock);
	job_lock();                   /* an entry taken out: the TLB may hold it */
	lck_mtx_lock(&mali_lock);
	as0_update(pt_transtab, pt_transcfg());
	/* only now, with nothing of the buffer left in the tables or the MMU, are its addresses free to be given again */
	(void)mali_va_free(&mali_va, gpu, size);
	lck_mtx_unlock(&mali_lock);
	job_unlock();
}

/*
 * After entries change: the GPU's MMU forgets what it remembered of the tables. The address space is set up again from
 * the top -- an UPDATE drops everything the MMU had cached for it -- rather than a region locked and its tables
 * flushed: with the region flush a fragment job faulted on a page of a buffer whose entry was there, written and
 * pushed out to memory. Jobs are run one at a time and to their end, so the GPU is idle whenever this runs.
 */
void
hakios_mali_mapped(void)
{
	if (mali_fastmap) {
		return;         /* see TRANSCFG_WALK_NC */
	}
	job_lock();
	lck_mtx_lock(&mali_lock);
	as0_update(pt_transtab, pt_transcfg());
	lck_mtx_unlock(&mali_lock);
	job_unlock();
}

/* The entries of each level for GPU address `gpu`, as far as there are tables (with the lock held). */
static void
walk_tables(uint64_t gpu, uint64_t walk[3])
{
	uint64_t *table = pt_top;
	static const unsigned shift[3] = { 30, 21, 12 };

	walk[0] = walk[1] = walk[2] = 0;
	for (int level = 0; level < 3 && table != NULL; level++) {
		walk[level] = table[(gpu >> shift[level]) & (level == 0 ? 31 : 511)];
		table = level < 2 ? table_of(walk[level]) : NULL;
	}
}

/*
 * One job chain, from GPU address `chain`, run to its end before this returns: fragment jobs (`fragment`) on slot 0,
 * the rest on slot 1. 0 when it finished; otherwise the slot's status, a fault or 0xff for no answer within three seconds
 * -- and then the GPU is reset, so the next one finds it working. One still running after the first second is described
 * and given the other two: a slow job then says so by ending, a hung one by not.
 */
static uint32_t s10_g3d_khz, s10_g3d_changes;   /* what s10_thermal last asked for the G3D, and how often it changed */

/*
 * kern.hakios.mali_pair (boot-arg mali_pair), 0 by default: 1, a vertex and tiler chain whose pass's fragment chain comes
 * next in the queue leaves the GPU's caches as they are at its end, and that fragment chain at its start: both are the
 * GPU's own, nothing else reads between them (Arm's kbase: BASE_JD_REQ_SKIP_CACHE_END, _START).
 */
static uint32_t mali_pair;
SYSCTL_UINT(_kern_hakios, OID_AUTO, mali_pair, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &mali_pair, 0,
    "1: no cache flush between a pass's vertex and fragment chains");

/* A job that did not finish: described, and the GPU reset, so that the next one finds it working. Its status (0xff: no
 * answer). With mali_lock held and no other job on the GPU. */
static uint32_t
mali_recover(uint64_t chain, uint32_t slot)
{
	const uint32_t js = slot == 0 ? JS0 : JS1, raw = rd(mali, JOB_INT_RAWSTAT);
	const uint32_t status = (raw & (1u << (slot + 16))) ? rd(mali, js + JS_STATUS) : 0xff;
	last_failure.count++;
	last_failure.slot = slot;
	last_failure.raw = raw;
	last_failure.status = rd(mali, js + JS_STATUS);
	last_failure.mmu = rd(mali, MMU_INT_RAWSTAT);
	last_failure.fault = rd(mali, AS0 + AS_FAULTSTATUS);
	last_failure.fault_address = rd(mali, AS0 + 0x20);
	last_failure.chain = chain;
	last_failure.transtab = rd(mali, AS0 + AS_TRANSTAB_LO) | ((uint64_t)rd(mali, AS0 + AS_TRANSTAB_HI) << 32);
	walk_tables(last_failure.fault_address | ((uint64_t)rd(mali, AS0 + 0x24) << 32), last_failure.walk);
	printf("mali: a job on slot %u did not finish: interrupts %#x, status %#x, MMU %#x fault %#x at %#x\n", slot, raw,
	    last_failure.status, last_failure.mmu, last_failure.fault, last_failure.fault_address);
	describe_address(last_failure.fault_address | ((uint64_t)rd(mali, AS0 + 0x24) << 32));
	{   /* B1L-0128: which of the job's buffers held the address */
		hakios_mali_scan(mali_diag_fault_seq, last_failure.fault_address | ((uint64_t)rd(mali, AS0 + 0x24) << 32));
	}
	const char *which = NULL;

	(void)gpu_reset();                      /* a reset, then everything back as it was */
	if (!gpu_cores_on(&which)) {
		printf("mali: after the reset, %s did not power up again\n", which);
	}
	as0_update(pt_transtab, pt_transcfg());
	wr(mali, MMU_INT_CLEAR, 0xffffffffu);
	return status;
}

static uint32_t
mali_run(uint64_t chain, bool fragment, uint32_t config)
{
	const uint32_t khz = s10_g3d_khz, changes = s10_g3d_changes;
	uint32_t slot = fragment ? 0 : 1, js = fragment ? JS0 : JS1, status = 0;
	bool finished;

	job_lock();
	lck_mtx_lock(&mali_lock);
	wr(mali, JOB_INT_CLEAR, (1u << slot) | (1u << (slot + 16)));
	wr(mali, MMU_INT_CLEAR, 0xffffffffu);   /* what wait_job sees is this job's */
	if (mali_irq != 0) {
		wr(mali, JOB_INT_MASK, (1u << slot) | (1u << (slot + 16)));   /* B1L-0385: its end raises INTID 320 */
	}
	wr(mali, js + JS_HEAD_NEXT_LO, (uint32_t)chain);
	wr(mali, js + JS_HEAD_NEXT_HI, (uint32_t)(chain >> 32));
	wr(mali, js + JS_AFFINITY_NEXT_LO, shader_mask);
	wr(mali, js + JS_AFFINITY_NEXT_HI, 0);
	wr(mali, js + JS_CONFIG_NEXT, config);
	wr(mali, js + JS_COMMAND_NEXT, 1);
	lck_mtx_unlock(&mali_lock);
	finished = wait_job(JOB_INT_RAWSTAT, (1u << slot) | (1u << (slot + 16)), 1u << slot, 1000);
	if (!finished && (rd(mali, JOB_INT_RAWSTAT) & (1u << (slot + 16))) == 0 && !mmu_faulted()) {
		printf("mali: job %#llx on slot %u still runs after 1 s: status %#x, head %#x tail %#x, GPU status %#x, L2 %#x "
		    "shaders %#x tiler %#x ready; G3D %u kHz when it began, %u now, %u changes since\n", chain, slot,
		    rd(mali, js + JS_STATUS), rd(mali, js + JS_HEAD_LO), rd(mali, js + JS_TAIL_LO), rd(mali, GPU_STATUS),
		    rd(mali, L2_READY), rd(mali, SHADER_READY), rd(mali, TILER_READY), khz, s10_g3d_khz, s10_g3d_changes - changes);
		finished = wait_job(JOB_INT_RAWSTAT, (1u << slot) | (1u << (slot + 16)), 1u << slot, 2000);
		printf("mali: job %#llx %s\n", chain, finished ? "ended late: slow, not hung" : "did not end in 3 s");
	}
	lck_mtx_lock(&mali_lock);
	if (!finished) {
		status = mali_recover(chain, slot);
	}
	wr(mali, JOB_INT_MASK, 0);                  /* B1L-0385 (0 already when mali_irq is) */
	wr(mali, JOB_INT_CLEAR, (1u << slot) | (1u << (slot + 16)));
	lck_mtx_unlock(&mali_lock);
	job_unlock();
	return status;
}

uint32_t
hakios_mali_submit(uint64_t chain, bool fragment)
{
	return mali_run(chain, fragment, JS_CONFIG);
}

/*
 * The jobs in a queue, run by a thread of their own: a submission returns at once with the job's number, and whoever
 * needs a job done waits for that number (hakios_mali_wait). Run one by one in the order given, which is the order
 * panfrost needs -- a pass's vertex and tiler chain before its fragment chain, one pass before the next that reads it.
 * Before this every submission ran its job to the end before returning: a frame of CoreAnimation's with its blur passes
 * had the window server waiting for the GPU at every one of them, the processor and the GPU taking turns (24 October,
 * 11 to 17 ms a frame of the processor's).
 */
static struct mali_jobs mq = { .wanted = ~0ull };        /* hakios.mali_queue.h */
/* boot-arg mali_trace=1: a line for every job, "tl: j SEQ f|v q QUEUED b BEGAN e ENDED" in us of mach_absolute_time */
static uint32_t mali_trace;
static struct { uint64_t seq, queued, began, ended; } mali_ran[256];     /* the last jobs' times, by seq % 256 */
/* sysctl kern.hakios.mali_ran: how long the last 1024 chains ran, for a driver that asks which of its passes take the time
 * (mali-metal's MM_PASS_TIMES). A chain's address is used again: the job's number tells its runs apart. */
static struct { uint64_t seq, chain, ns; } mali_took[1024];
SYSCTL_OPAQUE(_kern_hakios, OID_AUTO, mali_ran, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, &mali_took, sizeof(mali_took),
    "S", "the last 1024 job chains: number, address, nanoseconds");
/* B1L-0385: the GPU's idle time between two jobs, in three: no job queued yet (backboardd had sent none), the worker
 * waking for one that came to an empty queue, and between a job and the next one already queued (mach time units) */
static uint64_t idle_empty, idle_wake, idle_queued, prev_ended;
static bool mali_worker_started;

/* The queue's lock: the job interrupt takes it too, so interrupts are off while it is held. Never held for long. */
static LCK_SPIN_DECLARE(mali_queue_lock, &mali_lock_group);
static boolean_t q_interrupts;          /* as the holder found them */

static void
q_lock(void)
{
	boolean_t on = ml_set_interrupts_enabled(FALSE);

	lck_spin_lock(&mali_queue_lock);
	q_interrupts = on;
}

static void
q_unlock(void)
{
	boolean_t on = q_interrupts;

	lck_spin_unlock(&mali_queue_lock);
	ml_set_interrupts_enabled(on);
}

/* Asleep until `event` or `deadline` (0: none), the lock let go meanwhile; the wait stands before it is, so that a wakeup
 * right after is not lost. */
static wait_result_t
q_sleep(event_t event, uint64_t deadline)
{
	wait_result_t result;

	(void)assert_wait_deadline(event, THREAD_UNINT, deadline);
	q_unlock();
	result = thread_block(NULL);
	q_lock();
	return result;
}

/*
 * The last second, for the display's line (fps_log, MiniIOMobileFramebuffer.cpp): how long the GPU ran jobs, how many,
 * how long they waited in the queue; with mali_queue_lock held.
 */
static uint64_t sec_busy, sec_queued;
static uint32_t sec_jobs;

/* PLL_G3D's rate as its registers say, in MHz; 26 when the G3D is on the oscillator */
static uint32_t
pll_mhz(void)
{
	uint32_t con0 = rd(cmu_g3d, PLL_CON0), m = (con0 >> 16) & 0x3ff, p = (con0 >> 8) & 0x3f, s = con0 & 7;

	if (!(con0 & MUX_SEL)) {
		return (uint32_t)(PLL_FIN_KHZ / 1000);
	}
	return p != 0 ? (uint32_t)(PLL_FIN_KHZ * m / ((uint64_t)p << s) / 1000) : 0;
}

/*
 * mali_gov=1: the GPU's clock after its load, as drivers/power/hakios.exynos_cpufreq.c sets the cores': every window of
 * GOV_WINDOW_MS, the share of it the GPU ran jobs; the lowest of the three rates at which that would have been
 * GOV_TARGET% at most, at once if higher, after GOV_DOWN windows in a row if lower; never above what the G3D's
 * temperature allows. The switch is pll_switch(), between two jobs (this thread runs them, one at a time) and under
 * mali_job_lock, so that nothing touches the GPU while its clock moves (the G3D is on the 26 MHz oscillator for some
 * microseconds). Three failed switches in a row and the governor stops, the clock left where it is.
 */
#define GOV_WINDOW_MS   16
#define GOV_TARGET      50              /* low: a frame waits for its jobs, the sooner done the better */
#define GOV_DOWN        5
#define GOV_IDLE_MS     50              /* asleep with no jobs: a window ends anyway, the clock may come down */
#define GOV_CAP1_MC     85000           /* the G3D's sensor: 455 MHz at most from here */
#define GOV_CAP2_MC     95000           /* 260 MHz from here */
#define GOV_HYST_MC     5000
#define GOV_NOT_READ_MC (-273000)
#define GOV_LEVELS      ((unsigned)(sizeof(g3d_rates) / sizeof(g3d_rates[0])))
static inline int32_t hakios_exynos_tmu_zone_mc(__unused unsigned zone) { return GOV_NOT_READ_MC; }   /* B2L */
static uint32_t mali_gov;
/*
 * mali_gov_frame=<MHz> (kern.hakios.mali_gov_frame while it runs): the GPU's clock while frames come -- one given to the
 * display (hakios_mali_frame(), MiniIOMobileFramebuffer.cpp present()) in the last GOV_FRAME_MS -- at least the lowest
 * rate of the three that is as fast, whatever the load says (still under the temperature's cap). A frame's jobs are on
 * the way of the next frame: CoreAnimation's render thread waits for them, so a GPU busy a third of the time at 260 MHz
 * is a frame later than one at 572, though the load alone would keep it at 260. 0: none (as mali_gov first was).
 */
#define GOV_FRAME_MS    100
static uint32_t gov_frame_mhz = 572;
static uint64_t gov_frame_last;
SYSCTL_UINT(_kern_hakios, OID_AUTO, mali_gov_frame, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gov_frame_mhz, 0,
    "the GPU's clock while frames come, MHz at least (mali_gov=1; 0: none)");

void hakios_mali_frame(void);
void
hakios_mali_frame(void)
{
	__atomic_store_n(&gov_frame_last, mach_absolute_time(), __ATOMIC_RELAXED);
}
static bool gov_on;
static unsigned gov_level, gov_cap = GOV_LEVELS - 1, gov_down, gov_failed;
static uint64_t s10_gpu_busy;   /* the GPU's jobs, absolute time summed at their ends (s10_gov) */
static uint64_t s10_gpu_began;  /* when the one running began, 0 for none: a long job is load before its end */
static uint64_t gov_since, gov_busy;
static uint32_t gov_switches, gov_ups, gov_downs, gov_capped;

/* which of the rates PLL_G3D runs at; GOV_LEVELS when none */
static unsigned
gov_level_now(void)
{
	for (unsigned i = 0; i < GOV_LEVELS; i++) {
		if (pll_is(&g3d_rates[i])) {
			return i;
		}
	}
	return GOV_LEVELS;
}

static void
gov_start(void)
{
	if (!mali_gov) {
		return;
	}
	if (!mali_pll || !mali_acpm || !acpm_ok || (gov_level = gov_level_now()) >= GOV_LEVELS) {
		say("mali: mali_gov=1: not started (mali_pll=%u, mali_acpm=%u, ACPM %s, PLL_G3D %s one of the three rates)\n",
		    mali_pll, mali_acpm, acpm_ok ? "answers" : "does not answer", gov_level < GOV_LEVELS ? "at" : "NOT at");
		return;
	}
	(void)PE_parse_boot_argn("mali_gov_frame", &gov_frame_mhz, sizeof(gov_frame_mhz));
	gov_on = true;
	gov_since = mach_absolute_time();
	say("mali: mali_gov=1: the GPU's clock follows its load from %u MHz: %u%% of a %u ms window wanted at most; no more "
	    "than %u MHz from %d C on the G3D's sensor, %u MHz from %d C\n", g3d_rates[gov_level].mhz, GOV_TARGET, GOV_WINDOW_MS,
	    g3d_rates[1].mhz, GOV_CAP1_MC / 1000, g3d_rates[0].mhz, GOV_CAP2_MC / 1000);
}

static void
gov_set(unsigned level)
{
	bool switched;

	if (level == gov_level || level >= GOV_LEVELS) {
		return;
	}
	job_lock();
	pll_quiet = true;
	switched = pll_switch(&g3d_rates[level]);
	pll_quiet = false;
	job_unlock();
	if (switched) {
		gov_ups += level > gov_level;
		gov_downs += level < gov_level;
		gov_level = level;
		gov_switches++;
		gov_failed = 0;
		return;
	}
	if ((gov_level = gov_level_now()) >= GOV_LEVELS || ++gov_failed >= 3) {
		gov_on = false;
		say("mali: mali_gov: PLL_G3D did not switch to %u MHz (%u times in a row; it runs at %u MHz): the governor stops\n",
		    g3d_rates[level].mhz, gov_failed, pll_mhz());
	}
}

/* `busy` more of the GPU's time at `now` (mach_absolute_time); a window that has ended decides. No locks held. */
static void
gov_window(uint64_t now, uint64_t busy)
{
	uint64_t window, elapsed;
	unsigned want, cap;
	uint32_t load;
	int32_t mc;

	if (!gov_on) {
		return;
	}
	gov_busy += busy;
	nanoseconds_to_absolutetime((uint64_t)GOV_WINDOW_MS * NSEC_PER_MSEC, &window);
	elapsed = now - gov_since;
	if (elapsed < window) {
		return;
	}
	load = (uint32_t)(gov_busy >= elapsed ? 100 : gov_busy * 100 / elapsed);
	gov_since = now;
	gov_busy = 0;
	mc = hakios_exynos_tmu_zone_mc(2);
	cap = GOV_LEVELS - 1;
	if (mc != GOV_NOT_READ_MC) {
		if (mc >= GOV_CAP1_MC || (gov_cap <= 1 && mc >= GOV_CAP1_MC - GOV_HYST_MC)) {
			cap = 1;
		}
		if (mc >= GOV_CAP2_MC || (gov_cap == 0 && mc >= GOV_CAP2_MC - GOV_HYST_MC)) {
			cap = 0;
		}
	}
	if (cap != gov_cap) {
		say("mali: mali_gov: the G3D at %d.%d C: %u MHz at most now\n", mc / 1000, mc % 1000 / 100, g3d_rates[cap].mhz);
		gov_capped += cap < gov_cap;
		gov_cap = cap;
	}
	for (want = 0; want + 1 < GOV_LEVELS &&
	    (uint64_t)load * g3d_rates[gov_level].mhz > (uint64_t)GOV_TARGET * g3d_rates[want].mhz; want++) {
	}
	/* (mali_gov_frame: frames coming, the floor) */
	if (gov_frame_mhz != 0) {
		uint64_t last = __atomic_load_n(&gov_frame_last, __ATOMIC_RELAXED), span;

		nanoseconds_to_absolutetime((uint64_t)GOV_FRAME_MS * NSEC_PER_MSEC, &span);
		if (last != 0 && now - last < span) {
			unsigned floor = 0;

			while (floor + 1 < GOV_LEVELS && g3d_rates[floor].mhz < gov_frame_mhz) {
				floor++;
			}
			want = want < floor ? floor : want;
		}
	}
	want = want > cap ? cap : want;
	if (want > gov_level || gov_level > cap) {
		gov_down = 0;
		gov_set(want);
	} else if (want < gov_level) {
		if (++gov_down >= GOV_DOWN) {
			gov_down = 0;
			gov_set(want);
		}
	} else {
		gov_down = 0;
	}
}

/*
 * fps_log (MiniIOMobileFramebuffer.cpp), once a second: the GPU's time running jobs since the last call, the jobs, their
 * time in the queue before they ran (ns), the clock (MHz) and the governor's switches; the G3D's temperature
 * (millidegrees). 0 when the GPU is not there for programs.
 */
int hakios_mali_second(uint64_t *busy_ns, uint32_t *jobs, uint64_t *queued_ns, uint32_t *mhz, uint32_t *switches,
    int32_t *g3d_mc);

/*
 * B1L-0503: what clock the G76 runs at, measured. pll_mhz() read an unmapped CMU_G3D (the 9810's address) and said 26.
 * The GPU counts its own clock cycles once told to (GPU_COMMAND 5, as kbase does for its timestamps); cycles over the time
 * it was busy is its clock while it works (it may be gated while idle). Read only besides that one command.
 * B1L-0504: reading the 9820's CMU (CMU_G3D 0x18400000, CMU_CMU 0x1a240000) from here was an SError panic on 0503's
 * first boot ("Unhandled implementation specific error" in b2l_gpu_clock); those reads are gone.
 * Off with b2l_gpu_clock=0.
 */
static uint64_t
b2l_cycles(void)
{
	uint32_t hi, lo, hi2;
	do {
		hi = rd(mali, CYCLE_COUNT_HI);
		lo = rd(mali, CYCLE_COUNT_LO);
		hi2 = rd(mali, CYCLE_COUNT_HI);
	} while (hi != hi2);
	return ((uint64_t)hi << 32) | lo;
}

static uint32_t
b2l_gpu_clock(uint64_t busy_abs)
{
	static int on = -1;
	static uint64_t last_cycles, last_abs;
	static uint32_t calls;
	if (on < 0) {
		uint32_t v = 1;
		PE_parse_boot_argn("b2l_gpu_clock", &v, sizeof(v));
		on = v != 0;
		if (on) {
			wr(mali, GPU_CMD, GPU_CMD_CYCLE_COUNT_START);
			last_cycles = b2l_cycles();
			last_abs = mach_absolute_time();
			say("mali: B1L-0503 clock: cycle counter started (%llu)\n", last_cycles);
			return 0;
		}
	}
	if (!on) {
		return 0;
	}
	uint64_t c = b2l_cycles(), now = mach_absolute_time(), wall_ns = 0, busy_ns = 0;
	absolutetime_to_nanoseconds(now - last_abs, &wall_ns);
	absolutetime_to_nanoseconds(busy_abs, &busy_ns);
	uint64_t dc = c - last_cycles;
	last_cycles = c;
	last_abs = now;
	uint32_t busy_mhz = busy_ns ? (uint32_t)(dc * 1000 / busy_ns) : 0;
	uint32_t wall_mhz = wall_ns ? (uint32_t)(dc * 1000 / wall_ns) : 0;
	if (calls++ % 10 == 0) {
		say("mali: B1L-0503 clock: %llu cycles in %llu ms (%u MHz over the wall clock), busy %llu ms (%u MHz while busy)\n",
		    dc, wall_ns / 1000000, wall_mhz, busy_ns / 1000000, busy_mhz);
	}
	return busy_mhz ? busy_mhz : wall_mhz;
}

int
hakios_mali_second(uint64_t *busy_ns, uint32_t *jobs, uint64_t *queued_ns, uint32_t *mhz, uint32_t *switches,
    int32_t *g3d_mc)
{
	uint64_t busy, queued;

	if (reached < STEPS) {
		return 0;
	}
	q_lock();
	busy = sec_busy;
	queued = sec_queued;
	*jobs = sec_jobs;
	sec_busy = sec_queued = 0;
	sec_jobs = 0;
	q_unlock();
	absolutetime_to_nanoseconds(busy, busy_ns);
	absolutetime_to_nanoseconds(queued, queued_ns);
	*mhz = b2l_gpu_clock(busy);
	*switches = gov_on ? gov_switches : 0;
	*g3d_mc = hakios_exynos_tmu_zone_mc(2);
	return gov_on ? 2 : 1;
}

/*
 * B1L-0478, after HakiOS's buffers "given back early" (BoardGPU.cpp fLeft/reap): a buffer a program closes goes on this
 * list and the worker takes it out of the GPU's tables between two jobs, once the last job that named it is done, one
 * MMU update for all of them. Closing never waits for the GPU any more, nor holds every other client back while it
 * does (GEM_CLOSE was 1.5 ms on average, 0.65 s per 10 s of backboardd's render thread in 0477).
 */
#define MALI_LATE 2048
static struct mali_late { uint64_t gpu, size, seq; void *cookie; } mali_late[MALI_LATE];
static uint32_t mali_late_count;
static void (*mali_late_release)(void *cookie);
static LCK_MTX_DECLARE(mali_late_lock, &mali_lock_group);
static uint64_t mali_late_reaped, mali_late_batches;

bool
hakios_mali_unmap_later(uint64_t gpu, uint64_t size, uint64_t seq, void *cookie, void (*release)(void *cookie))
{
	bool queued = false;

	lck_mtx_lock(&mali_late_lock);
	if (mali_late_count < MALI_LATE) {
		mali_late_release = release;
		mali_late[mali_late_count++] = (struct mali_late) { gpu, size, seq, cookie };
		queued = true;
	}
	lck_mtx_unlock(&mali_late_lock);
	if (queued) {
		q_lock();   /* (the worker looks at mali_late_count under this one before it sleeps) */
		bool running = mq.running != 0;        /* (then the worker looks again within DIRECT_LOOK_MS) */
		q_unlock();
		if (!running) {
			wakeup((caddr_t)&mq.count);
		}
	}
	return queued;
}

/* By the worker: the closed buffers whose last job is done, if there are `least` of them, out of the tables (between two
 * jobs: job_lock) and given back. */
static void
mali_reap(uint32_t least)
{
	struct mali_late done[64];
	uint32_t n = 0;
	uint64_t finished;

	q_lock();
	finished = mq.done_seq;
	q_unlock();
	lck_mtx_lock(&mali_late_lock);
	for (uint32_t i = 0; i < mali_late_count && n < least; i++) {
		n += mali_late[i].seq <= finished;
	}
	if (n < least) {
		lck_mtx_unlock(&mali_late_lock);
		return;
	}
	n = 0;
	for (uint32_t i = 0; i < mali_late_count && n < 64;) {
		if (mali_late[i].seq <= finished) {
			done[n++] = mali_late[i];
			mali_late[i] = mali_late[--mali_late_count];
		} else {
			i++;
		}
	}
	void (*release)(void *) = mali_late_release;
	lck_mtx_unlock(&mali_late_lock);
	if (n == 0) {
		return;
	}
	job_lock();
	lck_mtx_lock(&mali_lock);
	for (uint32_t i = 0; i < n; i++) {
		mali_note_freed(done[i].gpu, done[i].size);
		unmap_pages(done[i].gpu, done[i].size);
	}
	as0_update(pt_transtab, pt_transcfg());
	for (uint32_t i = 0; i < n; i++) {
		(void)mali_va_free(&mali_va, done[i].gpu, done[i].size);
	}
	lck_mtx_unlock(&mali_lock);
	job_unlock();
	for (uint32_t i = 0; i < n; i++) {
		release(done[i].cookie);
	}
	mali_late_reaped += n;
	mali_late_batches++;
}

/*
 * The kernel's own job, one at a time, ahead of the queue: the frame's stretch over the panel (HakiosMaliScale), whose
 * picture is already drawn -- behind the queue it would wait for the next frames' passes. With mali_queue_lock held.
 */
static enum { URGENT_NONE, URGENT_QUEUED, URGENT_RUNNING, URGENT_DONE } urgent_state;
static uint64_t urgent_chain, urgent_took;
static uint32_t urgent_status;

static void
mali_urgent_run(void)
{
	uint64_t began = mach_absolute_time(), took;
	uint32_t status;

	mali_diag_fault_seq = 0;                /* (no program's job, if it faults) */
	__atomic_store_n(&s10_gpu_began, began, __ATOMIC_RELAXED);
	status = hakios_mali_submit(urgent_chain, true);
	took = mach_absolute_time() - began;
	q_lock();
	urgent_status = status;
	urgent_took = took;
	urgent_state = URGENT_DONE;
	sec_jobs++;
	sec_busy += took;
	q_unlock();
	wakeup((caddr_t)&urgent_state);
	prev_ended = began + took;
	__atomic_add_fetch(&s10_gpu_busy, took, __ATOMIC_RELAXED);
	__atomic_store_n(&s10_gpu_began, 0, __ATOMIC_RELAXED);
	gov_window(began + took, took);
}

static uint64_t slot_busy[2], slot_jobs[2];     /* [fragment], since the last `mali: GPU busy` line */

static uint64_t busy_since, busy_all;           /* the GPU's time with a job, two at once counted once */

/* A job begins, `alone`: nothing else on the GPU. With the queue's lock held. */
static uint32_t
mali_begins(const struct mali_job *j, bool alone)
{
	if (alone && prev_ended != 0) {
		if (j->queued > prev_ended) {
			idle_empty += j->queued - prev_ended;
			idle_wake += j->began - j->queued;
		} else {
			idle_queued += j->began - prev_ended;
		}
	}
	mali_diag_fault_seq = j->seq;           /* B1L-0126: the job running, named if it faults */
	if (alone) {
		busy_since = j->began;
		__atomic_store_n(&s10_gpu_began, j->began, __ATOMIC_RELAXED);
	}
	return JS_CONFIG & ~((j->keep_start ? JS_CONFIG_START : 0) | (j->keep_end ? JS_CONFIG_END : 0));
}

/* A job is over: with the queue's lock held; who to wake. */
static unsigned
mali_ends(struct mali_job *over, uint64_t ended, uint32_t status)
{
	const struct mali_job j = *over;
	const uint64_t busy = ended - busy_since;
	struct mali_job *on[2];
	unsigned wake;

	if (status != 0) {
		uint32_t k = b2l_failures.count % 32;   /* B1L-0093 */

		gMaliFailed++;
		b2l_failures.e[k].seq = j.seq;
		b2l_failures.e[k].chain = j.chain;
		b2l_failures.e[k].status = status;
		b2l_failures.e[k].fragment = j.fragment;
		b2l_failures.count++;
	}
	mali_ran[j.seq % 256].seq = j.seq;
	mali_ran[j.seq % 256].queued = j.queued;
	mali_ran[j.seq % 256].began = j.began;
	mali_ran[j.seq % 256].ended = ended;
	absolutetime_to_nanoseconds(ended - j.began, &mali_took[j.seq % 1024].ns);
	mali_took[j.seq % 1024].chain = j.chain;
	mali_took[j.seq % 1024].seq = j.seq;
	slot_busy[j.fragment] += ended - j.began;
	slot_jobs[j.fragment]++;
	sec_jobs++;
	sec_busy += busy;
	sec_queued += j.began - j.queued;
	prev_ended = busy_since = ended;
	busy_all += busy;
	__atomic_add_fetch(&s10_gpu_busy, busy, __ATOMIC_RELAXED);      /* (s10_gov) */
	wake = mq_end(&mq, over, status != 0);
	__atomic_store_n(&s10_gpu_began, mq.running != 0 ? ended : 0, __ATOMIC_RELAXED);
	if (mq_on(&mq, j.fragment, on) != 0) {
		on[0]->began = ended;           /* (the one behind it on the slot: begun by the GPU at this end) */
	}
	return wake;
}

static void
mali_wake(unsigned who)
{
	if (who & MQ_WAITERS) {
		wakeup((caddr_t)&mq.done_seq);
	}
	if (who & MQ_ROOM) {
		wakeup((caddr_t)&mq.head);
	}
	if (who & MQ_PAUSER) {
		wakeup((caddr_t)&mq.running);
	}
	if (who & MQ_WORKER) {
		wakeup((caddr_t)&mq.count);
	}
}

/*
 * kern.hakios.mali_direct (boot-arg mali_direct), 0 by default: 1, the job interrupt starts the next job itself and the
 * worker only watches; 2, and two jobs are the GPU's at once where the order allows it (hakios.mali_queue.h); 0, the
 * worker is woken by every end and starts the next.
 *
 * shortcut: with mali_gov or mali_trace the worker runs the jobs, as both look at every job from a thread; when the S10
 * needs one of them at full speed.
 */
#define DIRECT_LOOK_MS  10              /* a fault of the MMU (its own interrupt is not taken) or a lost interrupt is seen by then */
#define DIRECT_HANG_MS  3000
#define DIRECT_GRACE_MS 100             /* before a reset: what the job of the other slot gets to end by itself */
#define SLOT_ENDS(slot) ((1u << (slot)) | (1u << ((slot) + 16)))        /* over, failed */
static uint32_t mali_direct;
static bool direct_failed, direct_recovering;
static bool worker_watches;             /* the worker sleeps DIRECT_LOOK_MS at most: no need to wake it for a start */

static bool
direct(void)
{
	return mali_direct != 0 && mali_irq != 0 && mali_trace == 0 && !gov_on;
}

/* What the interrupt's side may start, on the GPU: with the queue's lock held; who to wake. */
static unsigned
direct_start(void)
{
	struct mali_job *j;
	bool second;
	unsigned wake = 0;

	while (direct() && urgent_state != URGENT_QUEUED && !direct_failed && !direct_recovering && mq_open(&mq) &&
	    (j = mq_next(&mq, mali_direct == 2, &second)) != NULL) {
		const uint32_t js = j->fragment ? JS0 : JS1;
		const bool alone = mq.running == 0;
		uint32_t config;

		if (second && rd(mali, js + JS_COMMAND_NEXT) != 0) {
			break;                  /* (the registers still hold the running one: at its end) */
		}
		mq_take(&mq, j, mali_pair != 0, mach_absolute_time());
		mq.running++;
		config = mali_begins(j, alone);
		if (alone) {
			wr(mali, JOB_INT_CLEAR, SLOT_ENDS(0) | SLOT_ENDS(1));
			wr(mali, MMU_INT_CLEAR, 0xffffffffu);   /* what direct_look sees is of these jobs */
			wr(mali, JOB_INT_MASK, SLOT_ENDS(0) | SLOT_ENDS(1));
			wake = worker_watches ? 0 : MQ_WORKER;
		}
		wr(mali, js + JS_HEAD_NEXT_LO, (uint32_t)j->chain);
		wr(mali, js + JS_HEAD_NEXT_HI, (uint32_t)(j->chain >> 32));
		wr(mali, js + JS_AFFINITY_NEXT_LO, shader_mask);
		wr(mali, js + JS_AFFINITY_NEXT_HI, 0);
		wr(mali, js + JS_CONFIG_NEXT, config);
		wr(mali, js + JS_COMMAND_NEXT, 1);
	}
	return wake;
}

/* The jobs that are over, if their slots say so, and the next ones started. With the queue's lock held; who to wake. */
static unsigned
direct_end(void)
{
	const uint32_t raw = rd(mali, JOB_INT_RAWSTAT);
	const uint64_t now = mach_absolute_time();
	unsigned wake = 0;

	for (uint32_t slot = 0; slot < 2; slot++) {
		struct mali_job *on[2];
		const unsigned n = mq_on(&mq, slot == 0, on);
		const uint32_t ends = raw & SLOT_ENDS(slot);
		unsigned over = 1;

		if (n == 0) {
			if (ends != 0) {
				wr(mali, JOB_INT_CLEAR, ends);  /* (nobody's: the line would stay up) */
			}
			continue;
		}
		if (ends & (1u << (slot + 16))) {       /* the slot's failure bit: a thread resets the GPU (direct_look) */
			direct_failed = true;
			continue;
		}
		if (ends == 0) {
			continue;
		}
		wr(mali, JOB_INT_CLEAR, 1u << slot);
		if (n == 2) {
			/* One bit for two jobs: the clear takes down what the slot still has (Arm's kbase, kbase_job_done). A slot
			 * with nothing left may have failed its second job since `raw`. */
			const uint32_t left = rd(mali, JOB_INT_JS_STATE) >> slot;

			over = 2 - (left & 1) - ((left >> 16) & 1);
			if (over == 2 && (rd(mali, JOB_INT_RAWSTAT) & (1u << (slot + 16)))) {
				direct_failed = true;
				continue;
			}
		}
		for (unsigned i = 0; i < over; i++) {
			wake |= mali_ends(on[i], now, 0);
		}
	}
	if (direct_failed) {
		wr(mali, JOB_INT_MASK, 0);
		return wake | MQ_WORKER | MQ_PAUSER;
	}
	wake |= direct_start();
	if (mq.running == 0) {
		wr(mali, JOB_INT_MASK, 0);
		wake |= MQ_PAUSER;
	}
	return wake;
}

static bool
direct_irq(void)
{
	unsigned wake = 0;

	q_lock();
	if (mq.running == 0) {
		q_unlock();
		return false;
	}
	if (direct_recovering || direct_failed) {
		wr(mali, JOB_INT_MASK, 0);
	} else {
		wake = direct_end();
	}
	q_unlock();
	mali_wake(wake);
	return true;
}

/*
 * The jobs on the GPU when one failed, faulted or hangs: over, all of them. The reset stops both slots, and a chain cut
 * short cannot be run again (its headers and its tiler heap are as far as it got), so the other slot's job first gets
 * DIRECT_GRACE_MS to end by itself; past that it is reported as well. With the queue's lock held, let go meanwhile.
 */
static unsigned
direct_recover(void)
{
	struct mali_job *on[2], *lost[2];
	uint32_t status[2], first = 0;
	unsigned n = 0, wake = 0;

	direct_recovering = true;               /* (nobody else starts or ends a job now) */
	wr(mali, JOB_INT_MASK, 0);
	for (unsigned ms = 0; ms < DIRECT_GRACE_MS && mq_on(&mq, true, on) != 0 && mq_on(&mq, false, on) != 0; ms++) {
		const uint32_t raw = rd(mali, JOB_INT_RAWSTAT);

		for (uint32_t slot = 0; slot < 2; slot++) {
			if ((raw & SLOT_ENDS(slot)) == 1u << slot) {
				(void)mq_on(&mq, slot == 0, on);
				wr(mali, JOB_INT_CLEAR, 1u << slot);
				wake |= mali_ends(on[0], mach_absolute_time(), 0);
			}
		}
		if ((raw >> 16 & 3) == 3) {
			break;
		}
		q_unlock();
		delay_for_interval(1, NSEC_PER_MSEC);
		q_lock();
	}
	for (uint32_t slot = 0; slot < 2; slot++) {
		const unsigned here = mq_on(&mq, slot == 0, on);

		for (unsigned i = 0; i < here; i++) {
			const bool failed = i == 0 && (rd(mali, JOB_INT_RAWSTAT) & (1u << (slot + 16)));

			first = failed ? n : first;
			status[n] = failed ? rd(mali, (slot == 0 ? JS0 : JS1) + JS_STATUS) : 0xff;
			lost[n++] = on[i];
		}
	}
	if (n != 0) {
		const uint64_t chain = lost[first]->chain;
		const uint32_t slot = lost[first]->fragment ? 0 : 1;

		mali_diag_fault_seq = lost[first]->seq;
		q_unlock();
		lck_mtx_lock(&mali_lock);
		(void)mali_recover(chain, slot);
		lck_mtx_unlock(&mali_lock);
		q_lock();
		for (unsigned i = 0; i < n; i++) {
			/* (a status of 0 beside the failure bit would read as a job done) */
			wake |= mali_ends(lost[i], mach_absolute_time(), status[i] != 0 ? status[i] : 0xff);
		}
	}
	direct_recovering = direct_failed = false;
	return wake | direct_start() | MQ_PAUSER;
}

/* By a thread, no lock but mali_job_lock held: an interrupt that never came, a job that failed, faulted or hangs. */
static void
direct_look(void)
{
	unsigned wake;
	uint64_t ns;

	q_lock();
	if (mq.running == 0 || direct_recovering) {
		q_unlock();
		return;
	}
	wake = direct_failed ? 0 : direct_end();        /* (an interrupt that never came) */
	if (mq.running != 0) {
		struct mali_job *on[2];
		const struct mali_job *oldest = mq_on(&mq, true, on) != 0 ? on[0] : NULL;

		if (mq_on(&mq, false, on) != 0 && (oldest == NULL || on[0]->began < oldest->began)) {
			oldest = on[0];
		}
		absolutetime_to_nanoseconds(mach_absolute_time() - oldest->began, &ns);
		if (direct_failed || mmu_faulted() || ns > (uint64_t)DIRECT_HANG_MS * NSEC_PER_MSEC) {
			wake |= direct_recover();
		}
	}
	q_unlock();
	mali_wake(wake);
}

static void
job_lock(void)
{
	lck_mtx_lock(&mali_job_lock);
	q_lock();
	mq.paused = true;
	while (mq.running) {
		uint64_t nap;

		clock_interval_to_deadline(DIRECT_LOOK_MS, NSEC_PER_MSEC, &nap);
		if (q_sleep((event_t)&mq.running, nap) == THREAD_TIMED_OUT || direct_failed) {
			q_unlock();
			direct_look();          /* (the worker itself may be the one that waits here) */
			q_lock();
		}
	}
	q_unlock();
}

static void
job_unlock(void)
{
	unsigned wake;

	q_lock();
	mq.paused = false;
	wake = direct_start();
	if (mq.count != 0 && !mq.running) {
		wake |= MQ_WORKER;
	}
	q_unlock();
	lck_mtx_unlock(&mali_job_lock);
	mali_wake(wake);
}

static int
sysctl_mali_direct SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	int want = (int)mali_direct, error = sysctl_handle_int(oidp, &want, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if (want < 0 || want > 2) {
		return EINVAL;
	}
	job_lock();             /* no job of the interrupt's side runs while it changes */
	mali_direct = (uint32_t)want;
	job_unlock();
	return 0;
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, mali_direct, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, NULL, 0,
    sysctl_mali_direct, "I", "1: the job interrupt starts the next job; 2: and two at once where their order allows; 0: the worker thread does");

/* How busy the GPU is: every five seconds, its share of the time and by which slot. By the worker. */
static void
mali_say_busy(void)
{
	static uint64_t since;
	const uint64_t now = mach_absolute_time();
	uint64_t busy[2], jobs[2], all, ns, ie, iw, iq, il, polled, slept, interrupts;

	if (since == 0) {
		since = now;
	}
	absolutetime_to_nanoseconds(now - since, &ns);
	if (ns < 5ull * NSEC_PER_SEC) {
		return;
	}
	since = now;
	q_lock();
	for (int i = 0; i < 2; i++) {
		absolutetime_to_nanoseconds(slot_busy[i], &busy[i]);
		jobs[i] = slot_jobs[i];
		slot_busy[i] = slot_jobs[i] = 0;
	}
	absolutetime_to_nanoseconds(busy_all, &all);
	busy_all = 0;
	absolutetime_to_nanoseconds(idle_empty, &ie);
	absolutetime_to_nanoseconds(idle_wake, &iw);
	absolutetime_to_nanoseconds(idle_queued, &iq);
	absolutetime_to_nanoseconds(irq_late, &il);
	polled = ends_polling;
	slept = ends_slept;
	interrupts = irqs;
	idle_empty = idle_wake = idle_queued = irq_late = ends_polling = ends_slept = irqs = 0;
	q_unlock();
	printf("mali: GPU busy %llu%% of %llu s: vertex and tiler %llu jobs %llu ms (%llu us each), "
	    "fragment %llu jobs %llu ms (%llu us each)\n", all * 100 / ns,
	    ns / NSEC_PER_SEC, jobs[0], busy[0] / 1000000, jobs[0] ? busy[0] / 1000 / jobs[0] : 0,
	    jobs[1], busy[1] / 1000000, jobs[1] ? busy[1] / 1000 / jobs[1] : 0);
	printf("mali: GPU idle: no job queued %llu ms, the worker waking %llu ms, between queued jobs "
	    "%llu ms, from an interrupt to the worker %llu ms (counted busy); ends seen polling %llu, after "
	    "sleeping %llu; interrupts %llu (mali_irq %u, mali_direct %u)\n",
	    ie / 1000000, iw / 1000000, iq / 1000000, il / 1000000, polled, slept, interrupts, mali_irq, mali_direct);
}

static void
mali_worker(__unused void *parameter, __unused wait_result_t result)
{
	for (;;) {
		struct mali_job job, *next;
		bool second;
		uint32_t config, status;
		uint64_t now;
		unsigned wake;

		mali_reap(1);   /* B1L-0478 */
		q_lock();
		while ((mq.count == 0 || direct()) && urgent_state != URGENT_QUEUED) {
			uint64_t deadline;

			if (mq.running) {
				/* the interrupt starts the jobs: watched for one that stands still, closed buffers given back by the lot */
				clock_interval_to_deadline(DIRECT_LOOK_MS, NSEC_PER_MSEC, &deadline);
				worker_watches = true;
				(void)q_sleep((event_t)&mq.count, deadline);
				worker_watches = false;
				q_unlock();
				direct_look();
				mali_reap(32);
				mali_say_busy();
				q_lock();
				continue;
			}
			if (__atomic_load_n(&mali_late_count, __ATOMIC_RELAXED) != 0) {
				/* B1L-0478: closed buffers waiting, the GPU idle: given back now */
				q_unlock();
				uint32_t before = mali_late_count;
				mali_reap(1);
				q_lock();
				if (mali_late_count != before) {
					continue;
				}
			}
			if (mq.running) {
				continue;       /* (started while the lock was away) */
			}
			if (!gov_on || gov_level == 0) {
				(void)q_sleep((event_t)&mq.count, 0);
				continue;
			}
			clock_interval_to_deadline(GOV_IDLE_MS, NSEC_PER_MSEC, &deadline);
			if (q_sleep((event_t)&mq.count, deadline) == THREAD_TIMED_OUT && mq.count == 0) {
				q_unlock();
				gov_window(mach_absolute_time(), 0);    /* (idle: the clock may come down) */
				q_lock();
			}
		}
		if (urgent_state == URGENT_QUEUED) {
			urgent_state = URGENT_RUNNING;
			mq.kept = false;        /* (its own flush at the start cleans them) */
			q_unlock();
			mali_urgent_run();
			continue;
		}
		if (mq.running) {
			/* mali_direct just turned off: its last job first */
			q_unlock();
			job_lock();
			job_unlock();
			continue;
		}
		next = mq_next(&mq, false, &second);    /* (the head: nothing is on the GPU) */
		mq.worker_has = true;
		mq_take(&mq, next, mali_pair != 0, mach_absolute_time());
		job = *next;
		config = mali_begins(&job, true);
		q_unlock();

		status = mali_run(job.chain, job.fragment, config);

		now = mach_absolute_time();
		if (mali_trace) {
			uint64_t q, b, e;

			absolutetime_to_nanoseconds(job.queued, &q);
			absolutetime_to_nanoseconds(job.began, &b);
			absolutetime_to_nanoseconds(now, &e);
			printf("tl: j %llu %c q %llu b %llu e %llu\n", job.seq, job.fragment ? 'f' : 'v', q / 1000, b / 1000, e / 1000);
		}
		q_lock();
		wake = mali_ends(next, now, status);
		wake |= direct_start();
		q_unlock();
		mali_wake(wake);
		gov_window(now, now - job.began);
		mali_say_busy();
	}
}

static void
mali_worker_start(void)
{
	thread_t thread;

	if (__atomic_load_n(&mali_worker_started, __ATOMIC_RELAXED) || __atomic_exchange_n(&mali_worker_started, true, __ATOMIC_RELAXED)) {
		return;
	}
	if (kernel_thread_start(mali_worker, NULL, &thread) == KERN_SUCCESS) {
		thread_set_thread_name(thread, "the Mali's jobs");
		thread_deallocate(thread);
	} else {
		mali_worker_started = false;    /* (the next job tries again) */
	}
}

/* Whether the kernel's own job is still in the GPU's hands (one given up on): what it uses must stay. */
bool
hakios_mali_urgent_busy(void)
{
	bool busy;

	q_lock();
	busy = urgent_state == URGENT_QUEUED || urgent_state == URGENT_RUNNING;
	q_unlock();
	return busy;
}

/*
 * The kernel's own fragment job, before every queued one: 0 once it is done (*took_ns: the GPU's time), 1 when it has not
 * ended in `timeout_ns` (withdrawn if it had not begun), 2 when it failed. One caller at a time, not while one is busy.
 */
int
hakios_mali_urgent(uint64_t chain, uint64_t timeout_ns, uint64_t *took_ns)
{
	uint64_t deadline;
	int result;
	unsigned wake = 0;

	nanoseconds_to_absolutetime(timeout_ns, &deadline);
	deadline += mach_absolute_time();
	mali_worker_start();
	q_lock();
	urgent_chain = chain;
	urgent_state = URGENT_QUEUED;
	q_unlock();
	wakeup((caddr_t)&mq.count);
	q_lock();
	while (urgent_state != URGENT_DONE && mach_absolute_time() < deadline) {
		(void)q_sleep((event_t)&urgent_state, deadline);
	}
	if (urgent_state == URGENT_DONE) {
		result = urgent_status == 0 ? 0 : 2;
		absolutetime_to_nanoseconds(urgent_took, took_ns);
	} else {
		result = 1;
		if (urgent_state == URGENT_QUEUED) {
			urgent_state = URGENT_NONE;
			wake = direct_start();
		}
	}
	q_unlock();
	mali_wake(wake);
	return result;
}

/*
 * Until the queue has room for `count` chains, before the caller takes the lock every client's requests need. 32 more:
 * what other clients may put in before it has that lock (one each: b2l_fair_ms).
 */
void
hakios_mali_room(uint32_t count)
{
	q_lock();
	while (mq.count + count + 32 > MALI_QUEUE) {
		mq.room_wanted = true;
		(void)q_sleep((event_t)&mq.head, 0);
	}
	q_unlock();
}

/* A job chain into the queue: its number. PAIRED: a fragment chain, the vertex chain of whose pass went in just before.
 * EARLY: a vertex chain that may run beside the fragment chain that went in just before (hakios.mali_queue.h). */
uint64_t
hakios_mali_enqueue(uint64_t chain, bool fragment, bool paired, bool early)
{
	uint64_t seq;
	unsigned wake;

	mali_worker_start();
	q_lock();
	while (mq.count == MALI_QUEUE) {
		mq.room_wanted = true;
		(void)q_sleep((event_t)&mq.head, 0);
	}
	seq = mq_put(&mq, chain, fragment, paired, early, mach_absolute_time());
	mali_diag_queued = seq;   /* B1L-0126 */
	wake = direct() ? direct_start() : MQ_WORKER;
	q_unlock();
	mali_wake(wake);
	return seq;
}

/* prof.c */
void hakios_thread_ready(uint64_t *since, int *pri, int *base, unsigned *cluster);

static long long
ms_since(uint64_t from, uint64_t to)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(to > from ? to - from : from - to, &ns);
	return to > from ? (long long)(ns / 1000000) : -(long long)(ns / 1000000);
}

/*
 * A program's wait that took over a second although jobs take milliseconds: the job's times and the waiter's own, in ms
 * after the wait began. Ready long after the job's end is a wakeup lost, running long after ready is a thread starved.
 */
static void
mali_slow_wait(uint64_t seq, uint64_t start, bool done, unsigned timeouts)
{
	uint64_t now = mach_absolute_time(), ready, queued = 0, began = 0, ended = 0, last;
	int pri, base;
	unsigned cluster;

	hakios_thread_ready(&ready, &pri, &base, &cluster);
	q_lock();
	last = mq.done_seq;
	if (mali_ran[seq % 256].seq == seq) {
		queued = mali_ran[seq % 256].queued;
		began = mali_ran[seq % 256].began;
		ended = mali_ran[seq % 256].ended;
	}
	q_unlock();
	printf("mali: slow wait: job %llu %s, %lld ms: queued %lld, began %lld, ended %lld%s, waiter ready %lld; %u naps ran "
	    "out; priority %d (base %d), cluster %u; last job done %llu, G3D %u kHz\n", seq, done ? "done" : "NOT done",
	    ms_since(start, now), ms_since(start, queued), ms_since(start, began), ms_since(start, ended),
	    ended == 0 ? " (times not kept)" : "", ms_since(start, ready), timeouts, pri, base, cluster, last, s10_g3d_khz);
}

/* Wait until job `seq` is done: true when it is; with timeout 0 only a look. */
bool
hakios_mali_wait(uint64_t seq, uint64_t timeout_ns)
{
	uint64_t deadline, start = mach_absolute_time(), nap;
	unsigned timeouts = 0;
	bool done;

	if (timeout_ns > 10ull * NSEC_PER_SEC) {
		timeout_ns = 10ull * NSEC_PER_SEC;     /* (an "infinite" one, INT64_MAX, would wrap) */
	}
	nanoseconds_to_absolutetime(timeout_ns, &deadline);
	deadline += start;
	q_lock();
	while (mq.done_seq < seq && timeout_ns != 0 && mach_absolute_time() < deadline) {
		/* (looked at again every 100 ms: a wakeup that never came costs that, not the whole timeout) */
		clock_interval_to_deadline(100, NSEC_PER_MSEC, &nap);
		mq.wanted = MIN(mq.wanted, seq);
		timeouts += q_sleep((event_t)&mq.done_seq, MIN(nap, deadline)) == THREAD_TIMED_OUT;
	}
	done = mq.done_seq >= seq;
	q_unlock();
	if (timeout_ns != 0 && ms_since(start, mach_absolute_time()) >= 1000) {
		mali_slow_wait(seq, start, done, timeouts);
	}
	return done;
}

/* ---- the run ---- */

/* The steps, then, if they all went, once a minute what the GPU has done. */
static void s10_dvfs(void);

static void
mali_thread(__unused void *parameter, __unused wait_result_t result)
{
	s10_dvfs();      /* boot-arg s10_dvfs=N: the clocks the old port asked for (off unless set) */
	say("mali: the Galaxy S9's Mali-G72: steps 1 to %u of %u (mali=%u)\n", last_step, STEPS, last_step);
	for (step = 1; step <= last_step; step++) {
		say("mali: step %u: %s\n", step, steps[step - 1].name);
		if (!steps[step - 1].make()) {
			say("mali: step %u: FAILED; the steps after it are not made\n", step);
			break;
		}
		reached = step;
		say("mali: step %u: done\n", step);
	}
	if (job_page != 0) {
		/* (after step 9 programs may be at the GPU already: under the locks, as any change of the tables) */
		job_lock();
		lck_mtx_lock(&mali_lock);
		if (pt_top != NULL) {
			unmap_pages(FIRST_JOB_GPU, PAGE_SIZE);  /* nothing of the GPU's to point at the page once it is freed */
			as0_update(pt_transtab, pt_transcfg());
		}
		lck_mtx_unlock(&mali_lock);
		job_unlock();
		kmem_free(kernel_map, job_page, PAGE_SIZE);
		job_page = 0;
	}
	if (reached < STEPS) {
		if (powered_here) {
			g3d_off();
		} else if (reached >= 2) {
			say("mali: the G3D domain was on when found: left on%s\n", rail_changed ? ", and BUCK6 at 950 mV under it" : "");
		} else if (rail_changed && (rd(pmu, PMU_G3D_STATUS) & G3D_ON) == 0) {
			say("mali: BUCK6 back as it was found: B6OUT %#x\n", b6out_found);
			if (rail_set(b6out_found)) {
				rail_changed = false;
			}
		} else if (rail_changed) {
			/* (the boot's domain, on, and step 2 stopped at the clock: never a lower voltage under a running GPU) */
			say("mali: the G3D domain is on: BUCK6 left at 950 mV under it\n");
		}
		say("mali: came up to step %u of %u: not there for programs\n", reached, STEPS);
		return;
	}
	say("mali: came up to step %u of %u: the GPU is there for programs (HakiosMali)\n", reached, STEPS);
	gov_start();
	for (;;) {
		delay(60 * 1000 * 1000);
		printf("mali: step %u of %u; user space says %u%s; %u clients, %u buffers, %u job chains (%u failed), "
		    "%u pictures shown; %llu MB of the GPU's 4 GB of addresses in use\n", reached, STEPS, user_said,
		    user_said == 1 ? " -- a program ran a job on the GPU" : "", gMaliClients, gMaliBuffers, gMaliSubmits,
		    gMaliFailed, gMaliShown, mali_va.taken * MALI_VA_GRANULE >> 20);
		{
			b2l_mali_mem_report();
			char range[256];

			hakios_data_range_text(range, sizeof(range));
			printf("mali mem: the kernel's shared data range: %s\n", range);
		}
		lck_mtx_lock(&kept_lock);
		for (uint32_t i = kept_next > KEPT_LINES ? kept_next - KEPT_LINES : 0; i < kept_next; i++) {
			printf("kept: %s\n", kept_lines[i % KEPT_LINES]);
		}
		lck_mtx_unlock(&kept_lock);
		if (gl_said != 0) {
			printf("mali: gl_test drew on %s; %u%% of the picture inside the triangle (26%% by geometry); "
			    "the middle pixel red %u green %u blue %u alpha %u\n", gl_said / 1000 == 1 ? "THE MALI" : "the processor",
			    gl_said % 1000, gl_middle & 0xff, (gl_middle >> 8) & 0xff, (gl_middle >> 16) & 0xff, gl_middle >> 24);
		}
		if (last_failure.count != 0) {
			printf("mali: the last of %u unfinished: slot %u, chain at %#llx, interrupts %#x, slot status %#x, "
			    "MMU interrupts %#x, fault status %#x at address %#x\n", last_failure.count, last_failure.slot,
			    last_failure.chain, last_failure.raw, last_failure.status, last_failure.mmu, last_failure.fault,
			    last_failure.fault_address);
			printf("mali: the GPU's tables at %#llx (ours at %#llx); for the fault's address: %#llx, %#llx, %#llx\n",
			    last_failure.transtab, pt_transtab, last_failure.walk[0], last_failure.walk[1], last_failure.walk[2]);
			for (uint32_t i = 0; i < gMaliBuffers && i < 32; i++) {
				printf("mali:   buffer %u at %#llx..%#llx (asked %#x, flags %#x)%s\n", i, gMaliMade[i].address,
				    gMaliMade[i].address + gMaliMade[i].size, gMaliMade[i].asked, gMaliMade[i].flags,
				    last_failure.fault_address >= gMaliMade[i].address &&
				    last_failure.fault_address < gMaliMade[i].address + gMaliMade[i].size ? "  <- the fault" : "");
			}
		}
	}
}

/*
 * boot-arg s10_dvfs=N: the clocks the old port (beyond2lte-ios-refactor, platform/s10/kernel/B2LCPU.cpp, b2l_dvfs_start)
 * asked of the APM firmware at every boot, which this kernel never asks: N's bit 0 the processor's three groups, bit 1 the
 * GPU. 0 or none (the default): nothing is sent, the clocks stay as S-Boot left them.
 *
 * Why (21 December): the old kernel's own measures, before and after its requests (log-0438): A55 1053 -> 1456 MHz, A75
 * 1222 -> 2210, M4 1378 -> 2080; and the G3D from S-Boot's 260 MHz to the fvmap level just under 650 MHz. Here every
 * group stays at S-Boot's rate (cpufreq=0: board/cpufreq.c is the Snapdragons' EPSS, nothing for the Exynos) and the GPU
 * at 260 MHz (mali_pll=0, ACPM "later", never): shader compiles, all on the processor, and every frame's GPU time pay
 * for it. Nothing throttles here as the old port's thermal thread did: watch the temperature when this is on.
 *
 * How: ACPM's DVFS channel (Samsung's acpm_ipc.c / acpm_dvfs.c): a {vclk index | seq << 16, rate kHz, FREQ_REQ, 0} request
 * on IPC channel 5 of the APM's SRAM (0x02039000, framework at +0x7000), the mailbox at 0x15900000 rung; the firmware
 * picks the PLL and the voltage from its own table (fvmap, read here for the GPU's level). The S10's device tree: cpufreq
 * cal-ids 0x0b040002/3/4 (vclk 2, 3, 4), the G3D's 0x0b04000a (vclk 10). Every offset read from the SRAM is checked
 * against the mapping; the only writes are the request slot, the queue's front and the doorbell.
 *   s10_cpu_khz0= / 1= / 2=   the A55, A75, M4 rates (1456000, 2210000, 2080000: the old port's)
 *   s10_gpu_khz=KHZ           the G3D: the highest fvmap level strictly below it (650001: the old port's)
 */
#define S10_ACPM_MBOX_PA        0x15900000ULL
#define S10_ACPM_MBOX_SIZE      0x1000u
#define S10_ACPM_SRAM_PA        0x02039000ULL
#define S10_ACPM_SRAM_SIZE      0x30000u
#define S10_ACPM_INITDATA       0x7000u
#define S10_ACPM_FVMAP_OFF      0xa400u
#define S10_ACPM_DVFS_CH        5u
#define S10_ACPM_INTGR0         0x08u
#define S10_ACPM_MAX_LV         48u

struct s10_acpm {
	volatile uint8_t *sram, *mbox;
	uint32_t id, elem, len, type;
	uint32_t tx_base, tx_front, tx_rear;
	uint32_t seq, fvmap;
};

static uint32_t
s10_acpm_rd(const struct s10_acpm *a, uint32_t off)
{
	return *(volatile const uint32_t *)(a->sram + off);
}

static void
s10_acpm_wr(struct s10_acpm *a, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(a->sram + off) = v;
}

static bool
s10_acpm_in(uint32_t off, uint32_t bytes)
{
	return off < S10_ACPM_SRAM_SIZE && bytes <= S10_ACPM_SRAM_SIZE - off && !(off & 3);
}

/* the DVFS channel's queue and the DVFS plugin's fvmap, as B2LACPM.h's b2l_acpm_parse_ch finds them; 0 when sound */
static int
s10_acpm_parse(struct s10_acpm *a)
{
	const uint32_t f = S10_ACPM_INITDATA;
	uint32_t plugins = s10_acpm_rd(a, f + 0), nplugins = s10_acpm_rd(a, f + 4);
	uint32_t chans = s10_acpm_rd(a, f + 8), ap_max = s10_acpm_rd(a, f + 24);

	if (ap_max <= S10_ACPM_DVFS_CH || ap_max > 32 || !s10_acpm_in(chans, 72u * ap_max)) {
		return -1;
	}
	uint32_t c = chans + 72u * S10_ACPM_DVFS_CH, ci = c + 16;
	a->id = s10_acpm_rd(a, c);
	a->type = s10_acpm_rd(a, c + 12);
	a->len = s10_acpm_rd(a, ci + 36);
	a->elem = s10_acpm_rd(a, ci + 40);
	a->tx_rear = s10_acpm_rd(a, ci + 0);
	a->tx_front = s10_acpm_rd(a, ci + 4);
	a->tx_base = s10_acpm_rd(a, ci + 8);
	if (a->id >= 16 || a->elem < 16 || a->elem > 64 || (a->elem & 3) || a->len < 1 || a->len > 64 ||
	    (a->type != 1 && a->type != 2) || !s10_acpm_in(a->tx_rear, 4) || !s10_acpm_in(a->tx_front, 4) ||
	    !s10_acpm_in(a->tx_base, a->elem * a->len)) {
		return -2;
	}
	a->fvmap = 0;
	if (nplugins != 0 && nplugins <= 32 && s10_acpm_in(plugins, 48u * nplugins)) {
		for (uint32_t i = 0; i < nplugins && a->fvmap == 0; i++) {
			uint32_t p = plugins + 48u * i, base = s10_acpm_rd(a, p + 4) & ~1u, name = s10_acpm_rd(a, p + 44);

			if (a->sram[p + 32] != 1 || a->sram[p + 40] != 1 || name == 0 || name >= S10_ACPM_SRAM_SIZE - 36) {
				continue;
			}
			for (uint32_t k = 0; k + 4 <= 32 && a->sram[name + k] != 0; k++) {
				if ((a->sram[name + k] | 0x20) == 'd' && (a->sram[name + k + 1] | 0x20) == 'v' &&
				    (a->sram[name + k + 2] | 0x20) == 'f' && (a->sram[name + k + 3] | 0x20) == 's') {
					if (base < S10_ACPM_SRAM_SIZE && s10_acpm_in(base + S10_ACPM_FVMAP_OFF, 24u * 16u)) {
						a->fvmap = base + S10_ACPM_FVMAP_OFF;
					}
					break;
				}
			}
		}
	}
	return 0;
}

/* vclk IDX's fvmap levels, highest first, into RATE[] (checked as B2LACPM.h does): how many, 0 when none */
static uint32_t
s10_acpm_table(const struct s10_acpm *a, uint32_t idx, uint32_t rate[S10_ACPM_MAX_LV])
{
	if (a->fvmap == 0 || idx >= 16 || !s10_acpm_in(a->fvmap + 24u * idx, 24)) {
		return 0;
	}
	uint32_t h = a->fvmap + 24u * idx, n = a->sram[h + 1], o = (uint32_t)a->sram[h + 20] | ((uint32_t)a->sram[h + 21] << 8);

	if (n < 2 || n > S10_ACPM_MAX_LV || !s10_acpm_in(a->fvmap + o, 8u * n)) {
		return 0;
	}
	for (uint32_t i = 0; i < n; i++) {
		uint32_t r = s10_acpm_rd(a, a->fvmap + o + 8 * i), v = s10_acpm_rd(a, a->fvmap + o + 8 * i + 4);

		if (r < 100000 || r > 3500000 || v < 400000 || v > 1300000 || (i > 0 && r >= rate[i - 1])) {
			return 0;       /* not a table */
		}
		rate[i] = r;
	}
	return n;
}

/* the highest level of vclk IDX's fvmap strictly below BELOW kHz, or 0 */
static uint32_t
s10_acpm_level_below(const struct s10_acpm *a, uint32_t idx, uint32_t below)
{
	uint32_t rate[S10_ACPM_MAX_LV], n = s10_acpm_table(a, idx, rate);

	for (uint32_t i = 0; i < n; i++) {
		if (rate[i] < below) {
			return rate[i];
		}
	}
	return 0;
}

/* the queue's front is read, then moved: two senders at once would lose one's request, the throttle's perhaps */
static LCK_GRP_DECLARE(s10_acpm_group, "s10-acpm");
static LCK_MTX_DECLARE(s10_acpm_lock, &s10_acpm_group);

/* one request: the queue's slot at front, front moved on, the doorbell (fire and forget, as Linux on this channel) */
static int
s10_acpm_queue_rate(struct s10_acpm *a, uint32_t idx, uint32_t khz)
{
	uint32_t cmd[4] = { idx, khz, 0 /* FREQ_REQ */, 0 };
	uint32_t slot, front = 0, next = 0;
	uint64_t deadline;

	if (++a->seq >= 64) {
		a->seq = 1;
	}
	cmd[0] = (cmd[0] & 0xffffu) | (a->seq << 16);
	if (a->type == 2 && a->len == 1) {
		slot = a->tx_base;      /* (the one-slot buffer S-Boot leaves at front = rear = 0: written in place, B1L-0014) */
	} else {
		front = s10_acpm_rd(a, a->tx_front);
		if (front >= a->len) {
			return -1;
		}
		next = front + 1 < a->len ? front + 1 : 0;
		nanoseconds_to_deadline(15 * NSEC_PER_MSEC, &deadline);
		while (next == s10_acpm_rd(a, a->tx_rear)) {
			if (mach_absolute_time() > deadline) {
				return -2;
			}
			delay(10);
		}
		slot = a->tx_base + a->elem * front;
	}
	for (uint32_t i = 0; i < a->elem / 4; i++) {
		s10_acpm_wr(a, slot + 4 * i, i < 4 ? cmd[i] : 0);
	}
	__builtin_arm_dsb(0xf);
	if (!(a->type == 2 && a->len == 1)) {
		s10_acpm_wr(a, a->tx_front, next);
		__builtin_arm_dsb(0xf);
	}
	*(volatile uint32_t *)(a->mbox + S10_ACPM_INTGR0) = (1u << a->id) << 16;
	delay(500);
	return 0;
}

/* (from a thread: it may wait) */
static int
s10_acpm_send_rate(struct s10_acpm *a, uint32_t idx, uint32_t khz)
{
	lck_mtx_lock(&s10_acpm_lock);
	int sent = s10_acpm_queue_rate(a, idx, khz);
	lck_mtx_unlock(&s10_acpm_lock);
	return sent;
}

/* this core's clock, kHz: its cycle counter over 200 us of the system timer (B2LCPU.cpp's b2l_measure_cpu_khz) */
static uint64_t
s10_measure_khz(void)
{
	boolean_t ints = ml_set_interrupts_enabled(FALSE);
	uint64_t pmcr = __builtin_arm_rsr64("PMCR_EL0"), enabled = __builtin_arm_rsr64("PMCNTENSET_EL0");
	uint64_t filter = __builtin_arm_rsr64("PMCCFILTR_EL0");

	__builtin_arm_wsr64("PMCCFILTR_EL0", 0);
	__builtin_arm_wsr64("PMCR_EL0", (pmcr | 1ULL | 4ULL) & ~(2ULL | 8ULL));
	__builtin_arm_wsr64("PMCNTENSET_EL0", 1ULL << 31);
	__builtin_arm_isb(15);
	uint64_t frq = __builtin_arm_rsr64("CNTFRQ_EL0"), span = frq / 5000;
	uint64_t t0 = __builtin_arm_rsr64("CNTVCT_EL0"), c0 = __builtin_arm_rsr64("PMCCNTR_EL0"), t1;
	do {
		__builtin_arm_isb(15);
		t1 = __builtin_arm_rsr64("CNTVCT_EL0");
	} while (t1 - t0 < span);
	uint64_t c1 = __builtin_arm_rsr64("PMCCNTR_EL0");
	if (!(enabled & (1ULL << 31))) {
		__builtin_arm_wsr64("PMCNTENCLR_EL0", 1ULL << 31);
	}
	__builtin_arm_wsr64("PMCR_EL0", pmcr);
	__builtin_arm_wsr64("PMCCFILTR_EL0", filter);
	__builtin_arm_isb(15);
	ml_set_interrupts_enabled(ints);
	return t1 > t0 && frq >= 1000 ? (c1 - c0) * (frq / 1000) / (t1 - t0) : 0;
}

/*
 * The old port's thermal throttle (B2LCPU.cpp b2l_thermal_thread, B2LThermal.h), on with s10_dvfs, s10_thermal=0 to
 * leave it off: once a second the TMU's zones (the hottest valid sensor of each; read only, the TMU is ACPM's), and per
 * group one fvmap level down at or above s10_thr_hi (83 C, Samsung's S10 control temperature) unless the last step is
 * already cooling it, to the floor at once at s10_thr_crit (95 C), one level back up at or below s10_thr_lo (80 C),
 * never above the rate s10_dvfs asked for. The A55s go only between that rate and the floor (at crit). Every step logged,
 * the zones every 10 s.
 */
#define S10_TMU_TOP_PA  0x10090000ULL
#define S10_TMU_SUB_PA  0x100A0000ULL
#define S10_TMU_SIZE    0x800u

static struct s10_acpm s10_thr_acpm;
static bool s10_thr_on;                 /* the throttle runs: s10_thr_acpm is whole */
static uint32_t s10_thr_target[4];      /* kHz asked at boot per group (0: not asked), A55 A75 M4 G3D */
static volatile uint8_t *s10_tmu[2];

/*
 * Another driver's clock (s10_mfc.c's), of a vclk that is not one of the four above: only a rate that the phone's own table
 * has, and only with the throttle running (s10_dvfs, s10_thermal). EINVAL: no such rate; ENXIO: nothing to send with.
 */
int hakios_s10_rate(uint32_t vclk, uint32_t khz);
int
hakios_s10_rate(uint32_t vclk, uint32_t khz)
{
	static uint32_t rate[S10_ACPM_MAX_LV];
	bool known = false;

	if (!__atomic_load_n(&s10_thr_on, __ATOMIC_ACQUIRE)) {
		return ENXIO;
	}
	if ((vclk >= 2 && vclk <= 4) || vclk == 10) {
		return EINVAL;
	}
	lck_mtx_lock(&s10_acpm_lock);
	for (uint32_t i = 0, n = s10_acpm_table(&s10_thr_acpm, vclk, rate); i < n; i++) {
		known |= rate[i] == khz;
	}
	int sent = known ? s10_acpm_queue_rate(&s10_thr_acpm, vclk, khz) : 0;
	lck_mtx_unlock(&s10_acpm_lock);
	return !known ? EINVAL : sent != 0 ? EIO : 0;
}

/* the hottest valid sensor of SENSORS in block B, millidegrees, or INT32_MIN (B2LThermal.h: the 9820's map) */
static int32_t
s10_zone_mc(unsigned b, uint32_t sensors)
{
	uint32_t t0 = *(volatile uint32_t *)(s10_tmu[b] + 0);
	int32_t best = INT32_MIN;

	for (unsigned s = 0; s < 16; s++) {
		if (!(sensors & (1u << s))) {
			continue;
		}
		uint32_t code = (*(volatile uint32_t *)(s10_tmu[b] + 0x84u + (s / 2) * 4u) >> ((s % 2) * 16u)) & 0x1ff;
		uint32_t trim = *(volatile uint32_t *)(s10_tmu[b] + s * 4u);
		int32_t e1 = (int32_t)(trim & 0x1ff), e2 = (int32_t)((trim >> 9) & 0x1ff), mc;

		if (e1 == 0) {
			e1 = 55;
		}
		mc = ((t0 >> 23) & 1) && e2 > e1 ? (int32_t)(((int64_t)((int32_t)code - e1) * 60000) / (e2 - e1)) + 25000 :
		    ((int32_t)code - e1 + 25) * 1000;
		if (code != 0 && code != 0x1ff && mc >= 10000 && mc <= 120000 && mc > best) {
			best = mc;
		}
	}
	return best;
}

/* one step of one group (B2LThermal.h b2l_thr_step): levels index the fvmap, 0 the fastest */
static uint32_t
s10_thr_step(uint32_t lv, uint32_t base, uint32_t floor, int32_t mc, int32_t prev, int32_t hi, int32_t lo, int32_t crit)
{
	if (mc >= crit) {
		return floor;
	}
	if (mc >= hi) {
		return lv < floor && mc >= prev ? lv + 1 : (lv < floor ? lv : floor);
	}
	return mc <= lo && lv > base ? lv - 1 : lv;
}

extern bool ml_cpu_idle_time(int cpu_id, uint64_t *idle);    /* osfmk/arm64/machine_routines.c (patches/0002) */

/*
 * And the load (s10_gov, on with s10_dvfs, s10_gov=0 to leave the rates where the throttle puts them): every
 * S10_GOV_MS each group's busiest core (ml_cpu_idle_time) and the GPU's share of time in jobs: above 70 % the group goes
 * straight to the fastest level the throttle allows, below 30 % one level slower, down to its slowest fvmap level. The
 * throttle above caps it once a second. Changes are counted and logged every 10 s with the temperatures.
 */
#define S10_GOV_MS      30u
#define S10_GOV_UP      70u
#define S10_GOV_DOWN    30u
#define S10_GOV_GPU_HOLD 300u   /* the GPU: 300 ms in a row below it before a slower level, or it changes 14 times a second between frames */

/*
 * s10_gov=2: the processors' groups at the slowest level that holds their work, as board/cpufreq.c's gov_look() does on
 * the Snapdragons. The rule above leaves a group at its top anywhere between 30 and 70 % busy, where 45 % of 2080 MHz is
 * the work of 936. Every S10_GOV2_MS: what the busiest core did at the speed it had, and a quarter to spare; faster at
 * once, to the top from S10_GOV2_UP; slower only after S10_GOV2_DOWN_MS that all wanted it (Samsung's schedutil keeps
 * the A75s and the M4s up for 80 ms, its device tree's expired_time), to the most any of them wanted. The GPU's rule is
 * the one above.
 */
#define S10_GOV2_MS     10u
#define S10_GOV2_UP     90u
#define S10_GOV2_ROOM   125u
#define S10_GOV2_DOWN_MS 80u

/* the slowest of N levels (0 the fastest), not above CAP, for a core BUSY % of the time at level LV */
static uint32_t
s10_gov2_level(const uint32_t *rate, uint32_t n, uint32_t cap, uint32_t lv, uint32_t busy)
{
	const uint64_t need = (uint64_t)rate[lv] * busy * S10_GOV2_ROOM / 10000;
	uint32_t want = n - 1;

	if (busy >= S10_GOV2_UP) {
		return cap;
	}
	while (want > cap && rate[want] < need) {
		want--;
	}
	return want;
}

/*
 * The groups (bit 0 A55, 1 A75, 2 M4, 3 G3D) kept at the fastest level the throttle allows while the interface moves
 * (hakios_interface_moving): a frame's jobs are over long before a look of 30 ms is 70 % busy, and the G3D drew the
 * start of every gesture at 100 MHz of its 650. sysctl kern.hakios.s10_gov_move, for an A/B in one boot.
 */
static uint32_t s10_gov_move = 0x8;
SYSCTL_UINT(_kern_hakios, OID_AUTO, s10_gov_move, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &s10_gov_move, 0,
    "groups held at their fastest level while the interface moves: 1 A55, 2 A75, 4 M4, 8 G3D");
extern bool hakios_interface_moving(void);     /* board/cpufreq.c */

static void
s10_thermal_thread(__unused void *parameter, __unused wait_result_t result)
{
	static const uint32_t idx[4] = { 2, 3, 4, 10 }, floor_khz[4] = { 1000000, 1000000, 1000000, 400000 };
	static const char *const name[4] = { "A55", "A75", "M4", "G3D" };
	static const struct { uint8_t block; uint16_t sensors; } zone[4] = {   /* little, mid, big, g3d (S10 DTB) */
		{ 0, 0x010 }, { 0, 0x020 }, { 0, 0x7c0 }, { 1, 0x21e },
	};
	static uint32_t rate[4][S10_ACPM_MAX_LV];
	uint32_t n[4], base[4], floor[4], cap[4], lv[4], changes[4] = { 0 }, load[4] = { 0 }, gpu_quiet = 0, gov = 1;
	uint32_t down_looks[4] = { 0 }, down_to[4] = { 0 };     /* s10_gov=2: looks in a row for less, the fastest wanted */
	int32_t prev[4] = { INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN }, mc[4] = { INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN };
	int hi = 83, lo = 80, crit = 95;
	uint64_t idle_before[16] = { 0 }, then = mach_absolute_time(), gpu_before = 0;
	const ml_topology_info_t *topology = ml_get_topology_info();

	(void)PE_parse_boot_argn("s10_thr_hi", &hi, sizeof(hi));
	(void)PE_parse_boot_argn("s10_thr_lo", &lo, sizeof(lo));
	(void)PE_parse_boot_argn("s10_thr_crit", &crit, sizeof(crit));
	(void)PE_parse_boot_argn("s10_gov", &gov, sizeof(gov));
	for (unsigned c = 0; c < 4; c++) {
		n[c] = s10_thr_target[c] ? s10_acpm_table(&s10_thr_acpm, idx[c], rate[c]) : 0;
		if (n[c] == 0 && s10_thr_target[c]) {
			/* no fvmap: a ladder down from the rate asked; ACPM rounds each request to a level of its own */
			static const uint32_t pct[6] = { 100, 88, 76, 64, 52, 45 };
			n[c] = 6;
			for (unsigned k = 0; k < 6; k++) {
				rate[c][k] = s10_thr_target[c] / 100 * pct[k] / 1000 * 1000;
			}
		}
		base[c] = floor[c] = 0;
		while (n[c] && base[c] + 1 < n[c] && rate[c][base[c]] > s10_thr_target[c]) {
			base[c]++;
		}
		floor[c] = base[c];
		while (n[c] && floor[c] + 1 < n[c] && rate[c][floor[c]] > floor_khz[c]) {
			floor[c]++;
		}
		cap[c] = lv[c] = base[c];
		say("s10_thermal: %s: %u levels, %u kHz, throttled down to %u kHz, idle down to %u kHz (hot %d C, cool %d C, "
		    "critical %d C; s10_gov=%u)\n", name[c], n[c], n[c] ? rate[c][base[c]] : 0, n[c] ? rate[c][floor[c]] : 0,
		    n[c] ? rate[c][n[c] - 1] : 0, hi, lo, crit, gov);
	}
	const uint32_t look_ms = gov == 2 ? S10_GOV2_MS : S10_GOV_MS;
	for (unsigned tick = 0;; tick++) {
		const unsigned per_second = 1000 / look_ms;

		delay(look_ms * 1000);
		/* the load of each group's busiest core, and of the GPU */
		uint64_t now = mach_absolute_time(), span = now - then, gpu = __atomic_load_n(&s10_gpu_busy, __ATOMIC_RELAXED);
		const uint64_t began = __atomic_load_n(&s10_gpu_began, __ATOMIC_RELAXED);
		uint32_t busy[4] = { 0 };
		bool seen[4] = { false, false, false, true };

		for (unsigned i = 0; span && i < topology->num_cpus && i < 16; i++) {
			/* 0x100 and 0x101 are the M4s; the A55 that also answers to 0x100 is never started (s10-hardware-research.md, 5) */
			uint32_t core = (topology->cpus[i].phys_id >> 8) & 0xff, g = core == 1 ? 2 : (core < 4 ? 0 : 1);
			uint64_t idle = 0, used;

			if (!ml_cpu_idle_time((int)i, &idle)) {
				continue;
			}
			used = span > idle - idle_before[i] ? span - (idle - idle_before[i]) : 0;
			idle_before[i] = idle;
			seen[g] = true;
			uint32_t pc = used >= span ? 100 : (uint32_t)(100 * used / span);
			busy[g] = pc > busy[g] ? pc : busy[g];
		}
		gpu += began != 0 && now > began ? now - began : 0;
		gpu = gpu > gpu_before ? gpu : gpu_before;      /* (the two are not read as one) */
		busy[3] = span == 0 ? 0 : (gpu - gpu_before >= span ? 100 : (uint32_t)(100 * (gpu - gpu_before) / span));
		gpu_before = gpu;
		then = now;
		const uint32_t held = hakios_interface_moving() ? s10_gov_move : 0;
		/* once a second, the temperatures: each group's cap */
		if (tick % per_second == 0) {
			int32_t hottest = INT32_MIN;

			for (unsigned z = 0; z < 4; z++) {
				mc[z] = s10_zone_mc(zone[z].block, zone[z].sensors);
				if (z < 3 && mc[z] > hottest) {
					hottest = mc[z];
				}
			}
			for (unsigned c = 0; c < 4; c++) {
				int32_t m = mc[c];
				uint32_t next;

				if (n[c] == 0 || m == INT32_MIN) {
					continue;
				}
				if (c < 3 && hottest >= crit * 1000) {
					m = hottest;
				}
				next = c == 0 ? (m >= crit * 1000 ? floor[c] : (m <= lo * 1000 ? base[c] : cap[c])) :
				    s10_thr_step(cap[c], base[c], floor[c], m, prev[c], hi * 1000, lo * 1000, crit * 1000);
				prev[c] = m;
				if (next != cap[c]) {
					say("s10_thermal: %s at %d.%d C: at most %u kHz (level %u)\n", name[c], m / 1000, (m % 1000) / 100,
					    rate[c][next], next);
					cap[c] = next;
				}
			}
		}
		for (unsigned c = 0; c < 4; c++) {
			uint32_t want = lv[c];

			if (n[c] == 0) {
				continue;
			}
			load[c] = (load[c] * 3 + busy[c]) / 4;      /* (seen over ~100 ms) */
			if (c == 3) {
				gpu_quiet = load[c] < S10_GOV_DOWN ? gpu_quiet + 1 : 0;
			}
			if (gov == 2 && c != 3 && seen[c] && (held & (1u << c)) == 0) {
				const uint32_t level = s10_gov2_level(rate[c], n[c], cap[c], lv[c], busy[c]);

				down_to[c] = down_looks[c] == 0 || level < down_to[c] ? level : down_to[c];
				down_looks[c] = level > lv[c] ? down_looks[c] + 1 : 0;
				if (level < lv[c] || down_looks[c] >= S10_GOV2_DOWN_MS / S10_GOV2_MS) {
					want = level < lv[c] ? level : down_to[c];
					down_looks[c] = 0;
				}
			} else if (!gov || !seen[c] || busy[c] >= S10_GOV_UP || (held & (1u << c)) != 0) {
				want = cap[c];
			} else if (load[c] < S10_GOV_DOWN && lv[c] + 1 < n[c] && (c != 3 || gpu_quiet >= S10_GOV_GPU_HOLD / look_ms)) {
				want = lv[c] + 1;
			}
			if (want < cap[c]) {
				want = cap[c];
			}
			if (want != lv[c] && s10_acpm_send_rate(&s10_thr_acpm, idx[c], rate[c][want]) == 0) {
				lv[c] = want;
				changes[c]++;
				if (c == 3) {
					s10_g3d_khz = rate[c][want];
					s10_g3d_changes++;
				}
			}
		}
		if (tick % (10 * per_second) == 0) {
			say("s10_thermal: big %d mid %d little %d g3d %d C; kHz A55 %u A75 %u M4 %u G3D %u (at most %u %u %u %u); "
			    "load %u %u %u %u %%; %u %u %u %u changes in 10 s\n",
			    mc[2] == INT32_MIN ? -1 : mc[2] / 1000, mc[1] == INT32_MIN ? -1 : mc[1] / 1000,
			    mc[0] == INT32_MIN ? -1 : mc[0] / 1000, mc[3] == INT32_MIN ? -1 : mc[3] / 1000,
			    n[0] ? rate[0][lv[0]] : 0, n[1] ? rate[1][lv[1]] : 0, n[2] ? rate[2][lv[2]] : 0, n[3] ? rate[3][lv[3]] : 0,
			    n[0] ? rate[0][cap[0]] : 0, n[1] ? rate[1][cap[1]] : 0, n[2] ? rate[2][cap[2]] : 0, n[3] ? rate[3][cap[3]] : 0,
			    load[0], load[1], load[2], load[3], changes[0], changes[1], changes[2], changes[3]);
			memset(changes, 0, sizeof(changes));
		}
	}
}

static void
s10_thermal_start(const struct s10_acpm *a)
{
	uint32_t on = 1;
	thread_t thread;

	(void)PE_parse_boot_argn("s10_thermal", &on, sizeof(on));
	if (!on) {
		say("s10_thermal=0: no throttling\n");
		return;
	}
	s10_tmu[0] = (volatile uint8_t *)ml_io_map(S10_TMU_TOP_PA, S10_TMU_SIZE);
	s10_tmu[1] = (volatile uint8_t *)ml_io_map(S10_TMU_SUB_PA, S10_TMU_SIZE);
	if (s10_tmu[0] == NULL || s10_tmu[1] == NULL) {
		say("s10_thermal: the TMU not mapped: no throttling\n");
		return;
	}
	s10_thr_acpm = *a;     /* (its sequence numbers go on from the boot's requests) */
	if (kernel_thread_start(s10_thermal_thread, NULL, &thread) == KERN_SUCCESS) {
		__atomic_store_n(&s10_thr_on, true, __ATOMIC_RELEASE);
		thread_deallocate(thread);
	}
}

static void
s10_dvfs(void)
{
	static const char *const name[3] = { "A55", "A75", "M4" };
	uint32_t which = 0, khz[3] = { 1456000, 2210000, 2080000 }, gpu_below = 650001;
	struct s10_acpm a = { 0 };
	int e;

	if (!PE_parse_boot_argn("s10_dvfs", &which, sizeof(which)) || which == 0) {
		return;
	}
	(void)PE_parse_boot_argn("s10_cpu_khz0", &khz[0], sizeof(khz[0]));
	(void)PE_parse_boot_argn("s10_cpu_khz1", &khz[1], sizeof(khz[1]));
	(void)PE_parse_boot_argn("s10_cpu_khz2", &khz[2], sizeof(khz[2]));
	(void)PE_parse_boot_argn("s10_gpu_khz", &gpu_below, sizeof(gpu_below));
	a.sram = (volatile uint8_t *)ml_io_map(S10_ACPM_SRAM_PA, S10_ACPM_SRAM_SIZE);
	a.mbox = (volatile uint8_t *)ml_io_map(S10_ACPM_MBOX_PA, S10_ACPM_MBOX_SIZE);
	if (a.sram == NULL || a.mbox == NULL) {
		say("s10_dvfs: the APM's SRAM or mailbox not mapped: nothing sent\n");
		return;
	}
	e = s10_acpm_parse(&a);
	say("s10_dvfs=%u: ACPM channel %u: parse %d, id %u type %u elem %u len %u, fvmap at %#x; this core at ~%llu MHz\n", which,
	    S10_ACPM_DVFS_CH, e, a.id, a.type, a.elem, a.len, a.fvmap, s10_measure_khz() / 1000);
	if (e != 0) {
		return;
	}
	a.seq = 40;
	for (uint32_t c = 0; (which & 1) && c < 3; c++) {
		if (khz[c] < 200000 || khz[c] > 2800000) {
			say("s10_dvfs: %s: %u kHz is no rate of it: not sent\n", name[c], khz[c]);
			continue;
		}
		int sent = s10_acpm_send_rate(&a, 2 + c, khz[c]);
		say("s10_dvfs: %s (vclk %u) asked for %u kHz: %d\n", name[c], 2 + c, khz[c], sent);
		s10_thr_target[c] = sent == 0 ? khz[c] : 0;
		delay(20000);
	}
	if (which & 1) {
		delay(50000);
		say("s10_dvfs: this core now at ~%llu MHz (the old port measured A55 1456, A75 2210, M4 2080 after the same requests)\n",
		    s10_measure_khz() / 1000);
	}
	if (which & 2) {
		uint32_t g = s10_acpm_level_below(&a, 10, gpu_below);

		if (g == 0) {
			say("s10_dvfs: G3D: no fvmap level below %u kHz (fvmap %#x): not sent\n", gpu_below, a.fvmap);
		} else {
			int sent = s10_acpm_send_rate(&a, 10, g);
			say("s10_dvfs: G3D (vclk 10) asked for %u kHz, the level under %u: %d\n", g, gpu_below, sent);
			s10_thr_target[3] = sent == 0 ? g : 0;
		}
	}
	s10_thermal_start(&a);
}

/* From hakios_input_init() (drivers/input/hakios.input.c), while the system starts: the steps go on in a thread. */
void
hakios_mali_init(void)
{
	thread_t thread;

	(void)PE_parse_boot_argn("mali_fastmap", &mali_fastmap, sizeof(mali_fastmap));
	(void)PE_parse_boot_argn("mali_trace", &mali_trace, sizeof(mali_trace));
	(void)PE_parse_boot_argn("mali_pair", &mali_pair, sizeof(mali_pair));
	(void)PE_parse_boot_argn("mali_direct", &mali_direct, sizeof(mali_direct));
	(void)PE_parse_boot_argn("mali_pll", &mali_pll, sizeof(mali_pll));
	(void)PE_parse_boot_argn("mali_mhz", &mali_mhz, sizeof(mali_mhz));
	(void)PE_parse_boot_argn("mali_acpm", &mali_acpm, sizeof(mali_acpm));
	(void)PE_parse_boot_argn("mali_gov", &mali_gov, sizeof(mali_gov));
	(void)PE_parse_boot_argn("mali_nap_us", &mali_nap_us, sizeof(mali_nap_us));
	mali_nap_us = mali_nap_us < 10 ? 10 : mali_nap_us > 1000 ? 1000 : mali_nap_us;
	{
		uint32_t on = 1;        /* B2L: on by default, b2l_mali=0 off */
		(void)PE_parse_boot_argn("b2l_mali", &on, sizeof(on));
		if (!on) {
			say("mali: b2l_mali=0: not started\n");
			return;
		}
	}
	if (!PE_parse_boot_argn("mali", &last_step, sizeof(last_step)) || last_step == 0) {
		last_step = STEPS;
	}
	if (last_step > STEPS) {
		last_step = STEPS;
	}
	if (kernel_thread_start(mali_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
