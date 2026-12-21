/*
 * The Galaxy S10's (beyond1lte) main microphone, as /dev/hakios-mic: what Darwin records from the device "Codec" of
 * HakiosAudio.driver (components/audio/audio_plugin.c). The device is board/mic.c's: 16-bit samples, one channel,
 * 48 kHz; a read never waits, gives what has come, and keeps the reader 40 ms behind.
 *
 * Ported from the old iOS port (beyond2lte-ios-refactor, drivers/audio/B2LMic.h, B1L-0496..0516). There the codec's
 * side worked on the phone (its ID, FLL1 locked, the input on, AIF1 set), but nothing was ever recorded: THE CAPTURE
 * (UAIF0, WDMA1) HAD NOT RUN ON AN S10 when this was written. It is the Galaxy S9's, which did record
 * (Scion-Project/hackios-xnu-kernel, hakios.exynos_abox.c "abox rec"), at the offsets of Samsung's abox_soc.h for
 * ABOX 2.0.
 *
 * Path: a digital microphone (DMIC1, fed by MICBIAS1A) -> IN3L of the Cirrus CS47L93 -> AIF1, a slave -> ABOX's UAIF0
 * (I2S, the master, 2 x 16 bits, 1.536 MHz) -> NSRC0 -> SIFM0 -> WDMA1 -> a ring in the loader's low-DMA window.
 *   codec     SPI bit-banged on gpp0-4..7 (32-bit address, its top bit set to read, 16 bits of padding, 16 of data);
 *             reset gpg1-0; DCVDD is LDO18M of the S2MPS19, 1.2 V, switched through ACPM (IPC channel 2)
 *   MCLK1     the SoC's CLKOUT0 (PMU), 26 MHz; FLL1 makes SYSCLK 98.304 MHz of it
 *   ring      +80 MB of lowdma= (the display has 0-34 MB, the loudspeaker +64 MB, Wi-Fi +96 MB)
 * ABOX, its clocks and pd-aud are used as the bootloader left them, as the loudspeaker's driver does (s10_audio.c); its
 * RDMA0, UAIF1, routes and ring are not touched. UAIF0 and WDMA1 run only while the device is open.
 * shortcut: the codec, its clock and its supply stay on for the whole run once up; switch them with the device if the
 * battery shows it.
 *
 * Boot-args:
 *   s10_mic=1            on (default off: nothing read or written)
 *   s10_mic_stage=N      for bring-up: 1 read only, 2 + the codec powered and its ID read, 3 + its clocks, 4 + the
 *                        microphone, 5 (default) + AIF1 and /dev/hakios-mic. 2 is undone afterwards, as is a failure.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <miscfs/devfs/devfs.h>
#include <pexpert/pexpert.h>
#include <sys/conf.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include "kernel.h"
#include "board.h"
#include "log.h"
#include "time.h"
#include "s10_mic_calc.h"

static LCK_GRP_DECLARE(s10_mic_group, "s10-mic");
static LCK_MTX_DECLARE(s10_mic_lock, &s10_mic_group);

static inline uint32_t
rd(volatile uint8_t *base, uint32_t offset)
{
	return *(volatile uint32_t *)(base + offset);
}

static inline void
wr(volatile uint8_t *base, uint32_t offset, uint32_t value)
{
	*(volatile uint32_t *)(base + offset) = value;
	__builtin_arm_dsb(0xf);
}

static inline void
bits(volatile uint8_t *base, uint32_t offset, uint32_t mask, uint32_t value)
{
	wr(base, offset, (rd(base, offset) & ~mask) | value);
}

/* ---- the PMIC, through the APM (B2LACPM.h, B2LCPU.cpp's b2l_acpm_xfer and b2l_pmic_rw) --------------------------- */

#define ACPM_MBOX_PA    0x15900000ULL
#define ACPM_SRAM_PA    0x02039000ULL
#define ACPM_SRAM_SIZE  0x30000u
#define ACPM_INITDATA   0x7000u
#define ACPM_PMIC_CH    2u                      /* the device tree's acpm-ipc-channel; the clocks have channel 5 (mali.c) */
#define ACPM_INTGR0     0x08u
#define ACPM_INTCR1     0x20u
#define PMIC_TYPE       1u                      /* the S2MPS19's PMIC block */
#define PMIC_L18CTRL    0x57u                   /* LDO18M: enable [7:6], 700 mV + 12.5 mV a step [5:0] */
#define PMIC_L18_ON     0xc0u
#define PMIC_L18_1V2    40u

