/*
 * The Galaxy S10's (beyond1lte) panel brightness: Darwin's slider (hw.backlight.level, hw.backlight.power, which
 * components/brightness/inject_brightness.c writes; board/backlight.c) to the S6E3HA9 panel's AOR, by DCS through
 * DSIM0 (0x19080000), which S-Boot leaves running in command mode.
 *
 * Ported from the old iOS port (beyond2lte-ios-refactor, drivers/display/B2LPanel.h, B1L-0371..0373): the DSIM
 * packet sequences, the closed list of commands, the AOR table and the fade are that file's, unchanged. Only three
 * DCS long writes can ever be sent: level-2 key {F0 5A 5A} / {F0 A5 A5}, AOR {B1 hi lo} inside Samsung's normal
 * (non-HBM) range 0x0014..0x0BC9, and gamma update {F7 03}; plus reads. No 0x51, no HBM, no MTP. The first anomaly
 * stops the driver for the run and the panel keeps the brightness it has.
 *
 * board/backlight.c has no backend for an Exynos DSIM, so this file reads its sysctls (the values Darwin wrote)
 * instead of adding one there: level 0..1000 (perceptual, level ^ 2.2, backlight_core.h) -> 1..1060 nits -> AOR
 * (the old port's table, B1L-0373); power 0 -> the darkest AOR (2 nits: the closed list has no 0), power 2 -> at
 * most level 150 (as backlight.c's dimmed).
 * With automatic brightness on, the level is backlight.c's hw.backlight.shown, which follows the light around the phone
 * (and is the slider's as long as no sensor has said anything).
 * shortcut: by hand, the thermal cap is not followed; read hw.backlight.shown there too if a thermal driver sets it.
 *
 * Boot-args: s10_backlight=1 on (default off: DSIM not even mapped); s10_backlight_delay=S seconds before the
 * first DSIM access (default 2, as b2l_panel_delay).
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include "kernel.h"
#include "backlight_core.h"
#include "board.h"
#include "log.h"
#include "time.h"

extern void hakios_backlight_set_external(const char *name); /* bsd/dev/board/backlight.c */
extern int kernel_sysctlbyname(const char *name, void *oldp, size_t *oldlenp, void *newp, size_t newlen); /* bsd/kern/kern_newsysctl.c */

#define DSIM_PA         0x19080000ULL
#define DSIM_LINK0      0x08
#define DSIM_LINK1      0x0c
#define DSIM_LINK3      0x14
#define DSIM_CONFIG     0x4c    /* bit18 display mode: 1 video */
#define DSIM_INTSRC     0x50    /* write 1 to clear; bit18 RX data done */
#define DSIM_INTMSK     0x54
#define DSIM_PKTHDR     0x58
#define DSIM_PAYLOAD    0x5c
#define DSIM_RXFIFO     0x60
#define DSIM_FIFOCTRL   0x68    /* bit12 RX empty, bit11 PH full, bit10 PH empty, bit9 PL full, bit8 PL empty */
#define AOR_MIN         0x0014u
#define AOR_MAX         0x0BC9u /* 2 nits: the darkest normal level, never 0 */

static volatile uint8_t *dsi;
static bool dsi_dead;
volatile uint32_t hakios_s10_aor;       /* the panel's now, for the light sensor behind it (s10_ssp.c); 0: not known */

static uint32_t
dsi_rd(uint32_t off)
{
	return *(volatile uint32_t *)(dsi + off);
}

static void
dsi_wr(uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(dsi + off) = v;
	__asm__ volatile ("dsb sy" ::: "memory");
}

static void
dsi_fail(const char *why)
{
	dsi_dead = true;
	hakios_say("s10_backlight: %s (link1 %08x fifo %08x intsrc %08x): DCS off\n", why,
	    dsi_rd(DSIM_LINK1), dsi_rd(DSIM_FIFOCTRL), dsi_rd(DSIM_INTSRC));
}

/* bounded and slept */
static bool
dsi_wait(uint32_t off, uint32_t bit, unsigned ms)
{
	for (unsigned i = 0; i <= ms; i++) {
		if (dsi_rd(off) & bit) {
			return true;
		}
		sleep_ms(1);
	}
	return false;
}

