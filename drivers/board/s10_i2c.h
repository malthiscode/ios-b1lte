/*
 * The Galaxy S10's (beyond1lte) slow buses by hand: I2C on two GPIO pins, for the parts whose hsi2c block is left as the
 * bootloader had it -- the flashlight's PMIC (s10_torch.c), the rear camera's PMIC, sensor and lens (s10_camera.c).
 *
 * From the old iOS port (beyond2lte-ios-refactor, drivers/battery/B2LBattery.h, BSD-2-Clause, and
 * drivers/camera/B2LCamSensor.h, APSL-2.0), where these buses worked on the phone. A line is a pin of a bank: CON +0,
 * four bits a pin (0 input: released, 1 output, whose data is 0: low), DAT +4, one bit a pin; both lines may share a
 * bank. The pins are given back as found after each message, but for a bus somebody holds: then both stay released.
 * One message at a time: the caller's lock.
 */
#ifndef HAKIOS_S10_I2C_H
#define HAKIOS_S10_I2C_H

#include <kern/locks.h>
#include <libkern/libkern.h>
#include <machine/machine_routines.h>
#include <stdbool.h>
#include "time.h"

/* s10_torch.c: the S2MPB02 (0x59 on gpp6-0/1) is the flashlight's and has two of the cameras' supplies */
extern lck_mtx_t hakios_s10_pb02_lock;
/* s10_haptic.c: the MAX77705 (gpm12-0/gpm13-0) has the vibration motor, and the battery's gauge (s10_battery.c) */
extern lck_mtx_t hakios_s10_max_lock;

#define S10_PERIC0_PINS         0x10430000ULL
#define S10_PERIC1_PINS         0x10830000ULL
#define S10_ALIVE_PINS          0x15C30000ULL
#define S10_CMU_TOP             0x1A240000ULL
#define S10_CMU_PERIC1          0x10800000ULL

enum { S10_I2C_OK, S10_I2C_NACK, S10_I2C_HELD };

struct s10_i2c {
	volatile uint8_t *pins;
	uint32_t        off[2];         /* 0 SCL, 1 SDA: the bank, and the pin in it */
	unsigned        pin[2];
	uint32_t        con[2], dat[2]; /* as found */
	bool            stuck;
};

static inline uint32_t
s10_rd(volatile uint8_t *base, uint32_t offset)
{
	return *(volatile uint32_t *)(base + offset);
}

static inline void
s10_wr(volatile uint8_t *base, uint32_t offset, uint32_t value)
{
	*(volatile uint32_t *)(base + offset) = value;
	__builtin_arm_dsb(0xf);
}

static inline const char *
s10_i2c_error(int e)
{
	return e == S10_I2C_HELD ? "bus held" : e == S10_I2C_NACK ? "no ack" : "answered";
}

static inline void
s10_i2c_bits(struct s10_i2c *b, uint32_t offset, uint32_t mask, uint32_t bits)
{
	s10_wr(b->pins, offset, (s10_rd(b->pins, offset) & ~mask) | (bits & mask));
}

static inline void
s10_i2c_line(struct s10_i2c *b, unsigned l, unsigned low)
{
	s10_i2c_bits(b, b->off[l], 0xfu << (4 * b->pin[l]), low << (4 * b->pin[l]));
	spin_us(5);
}

static inline bool
s10_i2c_high(struct s10_i2c *b, unsigned l)
{
	return (s10_rd(b->pins, b->off[l] + 4) >> b->pin[l]) & 1u;
}

static inline void
s10_i2c_scl_release(struct s10_i2c *b)
{
	s10_i2c_line(b, 0, 0);
	for (unsigned i = 0; i < 1000 && !s10_i2c_high(b, 0); i++) {
		spin_us(1);
	}
	if (!s10_i2c_high(b, 0)) {
		b->stuck = true;
	}
}

/* DAT reads the pins' levels back: with both lines in one bank, SDA's own write would latch SCL's 1, so one write */
static inline void
s10_i2c_data(struct s10_i2c *b, uint32_t mask0, uint32_t mask1, uint32_t bits0, uint32_t bits1)
{
	if (b->off[0] == b->off[1]) {
		s10_i2c_bits(b, b->off[0] + 4, mask0 | mask1, (bits0 & mask0) | (bits1 & mask1));
		return;
	}
	s10_i2c_bits(b, b->off[0] + 4, mask0, bits0);
	s10_i2c_bits(b, b->off[1] + 4, mask1, bits1);
}

/* the pins kept, both lines released and seen high, their data 0 from here on (open drain) */
static inline bool
s10_i2c_begin(struct s10_i2c *b)
{
	b->stuck = false;
	for (unsigned l = 0; l < 2; l++) {
		b->con[l] = s10_rd(b->pins, b->off[l]);
		b->dat[l] = s10_rd(b->pins, b->off[l] + 4);
	}
	s10_i2c_line(b, 1, 0);
	s10_i2c_line(b, 0, 0);
	if (!s10_i2c_high(b, 0) || !s10_i2c_high(b, 1)) {
		return false;
	}
	s10_i2c_data(b, 1u << b->pin[0], 1u << b->pin[1], 0, 0);
	return true;
}

static inline bool
s10_i2c_start(struct s10_i2c *b)
{
	s10_i2c_line(b, 1, 0);
	s10_i2c_scl_release(b);
	if (!s10_i2c_high(b, 1)) {
		b->stuck = true;
	}
	if (b->stuck) {
		return false;
	}
	s10_i2c_line(b, 1, 1);
	if (!s10_i2c_high(b, 0)) {
		b->stuck = true;        /* SCL pulled low over that edge: no START was seen, an address would be data */
		return false;
	}
	s10_i2c_line(b, 0, 1);
	return true;
}