static struct {
	volatile uint8_t *sram, *mbox;
	uint32_t id, elem, len, seq;
	uint32_t tx_base, tx_front, tx_rear, rx_base, rx_front, rx_rear;
} acpm;

static bool
acpm_in(uint32_t offset, uint32_t bytes)
{
	return offset < ACPM_SRAM_SIZE && bytes <= ACPM_SRAM_SIZE - offset && (offset & 3) == 0;
}

static bool
acpm_open(void)
{
	uint32_t channels, count, c;

	acpm.sram = (volatile uint8_t *)ml_io_map(ACPM_SRAM_PA, ACPM_SRAM_SIZE);
	acpm.mbox = (volatile uint8_t *)ml_io_map(ACPM_MBOX_PA, 0x1000);
	if (acpm.sram == NULL || acpm.mbox == NULL) {
		return false;
	}
	channels = rd(acpm.sram, ACPM_INITDATA + 8);
	count = rd(acpm.sram, ACPM_INITDATA + 24);
	if (count <= ACPM_PMIC_CH || count > 32 || !acpm_in(channels, 72 * count)) {
		return false;
	}
	c = channels + 72 * ACPM_PMIC_CH;
	acpm.id = rd(acpm.sram, c);
	acpm.tx_rear = rd(acpm.sram, c + 16);
	acpm.tx_front = rd(acpm.sram, c + 20);
	acpm.tx_base = rd(acpm.sram, c + 24);
	acpm.rx_rear = rd(acpm.sram, c + 40);
	acpm.rx_front = rd(acpm.sram, c + 44);
	acpm.rx_base = rd(acpm.sram, c + 48);
	acpm.len = rd(acpm.sram, c + 52);
	acpm.elem = rd(acpm.sram, c + 56);
	if (acpm.id >= 16 || acpm.elem < 16 || acpm.elem > 64 || (acpm.elem & 3) || acpm.len < 2 || acpm.len > 64 ||
	    !acpm_in(acpm.tx_rear, 4) || !acpm_in(acpm.tx_front, 4) || !acpm_in(acpm.tx_base, acpm.elem * acpm.len) ||
	    !acpm_in(acpm.rx_rear, 4) || !acpm_in(acpm.rx_front, 4) || !acpm_in(acpm.rx_base, acpm.elem * acpm.len)) {
		return false;
	}
	/* (replies the bootloader left are dropped: one could carry a number of ours) */
	if (rd(acpm.sram, acpm.rx_front) < acpm.len) {
		wr(acpm.sram, acpm.rx_rear, rd(acpm.sram, acpm.rx_front));
	}
	return true;
}

/* One register of the PMIC read (write false: into *value) or written; 0, or below 0 when the APM does not answer. */
static int
pmic(uint32_t reg, bool write, uint8_t *value)
{
	uint32_t front = rd(acpm.sram, acpm.tx_front), next = front + 1 == acpm.len ? 0 : front + 1, slot;
	uint64_t until = now_us() + 15000;
	uint32_t command[2] = { PMIC_TYPE << 8 | reg, (write ? 1u : 0u) | (uint32_t)*value << 8 };

	if (front >= acpm.len) {
		return -1;
	}
	while (next == rd(acpm.sram, acpm.tx_rear)) {
		if (now_us() > until) {
			return -2;
		}
		sleep_us(10);
	}
	acpm.seq = acpm.seq >= 63 ? 1 : acpm.seq + 1;
	command[0] |= acpm.seq << 16;
	slot = acpm.tx_base + acpm.elem * front;
	for (uint32_t i = 0; i < acpm.elem / 4; i++) {
		wr(acpm.sram, slot + 4 * i, i < 2 ? command[i] : 0);
	}
	wr(acpm.sram, acpm.tx_front, next);
	wr(acpm.mbox, ACPM_INTGR0, (1u << acpm.id) << 16);
	for (until = now_us() + 50000; now_us() < until; sleep_us(10)) {
		uint32_t got = rd(acpm.sram, acpm.rx_front), taken = rd(acpm.sram, acpm.rx_rear);

		if (got >= acpm.len || taken >= acpm.len) {
			return -3;
		}
		for (uint32_t i = taken; i != got; i = (i + 1) % acpm.len) {
			uint32_t at = acpm.rx_base + acpm.elem * i, answer;

			if (((rd(acpm.sram, at) >> 16) & 0x3f) != acpm.seq) {
				continue;
			}
			answer = rd(acpm.sram, at + 4);
			wr(acpm.sram, acpm.rx_rear, (i + 1) % acpm.len);        /* (older ones, late, go with it) */
			if (rd(acpm.sram, acpm.rx_front) == (i + 1) % acpm.len) {
				wr(acpm.mbox, ACPM_INTCR1, 1u << acpm.id);
			}
			if ((answer >> 24) != 0) {
				return -5;
			}
			if (!write) {
				*value = (uint8_t)(answer >> 8);
			}
			return 0;
		}
	}
	return -4;
}

