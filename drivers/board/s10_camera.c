/*
 * The Galaxy S10's (beyond1lte) rear wide camera for Darwin: /dev/hakios-camera (include/board/camera.h), the node of
 * board/camera.c, whose frames components/camera/src/camera_device.c makes the iPhone 11's back camera of.
 *
 * Ported from the old iOS port (beyond2lte-ios-refactor, drivers/camera/B2LCamSensor.h, B2LCamStream.h, B2LCamFocus.h,
 * APSL-2.0, B1L-0521..0527), where this sensor's picture was shown in the Camera app's viewfinder on the phone. The
 * hardware side is those files', unchanged unless said. There the design of the stream followed
 * Scion-Project/hackios-xnu-kernel (hakios.exynos_camera.c, APSL-2.0; hakios.exynos_camera_rear.c and hakios.ak737x.c, MIT-0),
 * and every Exynos 9820 address and value is Samsung's, read as data (nothing copied) from LineageOS
 * android_kernel_samsung_exynos9820 @ 5d7843be: the device trees exynos9820-camera.dtsi, exynos9820-beyond1lte_camera.dtsi
 * and _common.dtsi, cal-if/exynos9820, fimc-is-device-module-2l4.c, fimc-is-cis-2l4.c, fimc-is-hw-csi-v5_2.c,
 * phy-exynos-mipi.c, fimc-is-actuator-ak737x.c. Which value is from which file is said in the old port's headers.
 *
 *   sensor     S5K2L4, 0x10 on gpc0-0/1 (by hand: s10_i2c.h), reset gpg2-6, MCLK CIS_CLK0 at 26 MHz on gpc1-4, its supplies
 *              on the S2MPB03 (0x56 on gpm6-0/gpm7-0) and one on the S2MPB02 (the flashlight's: s10_torch.c)
 *   stream     2016 x 1512 RAW10 at 30 a second, four D-PHY lanes at 1352 Mb/s -> CSIS0 -> its write DMA (VC0) -> a ring of
 *              four frames of 16-bit pixels. A frame's end is polled each millisecond (no interrupt), by the reader.
 *   ISPPRE     the power domain of CSIS0 and the DMA: used as the bootloader leaves it (on, its SysMMU not translating),
 *              or switched on. Its bus must run at the highest rate (CMU_TOP mux 0, divider 0): as found (mux 3, divider
 *              15) CSIS0 overflowed on every frame. Put back at the stop, which the old port did not do.
 *   ring       +36 MB of lowdma=, 23.3 MB (the display has 0-34 MB, the loudspeaker +64 MB, the microphone +80 MB, Wi-Fi
 *              +96 MB), mapped cached: each frame is read whole, and its lines are dropped before
 *   tables     Samsung's, in fw/camera-s5k2l4.s10 of the small image (components/camera/tools/s10_camtables.py makes it;
 *              never in the repository)
 *   lens       an AK7374, 0x0C on gpc0-6/7, 9 bits, 0 the furthest: asked for apart, NEVER TRIED ON A PHONE. With it the
 *              frames carry a position, and camera_device.c focuses by contrast.
 *
 * The first read starts everything (about a second: the tables go over a slow bus), the last close takes everything down
 * in the reverse order. A supply found on is left on; found on at another voltage, the sensor is not powered. A fault
 * answers EIO until the device is closed.
 *
 * Boot-args:
 *   s10_cam=N          0 (default) nothing read or written; 1 at the start, the sensor powered, its ID read, powered down;
 *                      2 /dev/hakios-camera. The loader's cam=5 goes with it: the loader then says that there is a camera
 *                      (board/camera.c itself does nothing here: this board has no "camera-sm7325").
 *   s10_cam_focus=1    the lens too (default 0: never addressed)
 *   cam_turn=0         the preview turned by VideoToolbox, not by the processor (default 1): what the sysctl
 *                      hw.camera_cpu_turn, which components/camera/src/camera_rotate.c reads for each picture, starts with
 *   cam_min_fps=N      in the dark, at least N frames a second (15 to 30): a shorter exposure, the rest by digital gain, so
 *                      more noise. Default 0: what iOS asks for (15). Also the sysctl hw.camera_min_fps, while it runs.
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
#include <sys/board/camera.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <vm/memory_types.h>
#include "kernel.h"
#include "board.h"
#include "cache.h"
#include "log.h"
#include "s10_i2c.h"
#include "s10_camera_calc.h"

extern const uint8_t *hakios_image_file(const char *dir, const char *name, uint64_t *size, int *disk_out);

static int32_t cpu_turn = 1;
SYSCTL_INT(_hw, OID_AUTO, camera_cpu_turn, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &cpu_turn, 0,
    "1: the camera's preview is turned by the processor, 0: by VideoToolbox");

static int32_t min_fps = 0;
SYSCTL_INT(_hw, OID_AUTO, camera_min_fps, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &min_fps, 0,
    "the fewest frames a second in the dark, 15 to 30 (more noise); 0: what iOS asks for");

static LCK_GRP_DECLARE(s10_cam_group, "s10-camera");
static LCK_MTX_DECLARE(cam_lock, &s10_cam_group);       /* the hardware: start, stop, a command */
static LCK_MTX_DECLARE(read_lock, &s10_cam_group);      /* one reader at a time; taken before cam_lock */

/* ---- the sensor's supplies, clock and bus ---------------------------------------------------------------- */

#define SENSOR          0x10
#define PB03            0x56
#define PB02            0x59

enum { ON_PB03, ON_PB02, RESET, MCLK };

struct step {
	uint8_t         kind;
	uint8_t         reg;            /* a supply's control register: bit 7 on, the voltage below */
	uint8_t         value;
	uint16_t        us;             /* to wait after it (fimc-is-device-module-2l4.c NORMAL ON) */
};
static const struct step power_on[] = {
	{ RESET, 0, 0, 0 },
	{ ON_PB03, 0x06, 0x9a, 1 },     /* LDO4 VDDD_RET 1.025 V */
	{ ON_PB03, 0x08, 0xa8, 0 },     /* LDO6 VDDA 2.8 V */
	{ ON_PB03, 0x07, 0x98, 1 },     /* LDO5 VDDA 2.4 V */
	{ ON_PB03, 0x03, 0x9c, 1 },     /* LDO1 VDDD 1.05 V */
	{ ON_PB02, 0x2b, 0xec, 1 },     /* LDO14 VDDAF_COMMON 3.3 V: the lens's */
	{ ON_PB03, 0x05, 0xac, 1 },     /* LDO3 VDDIO 1.8 V */
	{ ON_PB03, 0x04, 0xa0, 1000 },  /* LDO2 VDDQ 1.1 V */
	{ MCLK, 0, 1, 1500 },
	{ RESET, 0, 1, 3000 },
};
static const struct step power_off[] = {
	{ ON_PB02, 0x2b, 0, 10 }, { ON_PB03, 0x04, 0, 1 }, { ON_PB03, 0x03, 0, 10 }, { ON_PB03, 0x08, 0, 0 },
	{ ON_PB03, 0x07, 0, 0 }, { MCLK, 0, 0, 0 }, { RESET, 0, 0, 10 }, { ON_PB03, 0x06, 0, 100 }, { ON_PB03, 0x05, 0, 10 },
};
#define STEPS(a)        (sizeof(a) / sizeof((a)[0]))

