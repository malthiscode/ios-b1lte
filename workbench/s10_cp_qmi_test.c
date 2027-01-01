/* What iOS' telephony asks the Galaxy S10's modem, and what it is answered (drivers/iokit/s10_cp_qmi.h). */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../drivers/board/s10_cp_share.h"
#include "../drivers/board/s10_cp_give.h"
#include "../drivers/iokit/s10_cp_qmi.h"

static struct qmi_talk t;
static uint8_t out[QMI_ROOM];
static uint32_t out_n;
static const char *imei;
static const struct hakios_cp_service *net;
static const struct hakios_cp_card *sim_card;
static uint8_t err_out;
static bool door;                       /* the PIN's, as s10_cp_sim.h has it: once */
static uint32_t to_sim, asked_n;

static bool
take(const uint8_t *digits, uint32_t n)
{
	const bool was = door;

	asked_n++;
	assert(n == 4 && memcmp(digits, "0000", 4) == 0);
	door = false;
	to_sim += was;
	return was;
}

/* asks, in a buffer of the exact size; true: answered, not refused */
static bool
ask(uint8_t service, uint16_t what, const void *v, uint32_t n, uint32_t sim)
{
	const uint32_t head = service == 0 ? 12 : 13;
	uint8_t *f = calloc(1, head + n), seen = 0xEE;
	uint16_t about = 0;
	bool good = false;

	f[0] = 1;
	f[4] = service;
	f[5] = service == 0 ? 0 : 7;
	f[7] = 0x42;
	f[head - 4] = (uint8_t)what;
	f[head - 3] = (uint8_t)(what >> 8);
	f[head - 2] = (uint8_t)n;
	memcpy(f + head, v, n);
	out_n = qmi_answer(&t, f, head + n, out, &(const struct qmi_phone){ sim, imei, net, take, sim_card }, &seen, &about, &good);
	if (service == QMI_UIM && what == 0x26 && good) {      /* answered later */
		assert(out_n == 0);
		free(f);
		return true;
	}
	assert(out_n >= head + 7 && seen == service && about == what);
	assert(out[1] == out_n - 1 && out[4] == service && out[5] == f[5] && out[7] == 0x42);
	assert(out[head - 2] == out_n - head && out[head] == 2 && out[head + 3] == !good && out[head + 4] == 0);
	err_out = out[head + 5];
	free(f);
	return good;
}

/* the card in the last frame, whose values start at AT */
static void
card(uint32_t at, unsigned there, unsigned state, unsigned pin, unsigned tries)
{
	const uint8_t *c = qmi_find(out + at, out_n - at, 0x10, 15);

	assert(c != NULL && c[8] == 1 && c[9] == there);
	assert(c[0] == (there ? 0 : 0xFF) && c[14] == there);
	assert(c + (there ? 15 + 7 + 7 + 7 : 15) == out + out_n);
	if (there) {
		assert(c[15] == 2 && c[16] == state && c[21] == 7);
		assert(c[30] == pin && c[31] == tries);
	}
}

/* the answer to a PIN's question that waited */
static void
pin_end(uint32_t sim, uint32_t result, unsigned error, unsigned tries)
{
	const uint8_t *v;

	assert(t.pin_client == 7 && qmi_pin_told(&t, out, sim, CP_PIN_WAITS) == 0);
	out_n = qmi_pin_told(&t, out, sim, result);
	v = qmi_find(out + 13, out_n - 13, 2, 4);
	assert(out[4] == QMI_UIM && out[5] == 7 && out[6] == 2 && out[7] == 0x42 && out[9] == 0x26 && v[0] == (error != 0) && v[2] == error);
	v = qmi_find(out + 13, out_n - 13, 0x10, 2);
	assert(v != NULL && v[0] == tries);
	assert(t.pin_client == 0 && qmi_pin_told(&t, out, sim, result) == 0);   /* once */
}

