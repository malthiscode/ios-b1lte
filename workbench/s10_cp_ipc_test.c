/*
 * The Galaxy S10 modem's rings, handshake and files (drivers/board/s10_cp_ipc.h, s10_cp_rfs.h) against a modem that is
 * played here: it finds the rings only by what is written in the shared memory, as the real one must.
 */
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "../drivers/board/s10_cp_calc.h"

enum cp_block { CP_PMU, CP_BOX, CP_CFG, CP_IPC };

static uint8_t *ipc, *spare;
static uint32_t box[64], pending, told[8], tells, now;
static bool booting, deaf;              /* it is in its boot code; it does not answer there */
static uint32_t wrong;                  /* what it adds to its boot answers */
static bool files_wait;                 /* it does not empty the ring of its files */
static uint8_t got[0x40000];            /* what it received on channel 245, headers off */
static uint32_t got_n, commands;
static char lines[20000];

static uint32_t
word(uint32_t at)
{
	uint32_t v;

	memcpy(&v, ipc + at, 4);
	return v;
}

static uint16_t *
half(uint32_t at)
{
	return (uint16_t *)(void *)(ipc + at);
}

/* the descriptor of a channel's ring, found as the modem finds it */
struct seen { uint16_t *rp, *wp; uint32_t addresses, sizes, count, bytes; };
static struct seen
find(uint16_t ch, unsigned dir)
{
	uint32_t n = word(0x804), index = word(0x808);

	assert(word(0x800) == 1 && n == 10);
	for (uint32_t id = 0; id < n; id++) {
		uint32_t d = word(0x80C + (id * 2 + dir) * 8), v = word(0x80C + (id * 2 + dir) * 8 + 4);

		if (*half(d) == ch) {
			assert(*half(d + 4) == dir && *half(d + 6) == 1 && word(d + 8) == 0x81 && *half(d + 14) == id && *half(d + 18) == 0);
			return (struct seen){ half(index + 2 * (id + n * dir * 2)), half(index + 2 * (id + n * (dir * 2 + 1))), v,
				v + 4u * *half(d + 12), *half(d + 12), *half(d + 16) };
		}
	}
	abort();
}

static void
say(uint16_t ch, uint8_t first, const void *data, uint32_t n, uint32_t length)
{
	struct seen s = find(ch, 1);
	uint8_t *to = ipc + word(s.addresses + *s.wp * 4u);

	assert((*s.wp + 1u) % s.count != *s.rp && n + 4 <= s.bytes);
	to[0] = first;
	to[1] = (uint8_t)ch;
	to[2] = (uint8_t)length;
	to[3] = (uint8_t)(length >> 8);
	memcpy(to + 4, data, n);
	*s.wp = (uint16_t)((*s.wp + 1u) % s.count);
}

static void
modem_says(uint32_t message)
{
	box[1] = message;
	pending |= 1u << 16;
}

static uint32_t
cp_rd(enum cp_block b, uint32_t offset)
{
	if (b == CP_IPC) {
		return word(offset);
	}
	assert(b == CP_BOX);
	return offset == 0x28 ? 0 : offset == 0x14 ? pending : box[(offset - 0x80) / 4];
}

static void
cp_wr(enum cp_block b, uint32_t offset, uint32_t value)
{
	if (b == CP_IPC) {
		assert(offset == 24 || offset == 36);
		memcpy(ipc + offset, &value, 4);
		return;
	}
	assert(b == CP_BOX && (offset == 0x0C || offset == 0x1C || offset == 0x80));
	if (offset == 0x0C) {
		pending &= ~value;
	} else if (offset == 0x1C) {
		assert(value == 1);
		if (box[0] != 0x81) {
			assert(tells < 8);
			told[tells++] = box[0];
		}
	} else {
		/* nothing else may ever be said */
		assert(value == 0x81 || value == 0xCD || value == 0xC2);
		box[0] = value;
	}
}

static uint64_t
cp_smc(uint64_t function, uint64_t a, uint64_t b, uint64_t c)
{
	(void)function, (void)a, (void)b, (void)c;
	abort();
}

static bool
cp_given_up(void)
{
	return false;
}

static void
cp_say(const char *format, ...)
{
	size_t used = strlen(lines);
	va_list list;

	va_start(list, format);
	vsnprintf(lines + used, sizeof(lines) - used, format, list);
	va_end(list);
}

static void script(uint32_t t);

static uint32_t clock_ms, late;         /* late: by how much each wait outlasts what was asked */

static uint32_t
cp_now_ms(void)
{
	return clock_ms;
}

static void
cp_wait_ms(uint32_t ms)
{
	clock_ms += ms + late;
	now++;
	if (booting) {
		/* the places the phone's Android kernel uses, as numbers: a wrong one in the driver must not be right here too */
		uint32_t tail = word(28), head = word(32), frame[2] = { 0x0008D7FC };

		if (tail != word(24) && !deaf) {
			assert(word(0x3000 + tail) == 0x0008D7FC);
			frame[1] = word(0x3000 + tail + 4) + 0x1000 + wrong;
			memcpy(ipc + 0x200000 + head, frame, 8);
			*half(28) = (uint16_t)(tail + 8);
			*half(32) = (uint16_t)(head + 8);
		}
		return;
	}
	if (word(0x804) != 0 && !files_wait) {
		struct seen s = find(245, 0);

		while (*s.rp != *s.wp) {
			const uint8_t *f = ipc + word(s.addresses + *s.rp * 4u);
			uint32_t n = f[2] | (uint32_t)f[3] << 8;

			assert(f[0] == 0xF8 && f[1] == 245 && n > 4 && n <= 2048 && n == word(s.sizes + *s.rp * 4u));
			memcpy(got + got_n, f + 4, n - 4);
			got_n += n - 4;
			*s.rp = (uint16_t)((*s.rp + 1u) % s.count);
		}
	}
	script(now);
}

#include "../drivers/board/s10_cp_start.h"
#include "../drivers/board/s10_cp_ipc.h"

static uint32_t carries, seconds, stop_at;

static void
cp_carry(struct cp_link *link, const struct cp_session *s)
{
	carries += s != NULL && !link->carried;
	link->carried = s != NULL;
}

static bool
cp_go_on(void)
{
	return ++seconds != stop_at;
}

static struct cp_link l = { .otp = { 0x1234FFFF, 0xFFFFFBCD } };
static struct cp_files files;