static inline bool
s10_i2c_put(struct s10_i2c *b, uint8_t v)
{
	bool ack;

	for (int i = 7; i >= 0; i--) {
		bool one = (v >> i) & 1;

		s10_i2c_line(b, 1, one ? 0 : 1);
		s10_i2c_scl_release(b);
		if (one && !s10_i2c_high(b, 1)) {
			b->stuck = true;
		}
		if (b->stuck) {
			return false;
		}
		s10_i2c_line(b, 0, 1);
	}
	s10_i2c_line(b, 1, 0);
	s10_i2c_scl_release(b);
	if (b->stuck) {
		return false;
	}
	ack = !s10_i2c_high(b, 1);
	s10_i2c_line(b, 0, 1);
	return ack;
}

static inline uint8_t
s10_i2c_get(struct s10_i2c *b, bool more)
{
	uint8_t v = 0;

	s10_i2c_line(b, 1, 0);
	for (unsigned i = 0; i < 8; i++) {
		s10_i2c_scl_release(b);
		if (b->stuck) {
			return 0;
		}
		v = (uint8_t)((v << 1) | s10_i2c_high(b, 1));
		s10_i2c_line(b, 0, 1);
	}
	s10_i2c_line(b, 1, more ? 1 : 0);
	s10_i2c_scl_release(b);
	if (b->stuck) {
		return 0;
	}
	s10_i2c_line(b, 0, 1);
	return v;
}

/* STOP, then the pins as found, SCL first: no false START */
static inline int
s10_i2c_end(struct s10_i2c *b, bool ok)
{
	uint32_t was_out[2];

	if (!b->stuck) {
		s10_i2c_line(b, 1, 1);
		s10_i2c_scl_release(b);
		s10_i2c_line(b, 1, 0);
		if (!s10_i2c_high(b, 1)) {
			b->stuck = true;
		}
	}
	if (b->stuck) {
		s10_i2c_line(b, 1, 0);
		s10_i2c_line(b, 0, 0);
		return S10_I2C_HELD;
	}
	for (unsigned l = 0; l < 2; l++) {
		was_out[l] = ((b->con[l] >> (4 * b->pin[l])) & 0xfu) == 1 ? 1u << b->pin[l] : 0;
	}
	if ((was_out[0] | was_out[1]) != 0) {
		s10_i2c_data(b, was_out[0], was_out[1], b->dat[0], b->dat[1]);
	}
	for (unsigned l = 0; l < 2; l++) {
		s10_i2c_bits(b, b->off[l], 0xfu << (4 * b->pin[l]), b->con[l]);
	}
	return ok ? S10_I2C_OK : S10_I2C_NACK;
}

/* one message: `out' written, then (a repeated START) `in' read */
static inline int
s10_i2c_transfer(struct s10_i2c *b, uint8_t address, const uint8_t *out, unsigned out_count, uint8_t *in, unsigned in_count)
{
	bool ok;

	if (!s10_i2c_begin(b)) {
		return S10_I2C_HELD;
	}
	ok = s10_i2c_start(b) && s10_i2c_put(b, (uint8_t)(address << 1));
	for (unsigned i = 0; ok && i < out_count; i++) {
		ok = s10_i2c_put(b, out[i]);
	}
	if (ok && in_count != 0) {
		ok = s10_i2c_start(b) && s10_i2c_put(b, (uint8_t)((address << 1) | 1));
	}
	for (unsigned i = 0; ok && i < in_count; i++) {
		in[i] = s10_i2c_get(b, i + 1 < in_count);
		ok = !b->stuck;
	}
	return s10_i2c_end(b, ok);
}

/* a register of one byte written and read back as written */
static inline int
s10_i2c_put_checked(struct s10_i2c *b, uint8_t address, uint8_t reg, uint8_t value, uint8_t *back)
{
	uint8_t out[2] = { reg, value };
	int e = s10_i2c_transfer(b, address, out, 2, NULL, 0);

	return e != S10_I2C_OK ? e : s10_i2c_transfer(b, address, &reg, 1, back, 1);
}

/* PERIC1's pins, touched only with their clocks open (as s10_audio.c does): NULL where they are not */
static inline volatile uint8_t *
s10_peric1_pins(void)
{
	volatile uint8_t *top = (volatile uint8_t *)ml_io_map(S10_CMU_TOP, 0x4000);
	volatile uint8_t *cmu = (volatile uint8_t *)ml_io_map(S10_CMU_PERIC1, 0x4000);
	uint32_t bus, pclk;

	if (top == NULL || cmu == NULL) {
		return NULL;
	}
	bus = s10_rd(top, 0x20c4);              /* GATE_CLKCMU_PERIC1_BUS: bit 20 manual, 21 on */
	if ((bus & 1u << 20) != 0 && (bus & 1u << 21) == 0) {
		return NULL;
	}
	pclk = s10_rd(cmu, 0x2030);             /* the pins' own gate, and its Q-channel */
	if (((pclk & 1u << 20) != 0 && (pclk & 1u << 21) == 0) || (s10_rd(cmu, 0x3010) & 3u) == 0) {
		return NULL;
	}
	return (volatile uint8_t *)ml_io_map(S10_PERIC1_PINS, 0x1000);
}

#endif /* HAKIOS_S10_I2C_H */