/* a PIN typed in iOS' window */
static void
pin_typed(const uint8_t *q, uint32_t n)
{
	const uint8_t *v;
	uint8_t bad[13];

	/* right */
	door = true;
	assert(ask(QMI_UIM, 0x26, q, n, 0x01030301) && to_sim == 1);
	/* meanwhile another client, or the same again: refused at once, the door not even asked */
	assert(!ask(QMI_UIM, 0x26, q, n, 0x03030301) && asked_n == 1 && (v = qmi_find(out + 20, out_n - 20, 0x10, 2)) != NULL && v[0] == 3);
	pin_end(0x04008200, CP_PIN_RIGHT, 0, 0);
	/* wrong: the tries that are really left; then again: the door refuses */
	door = true;
	assert(ask(QMI_UIM, 0x26, q, n, 0x01030301) && to_sim == 2);
	pin_end(0x04020301, CP_PIN_WRONG, 0x0C, 2);
	assert(!ask(QMI_UIM, 0x26, q, n, 0x04020301) && to_sim == 2 && (v = qmi_find(out + 20, out_n - 20, 0x10, 2)) != NULL && v[0] == 2);
	/* not known what became of it; then the modem off while one waits */
	door = true;
	assert(ask(QMI_UIM, 0x26, q, n, 0x01030301));
	pin_end(0x04030301, CP_PIN_UNKNOWN, 0x52, 3);
	t.pin_client = 7;
	assert(qmi_pin_told(&t, out, QMI_NO_MODEM, CP_PIN_WAITS) != 0 && t.pin_client == 0);
	/* another program of the card, PIN 2, too short, longer than the question: the door is not asked */
	asked_n = 0;
	for (unsigned i = 0; i < 4; i++) {
		static const struct { uint8_t at, is; } wrong[] = { { 3, 1 }, { 7, 2 }, { 8, 3 }, { 8, 5 } };

		memcpy(bad, q, sizeof(bad));
		bad[wrong[i].at] = wrong[i].is;
		assert(!ask(QMI_UIM, 0x26, bad, sizeof(bad), 0x01030301));
	}
	assert(asked_n == 0 && t.pin_client == 0);
}

/* the values of the last frame, from AT: the radio's status, and what it is */
static const uint8_t *
network(uint32_t at, uint8_t radio, unsigned status)
{
	static const uint8_t bytes[] = { 30, 33, 33 };

	for (uint8_t r = 0x12; r <= 0x14; r++) {
		const uint8_t *v = qmi_find(out + at, out_n - at, r, 3);

		assert(v != NULL && v[0] == (r == radio ? status : 0) && (qmi_find(out + at, out_n - at, r + 5, 1) != NULL) == (r == radio));
	}
	return radio != 0 ? qmi_find(out + at, out_n - at, radio + 5, bytes[radio - 0x12]) : NULL;
}