/* ---- the codec's SPI, by hand: mode 0, the most significant bit first --------------------------------------------- */

#define PERIC0_PIN_PA   0x10430000ULL
#define GPP0            0x000u                  /* CON +0, DAT +4 */
#define GPG1            0x0a0u                  /* pin 0: the codec's reset, released high */
#define PIN_CLK         4u
#define PIN_OUT         5u
#define PIN_IN          6u
#define PIN_CS          7u

static volatile uint8_t *peric;
static uint32_t gpp0_dat;

static void
pin(unsigned which, bool high)
{
	gpp0_dat = high ? gpp0_dat | 1u << which : gpp0_dat & ~(1u << which);
	wr(peric, GPP0 + 4, gpp0_dat);
	spin_us(1);
}

/* COUNT bits out, the last 16 read returned */
static uint16_t
shift(uint64_t out, unsigned count)
{
	uint16_t in = 0;

	while (count-- > 0) {
		pin(PIN_OUT, (out >> count) & 1);
		pin(PIN_CLK, true);
		in = (uint16_t)(in << 1 | ((rd(peric, GPP0 + 4) >> PIN_IN) & 1));
		pin(PIN_CLK, false);
	}
	return in;
}

static uint16_t
codec_read(uint32_t reg)
{
	uint16_t value;

	pin(PIN_CS, false);
	(void)shift((uint64_t)(reg | 0x80000000u) << 16, 48);
	value = shift(0, 16);
	pin(PIN_CS, true);
	return value;
}

static void
codec_write(uint32_t reg, uint16_t value)
{
	pin(PIN_CS, false);
	(void)shift((uint64_t)reg << 16, 48);
	(void)shift(value, 16);
	pin(PIN_CS, true);
}

struct setting {
	const char *what;
	uint16_t reg, mask, value;
};

/* Each set and read back; false at the first that does not take. */
static bool
codec_set(const struct setting *list, unsigned count)
{
	for (unsigned i = 0; i < count; i++) {
		const struct setting *s = &list[i];
		uint16_t was = codec_read(s->reg), now;

		codec_write(s->reg, (uint16_t)((was & ~s->mask) | s->value));
		now = codec_read(s->reg);
		if ((now & s->mask) != s->value) {
			hakios_say("s10_mic: codec %s (%04x): %04x -> %04x, NOT taken\n", s->what, s->reg, was, now);
			return false;
		}
	}
	return true;
}
#define CODEC_SET(list) codec_set(list, sizeof(list) / sizeof((list)[0]))

/* ---- the codec set up: Scion's hakios.cs47l93.c steps 4-6, as B2LMic.h has them ------------------------------------ */

#define PMU_PA          0x15860000ULL
#define PMU_CLKOUT0     0x0a00u                 /* SEL [13:8] 1: the 26 MHz crystal; bit 0 clear: on */
#define PMU_PD_AUD_ST   0x1904u
#define PMU_ABOX_PAD    0x1920u
#define CODEC_ID        0x6371u                 /* a CS47L92 or 93 */

static volatile uint8_t *pmu;