static volatile uint8_t *peric0, *peric1, *cmu_top;
static struct s10_i2c pb03 = { .off = { 0xC0, 0xE0 }, .pin = { 0, 0 } };        /* gpm6-0, gpm7-0 */
static struct s10_i2c pb02 = { .off = { 0x40, 0x40 }, .pin = { 0, 1 } };        /* gpp6-0/1 */
static struct s10_i2c sensor = { .off = { 0x60, 0x60 }, .pin = { 0, 1 } };      /* gpc0-0/1 */
static struct s10_i2c lens = { .off = { 0x60, 0x60 }, .pin = { 6, 7 } };        /* gpc0-6/7 */
static uint8_t supply_found[2][0x30];
static bool supply_mine[2][0x30];       /* switched on here: to be switched off here */
static uint32_t mclk_found[4];
static bool mclk_mine, sensor_up;

static void
wait_us(uint32_t us)
{
	if (us >= 1000) {
		sleep_ms((us + 999) / 1000);
	} else if (us != 0) {
		spin_us(us);
	}
}

static int
supply_io(unsigned chip, uint8_t reg, const uint8_t *value, uint8_t *out)
{
	int e;

	if (chip == ON_PB02) {
		lck_mtx_lock(&hakios_s10_pb02_lock);
	}
	e = value != NULL ? s10_i2c_put_checked(chip == ON_PB02 ? &pb02 : &pb03, chip == ON_PB02 ? PB02 : PB03, reg, *value, out) :
	    s10_i2c_transfer(chip == ON_PB02 ? &pb02 : &pb03, chip == ON_PB02 ? PB02 : PB03, &reg, 1, out, 1);
	if (chip == ON_PB02) {
		lck_mtx_unlock(&hakios_s10_pb02_lock);
	}
	return e;
}

static bool
supply_put(unsigned chip, uint8_t reg, uint8_t value)
{
	uint8_t back = 0;
	int e = supply_io(chip, reg, &value, &back);

	if (e == S10_I2C_OK && back == value) {
		return true;
	}
	hakios_say("s10_camera: %s register %02x: %02x written, %02x read (%s)\n", chip == ON_PB02 ? "S2MPB02" : "S2MPB03", reg, value,
	    back, s10_i2c_error(e));
	return false;
}

static bool
supply(const struct step *s, bool on)
{
	uint8_t *found = &supply_found[s->kind][s->reg], now = 0;

	if (!on) {
		if (supply_mine[s->kind][s->reg]) {
			if (!supply_put(s->kind, s->reg, *found)) {
				return false;
			}
			supply_mine[s->kind][s->reg] = false;
		}
		return true;
	}
	int e = supply_io(s->kind, s->reg, NULL, &now);

	/* the voltage's bits: 6:0 in the S2MPB02, 5:0 in the S2MPB03 */
	if (e != S10_I2C_OK || ((now & 0x80) != 0 && ((now ^ s->value) & (s->kind == ON_PB02 ? 0x7f : 0x3f)) != 0)) {
		hakios_say("s10_camera: supply %02x of the %s: %s, %02x where %02x is wanted: not powered\n", s->reg,
		    s->kind == ON_PB02 ? "S2MPB02" : "S2MPB03", s10_i2c_error(e), now, s->value);
		return false;
	}
	if ((now & 0x80) != 0) {
		return true;                    /* another's: left on */
	}
	*found = now;
	supply_mine[s->kind][s->reg] = true;
	if (!supply_put(s->kind, s->reg, s->value)) {
		return false;
	}
	spin_us(180);                           /* an LDO's start */
	return true;
}

static void
pin_out(volatile uint8_t *bank, uint32_t offset, unsigned pin, unsigned function, unsigned high)
{
	s10_wr(bank, offset + 4, (s10_rd(bank, offset + 4) & ~(1u << pin)) | high << pin);
	s10_wr(bank, offset, (s10_rd(bank, offset) & ~(0xfu << (4 * pin))) | function << (4 * pin));
}

/* CIS_CLK0: OSCCLK (26 MHz) undivided, its gate held on, its Q-channel asked for the clock */
static void
mclk(bool on)
{
	static const uint32_t regs[4] = { 0x1010, 0x180C, 0x3008, 0x2028 };      /* mux, divider, Q-channel, gate */

	if (on) {
		for (unsigned i = 0; i < 4; i++) {
			mclk_found[i] = s10_rd(cmu_top, regs[i]);
		}
		mclk_mine = true;
		pin_out(peric1, 0x80, 4, 2, 0);                         /* gpc1-4 */
		s10_wr(cmu_top, regs[0], mclk_found[0] & ~1u);
		s10_wr(cmu_top, regs[1], mclk_found[1] & ~0x1fu);
		s10_wr(cmu_top, regs[2], mclk_found[2] | 3u);
		s10_wr(cmu_top, regs[3], mclk_found[3] | 1u << 20 | 1u << 21);
	} else if (mclk_mine) {
		for (unsigned i = 4; i-- > 0;) {
			s10_wr(cmu_top, regs[i], mclk_found[i]);
		}
		pin_out(peric1, 0x80, 4, 1, 0);
		mclk_mine = false;
	}
}

static bool
power(const struct step *s, bool on)
{
	bool ok = true;

	switch (s->kind) {
	case RESET:
		pin_out(peric0, 0xC0, 6, 1, s->value);                  /* gpg2-6 */
		break;
	case MCLK:
		mclk(on);
		break;
	default:
		ok = supply(s, on);
		break;
	}
	wait_us(s->us);
	return ok;
}

