/*
 * The Galaxy S10's (beyond1lte) vibration motor, for /dev/hakios-haptic: what Darwin plays on its "Actuator"
 * (components/audio/audio_plugin.c) makes the motor run.
 *
 * Ported from the old iOS port (beyond2lte-ios-refactor, drivers/haptic/B2LHaptic.h and the bus of
 * drivers/battery/B2LBattery.h, B1L-0356..0359: a pulse was felt at boot there). The hardware side is that file's,
 * unchanged: the LRA is driven by the MAX77705's motor driver (MCONFIG 0x66:0x10, MOTOR_EN bit 6; MAINCTRL1 0x66:0x02
 * BIASEN bit 7), fed by the SoC's PWM timer 1 (0x10510000, a 48 828 ns period, 50..75 % duty, never more than the
 * device tree's 75 %). The MAX77705 is on gpm12-0 (SCL) / gpm13-0 (SDA) of the 0x15C30000 pin page, bit-banged.
 * The Darwin side is HakiOS's (board/haptic.c): the same device node, the same "silence" and "active" times, and
 * HakiosHapticsReady() once the motor can run, so that iOS's haptic server starts.
 *
 * Limits: 2000 ms on at most, then 500 ms off. A write to MCONFIG that does not read back, a bus that is held, or a
 * motor driver not as S-Boot leaves it (BIASEN on, MCONFIG 0x82): the motor is off for the rest of the run.
 *
 * Boot-args:
 *   s10_haptic=1        on (default off: nothing read or written)
 *   s10_haptic_test=1   a 300 ms pulse once the motor is ready (default 0)
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <kern/sched_prim.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <miscfs/devfs/devfs.h>
#include <pexpert/pexpert.h>
#include <sys/conf.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include "kernel.h"
#include "board.h"
#include "log.h"
#include "time.h"
#include "s10_i2c.h"            /* hakios_s10_max_lock */

static LCK_GRP_DECLARE(s10_haptic_group, "s10-haptic");
LCK_MTX_DECLARE(hakios_s10_max_lock, &s10_haptic_group);      /* the MAX77705's bus: one message at a time (s10_battery.c) */

extern void HakiosHapticsReady(void);             /* iokit/Kernel/BoardHaptics.cpp */
extern void HakiosHapticsGone(void);

#define HAP_PINS_PA     0x15C30000ULL
#define HAP_SCL         0x180u          /* gpm12: CON +0, DAT +4; pin 0 */
#define HAP_SDA         0x1A0u          /* gpm13 */
#define HAP_PWM_PA      0x10510000ULL
#define HAP_PERIC0_PA   0x10400000ULL
#define HAP_PWM_GATE    0x2020u
#define HAP_PWM_QCH     0x3014u
#define HAP_MAX         0x66u
#define HAP_MAINCTRL1   0x02u
#define HAP_MCONFIG     0x10u
#define HAP_MCFG_OFF    0x82u                   /* LRA, DIVIDER_128: as S-Boot leaves it (old port, 0356 log) */
#define HAP_MCFG_ON     (HAP_MCFG_OFF | 0x40u)  /* + MOTOR_EN */
#define ACTIVE_US       30000                   /* board/haptic.c: a write that was not silence counts this long */
#define SILENT_BELOW    256
#define LOUD_ENOUGH     (32767 / 3)             /* board/haptic.c: Darwin's waveforms are far under full scale */
#define MAX_ON_MS       2000
#define REST_MS         500

static volatile uint8_t *pins, *pwm;
static uint32_t pwm_cnt;                        /* timer counts per 48 828 ns */
static volatile uint64_t run_until_us, rest_until_us;
static volatile uint32_t run_peak;
static volatile bool ready, dead;
static bool stuck;

static inline uint32_t hrd(volatile uint8_t *b, uint32_t o) { return *(volatile uint32_t *)(b + o); }
static inline void hwr(volatile uint8_t *b, uint32_t o, uint32_t v) { *(volatile uint32_t *)(b + o) = v; __asm__ volatile ("dsb sy" ::: "memory"); }

/* ---- the MAX77705's bus, by hand (B2LBattery.h's b2l_batt_*): line 0 SCL, line 1 SDA, pin 0 of their banks ---- */
static const uint32_t line_off[2] = { HAP_SCL, HAP_SDA };
static uint32_t found_con[2], found_dat[2];