static bool
codec_clocks(void)
{
	struct mic_fll f;

	bits(pmu, PMU_CLKOUT0, 0x3fu << 8 | 1u, 1u << 8);
	sleep_ms(1);
	if (!mic_fll_settings(26000000, 98304000 / 2, &f)) {
		return false;
	}
	const struct setting fll[] = {
		{ "FLL1 HOLD", 0x171, 0x0004, 0x0004 },
		{ "FLL1 N", 0x172, 0xffff, (uint16_t)f.n },
		{ "FLL1 THETA", 0x173, 0xffff, (uint16_t)f.theta },
		{ "FLL1 LAMBDA", 0x174, 0xffff, (uint16_t)f.lambda },
		{ "FLL1 FB_DIV", 0x175, 0x03ff, (uint16_t)f.fbdiv },
		{ "FLL1 REFCLK_DIV", 0x176, 0x00c0, (uint16_t)(f.refdiv << 6) },
		{ "FLL1 gains", 0x178, 0xffff, (uint16_t)f.gains },
		{ "FLL1 HP, PHASEDET", 0x17a, 0xd000, (uint16_t)(f.hp << 14 | 0x1000) },
		{ "FLL1 LOCKDET_THR", 0x17b, 0x001e, (uint16_t)(f.lockdet << 1) },
		{ "FLL1 fast source", 0x17d, 0x0103, (uint16_t)f.fast },
		{ "FLL1 REFCLK_SRC MCLK1", 0x171, 0xf000, 0 },
		{ "FLL1 ENA", 0x171, 0x0001, 0x0001 },
		{ "FLL1 LOCKDET", 0x17b, 0x0001, 0x0001 },
	};
	static const struct setting sysclk[] = {
		{ "SAMPLE_RATE_1 48 kHz", 0x102, 0x001f, 0x0003 },
		{ "SYSCLK from FLL1, 98.304 MHz", 0x101, 0x870f, 0x0404 },
		{ "SYSCLK_ENA", 0x101, 0x0040, 0x0040 },
	};

	if (!CODEC_SET(fll)) {
		return false;
	}
	codec_write(0x172, (uint16_t)(codec_read(0x172) | 0x8000));     /* CTRL_UPD (clears itself) */
	codec_write(0x171, (uint16_t)(codec_read(0x171) & ~0x0004));    /* HOLD off */
	for (unsigned ms = 0; (codec_read(0x1881) & 0x0100) == 0; ms++) {       /* IRQ1_RAW_STATUS_2: FLL1 locked */
		if (ms == 40) {
			hakios_say("s10_mic: FLL1 has NOT locked in 40 ms (CLKOUT0 %08x)\n", rd(pmu, PMU_CLKOUT0));
			return false;
		}
		sleep_ms(1);
	}
	return CODEC_SET(sysclk);
}

static bool
codec_input(void)
{
	static const struct setting supply[] = {
		{ "LDO2 MICVDD 3.0 V", 0x213, 0x07e0, 0x24 << 5 },
		{ "CPMIC_ENA", 0x200, 0x0003, 0x0001 },
	}, bias[] = {
		{ "MICBIAS1 1.8 V, on", 0x218, 0x81eb, 0x8000 | 3 << 5 | 1 },
		{ "MICBIAS1A on", 0x21c, 0x0003, 0x0003 },
	}, input[] = {
		{ "IN3L high pass, DMIC from MICBIAS1", 0x320, 0x9800, 0x8800 },
		{ "DMIC3L 3.072 MHz", 0x322, 0x0700, 0x0500 },
	}, on[] = {
		{ "IN3L +8 dB, unmuted", 0x321, 0x01ff, 0x0090 },       /* 0x80 is 0 dB, 0.5 dB a step */
		{ "IN3L on", 0x300, 0x0020, 0x0020 },
	};
	uint16_t status;

	if (!CODEC_SET(supply)) {
		return false;
	}
	sleep_ms(3);
	if (!CODEC_SET(bias)) {
		return false;
	}
	sleep_ms(5);
	if (!CODEC_SET(input)) {
		return false;
	}
	codec_write(0x321, (uint16_t)((codec_read(0x321) & ~0x03ff) | 0x0290));         /* with IN_VU, which reads 0 */
	if (!CODEC_SET(on)) {
		return false;
	}
	sleep_ms(20);
	status = codec_read(0x301);
	if ((status & 0x0020) == 0) {
		hakios_say("s10_mic: IN3L is NOT on (INPUT_ENABLES_STATUS %04x)\n", status);
	}
	return (status & 0x0020) != 0;
}

static bool
codec_aif1(void)
{
	static const struct setting aif1[] = {
		{ "GPIO5 AIF1", 0x1708, 0x63ff, 0x6000 },
		{ "GPIO6 AIF1", 0x170a, 0x63ff, 0x6000 },
		{ "GPIO7 AIF1", 0x170c, 0x63ff, 0x6000 },
		{ "GPIO8 AIF1", 0x170e, 0x63ff, 0x6000 },
		{ "AIF1 slave", 0x500, 0x0020, 0 },
		{ "AIF1 at SAMPLE_RATE_1", 0x503, 0xf800, 0 },
		{ "AIF1 I2S", 0x504, 0x0007, 2 },
		{ "AIF1 32 bit clocks a frame", 0x506, 0x1fff, 32 },
		{ "AIF1 TX 16 in 16", 0x507, 0x3fff, 16 << 8 | 16 },
		{ "AIF1 RX 16 in 16", 0x508, 0x3fff, 16 << 8 | 16 },
		{ "AIF1TX1 from IN3L", 0x700, 0x00ff, 0x14 },
		{ "AIF1TX1 0 dB", 0x701, 0x00fe, 0x80 },
		{ "AIF1TX2 from IN3L", 0x708, 0x00ff, 0x14 },
		{ "AIF1TX2 0 dB", 0x709, 0x00fe, 0x80 },
		{ "AIF1 TX1, TX2 on", 0x519, 0x0003, 0x0003 },
	};

	return CODEC_SET(aif1);
}