static bool
dsi_header(uint32_t id, uint32_t d0, uint32_t d1, bool bta)
{
	if (dsi_dead) {
		return false;
	}
	if (!dsi_wait(DSIM_FIFOCTRL, 1u << 10, 50)) {
		dsi_fail("header FIFO not empty");
		return false;
	}
	dsi_wr(DSIM_INTSRC, 1u << 28);
	dsi_wr(DSIM_PKTHDR, (bta ? 1u << 24 : 0) | (d1 & 0xff) << 16 | (d0 & 0xff) << 8 | (id & 0xff));
	if (!dsi_wait(DSIM_FIFOCTRL, 1u << 10, 50)) {
		dsi_fail("packet not sent in 50 ms");
		return false;
	}
	return true;
}

static bool
dsi_allowed(const uint8_t *b, unsigned n)
{
	if (n == 3 && b[0] == 0xF0) {
		return (b[1] == 0x5A && b[2] == 0x5A) || (b[1] == 0xA5 && b[2] == 0xA5);
	}
	if (n == 3 && b[0] == 0xB1) {
		uint32_t v = (uint32_t)b[1] << 8 | b[2];
		return v >= AOR_MIN && v <= AOR_MAX;
	}
	return n == 2 && b[0] == 0xF7 && b[1] == 0x03;
}

/* DCS long write 0x39: payload 4 bytes per word, low byte first, then the header with the length */
static bool
dsi_cmd(const uint8_t *b, unsigned n)
{
	if (!dsi_allowed(b, n)) {
		dsi_fail("command outside the closed list refused");
		return false;
	}
	if (dsi_dead || !dsi_wait(DSIM_FIFOCTRL, 1u << 8, 50)) {
		if (!dsi_dead) {
			dsi_fail("payload FIFO not empty");
		}
		return false;
	}
	for (unsigned i = 0; i < n; i += 4) {
		uint32_t w = 0;
		for (unsigned j = 0; j < 4 && i + j < n; j++) {
			w |= (uint32_t)b[i + j] << (8 * j);
		}
		dsi_wr(DSIM_PAYLOAD, w);
	}
	return dsi_header(0x39, n, 0, false);
}

/* returns the number of bytes read, or -1 */
static int
dsi_read(uint8_t reg, unsigned n, uint8_t *out)
{
	int got = -1;

	if (dsi_dead) {
		return -1;
	}
	for (int i = 0; !(dsi_rd(DSIM_FIFOCTRL) & (1u << 12)) && i < 64; i++) {
		(void)dsi_rd(DSIM_RXFIFO);
	}
	dsi_wr(DSIM_INTSRC, 1u << 18);
	if (!dsi_header(0x37, n, 0, false) || !dsi_header(0x06, reg, 0, true)) {
		return -1;
	}
	if (!dsi_wait(DSIM_INTSRC, 1u << 18, 100)) {
		dsi_fail("no read answer in 100 ms");
		return -1;
	}
	for (int k = 0; !(dsi_rd(DSIM_FIFOCTRL) & (1u << 12)) && k < 16; k++) {
		uint32_t w = dsi_rd(DSIM_RXFIFO);
		switch (w & 0xff) {
		case 0x02:
			hakios_say("s10_backlight: read %02x: error report %04x\n", reg, (w >> 8) & 0xffff);
			return -1;
		case 0x08:
			break;  /* end of transmission */
		case 0x21: case 0x11:
			if (n >= 1) {
				out[0] = (uint8_t)(w >> 8);
				got = 1;
			}
			break;
		case 0x22: case 0x12:
			if (n >= 2) {
				out[0] = (uint8_t)(w >> 8);
				out[1] = (uint8_t)(w >> 16);
				got = 2;
			}
			break;
		case 0x1c: case 0x1a: {
			unsigned size = (w >> 8) & 0xffff;
			if (size > n) {
				dsi_fail("read longer than asked");
				return -1;
			}
			for (unsigned i = 0; i < size; i += 4) {
				uint32_t p = dsi_rd(DSIM_RXFIFO);
				for (unsigned j = 0; j < 4 && i + j < size; j++) {
					out[i + j] = (uint8_t)(p >> (8 * j));
				}
			}
			got = (int)size;
			break;
		}
		default:
			dsi_fail("unknown answer type");
			return -1;
		}
	}
	return got;
}

static const uint8_t key2_on[3] = { 0xF0, 0x5A, 0x5A }, key2_off[3] = { 0xF0, 0xA5, 0xA5 }, gamma_upd[2] = { 0xF7, 0x03 };