static bool
sensor_read(uint16_t reg, uint8_t *in, unsigned count)
{
	uint8_t out[2] = { (uint8_t)(reg >> 8), (uint8_t)reg };

	return s10_i2c_transfer(&sensor, SENSOR, out, 2, in, count) == S10_I2C_OK;
}

static bool
sensor_write(uint16_t reg, uint16_t value, unsigned bytes)
{
	uint8_t out[4] = { (uint8_t)(reg >> 8), (uint8_t)reg, (uint8_t)(bytes == 2 ? value >> 8 : value), (uint8_t)value };

	return s10_i2c_transfer(&sensor, SENSOR, out, 2 + bytes, NULL, 0) == S10_I2C_OK;
}

static uint8_t
sensor_frames(void)
{
	uint8_t n = 0xff;                       /* (what it says when it does not stream) */

	(void)sensor_read(0x0005, &n, 1);
	return n;
}

static void
sensor_power_down(void)
{
	bool clean = true;

	if (!sensor_up) {
		return;
	}
	for (unsigned i = 0; i < STEPS(power_off); i++) {
		clean = power(&power_off[i], false) && clean;
	}
	/* power_off[] ends 10 us after VDDIO / 100 us after VDDD_RET: wait for the LDO rails to discharge before an
	 * immediate reopen (e.g. cameracaptured probing Back then Front < 1 ms apart) so the sensor gets a clean POR */
	sleep_ms(25);
	sensor_up = false;
	hakios_say("s10_camera: the sensor is powered down%s\n", clean ? "" : ", A SUPPLY MAY BE LEFT ON");
}

/* powered as Samsung powers it, and its ID read; left powered only when it is the S5K2L4 */
static bool
sensor_power_up(void)
{
	uint8_t id[2] = { 0, 0 };
	bool ok = true;

	sensor_up = true;
	for (unsigned i = 0; ok && i < STEPS(power_on); i++) {
		ok = power(&power_on[i], true);
	}
	if (ok && !sensor_read(0x0000, id, 2)) {
		sleep_ms(20);
		ok = sensor_read(0x0000, id, 2);
	}
	ok = ok && id[0] == 0x20 && id[1] == 0xc4;                      /* (read on the phone, B1L-0521) */
	hakios_say("s10_camera: sensor ID %02x%02x (%s)\n", id[0], id[1], ok ? "the S5K2L4" : "NOT the S5K2L4's 20c4");
	if (!ok) {
		sensor_power_down();
	}
	return ok;
}

/* a table as Samsung's sensor_cis_set_registers() sends it; cam_tables() has checked it */
static bool
sensor_table(const struct cam_table *t)
{
	sleep_ms(3);
	for (uint32_t i = 0; i < t->count; i++) {
		const uint32_t *e = t->entries + i * 3;
		bool ok = true;

		if (e[0] == CAM_DELAY) {
			wait_us(e[1]);
		} else if (e[0] == CAM_BURST) {
			bool begun = s10_i2c_begin(&sensor);

			ok = begun && s10_i2c_start(&sensor) && s10_i2c_put(&sensor, SENSOR << 1) && s10_i2c_put(&sensor, (uint8_t)(e[1] >> 8)) &&
			    s10_i2c_put(&sensor, (uint8_t)e[1]);
			for (; i + 1 < t->count && t->entries[(i + 1) * 3] == CAM_BURST_DATA; i++) {
				uint32_t v = t->entries[(i + 1) * 3 + 1];

				ok = ok && s10_i2c_put(&sensor, (uint8_t)(v >> 8)) && s10_i2c_put(&sensor, (uint8_t)v);
			}
			ok = begun && s10_i2c_end(&sensor, ok) == S10_I2C_OK;
		} else {
			ok = sensor_write((uint16_t)e[0], (uint16_t)e[1], e[2]);
		}
		if (!ok) {
			hakios_say("s10_camera: the sensor took no more of its table at entry %u of %u\n", i, t->count);
			return false;
		}
	}
	return true;
}

/* ---- the lens (s10_cam_focus=1) ---------------------------------------------------------------------------- */

#define LENS            0x0C
#define LENS_PRODUCT    0xF3            /* 0x0E: an AK7374 */
#define LENS_MODE       0x02            /* 0x00 active, 0x20 asleep */
#define LENS_FIRST      120u            /* the device tree's vendor_first_pos, of 511 */
#define LENS_STEP       24u             /* the walk back to rest: never thrown */
#define LENS_ROM        0x50            /* the module's EEPROM, on the lens's bus: the device tree's rear_eeprom@50 */
#define LENS_ROM_PAN    0x7424          /* rom_af_cal_pan_addr; 4 further is d50's, 12 further macro's */

static uint32_t focus_asked;            /* boot-arg s10_cam_focus */
static bool lens_up;
static uint32_t lens_at;

static bool
lens_put(uint8_t reg, uint8_t value)
{
	uint8_t out[2] = { reg, value };

	return s10_i2c_transfer(&lens, LENS, out, 2, NULL, 0) == S10_I2C_OK;
}

static bool
lens_move(uint32_t to)
{
	if (!lens_put(0x00, (uint8_t)(to >> 1)) || !lens_put(0x01, (uint8_t)((to & 1) << 7))) {
		return false;
	}
	lens_at = to;
	return true;
}

static void
lens_start(void)
{
	uint8_t reg = LENS_PRODUCT, id = 0;
	const uint8_t pan[2] = { LENS_ROM_PAN >> 8, LENS_ROM_PAN & 0xff };
	uint32_t cal[4] = { 0 };
	int e;

	if (focus_asked == 0) {
		return;
	}
	e = s10_i2c_transfer(&lens, LENS, &reg, 1, &id, 1);
	if (e == S10_I2C_OK && id == 0x0E && lens_put(LENS_MODE, 0x20) && lens_move(LENS_FIRST)) {
		sleep_ms(2);
		lens_up = lens_put(LENS_MODE, 0x00);
	}
	hakios_say("s10_camera: the lens: %s, product %02x (an AK7374 is 0e): %s\n", s10_i2c_error(e), id,
	    lens_up ? "active" : "no focus");
	/* (said only: whether they count 511 or 1023 to the travel is not in Samsung's sources) */
	e = s10_i2c_transfer(&lens, LENS_ROM, pan, 2, (uint8_t *)cal, sizeof(cal));
	hakios_say("s10_camera: the lens as calibrated: far %u, 50 cm %u, near %u (%s)\n", cal[0], cal[1], cal[3], s10_i2c_error(e));
}

