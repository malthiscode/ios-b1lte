/*
 * The Galaxy S10's touch screen: a Samsung LSI sec_ts controller on the Exynos 9820's HSI2C at 0x104b0000.
 * Written from beyond2lte-ios (drivers/input/B2LInput.cpp and B2LSecTsParser.c): the same transfers, command
 * sequence and event format. The S10's UEFI (Mu, B2LTouchDxe) powers the chip and sets the bus's timings; this
 * driver reuses them and never changes a voltage, a clock or the chip's firmware.
 *
 * Only with touchscreen=1 on the board "beyond1lte". The chip's attention line (gpa1-0, low while it has events; the
 * phone's device tree) is looked at every 4 ms and the chip read only when it is low, once the line has proved to say
 * what the reads find; until then, and if it stops doing so, the chip is read every 10 ms. Every finger the chip
 * reports (its touch ids 1 to 10) goes to /dev/hakios-touch as finger id - 1.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/board/input.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include "kernel.h"
#include "board.h"
#include "log.h"
#include "time.h"

#define HSI2C_PHYS      0x104b0000ULL
#define EVENT_SIZE      8
#define FINGERS         16              /* a 4-bit touch id */
#define COORD_MAX       4095
#define ALIVE_PHYS      0x15850000ULL   /* the pins of the always-on block */
#define GPA1_DAT        0x24
#define LINE_PROVED     8               /* reads in a row with events and the line low before them */
#define LINE_CHECK_US   500000          /* the chip read all the same this often, to catch a line that lies */

static volatile uint8_t *i2c, *alive;
static uint32_t timeout_us = 100000;
static uint8_t last_command;
static unsigned transfer_logs;
static const char *last_stage = "not started";
static uint64_t events_read, events_posted, transfers_failed;
static uint32_t line_agrees;
static uint64_t chip_reads, chip_read_us;
SYSCTL_DECL(_kern_hakios);
SYSCTL_UINT(_kern_hakios, OID_AUTO, touch_line, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &line_agrees, 0,
    "reads in a row that found events with the touch chip's line low (8: the line is trusted)");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, touch_reads, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &chip_reads, "reads of the touch chip");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, touch_read_us, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &chip_read_us,
    "microseconds from the start of those reads to their events handed on");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, touch_events, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &events_posted, "touch events handed on");

static struct {
	bool down;
	uint32_t x, y;
} finger[FINGERS];

static uint32_t
r(unsigned off)
{
	uint32_t v = *(volatile uint32_t *)(i2c + off);
	__asm__ volatile ("dmb oshld" ::: "memory");
	return v;
}

static void
w(unsigned off, uint32_t v)
{
	*(volatile uint32_t *)(i2c + off) = v;
	__asm__ volatile ("dsb oshst" ::: "memory");
}

static void
quiesce(void)
{
	w(0x20, 0);
	w(0x24, r(0x24));
	w(0x44, r(0x44) & ~(1u << 31));
	w(0, r(0) & ~0xc0u);
}

static void
reset_controller(void)
{
	w(0, r(0) | (1u << 31));
	w(0, r(0) & ~(1u << 31));
	w(0, 8);
	w(8, 0x00ffffff);
	w(0x40, r(0x40) | (1u << 31));
}