static uint32_t
request(uint8_t *q, uint8_t command, uint32_t at, uint32_t bytes, const uint8_t *data)
{
	uint32_t n = 14 + (data != NULL ? bytes : 0);

	cp_put(q, n);
	q[4] = command;
	q[5] = (uint8_t)++commands;
	cp_put(q + 6, at);
	cp_put(q + 10, bytes);
	if (data != NULL) {
		memcpy(q + 14, data, bytes);
	}
	return n;
}

static uint8_t settings[40000];

static bool asking, repeating;
static uint32_t asked;

/* the third start: a modem that comes on, and is asked */
static void
script_asked(uint32_t t)
{
	static const uint8_t power_up[] = { 8, 0, 1, 0, 1, 1, 3, 0xAD }, sim[] = { 9, 0, 2, 0, 5, 1, 3, 0x82, 0 };
	/* its last bytes are the place, but for a refusal's cause among them */
	static const uint8_t place[] = { 19, 0, 3, 0, 8, 5, 3, 4, 3, 2, 0, 0xCA, 0xFE, 0xCA, 0xFE, 0xCA, 0xFE, 15, 0xFE };
	static const uint8_t questions[5][16] = { { 7, 0, 1, 0, 5, 1, 2 }, { 16, 0, 1, 0, 5, 8, 2, 1, 3 },
		{ 9, 0, 2, 0, 8, 5, 2, 0xFF, 2 }, { 9, 0, 3, 0, 8, 5, 2, 0xFF, 3 }, { 7, 0, 3, 0, 8, 3, 2 } };

	if (t == 5 || t == 10) {
		modem_says(t == 5 ? 0xC1 : 0xC8);
	} else if (t == 100) {
		say(235, 0xF8, power_up, sizeof(power_up), sizeof(power_up) + 4);
		say(235, 0xF8, sim, sizeof(sim), sizeof(sim) + 4);
		say(235, 0xF8, place, sizeof(place), sizeof(place) + 4);
	} else if (t > 10) {
		struct seen r = find(235, 0);

		for (; *r.rp != *r.wp; *r.rp = (uint16_t)((*r.rp + 1u) % r.count), asked++) {
			const uint8_t *f = ipc + word(r.addresses + *r.rp * 4u), *q = questions[(asked - 1) % 5];

			if (asked == 0) {       /* first its IMEI, a question; the answer is a made up one */
				assert(f[2] == 12 && memcmp(f + 4, "\x08\0\1\0\x0A\3\2\1", 8) == 0);
				say(235, 0xF8, (const uint8_t *)"\x18\0\1\0\x0A\3\2\1\x0F" "490154203237518", 24, 28);
				continue;
			}
			assert(t > 10000 && f[1] == 235 && f[2] == q[0] + 4 && f[4] == q[0] && f[6] == asked + 1 && f[7] == 0);
			assert(memcmp(f + 8, q + 4, q[0] - 4u) == 0);
		}
	}
}

/* the starts with a PIN: a SIM that says its state, its key and its tries, a modem that reads, and an owner who types */
static bool pin_play, silent;           /* silent: the modem stops saying the tries after its first answer */
static uint8_t sim_lock, sim_key, sim_tries, typed[8];
static enum { SIM_SILENT, SIM_OPENS, SIM_REFUSES } sim_does;    /* with a PIN */
static uint32_t typed_n, typed_at, pins, spare_try, took_wrong;

static void
script_pin(uint32_t t)
{
	static const uint8_t power_up[] = { 8, 0, 1, 0, 1, 1, 3, 0xAD };
	const uint8_t state[] = { 9, 0, 2, 0, 5, 1, 2, sim_lock, sim_key }, lock[] = { 11, 0, 2, 0, 5, 8, 2, 1, 3, sim_key, sim_tries };
	static uint32_t told_tries;
	bool good;

	if (t == 5 || t == 10) {
		told_tries = 0;
		modem_says(t == 5 ? 0xC1 : 0xC8);
	} else if (t == 100) {
		say(235, 0xF8, power_up, sizeof(power_up), sizeof(power_up) + 4);
	} else if (t > 100) {
		struct seen r = find(235, 0);

		for (; *r.rp != *r.wp; *r.rp = (uint16_t)((*r.rp + 1u) % r.count)) {
			const uint8_t *f = ipc + word(r.addresses + *r.rp * 4u);

			if (f[8] == 5 && f[9] == 1 && f[10] == 3) {
				/* {0x1A, 0, number, 0, 5, 1, 3, PIN1, its length, 0, 8 digits, 8 zeros} */
				assert(f[2] == 0x1E && f[4] == 0x1A && f[5] == 0 && f[7] == 0 && f[11] == 3 && f[12] == 6 && f[13] == 0);
				assert(memcmp(f + 14, "907856\0\0\0\0\0\0\0\0\0", 16) == 0);
				pins++;
				assert(cp_sim.result == CP_PIN_WAITS);
				if (sim_does == SIM_OPENS) {
					sim_lock = 0x82, sim_key = 0;
				} else if (sim_does == SIM_REFUSES && --sim_tries == 0) {
					sim_key = 2;
				}
			} else if (f[8] == 5 && f[9] == 1) {
				say(235, 0xF8, state, sizeof(state), sizeof(state) + 4);
			} else if (f[8] == 5 && f[9] == 8 && !(silent && told_tries++ > 0)) {
				say(235, 0xF8, lock, sizeof(lock), sizeof(lock) + 4);
			}
		}
	}
	if (t == typed_at) {
		assert(cp_pin_take((const uint8_t *)"12a4", 4, &good) == (cp_sim.door == DOOR_OPEN) && !good);
		assert(!cp_pin_take((const uint8_t *)"123", 3, &good) || !good);
		took_wrong += cp_pin_take(typed, typed_n, &good) && good;
	} else if (t > typed_at && t % 1000 == 0) {
		spare_try += cp_pin_take(typed, typed_n, &good);
	}
}