/* ---- the capture, while Darwin has the device open ------------------------------------------------------------------ */

#define CMU_TOP_PA      0x1a240000ULL
#define CMU_TOP_AUD     0x201cu                 /* GATE_CLKCMU_AUD_CPU */
#define CMU_AUD_PA      0x18c00000ULL
#define CMU_PLL         0x0120u                 /* PLL_AUD0: ENABLE 31, STABLE 29, M 25:16, P 13:8, S 2:0 */
#define CMU_PLL_K       0x012cu
#define CMU_MUX_UAIF0   0x100cu
#define CMU_DIV_AUDIF   0x1800u
#define CMU_DIV_UAIF0   0x182cu
#define CMU_ACLK        0x2010u
#define CMU_BCLK_UAIF0  0x2020u
#define CMU_GPIO_PCLK   0x205cu
#define CMU_QCH_ACLK    0x3020u
#define CMU_QCH_GPIO    0x304cu
#define ABOX_PA         0x18c50000ULL
#define ABOX_SYSPOWER   0x0010u
#define ABOX_SYSPOWERED 0x0014u
#define ABOX_QCH_OFF    0x0038u                 /* QCHANNEL_DISABLE: bit 2 BCLK_UAIF0 */
#define ABOX_ROUTE1     0x0044u                 /* NSRC0 [3:0]: 8 UAIF0 */
#define ABOX_SPUM0      0x0300u                 /* NSRC0: ASRC 4, OUT 7 (0: to WDMA) */
#define ABOX_SPUM3      0x030cu                 /* bit 0: SIFM0 flushed */
#define ABOX_SBANK      0x0328u                 /* NSRC0's sample bank: SIZE [29:20] in 16 bytes */
#define ABOX_UAIF0_0    0x0500u                 /* MIC_ENABLE 1, MODE (master) 2, IRQ_MODE 3, DATA_MODE 4 */
#define ABOX_UAIF0_1    0x0504u
#define ABOX_UAIF0_ST   0x050cu
#define WDMA1           0x3100u
#define WDMA1_ST        (WDMA1 + 0x30)
#define AUD_PIN_PA      0x18c60000ULL           /* gpb0-1..4: UAIF0 */
#define BCLK_HZ         1536000u
#define RING_OFFSET     0x5000000ULL            /* in the loader's low-DMA window */

static volatile uint8_t *cmu, *abox, *pads;
static volatile uint32_t *ring;                 /* a frame a word, left in the low half */
static uint32_t ring_pa, uaif0_was, last;
static bool open_now, running, primed;
static uint32_t given, dry, peak;

static bool
gate_open(uint32_t gate)
{
	return (gate & 1u << 20) == 0 || (gate & 1u << 21) != 0;
}

/* The ring and the registers; nothing behind pd-aud is touched unless it, its clocks and its PLL are on. */
static bool
capture_map(void)
{
	volatile uint8_t *top = (volatile uint8_t *)ml_io_map(CMU_TOP_PA, 0x3000);
	uint64_t window = 0, megabytes = 0;

	(void)PE_parse_boot_argn("lowdma", &window, sizeof(window));
	(void)PE_parse_boot_argn("lowdma_mb", &megabytes, sizeof(megabytes));
	if (window == 0 || RING_OFFSET + MIC_RING_BYTES > megabytes << 20 ||
	    window + RING_OFFSET + MIC_RING_BYTES > 0x100000000ULL) {
		hakios_say("s10_mic: no room for the ring in the loader's window (lowdma=%#llx lowdma_mb=%llu)\n", window, megabytes);
		return false;
	}
	if (top == NULL || (rd(pmu, PMU_PD_AUD_ST) & 1) == 0 || !gate_open(rd(top, CMU_TOP_AUD))) {
		hakios_say("s10_mic: pd-aud or its clock is off: ABOX left alone\n");
		return false;
	}
	if ((cmu = (volatile uint8_t *)ml_io_map(CMU_AUD_PA, 0x4000)) == NULL) {
		return false;
	}
	if ((rd(cmu, CMU_PLL) & 0xa0000000u) != 0xa0000000u || !gate_open(rd(cmu, CMU_ACLK)) || (rd(cmu, CMU_QCH_ACLK) & 3) == 0 ||
	    !gate_open(rd(cmu, CMU_GPIO_PCLK)) || (rd(cmu, CMU_QCH_GPIO) & 3) == 0) {
		hakios_say("s10_mic: ABOX's clocks are off (PLL_AUD0 %08x): left alone\n", rd(cmu, CMU_PLL));
		return false;
	}
	abox = (volatile uint8_t *)ml_io_map(ABOX_PA, 0x4000);
	pads = (volatile uint8_t *)ml_io_map(AUD_PIN_PA, 0x1000);
	/* (no memory of the kernel's: mapped as a device's, whole aligned words only, and nothing cached to go stale) */
	ring = (volatile uint32_t *)ml_io_map_wcomb(window + RING_OFFSET, round_page(MIC_RING_BYTES));
	ring_pa = (uint32_t)(window + RING_OFFSET);
	return abox != NULL && pads != NULL && ring != NULL;
}

