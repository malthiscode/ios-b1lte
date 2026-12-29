/*
 * The Galaxy S10's (beyond1lte) Bluetooth: the BCM4375's Bluetooth half on UART_BT (uart@10840000), brought up and
 * given its patch, then handed to Darwin's bluetoothd through board/bt_host.c (include/board/bt.h).
 *
 * Ported from the old iOS port (beyond2lte-ios-refactor, drivers/bluetooth/B2LBluetooth.cpp, B1L-0210..0282: there the
 * chip answered, ran its patch and carried iOS's audio to headphones). The hardware side is that file's, unchanged:
 *   BT_EN      gpm8-0 (0x15C30000 +0x100), BT_WAKE gpg2-0 (0x10430000 +0xC0), HOST_WAKE gpa2-3 (read only, unused)
 *   UART pins  gpq0-0..3 (0x15850000 +0xA0), function 2, pull-up
 *   clock      CMU_PERIC1 UART_BT user mux moved to OSCCLK (26 MHz) / DIV_CLK_PERIC1_UART_BT; the gates must be open
 *   UART       USI v2 reset, 115200 8N1, RTS/CTS by hardware (UMCON AFC), polled
 *   power      BT_WAKE high, BT_EN high, 100 ms (Samsung's bcm43xx.c)
 *   patch      Linux btbcm_patchram: Download_Minidriver, every .hcd record, Launch_RAM, 250 ms, HCI_Reset
 *   address    Broadcom Write_BD_ADDR (0xfc01) with the loader's /chosen mac-address-bluetooth0, never the chip's own
 * The patch is the phone's /vendor/firmware/bcm4375B1_semco.hcd, fw/ of the small image (userland/fw-bt/, never in the
 * repository): without it the chip is left off. The UART stays at 115200: bluetoothd's speed requests are kept by
 * bt_host.c and its vendor commands answered there (bt_quirks), as the old port did.
 *
 * Anything that does not answer (clock gated, no HCI_Reset answer within 1 s, a record refused, the patch not running):
 * the chip is powered off again, the mux put back, one line said, and nothing is handed to Darwin.
 *
 * Boot-args:
 *   s10_bt=1          on (default off: nothing read or written)
 *   s10_bt_delay=S    explicit seconds to sleep before touching the chip (default: wait for hakios_sta_present() when
 *                     s10_wifi=1, up to 10 s + 500 ms settle, instead of sleeping blindly)
 *   s10_bt_fw=NAME    the patch's name in fw/ (default bcm4375B1_semco.hcd)
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <pexpert/device_tree.h>
#include <sys/board/bt.h>
#include <sys/board/sta.h>
#include <sys/errno.h>
#include <sys/systm.h>
#include "kernel.h"
#include "board.h"
#include "log.h"
#include "time.h"
#include "bt_hci.h"

extern const uint8_t *hakios_image_file(const char *dir, const char *name, uint64_t *size, int *disk_out);

#define PIN_ALIVE_PA    0x15850000ULL   /* gpa0..4, gpq0 */
#define PIN_PERI0_PA    0x10430000ULL   /* gpg2 */
#define PIN_CMGP_PA     0x15C30000ULL   /* gpm0..31, one pin each */
#define GPA2            0x040u
#define GPQ0            0x0A0u
#define GPG2            0x0C0u
#define GPM8            0x100u
#define PIN_CON         0x00u
#define PIN_DAT         0x04u
#define PIN_PUD         0x08u

#define CMU_PA          0x10800000ULL   /* CMU_PERIC1 */
#define CMU_MUX         0x01c0u         /* PLL_CON0_MUX_CLKCMU_PERIC1_UART_BT_USER: bit 4 sel, bit 7 busy */
#define CMU_DIV         0x1814u         /* DIV_CLK_PERIC1_UART_BT: ratio bits 0..3 */
#define CMU_GATE_RST    0x2020u
#define CMU_GATE_IPCLK  0x2098u
#define CMU_GATE_PCLK   0x209cu
#define CMU_QCH         0x3038u
#define OSCCLK_HZ       26000000u