/* one start with a PIN typed at a time: how many reached the SIM */
static uint32_t
pin_start(uint8_t key, uint8_t tries, bool quiet, uint32_t at)
{
	enum cp_talk state;

	memset(ipc, 0, 0x300000);
	cp_sim = (struct cp_sim){ .lock = 0xFF };
	sim_lock = 3, sim_key = key, sim_tries = tries, silent = quiet, typed_at = at;
	memcpy(typed, "907856", typed_n = 6);
	lines[0] = 0;
	tells = now = pins = spare_try = took_wrong = 0;
	pin_play = true;
	assert(cp_talk(&l, &files, 40000, CP_PIN, &state) && state == TALK_ON);
	pin_play = false;
	cp_pin_end(&l);
	/* neither the ring, nor what the sysctl left, nor the log has it */
	for (uint32_t i = 0; i + 6 <= 0x300000; i++) {
		assert(memcmp(ipc + i, "907856", 6) != 0);
	}
	assert(cp_sim.count == 0 && memcmp(cp_sim.digits, "\0\0\0\0\0\0\0", 8) == 0 && strstr(lines, "9078") == NULL);
	assert(!cp_pin_take(typed, typed_n, &(bool){ false }) && took_wrong == pins && spare_try == 0);
	return pins;
}

/* the app and iOS' window at the same moment: one of them has the try, the other is refused; 3000 times */
static uint32_t won;

static void *
asker(void *digits)
{
	bool good;

	for (unsigned i = 0; i < 1000000 && cp_sim.door != DOOR_SPENT; i++) {
		if (cp_pin_take(digits, 4, &good)) {
			assert(good);
			__atomic_fetch_add(&won, 1, __ATOMIC_RELAXED);
			break;
		}
	}
	return NULL;
}

static void
two_askers(void)
{
	for (unsigned i = 0; i < 3000; i++) {
		pthread_t a, b;

		won = 0;
		cp_sim = (struct cp_sim){ .lock = 3, .key = 1, .tries = 3 };
		assert(pthread_create(&a, NULL, asker, "1111") == 0 && pthread_create(&b, NULL, asker, "2222") == 0);
		assert(cp_door(DOOR_SHUT, DOOR_OPEN));
		while (__atomic_load_n(&cp_sim.door, __ATOMIC_ACQUIRE) != DOOR_FULL) {
		}
		assert(memcmp(cp_sim.digits, "1111", 4) == 0 || memcmp(cp_sim.digits, "2222", 4) == 0);
		cp_sim.door = DOOR_SPENT;
		assert(pthread_join(a, NULL) == 0 && pthread_join(b, NULL) == 0 && won == 1);
	}
}

/* the start with data: abroad, then at home, then an address */
static bool data_play, abroad_only;
static uint32_t data_seen;

static void
script_data(uint32_t t)
{
	static const uint8_t power_up[] = { 8, 0, 1, 0, 1, 1, 3, 0xAD }, abroad[] = { 10, 0, 1, 0, 8, 5, 3, 4, 3, 6 },
		calls[] = { 10, 0, 1, 0, 8, 5, 3, 4, 2, 2 }, limited[] = { 10, 0, 1, 0, 8, 5, 3, 0x21, 3, 7 }, home[] = { 10, 0, 1, 0, 8, 5, 3, 4, 3, 2 };
	static const uint16_t length[4] = { 337, 10, 149, 248 };
	static const uint8_t index[4] = { 0x14, 3, 1, 4 };

	if (t == 5 || t == 10) {
		modem_says(t == 5 ? 0xC1 : 0xC8);
	} else if (t == 100) {
		say(235, 0xF8, power_up, sizeof(power_up), sizeof(power_up) + 4);
		say(235, 0xF8, (const uint8_t *)"\x09\0\1\0\5\1\3\x83\0", 9, 13);      /* the SIM is open, as it says at last */
		say(235, 0xF8, abroad_only ? abroad : limited, sizeof(abroad), sizeof(abroad) + 4);
		say(235, 0xF8, calls, sizeof(calls), sizeof(calls) + 4);
	} else if (t == 12000 && !abroad_only) {
		say(235, 0xF8, home, sizeof(home), sizeof(home) + 4);
	} else if (t > 100) {
		struct seen r = find(235, 0);

		for (; *r.rp != *r.wp; *r.rp = (uint16_t)((*r.rp + 1u) % r.count)) {
			const uint8_t *m = ipc + word(r.addresses + *r.rp * 4u) + 4;

			if (m[4] == 0x0A) {             /* whose SIM */
				say(235, 0xF8, (const uint8_t *)"\x17\0\1\0\x0A\2\2\x0F" "999019876543210", 23, 27);
			} else if (m[4] == 8 && m[5] == 3) {    /* the network heard: of another country in the first run */
				say(235, 0xF8, abroad_only ? (const uint8_t *)"\x10\0\1\0\x08\3\2\2\7\x21" "99802#" :
				    (const uint8_t *)"\x10\0\1\0\x08\3\2\2\7\x21" "99902#", 16, 20);
			}
			if (m[4] != 0x0D) {
				continue;
			}
			/* the attach at the first answer, before any registration, if the SIM's country is known; the connection after it */
			assert(t >= (data_seen < 2 ? (cp_card.give.code[0] != 0 ? 100 : 10000) : 12000) && data_seen < 4 && m[0] == (length[data_seen] & 0xFF) && m[1] == length[data_seen] >> 8);
			assert(m[5] == index[data_seen] && m[6] == 3 && m[7] == 1);
			if (data_seen == 0) {
				assert(m[8] == 1 && m[9] == 2 && strcmp((const char *)m + 10, "internet.test") == 0 && m[0x14F] == 2 && m[0x86] == 0);
			} else if (data_seen == 2) {
				assert(m[8] == 2 && m[9] == 2 && strcmp((const char *)m + 10, "internet.test") == 0);
			} else if (data_seen == 3) {
				uint8_t ip[7 + 0x9A] = { 0xA1, 0, 1, 0, 0x0D, 9, 3, 2, 0x01, 0x20, 10, 20, 30, 40, 9, 9, 9, 9 };

				assert(m[8] == 2 && m[9] == 0);
				ip[0x9F] = 0x78, ip[0xA0] = 5;
				say(235, 0xF8, ip, sizeof(ip), sizeof(ip) + 4);
			}
			data_seen++;
		}
	}
}