/* registration, the network's code, signal: made up ones */
static void
networks(void)
{
	struct hakios_cp_service s = { { 0x21, 0x21 }, { 1, 7 }, "99902", { 0x50, 99, 99, 20, 105, 11, 0xFA, 0 }, 0x1234, true };
	const uint8_t *v;

	/* the second SIM's client is refused, and hears nothing */
	assert(!ask(QMI_NAS, 0x45, "\x01\x01\0\x01", 4, 0) && ask(QMI_NAS, 0x03, "\x18\x01\0\x01", 4, 0) && t.net_client == 0);
	assert(ask(QMI_NAS, 0x45, "\x01\x01\0\0", 4, 0) && ask(QMI_NAS, 0x03, "\x18\x01\0\x01\x19\x01\0\x01", 8, 0));
	assert(t.net_client == 7 && t.signal_client == 7);
	assert(qmi_net_changed(&t, out, NULL) == 0 && qmi_signal_changed(&t, out, NULL) == 0);
	/* emergency calls only: limited, neither calls nor data; told once */
	out_n = qmi_net_changed(&t, out, &s);
	assert(out[4] == QMI_NAS && out[5] == 7 && out[6] == 4 && out[9] == 0x4E);
	v = network(13, 0x14, 1);
	assert(v[0] == 1 && v[1] == 0 && v[2] == 1 && v[3] == 3 && v[4] == 1 && v[5] == 0 && v[6] == 1 && v[7] == 0 && v[8] == 1 && v[9] == 0x34 && v[10] == 0x12 && v[11] == 0 && v[12] == 0 && v[13] == 0 && v[14] == 0 && v[15] == 0 && v[16] == 0 && v[17] == 0 && v[18] == 0 && v[19] == 1 && memcmp(v + 20, "99902\xFF", 6) == 0 && v[26] == 0 && v[27] == 0 && v[28] == 0);
	assert(qmi_net_changed(&t, out, &s) == 0);
	/* a refusal; at home, with a code of six digits; abroad, for data alone; on UMTS and GSM; nothing */
	s.state[1] = 4;
	out_n = qmi_net_changed(&t, out, &s);
	assert(network(13, 0x14, 1)[7] == 1);
	s.state[0] = s.state[1] = 2;
	memcpy(s.code, "999023", 7);
	out_n = qmi_net_changed(&t, out, &s);
	v = network(13, 0x14, 2);
	assert(v[1] == 3 && v[5] == 0 && v[7] == 0 && v[19] == 1 && memcmp(v + 20, "999023", 6) == 0);
	s.state[0] = 1, s.state[1] = 6;
	out_n = qmi_net_changed(&t, out, &s);
	v = network(13, 0x14, 2);
	assert(v[1] == 2 && v[5] == 1);
	net = &s;
	s.kind[0] = 4, s.state[0] = 2, s.state[1] = 1;
	assert(ask(QMI_NAS, 0x4D, "", 0, 0) && network(20, 0x13, 2)[1] == 1);
	s.kind[0] = 3;
	assert(ask(QMI_NAS, 0x4D, "", 0, 0) && network(20, 0x12, 2)[1] == 1);
	s.kind[0] = 0x1A;
	assert(ask(QMI_NAS, 0x4D, "", 0, 0) && network(20, 0, 0) == NULL);
	s.kind[0] = 0x21, s.state[0] = 3;
	assert(ask(QMI_NAS, 0x4D, "", 0, 0) && network(20, 0, 0) == NULL);
	/* the signal: rssi -80, rsrq -11, rsrp -105, noise 5.0 dB; not when a part is not known */
	out_n = qmi_signal_changed(&t, out, &s);
	assert(out[9] == 0x51 && (v = qmi_find(out + 13, out_n - 13, 0x14, 6)) != NULL && (int8_t)v[0] == -80 && (int8_t)v[1] == -11);
	assert((int16_t)(v[2] | v[3] << 8) == -105 && (int16_t)(v[4] | v[5] << 8) == 50 && qmi_signal_changed(&t, out, &s) == 0);
	assert(ask(QMI_NAS, 0x4F, "", 0, 0));
	s.signal[4] = 0;
	assert(!ask(QMI_NAS, 0x4F, "", 0, 0));
	s.signal[0] = 0x7D, s.kind[1] = 1;
	assert(!ask(QMI_NAS, 0x4F, "", 0, 0));
	s.signal[0] = 0x4B;
	assert(ask(QMI_NAS, 0x4F, "", 0, 0) && (int8_t)qmi_find(out + 20, out_n - 20, 0x12, 1)[0] == -75);
	/* the modem goes off: told; a client that is gone hears nothing */
	out_n = qmi_net_changed(&t, out, NULL);
	assert(out_n != 0 && network(13, 0, 0) == NULL);
	assert(ask(QMI_CTL, 0x23, "\x01\x02\0\x03\x07", 5, 0) && t.net_client == 0 && t.signal_client == 0 && t.first_sim[0] == 0);
	net = NULL;
}

