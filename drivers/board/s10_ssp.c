/*
 * The Galaxy S10's (beyond1lte) sensor hub: the ambient light sensor, a TMD4910 under the panel, for the automatic
 * brightness (board/backlight.c), and the accelerometer, gyroscope (LSM6DSO), compass (AK0991x) and proximity sensor.
 * Their samples go the way of the other boards' (board/ssc.c, sys/board/motion.h) to Darwin's services, the
 * orientation among them (userland/userland/src/inject.c).
 *
 * It sits behind the sensor hub, the MCU inside the Broadcom BCM4775 GNSS chip ("ssp,BCM4773"), which the processor
 * reaches over one SPI bus and four pins. On Android a program (lhd) powers it, loads its firmware through the chip's ROM
 * and carries Samsung's sensor protocol; here this file does. The hub turns the chips' axes into Android's itself, told
 * their places (ACC_POSITION, MAG_POSITION).
 *
 * Ported from Jesvi-iOS's xnu/files/bsd/dev/redwood_ssp.c and redwood_exynos_spi.c (Galaxy S20, APSL-2.0), themselves
 * from Scion's drivers/input/ssp (Galaxy S9, where it runs). The S10's numbers are from the phone's live device tree and
 * Samsung's GPL-2.0 kernel for the exynos9820 (cmucal-sfr.c, pinctrl-exynos-arm64.c, sensorhub/brcm):
 *   SPI     spi_17 0x10970000, 64-byte FIFO, mode 3, 25 MHz at most: USI16 of PERIC1; its USI mode word 0x10821048
 *   clocks  CMU_PERIC1 0x10800000: user mux +0x2A0, divider +0x1830, gates +0x2080 +0x2108 +0x210C, Q-channel +0x3070;
 *           CMU_TOP's gate of PERIC1's IP clock (400 MHz) +0x20C8
 *   pins    gph0-0..3 the bus and its select; gpg4-1 MCU_REQ (out); gpg0-2 NSTDBY (out); gpa0-5 AP_SLEEP (out, high while
 *           we run); gpa1-7 HOST_REQ (in, pulled down): the hub has something to say
 *   supply  vdd_mcu_1p8, LDO21M: always on in the device tree, left alone
 * MCU_RESP (gpg4-2) is not waited for: on the S9 it never moves and a millisecond after MCU_REQ is enough.
 *
 * The panel's own light reaches the sensor, so the hub is told the panel's brightness and its AOR as Samsung's driver
 * tells it (MSG2SSP_PANEL_INFORMATION).
 *
 * Repeated failures trigger a TL resync and up to three full hub restarts before falling back to standby for the run.
 *
 * Boot-args:
 *   s10_ssp=N   0 (default) nothing read or written; 1 the clocks and pins read, nothing written; 2 the hub powered, its ROM asked
 *               its version, then standby; 3 its firmware (the phone's own fw/bcm_sensorhub_s10.bin, made by
 *               device/samsung/beyond1lte/shubfw.py) and the light sensor, for the automatic brightness;
 *               4 the motion sensors as well, for the screen's rotation; 5 the proximity sensor too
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
#include "board.h"
#include "log.h"
#include "time.h"
#include "s10_i2c.h"            /* s10_rd(), s10_wr(), the blocks' addresses */
#include "s10_shub.h"
#include <sys/board/motion.h>

extern const uint8_t *hakios_image_file(const char *dir, const char *name, uint64_t *size, int *disk_out);     /* board/image.c */
extern void hakios_als_report(uint32_t millilux, const char *source);   /* board/backlight.c */
extern void HakiosLightSensorReady(void);                               /* iokit/Kernel/MiniIOHIDResource.cpp */
extern volatile uint32_t hakios_s10_aor;                                /* board/s10_backlight.c; 0: not known */
extern int kernel_sysctlbyname(const char *name, void *oldp, size_t *oldlenp, void *newp, size_t newlen);

#define SPI_PA          0x10970000ULL
#define USI_PAGE_PA     0x10821000ULL
#define USI_MODE        0x048u          /* 2: SPI */
#define ALIVE_PINS_PA   0x15850000ULL   /* (s10_i2c.h's S10_ALIVE_PINS is another page) */
#define TOP_IP_GATE     0x20c8u
#define CMU_MUX         0x02a0u
#define CMU_DIV         0x1830u
#define CMU_QCH         0x3070u
static const uint16_t cmu_gates[] = { 0x2080, 0x2108, 0x210c };
#define GATE_MANUAL     (1u << 20)
#define GATE_ON         (1u << 21)

#define GPH0            0x0e0u          /* PERIC1 */
#define GPG0            0x080u          /* PERIC0 */
#define GPG4            0x0e0u
#define GPA0            0x000u          /* ALIVE */
#define GPA1            0x020u

/* the SPI (spi-s3c64xx.c, usi_v2.c) */
#define CH_CFG          0x00u           /* bit 0 TX on, 1 RX on, 2 CPHA, 3 CPOL, 5 reset */
#define MODE_CFG        0x08u
#define SLAVE_SEL       0x0cu           /* bit 0: not selected */
#define INT_EN          0x10u
#define STATUS          0x14u           /* [12:6] TX level, [21:15] RX level */
#define TX_DATA         0x18u
#define RX_DATA         0x1cu
#define PACKET_CNT      0x20u
#define PENDING_CLR     0x24u
#define SWAP_CFG        0x28u
#define FB_CLK          0x2cu
#define USI_CON         0xc4u
#define CH_MODE3        0x0cu
#define FIFO_LOAD       32u             /* half of the FIFO at a time: the receive side never fills */