/* before its supply goes: walked to 0, then asleep */
static void
lens_stop(void)
{
	if (!lens_up) {
		return;
	}
	while (lens_at > 0 && lens_move(lens_at > LENS_STEP ? lens_at - LENS_STEP : 0)) {
		sleep_ms(3);
	}
	hakios_say("s10_camera: the lens at %u, %s\n", lens_at, lens_put(LENS_MODE, 0x20) ? "asleep" : "NOT put to sleep");
	lens_up = false;
}

/* ---- CSIS0, its PHY and its write DMA ------------------------------------------------------------------------ */

#define WIDTH           2016u
#define HEIGHT          1512u
#define LINE_BYTES      (WIDTH * 2)     /* the DMA's: a pixel in 16 bits, the low ten */
#define FRAME_BYTES     (LINE_BYTES * HEIGHT)
#define SLOTS           4u
#define RING_BYTES      (FRAME_BYTES * SLOTS)
#define RING_OFFSET     (36ull << 20)
#define LINE_NS         1318u           /* line_length_pck 1424 at 1.080444 GHz */
#define UNWRITTEN       0xA5A5A5A5A5A5A5A5ull

#define PMU_ISPPRE      0x2500          /* +4: its state; bit 0 */
#define PMU_DPU_STATE   0x1e04          /* ISPPRE's parent */
#define PMU_PHY_ISO     0x70C
#define TOP_MUX         0x1094          /* CMU_TOP: ISPPRE's bus */
#define TOP_DIV         0x1884
#define TOP_GATE        0x20a0
#define CMU_BUS_USER    0x100           /* CMU_ISPPRE: bit 4 the bus clock, bit 7 busy */
#define SYSREG_DMA0_IN  0x40C
#define SYSREG_PHY_RST  0x500

#define CSIS_CTRL       0x04
#define CSIS_MASK0      0x10
#define CSIS_SOURCE0    0x14
#define CSIS_MASK1      0x18
#define CSIS_SOURCE1    0x1C
#define CSIS_CONFIG(n)  (0x40u + 0x10u * (n))
#define CSIS_SIZE(n)    (0x44u + 0x10u * (n))
#define CSIS_COUNT      0x100
#define CSIS_DEBUG      0x500
#define CSIS_PHY_STATE  0x700
#define CSIS_PHY_CTRL   0x704

#define DMA_CTRL        0x00
#define DMA_FORMAT      0x04
#define DMA_ADDRESS(n)  (0x10u + 4u * (n))
#define DMA_ACTIVE      0x90            /* bit 0 active, 6:2 the frame pointer */
#define DMA_SIZE        0xA4
#define DMA_SEQUENCE    0xB0
#define DMA_DATA        0x400           /* (from here on: its common registers) */
#define DMA_MASK        0x404
#define DMA_SOURCE      0x408
#define DMA_COMMON      0x414
#define DMA_ERROR       0x418
#define DMA_OTF         0x41C
#define FRAME_START     (1u << 4)
#define FRAME_END       (1u << 8)
#define FRAME_ERROR     (1u << 12)
#define ABORT_DONE      (1u << 16)

static volatile uint8_t *pmu, *cmu, *sysreg, *csis, *phy, *dma, *dma_top, *mmu;
static uint8_t *ring;
static uint32_t ring_pa;
static struct cam_table tables[CAM_TABLES];
static bool running, faulty, domain_mine, clocks_mine, iso_mine;
static uint32_t top_found[3], cmu_found[4], dma_top_found[4], dma_in_found;
static const uint32_t qchannels[3] = { 0x304c, 0x305c, 0x3064 };                /* CSIS0, CSISX4_PDP_DMA, PDP_TOP_DMA */
static const uint32_t dma_top_regs[4] = { 0x0, 0x8, 0xC, 0x10 };
static uint32_t slot_offset, slots_written, slots_checked;
static uint64_t sequence;
/* the exposure the sensor was last given, the one the frames had before it, and until when they still have that */
static uint32_t lines_now, gain_now, frame_now, lines_before, gain_before, frame_before;
static uint64_t exposure_from;

static void
bits(volatile uint8_t *base, uint32_t offset, unsigned at, unsigned count, uint32_t value)
{
	uint32_t mask = ((1u << count) - 1) << at;

	s10_wr(base, offset, (s10_rd(base, offset) & ~mask) | (value << at & mask));
}

static bool
wait_bits(volatile uint8_t *base, uint32_t offset, uint32_t mask, uint32_t want, uint32_t us)
{
	for (uint32_t t = 0; t <= us; t += 10) {
		if ((s10_rd(base, offset) & mask) == want) {
			return true;
		}
		spin_us(10);
	}
	return false;
}

/* EL3's save (0) and restore (1) of what the power domain's firewall forgets (need_smc 0x17010204) */
static uint64_t
domain_smc(uint64_t restore)
{
	register uint64_t x0 __asm__("x0") = 0x82000410u, x1 __asm__("x1") = restore, x2 __asm__("x2") = 0x17010204u;
	register uint64_t x3 __asm__("x3") = 0;

	__asm__ volatile ("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) : : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
	    "x12", "x13", "x14", "x15", "x16", "x17", "memory");
	return x0;
}

static void
show(const char *when)
{
	hakios_say("s10_camera: %s: CSIS0 control %x sources %x %x frames %x PHY %x; DMA control %x active %x source %x error %x\n", when,
	    s10_rd(csis, CSIS_CTRL), s10_rd(csis, CSIS_SOURCE0), s10_rd(csis, CSIS_SOURCE1), s10_rd(csis, CSIS_COUNT),
	    s10_rd(csis, CSIS_PHY_STATE), s10_rd(dma, DMA_CTRL), s10_rd(dma, DMA_ACTIVE), s10_rd(dma, DMA_SOURCE), s10_rd(dma, DMA_ERROR));
}