/* a user and a password, where IpcTxSetLteAttachProfile and IpcTxSetPdpContext put them */
static void
with_password(void)
{
	struct cp_apn a;
	uint8_t m[0x151];

	assert(cp_apn_read("net.test\nuser\npass\nC", &a) && a.auth == 2);
	assert(cp_data_message(0, &a, m) == 0x151 && strcmp((char *)m + 0x86, "user") == 0 && strcmp((char *)m + 0xEA, "pass") == 0 && m[0x14E] == 2);
	assert(cp_data_message(2, &a, m) == 0x95 && strcmp((char *)m + 10, "net.test") == 0 && m[18] == 0);
	assert(cp_data_message(3, &a, m) == 0xF8 && m[9] == 0x13 && strcmp((char *)m + 0xD, "user") == 0 && strcmp((char *)m + 0x71, "pass") == 0 &&
	    m[0xF5] == 2);
	assert(cp_apn_read("net.test\n\npass\nP", &a) && cp_data_message(3, &a, m) == 0xF8 && m[9] == 0x12 && m[0xF5] == 1);
}

/* the last thing said on the modem's first channel, and that nothing else was */
static const uint8_t *
only_said(void)
{
	struct seen r = find(235, 0);
	const uint8_t *m = ipc + word(r.addresses + *r.rp * 4u) + 4;

	assert(*r.wp == (*r.rp + 1u) % r.count);
	*r.rp = *r.wp;
	return m;
}

static void
answer(uint8_t group, uint8_t index, uint8_t type, const void *data, uint32_t n)
{
	const struct cp_ipc m = { group, index, type, n, data };

	cp_card_told(&m);
	cp_text_told(1, &m);
}

/* the IMEI: known since the talk before; wiped; and answers that are none */
static void
number(void)
{
	static const struct { const char *data; uint32_t n; bool good; } answers[] = { { "\1\x0F" "490154203237518", 17, true },
		{ "\1\x10" "490154203237518\0", 18, true }, { "\1\x10" "4901542032375186", 18, false }, { "\1\x0F" "490154203237519", 17, false },
		{ "\1\x11" "49015420323751801", 19, true }, { "\1\x11" "49015420323751801", 18, false }, { "\1\x11" "4901542032375180x", 19, false }, { "\1\x0F" "000000000000000", 17, false }, { "\1\x0F" "49015420323751", 16, false }, { "\1\0", 2, false }, { "\3\x0F" "490154203237518", 17, false } };
	char to[16];

	assert(cp_imei_give(to) && strcmp(to, "490154203237518") == 0);
	for (uint32_t i = 0; i < sizeof(answers) / sizeof(answers[0]); i++) {
		cp_imei_end();
		assert(cp_imei.digits[0] == 0 && !cp_imei_give(to) && to[0] == 0);
		cp_imei.waits = true;
		cp_imei_told(1, &(struct cp_ipc){ 0x0A, 3, 2, answers[i].n, (const uint8_t *)answers[i].data });
		assert(cp_imei_give(to) == answers[i].good);
	}
	assert(strstr(lines, "kind 1, says 15 characters, 15 are there, begins with 15 digits, the check digit is wrong") != NULL && strstr(lines, "4901") == NULL);
	/* refused, or not ready: asked again after its time, a few times */
	cp_imei_end();
	cp_imei.waits = true;
	cp_imei_told(1, &(struct cp_ipc){ 0x80, 1, 2, 5, (const uint8_t *)"\x0A\3\2\1\x81" });
	assert(!cp_imei.over && !cp_imei_give(to) && strstr(lines, "IMEI: refused, 8101") != NULL);
	for (uint32_t t = 0; t < 100000; t += 1000) {
		cp_imei_step(&l, t);
	}
	assert(cp_imei.over && cp_imei.times == CP_IMEI_TIMES + 1 && strstr(lines, "asked 6 times") != NULL);
}