#define ACC_POSITION    4               /* the live device tree's ssp-* properties */
#define MAG_POSITION    7
#define AP_TYPE         1
#define AP_REV          26              /* (Samsung sends the board's revision, androidboot.revision, not ssp-ap-rev) */
#define GLASS_TYPE      0
#define SSP_AP_INFORMATION      0xb6
#define SSP_GLASS_TYPE          0xec
#define SSP_PANEL_INFORMATION   0x91
#define SSP_PROX_THRESHOLD      0xf2    /* MSG2SSP_AP_SENSOR_PROXTHRESHOLD: 4x BE u16 (hi, lo, detect_hi, detect_lo) */
#define SSP_MAG_STATIC_MATRIX   0xfd    /* MSG2SSP_AP_SET_MAGNETIC_STATIC_MATRIX: 27-byte ssp-mag-array from beyond1lte DTS */
/* beyond1lte TMD4910 PROX_AUTOCAL_AMS defaults (Samsung ssp.h:347-354) */
#define PROX_HI_THRESH          2400u
#define PROX_LO_THRESH          1600u
#define PROX_DETECT_HI_THRESH   16368u
#define PROX_DETECT_LO_THRESH   250u
/* beyond1lte AK09918C static soft-iron matrix (exynos9820-beyond1lte_eur_open_26.dts) */
static const uint8_t beyond1lte_mag_matrix[27] = {
	105, 83, 186, 37, 145, 10, 0, 219, 211, 55, 95, 238, 225, 25,
	0, 168, 255, 108, 134, 7, 191, 253, 92, 99, 10, 153, 28,
};
#define PATCH_ENTRY     0x00800161u     /* the patch's PatchAddress */
#define PATCH_FILE      "bcm_sensorhub_s10.bin"
#define LIGHT_MS        250u
#define MOTION_MS       20u
#define PROXIMITY_MS    200u
#define PANEL_VTOTAL    3064u           /* Samsung's brightness table of this panel */

static volatile uint8_t *spi, *usi, *cmu, *cmu_top, *peric0, *peric1, *alive;
static bool powered;
static uint32_t spi_errors;

/* Shared with iokit/Kernel/S10Wifi.cpp: both touch PERIC0 GPG0 (GPG0-2 = NSTDBY, GPG0-5 = WL_EN). */
static LCK_GRP_DECLARE(s10_gpg0_group, "s10-gpg0");
static LCK_MTX_DECLARE(s10_gpg0_lock, &s10_gpg0_group);

void hakios_s10_gpg0_lock(void);
void hakios_s10_gpg0_unlock(void);
void hakios_s10_gpg0_lock(void) { lck_mtx_lock(&s10_gpg0_lock); }
void hakios_s10_gpg0_unlock(void) { lck_mtx_unlock(&s10_gpg0_lock); }

static uint64_t
until_ms(uint32_t ms)
{
	return now_us() + (uint64_t)ms * 1000;
}

/* ---- pins ------------------------------------------------------------------------------------------------ */

static void
bits(volatile uint8_t *page, uint32_t reg, uint32_t mask, uint32_t value)
{
	s10_wr(page, reg, (s10_rd(page, reg) & ~mask) | value);
}

/* CON four bits a pin, DAT (+4) one: the level first, then the direction */
static void
pin_out(volatile uint8_t *page, uint32_t bank, unsigned pin, bool high)
{
	bits(page, bank + 4, 1u << pin, (uint32_t)high << pin);
	bits(page, bank, 0xfu << (4 * pin), 1u << (4 * pin));
}

static bool
host_req(void)
{
	return (s10_rd(alive, GPA1 + 4) >> 7) & 1;
}

static void
nstdby_set(bool high)
{
	hakios_s10_gpg0_lock();
	pin_out(peric0, GPG0, 2, high);
	hakios_s10_gpg0_unlock();
}

static void
mcu_req(bool high)
{
	pin_out(peric0, GPG4, 1, high);
}

/* ---- the SPI, polled, its select by hand -------------------------------------------------------------------- */

static void
spi_flush(void)
{
	uint64_t end = until_ms(1);

	s10_wr(spi, PACKET_CNT, 0);
	s10_wr(spi, CH_CFG, CH_MODE3 | 1u << 5);
	while (((s10_rd(spi, STATUS) >> 6) & 0x7f) != 0 && now_us() < end) {
	}
	while (((s10_rd(spi, STATUS) >> 15) & 0x7f) != 0 && now_us() < end) {
		(void)s10_rd(spi, RX_DATA);
	}
	s10_wr(spi, CH_CFG, CH_MODE3);
	s10_wr(spi, PENDING_CLR, 0x1e);
	s10_wr(spi, PENDING_CLR, 0);
}

static void
spi_start(void)
{
	uint64_t end = until_ms(1);

	for (unsigned i = 0; i < sizeof(cmu_gates) / sizeof(cmu_gates[0]); i++) {
		bits(cmu, cmu_gates[i], 0, GATE_MANUAL | GATE_ON);
	}
	bits(cmu, CMU_QCH, 0, 3);
	bits(cmu, CMU_DIV, 0xf, 15);            /* 400 / 16 = 25 MHz, of which SCLK is a quarter: far under the hub's 25 */
	while ((s10_rd(cmu, CMU_DIV) & 1u << 16) != 0 && now_us() < end) {
	}
	s10_wr(usi, USI_MODE, 2);
	bits(peric1, GPH0 + 8, 0xffff, 0);      /* no pull, function 2 */
	bits(peric1, GPH0, 0xffff, 0x2222);
	s10_wr(spi, USI_CON, 0);                /* out of its reset */
	s10_wr(spi, SLAVE_SEL, 1);
	s10_wr(spi, INT_EN, 0);
	s10_wr(spi, SWAP_CFG, 0);
	s10_wr(spi, MODE_CFG, 0x3ffu << 19);    /* bytes, no DMA, the longest trailing count */
	s10_wr(spi, FB_CLK, 0);
	spi_flush();
}