/* the PHY for four D-PHY lanes at 1352 Mb/s: phy-exynos-mipi.c __set_phy_cfg_0502_0002_dphy, type 0xDC, settle 67 */
static void
phy_config(void)
{
	volatile uint8_t *r = phy + 0xB00;

	s10_wr(r, 0x00, 0x1); s10_wr(r, 0x04, 0x1450); s10_wr(r, 0x08, 0x4); s10_wr(r, 0x0c, 0x9000);
	s10_wr(r, 0x10, 0x5);                   /* (its bits 9:8, a divider, are 0 at this rate) */
	s10_wr(r, 0x14, 0x600); s10_wr(r, 0x30, 0x301);
	for (uint32_t lane = 0; lane < 4; lane++) {
		volatile uint8_t *l = r + 0x100 + lane * 0x100;

		s10_wr(l, 0x00, 0x1); s10_wr(l, 0x04, 0x1450); s10_wr(l, 0x08, 0x4); s10_wr(l, 0x0c, 0x9000);
		s10_wr(l, 0x10, 0x5); s10_wr(l, 0x14, 0x600);
		if (lane < 3) {
			s10_wr(l, 0x24, 0x40);
		}
		bits(l, 0x30, 0, 9, 1u << 8 | 67);
		s10_wr(l, 0x34, 0x3);
		bits(l, 0x40, 0, 1, 0);
		s10_wr(l, 0x50, 0x81a);
	}
}

static bool
exposure(uint32_t lines, uint32_t gain, uint32_t frame)
{
	bool ok;

	cam_exposure_limits(&lines, &gain, &frame);
	if (now_us() >= exposure_from) {
		lines_before = lines_now;
		gain_before = gain_now;
		frame_before = frame_now;
	}
	ok = sensor_write(0x0104, 1, 1) && sensor_write(0x0340, (uint16_t)frame, 2) && sensor_write(0x0202, (uint16_t)lines, 2) &&
	    sensor_write(0x0204, (uint16_t)gain, 2);
	ok = sensor_write(0x0104, 0, 1) && ok;          /* (the hold let go whatever happened) */
	if (ok) {
		lines_now = lines;
		gain_now = gain;
		frame_now = frame;
		/*
		 * The frame being read out ends, the next one was exposed before this, and the reader may be a frame late: said
		 * at once, as it was, the exposure's control answered to frames that did not have it yet, and overshot.
		 */
		exposure_from = running ? now_us() + 2ull * (frame_before + frame) * LINE_NS / 1000 : 0;
	}
	return ok;
}

/* everything switched on here off again, in the reverse order (cam_lock) */
static void
stream_stop(const char *why)
{
	if (!sensor_up) {
		return;
	}
	hakios_say("s10_camera: stop (%s), %llu frames given\n", why, sequence);
	if (running) {
		(void)sensor_write(0x0100, 0, 1);
		for (unsigned i = 0; i < 150 && sensor_frames() != 0xff; i++) {
			sleep_ms(2);
		}
		s10_wr(dma, DMA_SOURCE, ABORT_DONE);            /* the frame in flight dropped */
		bits(dma, DMA_COMMON, 0, 1, 1);
		(void)wait_bits(dma, DMA_SOURCE, ABORT_DONE, ABORT_DONE, 10000);
		bits(dma, DMA_COMMON, 0, 1, 0);
		bits(dma, DMA_CTRL, 0, 2, 0);
		bits(csis, CSIS_PHY_CTRL, 0, 5, 0);
		bits(csis, CSIS_CTRL, 0, 1, 0);
		bits(csis, CSIS_CTRL, 20, 1, 1);
		bits(csis, CSIS_CTRL, 1, 1, 1);
		(void)wait_bits(csis, CSIS_CTRL, 2, 0, 100);
		s10_wr(csis, CSIS_MASK0, 0);
		s10_wr(csis, CSIS_MASK1, 0);
		s10_wr(dma, DMA_MASK, 0);
		if ((s10_rd(dma, DMA_ACTIVE) & 1) != 0) {
			hakios_say("s10_camera: THE DMA IS STILL ACTIVE\n");
		}
		for (unsigned i = 0; i < 4; i++) {
			s10_wr(dma_top, dma_top_regs[i], dma_top_found[i]);
		}
		s10_wr(sysreg, SYSREG_DMA0_IN, dma_in_found);
		running = false;
	}
	if (iso_mine) {
		bits(sysreg, SYSREG_PHY_RST, 0, 1, 0);
		bits(pmu, PMU_PHY_ISO, 0, 1, 0);
		iso_mine = false;
	}
	if (clocks_mine) {
		for (unsigned i = 3; i-- > 0;) {
			s10_wr(cmu, qchannels[i], cmu_found[1 + i]);
		}
		s10_wr(cmu, CMU_BUS_USER, cmu_found[0]);
		s10_wr(cmu_top, TOP_DIV, top_found[1]);         /* (the divider first: never faster than found) */
		s10_wr(cmu_top, TOP_MUX, top_found[0]);
		s10_wr(cmu_top, TOP_GATE, top_found[2]);
		clocks_mine = false;
	}
	if (domain_mine) {
		(void)domain_smc(0);
		bits(pmu, PMU_ISPPRE, 0, 1, 0);
		if (!wait_bits(pmu, PMU_ISPPRE + 4, 1, 0, 10000)) {
			hakios_say("s10_camera: ISPPRE stays on\n");
		}
		domain_mine = false;
	}
	lens_stop();
	sensor_power_down();
}

static bool
domain_up(void)
{
	if ((s10_rd(pmu, PMU_DPU_STATE) & 1) == 0) {
		hakios_say("s10_camera: pd-dpu, ISPPRE's parent, is off\n");
		return false;
	}
	if ((s10_rd(pmu, PMU_ISPPRE + 4) & 1) == 0) {
		domain_mine = true;
		bits(pmu, PMU_ISPPRE, 0, 1, 1);
		if (!wait_bits(pmu, PMU_ISPPRE + 4, 1, 1, 10000)) {
			hakios_say("s10_camera: ISPPRE does not come on\n");
			return false;
		}
		(void)domain_smc(1);
	}
	top_found[0] = s10_rd(cmu_top, TOP_MUX);
	top_found[1] = s10_rd(cmu_top, TOP_DIV);
	top_found[2] = s10_rd(cmu_top, TOP_GATE);
	cmu_found[0] = s10_rd(cmu, CMU_BUS_USER);
	for (unsigned i = 0; i < 3; i++) {
		cmu_found[1 + i] = s10_rd(cmu, qchannels[i]);
	}
	clocks_mine = true;
	s10_wr(cmu_top, TOP_GATE, top_found[2] | 1u << 20 | 1u << 21);
	s10_wr(cmu_top, TOP_MUX, top_found[0] & ~3u);
	s10_wr(cmu_top, TOP_DIV, top_found[1] & ~0xfu);
	s10_wr(cmu, CMU_BUS_USER, cmu_found[0] | 1u << 4);
	(void)wait_bits(cmu, CMU_BUS_USER, 1u << 7, 0, 1000);
	for (unsigned i = 0; i < 3; i++) {
		s10_wr(cmu, qchannels[i], cmu_found[1 + i] | 2);
	}
	hakios_say("s10_camera: ISPPRE %s, its bus mux %x divider %x -> %x %x; SysMMU control %x\n", domain_mine ? "switched on" : "found on",
	    top_found[0], top_found[1], s10_rd(cmu_top, TOP_MUX), s10_rd(cmu_top, TOP_DIV), s10_rd(mmu, 0));
	if ((s10_rd(mmu, 0) & 1) != 0) {
		hakios_say("s10_camera: ISPPRE's SysMMU translates: the DMA's addresses would be another's\n");
		return false;
	}
	return true;
}

