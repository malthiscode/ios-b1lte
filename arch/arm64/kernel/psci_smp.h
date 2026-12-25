/*
 * More than one processor on generic (non-Apple) ARMv8 boards: see psci_smp.c.
 */
#ifndef _ARM64_PSCI_SMP_H_
#define _ARM64_PSCI_SMP_H_

#include <mach/mach_types.h>
#include <sys/cdefs.h>

__BEGIN_DECLS

/* How far a processor other than the boot processor has come (psci_smp_cpu_reached()). */
#define PSCI_SMP_CPU_ASKED      1       /* the firmware has agreed to start it */
#define PSCI_SMP_CPU_IN_KERNEL  2       /* it runs C code on the kernel's page tables (arm_init_cpu()) */
#define PSCI_SMP_CPU_RUNNING    3       /* it has joined the scheduler (psci_smp_cpu_running()) */
#define PSCI_SMP_CPU_OFF        4       /* it has switched itself off, or is about to */

extern void             psci_smp_init(void);
extern kern_return_t    psci_smp_start_cpu(int cpu);
extern void             psci_smp_cpu_reached(uint32_t stage);
extern void             psci_smp_cpu_running(void);
extern void             psci_smp_cpu_off(void) __dead2;

extern void             psci_smp_stop_others(void);
extern void             psci_smp_stop_here(void);

/*
 * Two cores that read the same MPIDR (Exynos 9820: its second Cortex-A55 and its first M4 both read 0x100): the one the
 * loader's /cpus names as the twin ("twin-midr", "twin-mpidr") is told by its MIDR's maker and part, and goes by
 * phys_id, its "reg". All 0 without one: no core's MIDR is 0. start.s reads it by these offsets, with the MMU off.
 */
#define PSCI_SMP_MIDR_KIND      0xff00fff0u

struct psci_smp_twin {
	uint32_t midr, mpidr, phys_id;
};
extern struct psci_smp_twin psci_smp_twin;

/* a core's phys_id by what it reads of itself */
static inline uint32_t
psci_smp_phys_id_of(uint64_t midr, uint64_t mpidr)
{
	const uint32_t affinity = (uint32_t)mpidr & 0xffffffu;

	return ((uint32_t)midr & PSCI_SMP_MIDR_KIND) == psci_smp_twin.midr && affinity == psci_smp_twin.mpidr ?
	       psci_smp_twin.phys_id : affinity;
}

/* The system's sleep, on the boot processor (GenericARMCPU::quiesceCPU()); and a wake asked for, in mach_absolute_time() */
extern void             psci_smp_cpu_sleep(void) __dead2;
extern void             psci_smp_sleep_boot_cpu(void) __dead2;
extern uint64_t         psci_sleep_wake_at;

/* osfmk/arm64/gic_v3_irq.c */
extern void             gic_v3_irq_signal(uint32_t phys_id);
extern void             gic_v3_irq_signal_stop(uint32_t phys_id);
extern void             gic_v3_irq_quiesce(void);
extern void             gic_v3_irq_cpu_shutdown(void);

__END_DECLS

#endif /* _ARM64_PSCI_SMP_H_ */