static uint8_t txf[SHUB_SSI_FRAME + 8], rxf[SHUB_SSI_FRAME + 8];

/* txf out, rxf in; false (and the FIFOs emptied) when the controller did not finish */
static bool
xfer(uint32_t len)
{
	bool ok = true;

	s10_wr(spi, SLAVE_SEL, 0);
	for (uint32_t done = 0; ok && done < len;) {
		uint32_t n = len - done > FIFO_LOAD ? FIFO_LOAD : len - done, got = 0;
		uint64_t end;

		spi_flush();
		for (uint32_t i = 0; i < n; i++) {
			s10_wr(spi, TX_DATA, txf[done + i]);
		}
		s10_wr(spi, CH_CFG, CH_MODE3 | 3);
		for (end = until_ms(10); got < n && now_us() < end;) {
			while (got < n && ((s10_rd(spi, STATUS) >> 15) & 0x7f) != 0) {
				rxf[done + got++] = (uint8_t)s10_rd(spi, RX_DATA);
			}
		}
		s10_wr(spi, CH_CFG, CH_MODE3);
		ok = got == n;
		done += n;
	}
	s10_wr(spi, SLAVE_SEL, 1);
	if (!ok) {
		if (spi_errors++ < 3) {
			hakios_say("s10_ssp: a transfer of %u bytes did not end: status %08x config %08x USI %x\n", len,
			    s10_rd(spi, STATUS), s10_rd(spi, CH_CFG), s10_rd(usi, USI_MODE));
		}
		spi_flush();
	}
	return ok;
}

/* ---- SSI frames ------------------------------------------------------------------------------------------- */

static struct shub_tl_rx tlrx;
static uint8_t last_status;

static void handle_packet(const uint8_t *raw, size_t len);
static bool pay_ack(void);

static void
feed(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (shub_tl_byte(&tlrx, p[i]) == SHUB_TL_PACKET) {
			handle_packet(tlrx.buf, tlrx.len);
		}
	}
}

/* what the chip has: its length first, then that many bytes */
static bool
ssi_rx(void)
{
	uint16_t len, len2;

	memset(txf, 0, sizeof(txf));
	txf[0] = SHUB_SSI_RX;
	if (!xfer(3)) {
		return false;
	}
	len = shub_le16(rxf + 1);
	len = len == 0 ? 254 : len > SHUB_SSI_FRAME - 3 ? SHUB_SSI_FRAME - 3 : len;     /* (none: read anyway, as Samsung's) */
	if (!xfer((uint32_t)len + 3)) {
		return false;
	}
	last_status = rxf[0];
	len2 = shub_le16(rxf + 1);
	feed(rxf + 3, len2 < len ? len2 : len);
	return true;
}

/* one frame of m bytes, and what the chip sends back meanwhile; again until the chip has taken them all */
static bool
ssi_tx(const uint8_t *p, size_t m)
{
	if (shub_ssi_room(last_status) != 0 && m > shub_ssi_room(last_status)) {
		sleep_ms(1);
	}
	for (int tries = 0; tries < 3; tries++) {
		uint16_t nread, taken;

		txf[0] = SHUB_SSI_TX;
		txf[1] = (uint8_t)m;
		txf[2] = (uint8_t)(m >> 8);
		memcpy(txf + 3, p, m);
		txf[3 + m] = txf[4 + m] = 0;
		if (!xfer((uint32_t)m + 5)) {
			return false;
		}
		last_status = rxf[0];
		nread = shub_le16(rxf + 1);
		taken = shub_le16(rxf + 3 + m);
		feed(rxf + 3, nread < m ? nread : m);
		if (taken >= m) {
			return true;
		}
		p += taken;
		m -= taken;
	}
	return false;
}

/* the chip woken, all it has read, `p' sent if there is any */
static bool
exchange(const uint8_t *p, size_t n)
{
	const size_t most = SHUB_SSI_PAYLOAD - 8;
	bool ok = true;
	int frames = 0;

	mcu_req(true);
	sleep_ms(1);
	for (size_t at = 0;;) {
		size_t chunk = n - at > most ? most : n - at;

		while (ok && host_req() && frames++ < 64) {
			ok = ssi_rx() && pay_ack();
		}
		if (!ok || chunk == 0) {
			break;
		}
		ok = ssi_tx(p + at, chunk) && pay_ack();
		at += chunk;
	}
	mcu_req(false);
	return ok;
}

/* what the chip says for `ms', or until done() */
static void
pump(uint32_t ms, bool (*done)(void), uint32_t look_us)
{
	uint64_t end = until_ms(ms);

	while ((done == NULL || !done()) && now_us() < end) {
		if (host_req()) {
			(void)exchange(NULL, 0);
		} else {
			sleep_us(look_us);
		}
	}
}

/* ---- the transport layer ------------------------------------------------------------------------------------ */