#define UART_PA         0x10840000ULL
#define U_LCON          0x00u
#define U_CON           0x04u
#define U_FCON          0x08u
#define U_MCON          0x0Cu
#define U_TRSTAT        0x10u
#define U_ERSTAT        0x14u
#define U_FSTAT         0x18u
#define U_MSTAT         0x1Cu
#define U_TXH           0x20u
#define U_RXH           0x24u
#define U_BRDIV         0x28u
#define U_FRACVAL       0x2Cu
#define U_INTP          0x30u
#define U_INTM          0x38u
#define USI_CON         0xC4u
#define USI_OPT         0xC8u
#define UFSTAT_TXFULL   (1u << 24)
#define UFSTAT_RXFULL   (1u << 8)

static volatile uint8_t *alive, *peri0, *cmgp, *cmu, *uart;
static uint32_t mux_boot;
static bool tx_lost;

static inline uint32_t rd(volatile uint8_t *b, uint32_t o) { uint32_t v = *(volatile uint32_t *)(b + o); __asm__ volatile ("dmb oshld" ::: "memory"); return v; }
static inline void wr(volatile uint8_t *b, uint32_t o, uint32_t v) { *(volatile uint32_t *)(b + o) = v; __asm__ volatile ("dsb oshst" ::: "memory"); }

static void
pin_out(volatile uint8_t *b, uint32_t bank, unsigned pin, bool high)
{
	uint32_t dat = rd(b, bank + PIN_DAT), con = rd(b, bank + PIN_CON);

	wr(b, bank + PIN_DAT, high ? (dat | (1u << pin)) : (dat & ~(1u << pin)));
	wr(b, bank + PIN_CON, (con & ~(0xfu << (pin * 4))) | (1u << (pin * 4)));      /* function 1: output */
}

/* ---- the UART, polled ---- */

static bool
rx_byte(uint8_t *byte, uint64_t deadline_us)
{
	static uint64_t last;           /* when the chip last said something */

	for (;;) {
		uint32_t fs = rd(uart, U_FSTAT);

		if (fs & (UFSTAT_RXFULL | 0xffu)) {
			*byte = (uint8_t)rd(uart, U_RXH);
			last = now_us();
			return true;
		}
		if (now_us() >= deadline_us) {
			return false;
		}
		sleep_ms(now_us() - last > 100000 ? 5 : 1);     /* 256-byte FIFO = 22 ms at 115200 */
	}
}

static bool
tx_bytes(const uint8_t *b, unsigned n)
{
	for (unsigned i = 0; i < n; i++) {
		uint64_t until = now_us() + 20000;

		while (rd(uart, U_FSTAT) & UFSTAT_TXFULL) {
			if (now_us() >= until) {
				return false;   /* CTS held by the chip */
			}
			spin_us(10);
		}
		wr(uart, U_TXH, b[i]);
	}
	return true;
}

/* A whole H4 packet from the chip: its type within WAIT_MS, the rest within 200 ms; 0 none, -1 out of step (dropped) */
static int
receive(uint8_t *h4, unsigned room, unsigned wait_ms)
{
	unsigned have = 1, length = 0, header;
	uint64_t deadline = now_us() + wait_ms * 1000ull;

	if (room < 5 || !rx_byte(&h4[0], deadline)) {
		return 0;
	}
	header = h4[0] == BT_H4_EVENT ? 3 : h4[0] == BT_H4_SCO ? 4 : h4[0] == BT_H4_ACL || h4[0] == BT_H4_ISO ? 5 : 0;
	if (header == 0) {
		return -1;              /* (resync: the next byte is tried as a packet's start) */
	}
	deadline = now_us() + 200000;
	while (have < header || have < (length = bt_h4_length(h4, have))) {
		if (length > room || !rx_byte(&h4[have], deadline)) {
			hakios_say("s10_bt: a packet from the chip cut short or too long (%u of %u bytes, room %u)\n", have, length, room);
			return -1;
		}
		have++;
	}
	return (int)have;
}

static int
send(const uint8_t *h4, unsigned length)
{
	if (tx_lost) {
		return EIO;
	}
	if (!tx_bytes(h4, length)) {
		tx_lost = true;         /* framing lost: nothing more is sent rather than commands it would read wrong */
		hakios_say("s10_bt: a packet of %u bytes not sent (CTS held, umstat %#x): the chip is sent nothing more\n",
		    length, rd(uart, U_MSTAT));
		return EIO;
	}
	return 0;
}

static const struct board_bt_controller s10_bcm4375 = {
	.name = "the Galaxy S10's BCM4375 on UART_BT", .send = send, .receive = receive,
};

