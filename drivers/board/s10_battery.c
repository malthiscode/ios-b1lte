/*
 * The Galaxy S10's (beyond1lte) battery, READ ONLY: the MAX77705's fuel gauge (0x36) and charger (0x69), every 15 seconds,
 * handed to board/battery.c (hakios_battery_report()), and by it to the power source Darwin reads by itself
 * (BoardBattery.cpp): the status bar, the lock screen, Settings, and kern.hakios.battery_*.
 *
 * Ported from the old iOS port (beyond2lte-ios-refactor, drivers/battery/B2LBattery.h, BSD-2-Clause, B1L-0354/0355), which
 * read these registers on the phone; what they mean is Samsung's max77705_fuelgauge.c and max77705_charger.c, read as data.
 * The one message sent is: START, address, a register's number, a repeated START, address, its bytes read, STOP. NO VALUE IS
 * EVER WRITTEN TO THE CHIP; the registers that are cleared by reading them are not among these. The charger goes on as S-Boot
 * set it.
 *
 * The bus (gpm12-0 SCL, gpm13-0 SDA, by hand) is also the vibration motor's (s10_haptic.c): one lock, held for one message.
 *
 * Boot-arg:
 *   s10_battery=1   on (default off: nothing read). The loader's battery=0 stays: that is a Qualcomm phone's.
 */
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/board/input.h>
#include <sys/systm.h>
#include "kernel.h"
#include "board.h"
#include "log.h"
#include "s10_i2c.h"
#include "s10_power_calc.h"

#define GAUGE           0x36
#define CHARGER         0x69
#define EVERY_MS        15000

static const struct {
	uint8_t address, reg, bytes;
} regs[BAT_REGS] = {
	[BAT_STATUS] = { GAUGE, 0x00, 2 }, [BAT_REPCAP] = { GAUGE, 0x05, 2 }, [BAT_SOC] = { GAUGE, 0x06, 2 },
	[BAT_TEMP] = { GAUGE, 0x08, 2 }, [BAT_VCELL] = { GAUGE, 0x09, 2 }, [BAT_AVG] = { GAUGE, 0x0b, 2 },
	[BAT_CONFIG] = { GAUGE, 0x1d, 2 }, [BAT_FULL] = { GAUGE, 0x35, 2 }, [BAT_INT_OK] = { CHARGER, 0xb2, 1 },
	[BAT_DTLS1] = { CHARGER, 0xb4, 1 },
};

static struct s10_i2c bus = { .off = { 0x180, 0x1A0 }, .pin = { 0, 0 } };       /* gpm12-0, gpm13-0 */

static int
look(uint16_t out[BAT_REGS])
{
	for (unsigned i = 0; i < BAT_REGS; i++) {
		uint8_t in[2] = { 0, 0 };
		int e;

		lck_mtx_lock(&hakios_s10_max_lock);
		e = s10_i2c_transfer(&bus, regs[i].address, &regs[i].reg, 1, in, regs[i].bytes);
		lck_mtx_unlock(&hakios_s10_max_lock);
		if (e != S10_I2C_OK) {
			return e;
		}
		out[i] = (uint16_t)(in[0] | in[1] << 8);
	}
	return S10_I2C_OK;
}

static void
s10_battery_thread(__unused void *arg, __unused wait_result_t result)
{
	struct s10_battery_view v, said = { .percent = -1 };
	unsigned failures = 0;

	for (;; sleep_ms(EVERY_MS)) {
		uint16_t r[BAT_REGS];
		int e = look(r);

		if (e != S10_I2C_OK || !s10_battery_view(r, &v)) {
			failures++;
			hakios_say("s10_battery: %s, status %04x VCELL %04x SOC %04x: not believed (%u in a row)\n", s10_i2c_error(e),
			    e == S10_I2C_OK ? r[BAT_STATUS] : 0, e == S10_I2C_OK ? r[BAT_VCELL] : 0, e == S10_I2C_OK ? r[BAT_SOC] : 0,
			    failures);
			if (e == S10_I2C_HELD || failures >= 5) {
				hakios_say("s10_battery: given up: iOS keeps the last level\n");
				break;
			}
			continue;
		}
		failures = 0;
		struct hakios_battery_state b = {
			.size = sizeof(b), .percent_hundredths = v.percent * 100, .voltage_uv = v.mv * 1000, .current_ua = v.ma * 1000,
			.temperature_hundredths = v.centi_c, .present = 1, .external = v.external, .status = v.status,
			.charge_uah = v.charge_mah * 1000, .full_uah = v.full_mah * 1000,
			.design_uah = 3400000,                  /* battery,battery_full_capacity of the phone's device tree */
		};
		hakios_battery_report(&b);
		if (v.percent != said.percent || v.external != said.external || v.status != said.status) {
			hakios_say("s10_battery: %d %%, %d mV, %d mA, %s, charger state %x; %d of %d mAh; temperature register %04x, "
			    "CONFIG %04x: %s\n", v.percent, v.mv, v.ma, !v.external ? "on battery" : v.status == 4 ? "full" : "on a cable",
			    r[BAT_DTLS1] & 0xf, v.charge_mah, v.full_mah, r[BAT_TEMP], r[BAT_CONFIG],
			    v.centi_c == -27300 ? "not measured by the gauge" : "measured by the gauge");
			said = v;
		}
	}
	thread_terminate(current_thread());
}

void hakios_s10_battery_init(void);
void
hakios_s10_battery_init(void)
{
	const struct hakios_board *b = hakios_board();
	uint32_t on = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("s10_battery", &on, sizeof(on)) || on == 0 || b == NULL || b->name == NULL ||
	    strcmp(b->name, "beyond1lte") != 0) {
		return;
	}
	bus.pins = (volatile uint8_t *)ml_io_map(S10_ALIVE_PINS, 0x1000);
	if (bus.pins != NULL && kernel_thread_start(s10_battery_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