static struct {
	uint8_t tx_seq, tx_rel;                 /* the next to send */
	uint8_t rx_seq, rx_rel;                 /* the last received */
	bool rx_rel_any, rel_ack_seen, rel_nacked, synced;
	uint8_t rel_acked;
	uint32_t unacked, bad;
	bool owe;                               /* an acknowledgement, sent once the frame being read is done with */
	uint16_t owe_flags;
	uint8_t owe_rel;
} tl;
static struct {
	bool seen;
	uint32_t asic, rom, patch;
} hubver;
static struct shub_ssp_rx ssprx;

static void ssp_stream(void);

static bool
send_packet(uint16_t flags, const uint8_t *payload, uint16_t size, bool reliable)
{
	static uint8_t framed[2 * SHUB_TL_MAX + 64];
	struct shub_pkt p = { .seq = tl.tx_seq, .flags = flags, .payload = payload, .size = size };
	size_t n;

	if (!(flags & SHUB_F_INTERNAL)) {
		if (tl.unacked > 0) {
			p.flags |= SHUB_F_ACK;
			p.detail[0] = tl.rx_seq;
			tl.unacked = 0;
		}
		if (reliable) {
			p.flags |= SHUB_F_RELIABLE;
			p.detail[1] = tl.tx_rel;
		}
	}
	if ((n = shub_tl_build(framed, sizeof(framed), &p)) == 0) {
		return false;
	}
	tl.tx_seq++;
	return exchange(framed, n);
}

static void
owe_ack(uint16_t flags, uint8_t rel)
{
	tl.owe = true;
	tl.owe_flags = flags;
	tl.owe_rel = rel;
}

static bool
pay_ack(void)
{
	struct shub_pkt p = { .seq = tl.tx_seq, .flags = (uint16_t)(SHUB_F_ACK | tl.owe_flags) };
	uint8_t b[32];
	size_t n;

	if (!tl.owe) {
		return true;
	}
	tl.owe = false;
	tl.unacked = 0;
	p.detail[0] = tl.rx_seq;
	p.detail[2] = p.detail[3] = tl.owe_rel;
	n = shub_tl_build(b, sizeof(b), &p);
	tl.tx_seq++;
	return n != 0 && ssi_tx(b, n);
}

static void
deliver_rpcs(const uint8_t *p, size_t n)
{
	size_t at = 0;
	uint16_t id, len;
	const uint8_t *d;

	while (shub_rpc_next(p, n, &at, &id, &d, &len) == 1) {
		if (id == SHUB_RPC_VERSION && len >= 12) {
			hubver.asic = shub_le32(d);
			hubver.rom = shub_le32(d + 4);
			hubver.patch = shub_le32(d + 8);
			hubver.seen = true;
		} else if (id == SHUB_RPC_SENSOR_RSP && len >= 2 && shub_le16(d) <= len - 2) {
			shub_ssp_rx_add(&ssprx, d + 2, shub_le16(d));
			ssp_stream();
		} else if (id == SHUB_RPC_EXCEPTION && tl.bad++ < 8) {
			hakios_say("s10_ssp: the hub's firmware reports an exception (%u bytes)\n", len);
		}
	}
}

static void
handle_packet(const uint8_t *raw, size_t len)
{
	struct shub_pkt p;
	int r = shub_tl_parse(raw, len, &p);

	if (r != SHUB_TL_OK) {
		if (tl.bad++ < 8) {
			hakios_say("s10_ssp: a packet of %zu bytes refused (%d)\n", len, r);
		}
		return;
	}
	if (p.flags & SHUB_F_RELIABLE_ACK) {
		tl.rel_acked = p.detail[2];
		tl.rel_ack_seen = true;
	}
	if (p.flags & SHUB_F_RELIABLE_NACK) {
		tl.rel_nacked = true;
	}
	if (p.flags & SHUB_F_INTERNAL) {
		if (p.size >= 8 && p.payload[0] == SHUB_TLI_SEQ_RESPONSE) {
			tl.tx_seq = (uint8_t)(p.payload[2] + 1);
			tl.tx_rel = (uint8_t)(p.payload[4] + 1);
			tl.rx_seq = p.payload[5];
			tl.rx_rel = (uint8_t)(p.payload[6] - 1);
			tl.rx_rel_any = tl.synced = true;
		}
		return;
	}
	tl.rx_seq = p.seq;
	if (p.flags & SHUB_F_RELIABLE) {
		uint8_t rel = p.detail[1];

		if (tl.rx_rel_any && rel == tl.rx_rel) {
			owe_ack(SHUB_F_RELIABLE_ACK, rel);      /* had it already */
			return;
		}
		if (tl.rx_rel_any && rel != (uint8_t)(tl.rx_rel + 1)) {
			owe_ack(SHUB_F_RELIABLE_NACK, tl.rx_rel);
			return;
		}
		tl.rx_rel = rel;
		tl.rx_rel_any = true;
		owe_ack(SHUB_F_RELIABLE_ACK, rel);
	} else if (p.size > 0 && ++tl.unacked >= 100) {
		owe_ack(0, 0);
	}
	if (p.size > 0) {
		deliver_rpcs(p.payload, p.size);
	}
}

static bool synced(void) { return tl.synced; }
static bool version_seen(void) { return hubver.seen; }
static bool reliable_answered(void) { return tl.rel_ack_seen || tl.rel_nacked; }