/* the first read's: false, and all that was begun taken down by the caller (cam_lock) */
static bool
stream_start(void)
{
	uint8_t count = 0xff;

	if (!sensor_power_up()) {
		return false;
	}
	for (unsigned t = 0; t < CAM_TABLES; t++) {
		/* (before the mode: the retention cancelled, fimc-is-cis-2l4.c mode_change) */
		if ((t == 2 && !(sensor_write(0x602A, 0x1090, 2) && sensor_write(0x6F12, 0, 2) && sensor_write(0x6F12, 0, 2))) ||
		    !sensor_table(&tables[t])) {
			return false;
		}
	}
	/* (as it was left the last time: the first pictures are not dark while the exposure is looked for) */
	if (!(lines_now != 0 ? exposure(lines_now, gain_now, frame_now) : exposure(CAM_FRAME_LINES - CAM_MARGIN, CAM_GAIN_UNITY, 0))) {
		return false;
	}
	lens_start();
	memset(ring, 0xA5, RING_BYTES);                         /* so that a slot the DMA wrote shows (slots_new()) */
	hakios_cache_flush((uintptr_t)ring, (uintptr_t)ring + RING_BYTES);
	if (!domain_up()) {
		return false;
	}
	if ((s10_rd(pmu, PMU_PHY_ISO) & 1) == 0) {
		iso_mine = true;
		bits(pmu, PMU_PHY_ISO, 0, 1, 1);
	}
	bits(sysreg, SYSREG_PHY_RST, 0, 1, 0);
	bits(sysreg, SYSREG_PHY_RST, 0, 1, 1);

	/* CSIS0: reset, then four lanes, a DMA channel for each virtual one, VC0 the picture, VC1 the phase detection's lines */
	bits(csis, CSIS_CTRL, 1, 1, 1);
	if (!wait_bits(csis, CSIS_CTRL, 2, 0, 100)) {
		hakios_say("s10_camera: CSIS0's reset does not end\n");
		return false;
	}
	dma_in_found = s10_rd(sysreg, SYSREG_DMA0_IN);
	for (unsigned i = 0; i < 4; i++) {
		dma_top_found[i] = s10_rd(dma_top, dma_top_regs[i]);
	}
	running = true;                                         /* (from here on the stop resets the link again) */
	s10_wr(csis, CSIS_MASK0, 0x011FFF1F);
	s10_wr(csis, CSIS_MASK1, 0x0000FFF0);
	s10_wr(csis, CSIS_SOURCE0, s10_rd(csis, CSIS_SOURCE0));
	s10_wr(csis, CSIS_SOURCE1, s10_rd(csis, CSIS_SOURCE1));
	phy_config();
	bits(csis, CSIS_CTRL, 8, 2, 3);
	bits(csis, CSIS_PHY_CTRL, 1, 4, 0xF);
	bits(csis, CSIS_CTRL, 10, 2, 2);
	s10_wr(csis, CSIS_DEBUG, 1);
	static const struct { uint32_t type, pixels, size; } channels[4] = {
		{ 0x2B, 1, HEIGHT << 16 | WIDTH }, { 0x2B, 2, 378u << 16 | WIDTH }, { 0x3F, 1, 0 }, { 0x3F, 1, 0 },
	};
	for (uint32_t c = 0; c < 4; c++) {
		s10_wr(csis, CSIS_CONFIG(c), (s10_rd(csis, CSIS_CONFIG(c)) & ~0x3fffu) | channels[c].pixels << 12 | channels[c].type << 2 | c);
		s10_wr(csis, CSIS_SIZE(c), channels[c].size);
	}

	/* VC0's DMA: RAW10 as 16-bit pixels, the ring's four frames in turn */
	bits(dma, DMA_FORMAT, 0, 7, 0);
	bits(dma, DMA_SIZE, 0, 14, WIDTH);
	s10_wr(dma, DMA_SEQUENCE, 0);
	for (uint32_t i = 0; i < SLOTS; i++) {
		bits(dma, DMA_CTRL, 2 + i, 1, 0);
		s10_wr(dma, DMA_ADDRESS(i), ring_pa + i * FRAME_BYTES);
		s10_wr(dma, DMA_SEQUENCE, s10_rd(dma, DMA_SEQUENCE) | 1u << i);
	}
	bits(dma, DMA_OTF, 0, 2, 0);
	bits(dma, DMA_DATA, 0, 1, 0);
	s10_wr(dma, DMA_MASK, 0x00F11F00);
	s10_wr(dma, DMA_SOURCE, s10_rd(dma, DMA_SOURCE));
	s10_wr(sysreg, SYSREG_DMA0_IN, 0);                      /* DMA0's input: CSIS0 itself */
	s10_wr(dma_top, 0x0, (dma_top_found[0] & ~0xfu) | 1u << 2 | 2u);
	s10_wr(dma_top, 0x8, dma_top_found[1] | 1u << 1);
	s10_wr(dma_top, 0xC, (dma_top_found[2] & ~0x0fff0fffu) | 0x480u << 16 | 0x480u);
	s10_wr(dma_top, 0x10, dma_top_found[3] & ~0x1fu);
	slot_offset = slots_written = slots_checked = 0;
	sequence = 0;

	bits(dma, DMA_CTRL, 0, 2, 3);
	bits(csis, CSIS_CTRL, 16, 4, 0xF);
	bits(csis, CSIS_CTRL, 21, 1, 0);
	bits(csis, CSIS_PHY_CTRL, 0, 1, 1);
	bits(csis, CSIS_CTRL, 20, 1, 0);
	bits(csis, CSIS_CTRL, 0, 1, 1);
	if (!sensor_write(0x0104, 1, 1) || !sensor_write(0x0100, 0x0103, 2) || !sensor_write(0x0104, 0, 1)) {
		hakios_say("s10_camera: the sensor does not take its start\n");
		return false;
	}
	for (unsigned i = 0; i < 150 && (count = sensor_frames()) == 0xff; i++) {
		sleep_ms(2);
	}
	hakios_say("s10_camera: started, the sensor's frame count %02x%s\n", count, count == 0xff ? ": IT DOES NOT STREAM" : "");
	show("started");
	return count != 0xff;
}