static int
capture_start(void)
{
	uint32_t pll = rd(cmu, CMU_PLL), k = rd(cmu, CMU_PLL_K), p = (pll >> 8) & 0x3f, first, now;
	uint64_t hz, audif, n;

	if ((rd(abox, WDMA1_ST) >> 31) != 0 || (rd(abox, WDMA1) & 1) != 0) {
		hakios_say("s10_mic: WDMA1 is running already (status %08x): not touched\n", rd(abox, WDMA1_ST));
		return EBUSY;
	}
	/* PLL_AUD0 = 26 MHz (M + K / 65536) / (P << S); AUDIF divides it, UAIF0's divider makes the bit clock */
	hz = p == 0 ? 0 : ((26000000ULL * (uint64_t)((int64_t)((pll >> 16) & 0x3ff) * 65536 + (int16_t)k)) / (p << (pll & 7))) >> 16;
	audif = hz / ((rd(cmu, CMU_DIV_AUDIF) & 0x1ff) + 1);
	n = (audif + BCLK_HZ / 2) / BCLK_HZ;
	if (n < 1 || n > 512) {
		hakios_say("s10_mic: AUDIF at %llu Hz gives no 1.536 MHz\n", audif);
		return EIO;
	}
	for (uint32_t i = 0; i < MIC_RING_FRAMES; i++) {
		ring[i] = 0;
	}
	if ((rd(pmu, PMU_ABOX_PAD) & 0x800) == 0) {
		bits(pmu, PMU_ABOX_PAD, 0, 0x800);
	}
	bits(cmu, CMU_DIV_UAIF0, 0x1ff, (uint32_t)(n - 1));
	for (unsigned i = 0; i < 100 && (rd(cmu, CMU_DIV_UAIF0) & 1u << 16) != 0; i++) {
		spin_us(1);
	}
	bits(cmu, CMU_MUX_UAIF0, 1, 0);
	if (!gate_open(rd(cmu, CMU_BCLK_UAIF0))) {
		bits(cmu, CMU_BCLK_UAIF0, 0, 1u << 21);
	}
	bits(pads, 0x00, 0xffff0, 0x22220);             /* gpb0-1..4: UAIF0, pulled down */
	bits(pads, 0x08, 0xffff0, 0x11110);

	bits(abox, ABOX_SYSPOWER, 0, 1);                /* DRAM: the loudspeaker wants it too, so it is never taken back */
	for (unsigned i = 0; i < 1000 && (rd(abox, ABOX_SYSPOWERED) & 1) == 0; i++) {
		spin_us(10);
	}
	if ((rd(abox, ABOX_SYSPOWERED) & 1) == 0) {
		hakios_say("s10_mic: ABOX is not given the DRAM\n");
		return EIO;
	}
	uaif0_was = rd(abox, ABOX_UAIF0_0);
	wr(abox, ABOX_UAIF0_1, 0x0984f000);             /* I2S, 2 x 16 bits: FORMAT 9, BCLK_POLARITY, SLOT_MAX 1, SBIT_MAX 15 */
	wr(abox, ABOX_UAIF0_0, (uaif0_was & ~0x1bu) | 0x14);    /* the master, DATA_MODE; neither side on yet */
	bits(abox, ABOX_QCH_OFF, 0, 1u << 2);
	bits(abox, ABOX_ROUTE1, 0xf, 8);
	bits(abox, ABOX_SPUM0, 1u << 4 | 1u << 7, 0);
	wr(abox, ABOX_SPUM3, 1);
	/* (with a bank of 0 the S9's WDMA1 waited for ever and UAIF0 said ERROR_OF_MIC) */
	bits(abox, ABOX_SBANK, 0x3ffu << 20, (512u / 16) << 20);

	/* CTRL0's fields as RDMA0's (Samsung's header names only ENABLE for a WDMA; the S9 records with these) */
	bits(abox, WDMA1 + 0x18, 0xffffff, 0x800000);   /* the volume: 1 */
	wr(abox, WDMA1 + 0x08, ring_pa);
	wr(abox, WDMA1 + 0x0c, ring_pa + MIC_RING_BYTES);
	wr(abox, WDMA1 + 0x14, ring_pa);
	bits(abox, WDMA1 + 0x10, 0xfff0, MIC_PERIOD_BYTES);
	bits(abox, WDMA1, 0x007f3f21, 9u << 8 | 1u << 5 | 8u << 19);    /* 16 bits x 2, BUF_UPDATE, bursts of 8 */
	bits(abox, WDMA1, 0, 1);
	bits(abox, ABOX_UAIF0_0, 0, 2);                 /* MIC_ENABLE */
	running = true;
	last = given = dry = peak = 0;
	primed = false;
	first = rd(abox, WDMA1_ST);
	sleep_ms(5);
	now = rd(abox, WDMA1_ST);
	hakios_say("s10_mic: listening: UAIF0 at %llu Hz (%08x/%08x status %08x), WDMA1 %08x status %08x -> %08x: %s\n", audif / n,
	    rd(abox, ABOX_UAIF0_0), rd(abox, ABOX_UAIF0_1), rd(abox, ABOX_UAIF0_ST), rd(abox, WDMA1), first, now,
	    now != first ? "it writes" : "it does NOT write");
	return 0;
}