/* writes the AOR, latches it, reads it back; level-2 key closed again in every case */
static bool
panel_set_aor(uint32_t v)
{
	uint8_t aor[3] = { 0xB1, (uint8_t)(v >> 8), (uint8_t)v }, rb[2] = { 0, 0 };
	bool ok = dsi_cmd(key2_on, 3) && dsi_cmd(aor, 3) && dsi_cmd(gamma_upd, 2) &&
	    dsi_read(0xB1, 2, rb) == 2 && ((uint32_t)rb[0] << 8 | rb[1]) == v;
	bool was_dead = dsi_dead;

	dsi_dead = false;       /* the key is closed even after a failure */
	dsi_cmd(key2_off, 3);
	dsi_dead = dsi_dead || was_dead || !ok;
	if (!ok) {
		hakios_say("s10_backlight: AOR %04x -> read back %02x%02x FAILED\n", v, rb[0], rb[1]);
	}
	return ok;
}

/* B1L-0373: nits (16.16) 1..1060 on a log scale -> the whole normal AOR table (vtotal 3064, beyond1 a3 s0). */
static const uint32_t bl_nits[64] = {
	65536u, 73198u, 81756u, 91315u, 101991u, 113916u, 127234u, 142110u,
	158725u, 177283u, 198010u, 221161u, 247018u, 275899u, 308156u, 344184u,
	384425u, 429371u, 479571u, 535641u, 598266u, 668213u, 746339u, 833598u,
	931059u, 1039916u, 1161499u, 1297298u, 1448973u, 1618382u, 1807598u, 2018936u,
	2254983u, 2518628u, 2813097u, 3141994u, 3509346u, 3919646u, 4377918u, 4889769u,
	5461464u, 6099999u, 6813190u, 7609765u, 8499472u, 9493201u, 10603114u, 11842793u,
	13227412u, 14773915u, 16501231u, 18430498u, 20585328u, 22992093u, 25680250u, 28682696u,
	32036178u, 35781738u, 39965215u, 44637810u, 49856709u, 55685784u, 62196374u, 69468160u
};
static const uint16_t bl_aor[64] = {
	3017, 3014, 3010, 3007, 3003, 2999, 2994, 2989, 2984, 2979, 2973, 2967, 2960, 2953, 2945, 2937,
	2928, 2919, 2909, 2899, 2887, 2875, 2862, 2849, 2834, 2818, 2801, 2783, 2764, 2743, 2722, 2698,
	2673, 2646, 2618, 2587, 2554, 2520, 2482, 2443, 2400, 2355, 2306, 2254, 2199, 2139, 2076, 2009,
	1936, 1859, 1777, 1689, 1594, 1494, 1386, 1272, 1149, 1018, 878, 728, 568, 398, 215, 20
};

static uint32_t
aor_for(uint32_t nits16)
{
	if (nits16 <= bl_nits[0]) {
		return bl_aor[0];
	}
	for (unsigned i = 1; i < 64; i++) {
		if (nits16 <= bl_nits[i]) {
			uint32_t lo = bl_nits[i - 1], hi = bl_nits[i], a = bl_aor[i - 1], b = bl_aor[i];
			uint32_t aor = a - (uint32_t)((uint64_t)(a - b) * (nits16 - lo) / (hi - lo));
			return aor < AOR_MIN ? AOR_MIN : aor > AOR_MAX ? AOR_MAX : aor;
		}
	}
	return bl_aor[63];
}

/* what Darwin asks (board/backlight.c's sysctls) as an AOR */
static uint32_t
wanted_aor(void)
{
	uint32_t level = 600, power = 1, automatic = 0;
	size_t size = sizeof(automatic);

	(void)kernel_sysctlbyname("hw.backlight.auto", &automatic, &size, NULL, 0);
	size = sizeof(level);
	(void)kernel_sysctlbyname(automatic != 0 ? "hw.backlight.shown" : "hw.backlight.level", &level, &size, NULL, 0);
	size = sizeof(power);
	(void)kernel_sysctlbyname("hw.backlight.power", &power, &size, NULL, 0);
	if (power == 0) {
		return AOR_MAX;
	}
	if (power == 2 && level > 150) {
		level = 150;
	}
	/* 1 nit at level 0, 1060 at 1000, the light growing as level ^ 2.2 (backlight_core.h) */
	return aor_for(65536u + (uint32_t)((uint64_t)1059 * 65536u * bl_light_q16(level) / 65535));
}