/* ---- HCI during bring-up ---- */

/* one command, then its Command Complete (status ev[6]) or Status (ev[3]); other events skipped. -1 no answer, -2 not sent */
static int
command(uint16_t op, const uint8_t *p, uint8_t n, unsigned ms, uint8_t *ev, int *ev_len)
{
	uint8_t pkt[4 + 255] = { BT_H4_COMMAND, (uint8_t)op, (uint8_t)(op >> 8), n };
	uint64_t until = now_us() + ms * 1000ull;

	if (n != 0) {
		memcpy(pkt + 4, p, n);
	}
	if (!tx_bytes(pkt, 4u + n)) {
		return -2;
	}
	while (now_us() < until) {
		int got = receive(ev, 3 + 255 + 1, (unsigned)((until - now_us()) / 1000) + 1);

		if (got <= 0 || ev[0] != BT_H4_EVENT) {
			if (got == 0) {
				break;
			}
			continue;
		}
		*ev_len = got;
		if (ev[1] == 0x0e && ev[2] >= 4 && (ev[4] | (ev[5] << 8)) == op) {
			return ev[6];
		}
		if (ev[1] == 0x0f && ev[2] >= 4 && (ev[5] | (ev[6] << 8)) == op) {
			return ev[3];
		}
	}
	return -1;
}

/* Read_Local_Version, said; lmp_subver << 16 | HCI revision, or -1 */
static int64_t
local_version(const char *when)
{
	uint8_t ev[3 + 256];
	int n = 0, st = command(0x1001, NULL, 0, 1000, ev, &n);

	if (st != 0 || n != 15) {
		hakios_say("s10_bt: [%s] Read_Local_Version status %d (%d bytes)\n", when, st, n);
		return -1;
	}
	hakios_say("s10_bt: [%s] hci %u rev %#x lmp %u manufacturer %#x lmp_subver %#x\n", when,
	    ev[7], ev[8] | (ev[9] << 8), ev[10], ev[11] | (ev[12] << 8), ev[13] | (ev[14] << 8));
	return (int64_t)(ev[13] | (ev[14] << 8)) << 16 | (ev[8] | (ev[9] << 8));
}

/* Linux btbcm_patchram */
static bool
patchram(const uint8_t *f, uint64_t len)
{
	uint8_t ev[3 + 256];
	int n = 0, st = command(0xfc2e, NULL, 0, 1000, ev, &n);
	uint64_t off = 0, t0 = now_us();
	unsigned records = 0;
	bool launched = false;

	if (st != 0) {
		hakios_say("s10_bt: Download_Minidriver status %d\n", st);
		return false;
	}
	sleep_ms(50);
	while (off + 3 <= len && !launched) {
		uint16_t op = (uint16_t)(f[off] | (f[off + 1] << 8));
		uint8_t pl = f[off + 2];

		if (off + 3 + pl > len) {
			hakios_say("s10_bt: patch record %u truncated at %llu of %llu\n", records, off, len);
			return false;
		}
		launched = op == 0xfc4e;
		st = command(op, f + off + 3, pl, 1000, ev, &n);
		if (st != 0 && !(launched && st == -1)) {       /* the chip may restart before it answers Launch_RAM */
			hakios_say("s10_bt: patch record %u op %#06x (%u bytes) status %d\n", records, op, pl, st);
			return false;
		}
		records++;
		off += 3u + pl;
	}
	hakios_say("s10_bt: patch: %u records, %llu of %llu bytes, launch %s, %llu ms\n", records, off, len,
	    launched ? "sent" : "MISSING", (now_us() - t0) / 1000);
	sleep_ms(250);
	return launched;
}

/* the loader's address for the phone's Bluetooth (MobileGestalt's, and BoardBluetooth.cpp's), to the chip */
static bool
set_address(void)
{
	DTEntry chosen;
	const void *value;
	unsigned int size;
	uint8_t le[6], ev[3 + 256];
	int n = 0, st;

	if (SecureDTLookupEntry(NULL, "/chosen", &chosen) != kSuccess ||
	    SecureDTGetProperty(chosen, "mac-address-bluetooth0", &value, &size) != kSuccess || size < 6) {
		hakios_say("s10_bt: no /chosen mac-address-bluetooth0: the chip keeps its own address\n");
		return true;            /* (board_bt_publish refuses without it anyway, and says so) */
	}
	for (int i = 0; i < 6; i++) {
		le[i] = ((const uint8_t *)value)[5 - i];        /* HCI order */
	}
	st = command(0xfc01, le, 6, 1000, ev, &n);
	hakios_say("s10_bt: Write_BD_ADDR (the loader's address) status %d\n", st);
	return st == 0;
}

