/*
 * The Galaxy S10's (beyond1lte) PMIC, the S2MPS19, which only the APM firmware reaches: a command on IPC channel 2 (the
 * device tree's acpm-ipc-channel; the clocks have channel 5, mali.c), its answer polled. From the old iOS port
 * (beyond2lte-ios-refactor, platform/s10/kernel/B2LACPM.h and B2LCPU.cpp, BSD-2-Clause), after Samsung's acpm_ipc.c and
 * acpm_mfd.c (read as data). The microphone's supply (s10_mic.c) and the clock (s10_rtc.c) use it.
 *
 * One user at a time: the clock is read while the calendar is set, before the drivers start.
 */
#ifndef HAKIOS_S10_ACPM_H
#define HAKIOS_S10_ACPM_H

#include <machine/machine_routines.h>
#include <stdbool.h>
#include "s10_i2c.h"            /* s10_rd(), s10_wr() */
#include "time.h"

#define S10_APM_MBOX            0x15900000ULL
#define S10_APM_SRAM            0x02039000ULL
#define S10_APM_SRAM_SIZE       0x30000u
#define S10_APM_INITDATA        0x7000u
#define S10_APM_PMIC_CH         2u
#define S10_APM_INTGR0          0x08u
#define S10_APM_INTCR1          0x20u

enum { S10_PMIC_READ = 0, S10_PMIC_WRITE = 1, S10_PMIC_BULK_READ = 3 };         /* acpm_mfd.h, enum mfd_func */

struct s10_acpm {
	volatile uint8_t *sram, *mbox;
	uint32_t id, elem, len, seq;
	uint32_t tx_base, tx_front, tx_rear, rx_base, rx_front, rx_rear;
};

static inline bool
s10_acpm_inside(uint32_t offset, uint32_t bytes)
{
	return offset < S10_APM_SRAM_SIZE && bytes <= S10_APM_SRAM_SIZE - offset && (offset & 3) == 0;
}

static inline bool
s10_acpm_open(struct s10_acpm *a)
{
	uint32_t channels, count, c;

	a->sram = (volatile uint8_t *)ml_io_map(S10_APM_SRAM, S10_APM_SRAM_SIZE);
	a->mbox = (volatile uint8_t *)ml_io_map(S10_APM_MBOX, 0x1000);
	if (a->sram == NULL || a->mbox == NULL) {
		return false;
	}
	channels = s10_rd(a->sram, S10_APM_INITDATA + 8);
	count = s10_rd(a->sram, S10_APM_INITDATA + 24);
	if (count <= S10_APM_PMIC_CH || count > 32 || !s10_acpm_inside(channels, 72 * count)) {
		return false;
	}
	c = channels + 72 * S10_APM_PMIC_CH;
	a->id = s10_rd(a->sram, c);
	a->tx_rear = s10_rd(a->sram, c + 16);
	a->tx_front = s10_rd(a->sram, c + 20);
	a->tx_base = s10_rd(a->sram, c + 24);
	a->rx_rear = s10_rd(a->sram, c + 40);
	a->rx_front = s10_rd(a->sram, c + 44);
	a->rx_base = s10_rd(a->sram, c + 48);
	a->len = s10_rd(a->sram, c + 52);
	a->elem = s10_rd(a->sram, c + 56);
	if (a->id >= 16 || a->elem < 16 || a->elem > 64 || (a->elem & 3) || a->len < 2 || a->len > 64 ||
	    !s10_acpm_inside(a->tx_rear, 4) || !s10_acpm_inside(a->tx_front, 4) || !s10_acpm_inside(a->tx_base, a->elem * a->len) ||
	    !s10_acpm_inside(a->rx_rear, 4) || !s10_acpm_inside(a->rx_front, 4) || !s10_acpm_inside(a->rx_base, a->elem * a->len)) {
		return false;
	}
	/* (replies the bootloader left are dropped: one could carry a number of ours) */
	if (s10_rd(a->sram, a->rx_front) < a->len) {
		s10_wr(a->sram, a->rx_rear, s10_rd(a->sram, a->rx_front));
	}
	return true;
}

/*
 * One command: FUNC on register REG of the PMIC's block TYPE, ARG the value written or how many are read. 0 and the
 * answer's last three words -- a register's value in answer[0]'s bits 15:8, a bulk read's bytes in answer[1] and [2] --
 * or below 0 when the APM does not answer or says no.
 */
static inline int
s10_acpm_pmic(struct s10_acpm *a, uint32_t type, uint32_t reg, uint32_t func, uint32_t arg, uint32_t answer[3])
{
	uint32_t front = s10_rd(a->sram, a->tx_front), next = front + 1 == a->len ? 0 : front + 1, slot;
	uint64_t until = now_us() + 15000;
	uint32_t command[2] = { type << 8 | reg, func | arg << 8 };

	if (front >= a->len) {
		return -1;
	}
	while (next == s10_rd(a->sram, a->tx_rear)) {
		if (now_us() > until) {
			return -2;
		}
		sleep_us(10);
	}
	a->seq = a->seq >= 63 ? 1 : a->seq + 1;
	command[0] |= a->seq << 16;
	slot = a->tx_base + a->elem * front;
	for (uint32_t i = 0; i < a->elem / 4; i++) {
		s10_wr(a->sram, slot + 4 * i, i < 2 ? command[i] : 0);
	}
	s10_wr(a->sram, a->tx_front, next);
	s10_wr(a->mbox, S10_APM_INTGR0, (1u << a->id) << 16);
	for (until = now_us() + 50000; now_us() < until; sleep_us(10)) {
		uint32_t got = s10_rd(a->sram, a->rx_front), taken = s10_rd(a->sram, a->rx_rear);

		if (got >= a->len || taken >= a->len) {
			return -3;
		}
		for (uint32_t i = taken; i != got; i = (i + 1) % a->len) {
			uint32_t at = a->rx_base + a->elem * i;

			if (((s10_rd(a->sram, at) >> 16) & 0x3f) != a->seq) {
				continue;
			}
			for (uint32_t w = 0; w < 3; w++) {
				answer[w] = s10_rd(a->sram, at + 4 + 4 * w);
			}
			s10_wr(a->sram, a->rx_rear, (i + 1) % a->len);        /* (older ones, late, go with it) */
			if (s10_rd(a->sram, a->rx_front) == (i + 1) % a->len) {
				s10_wr(a->mbox, S10_APM_INTCR1, 1u << a->id);
			}
			if ((answer[0] >> 24) != 0) {
				return -5;
			}
			return 0;
		}
	}
	return -4;
}

#endif /* HAKIOS_S10_ACPM_H */