static void
capture_stop(void)
{
	unsigned i;

	bits(abox, ABOX_UAIF0_0, 2, 0);
	bits(abox, WDMA1, 1, 0);
	for (i = 0; i < 40 && (rd(abox, WDMA1_ST) >> 31) != 0; i++) {
		sleep_ms(1);
	}
	wr(abox, ABOX_UAIF0_0, uaif0_was);
	bits(abox, ABOX_QCH_OFF, 1u << 2, 0);
	running = false;
	/* (one that does not stop writes on into its own ring, which nobody else has; the next open is refused) */
	hakios_say("s10_mic: stopped: %u.%02u s given, %u reads short, peak %u of 32768%s\n", given / 48000,
	    given % 48000 * 100 / 48000, dry, peak, i < 40 ? "" : "; WDMA1 has NOT stopped");
}

static int
s10_mic_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	int error = 0;

	lck_mtx_lock(&s10_mic_lock);
	if (!open_now && (error = capture_start()) == 0) {
		open_now = true;
	}
	lck_mtx_unlock(&s10_mic_lock);
	return error;
}

/* (on the last close) */
static int
s10_mic_close(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	lck_mtx_lock(&s10_mic_lock);
	if (running) {
		capture_stop();
	}
	open_now = false;
	lck_mtx_unlock(&s10_mic_lock);
	return 0;
}

static int
s10_mic_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	int16_t some[256];
	uint32_t at, want = (uint32_t)MIN(uio_resid(uio) / 2, MIC_MOST), ready;
	int error = 0;

	lck_mtx_lock(&s10_mic_lock);
	if (running && want > 0 && (at = mic_position(rd(abox, WDMA1_ST))) < MIC_RING_FRAMES) {
		ready = mic_ready(&last, at, want, &primed);
		dry += ready < want;
		while (ready > 0 && error == 0) {
			uint32_t n = MIN(ready, sizeof(some) / sizeof(some[0]));

			for (uint32_t i = 0; i < n; i++) {
				some[i] = (int16_t)ring[(last + i) % MIC_RING_FRAMES];
				peak = MAX(peak, (uint32_t)(some[i] < 0 ? -(int32_t)some[i] : some[i]));
			}
			if ((error = uiomove((caddr_t)some, (int)(n * 2), uio)) == 0) {
				last = (last + n) % MIC_RING_FRAMES;
				given += n;
				ready -= n;
			}
		}
	}
	lck_mtx_unlock(&s10_mic_lock);
	return error;
}