/* fade: each step goes a quarter of the way (at least one line), ~16 ms apart, toward the newest wish */
static void
panel_link(uint32_t cur)
{
	unsigned logged = 0;

	for (;;) {
		uint32_t tgt = wanted_aor(), steps = 0;

		while (cur != tgt && !dsi_dead) {
			uint32_t d = (cur > tgt ? cur - tgt : tgt - cur) / 4;
			if (d == 0) {
				d = 1;
			}
			cur = cur > tgt ? cur - d : cur + d;
			if (!panel_set_aor(cur)) {
				break;
			}
			hakios_s10_aor = cur;
			steps++;
			sleep_ms(16);
			tgt = wanted_aor();     /* newer wish: re-aim */
		}
		if ((steps != 0 && logged < 200) || dsi_dead) {
			logged++;
			hakios_say("s10_backlight: AOR %04x (%u steps)%s\n", cur, steps,
			    dsi_dead ? ": DCS off, brightness left as is" : "");
		}
		if (dsi_dead) {
			return;
		}
		sleep_ms(50);
	}
}

static void
s10_backlight_thread(__unused void *arg, __unused wait_result_t wr)
{
	uint32_t delay = 2, cfg, fifo, dphy, start;
	uint8_t pm = 0, id[3] = { 0, 0, 0 }, aor[2] = { 0, 0 };
	int npm, nid, naor = -1;

	(void)PE_parse_boot_argn("s10_backlight_delay", &delay, sizeof(delay));
	sleep_ms(delay * 1000);
	cfg = dsi_rd(DSIM_CONFIG);
	fifo = dsi_rd(DSIM_FIFOCTRL);
	dphy = dsi_rd(0x1c);
	hakios_say("s10_backlight: DSIM link0 %08x link1 %08x link3 %08x config %08x intsrc %08x intmsk %08x fifo %08x mipi %08x dphy %08x\n",
	    dsi_rd(DSIM_LINK0), dsi_rd(DSIM_LINK1), dsi_rd(DSIM_LINK3), cfg, dsi_rd(DSIM_INTSRC), dsi_rd(DSIM_INTMSK), fifo,
	    dsi_rd(0x18), dphy);
	/* B1L-0372: command mode, both transmit FIFOs empty, the clock lane not in ULPS (DPHY_STATUS bit 9) */
	if (cfg & (1u << 18)) {
		dsi_fail("video mode, not the command mode expected");
	} else if ((fifo & 0x500) != 0x500) {
		dsi_fail("transmit FIFOs not empty");
	} else if (dphy & (1u << 9)) {
		dsi_fail("clock lane in ULPS");
	}
	npm = dsi_read(0x0A, 1, &pm);
	nid = dsi_read(0x04, 3, id);
	hakios_say("s10_backlight: power mode (%d) %02x, id (%d) %02x %02x %02x\n", npm, pm, nid, id[0], id[1], id[2]);
	if (dsi_cmd(key2_on, 3)) {
		naor = dsi_read(0xB1, 2, aor);
		dsi_cmd(key2_off, 3);
	}
	start = (uint32_t)aor[0] << 8 | aor[1];
	if (dsi_dead || naor != 2 || start < AOR_MIN || start > AOR_MAX) {
		hakios_say("s10_backlight: start AOR (%d) %04x unknown: the panel keeps the bootloader's brightness\n", naor, start);
		return;
	}
	hakios_say("s10_backlight: slider linked, start AOR %04x, range %04x..%04x\n", start, AOR_MIN, AOR_MAX);
	hakios_s10_aor = start;
	hakios_backlight_set_external("s10-dcs");	/* hw.backlight.backend: the brightness slider is offered */
	panel_link(start);
}

void hakios_s10_backlight_init(void);
void
hakios_s10_backlight_init(void)
{
	const struct hakios_board *b = hakios_board();
	uint32_t on = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("s10_backlight", &on, sizeof(on)) || on == 0 || b == NULL || b->name == NULL ||
	    strcmp(b->name, "beyond1lte") != 0) {
		return;
	}
	dsi = (volatile uint8_t *)ml_io_map(DSIM_PA, 0x1000);
	if (dsi == NULL) {
		hakios_say("s10_backlight: DSIM not mapped: off\n");
		return;
	}
	if (kernel_thread_start(s10_backlight_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_set_thread_name(thread, "s10-backlight");
		thread_deallocate(thread);
	}
}