/* One HSI2C message, as B2LInput::message: the address and timings are the firmware's. */
static bool
message(uint8_t *buf, unsigned n, bool read)
{
	if (buf == NULL || n == 0 || n > 256) {
		return false;
	}
	uint32_t budget = (n > 8 && timeout_us < 100000) ? 100000 : timeout_us;
	uint64_t begin = now_us();
	unsigned level = n < 8 ? n : 8, at = 0;

	w(0x48, r(0x48) & ~(1u << 31));
	w(4, 3u | (level << 4) | (level << 16));
	w(0, (r(0) & ~0xc0u) | 8u | (read ? 0x40u : 0x80u));
	w(0x40, r(0x40) | (1u << 31));
	w(0x70, (r(0x70) & ~0xff0fffffu) | (0x48u << 10));
	w(0x24, r(0x24));
	w(0x20, 0x80);
	w(0x44, (r(0x44) & ~0x8003ffffu) | 0x80020000u | (read ? 0x10000u : 0) | n);
	while (now_us() - begin < budget) {
		unsigned before = at;

		while (at < n && now_us() - begin < budget) {
			uint32_t fifo = r(0x30);

			if (read) {
				if (fifo & (1u << 24)) {
					break;
				}
				buf[at++] = (uint8_t)r(0x38);
			} else {
				if ((fifo & 0x7f) >= 16) {
					break;
				}
				w(0x34, buf[at++]);
			}
		}
		if (at == n && (r(0x24) & 0x80) && (read || (r(0x30) & 0x100))) {
			quiesce();
			return true;
		}
		if (at == before || at == n) {
			sleep_us(100);          /* (a byte takes about 25 us, and the controller holds 64) */
		}
	}
	if (at == n && (r(0x24) & 0x80) && (read || (r(0x30) & 0x100))) {
		quiesce();
		return true;
	}
	if (transfer_logs++ < 12) {
		hakios_say("sec_ts: cmd 0x%x %s %u/%u bytes timed out: ctrl 0x%x int 0x%x fifo 0x%x\n", last_command,
		    read ? "read" : "write", at, n, r(0), r(0x24), r(0x30));
	}
	reset_controller();
	quiesce();
	return false;
}

static bool
write_command(uint8_t *data, unsigned n)
{
	last_command = data[0];
	reset_controller();
	return message(data, n, false);
}

static bool
command(uint8_t cmd, uint8_t *data, unsigned n)
{
	last_command = cmd;
	reset_controller();
	return message(&cmd, 1, false) && message(data, n, true);
}

/* B2LInput::initializeTouch: read the chip's state, then clear its events, set its functions, start sensing. */
static bool
start_chip(void)
{
	uint8_t boot = 0, integrity = 0, id[5] = {0};
	uint8_t clear = 0x62, functions[3] = {0x30, 0x61, 0x00}, sense = 0x10;
	const char *stage = "timing";
	bool ready = false;

	timeout_us = 100000;
	if (r(0x60) && r(0x64)) {
		stage = "device-id";
		if (command(0x22, id, sizeof(id))) {
			stage = "integrity";
			if (command(0x21, &integrity, 1)) {
				stage = "boot-status";
				if (command(0x55, &boot, 1) && boot == 0x20 && (integrity & 0x80)) {
					stage = "clear-events";
					if (write_command(&clear, 1)) {
						stage = "touch-functions";
						if (write_command(functions, 3)) {
							stage = "sense-on";
							ready = write_command(&sense, 1);
							if (ready) {
								stage = "ready";
							}
						}
					}
				}
			}
		}
	}
	timeout_us = 20000;
	last_stage = stage;
	hakios_say("sec_ts: %s (boot 0x%x integrity 0x%x id %02x%02x%02x%02x%02x)\n", stage, boot, integrity, id[0], id[1],
	    id[2], id[3], id[4]);
	quiesce();
	return ready;
}

/* A coordinate event (B2LSecTsParseEvent), for any of the fingers. */
static void
event(const uint8_t *e)
{
	unsigned action = (e[0] >> 6) & 3, id = (e[0] >> 2) & 0xf, type = ((e[6] >> 6) << 2) | (e[7] >> 6);
	uint32_t x = ((uint32_t)e[1] << 4) | (e[3] >> 4), y = ((uint32_t)e[2] << 4) | (e[3] & 0xf);

	events_read++;
	if ((e[0] & 3) != 0 || id == 0 || action == 0) {
		return;
	}
	events_posted++;
	x = (x > COORD_MAX ? COORD_MAX : x) * 65535 / COORD_MAX;
	y = (y > COORD_MAX ? COORD_MAX : y) * 65535 / COORD_MAX;
	if (action == 3) {                              /* release */
		if (finger[id].down) {
			finger[id].down = false;
			hakios_touch_post(HAKIOS_TOUCH_UP, id - 1, x, y);
		}
		return;
	}
	if (type != 0 && type != 3 && type != 4) {     /* normal, glove, stylus: not a palm or a hover */
		return;
	}
	if (!finger[id].down) {
		finger[id].down = true;
		finger[id].x = x;
		finger[id].y = y;
		hakios_touch_post(HAKIOS_TOUCH_DOWN, id - 1, x, y);
	} else if (x != finger[id].x || y != finger[id].y) {
		finger[id].x = x;
		finger[id].y = y;
		hakios_touch_post(HAKIOS_TOUCH_MOVE, id - 1, x, y);
	}
}