/* the slots no longer as filled at the start, a bit each */
static uint32_t
slots_new(void)
{
	uint32_t mask = 0;

	for (uint32_t i = 0; i < SLOTS; i++) {
		uintptr_t end = (uintptr_t)ring + (i + 1) * (uintptr_t)FRAME_BYTES;

		hakios_cache_flush(end - 64, end);
		mask |= (*(volatile uint64_t *)(end - 8) != UNWRITTEN ? 1u : 0u) << i;
	}
	return mask;
}

/*
 * The slot of the next frame's end, or -1 after a second. The DMA's frame pointer says which; its first four frames are
 * checked against the ring's fill, which corrects a pointer that counts from elsewhere.
 */
static int
frame_wait(void)
{
	uint64_t until = now_us() + 1000000;

	do {
		uint32_t source = s10_rd(dma, DMA_SOURCE);

		if ((source & FRAME_ERROR) != 0) {
			s10_wr(dma, DMA_SOURCE, FRAME_ERROR);
		}
		if ((source & (FRAME_START | FRAME_END)) == FRAME_START) {
			s10_wr(dma, DMA_SOURCE, FRAME_START);
			source = s10_rd(dma, DMA_SOURCE);
		}
		if ((source & FRAME_END) != 0) {
			uint32_t pointer = s10_rd(dma, DMA_ACTIVE) >> 2 & 0x1f, slot;

			source = s10_rd(dma, DMA_SOURCE);
			if ((source & FRAME_START) != 0) {
				pointer = (pointer + 31) & 0x1f;        /* the next one has begun: the one before */
			}
			s10_wr(dma, DMA_SOURCE, FRAME_END | (source & FRAME_START));
			slot = (pointer + slot_offset) % SLOTS;
			if (slots_checked < SLOTS) {
				uint32_t fresh = slots_new() & ~slots_written;

				slots_written |= fresh;
				slots_checked++;
				if (fresh != 0 && (fresh & (fresh - 1)) == 0) {
					uint32_t truth = (uint32_t)__builtin_ctz(fresh);

					slot_offset = (slot_offset + truth + SLOTS - slot) % SLOTS;
					slot = truth;
				}
				hakios_say("s10_camera: frame end %u: pointer %u, slot %u (new %x, offset %u)\n", slots_checked, pointer, slot, fresh,
				    slot_offset);
			}
			return (int)slot;
		}
		sleep_ms(1);
	} while (now_us() < until);
	return -1;
}

/* ---- /dev/hakios-camera ---------------------------------------------------------------------------------------- */

static int
s10_camera_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	return 0;
}

/* (the last close) */
static int
s10_camera_close(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	lck_mtx_lock(&read_lock);
	lck_mtx_lock(&cam_lock);
	stream_stop("closed");
	faulty = false;
	lck_mtx_unlock(&cam_lock);
	lck_mtx_unlock(&read_lock);
	return 0;
}

static int
s10_camera_read_locked(struct uio *uio)
{
	struct hakios_camera_frame f;
	const uint8_t *from;
	int slot, error;

	if (uio_resid(uio) < (user_ssize_t)sizeof(f)) {
		return EINVAL;
	}
	if (faulty) {
		return EIO;
	}
	lck_mtx_lock(&cam_lock);
	if (!running && !stream_start()) {
		stream_stop("retrying start");
		if (!stream_start()) {
			stream_stop("it did not start");
			faulty = true;
		}
	}
	lck_mtx_unlock(&cam_lock);
	if (faulty) {
		return EIO;
	}
	if ((slot = frame_wait()) < 0) {
		lck_mtx_lock(&cam_lock);
		show("no frame in a second");
		stream_stop("no frames");
		faulty = true;
		lck_mtx_unlock(&cam_lock);
		return EIO;
	}
	bzero(&f, sizeof(f));
	memcpy(f.magic, HAKIOS_CAMERA_MAGIC, 8);
	f.header_bytes = sizeof(f);
	f.width = WIDTH;
	f.height = HEIGHT;
	f.stride = LINE_BYTES;
	f.format = 2;
	f.bayer = 1;
	f.black = 64;                                           /* (assumed: no source of Samsung's gives it) */
	f.sequence = ++sequence;
	f.time = mach_absolute_time();
	lck_mtx_lock(&cam_lock);
	bool given = now_us() >= exposure_from;

	f.exposure_lines = given ? lines_now : lines_before;
	f.gain = given ? gain_now : gain_before;
	f.frame_lines = given ? frame_now : frame_before;
	lck_mtx_unlock(&cam_lock);
	f.line_ns = LINE_NS;
	f.gain_unity = CAM_GAIN_UNITY;
	f.gain_max = CAM_GAIN_MAX;
	f.frame_lines_min = CAM_FRAME_LINES;
	f.frame_lines_max = 0xffff;
	f.margin = CAM_MARGIN;
	f.focus = lens_up ? lens_at * 2 : HAKIOS_CAMERA_NO_FOCUS;
	strlcpy(f.chip, "S5K2L4", sizeof(f.chip));
	f.darwin_front = HAKIOS_CAMERA_NONE;                    /* (f.sensor and f.darwin_back are 0: the one there is) */
	if ((error = uiomove((caddr_t)&f, sizeof(f), uio)) != 0 || uio_resid(uio) == 0) {
		return error;
	}
	from = ring + (uint32_t)slot * FRAME_BYTES;
	hakios_cache_flush((uintptr_t)from, (uintptr_t)from + FRAME_BYTES);
	uint64_t flushed = mach_absolute_time();
	/* (as the DMA wrote it: packed into RAW10 here, a frame took some 21 ms of one core before its reader had it) */
	// shortcut: no check that the DMA came round to this slot during the copy (three frames, 100 ms), add one if a picture tears.
	error = uiomove(__DECONST(caddr_t, from), (int)MIN((user_ssize_t)FRAME_BYTES, uio_resid(uio)), uio);
	if (f.sequence == 1 || f.sequence % 300 == 0) {
		uint64_t ns, flush_ns;

		absolutetime_to_nanoseconds(mach_absolute_time() - f.time, &ns);
		absolutetime_to_nanoseconds(flushed - f.time, &flush_ns);
		hakios_say("s10_camera: frame %llu given in %llu us (%llu to flush it), exposure %u lines, gain %u/32\n", f.sequence, ns / 1000,
		    flush_ns / 1000, lines_now, gain_now);
	}
	return error;
}