/* sent again until acknowledged */
static bool
send_reliable(const uint8_t *payload, uint16_t size)
{
	uint8_t rel = tl.tx_rel;
	bool ok = false;

	for (int t = 0; t < 10 && !ok; t++) {
		tl.rel_ack_seen = tl.rel_nacked = false;
		tl.tx_rel = rel;
		if (send_packet(0, payload, size, true)) {
			pump(500, reliable_answered, 200);
			ok = tl.rel_ack_seen && tl.rel_acked == rel;
		}
	}
	tl.tx_rel = (uint8_t)(rel + 1);
	return ok;
}

/* the chip's rate found, the packets' numbers agreed, its version asked: the ROM, then the firmware, alike */
static bool
greet(const char *who)
{
	static const uint8_t ask[2] = { SHUB_RPC_VERSION_REQ, 0 };
	uint8_t burst[36];

	memset(burst, 0x80, sizeof(burst));
	memset(&tl, 0, sizeof(tl));
	memset(&tlrx, 0, sizeof(tlrx));
	hubver.seen = false;
	for (int a = 0; a < 5 && !tl.synced; a++) {
		(void)exchange(burst, sizeof(burst));
		pump(100, NULL, 500);
		for (uint8_t s = 1; s <= 6 && !tl.synced; s++) {
			uint8_t request[2] = { SHUB_TLI_SEQ_REQUEST, s };

			(void)send_packet(SHUB_F_INTERNAL | SHUB_F_IGNORE_SEQID, request, 2, false);
			pump(100, synced, 500);
		}
	}
	for (int t = 0; t < 5 && tl.synced && !hubver.seen; t++) {
		(void)send_reliable(ask, sizeof(ask));
		pump(250, version_seen, 500);
	}
	if (!hubver.seen) {
		hakios_say("s10_ssp: %s: %s (status %02x, HOST_REQ %u, %u refused, %u SPI errors)\n", who,
		    tl.synced ? "no version" : "no answer", last_status, host_req(), tl.bad, spi_errors);
		return false;
	}
	hakios_say("s10_ssp: %s: ASIC %08x ROM %08x patch %08x\n", who, hubver.asic, hubver.rom, hubver.patch);
	return true;
}

static bool
load_firmware(void)
{
	static uint8_t body[6 + SHUB_PATCH_MAX_RECORD], pay[SHUB_TL_MAX];
	const uint8_t *data, *patch;
	uint64_t size = 0, began = now_us();
	struct shub_patch_info info;
	size_t at = 0;
	uint32_t addr;
	uint16_t n;

	patch = hakios_image_file("fw", PATCH_FILE, &size, NULL);
	if (patch == NULL || !shub_patch_check(patch, (size_t)size, &info)) {
		hakios_say("s10_ssp: %s fw/%s in the small image (device/samsung/beyond1lte/shubfw.py)\n",
		    patch == NULL ? "no" : "not a patch of the hub's:", PATCH_FILE);
		return false;
	}
	while (shub_patch_next(patch, (size_t)size, &at, &addr, &data, &n) == 1) {
		shub_put32(body, addr);
		body[4] = (uint8_t)n;
		body[5] = (uint8_t)(n >> 8);
		memcpy(body + 6, data, n);
		if (!send_reliable(pay, (uint16_t)shub_rpc_put(pay, SHUB_RPC_WRITE_MEM, body, (uint16_t)(6 + n)))) {
			hakios_say("s10_ssp: the firmware's write at %08x not acknowledged\n", addr);
			return false;
		}
	}
	hakios_say("s10_ssp: firmware: %u writes, %u bytes in %llu ms\n", info.records, info.bytes, (now_us() - began) / 1000);
	shub_put32(body, PATCH_ENTRY);
	(void)send_packet(0, pay, (uint16_t)shub_rpc_put(pay, SHUB_RPC_START_APP, body, 4), false);
	sleep_ms(40);
	return greet("the firmware");
}

/* ---- Samsung's sensor protocol -------------------------------------------------------------------------------- */

/* what the hub's sensors are to sys/board/motion.h, in the order they are started */
static const struct { uint8_t id, motion, from_step; uint32_t ms; const char *name; } sensors[] = {
	{ SSP_LIGHT, HAKIOS_MOTION_LIGHT, 3, LIGHT_MS, "light" },
	{ SSP_ACCEL, HAKIOS_MOTION_ACCEL, 4, MOTION_MS, "accelerometer" },
	{ SSP_GYRO, HAKIOS_MOTION_GYRO, 4, MOTION_MS, "gyroscope" },
	{ SSP_MAG, HAKIOS_MOTION_MAG, 4, MOTION_MS, "compass" },
	{ SSP_PROXIMITY, HAKIOS_MOTION_PROXIMITY, 5, PROXIMITY_MS, "proximity" },
};
#define SENSORS (sizeof(sensors) / sizeof(sensors[0]))

static struct {
	uint32_t init_done, light, bad_frames;
	uint32_t found, accel_range;            /* a bit per sensor of the hub's; g */
	bool answered;
	uint16_t answer_opts;
	uint8_t answer[16];
	size_t answer_len;
} ssp;