static void
release_all(void)
{
	for (unsigned id = 1; id < FINGERS; id++) {
		if (finger[id].down) {
			finger[id].down = false;
			hakios_touch_post(HAKIOS_TOUCH_UP, id - 1, finger[id].x, finger[id].y);
		}
	}
}

__attribute__((noreturn))
static void
sec_ts_thread(__unused void *arg, __unused wait_result_t wr)
{
	unsigned attempts = 0, failures = 0;
	uint32_t panic_s = 0;
	uint64_t start = now_us(), last_read = 0;
	bool ready = false;

	/* sec_ts_panic=S: after S seconds, a panic that says how the touch screen went (the log is then kept) */
	PE_parse_boot_argn("sec_ts_panic", &panic_s, sizeof(panic_s));
	for (;;) {
		if (panic_s != 0 && now_us() - start > (uint64_t)panic_s * 1000000) {
			panic("sec_ts_panic: stage %s, ready %d, attempts %u, events read %llu posted %llu, transfers failed %llu, "
			    "timings 0x%x 0x%x ctrl 0x%x", last_stage, ready, attempts, events_read, events_posted, transfers_failed,
			    r(0x60), r(0x64), r(0));
		}
		if (!ready) {
			if (attempts < 4) {
				attempts++;
				ready = start_chip();
			}
			if (!ready) {
				sleep_ms(1000);
				continue;
			}
		}
		bool low = (*(volatile uint32_t *)(alive + GPA1_DAT) & 1) == 0;
		uint64_t now = now_us();

		if (!low && line_agrees >= LINE_PROVED && now - last_read < LINE_CHECK_US) {
			sleep_ms(4);
			continue;
		}
		last_read = now;
		/* the first event, then up to 31 more in one read (READ_ONE, READ_ALL) */
		uint8_t events[32][EVENT_SIZE] = {{0}};
		bool ok = command(0x60, events[0], EVENT_SIZE);

		if (ok && events[0][0]) {
			unsigned more = events[0][7] & 0x3f;

			event(events[0]);
			if (more > 31) {
				more = 31;
			}
			if (more != 0 && (ok = command(0x61, events[1], more * EVENT_SIZE))) {
				for (unsigned i = 1; i <= more; i++) {
					event(events[i]);
				}
			}
		}
		chip_reads++;
		chip_read_us += now_us() - now;
		if (ok && low != (events[0][0] != 0)) {
			line_agrees = 0;
		} else if (ok && low && line_agrees < LINE_PROVED) {
			line_agrees++;
		}
		if (!ok) {
			transfers_failed++;
		}
		if (ok) {
			failures = 0;
		} else if (++failures >= 3) {
			/* never off for the whole run: lift every finger, start the chip again in 1 s */
			hakios_say("sec_ts: 3 transfers failed: starting the chip again\n");
			release_all();
			quiesce();
			failures = 0;
			attempts = 0;
			ready = false;
		}
		sleep_ms(line_agrees >= LINE_PROVED ? 4 : 10);
	}
}

void hakios_sec_ts_init(void);

void
hakios_sec_ts_init(void)
{
	const struct hakios_board *b = hakios_board();
	int32_t enabled = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("touchscreen", &enabled, sizeof(enabled)) || enabled <= 0) {
		return;
	}
	if (b == NULL || b->name == NULL || strcmp(b->name, "beyond1lte") != 0) {
		return;
	}
	i2c = (volatile uint8_t *)ml_io_map(HSI2C_PHYS, 0x1000);
	alive = (volatile uint8_t *)ml_io_map(ALIVE_PHYS, 0x1000);
	hakios_say("sec_ts: HSI2C at 0x%llx, slave address 0x%x, timings 0x%x 0x%x\n", HSI2C_PHYS, r(0x70) >> 10 & 0x3ff,
	    r(0x60), r(0x64));
	if (kernel_thread_start(sec_ts_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_set_thread_name(thread, "s10-touch");
		thread_deallocate(thread);
	} else {
		hakios_say("sec_ts: cannot start the touch screen's thread\n");
	}
}