static void line_set(unsigned l, unsigned low) { hwr(pins, line_off[l], (hrd(pins, line_off[l]) & ~0xfu) | low); spin_us(5); }
static bool line_high(unsigned l) { return hrd(pins, line_off[l] + 4) & 1u; }
static void scl_release(void)
{
	line_set(0, 0);
	for (unsigned i = 0; i < 1000 && !line_high(0); ++i) spin_us(1);
	if (!line_high(0)) stuck = true;
}
static bool bus_start(void)
{
	line_set(1, 0);
	scl_release();
	if (!line_high(1)) stuck = true;
	if (stuck) return false;
	line_set(1, 1);
	if (!line_high(0)) { stuck = true; return false; }
	line_set(0, 1);
	return true;
}
static bool bus_put(uint8_t v)
{
	for (int i = 7; i >= 0; --i) {
		bool one = (v >> i) & 1;
		line_set(1, one ? 0 : 1);
		scl_release();
		if (one && !line_high(1)) stuck = true;
		if (stuck) return false;
		line_set(0, 1);
	}
	line_set(1, 0);
	scl_release();
	if (stuck) return false;
	bool ack = !line_high(1);
	line_set(0, 1);
	return ack;
}
static uint8_t bus_get(void)                    /* one byte, then NACK: the last */
{
	uint8_t v = 0;
	line_set(1, 0);
	for (unsigned i = 0; i < 8; ++i) {
		scl_release();
		if (stuck) return 0;
		v = (uint8_t)((v << 1) | line_high(1));
		line_set(0, 1);
	}
	line_set(1, 0);
	scl_release();
	if (stuck) return 0;
	line_set(0, 1);
	return v;
}
/* pins saved, both lines released and checked high, data latches 0 (open drain from here on) */
static bool bus_begin(void)
{
	stuck = false;
	for (unsigned l = 0; l < 2; ++l) { found_con[l] = hrd(pins, line_off[l]); found_dat[l] = hrd(pins, line_off[l] + 4); }
	line_set(1, 0);
	line_set(0, 0);
	if (!line_high(0) || !line_high(1)) { stuck = true; return false; }
	for (unsigned l = 0; l < 2; ++l) hwr(pins, line_off[l] + 4, hrd(pins, line_off[l] + 4) & ~1u);
	return true;
}
/* STOP, then the pins as found (SCL first: no false START); after a held bus both stay released */
static bool bus_end(bool ok)
{
	if (!stuck) {
		line_set(1, 1);
		scl_release();
		line_set(1, 0);
		if (!line_high(1)) stuck = true;
	}
	if (stuck) { line_set(1, 0); line_set(0, 0); return false; }
	for (unsigned l = 0; l < 2; ++l) {
		if ((found_con[l] & 0xfu) == 1) hwr(pins, line_off[l] + 4, (hrd(pins, line_off[l] + 4) & ~1u) | (found_dat[l] & 1u));
		hwr(pins, line_off[l], (hrd(pins, line_off[l]) & ~0xfu) | (found_con[l] & 0xfu));
	}
	return ok;
}
static bool max_read_locked(uint8_t reg, uint8_t *out)
{
	if (!bus_begin()) return false;
	bool ok = bus_start() && bus_put(HAP_MAX << 1) && bus_put(reg) && bus_start() && bus_put((HAP_MAX << 1) | 1);
	uint8_t v = ok ? bus_get() : 0;
	if (!bus_end(ok && !stuck)) return false;
	*out = v;
	return true;
}
static bool max_write_locked(uint8_t reg, uint8_t v)
{
	if (!bus_begin()) return false;
	bool ok = bus_start() && bus_put(HAP_MAX << 1) && bus_put(reg) && bus_put(v);
	return bus_end(ok);
}

static bool max_read(uint8_t reg, uint8_t *out)
{
	lck_mtx_lock(&hakios_s10_max_lock);
	bool ok = max_read_locked(reg, out);
	lck_mtx_unlock(&hakios_s10_max_lock);
	return ok;
}
static bool max_write(uint8_t reg, uint8_t v)
{
	lck_mtx_lock(&hakios_s10_max_lock);
	bool ok = max_write_locked(reg, v);
	lck_mtx_unlock(&hakios_s10_max_lock);
	return ok;
}

/* ---- the motor ---- */

/* peak -> duty 50..75 % (the old port's range), full from a third of full scale (board/haptic.c's finding) */
static uint32_t pwm_cmp(uint32_t peak)
{
	if (peak > LOUD_ENOUGH) peak = LOUD_ENOUGH;
	uint32_t duty = pwm_cnt / 2 + (uint32_t)((uint64_t)(pwm_cnt / 4) * peak / LOUD_ENOUGH);
	return pwm_cnt - duty - 1;
}