static void
on_motion(const struct shub_sample *s)
{
	static uint32_t said[SENSORS];
	int32_t raw[3] = { 0, 0, 0 }, accuracy = 3;
	uint32_t num, v[3];
	uint64_t den;
	unsigned k = 0;

	while (k < SENSORS && sensors[k].id != s->sensor) {
		k++;
	}
	if (k == SENSORS) {
		return;
	}
	for (int i = 0; i < 3; i++) {
		raw[i] = s->sensor == SSP_GYRO ? (int32_t)shub_le32(s->data + 4 * i) :
		    s->sensor != SSP_PROXIMITY ? (int16_t)shub_le16(s->data + 2 * i) :
		    i == 0 ? s->data[0] : i == 1 ? shub_le16(s->data + 1) : 0;
	}
	if (said[k]++ < 3) {
		hakios_say("s10_ssp: %s %d %d %d\n", sensors[k].name, raw[0], raw[1], raw[2]);
	}
	switch (s->sensor) {
	case SSP_ACCEL:                         /* 32768 is the range, to m/s2 */
		num = ssp.accel_range * 980665;
		den = 32768ull * 100000;
		break;
	case SSP_GYRO:                          /* LSM6DSO +-2000 dps: 70 mdps/LSB * 1000 scale (gyro_lsm6dsl.c:38) -> rad/s */
		num = 12217;
		den = 10000000000ull;
		break;
	case SSP_MAG:                           /* 0.015 microtesla, inferred there too */
		num = 15;
		den = 1000;
		accuracy = s->data[6];
		break;
	default:
		/* Samsung prox_detect: 1 = near, 0 = far, 255 = uncalibrated/init (ssp_input.c:506) */
		v[0] = raw[0] == 1;
		v[1] = (uint32_t)raw[1];
		v[2] = 0;
		hakios_motion_sample(HAKIOS_MOTION_PROXIMITY, v, accuracy);
		return;
	}
	for (int i = 0; i < 3; i++) {
		v[i] = shub_float_scaled(raw[i], num, den);
	}
	hakios_motion_sample(sensors[k].motion, v, accuracy);
}

static void
on_sample(__unused void *ctx, const struct shub_sample *s)
{
	static bool published;
	uint32_t lux, v[3] = { 0, 0, 0 };

	if (s->sensor != SSP_LIGHT) {
		on_motion(s);
		return;
	}
	lux = shub_le32(s->data);
	if (ssp.light++ < 5) {
		hakios_say("s10_ssp: light %d lux, clear %u, gain %u, time %u\n", (int)lux, shub_le16(s->data + 14),
		    shub_le16(s->data + 16), shub_le16(s->data + 18));
	}
	if (lux > 200000) {
		return;                         /* more than the sun, or below 0: an error, not a light */
	}
	if (!published) {
		published = true;
		HakiosLightSensorReady();
	}
	hakios_als_report(lux * 1000, "tmd4910");
	v[0] = shub_float_bits(lux);
	hakios_motion_sample(HAKIOS_MOTION_LIGHT, v, 3);
}

static void
ssp_stream(void)
{
	uint16_t opts;
	const uint8_t *d;
	size_t n, used;
	int k;

	while ((k = shub_ssp_rx_peek(&ssprx, &opts, &d, &n, &used)) != SSP_RX_NONE) {
		if (k == SSP_RX_DATA) {
			struct shub_frame_counts c = { 0 };
			int r = shub_ssp_frame(d, n, &c, NULL, on_sample, NULL);

			ssp.init_done += c.init_done;
			if (r != SSP_FRAME_OK && ssp.bad_frames++ < 8) {
				hakios_say("s10_ssp: a frame of %zu bytes not understood at %zu (%d): %02x %02x\n", n, c.stopped_at,
				    r, d[c.stopped_at], c.stopped_at + 1 < n ? d[c.stopped_at + 1] : 0);
			}
		} else {
			ssp.answered = true;
			ssp.answer_opts = opts;
			ssp.answer_len = n < sizeof(ssp.answer) ? n : sizeof(ssp.answer);
			memcpy(ssp.answer, d, ssp.answer_len);
			ssprx.want_read = 0;
		}
		shub_ssp_rx_consume(&ssprx, used);
	}
}

static bool init_seen(void) { return ssp.init_done > 0; }
static bool ssp_answered(void) { return ssp.answered; }

static bool
ssp_send(const uint8_t *p, uint16_t n)
{
	uint8_t body[2 + 32], pay[4 + sizeof(body)];

	body[0] = (uint8_t)n;
	body[1] = 0;
	memcpy(body + 2, p, n);
	return send_packet(0, pay, (uint16_t)shub_rpc_put(pay, SHUB_RPC_SENSOR_REQ, body, (uint16_t)(n + 2)), false);
}

/* one transaction: `len' bytes (32 at most) read into buf, or written from it once the hub says go */
static bool
ssp_cmd(uint8_t cmd, uint16_t type, uint8_t *buf, uint16_t len)
{
	uint8_t h[9];

	shub_ssp_header(h, cmd, len, type, 0);
	ssp.answered = false;
	ssprx.want_read = type == SSP_AP2HUB_READ ? len : 0;
	if (!ssp_send(h, sizeof(h))) {
		return false;
	}
	pump(400, ssp_answered, 500);
	ssprx.want_read = 0;
	if (!ssp.answered || ssp.answer_opts != type) {
		hakios_say("s10_ssp: command %02x: %s\n", cmd, ssp.answered ? "another answer" : "no answer");
		return false;
	}
	if (type == SSP_AP2HUB_READ) {
		memcpy(buf, ssp.answer, len < ssp.answer_len ? len : ssp.answer_len);
		return true;
	}
	return ssp_send(buf, len);
}

