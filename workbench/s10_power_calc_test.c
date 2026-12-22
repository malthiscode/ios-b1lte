/* The Galaxy S10's battery and clock, what their registers say (drivers/board/s10_power_calc.h). */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "../drivers/board/s10_power_calc.h"

int
main(void)
{
	/* 57.5 %, 3.9 V, -400 mA, on battery, the host's temperature */
	uint16_t r[BAT_REGS] = { [BAT_REPCAP] = 1900, [BAT_SOC] = 57 << 8 | 128, [BAT_TEMP] = 25 << 8, [BAT_VCELL] = 49920,
		[BAT_AVG] = (uint16_t)-1280, [BAT_CONFIG] = 0x300, [BAT_FULL] = 3300, [BAT_DTLS1] = 8 };
	struct s10_battery_view v;

	assert(s10_battery_view(r, &v) && v.percent == 57 && v.mv == 3900 && v.ma == -400 && v.status == 2 && !v.external);
	assert(v.charge_mah == 1900 && v.full_mah == 3300 && v.centi_c == -27300);
	r[BAT_SOC] = 0;                                                 /* a gauge that forgot its level, then an empty battery */
	assert(!s10_battery_view(r, &v));
	r[BAT_VCELL] = 3300 * 64 / 5;
	assert(s10_battery_view(r, &v) && v.percent == 0);
	r[BAT_SOC] = 57 << 8, r[BAT_VCELL] = 49920;
	r[BAT_CONFIG] = 0x200, r[BAT_TEMP] = (uint16_t)(-5 * 256);
	assert(s10_battery_view(r, &v) && v.centi_c == -500);
	r[BAT_INT_OK] = 0x40, r[BAT_DTLS1] = 1;                         /* a cable */
	assert(s10_battery_view(r, &v) && v.external && v.status == 1 && v.percent == 57);
	r[BAT_DTLS1] = 4;                                               /* done */
	assert(s10_battery_view(r, &v) && v.status == 4 && v.percent == 100);
	r[BAT_STATUS] = 8;                                              /* no battery */
	assert(!s10_battery_view(r, &v));
	memset(r, 0, sizeof(r));                                        /* a bus held low */
	assert(!s10_battery_view(r, &v));
	memset(r, 0xff, sizeof(r));                                     /* nobody on the bus */
	assert(!s10_battery_view(r, &v));

	/* the clock against the C library's, every 7 h 13 min 11 s of ten years; read on the phone in B1L-0207 */
	const int64_t from = 1794960000;
	assert(s10_rtc_epoch((const uint8_t[7]){ 39, 29, 0, 0, 13, 11, 26 }, 0x60000000) == 1794529779);
	for (int64_t t = from; t < from + 3652LL * 86400; t += 25991) {
		time_t now = (time_t)t;
		struct tm tm;

		gmtime_r(&now, &tm);
		uint8_t d[7] = { (uint8_t)tm.tm_sec, (uint8_t)tm.tm_min, (uint8_t)(tm.tm_hour | (tm.tm_hour > 11 ? 0x40 : 0)),
			(uint8_t)(1 << tm.tm_wday), (uint8_t)tm.tm_mday, (uint8_t)(tm.tm_mon + 1), (uint8_t)(tm.tm_year - 100) };
		assert(s10_rtc_epoch(d, from) == t);
	}
	assert(s10_rtc_epoch((const uint8_t[7]){ 0, 0, 0, 1, 1, 1, 0 }, from) == 0);            /* the PMIC lost its power */
	assert(s10_rtc_epoch((const uint8_t[7]){ 0, 0, 0, 1, 1, 1, 60 }, from) == 0);           /* far ahead */
	assert(s10_rtc_epoch((const uint8_t[7]){ 0, 0, 0, 1, 29, 2, 27 }, from) == 0);          /* 29 February 2027 */
	assert(s10_rtc_epoch((const uint8_t[7]){ 0 }, 0) == 0);
	assert(s10_rtc_epoch((const uint8_t[7]){ 255, 255, 255, 255, 255, 255, 255 }, from) == 0);
	puts("s10_power_calc_test: passed");
	return 0;
}
