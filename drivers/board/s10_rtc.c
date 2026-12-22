/*
 * The Galaxy S10's (beyond1lte) time of day at boot, from the clock its PMIC (S2MPS19) keeps while the phone is off, in UTC
 * as Android sets it. Asked by the platform expert (GenericARMPE.cpp, findBootEpoch()) when neither epoch= nor the loader
 * gave the time. From the old iOS port (beyond2lte-ios-refactor, platform/s10/kernel/B2LCPU.cpp, BSD-2-Clause, B1L-0207),
 * where it was right on the phone; the registers are Samsung's rtc-s2mps19.c's, read as data.
 *
 * NO REGISTER OF THE PMIC IS WRITTEN, and the clock is never set, not even once the network has said the time. (The question
 * itself goes to the APM through its mailbox.) The registers show the time last copied into them, which Samsung's driver
 * asks for by a bit written to the update register before each reading; that is not done here, so the time is that of the last
 * copy, S-Boot's if it looks at the clock -- NOT KNOWN: a time that is late by more than the boot says that it does not.
 *
 * Boot-arg:
 *   s10_rtc=1    on (default off: nothing asked)
 */
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>
#include "kernel.h"
#include "board.h"
#include "log.h"
#include "s10_acpm.h"
#include "s10_power_calc.h"

#define RTC             2u              /* the PMIC's block */
#define RTC_SECOND      0x05u           /* ... to the year, 0x0B */

int64_t hakios_s10_rtc_seconds(int64_t earliest);
int64_t
hakios_s10_rtc_seconds(int64_t earliest)
{
	const struct hakios_board *b = hakios_board();
	struct s10_acpm apm = { 0 };
	uint32_t on = 0, a[3];
	uint8_t d[7];
	int64_t epoch;
	int e;

	if (!PE_parse_boot_argn("s10_rtc", &on, sizeof(on)) || on == 0 || b == NULL || b->name == NULL ||
	    strcmp(b->name, "beyond1lte") != 0) {
		return 0;
	}
	if (!s10_acpm_open(&apm)) {
		hakios_say("s10_rtc: the APM's channel to the PMIC is not as expected: no time\n");
		return 0;
	}
	e = s10_acpm_pmic(&apm, RTC, RTC_SECOND, S10_PMIC_BULK_READ, sizeof(d), a);
	if (e != 0) {
		hakios_say("s10_rtc: the PMIC's clock is not read (%d): no time\n", e);
		return 0;
	}
	for (unsigned i = 0; i < sizeof(d); i++) {
		d[i] = (uint8_t)(a[1 + i / 4] >> (8 * (i % 4)));
	}
	epoch = s10_rtc_epoch(d, earliest);
	hakios_say("s10_rtc: the PMIC's clock says 20%02u-%02u-%02u %02u:%02u:%02u UTC (as last copied): %s (%lld)\n", d[6] & 0x7f, d[5] & 0xf,
	    d[4] & 0x1f, d[2] & 0x1f, d[1] & 0x7f, d[0] & 0x7f, epoch != 0 ? "taken" : "NOT TAKEN, no date or not a likely one", epoch);
	return epoch;
}