/* Samsung's initialize_mcu(), what these sensors need of it */
static bool
ssp_init(uint32_t steps)
{
	uint8_t b[16] = { 0 };
	uint32_t revision;

	pump(1000, init_seen, 500);
	for (int t = 0; t < 3 && b[0] != SSP_WHOAMI_ANSWER; t++) {
		(void)ssp_cmd(SSP_WHOAMI, SSP_AP2HUB_READ, b, 1);
	}
	if (b[0] != SSP_WHOAMI_ANSWER) {
		hakios_say("s10_ssp: the hub's identity is %02x, not 55\n", b[0]);
		return false;
	}
	b[0] = AP_TYPE;
	b[1] = AP_REV;
	if (!ssp_cmd(SSP_AP_INFORMATION, SSP_AP2HUB_WRITE, b, 2)) {
		return false;
	}
	b[0] = b[1] = ACC_POSITION;
	b[2] = MAG_POSITION;
	if (!ssp_cmd(SSP_SENSOR_FORMATION, SSP_AP2HUB_WRITE, b, 3)) {
		return false;
	}
	b[0] = GLASS_TYPE;
	if (!ssp_cmd(SSP_GLASS_TYPE, SSP_AP2HUB_WRITE, b, 1)) {
		return false;
	}
	memset(b, 0, sizeof(b));
	if (!ssp_cmd(SSP_SENSOR_SCANNING, SSP_AP2HUB_READ, b, 8) || !ssp_cmd(SSP_FIRMWARE_REV, SSP_AP2HUB_READ, b + 8, 4)) {
		return false;
	}
	revision = shub_le32(b + 8);
	hakios_say("s10_ssp: firmware revision %u, sensors %08x%08x: %s light sensor\n", revision, shub_le32(b + 4), shub_le32(b),
	    (shub_le32(b) >> SSP_LIGHT) & 1 ? "a" : "NO");
	ssp.found = shub_le32(b);
	if (steps >= 4) {
		b[0] = 0;
		(void)ssp_cmd(SSP_GET_ACCEL_RANGE, SSP_AP2HUB_READ, b, 1);
		ssp.accel_range = b[0] == 2 || b[0] == 4 || b[0] == 16 ? b[0] : 8;
		hakios_say("s10_ssp: the accelerometer's range: %u g (the hub says %u)\n", ssp.accel_range, b[0]);
		if ((ssp.found >> SSP_MAG) & 1) {
			uint8_t mm[sizeof(beyond1lte_mag_matrix)];

			memcpy(mm, beyond1lte_mag_matrix, sizeof(mm));
			bool mm_ok = ssp_cmd(SSP_MAG_STATIC_MATRIX, SSP_AP2HUB_WRITE, mm, sizeof(mm));
			hakios_say("s10_ssp: compass static matrix (%s)\n", mm_ok ? "set" : "refused");
		}
	}
	if (steps >= 5 && ((ssp.found >> SSP_PROXIMITY) & 1)) {
		uint8_t th[8] = {
			(uint8_t)(PROX_HI_THRESH >> 8), (uint8_t)PROX_HI_THRESH,
			(uint8_t)(PROX_LO_THRESH >> 8), (uint8_t)PROX_LO_THRESH,
			(uint8_t)(PROX_DETECT_HI_THRESH >> 8), (uint8_t)PROX_DETECT_HI_THRESH,
			(uint8_t)(PROX_DETECT_LO_THRESH >> 8), (uint8_t)PROX_DETECT_LO_THRESH,
		};
		bool th_ok = ssp_cmd(SSP_PROX_THRESHOLD, SSP_AP2HUB_WRITE, th, sizeof(th));
		hakios_say("s10_ssp: proximity thresholds %u/%u (%s)\n", PROX_HI_THRESH, PROX_LO_THRESH, th_ok ? "set" : "refused");
	}
	return (ssp.found >> SSP_LIGHT) & 1;
}

static bool
sensor(unsigned k, bool on)
{
	uint8_t b[10] = { sensors[k].id };      /* the sensor, its period, no batching, no flags */

	shub_put32(b + 1, sensors[k].ms);
	return ssp_cmd(on ? SSP_SENSOR_ADD : SSP_SENSOR_REMOVE, SSP_AP2HUB_WRITE, b, on ? 10 : 5);
}

/* ---- the thread ------------------------------------------------------------------------------------------------- */

static void
standby(const char *why)
{
	if (powered) {
		nstdby_set(false);
		mcu_req(false);
		powered = false;
	}
	hakios_say("s10_ssp: the hub in standby: %s\n", why);
}

/* which of sensors[] are to run: with the display on the light and what Darwin asks for, with it off the proximity alone (a call) */
static uint32_t
wanted_sensors(uint32_t steps, bool display)
{
	uint32_t asked = hakios_motion_wanted() | 1u << HAKIOS_MOTION_LIGHT, want = 0;

	for (unsigned k = 0; k < SENSORS; k++) {
		if (steps >= sensors[k].from_step && (ssp.found >> sensors[k].id & 1) && (asked >> sensors[k].motion & 1) &&
		    (display || sensors[k].id == SSP_PROXIMITY)) {
			want |= 1u << k;
		}
	}
	return want;
}