static int
s10_camera_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	int error;

	lck_mtx_lock(&read_lock);
	error = s10_camera_read_locked(uio);
	lck_mtx_unlock(&read_lock);
	return error;
}

static int
s10_camera_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	struct hakios_camera_command c;
	int error;

	if (uio_resid(uio) < (user_ssize_t)sizeof(c)) {
		return EINVAL;
	}
	if ((error = uiomove((caddr_t)&c, sizeof(c), uio)) != 0) {
		return error;
	}
	if (c.command == HAKIOS_CAMERA_SENSOR) {
		return c.a == 0 ? 0 : EINVAL;
	}
	if (c.command != HAKIOS_CAMERA_EXPOSURE && c.command != HAKIOS_CAMERA_FOCUS) {
		return EINVAL;
	}
	lck_mtx_lock(&cam_lock);
	if (running && c.command == HAKIOS_CAMERA_EXPOSURE) {
		error = exposure(c.a, c.b, c.c) ? 0 : EIO;
	} else if (running && lens_up && c.a <= 1023) {
		error = lens_move(c.a / 2) ? 0 : EIO;
	}
	lck_mtx_unlock(&cam_lock);
	return error;
}

static const struct cdevsw s10_camera_cdevsw = {
	.d_open = s10_camera_open, .d_close = s10_camera_close, .d_read = s10_camera_read, .d_write = s10_camera_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

/* ---- the start --------------------------------------------------------------------------------------------------- */

static bool
map_sensor(void)
{
	volatile uint8_t *alive = (volatile uint8_t *)ml_io_map(S10_ALIVE_PINS, 0x1000);

	peric0 = (volatile uint8_t *)ml_io_map(S10_PERIC0_PINS, 0x1000);
	peric1 = s10_peric1_pins();
	cmu_top = (volatile uint8_t *)ml_io_map(S10_CMU_TOP, 0x4000);
	pb03.pins = alive;
	pb02.pins = sensor.pins = lens.pins = peric1;
	return alive != NULL && peric0 != NULL && peric1 != NULL && cmu_top != NULL;
}

static bool
map_stream(void)
{
	uint64_t window = 0, megabytes = 0, size = 0;

	(void)PE_parse_boot_argn("lowdma", &window, sizeof(window));
	(void)PE_parse_boot_argn("lowdma_mb", &megabytes, sizeof(megabytes));
	if (window == 0 || RING_OFFSET + RING_BYTES > megabytes << 20 || window + RING_OFFSET + RING_BYTES > 0x100000000ull) {
		hakios_say("s10_camera: no room for the ring in the loader's window (lowdma=%#llx lowdma_mb=%llu)\n", window, megabytes);
		return false;
	}
	if (!cam_tables(hakios_image_file("fw", "camera-s5k2l4.s10", &size, NULL), size, tables)) {
		hakios_say("s10_camera: no fw/camera-s5k2l4.s10 in the small image, or not one of s10_camtables.py's\n");
		return false;
	}
	ring_pa = (uint32_t)(window + RING_OFFSET);
	ring = (uint8_t *)ml_io_map_unmappable(ring_pa, round_page(RING_BYTES), VM_WIMG_COPYBACK);
	pmu = (volatile uint8_t *)ml_io_map(0x15860000ull, 0x3000);
	cmu = (volatile uint8_t *)ml_io_map(0x17000000ull, 0x4000);
	sysreg = (volatile uint8_t *)ml_io_map(0x17020000ull, 0x1000);
	csis = (volatile uint8_t *)ml_io_map(0x17030000ull, 0x1000);
	phy = (volatile uint8_t *)ml_io_map(0x19160000ull, 0x1000);
	dma = (volatile uint8_t *)ml_io_map(0x170A0000ull, 0x1000);
	dma_top = (volatile uint8_t *)ml_io_map(0x170E0000ull, 0x1000);
	mmu = (volatile uint8_t *)ml_io_map(0x17210000ull, 0x1000);
	return ring != NULL && pmu != NULL && cmu != NULL && sysreg != NULL && csis != NULL && phy != NULL && dma != NULL &&
	       dma_top != NULL && mmu != NULL;
}

static void
s10_camera_look(__unused void *parameter, __unused wait_result_t result)
{
	lck_mtx_lock(&cam_lock);
	if (sensor_power_up()) {
		sensor_power_down();
	}
	lck_mtx_unlock(&cam_lock);
	thread_terminate(current_thread());
}

void hakios_s10_camera_init(void);
void
hakios_s10_camera_init(void)
{
	const struct hakios_board *b = hakios_board();
	uint32_t level = 0;
	thread_t thread;
	int major;

	if (!PE_parse_boot_argn("s10_cam", &level, sizeof(level)) || level == 0 || b == NULL || b->name == NULL ||
	    strcmp(b->name, "beyond1lte") != 0) {
		return;
	}
	(void)PE_parse_boot_argn("s10_cam_focus", &focus_asked, sizeof(focus_asked));
	(void)PE_parse_boot_argn("cam_turn", &cpu_turn, sizeof(cpu_turn));
	(void)PE_parse_boot_argn("cam_min_fps", &min_fps, sizeof(min_fps));
	if (!map_sensor()) {
		hakios_say("s10_camera: the pins' clocks are off, or they are not mapped: no camera\n");
		return;
	}
	if (level == 1) {
		if (kernel_thread_start(s10_camera_look, NULL, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
		return;
	}
	if (!map_stream()) {
		return;
	}
	major = cdevsw_add(-1, &s10_camera_cdevsw);
	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "hakios-camera") == NULL) {
		hakios_say("s10_camera: /dev/hakios-camera cannot be made\n");
		return;
	}
	hakios_say("s10_camera: ready: %ux%u, the ring at %#x (/dev/hakios-camera; nothing is powered until it is read)\n", WIDTH, HEIGHT,
	    ring_pa);
}