int
main(void)
{
	static const uint8_t pin[] = { 0x01, 1, 0, 0, 0x02, 6, 0, 1, 4, '0', '0', '0', '0' }, all[] = { 0x01, 4, 0, 0xFF, 0, 0, 0 };
	uint8_t service;
	uint16_t what;
	bool good;

	(void)qmi_activation;
	/* the SIM: the modem off, none, wants its PIN, its PUK, blocked, open, not known */
	assert(ask(QMI_UIM, 0x2F, "", 0, QMI_NO_MODEM));
	card(20, 0, 0, 0, 0);
	assert(ask(QMI_UIM, 0x2F, "", 0, 0x00FF00));
	card(20, 0, 0, 0, 0);
	assert(ask(QMI_UIM, 0x2F, "", 0, 0x008000));
	card(20, 0, 0, 0, 0);
	assert(ask(QMI_UIM, 0x2F, "", 0, 0x01030301));
	card(20, 1, 2, 1, 3);
	assert(ask(QMI_UIM, 0x2F, "", 0, 0x000302));
	card(20, 1, 3, 4, 0);
	assert(ask(QMI_UIM, 0x2F, "", 0, 0x000305));
	card(20, 1, 5, 5, 0);
	assert(ask(QMI_UIM, 0x2F, "", 0, 0x04038200));
	card(20, 1, 7, 0, 0);
	assert(ask(QMI_UIM, 0x2F, "", 0, 0x000600));
	card(20, 1, 1, 0, 0);

	/* its changes: told to who asked, no longer once that client is gone. D73AP asks for the extended status alone (boot-hw86) */
	assert(qmi_sim_changed(&t, out, 0) == 0);
	assert(ask(QMI_UIM, 0x2E, "\x01\x04\0\x02\0\0\0", 7, 0) && t.sim_client == 0 && out[23] == 0);
	assert(ask(QMI_UIM, 0x2E, "\x01\x04\0\x04\0\0\0", 7, 0) && t.sim_client == 7 && out[23] == 4);
	assert(qmi_sim_changed(&t, out, 0x01030301) != 0);
	assert(ask(QMI_UIM, 0, "", 0, 0) && t.sim_client == 0);
	assert(ask(QMI_UIM, 0x2E, all, sizeof(all), 0) && t.sim_client == 7);
	out_n = qmi_sim_changed(&t, out, 0x01030301);
	assert(out_n != 0 && out[5] == 7 && out[6] == 4 && out[9] == 0x32);
	card(13, 1, 2, 1, 3);
	assert(ask(QMI_CTL, 0x23, "\x01\x02\0\x0B\x07", 5, 0) && t.sim_client == 0);

	/* clients are numbered from 1, never 0 or FF */
	for (int i = 0; i < 600; i++) {
		assert(ask(QMI_CTL, 0x22, "\x01\x01\0\x03", 4, 0) && t.clients[3] != 0 && t.clients[3] != 0xFF && out[23] == t.clients[3]);
	}
	assert(ask(QMI_CTL, 0x21, "", 0, 0) && ask(QMI_CTL, 0x27, "", 0, 0));

	/* the IMEI, a made up one: for the first SIM's subscription; not known, then asked for again, once, when it is */
	assert(ask(QMI_DMS, 0x54, "\x01\x04\0\x01\0\0\0", 7, 0) && !ask(QMI_DMS, 0x54, "\x01\x04\0\x02\0\0\0", 7, 0) && !ask(QMI_DMS, 0x54, "", 0, 0));
	assert(qmi_started(&t, out) == 0 && !ask(QMI_DMS, 0x25, "", 0, 0) && out_n == 20);
	t.sim_client = 7;
	assert(qmi_started(&t, out) == 12 && out[4] == QMI_CTL && out[6] == 2 && out[8] == 0x27 && out[10] == 0 && t.sim_client == 0);
	assert(qmi_started(&t, out) == 0);
	imei = "490154203237518";
	assert(ask(QMI_DMS, 0x25, "", 0, 0) && out_n == 20 + 3 + 15 && out[20] == 0x11 && out[21] == 15 && memcmp(out + 23, imei, 15) == 0);
	assert(qmi_started(&t, out) == 0);

	pin_typed(pin, sizeof(pin));
	networks();

	/* the real SIM's bytes: served only when read, never made up */
	{
		struct hakios_cp_card c = { .version = 2 };
		struct hakios_cp_service svc = { { 0x21, 0x21 }, { 2, 2 }, "99902", { 0 }, 0x1234, true };
		static const uint8_t iccid[10] = { 0x98, 0x33, 0x01, 0x32, 0x54, 0x76, 0x98, 0x10, 0x32, 0xF4 };
		static const uint8_t imsi[9] = { 0x08, 0x29, 0x80, 0x10, 0x32, 0x54, 0x76, 0x98, 0x15 };
		static const uint8_t spn[10] = { 0x01, 'F', 'r', 'e', 'e', 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
		const uint8_t *v;
		uint8_t q[32];

		c.ef[0] = (struct hakios_cp_ef){ .fid = 0x2FE2, .known = 1, .size = 10, .n = 10 };
		memcpy(c.ef[0].bytes, iccid, 10);
		c.ef[1] = (struct hakios_cp_ef){ .fid = 0x6F07, .known = 1, .size = 9, .n = 9 };
		memcpy(c.ef[1].bytes, imsi, 9);
		c.ef[5] = (struct hakios_cp_ef){ .fid = 0x6F46, .known = 1, .size = 10, .n = 10 };
		memcpy(c.ef[5].bytes, spn, 10);
		sim_card = &c;
		q[0] = 0x02; q[1] = 2; q[2] = 0; q[3] = 0xE2; q[4] = 0x2F;      /* file 2FE2 */
		assert(ask(QMI_UIM, 0x20, q, 5, 0));
		v = qmi_find(out + 20, out_n - 20, 0x11, 2);
		assert(v != NULL && v[0] == 10 && v[1] == 0 && memcmp(v + 2, iccid, 10) == 0);
		q[0] = 0x02; q[1] = 2; q[2] = 0; q[3] = 0xAD; q[4] = 0x6F;      /* 6FAD: not read yet */
		assert(!ask(QMI_UIM, 0x20, q, 5, 0) && err_out == 0x34);
		q[3] = 0x40; q[4] = 0x6F;                                       /* 6F40: not one of ours */
		assert(!ask(QMI_UIM, 0x20, q, 5, 0) && err_out == 0x5E);
		q[0] = 0x02; q[1] = 2; q[2] = 0; q[3] = 0x46; q[4] = 0x6F; q[5] = 0x03; q[6] = 4; q[7] = 0; q[8] = 1; q[9] = 0; q[10] = 2; q[11] = 0;
		assert(ask(QMI_UIM, 0x20, q, 12, 0));
		v = qmi_find(out + 20, out_n - 20, 0x11, 2);
		assert(v != NULL && v[0] == 2 && v[1] == 0 && memcmp(v + 2, spn + 1, 2) == 0);
		q[0] = 0x02; q[1] = 2; q[2] = 0; q[3] = 0xE2; q[4] = 0x2F;
		assert(ask(QMI_UIM, 0x24, q, 5, 0));
		v = qmi_find(out + 20, out_n - 20, 0x11, 26);
		assert(v != NULL && v[0] == 10 && v[1] == 0 && v[2] == 0xE2 && v[3] == 0x2F && v[4] == 0);
		q[3] = 0xAD; q[4] = 0x6F;
		assert(!ask(QMI_UIM, 0x24, q, 5, 0) && err_out == 0x34);
		/* Read Record: never read a record file; the card's own refusal, and no bytes made up */
		q[0] = 0x02; q[1] = 2; q[2] = 0; q[3] = 0x40; q[4] = 0x6F; q[5] = 0x11; q[6] = 1; q[7] = 0; q[8] = 0x22;
		assert(ask(QMI_UIM, 0x21, q, 9, 0));
		v = qmi_find(out + 20, out_n - 20, 0x10, 2);
		assert(v != NULL && v[0] == 0x6A && v[1] == 0x82);
		v = qmi_find(out + 20, out_n - 20, 0x11, 2);
		assert(v != NULL && v[0] == 0 && v[1] == 0);
		v = qmi_find(out + 20, out_n - 20, 0x13, 1);
		assert(v != NULL && v[0] == 0x22);
		/* Get Serving System: registered, LTE, real LAC */
		net = &svc;
		assert(ask(QMI_NAS, 0x24, "", 0, 0));
		v = qmi_find(out + 20, out_n - 20, 0x01, 5);
		assert(v != NULL && v[0] == 1);
		v = qmi_find(out + 20, out_n - 20, 0x12, 4);
		assert(v != NULL && (v[0] | v[1] << 8) == 999 && (v[2] | v[3] << 8) == 2);
		v = qmi_find(out + 20, out_n - 20, 0x1C, 2);
		assert(v != NULL && (v[0] | v[1] << 8) == 0x1234);
		/* Get PLMN Name: the SIM's own SPN, else no name */
		assert(ask(QMI_NAS, 0x44, "", 0, 0));
		v = qmi_find(out + 20, out_n - 20, 0x10, 1);
		assert(v != NULL && v[0] == 1 && v[1] == 4 && memcmp(v + 2, "Free", 4) == 0);
		v = qmi_find(out + 20, out_n - 20, 0x15, 4);
		assert(v != NULL && v[0] == 6);
		c.ef[5].known = 0;
		assert(ask(QMI_NAS, 0x44, "", 0, 0));
		assert(qmi_find(out + 20, out_n - 20, 0x10, 1) == NULL);
		v = qmi_find(out + 20, out_n - 20, 0x15, 4);
		assert(v != NULL && v[0] == 0);
		sim_card = NULL;
		net = NULL;
	}

	/* never: the PUK, another PIN, the PIN's switch, Apple's activation, a connection, a text */
	for (uint16_t what_else = 0x25; what_else <= 0x29; what_else++) {
		assert(what_else == 0x26 || !ask(QMI_UIM, what_else, pin, sizeof(pin), 0x01030301));
	}
	assert(to_sim == 3);
	assert(!ask(QMI_UIM, 0x20, "", 0, 0) && err_out == 0x34);
	assert(!ask(0xE2, 0xB008, "", 0, 0) && err_out == 0x5E);        /* GetPKHash: no hash to give */
	assert(!ask(0xE2, 0x01, "", 0, 0) && !ask(0x01, 0x20, "", 0, 0) && !ask(0x05, 0x20, "", 0, 0));

	/* what is not a whole question is not answered, and not read past its end */
	for (uint32_t n = 0; n < 30; n++) {
		uint8_t *f = malloc(n + 1);

		memset(f, 0xFF, n + 1);
		for (unsigned s = 0; s < 256; s += s == 0 ? 11 : 245) {
			for (uint32_t i = 0; i < n; i++) {
				f[i] = i == 0 ? 1 : i == 4 ? (uint8_t)s : i == 6 ? 0 : 0xFF;
			}
			uint8_t *exact = malloc(n == 0 ? 1 : n);

			memcpy(exact, f, n);
			assert(qmi_answer(&t, exact, n, out, &(const struct qmi_phone){ 0, NULL, NULL, take, NULL }, &service, &what, &good) == 0);
			free(exact);
		}
		free(f);
	}
	assert(!ask(QMI_UIM, 0x2E, "\x01\xFF\0\x01", 4, 0) && !ask(QMI_CTL, 0x22, "\x01", 1, 0));
	puts("s10_cp_qmi: ok");
	return 0;
}