/* a SIM asked whose it is, then texts; after a talk, on its rings */
static void
card_and_texts(void)
{
	static const uint8_t folder[] = { 2, 0x00, 0x3F, 0xFF, 0x7F };
	uint8_t apps[1 + 48] = { 2, 1, 2, 0xA0, 5 }, text[6 + 30] = { 2, 1, 0, 0, 77, 30, 7 };
	struct hakios_cp_text t;
	struct seen r = find(235, 0);
	const uint8_t *m;
	uint32_t now_ms = 1000;

	*r.rp = *r.wp;
	lines[0] = 0;
	cp_card = (struct cp_card){ .give = { .gid_n = { CP_GID_UNKNOWN, CP_GID_UNKNOWN } } };
	answer(5, 0x0C, 3, "\x0A\x98\x33\x01\x32\x54\x76\x98\x10\x32\xF4", 11);
	assert(cp_card.give.iccid_raw_n == 10 && strncmp(cp_card.give.iccid, "893310", 6) == 0);
	cp_sim.lock = 3;
	cp_card_step(&l, now_ms);
	assert(*r.rp == *r.wp && !cp_card.ready);        /* not before the SIM is open */
	cp_sim.lock = 0x82;
	cp_card_step(&l, now_ms);
	m = only_said();
	assert(m[0] == 7 && m[4] == 0x0A && m[5] == 2 && m[6] == 2);
	answer(0x80, 1, 2, "\x0A\x02\x02\x01\x80", 5);  /* refused: again after its time */
	cp_card_step(&l, now_ms + 4999);
	assert(*r.rp == *r.wp);
	cp_card_step(&l, now_ms += 5000);
	(void)only_said();
	answer(0x0A, 2, 2, "\x0F" "999019876543210", 16);
	cp_card_step(&l, ++now_ms);
	m = only_said();
	assert(m[0] == 7 && m[4] == 5 && m[5] == 0x0F && m[6] == 2);
	apps[25] = 0, apps[26] = 3, memcpy(apps + 27, "\xA0\x00\x87", 3);
	answer(5, 0x0F, 2, apps, sizeof(apps));
	for (unsigned file = 0; file < CP_EF_COUNT; file++) {
		static const uint8_t data[CP_EF_COUNT][10] = {
			{ 0x98, 0x33, 0x01, 0x32, 0x54, 0x76, 0x98, 0x10, 0x32, 0xF4 },   /* 2FE2 EF_ICCID */
			{ 0x08, 0x29, 0x80, 0x10, 0x32, 0x54, 0x76, 0x98, 0x15 },         /* 6F07 EF_IMSI */
			{ 0x00, 0x00, 0x00, 0x02 },                                       /* 6FAD EF_AD */
			{ 0xAB, 0xCD, 0xFF, 0xFF },                                       /* 6F3E EF_GID1 */
			{ 0 },                                                            /* 6F3F EF_GID2 absent */
			{ 0x01, 'F', 'r', 'e', 'e', 0xFF, 0xFF, 0xFF, 0xFF, 0xFF },       /* 6F46 EF_SPN */
		};
		static const uint8_t sizes[CP_EF_COUNT] = { 10, 9, 4, 4, 0, 10 };
		uint8_t fcp[13] = { 0x90, 0, 10, 0x62, 0x08, 0x82, 0x02, 0x41, 0x21, 0x80, 0x02, 0, 0 };
		uint8_t resp[3 + 10] = { 0x90, 0, 0 };

		cp_card_step(&l, ++now_ms);
		m = only_said();
		assert(m[0] == 0x2C && m[5] == 5 && m[6] == 2 && m[7] == 0xC0 && m[8] == 0 && m[9] == 3 && memcmp(m + 10, "\xA0\x00\x87\0", 4) == 0);
		assert((m[0x1A] | m[0x1B] << 8) == cp_card_files[file] && memcmp(m + 0x1C, folder, 5) == 0 && m[0x2B] == 0xF);
		if (file == 4) {
			answer(5, 5, 2, "\x6A\x82\0", 3);
			continue;
		}
		fcp[12] = sizes[file];
		answer(5, 5, 2, fcp, sizeof(fcp));
		cp_card_step(&l, ++now_ms);
		m = only_said();
		assert(m[7] == 0xB0 && m[0x2B] == sizes[file] && (m[0x1A] | m[0x1B] << 8) == cp_card_files[file]);
		resp[2] = sizes[file];
		memcpy(resp + 3, data[file], sizes[file]);
		answer(5, 5, 2, resp, 3 + sizes[file]);
	}
	assert(!cp_card.ready);
	cp_card_step(&l, ++now_ms);
	assert(cp_card.ready && cp_card.give.code_digits == 5 && strcmp(cp_card.give.code, "99901") == 0 && cp_card.give.gid_n[0] == 4 &&
	    memcmp(cp_card.give.gid[0], "\xAB\xCD\xFF\xFF", 4) == 0 && cp_card.give.gid_n[1] == 0);
	assert(cp_card.give.imsi_n == 15 && strcmp(cp_card.give.imsi, "999019876543210") == 0 &&
	    cp_card.give.ef[0].known && cp_card.give.ef[0].n == 10 && cp_card.give.ef[1].known && cp_card.give.ef[1].size == 9 &&
	    cp_card.give.ef[2].known && cp_card.give.ef[5].known && !cp_card.give.ef[4].known && cp_card.give.ef[5].bytes[1] == 'F');
	assert(strstr(lines, "999") == NULL && strstr(lines, "893") == NULL);
	/* a SIM that says nothing: it ends, and nothing is made up */
	cp_card = (struct cp_card){ .give = { .gid_n = { CP_GID_UNKNOWN, CP_GID_UNKNOWN } } };
	for (unsigned i = 0; i < 100000 && !cp_card.ready; i++, *r.rp = *r.wp) {
		cp_card_step(&l, now_ms++);
	}
	assert(cp_card.ready && cp_card.give.code[0] == 0 && cp_card.give.gid_n[1] == CP_GID_UNKNOWN);
	cp_card_end();
	assert(!cp_card.ready);

	/* texts: none taken, and the modem not told, before the owner's word */
	answer(4, 7, 3, "", 0);
	answer(4, 2, 3, text, sizeof(text));
	cp_text_step(&l, 1);
	assert(!cp_text_oldest(&t) && *r.rp == *r.wp && strstr(lines, "NOT taken: not turned on") != NULL);
	cp_texts.on = 1;
	cp_text_step(&l, 1);
	m = only_said();
	assert(m[0] == 7 && m[4] == 4 && m[5] == 7 && m[6] == 3);
	answer(4, 2, 3, text, sizeof(text) - 1);          /* shorter than it says */
	assert(!cp_text_oldest(&t));
	for (unsigned i = 0; i < CP_TEXTS + 1; i++) {
		text[4] = (uint8_t)(77 + i);
		answer(4, 2, 3, text, sizeof(text));
	}
	assert(strstr(lines, "8 wait to be kept") != NULL && cp_text_oldest(&t) && t.reference == 77 && t.n == 30 && t.bytes[0] == 7);
	cp_text_step(&l, 1);
	assert(*r.rp == *r.wp && !cp_text_kept(99) && cp_text_kept(t.number) && !cp_text_kept(t.number));      /* not told before it is kept */
	cp_text_step(&l, 1);
	assert(memcmp(only_said() + 4, "\4\6\1\2\0\0\x4D\0", 8) == 0 && cp_text_oldest(&t) && t.reference == 78);
	cp_texts.on = 0;
}

/* packets, down by the engine and by both rings, and up; as the phone's own kernel reads and writes them */
static uint8_t came[8][2048];
static size_t came_n[8];
static unsigned came_all;

static void
take_packet(uint8_t mux, const uint8_t *packet, size_t n)
{
	assert(mux == 1 && came_all < 8);
	memcpy(came[came_all], packet, n);
	came_n[came_all++] = n;
}

static void
engine_puts(uint32_t i, uint32_t address, uint16_t length, uint8_t ch, uint8_t fill)
{
	uint8_t *d = spare + 0x100 + i * 24;

	memcpy(d, &address, 4);
	memcpy(d + 16, &length, 2);
	d[18] = ch;
	if (address >= 0x50100000 && address < 0x51100000 - 2048) {
		memset(spare + address - 0x50000000, fill, length);
	}
}

