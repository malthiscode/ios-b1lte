/*
 * The Galaxy S10's keys (board "beyond1lte"): power, volume up, volume down and Bixby, which is posted as the home
 * button. Read-only, from the Exynos 9820's ALIVE GPIO block (0x15850000), as our ios-27 kernel's B2LInput.cpp does:
 * active low, GPA2.4 (data 0x44, bit 4) power, GPA0.3 / GPA0.4 / GPA0.6 (data 0x04) volume up, volume down, Bixby.
 * Polled every 16 ms; a change counts once two looks in a row agree. Boot-arg sec_keys=0: not started.
 */
#include <kern/clock.h>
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
#include "time.h"

#define GPIO_ALIVE_PHYS 0x15850000ULL

static volatile uint8_t *gpio;
static const struct {
	uint32_t data, bit, button;
	const char *name;
} keys[4] = {
	{ 0x44, 1u << 4, HAKIOS_BUTTON_LOCK, "power" },
	{ 0x04, 1u << 3, HAKIOS_BUTTON_VOLUME_UP, "volume up" },
	{ 0x04, 1u << 4, HAKIOS_BUTTON_VOLUME_DOWN, "volume down" },
	{ 0x04, 1u << 6, HAKIOS_BUTTON_HOME, "Bixby (home)" },
};

static bool
key_down(unsigned k)
{
	return (*(volatile uint32_t *)(gpio + keys[k].data) & keys[k].bit) == 0;
}

static void
sec_keys_thread(__unused void *arg, __unused wait_result_t wr)
{
	bool stable[4], seen[4];
	unsigned said = 0;

	for (unsigned k = 0; k < 4; k++) {
		stable[k] = seen[k] = key_down(k);
	}
	for (;;) {
		sleep_ms(16);
		for (unsigned k = 0; k < 4; k++) {
			bool down = key_down(k);

			if (down == seen[k] && down != stable[k]) {
				stable[k] = down;
				hakios_touch_post(down ? HAKIOS_BUTTON_DOWN : HAKIOS_BUTTON_UP, keys[k].button, 0, 0);
				if (said++ < 32) {
					hakios_say("sec_keys: %s %s\n", keys[k].name, down ? "down" : "up");
				}
			}
			seen[k] = down;
		}
	}
}

void hakios_sec_keys_init(void);
void
hakios_sec_keys_init(void)
{
	const struct hakios_board *b = hakios_board();
	int32_t enabled = 1;
	thread_t thread;

	(void)PE_parse_boot_argn("sec_keys", &enabled, sizeof(enabled));
	if (enabled <= 0 || b == NULL || b->name == NULL || strcmp(b->name, "beyond1lte") != 0) {
		return;
	}
	gpio = (volatile uint8_t *)ml_io_map(GPIO_ALIVE_PHYS, 0x1000);
	hakios_say("sec_keys: GPA0 %#x GPA2 %#x: power, volume up, volume down, Bixby as home\n",
	    *(volatile uint32_t *)(gpio + 0x04), *(volatile uint32_t *)(gpio + 0x44));
	if (kernel_thread_start(sec_keys_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_set_thread_name(thread, "s10-keys");
		thread_deallocate(thread);
	}
}