static void pwm_run(bool on, uint32_t peak)
{
	uint32_t tcon = hrd(pwm, 0x08) & ~(0xbu << 8);         /* timer 1; keeps the inverter as S-Boot left it */
	if (!on) { hwr(pwm, 0x08, tcon); return; }
	hwr(pwm, 0x18, pwm_cnt - 1);                           /* TCNTB1 */
	hwr(pwm, 0x1C, pwm_cmp(peak));                         /* TCMPB1 */
	hwr(pwm, 0x08, tcon | (1u << 9));                      /* manual update */
	hwr(pwm, 0x08, tcon | (1u << 11) | (1u << 8));         /* autoreload + start */
}

/* MCONFIG written and read back; false: the motor driver is not as expected, everything stops */
static bool motor(bool on)
{
	uint8_t want = on ? HAP_MCFG_ON : HAP_MCFG_OFF, back = 0xff;
	if (max_write(HAP_MCONFIG, want) && max_read(HAP_MCONFIG, &back) && back == want) return true;
	hakios_say("s10_haptic: mconfig %02x not taken (read %02x%s): motor off for this run\n", want, back,
	    stuck ? ", bus held" : "");
	return false;
}

static void give_up(void)
{
	dead = true;
	pwm_run(false, 0);
	if (!stuck) (void)max_write(HAP_MCONFIG, HAP_MCFG_OFF);
	HakiosHapticsGone();
}

static void feed(uint32_t peak, uint64_t frames)
{
	if (!ready || dead || peak <= SILENT_BELOW) return;
	uint64_t us = frames * 1000000 / 48000, until;
	if (us < ACTIVE_US) us = ACTIVE_US;
	until = now_us() + us;
	if (until > run_until_us) run_until_us = until;
	if (peak > run_peak) run_peak = peak;
	thread_wakeup((event_t)&run_until_us);
}

/* From the audio server's I/O thread: s16 mono 48 kHz; never waits. */
static int
s10_haptic_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	int16_t s[256];
	int error = 0;

	while (uio_resid(uio) >= 2) {
		user_ssize_t bytes = uio_resid(uio);
		uint32_t peak = 0;

		if (bytes > (user_ssize_t)sizeof(s)) bytes = sizeof(s);
		bytes &= ~(user_ssize_t)1;
		if ((error = uiomove((caddr_t)s, (int)bytes, uio)) != 0) break;
		for (unsigned i = 0; i < bytes / 2; i++) {
			uint32_t v = s[i] < 0 ? (uint32_t)-(int32_t)s[i] : (uint32_t)s[i];
			peak = v > peak ? v : peak;
		}
		feed(peak, (uint64_t)bytes / 2);
	}
	return error;
}

static int
s10_haptic_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	return 0;
}