static void
packets(void)
{
	struct seen urgent = find(10, 1), last = find(11, 1), up = find(10, 0);
	uint8_t packet[1501];
	uint32_t size;

	/* from the engine's end over to its start: a good one, another connection's, one out of its memory, too long, another good one */
	assert(cp_packets_in(&l, take_packet) == 0);
	l.net.dropped = 0;              /* an earlier play's */
	l.net.rear = 8190;
	engine_puts(8190, 0x50100003, 1401, 11, 0x41);          /* at an odd place */
	engine_puts(8191, 0x50100800, 100, 10, 0x42);
	engine_puts(0, 0x50000100, 100, 11, 0);
	engine_puts(1, 0x51100000, 100, 11, 0);
	engine_puts(2, 0x50101000, 2049, 11, 0x43);
	engine_puts(3, 0x50102000, 40, 11, 0x44);
	cp_put(spare + 12, 4);
	assert(cp_packets_in(&l, take_packet) == 6 && came_all == 2 && l.net.dropped == 4 && cp_get(spare + 16) == 4);
	assert(came_n[0] == 1401 && came[0][0] == 0x41 && came[0][1400] == 0x41 && came_n[1] == 40 && came[1][39] == 0x44);
	cp_put(spare + 12, 8192);       /* an index that is none */
	assert(cp_packets_in(&l, take_packet) == 0);
	cp_put(spare + 12, 4);

	size = 60 | 11u << 16;
	memset(ipc + word(urgent.addresses), 0x45, 60);
	memcpy(ipc + urgent.sizes, &size, 4);
	*urgent.wp = 1;
	/* the last ring's buffer, where its own word says it is for the modem */
	memset(spare + word(word(last.addresses)) + 0x4B200000u - 0x50000000u, 0x46, 60);
	memcpy(ipc + last.sizes, &size, 4);
	*last.wp = 1;
	assert(cp_packets_in(&l, take_packet) == 2 && came_all == 4 && came[2][59] == 0x45 && came[3][59] == 0x46);
	assert(*urgent.rp == 1 && *last.rp == 0 && cp_packets_in(&l, take_packet) == 0);

	/* up: as it is, no header, with its length and its connection's channel; 255 without the modem reading, then no more */
	memset(packet, 0x47, sizeof(packet));
	assert(cp_packet_out(&l, packet, 1500) && word(up.sizes) == (1500 | 11u << 16) && *up.wp == 1 && box[0] == 0x81);
	assert(memcmp(ipc + word(up.addresses), packet, 1500) == 0 && !cp_packet_out(&l, packet, 0) && !cp_packet_out(&l, packet, 2049));
	for (unsigned i = 1; i < 255; i++) {
		assert(cp_packet_out(&l, packet, 21));
	}
	assert(!cp_packet_out(&l, packet, 21) && l.net.out == 255 && l.net.full == 3);
}

static void
script(uint32_t t)
{
	if (data_play) {
		script_data(t);
		return;
	}
	static uint8_t q[50000];
	/* {length, 1, 0, group, index, type, contents}: contents that must not be in the log */
	static const uint8_t message[] = { 11, 0, 1, 0, 0x0A, 2, 2, 'S', 'E', 'C', 'R' };
	uint32_t n = 0;

	if (repeating) {                /* as on the phone, boot-hw75: PHONE_START 1 ms after the rings, then every 86 */
		if (t == 5) {
			modem_says(0xC1);
		} else if (t >= 6 && (t - 6) % 86 == 0) {
			modem_says(0xC8);
		}
		return;
	}
	if (pin_play) {
		script_pin(t);
		return;
	}
	if (asking) {
		script_asked(t);
		return;
	}
	switch (t) {
	case 5:
		modem_says(0xC1);
		break;
	case 10:
		assert(tells == 1 && told[0] == 0xCD);
		modem_says(0xC8);
		break;
	case 15:
		assert(tells == 2 && told[1] == 0xC2 && word(0) == 0xAA && word(4) == 1 && word(8) == 0);
		say(235, 0xF8, message, sizeof(message), sizeof(message) + 4);
		say(235, 0xF8, message, sizeof(message), 0xFFFF);       /* longer than its buffer */
		say(235, 0x12, message, sizeof(message), sizeof(message) + 4);
		say(236, 0xF8, "\xFF\xFF......", 8, 12);                 /* longer than its frame */
		say(28, 0xF8, "its own log", 11, 15);
		break;
	case 20:                /* settings written, in frames cut anywhere, then read, then more than was written, then a file */
		n = request(q, NV_WRITE, 0x80000, sizeof(settings), settings);
		n += request(q + n, NV_READ, 0x80010, 39000, NULL);
		n += request(q + n, NV_READ, 0x80010, 40000, NULL);
		n += request(q + n, NV_READ, 0xFFFFFFF0, 0x20, NULL);
		n += request(q + n, NV_WRITE_ALL, 0x10, 5, settings);
		n += request(q + n, FILE_OPEN, 0, 7, (const uint8_t *)"FLL.bin");
		for (uint32_t at = 0; at < n; at += 1999) {
			say(245, 0xF8, q + at, n - at < 1999 ? n - at : 1999, (n - at < 1999 ? n - at : 1999) + 4);
		}
		break;
	case 200:
		modem_says(0xC8);       /* again: answered again */
		*find(11, 1).wp = 7;    /* seven packets */
		*find(1, 1).wp = 9999;  /* an index that is none */
		break;
	case 300:
		modem_says(0xC9);
		break;
	default:
		break;
	}
}

