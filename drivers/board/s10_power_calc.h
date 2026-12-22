/*
 * The Galaxy S10's battery and clock, what their registers say (s10_battery.c, s10_rtc.c), apart so that a host program
 * can try them (workbench/s10_power_calc_test.c). From the old iOS port (beyond2lte-ios-refactor, B2LBattery.h's
 * b2l_batt_view_of() and b2l_rtc.h, BSD-2-Clause), where both were right on the phone.
 */
#ifndef HAKIOS_S10_POWER_CALC_H
#define HAKIOS_S10_POWER_CALC_H

#include <stdbool.h>
#include <stdint.h>

/* the MAX77705's registers read, in this order (s10_battery.c's table) */
enum { BAT_STATUS, BAT_REPCAP, BAT_SOC, BAT_TEMP, BAT_VCELL, BAT_AVG, BAT_CONFIG, BAT_FULL, BAT_INT_OK, BAT_DTLS1, BAT_REGS };

struct s10_battery_view {
	int     percent, mv, ma, charge_mah, full_mah;
	int     centi_c;                /* hundredths of a degree; -27300 when the gauge does not measure it */
	int     status;                 /* Linux's POWER_SUPPLY_STATUS_*: 1 charging, 2 discharging, 4 full */
	bool    external;
};

/*
 * False for what no battery in this phone says (the caller keeps what it had). The gauge's sense resistor is 5 mOhm (the
 * device tree's fg_resistor 2): 312.5 uA and 1 mAh a step.
 */
static inline bool
s10_battery_view(const uint16_t r[BAT_REGS], struct s10_battery_view *v)
{
	unsigned state = r[BAT_DTLS1] & 0xf;

	v->mv = r[BAT_VCELL] * 5 / 64;                          /* 78.125 uV a step */
	if ((r[BAT_STATUS] & 8) != 0 || v->mv < 2500 || v->mv > 4600 || r[BAT_SOC] > 110 << 8) {
		return false;                                   /* (bit 3: no battery) */
	}
	if (r[BAT_SOC] < 1 << 8 && v->mv >= 3500) {
		return false;                                   /* 0 % shuts iOS down: only with a voltage that says so too */
	}
	v->external = (r[BAT_INT_OK] & 0x60) != 0;              /* the cable's or the wireless input is good */
	/*
	 * On a cable counts as charging unless full (charger states 3 and 4): on a computer's port the charger goes in and out
	 * of it, as the phone draws more than the port gives, and iOS played its cable chime each time (B1L-0355).
	 */
	v->status = !v->external ? 2 : state == 3 || state == 4 ? 4 : 1;
	v->percent = v->status == 4 ? 100 : r[BAT_SOC] >> 8;    /* whole percents, down, as Android shows it */
	v->percent = v->percent > 100 ? 100 : v->percent;
	v->ma = (int16_t)r[BAT_AVG] * 3125 / 10000;
	v->charge_mah = r[BAT_REPCAP];
	v->full_mah = r[BAT_FULL];
	/*
	 * CONFIG's bit 9 (Ten) the gauge measures the temperature, bit 8 (Tex) the host writes it there (the MAX17042 family's
	 * data sheet): as Samsung's kernel does, from a thermistor of its own. What it last wrote is not the temperature now.
	 */
	v->centi_c = (r[BAT_CONFIG] & 0x300) == 0x200 ? (int16_t)r[BAT_TEMP] * 100 / 256 : -27300;
	return true;
}

/*
 * The S2MPS19's clock (Samsung's rtc-s2mps19.c): { second, minute, hour, day of the week, day, month, year }, binary, the
 * hour's bit 6 only "afternoon", the year from 2000, in UTC as Android keeps it. Seconds since 1970, or 0 for what is no
 * date, or one before EARLIEST or more than ten years past it.
 */
static inline int64_t
s10_rtc_epoch(const uint8_t d[7], int64_t earliest)
{
	static const uint8_t month_days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	int64_t second = d[0] & 0x7f, minute = d[1] & 0x7f, hour = d[2] & 0x1f, day = d[4] & 0x1f, month = d[5] & 0x0f;
	int64_t year = d[6] & 0x7f, days, epoch;                /* (2000 to 2099: every fourth year is a leap year) */
	bool leap = year % 4 == 0;

	if (second > 59 || minute > 59 || hour > 23 || year > 99 || month < 1 || month > 12 || day < 1 ||
	    day > month_days[month - 1] + (month == 2 && leap)) {
		return 0;
	}
	days = 10957 + year * 365 + (year + 3) / 4 + day - 1 + (month > 2 && leap);     /* 10957: 1 January 2000 */
	for (int64_t m = 0; m < month - 1; m++) {
		days += month_days[m];
	}
	epoch = days * 86400 + hour * 3600 + minute * 60 + second;
	return epoch < earliest || epoch - earliest > 3653LL * 86400 ? 0 : epoch;
}

#endif /* HAKIOS_S10_POWER_CALC_H */