static const struct cdevsw s10_haptic_cdevsw = {
	.d_open = s10_haptic_open, .d_close = s10_haptic_open, .d_read = eno_rdwrt, .d_write = s10_haptic_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

static void
serve(void)
{
	bool on = false;
	uint64_t since = 0;
	unsigned said = 0;

	while (!dead) {
		uint64_t now = now_us();
		bool want = now < run_until_us && now >= rest_until_us;

		if (on && now - since >= MAX_ON_MS * 1000ull) {         /* 2 s at most, then 0.5 s rest */
			rest_until_us = now + REST_MS * 1000ull;
			want = false;
		}
		if (want != on) {
			if (want) pwm_run(true, run_peak);
			if (!motor(want)) { give_up(); return; }
			if (!want) { pwm_run(false, 0); run_peak = 0; }
			on = want;
			since = now;
			if (said < 20) { said++; hakios_say("s10_haptic: motor %s\n", on ? "on" : "off"); }
		}
		if (on || now < run_until_us) { sleep_ms(10); continue; }
		assert_wait((event_t)&run_until_us, THREAD_UNINT);
		if (now_us() < run_until_us) clear_wait(current_thread(), THREAD_AWAKENED);
		else thread_block(THREAD_CONTINUE_NULL);
	}
}

static inline bool gate_open(uint32_t g) { return !((g & (1u << 20)) && !(g & (1u << 21))); }   /* s10_audio.c's */
static inline bool qch_open(uint32_t q) { return (q & 3u) != 0; }

static bool
bring_up(void)
{
	uint8_t main1 = 0, mcfg = 0;
	bool ok = max_read(HAP_MAINCTRL1, &main1) && max_read(HAP_MCONFIG, &mcfg);

	if (!ok || !(main1 & 0x80) || mcfg != HAP_MCFG_OFF) {
		hakios_say("s10_haptic: MAX77705 motor driver not as expected (%s, main1 %02x mconfig %02x, want bit 7 and %02x): no vibrator\n",
		    ok ? "read" : stuck ? "bus held" : "no ack", main1, mcfg, HAP_MCFG_OFF);
		return false;
	}
	volatile uint8_t *cmu = (volatile uint8_t *)ml_io_map(HAP_PERIC0_PA, 0x4000);
	if (cmu == NULL) return false;
	uint32_t gate = hrd(cmu, HAP_PWM_GATE), qch = hrd(cmu, HAP_PWM_QCH);
	if (!gate_open(gate)) hwr(cmu, HAP_PWM_GATE, gate | (1u << 21));          /* CG_VAL, as the old port did */
	if (!gate_open(hrd(cmu, HAP_PWM_GATE)) || !qch_open(qch)) {
		hakios_say("s10_haptic: PWM clock gate %x qch %x stays closed: no vibrator\n", hrd(cmu, HAP_PWM_GATE), qch);
		return false;
	}
	pwm = (volatile uint8_t *)ml_io_map(HAP_PWM_PA, 0x1000);
	if (pwm == NULL) return false;
	/* the timer's clock measured, motor off (B1L-0359: 26 MHz assumed was wrong): count down 2 ms on TCNTO1 */
	uint32_t tcfg0 = hrd(pwm, 0x00), tcfg1 = hrd(pwm, 0x04), tcon0 = hrd(pwm, 0x08), keep = tcon0 & ~(0xbu << 8);
	hwr(pwm, 0x18, 0xffffffffu);
	hwr(pwm, 0x1C, 0);
	hwr(pwm, 0x08, keep | (1u << 9));
	hwr(pwm, 0x08, keep | (1u << 8));
	uint32_t c0 = hrd(pwm, 0x20);
	uint64_t t0 = mach_absolute_time(), ns;
	spin_us(2000);
	uint32_t c1 = hrd(pwm, 0x20);
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
	hwr(pwm, 0x08, keep);
	uint64_t hz = ns ? (uint64_t)(c0 - c1) * 1000000000ULL / ns : 0;
	pwm_cnt = (uint32_t)(hz * 48828 / 1000000000ULL);
	hakios_say("s10_haptic: gate %x qch %x tcfg0 %x tcfg1 %x tcon %x | timer %llu Hz -> %u counts per period\n",
	    hrd(cmu, HAP_PWM_GATE), qch, tcfg0, tcfg1, tcon0, hz, pwm_cnt);
	if (pwm_cnt > 100000 || pwm_cnt < 20) {
		hakios_say("s10_haptic: timer %s to trust: no vibrator\n", pwm_cnt < 20 ? "too slow" : "too fast");
		return false;
	}
	return true;
}

static void
s10_haptic_thread(__unused void *arg, __unused wait_result_t wr)
{
	uint32_t test = 0;
	int major;

	if (!bring_up()) {
		thread_terminate(current_thread());
		return;
	}
	major = cdevsw_add(-1, &s10_haptic_cdevsw);
	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "hakios-haptic") == NULL) {
		hakios_say("s10_haptic: /dev/hakios-haptic cannot be made: no vibrator\n");
		thread_terminate(current_thread());
		return;
	}
	ready = true;
	hakios_say("s10_haptic: ready, the motor plays what Darwin plays on its Actuator (/dev/hakios-haptic)\n");
	HakiosHapticsReady();
	if (PE_parse_boot_argn("s10_haptic_test", &test, sizeof(test)) && test != 0) {
		feed(20000, 300 * 48);
		hakios_say("s10_haptic: boot pulse 300 ms\n");
	}
	serve();
	thread_terminate(current_thread());
}

void hakios_s10_haptic_init(void);
void
hakios_s10_haptic_init(void)
{
	const struct hakios_board *b = hakios_board();
	uint32_t on = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("s10_haptic", &on, sizeof(on)) || on == 0 || b == NULL || b->name == NULL ||
	    strcmp(b->name, "beyond1lte") != 0) {
		return;
	}
	pins = (volatile uint8_t *)ml_io_map(HAP_PINS_PA, 0x1000);
	if (pins == NULL) {
		hakios_say("s10_haptic: pin page not mapped: off\n");
		return;
	}
	if (kernel_thread_start(s10_haptic_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_set_thread_name(thread, "s10-haptic");
		thread_deallocate(thread);
	}
}