int
main(void)
{
	enum cp_talk state;
	const uint8_t *g = got;
	struct seen s;

	(void)cp_start, (void)cp_our_state, (void)cp_end_name, (void)cp_stop;        /* the other test's */
	ipc = l.ipc = calloc(1, CP_IPC_BYTES);
	spare = l.spare = malloc(CP_SPARE_BYTES);
	memset(spare, 0xEE, CP_SPARE_BYTES);
	files = (struct cp_files){ .nv = calloc(1, CP_NV_BYTES), .known = calloc(1, CP_NV_BYTES / 8), .in = malloc(50000),
		.out = malloc(50000), .room = 50000 };
	for (uint32_t i = 0; i < sizeof(settings); i++) {
		settings[i] = (uint8_t)(i * 7 + i / 256);
	}
	booting = true;
	/* its text: a count that is too large, a line, what cannot be printed, no end */
	memcpy(ipc + 0xC00, "\xFF\xFF\0\0Mode=\x01!\nReady", 17);
	memset(ipc + 0xC04 + 500, 'Z', 8);
	assert(cp_boot_words(&l) && word(24) == 16 && word(28) == 16 && word(32) == 16 && word(36) == 16);
	assert(strstr(lines, "answer a00d") != NULL && strstr(lines, "answer af00") != NULL && strstr(lines, "NOT read") == NULL);
	assert(strstr(lines, "| Mode=!\n") != NULL && strstr(lines, "| Ready") != NULL && strstr(lines, "Z") == NULL);
	wrong = 1;
	assert(!cp_boot_words(&l) && word(24) == 24);
	deaf = true;
	assert(!cp_boot_words(&l) && now > 3000 && strstr(lines, "no answer, and the modem has NOT read it") != NULL);
	*half(32) = 3;                  /* its index makes no sense */
	assert(!cp_boot_words(&l));
	memset(ipc, 0, 0x300000);
	booting = false;
	now = 0;
	/* first without INIT_END: it is never said */
	assert(cp_talk(&l, &files, 12, CP_HOLD, &state) && state == TALK_UP && tells == 1);
	memset(ipc, 0, 0x300000);
	tells = now = 0;
	assert(!cp_talk(&l, &files, 1000, CP_END, &state) && state == TALK_UP);
	assert(tells == 3 && told[2] == 0xC2);

	/* no two buffers meet, and none leaves the memory */
	assert(l.ring[CP_CHANNELS - 1][1].data + 1024 * 8 <= CP_IPC_BYTES);
	s = find(235, 0);
	assert(s.count == 16 && s.bytes == 0x1000 && s.sizes == s.addresses + 64);
	s = find(11, 1);
	assert(s.count == 1024 && s.bytes == 8 && *s.rp == 6);
	/* the ring's packets go to the last 5 MB of the spare memory: 0x51100000 for the modem, and its rings are at 0x4B200000 */
	assert(word(word(s.addresses)) + 0x4B200000u == 0x51100000 && word(word(s.addresses + 4 * 1023)) + 0x4B200000u + 2048 <= 0x51600000);
	assert(cp_get(spare) == 0x50000100 && cp_get(spare + 4) == 8192 && cp_get(spare + 8) == 0x50100000 && cp_get(spare + 12) == 0 &&
	    cp_get(spare + 0x100 + 8192 * 24 - 4) == 0 && spare[0x100 + 8192 * 24] == 0xEE);

	/* the files */
	assert(cp_get(g) == 15 && g[4] == NV_WRITE && g[5] == 1 && g[6] == 1 && cp_get(g + 7) == 0x80000 && cp_get(g + 11) == 40000);
	g += 15;
	assert(cp_get(g) == 39015 && g[4] == NV_READ && g[5] == 2 && g[6] == 1 && memcmp(g + 15, settings + 0x10, 39000) == 0);
	g += 39015;
	assert(cp_get(g) == 15 && g[5] == 3 && g[6] == 0 && cp_get(g + 11) == 0);
	g += 15;
	assert(cp_get(g) == 15 && g[5] == 4 && g[6] == 0);
	g += 15;
	assert(cp_get(g) == 13 && g[4] == NV_WRITE_ALL && g[6] == 1 && cp_get(g + 7) == 0x10 && g[11] == 5 && g[12] == 0);
	g += 13;
	assert(cp_get(g) == 14 && g[4] == FILE_OPEN && cp_get(g + 6) == UINT32_MAX && cp_get(g + 10) == 2);
	assert(g + 14 == got + got_n && files.reads == 3 && files.writes == 2 && files.failed == 2);

	assert(l.refused == 2 && strstr(lines, "message 0a 02 type 2, 4 bytes\n") != NULL);
	/* what the modem finds before INIT_END: the speeds it may ask for, none; its converter's bits of the OTP */
	assert(memcmp(ipc + 40, "CT0\0\4\0\0\0CL0\0\0\0\0\0CL1\0\0\0\0\0MIF\0\0\0\0\0INT\0\0\0\0\0", 40) == 0);
	assert(word(0x7F8) == 0xEDAC && word(0x7FC) == 0x0BCD1234);
	assert(strstr(lines, "SECR") == NULL && strstr(lines, "FLL") == NULL && strstr(lines, "its own log") == NULL);

	/* a modem that repeats PHONE_START: held, one line and a count; else INIT_END 5 times, then the end, not the whole time */
	repeating = true;
	memset(ipc, 0, 0x300000);
	lines[0] = 0;
	tells = now = 0;
	assert(cp_talk(&l, &files, 1000, CP_HOLD, &state) && state == TALK_UP && tells == 1);
	/* 1000 ms are 1000 ms, however long each wait lasts */
	clock_ms = 0, late = 1;
	lines[0] = 0;
	memset(ipc, 0, 0x300000);
	tells = now = 0;
	assert(cp_talk(&l, &files, 1000, CP_HOLD, &state) && clock_ms == 1000 && now == 500);
	late = 0;
	lines[0] = 0;
	memset(ipc, 0, 0x300000);
	tells = now = 0;
	assert(cp_talk(&l, &files, 1000, CP_HOLD, &state));
	assert(strstr(strstr(lines, ": c8 (PHONE_START)\n") + 1, ": c8 (PHONE_START)\n") == NULL);
	assert(strstr(lines, "c8 (PHONE_START) said 11 times more\n") != NULL);
	memset(ipc, 0, 0x300000);
	tells = now = 0;
	assert(cp_talk(&l, &files, 10000, CP_END, &state) && state == TALK_UP && tells == 6 && told[1] == 0xC2 && told[5] == 0xC2 && now < 500);
	repeating = false;

	/* a start with questions: none before PWR_UP, then four every 10 s; of the answers, only what names nobody */
	memset(ipc, 0, 0x300000);
	asking = true;
	lines[0] = 0;
	tells = now = 0;
	assert(cp_talk(&l, &files, 25000, CP_ASK, &state) && state == TALK_ON && asked == 11 && cp_sim.door == DOOR_SHUT);
	assert(strstr(lines, "registration 08 05 type 3, 12 bytes 04 03 02\n") != NULL && strstr(lines, "refused, cause 15\n") != NULL && strstr(lines, "SIM state 05 01 type 3, 2 bytes 82 00\n") != NULL);
	assert(strstr(lines, "ms: IMEI known\n") != NULL && strstr(lines, "0a 03 type 2, 17 bytes\n") != NULL && strstr(lines, "4901") == NULL && strstr(lines, "34 39") == NULL);
	asking = false;
	number();

	/* a PIN: once, and only to a SIM that asks for it and has just said that it has 3 tries */
	assert(pin_start(1, 3, false, 12000) == 1 && strstr(lines, "SIM lock, tries left last 05 08 type 2, 4 bytes 01 03 01 03\n") != NULL);
	assert(strstr(lines, "PIN: sent, once") != NULL && cp_sim_state() == (4u << 24 | 3u << 16 | 3u << 8 | 1));
	assert(pin_start(1, 2, false, 12000) == 0 && strstr(lines, "PIN: ") == NULL);
	assert(pin_start(2, 10, false, 12000) == 0 && strstr(lines, "PIN: ") == NULL);  /* it wants its PUK */
	assert(pin_start(1, 3, true, 25000) == 0 && strstr(lines, "PIN: not taken any more") != NULL);

	assert(cp_sim.result == CP_PIN_NONE);
	/* what became of it: right; wrong, a try less; not known */
	sim_does = SIM_OPENS;
	assert(pin_start(1, 3, false, 12000) == 1 && cp_sim.result == CP_PIN_RIGHT && cp_sim.lock == 0x82);
	sim_does = SIM_REFUSES;
	assert(pin_start(1, 3, false, 12000) == 1 && cp_sim.result == CP_PIN_WRONG && cp_sim.tries == 2);
	assert(pin_start(1, 2, false, 12000) == 0 && cp_sim.result == CP_PIN_NONE);
	sim_does = SIM_SILENT;
	assert(pin_start(1, 3, false, 6000) == 1 && cp_sim.result == CP_PIN_UNKNOWN && strstr(lines, "does not say what became") != NULL);
	two_askers();

	/* data: only at home, once, its address read and not said */
	assert(cp_apn_set("a b") == EINVAL && cp_apn_set("") == EINVAL && cp_apn_set("a\nu") == EINVAL && cp_apn_set("a\nu\np\nX") == EINVAL);
	assert(cp_apn_set("a\nu\np\nPP") == EINVAL && cp_data.given == APN_NONE && cp_apn_set("other.test") == 0 && cp_apn_set("internet.test") == 0);
	with_password();
	data_play = abroad_only = true;
	for (unsigned i = 0; i < 2; i++, abroad_only = false) {
		memset(ipc, 0, 0x300000);
		cp_sim = (struct cp_sim){ .lock = 0xFF };
		lines[0] = 0;
		tells = now = 0;
		assert(cp_talk(&l, &files, 30000, CP_DATA, &state) && state == TALK_ON);
		assert((strstr(lines, "the network heard is another of its country") != NULL) == (i == 1) && strstr(lines, "999") == NULL);
		assert(cp_data.up == (i == 1) && data_seen == i * 4u);
	}
	assert(memcmp(&cp_data.session, "\x0A\x14\x1E\x28\x09\x09\x09\x09\0\0\0\0\x78\x05", 14) == 0);
	assert(strstr(lines, "IPv4 address (not shown) and a name server, MTU 1400\n") != NULL && strstr(lines, "internet.test") == NULL);
	assert(carries == 1 && !l.carried && cp_apn_set("late.test") == EBUSY);
	card_and_texts();
	packets();
	/* what iOS' telephony is told of the network: whole, and gone with the modem */
	{
		struct hakios_cp_service s;

		cp_service_told(&(struct cp_ipc){ 8, 5, 2, 4, (const uint8_t *)"\x21\2\2\0" });
		cp_service_told(&(struct cp_ipc){ 8, 5, 3, 4, (const uint8_t *)"\x21\3\7\0" });
		cp_service_told(&(struct cp_ipc){ 8, 3, 2, 9, (const uint8_t *)"\2\7\x21" "99902#" });
		cp_service_told(&(struct cp_ipc){ 7, 6, 3, 18, (const uint8_t *)"\x50\x63\x63\x14\x69\x0B\xFA\0\0\0\0\0\0\0\0\0\0" });
		cp_service_told(&(struct cp_ipc){ 8, 3, 1, 9, (const uint8_t *)"\2\7\x21" "111111" });  /* not an answer */
		assert(cp_service_give(&s) && s.kind[0] == 0x21 && s.state[0] == 2 && s.state[1] == 7 && strcmp(s.code, "99902") == 0 && s.signal[0] == 0x50 && s.signal[6] == 0xFA);
		cp_service_end();
		assert(cp_service_give(&s) && s.state[0] == 0 && s.code[0] == 0 && s.signal[0] == 0);
	}
	/* the connection's end */
	assert(cp_data.up);
	cp_data_told(&l, 1, &(struct cp_ipc){ 0x0D, 0x10, 3, 3, (const uint8_t *)"\2\1\0" });
	assert(cp_data.up);
	cp_data_told(&l, 1, &(struct cp_ipc){ 0x0D, 0x10, 3, 3, (const uint8_t *)"\2\3\0" });
	assert(!cp_data.up && strstr(lines, "the connection has ended") != NULL);

	/* beside iOS' own telephony: no attach either (the modem registers by itself), no connection, nothing carried */
	memset(ipc, 0, 0x300000);
	data_play = true, data_seen = 0, cp_data.given = APN_SET, cp_data.home = cp_data.attached = cp_data.asked = false, cp_data.attach_only = true;
	tells = now = carries = 0;
	assert(cp_talk(&l, &files, 30000, CP_DATA, &state) && data_seen == 0 && !cp_data.attached && !cp_data.asked && !cp_data.up && carries == 0);
	cp_data.attach_only = false, carries = 1;

	/* it stays on until it is told: here at the 400th second, in fewer looks */
	memset(ipc, 0, 0x300000);
	data_seen = 0, cp_data.given = APN_SET, cp_data.home = cp_data.attached = cp_data.asked = false;
	lines[0] = 0;
	tells = now = seconds = 0, stop_at = 400;
	assert(cp_talk(&l, &files, UINT32_MAX, CP_STAY, &state) && state == TALK_ON && !l.carried && carries == 2);
	assert(seconds == 400 && now < 41000 && strstr(lines, "told to stop") != NULL);
	stop_at = 0;
	data_play = false;

	/* a modem that reads nothing: 15 frames, then no more, and no hang */
	files_wait = true;
	for (unsigned i = 0; i < 15; i++) {
		assert(cp_send(&l, 245, settings, 2044));
	}
	assert(!cp_send(&l, 245, settings, 1) && !cp_send(&l, 245, settings, 2045) && !cp_send(&l, 99, settings, 1));
	*find(245, 0).rp = 16;
	assert(!cp_send(&l, 245, settings, 1));
	/* a request that is too long, or shorter than itself */
	files.have = 0;
	cp_files_take(&files, &l, (const uint8_t *)"\xFF\xFF\xFF\x7F\x01\x01", 6);
	assert(files.have == 0);
	cp_files_take(&files, &l, (const uint8_t *)"\x05\0\0\0\x01\x01", 6);
	assert(files.have == 0);
	puts("s10_cp_ipc: good");
	return 0;
}