static void
power_off(void)
{
	pin_out(cmgp, GPM8, 0, false);
	pin_out(peri0, GPG2, 0, false);
	if (mux_boot & (1u << 4)) {
		wr(cmu, CMU_MUX, mux_boot);
	}
}

static bool
bring_up(void)
{
	uint32_t gr = rd(cmu, CMU_GATE_RST), gi = rd(cmu, CMU_GATE_IPCLK), gp = rd(cmu, CMU_GATE_PCLK), q = rd(cmu, CMU_QCH);
	uint32_t div, rate, con, pud;
	uint8_t ev[3 + 256], junk;
	char name[64];
	const uint8_t *fw;
	uint64_t fw_len = 0;
	int n = 0, st;
	int64_t rom, now;

#define GATE_OFF(g) (((g) & (1u << 20)) && !((g) & (1u << 21)))
	mux_boot = rd(cmu, CMU_MUX);
	hakios_say("s10_bt: CMU mux %#x div %#x gates %#x %#x %#x qch %#x | gpm8 %#x/%#x gpg2 %#x/%#x gpq0 %#x\n", mux_boot,
	    rd(cmu, CMU_DIV), gr, gi, gp, q, rd(cmgp, GPM8 + PIN_CON), rd(cmgp, GPM8 + PIN_DAT), rd(peri0, GPG2 + PIN_CON),
	    rd(peri0, GPG2 + PIN_DAT), rd(alive, GPQ0 + PIN_CON));
	if (GATE_OFF(gr) || GATE_OFF(gi) || GATE_OFF(gp) || !(q & 3u)) {
		hakios_say("s10_bt: UART_BT clock off: the UART is left alone, no Bluetooth\n");
		return false;
	}
#undef GATE_OFF
	if (!PE_parse_boot_arg_str("s10_bt_fw", name, sizeof(name)) || name[0] == 0) {
		strlcpy(name, "bcm4375B1_semco.hcd", sizeof(name));
	}
	if ((fw = hakios_image_file("fw", name, &fw_len, NULL)) == NULL) {
		hakios_say("s10_bt: no fw/%s in the small image (the phone's /vendor/firmware/ into userland/fw-bt/): no Bluetooth\n",
		    name);
		return false;
	}
	if (mux_boot & (1u << 4)) {
		wr(cmu, CMU_MUX, mux_boot & ~(1u << 4));       /* to OSCCLK; this user mux feeds UART_BT alone */
		for (unsigned i = 0; i < 100 && (rd(cmu, CMU_MUX) & (1u << 7)); i++) {
			spin_us(10);
		}
	}
	rate = OSCCLK_HZ / ((rd(cmu, CMU_DIV) & 0xfu) + 1);

	con = rd(alive, GPQ0 + PIN_CON);
	pud = rd(alive, GPQ0 + PIN_PUD);
	wr(alive, GPQ0 + PIN_CON, (con & ~0xffffu) | 0x2222u);
	wr(alive, GPQ0 + PIN_PUD, (pud & ~0xffffu) | 0x3333u);
	/* USI v2 (exynos_usi_init), then the port as samsung.c leaves it for 115200 8N1 CRTSCTS, polled */
	wr(uart, USI_CON, 1);
	spin_us(5);
	wr(uart, USI_CON, 0);
	wr(uart, USI_OPT, 2);
	wr(uart, U_INTM, 0xf);
	wr(uart, U_INTP, 0xf);
	div = (rate + 115200 / 2) / 115200;
	wr(uart, U_LCON, 3);
	wr(uart, U_BRDIV, div / 16 - 1);
	wr(uart, U_FRACVAL, div % 16);
	wr(uart, U_CON, 0x305);
	wr(uart, U_FCON, 0x7);
	spin_us(10);
	wr(uart, U_MCON, 1u << 4);                      /* AFC */

	pin_out(peri0, GPG2, 0, true);                  /* BT_WAKE */
	pin_out(cmgp, GPM8, 0, true);                   /* BT_EN */
	sleep_ms(100);
	for (unsigned i = 0; i < 64 && rx_byte(&junk, now_us() + 20000); i++) {
	}

	st = command(0x0c03, NULL, 0, 1000, ev, &n);
	if (st != 0) {
		hakios_say("s10_bt: no HCI_Reset answer (status %d) at %u Hz / 115200, uerstat %#x ufstat %#x umstat %#x: chip off\n",
		    st, rate, rd(uart, U_ERSTAT), rd(uart, U_FSTAT), rd(uart, U_MSTAT));
		return false;
	}
	hakios_say("s10_bt: THE CHIP ANSWERS (HCI_Reset at 115200)\n");
	/*
	 * Publish the "bluetooth" IORegistry service now (while board_bt_state == 1) so bluetoothd finds
	 * local-mac-address on its very first launch and blocks cleanly in BlueTool("boot") until patchram
	 * and board_bt_start() complete, instead of exiting with "No bluetooth on this device." and leaving
	 * SpringBoard's BluetoothManager permanently stuck in BluetoothUnavailable (grayed-out Control Center toggle).
	 */
	(void)board_bt_publish();
	rom = local_version("rom");
	if (!patchram(fw, fw_len)) {
		return false;
	}
	for (unsigned i = 0; i < 64 && rx_byte(&junk, now_us() + 20000); i++) {
	}
	st = command(0x0c03, NULL, 0, 1000, ev, &n);
	now = st == 0 ? local_version("patched") : -1;
	if (now < 0 || now == rom) {
		hakios_say("s10_bt: the patch does not run (reset %d, subver/rev %#llx -> %#llx): chip off\n", st, rom, now);
		return false;
	}
	hakios_say("s10_bt: THE PATCH RUNS (subver/rev %#llx -> %#llx)\n", rom, now);
	return set_address();
}