/* the sensors started and stopped as they are wanted; the panel's light told as it changes. Returns only on trouble. */
static void
follow(uint32_t steps)
{
	uint32_t told_aor = 0, failures = 0, on = 0;

	while (failures < 5) {
		uint32_t power = 1, aor = hakios_s10_aor, before = spi_errors;
		size_t size = sizeof(power);
		bool ok = true;

		(void)kernel_sysctlbyname("hw.backlight.power", &power, &size, NULL, 0);
		uint32_t change = on ^ wanted_sensors(steps, power != 0), look;

		if (change != 0) {
			unsigned k = (unsigned)__builtin_ctz(change);

			ok = sensor(k, !(on >> k & 1));
			on ^= ok ? 1u << k : 0;
		} else if ((on & 1) && aor != 0 && aor != told_aor) {
			uint8_t b[8];

			shub_put32(b, shub_panel_brightness(aor, PANEL_VTOTAL));
			shub_put32(b + 4, shub_panel_ratio(aor, PANEL_VTOTAL));
			ok = ssp_cmd(SSP_PANEL_INFORMATION, SSP_AP2HUB_WRITE, b, 8);
			told_aor = ok ? aor : told_aor;
		}
		/* shortcut: HOST_REQ polled, every 10 ms for the motion sensors; its interrupt (gpa1-7) if that shows in the battery */
		look = on & ~1u ? 10 : power != 0 ? 100 : 500;
		pump(MAX(look, 100), NULL, look * 1000);
		failures = ok && spi_errors == before ? 0 : failures + 1;
		if (failures == 3) {
			/* Hub may have slept while all sensors were off (e.g. screen lock/unlock): toggle MCU_REQ and resync TL */
			mcu_req(false);
			sleep_ms(2);
			mcu_req(true);
			sleep_ms(5);
			mcu_req(false);
			if (greet("the firmware (resync)")) {
				on = 0;
				told_aor = 0;
			}
		}
	}
}

static void
s10_ssp_thread(void *argument, __unused wait_result_t result)
{
	uint32_t steps = (uint32_t)(uintptr_t)argument, gate = s10_rd(cmu_top, TOP_IP_GATE);

	hakios_say("s10_ssp: IP clock gate %08x, USI16 mux %08x divider %08x gates %08x %08x %08x Q-channel %08x, USI mode %x\n", gate,
	    s10_rd(cmu, CMU_MUX), s10_rd(cmu, CMU_DIV), s10_rd(cmu, cmu_gates[0]), s10_rd(cmu, cmu_gates[1]),
	    s10_rd(cmu, cmu_gates[2]), s10_rd(cmu, CMU_QCH), s10_rd(usi, USI_MODE));
	hakios_say("s10_ssp: pins: gph0 %08x, gpg0 %08x/%02x, gpg4 %08x/%02x, gpa0 %08x/%02x, gpa1 %08x/%02x\n", s10_rd(peric1, GPH0),
	    s10_rd(peric0, GPG0), s10_rd(peric0, GPG0 + 4), s10_rd(peric0, GPG4), s10_rd(peric0, GPG4 + 4), s10_rd(alive, GPA0),
	    s10_rd(alive, GPA0 + 4), s10_rd(alive, GPA1), s10_rd(alive, GPA1 + 4));
	if ((gate & (GATE_MANUAL | GATE_ON)) == GATE_MANUAL) {
		hakios_say("s10_ssp: PERIC1's IP clock is off: nothing touched\n");
		return;
	}
	if (steps < 2) {
		return;
	}
	spi_start();
	mcu_req(false);
	bits(alive, GPA1 + 8, 0xfu << 28, 1u << 28);    /* HOST_REQ: an input, pulled down */
	bits(alive, GPA1, 0xfu << 28, 0);
	pin_out(alive, GPA0, 5, true);
	for (int attempt = 0; attempt < 3; attempt++) {
		if (attempt > 0) {
			hakios_say("s10_ssp: restarting the hub (attempt %d)\n", attempt + 1);
			sleep_ms(100);
		}
		nstdby_set(false);                      /* out of standby by an edge: the chip starts in its ROM */
		powered = true;
		sleep_ms(20);
		nstdby_set(true);
		sleep_ms(50);
		(void)exchange(NULL, 0);
		if (!greet("the ROM")) {
			standby("its ROM does not answer");
			continue;
		} else if (steps < 3) {
			standby("s10_ssp=2 ends here");
			break;
		} else if (!load_firmware() || !ssp_init(steps)) {
			standby("it did not start; the brightness stays by hand");
			continue;
		} else {
			follow(steps);
			standby("it stopped answering; the brightness stays where it is");
		}
	}
}

void hakios_s10_ssp_init(void);
void
hakios_s10_ssp_init(void)
{
	const struct hakios_board *b = hakios_board();
	uint32_t steps = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("s10_ssp", &steps, sizeof(steps)) || steps == 0 || b == NULL || b->name == NULL ||
	    strcmp(b->name, "beyond1lte") != 0) {
		return;
	}
	peric1 = s10_peric1_pins();             /* NULL where PERIC1 is not clocked: then none of it is touched */
	cmu_top = (volatile uint8_t *)ml_io_map(S10_CMU_TOP, 0x4000);
	cmu = (volatile uint8_t *)ml_io_map(S10_CMU_PERIC1, 0x4000);
	peric0 = (volatile uint8_t *)ml_io_map(S10_PERIC0_PINS, 0x1000);
	alive = (volatile uint8_t *)ml_io_map(ALIVE_PINS_PA, 0x1000);
	usi = (volatile uint8_t *)ml_io_map(USI_PAGE_PA, 0x1000);
	spi = (volatile uint8_t *)ml_io_map(SPI_PA, 0x1000);
	if (!peric1 || !cmu_top || !cmu || !peric0 || !alive || !usi || !spi) {
		hakios_say("s10_ssp: the pins' clocks are off, or a block is not mapped: no light sensor\n");
		return;
	}
	if (kernel_thread_start(s10_ssp_thread, (void *)(uintptr_t)steps, &thread) == KERN_SUCCESS) {
		thread_set_thread_name(thread, "s10-ssp");
		thread_deallocate(thread);
	}
}
