#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# B1L-0354: B2LBattery.h's own I2C core against a simulated MAX77705, with a line held at every possible access.
# A register write (a data byte after the register number) must be impossible, whatever fails.
import pathlib, subprocess, tempfile

h = (pathlib.Path(__file__).resolve().parent.parent / 'xnu-overlay/iokit/Kernel/arm/B2LBattery.h').read_text()
core = h[h.index('/* B2L BATT CORE BEGIN'):h.index('/* B2L BATT CORE END */')]

test = r'''#include <cassert>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
static uint32_t b2l_batt_rd(volatile uint8_t *, uint32_t);
static void b2l_batt_wr(volatile uint8_t *, uint32_t, uint32_t);
static void b2l_batt_delay(unsigned);
''' + core + r'''
enum { IDLE, DEV, REG, DATA, SEND };
static uint32_t mem[0x200];                 // the pin registers
static uint32_t offs[2], pins[2], other;    // the bus under test; other: the bank's other pins at the start
static b2l_batt_bus bus;
static uint32_t nib(int l) { return (mem[offs[l]] >> (4 * pins[l])) & 0xf; }
static int st, bits, byte_, ackPhase, pull, wasC, wasD, index_, reg_, addr_, writes, nackAt, acked, badRead;
static long op, faultAt, faultLen;
static int faultLine;
static long worst, wrote;
static int wreg = -1, wval = -1;

static bool held(int l) { return faultLine == l && op >= faultAt && op < faultAt + faultLen; }
static bool line(int l)
{
	if (held(l)) return false;
	if (nib(l) == 1) return (mem[offs[l] + 4] >> pins[l]) & 1;
	return !(l == 1 && pull);
}
static uint8_t value(int i) { return (uint8_t)(0xa5 ^ addr_ ^ reg_ ^ (i * 0x5a)); }
static void sendBit() { pull = !((value(index_) >> (7 - bits)) & 1); }
static void step()
{
	int c = line(0), d = line(1);
	if (c && wasC && d != wasD) {
		if (!d) { st = DEV; bits = byte_ = ackPhase = 0; } else st = IDLE;
		pull = 0;
	} else if (c && !wasC && st != IDLE) {
		if (ackPhase == 1 && st == SEND) { if (d) ackPhase = 3; }
		else if (!ackPhase) {
			if (st != SEND) byte_ = byte_ << 1 | d;
			++bits;
		}
	} else if (!c && wasC && st != IDLE) {
		if (ackPhase == 3) { st = IDLE; pull = ackPhase = 0; }
		else if (ackPhase) {
			ackPhase = bits = 0; pull = 0;
			if (st == DEV) {
				if (byte_ & 1) {
					bool listed = false;
					for (unsigned i = 0; i < bus.count; ++i) listed |= bus.regs[i].addr == addr_ && bus.regs[i].reg == reg_; if (0) for (auto &r : b2l_batt_regs) listed |= r.addr == addr_ && r.reg == reg_;
					badRead |= !listed;
					st = SEND; index_ = 0; sendBit();
				} else st = REG;
			} else if (st == REG) st = DATA;
			else if (st == SEND) { ++index_; sendBit(); }
			byte_ = 0;
		} else if (bits == 8) {
			ackPhase = 1; pull = 0;
			if (st != SEND) {
				bool ok = true;
				if (st == DEV) { addr_ = byte_ >> 1; ok = addr_ == 0x36 || addr_ == 0x69 || addr_ == 0x66 || addr_ == 0x59; }
				else if (st == REG) reg_ = byte_;
				else if (st == DATA) { ++writes; wreg = reg_; wval = byte_; }
				if (!ok || ++acked == nackAt) { st = IDLE; ackPhase = 0; } else pull = 1;
			}
		} else if (st == SEND) sendBit();
	}
	wasC = c; wasD = line(1);
}
static uint32_t b2l_batt_rd(volatile uint8_t *, uint32_t off)
{
	++op; step();
	assert((off & ~4u) == offs[0] || (off & ~4u) == offs[1]);
	if (!(off & 4)) return mem[off];
	uint32_t v = mem[off];
	for (int l = 0; l < 2; ++l) if (offs[l] == (off & ~4u)) v = (v & ~(1u << pins[l])) | ((uint32_t)line(l) << pins[l]);
	return v;
}
static void b2l_batt_wr(volatile uint8_t *, uint32_t off, uint32_t v)
{
	++op; step();
	assert((off & ~4u) == offs[0] || (off & ~4u) == offs[1]);   // nothing but the two pins' banks
	uint32_t mine = 0;
	for (int l = 0; l < 2; ++l) if (offs[l] == (off & ~4u)) mine |= (off & 4) ? 1u << pins[l] : 0xfu << (4 * pins[l]);
	assert((v & ~mine) == (mem[off] & ~mine));                     // the bank's other pins never change
	mem[off] = v;
	step();
}
static void b2l_batt_delay(unsigned us) { while (us--) { ++op; step(); } }
static uint32_t start[0x200];
static int run(uint16_t *v, uint32_t boot, int nack = 0, long at = -1, long len = 0, int which = 0)
{
	for (int l = 0; l < 2; ++l) {
		mem[offs[l]] = (other & ~(0xfu << (4 * pins[l]))) | 0;
		mem[offs[l] + 4] = other & ~(1u << pins[l]);
	}
	for (int l = 0; l < 2; ++l) { mem[offs[l]] |= (boot & 0xf) << (4 * pins[l]); mem[offs[l] + 4] |= 1u << pins[l]; }
	for (int l = 0; l < 2; ++l) { start[offs[l]] = mem[offs[l]]; start[offs[l] + 4] = mem[offs[l] + 4]; }
	st = IDLE; bits = byte_ = ackPhase = pull = writes = badRead = acked = 0;
	nackAt = nack; op = 0; faultAt = at; faultLen = len; faultLine = which; wasC = wasD = 1;
	b2l_batt_bus b = bus;
	unsigned bad;
	int e = b2l_batt_round(&b, v, &bad);
	if (writes) { if (len > worst) worst = len; ++wrote; }
	if (e == BATT_STUCK) assert(!nib(0) && !nib(1));                       // both lines let go
	else for (int l = 0; l < 2; ++l) {                                      // as found
		assert(mem[offs[l]] == start[offs[l]]);
		if ((boot & 0xf) == 1) assert(mem[offs[l] + 4] == start[offs[l] + 4]);
	}
	return e;
}
static void suite(long &cases)
{
	uint16_t v[32];
	for (uint32_t boot : { 0u, 2u, 1u, 0x32u }) {
		assert(run(v, boot) == BATT_OK && !badRead);
		for (unsigned i = 0; i < bus.count; ++i) {
			addr_ = bus.regs[i].addr; reg_ = bus.regs[i].reg;
			assert(v[i] == (bus.regs[i].len == 2 ? value(0) | value(1) << 8 : value(0)));
		}
	}
	run(v, 2);
	long total = op;
	for (int n = 1; n <= 3 * (int)bus.count; ++n) {
		uint16_t keep[32] = { 0x1234 };
		assert(run(keep, 2, n) == BATT_NACK && keep[0] == 0x1234 && !badRead);
	}
	for (long at = 0; at <= total; ++at)
		for (long len : { 1L, 2L, 3L, 4L, 5L, 6L, 7L, 8L, 10L, 13L, 20L, 40L, 200L, 1500L, 1L << 30 })
			for (int l = 0; l < 2; ++l, ++cases) run(v, 2, 0, at, len, l);
}
int main()
{
	long cases = 0;
	bus.off[0] = offs[0] = B2L_BATT_SCL; bus.off[1] = offs[1] = B2L_BATT_SDA; bus.pin[0] = pins[0] = bus.pin[1] = pins[1] = 0;
	bus.regs = b2l_batt_regs; bus.count = BATT_COUNT; other = 0x22222220;
	suite(cases);
	// the torch bus: gpp6-0 SCL, gpp6-1 SDA, one bank, pins 2 and 3 in use by someone else
	bus.off[0] = bus.off[1] = offs[0] = offs[1] = 0x40; bus.pin[0] = pins[0] = 0; bus.pin[1] = pins[1] = 1;
	bus.regs = b2l_torch_regs; bus.count = TORCH_COUNT; other = 0x00001100 | 0x8;
	suite(cases);
	// B1L-0356: the torch's write, the only one: listed registers only, one data byte, never another register
	{
		uint16_t v[32];
		run(v, 2);
		long before = op;
		b2l_batt_bus b = bus;
		assert(b2l_torch_write(&b, 0x13, 0xff) == BATT_NACK && op == before);   // refused without touching the bus
		writes = 0; wreg = wval = -1;
		assert(b2l_torch_write(&b, 0x12, 0xc0) == BATT_OK && writes == 1 && wreg == 0x12 && wval == 0xc0);
		for (int l = 0; l < 2; ++l) assert(mem[offs[l]] == start[offs[l]]);
		long wcases = 0;
		for (long at = 0; at <= 2000; ++at)
			for (long len : { 1L, 3L, 5L, 8L, 40L, 1L << 30 })
				for (int l = 0; l < 2; ++l, ++wcases) {
					run(v, 2);
					st = IDLE; bits = byte_ = ackPhase = pull = writes = 0; wreg = wval = -1;
					op = 0; faultAt = at; faultLen = len; faultLine = l; wasC = wasD = 1;
					b2l_batt_bus w = bus;
					b2l_torch_write(&w, 0x14, 0x01);
					assert(writes <= 1 && (writes == 0 || wreg == 0x14));
				}
		// B1L-0357: the vibrator's MCONFIG is the only other register writable; 0x66 0x02 (BIASEN) is not
		before = op;
		assert(b2l_i2c_write(&b, 0x66, 0x02, 0x00) == BATT_NACK && b2l_i2c_write(&b, 0x69, 0x10, 0) == BATT_NACK && op == before);
		writes = 0; wreg = wval = -1;
		assert(b2l_i2c_write(&b, 0x66, 0x10, 0xc2) == BATT_OK && writes == 1 && wreg == 0x10 && wval == 0xc2);
		printf("torch write: ok, %ld held-line cases, never another register\n", wcases);
	}

	{   // B1L-0357: duty 50..75 %, never more (B2LHaptic.h's formula, copied here)
		auto cmp = [](uint32_t cnt, uint32_t peak) { if (peak > 32767) peak = 32767; return cnt - (cnt / 2 + (uint32_t)((uint64_t)(cnt / 4) * peak / 32767)) - 1; };
		for (uint32_t cnt : { 20u, 1269u, 65535u }) for (uint32_t p = 0; p < 70000; p += 7) {
			uint32_t duty = cnt - cmp(cnt, p) - 1;
			assert(duty * 100 >= cnt * 49 && duty * 100 <= cnt * 75 && cmp(cnt, p) < cnt);
		}
	}
	uint16_t s[BATT_COUNT] = {};
	assert(b2l_batt_ma(0xffff) == 0 && b2l_batt_ma(0xfd60) == -210 && b2l_batt_ma(672) == 210);
	assert(b2l_batt_mv(55411) == 4328 && b2l_batt_centi(0x6400) == 10000 && b2l_batt_centi(0x3280) == 5050);
	assert(!b2l_batt_sane(s));
	s[BATT_VCELL] = 55411; s[BATT_SOC] = 0x6400; assert(b2l_batt_sane(s));
	s[BATT_STATUS] = 8; assert(!b2l_batt_sane(s));
	s[BATT_STATUS] = 0; s[BATT_SOC] = 0xffff; assert(!b2l_batt_sane(s));
	// B1L-0355: what iOS is told, from the 0354 log's own readings
	uint16_t r[BATT_COUNT] = {};
	r[BATT_SOC] = 0x60d9; r[BATT_VCELL] = 0xc6fa; r[BATT_INT_OK] = 0xdf; r[BATT_DTLS1] = 0x31; r[BATT_AVG] = 0xfb37;
	b2l_batt_view w = b2l_batt_view_of(r);
	assert(w.percent == 96 && w.external && w.charging && !w.charged && w.mv == 3979 && w.ma < 0);
	r[BATT_DTLS1] = 0x3b; w = b2l_batt_view_of(r); assert(w.external && !w.charging && !w.charged);    // watchdog out
	r[BATT_DTLS1] = 0x34; w = b2l_batt_view_of(r); assert(w.charged && w.percent == 100);
	r[BATT_INT_OK] = 0x8f; w = b2l_batt_view_of(r); assert(!w.external && !w.charging && !w.charged && w.percent == 96);
	r[BATT_SOC] = 0xffff; w = b2l_batt_view_of(r); assert(w.percent == 100);
	printf("writes in %ld cases, longest hold %ld\n", wrote, worst);
	assert(worst < 5);                                                      // a half period
	printf("battery i2c: ok, %ld held-line cases, no register write from a hold of 5 us or more\n", cases);
}
'''
with tempfile.TemporaryDirectory() as t:
    (pathlib.Path(t) / 't.cpp').write_text(test)
    subprocess.run(['clang++', '-std=c++17', '-O2', '-UNDEBUG', '-o', f'{t}/t', f'{t}/t.cpp'], check=True)
    subprocess.run([f'{t}/t'], check=True)