static void
s10_bt_thread(__unused void *arg, __unused wait_result_t w)
{
	uint32_t delay = 0;
	int error;

	if (PE_parse_boot_argn("s10_bt_delay", &delay, sizeof(delay))) {
		sleep_ms(delay * 1000);
	} else {
		uint32_t wifi = 0;
		if (PE_parse_boot_argn("s10_wifi", &wifi, sizeof(wifi)) && wifi != 0) {
			/* Wait for BCM4375 WLAN bring-up to attach (~2 s) instead of sleeping 20 s blindly. */
			for (unsigned waited = 0; waited < 100 && !hakios_sta_present(); waited++) {
				sleep_ms(100);
			}
			sleep_ms(500);
		}
	}
	if (!bring_up()) {
		board_bt_unpublish();
		power_off();
		board_bt_state = -1;
		thread_terminate(current_thread());
		return;
	}
	if ((error = board_bt_start(&s10_bcm4375)) != 0) {
		hakios_say("s10_bt: not handed to Darwin (errno %d): chip off\n", error);
		board_bt_unpublish();
		power_off();
		board_bt_state = -1;
	}
	thread_terminate(current_thread());
}

void hakios_s10_bt_init(void);
void
hakios_s10_bt_init(void)
{
	const struct hakios_board *b = hakios_board();
	uint32_t on = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("s10_bt", &on, sizeof(on)) || on == 0 || b == NULL || b->name == NULL ||
	    strcmp(b->name, "beyond1lte") != 0) {
		return;
	}
	alive = (volatile uint8_t *)ml_io_map(PIN_ALIVE_PA, 0x1000);
	peri0 = (volatile uint8_t *)ml_io_map(PIN_PERI0_PA, 0x1000);
	cmgp = (volatile uint8_t *)ml_io_map(PIN_CMGP_PA, 0x1000);
	cmu = (volatile uint8_t *)ml_io_map(CMU_PA, 0x4000);
	uart = (volatile uint8_t *)ml_io_map(UART_PA, 0x1000);
	if (alive == NULL || peri0 == NULL || cmgp == NULL || cmu == NULL || uart == NULL) {
		hakios_say("s10_bt: not mapped: off\n");
		return;
	}
	board_bt_state = 1;
	if (kernel_thread_start(s10_bt_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_set_thread_name(thread, "s10-bt");
		thread_deallocate(thread);
	} else {
		board_bt_state = -1;
	}
}