static const struct cdevsw s10_mic_cdevsw = {
	.d_open = s10_mic_open, .d_close = s10_mic_close, .d_read = s10_mic_read, .d_write = eno_rdwrt,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

/* ---- the bring-up --------------------------------------------------------------------------------------------------- */

static void
s10_mic_thread(__unused void *arg, __unused wait_result_t wr_)
{
	uint32_t stage = 5, con, dat, reset_con, reset_dat, clkout;
	uint8_t ldo = 0, value, back = 0;
	uint16_t id;
	int error, major;
	bool ok;

	(void)PE_parse_boot_argn("s10_mic_stage", &stage, sizeof(stage));
	peric = (volatile uint8_t *)ml_io_map(PERIC0_PIN_PA, 0x1000);
	pmu = (volatile uint8_t *)ml_io_map(PMU_PA, 0x3000);
	if (peric == NULL || pmu == NULL || !acpm_open()) {
		hakios_say("s10_mic: the registers or the APM's channel are not there: no microphone\n");
		return;
	}
	con = rd(peric, GPP0);
	dat = rd(peric, GPP0 + 4);
	reset_con = rd(peric, GPG1);
	reset_dat = rd(peric, GPG1 + 4);
	clkout = rd(pmu, PMU_CLKOUT0);
	error = pmic(PMIC_L18CTRL, false, &ldo);
	hakios_say("s10_mic: found: gpp0 %08x/%02x, gpg1 %08x/%02x (codec %s), CLKOUT0 %08x, LDO18M %02x (error %d)\n", con, dat & 0xff,
	    reset_con, reset_dat & 0xff, (reset_dat & 1) ? "released" : "in reset", clkout, ldo, error);
	if (stage < 2 || error != 0) {
		return;
	}
	value = PMIC_L18_ON | PMIC_L18_1V2;
	if ((ldo & PMIC_L18_ON) != PMIC_L18_ON && (pmic(PMIC_L18CTRL, true, &value) != 0 ||
	    pmic(PMIC_L18CTRL, false, &back) != 0 || back != value)) {
		hakios_say("s10_mic: LDO18M does not switch on (%02x): no microphone\n", back);
		(void)pmic(PMIC_L18CTRL, true, &ldo);
		return;
	}
	sleep_ms(5);                                    /* regulator-enable-ramp-delay */
	gpp0_dat = (dat | 1u << PIN_CS) & ~(1u << PIN_CLK);
	wr(peric, GPP0 + 4, gpp0_dat);
	wr(peric, GPP0, (con & 0x0000ffffu) | 0x10110000u);     /* 4, 5, 7 out; 6 in */
	bits(peric, GPG1 + 4, 1, 0);
	bits(peric, GPG1, 0xf, 1);
	sleep_ms(2);
	bits(peric, GPG1 + 4, 0, 1);
	sleep_ms(10);                                   /* the codec's own start, a few ms (madera-core.c) */
	id = codec_read(0);
	hakios_say("s10_mic: the codec's ID is %04x: %s\n", id, id == CODEC_ID ? "a CS47L93" : "NOT 6371, no microphone");

	ok = id == CODEC_ID && stage >= 3 && codec_clocks() && (stage < 4 || codec_input()) && (stage < 5 || codec_aif1());
	if (ok) {
		hakios_say("s10_mic: the codec is up (stage %u): FLL1 locked%s%s\n", stage, stage >= 4 ? ", IN3L on" : "",
		    stage >= 5 ? ", AIF1 waits for UAIF0" : "");
	}
	if (ok && stage >= 5) {
		ok = capture_map();
		if (ok && ((major = cdevsw_add(-1, &s10_mic_cdevsw)) < 0 ||
		    devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "hakios-mic") == NULL)) {
			hakios_say("s10_mic: /dev/hakios-mic cannot be made\n");
			ok = false;
		}
		if (ok) {
			hakios_say("s10_mic: ready: /dev/hakios-mic, the ring at %#x; it listens only while Darwin records\n", ring_pa);
		}
	}
	if (!ok) {                                      /* as it was found, in reverse */
		bits(peric, GPG1 + 4, 1, reset_dat & 1);
		bits(peric, GPG1, 0xf, reset_con & 0xf);
		wr(pmu, PMU_CLKOUT0, clkout);
		wr(peric, GPP0, con);
		wr(peric, GPP0 + 4, dat);
		(void)pmic(PMIC_L18CTRL, true, &ldo);
		hakios_say("s10_mic: the codec is put back as it was found\n");
	}
}

void hakios_s10_mic_init(void);
void
hakios_s10_mic_init(void)
{
	const struct hakios_board *b = hakios_board();
	uint32_t on = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("s10_mic", &on, sizeof(on)) || on == 0 || b == NULL || b->name == NULL ||
	    strcmp(b->name, "beyond1lte") != 0) {
		return;
	}
	/* (its own thread: the codec's SPI is by hand and there are waits, some hundred milliseconds in all) */
	if (kernel_thread_start(s10_mic_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_set_thread_name(thread, "s10-mic");
		thread_deallocate(thread);
	}
}
