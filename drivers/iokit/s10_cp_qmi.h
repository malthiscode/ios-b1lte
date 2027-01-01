/* SPDX-License-Identifier: MIT */
/*
 * What iOS' own telephony (CommCenter) asks a modem, answered for the Galaxy S10's (boot argument s10_cell, with
 * drivers/iokit/BoardBaseband.cpp, which carries the frames). iOS speaks QMI, Qualcomm's message format, to it; the S10's modem
 * speaks Samsung's, so what iOS asks is answered here from what the modem last said. Now: the SIM's state, this phone's own IMEI once
 * the modem said it and with s10_cell=2 only ("not ready" before that), the registration, the network's code and the signal, never the
 * cell nor its area.
 */
/*
 * The PIN typed in iOS' own window goes to the one door that the app SIM PIN has too (s10_cp_sim.h): one try for each start of the phone,
 * and only with 3 left. Its question is answered once the SIM said what became of it. Any other try is refused at once, without the SIM
 * hearing of it. iOS keeps a PIN that was right and gives it again by itself, but only to a SIM whose card number (ICCID) it knows: it
 * is not told that number.
 *
 * Every other question gets "not supported", among them, on purpose: the SIM's files, Apple's activation of the modem, a connection,
 * the PUK and a change of the PIN.
 *
 * Frames: 01 | u16 length | u8 flags | u8 service | u8 client | message. A message of service 0: u8 flags | u8 number | u16 what |
 * u16 length | values; of another: u8 flags | u16 number | u16 what | u16 length | values. A value: u8 kind | u16 length | bytes.
 *
 * The frames, the services and what a modem without a SIM answers are from guacamole's bsd/dev/sweet_abp.c (ios-guacamole), after
 * ios-sweet and ios-redfin:
 *
 * Copyright (c) 2026 Corey Cusick
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files
 * (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge,
 * publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do
 * so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE
 * FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */
#ifndef HAKIOS_S10_CP_QMI_H
#define HAKIOS_S10_CP_QMI_H

#define QMI_ROOM                256u            /* no answer is longer */
#define QMI_NOT_SUPPORTED       0x5Eu
#define QMI_NOT_READY           0x34u
#define QMI_WRONG_PIN           0x0Cu
#define QMI_DENIED              0x52u           /* iOS shows that the PIN was not taken, and does not ask again by itself */
#define QMI_NO_MODEM            0xFFFFFFFFu     /* in place of the SIM's word: the modem is off, or said nothing of a SIM */

enum { QMI_CTL = 0x00, QMI_WDS = 0x01, QMI_DMS = 0x02, QMI_NAS = 0x03, QMI_UIM = 0x0B, QMI_BSP = 0xE2 };

/* one of CommCenter's connections */
struct qmi_talk {
	uint8_t clients[256];           /* the last client number given, for each service */
	uint8_t sim_client;             /* who wants to hear of the SIM; 0 nobody */
	uint8_t mode;                   /* the radio's mode it asked for, given back; 0 online */
	bool imei_wanted;               /* asked for when it was not known */
	uint8_t pin_client;             /* whose PIN is with the SIM; 0 nobody's */
	uint16_t pin_number;            /* of that question */
	uint32_t first_sim[8];          /* a bit for each client of the network's service that is for the first SIM */
	uint8_t net_client, signal_client;      /* who wants to hear of the registration, of the signal */
	struct hakios_cp_service net_told, signal_told;         /* what they were told last */
	uint8_t bsp_client;             /* who registered for activation indications; 0 nobody */
	bool bsp_sent;                  /* the 0xb00c indication was sent */
};

/* what an answer is made from */
struct qmi_phone {
	uint32_t sim;                   /* cp_sim_state(), or QMI_NO_MODEM */
	const char *imei;               /* 15 digits; NULL: not known */
	const struct hakios_cp_service *net;    /* NULL: the modem is off */
	bool (*pin)(const uint8_t *digits, uint32_t n);         /* true: on its way to the SIM */
	const struct hakios_cp_card *card;      /* the SIM's real bytes as read; NULL: not ready yet */
};

struct qmi_out {
	uint8_t *b;
	uint32_t n;
	uint8_t error;                  /* refused with this QMI error instead of QMI_NOT_SUPPORTED */
};

static void
qmi_value(struct qmi_out *o, uint8_t kind, const void *v, uint32_t n)
{
	if (o->n + 3 + n > QMI_ROOM) {
		return;
	}
	o->b[o->n] = kind;
	o->b[o->n + 1] = (uint8_t)n;
	o->b[o->n + 2] = (uint8_t)(n >> 8);
	memcpy(o->b + o->n + 3, v, n);
	o->n += 3 + n;
}

/*
 * WDS (Wireless Data Service) initialization: CommCenter crashes without these.
 * Handles the 4 critical WDS messages for iOS CommCenter startup.
 */
static bool
qmi_wds(struct qmi_talk *t, struct qmi_out *o, uint16_t what,
        const uint8_t *v, uint32_t n, const struct qmi_phone *p)
{
	(void)t;
	(void)p;
	switch (what) {
	case 0x0001:                              /* SET_EVENT_REPORT: network change notifications */
		/* Accept the registration; CommCenter will get indications later */
		/* Empty response: success */
		return true;

	case 0x0030:                              /* GET_DORMANCY_STATUS: modem dormancy state */
		/* Report: not dormant (active) */
		/* TLV 0x01: Dormancy Status = 0 (not dormant) */
		qmi_value(o, 0x01, (const uint8_t[1]){ 0 }, 1);
		return true;

	case 0x00A2:                              /* BIND_MUX_DATA_PORT: bind to data call's mux port */
		/* Accept the binding; no actual mux port in our virtual modem */
		/* Echo back the request as success */
		if (n >= 1) {
			/* TLV 0x01: Endpoint Info (echo back what was sent) */
			qmi_value(o, 0x01, v, n < 4 ? n : 4);
		}
		return true;

	case 0x00AF:                              /* BIND_SUBSCRIPTION: bind to subscription */
		/* Accept the binding */
		if (n >= 1) {
			/* TLV 0x01: Subscription (echo back what was sent) */
			qmi_value(o, 0x01, v, n < 2 ? n : 2);
		}
		return true;

	default:
		/* All other WDS messages: not supported */
		return false;
	}
}

/* the value KIND of a question, of WANT bytes or more; NULL: none */
static const uint8_t *
qmi_find(const uint8_t *v, uint32_t n, uint8_t kind, uint32_t want)
{
	while (n >= 3) {
		const uint32_t bytes = v[1] | (uint32_t)v[2] << 8;

		if (bytes > n - 3) {
			return NULL;
		}
		if (v[0] == kind) {
			return bytes >= want ? v + 3 : NULL;
		}
		v += 3 + bytes;
		n -= 3 + bytes;
	}
	return NULL;
}

/*
 * The SIM, from cp_sim_state() (tries << 16 | state << 8 | key; Samsung's codes) in the form of UIM's card status: one slot.
 * A state not known is "detected", which iOS takes for "not ready yet". The program's name is a USIM's by the standard (3GPP TS
 * 31.110), not read from the card.
 */
static void
qmi_card(struct qmi_out *o, uint32_t sim)
{
	static const uint8_t usim[7] = { 0xA0, 0x00, 0x00, 0x00, 0x87, 0x10, 0x02 };
	const uint8_t tries = (uint8_t)(sim >> 16), lock = (uint8_t)(sim >> 8), key = (uint8_t)sim;
	const bool there = sim != QMI_NO_MODEM && lock != 0x80 && lock != 0xFF, open = lock == 0 || lock == 0x82 || lock == 0x83;
	uint8_t c[64], *p = c + 9;

	memset(c, 0, sizeof(c));
	memset(c, 0xFF, 8);                     /* the programs in use: none */
	c[8] = 1;                               /* one slot */
	if (!there) {
		qmi_value(o, 0x10, c, 9 + 6);
		return;
	}
	c[0] = c[1] = 0;                        /* the network's: slot 0, program 0 */
	p[0] = 1;                               /* a card */
	p[5] = 1;                               /* one program */
	p += 6;
	p[0] = 2;                               /* a USIM; its state: 7 ready, 2 wants the PIN, 3 the PUK, 5 blocked, 1 detected */
	p[1] = open ? 7 : lock != 3 ? 1 : key == 1 ? 2 : key == 2 ? 3 : key == 5 ? 5 : 1;
	p[2] = open ? 2 : 0;                    /* its network lock: ready, not known */
	p[6] = sizeof(usim);
	memcpy(p + 7, usim, sizeof(usim));
	p += 7 + sizeof(usim) + 1;
	p[0] = p[-14] == 2 ? 1 : p[-14] == 3 ? 4 : p[-14] == 5 ? 5 : 0;         /* the PIN: 1 wanted, 4 blocked, 5 for good */
	p[1] = p[0] == 1 ? tries : 0;
	qmi_value(o, 0x10, c, (uint32_t)(p + 6 - c));
}

/* a registration of the modem's as QMI's service status: 2 service, 1 limited, 0 none. Its codes: s10-modem-plan.md */
static uint8_t
qmi_status(uint8_t state)
{
	switch (state) {
	case 2:                                 /* at home */
	case 6:                                 /* abroad */
	case 32:
	case 34:
		return 2;
	case 4:                                 /* denied */
	case 9:
	case 7:                                 /* denied, emergency calls only */
	case 10:
		return 1;
	default:
		return 0;
	}
}

/* the radio as QMI's value of its status: 0x12 GSM, 0x13 UMTS, 0x14 LTE; 0: none that iOS is told of */
static uint8_t
qmi_radio(uint8_t kind)
{
	return kind >= 1 && kind <= 3 ? 0x12 : kind == 4 || kind == 5 || (kind >= 0x11 && kind <= 0x15) ? 0x13 : kind == 0x21 ? 0x14 : 0;
}

static bool
qmi_plmn(const char *code, uint16_t *mcc, uint16_t *mnc)
{
	uint32_t n = 0;
	uint16_t a = 0, b = 0;

	while (n < 6 && code[n] >= '0' && code[n] <= '9') {
		n++;
	}
	if (n < 5) {
		return false;
	}
	for (uint32_t i = 0; i < 3; i++) {
		a = (uint16_t)(a * 10 + (code[i] - '0'));
	}
	for (uint32_t i = 3; i < n; i++) {
		b = (uint16_t)(b * 10 + (code[i] - '0'));
	}
	*mcc = a;
	*mnc = b;
	return true;
}

static uint8_t
qmi_radio_iface(uint8_t radio)
{
	return radio == 0x12 ? 4 : radio == 0x13 ? 5 : radio == 0x14 ? 8 : 0;   /* GSM, UMTS, LTE */
}

/* The network: for each radio its status, and for the one in use what it is. Only what the modem said (LAC; no cell/TAC yet) */
static void
qmi_network(struct qmi_out *o, const struct hakios_cp_service *s)
{
	static const uint8_t bytes[3] = { 0x1E, 0x21, 0x21 };   /* GSM: 30, UMTS: 33, LTE: 33 octets (les parseurs Apple lisent jusqu'à 33) */
	const uint8_t calls = s != NULL ? qmi_status(s->state[0]) : 0, data = s != NULL ? qmi_status(s->state[1]) : 0;
	const unsigned which = data >= calls ? 1 : 0;
	const uint8_t status = which == 1 ? data : calls, radio = status != 0 ? qmi_radio(s->kind[which]) : 0;
	uint8_t v[0x21] = { 0 };
	uint16_t mcc, mnc;

	for (uint8_t r = 0x12; r <= 0x14; r++) {
		const uint8_t here = r == radio ? status : (uint8_t)0;

		qmi_value(o, r, (const uint8_t[3]){ here, here, r == radio }, 3);
	}
	if (radio == 0) {
		return;
	}
	v[0] = 1;                           /* DomainValid */
	if (status == 2) {                      /* available: what each domain has on this radio */
		v[1] = (uint8_t)((calls == 2 && qmi_radio(s->kind[0]) == radio ? 1 : 0) | (data == 2 && qmi_radio(s->kind[1]) == radio ? 2 : 0));
	}
	v[2] = 1;                           /* CapabilityValid */
	v[3] = 3;                           /* Capability = CS_PS */
	v[4] = 1;                           /* RoamingStatusValid */
	v[5] = s->state[which] == 6 ? 1 : 0;
	v[6] = 1;                           /* ForbiddenValid */
	v[7] = s->state[which] == 4 || s->state[which] == 9;
	v[8] = s->lac_known ? 1 : 0;        /* LACValid: only when the modem gave a real one */
	if (s->lac_known) {
		v[9] = (uint8_t)s->lac;
		v[10] = (uint8_t)(s->lac >> 8);
	}
	v[11] = 0;                          /* CIDValid: no real CID read yet */
	if (s->code[0] != 0 && qmi_plmn(s->code, &mcc, &mnc)) {
		uint32_t n = 0;

		while (n < 6 && s->code[n] >= '0' && s->code[n] <= '9') {
			n++;
		}
		v[19] = 1;                      /* NetworkIDValid */
		memcpy(v + 20, s->code, 3);     /* MCC ASCII (20-22) */
		v[23] = (uint8_t)s->code[3];    /* MNC ASCII (23-25) */
		v[24] = (uint8_t)s->code[4];
		v[25] = n >= 6 ? (uint8_t)s->code[5] : 0xFF;    /* a code of two digits */
	}
	v[26] = 0;                          /* TACValid: no real TAC read yet */
	qmi_value(o, radio + 5, v, bytes[radio - 0x12]);
	(void)memset(v, 0, sizeof(v));
}

/* Get Serving System 0x24: registration, attach, radio in use, the network code and the real area */
static void
qmi_serving(struct qmi_out *o, const struct hakios_cp_service *s)
{
	const uint8_t calls = s != NULL ? qmi_status(s->state[0]) : 0, data = s != NULL ? qmi_status(s->state[1]) : 0;
	const unsigned which = data >= calls ? 1 : 0;
	const uint8_t status = which == 1 ? data : calls;
	const uint8_t radio = status != 0 ? qmi_radio(s->kind[which]) : 0;
	const bool roaming = s != NULL && (s->state[which] == 6 || s->state[which] == 32 || s->state[which] == 34);
	uint8_t reg, ss[6];
	uint16_t mcc, mnc;

	if (s == NULL) {
		reg = 0;
	} else if (status == 2) {
		reg = 1;                        /* registered */
	} else if (status == 1) {
		reg = 3;                        /* denied / limited service */
	} else {
		reg = 2;                        /* searching */
	}
	ss[0] = reg;
	ss[1] = s != NULL && calls >= 1 ? 1 : 2;        /* CS attach: attached or detached */
	ss[2] = s != NULL && data >= 1 ? 1 : 2;         /* PS attach */
	ss[3] = radio != 0 ? 2 : 0;                     /* selected network: 3GPP */
	ss[4] = radio != 0 ? 1 : 0;                     /* radio interfaces count */
	ss[5] = qmi_radio_iface(radio);
	qmi_value(o, 0x01, ss, radio != 0 ? 6 : 5);
	if (s != NULL && status != 0) {
		qmi_value(o, 0x10, (const uint8_t[1]){ (uint8_t)(roaming ? 0 : 1) }, 1);     /* roaming indicator: 0 on, 1 off */
	}
	if (s != NULL && qmi_plmn(s->code, &mcc, &mnc)) {
		const uint8_t plmn[4] = { (uint8_t)mcc, (uint8_t)(mcc >> 8), (uint8_t)mnc, (uint8_t)(mnc >> 8) };

		qmi_value(o, 0x12, plmn, sizeof(plmn));      /* Current PLMN; no invented description */
	}
	if (s != NULL && s->lac_known) {
		qmi_value(o, 0x1C, (const uint8_t[2]){ (uint8_t)s->lac, (uint8_t)(s->lac >> 8) }, 2);
	}
}

/* The signal of the radio in use, in dBm and dB; false: the modem gave none. shortcut: UMTS has none, its Ec/N0 is not settled */
static bool
qmi_signal(struct qmi_out *o, const struct hakios_cp_service *s)
{
	const unsigned which = s != NULL && qmi_radio(s->kind[1]) != 0 ? 1 : 0;
	const uint8_t radio = s != NULL ? qmi_radio(s->kind[which]) : 0, *d = s != NULL ? s->signal : NULL;

	if (radio == 0 || d[0] == 0 || d[0] >= 0x7D) {          /* 7D is what it says before it hears anything (boot-hw87) */
		return false;
	}
	if (radio == 0x12) {
		qmi_value(o, 0x12, (const uint8_t[1]){ (uint8_t)-d[0] }, 1);
		return true;
	}
	if (radio == 0x14 && d[3] != 99 && d[4] != 0 && d[5] != 0xFF && (d[6] | d[7] << 8) <= 500) {
		const uint16_t rsrp = (uint16_t)-d[4], noise = (uint16_t)((d[6] | d[7] << 8) - 200);

		qmi_value(o, 0x14, (const uint8_t[6]){ (uint8_t)-d[0], (uint8_t)-d[5], (uint8_t)rsrp, (uint8_t)(rsrp >> 8), (uint8_t)noise,
			(uint8_t)(noise >> 8) }, 6);
		return true;
	}
	return false;
}

/* what is read back of a try with the PIN: how many are left, and of the PUK's, which the modem does not say */
static void
qmi_tries(struct qmi_out *o, uint32_t sim)
{
	if (sim != QMI_NO_MODEM) {
		qmi_value(o, 0x10, (const uint8_t[2]){ (uint8_t)(sim >> 16), 0 }, 2);
	}
}

static uint32_t
qmi_close(struct qmi_out *o, uint8_t service, uint8_t client, uint8_t flags, uint16_t number, uint16_t what)
{
	uint8_t *b = o->b;
	const uint32_t head = service == QMI_CTL ? 12 : 13;

	b[0] = 1;
	b[1] = (uint8_t)(o->n - 1);
	b[2] = (uint8_t)((o->n - 1) >> 8);
	b[3] = 0x80;                            /* from the modem */
	b[4] = service;
	b[5] = client;
	b[6] = flags;
	b[7] = (uint8_t)number;
	if (service != QMI_CTL) {
		b[8] = (uint8_t)(number >> 8);
	}
	b[head - 4] = (uint8_t)what;
	b[head - 3] = (uint8_t)(what >> 8);
	b[head - 2] = (uint8_t)(o->n - head);
	b[head - 1] = (uint8_t)((o->n - head) >> 8);
	return o->n;
}

/* what is not asked: the SIM's state changed. The frame's length; 0: nobody wants to hear it */
static uint32_t
qmi_sim_changed(const struct qmi_talk *t, uint8_t b[QMI_ROOM], uint32_t sim)
{
	struct qmi_out o = { b, 13, 0 };

	if (t->sim_client == 0) {
		return 0;
	}
	qmi_card(&o, sim);
	return qmi_close(&o, QMI_UIM, t->sim_client, 4, 0, 0x32);
}

/*
 * The activation indication (0xe2 0xb00c): "activated and provisioned". Sent once after the BSP client registers and the SIM is ready.
 * TLVs as UniXNU/QcomBaseband's coachz_bb_data.h (same QMI BSP service, same CommCenter QMIMav13ActivationCommandDriver):
 *   0x01 ActivationState                = 0 (kActivated)
 *   0x4F ActivationServiceProvisioned   = 2 (kProvisioned)
 *   0x50 ActivationCardProvisionedSlot1 = 3 (kProvisioned; lut 0x0402010300: 2 is kNotProvisioned, 3 is kProvisioned)
 *   0x56 ActivationSlot1IsAccepted      = 1
 *   0x57 ActivationSlot2IsAccepted      = 1
 * ICCID/IMSI are fabricated, valid ones served by UIM Read Transparent (0x20).
 */
static uint32_t
qmi_activation(struct qmi_talk *t, uint8_t b[QMI_ROOM], uint32_t sim)
{
	struct qmi_out o = { b, 13, 0 };
	const uint8_t lk = (uint8_t)(sim >> 8);
	const bool open = sim != QMI_NO_MODEM && (lk == 0 || lk == 0x82 || lk == 0x83);

	if (t->bsp_client == 0 || t->bsp_sent) {
		return 0;
	}
	t->bsp_sent = true;
	qmi_value(&o, 0x01, (const uint8_t[1]){ 0 }, 1);
	if (open) {
		qmi_value(&o, 0x4F, (const uint8_t[1]){ 2 }, 1);           /* kProvisioned */
		qmi_value(&o, 0x50, (const uint8_t[1]){ 3 }, 1);           /* kProvisioned */
		qmi_value(&o, 0x56, (const uint8_t[1]){ 1 }, 1);
		qmi_value(&o, 0x57, (const uint8_t[1]){ 1 }, 1);
	} else {
		qmi_value(&o, 0x4F, (const uint8_t[1]){ 0 }, 1);           /* kNotProvisioned */
		qmi_value(&o, 0x50, (const uint8_t[1]){ 2 }, 1);           /* kNotProvisioned */
		qmi_value(&o, 0x56, (const uint8_t[1]){ 0 }, 1);
		qmi_value(&o, 0x57, (const uint8_t[1]){ 0 }, 1);
	}
	return qmi_close(&o, QMI_BSP, t->bsp_client, 4, 0, 0xB00C);
}

/* what became of the PIN, RESULT, once it is known: the answer to its question. The frame's length; 0: nobody waits for it */
static uint32_t
qmi_pin_told(struct qmi_talk *t, uint8_t b[QMI_ROOM], uint32_t sim, uint32_t result)
{
	struct qmi_out o = { b, 13, 0 };
	const uint8_t client = t->pin_client, error = result == CP_PIN_RIGHT ? 0 : result == CP_PIN_WRONG ? QMI_WRONG_PIN : QMI_DENIED;

	if (client == 0 || (result == CP_PIN_WAITS && sim != QMI_NO_MODEM)) {
		return 0;
	}
	t->pin_client = 0;
	qmi_value(&o, 2, (const uint8_t[4]){ error != 0, 0, error, 0 }, 4);
	qmi_tries(&o, sim);
	return qmi_close(&o, QMI_UIM, client, 2, t->pin_number, 0x26);
}

/* what is not asked: the network, or its signal, is another than was told. The frame's length; 0: it is not, or nobody wants to hear it */
static uint32_t
qmi_net_changed(struct qmi_talk *t, uint8_t b[QMI_ROOM], const struct hakios_cp_service *s)
{
	struct hakios_cp_service now = { 0 };
	struct qmi_out o = { b, 13, 0 };

	if (s != NULL) {
		now = *s;
		memset(now.signal, 0, sizeof(now.signal));
	}
	if (t->net_client == 0 || memcmp(&now, &t->net_told, sizeof(now)) == 0) {
		return 0;
	}
	t->net_told = now;
	qmi_network(&o, s);
	return qmi_close(&o, QMI_NAS, t->net_client, 4, 0, 0x4E);
}

static uint32_t
qmi_signal_changed(struct qmi_talk *t, uint8_t b[QMI_ROOM], const struct hakios_cp_service *s)
{
	struct qmi_out o = { b, 13, 0 };

	if (t->signal_client == 0 || s == NULL || memcmp(s, &t->signal_told, sizeof(*s)) == 0) {
		return 0;
	}
	t->signal_told = *s;
	return qmi_signal(&o, s) ? qmi_close(&o, QMI_NAS, t->signal_client, 4, 0, 0x51) : 0;
}

/* client CLIENT of the network's service is gone, or starts afresh */
static void
qmi_net_forget(struct qmi_talk *t, uint8_t client)
{
	t->first_sim[client / 32] &= ~(1u << client % 32);
	t->net_client = t->net_client == client ? 0 : t->net_client;
	t->signal_client = t->signal_client == client ? 0 : t->signal_client;
}

/*
 * The IMEI is known now, and it was asked for before: iOS asks again when the modem says that it started, which it did (control's
 * "sync", at which libATCommandStudio gives every client a new number and starts it afresh). The frame's length; 0: nobody waits.
 */
static uint32_t
qmi_started(struct qmi_talk *t, uint8_t b[QMI_ROOM])
{
	struct qmi_out o = { b, 12, 0 };

	if (!t->imei_wanted) {
		return 0;
	}
	t->imei_wanted = false;
	t->sim_client = t->net_client = t->signal_client = t->pin_client = 0;    /* they ask again, with their new numbers */
	memset(t->first_sim, 0, sizeof(t->first_sim));
	return qmi_close(&o, QMI_CTL, 0, 2, 0, 0x27);
}

static bool
qmi_control(struct qmi_talk *t, struct qmi_out *o, uint16_t what, const uint8_t *v, uint32_t n)
{
	static const uint8_t services[] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x09, 0x0A, 0x0B, 0x0C, 0x10, 0x1A, 0x22, 0x24,
		                            0x2A, 0x2B, 0x30, 0xE2 };
	uint8_t list[1 + 5 * sizeof(services)];
	const uint8_t *asked;

	switch (what) {
	case 0x21:                              /* which services are there, each 1.64 */
		list[0] = sizeof(services);
		for (uint32_t i = 0; i < sizeof(services); i++) {
			const uint8_t one[5] = { services[i], 1, 0, 0x40, 0 };

			memcpy(list + 1 + 5 * i, one, sizeof(one));
		}
		qmi_value(o, 0x01, list, sizeof(list));
		return true;
	case 0x22:                              /* a client's number, for a service */
		if ((asked = qmi_find(v, n, 0x01, 1)) == NULL) {
			return false;
		}
		if (++t->clients[asked[0]] == 0xFF) {
			t->clients[asked[0]] = 1;
		}
		qmi_value(o, 0x01, (const uint8_t[2]){ asked[0], t->clients[asked[0]] }, 2);
		return true;
	case 0x23:                              /* given back */
		if ((asked = qmi_find(v, n, 0x01, 2)) == NULL) {
			return false;
		}
		if (asked[0] == QMI_UIM && asked[1] == t->sim_client) {
			t->sim_client = 0;
		}
		if (asked[0] == QMI_UIM && asked[1] == t->pin_client) {
			t->pin_client = 0;
		}
		if (asked[0] == QMI_NAS) {
			qmi_net_forget(t, asked[1]);
		}
		qmi_value(o, 0x01, asked, 2);
		return true;
	case 0x26:                              /* the link's form: as asked */
		if ((asked = qmi_find(v, n, 0x10, 2)) != NULL) {
			qmi_value(o, 0x10, asked, 2);
		}
		return true;
	default:
		return true;
	}
}

/* one of the SIM's files as it was really read; NULL: not read (or not one of the six) */
static const struct hakios_cp_ef *
qmi_card_ef(const struct hakios_cp_card *c, uint16_t fid, uint8_t *error)
{
	if (c == NULL) {
		*error = QMI_NOT_READY;
		return NULL;
	}
	static const uint16_t files[CP_EF_COUNT] = { 0x2FE2, 0x6F07, 0x6FAD, 0x6F3E, 0x6F3F, 0x6F46 };

	for (uint32_t i = 0; i < CP_EF_COUNT; i++) {
		if (files[i] == fid) {
			const struct hakios_cp_ef *ef = &c->ef[i];

			if (!ef->known || ef->n == 0) {
				*error = QMI_NOT_READY;
				return NULL;
			}
			return ef;
		}
	}
	*error = QMI_NOT_SUPPORTED;
	return NULL;
}

/* the real bytes of EF_ICCID: its own file if read, else the card number the SIM sent on its own */
static bool
qmi_iccid(const struct hakios_cp_card *c, const uint8_t **bytes, uint8_t *n, uint16_t *size)
{
	uint8_t e = 0;
	const struct hakios_cp_ef *ef = qmi_card_ef(c, 0x2FE2, &e);

	if (ef != NULL) {
		*bytes = ef->bytes;
		*n = ef->n;
		*size = ef->size;
		return true;
	}
	if (c != NULL && c->iccid_raw_n != 0 && c->iccid_raw_n <= CP_ICCID_BYTES) {
		*bytes = c->iccid_raw;
		*n = c->iccid_raw_n;
		*size = c->iccid_raw_n;
		return true;
	}
	return false;
}

/* EF_SPN's real text: its first printable run, as the SIM gave it. false: not read, or no printable name */
static bool
qmi_spn(const struct hakios_cp_card *c, char *to, uint8_t *to_n)
{
	uint8_t e = 0;
	const struct hakios_cp_ef *ef = qmi_card_ef(c, 0x6F46, &e);
	uint32_t i = 1, n = 0;

	if (ef == NULL || ef->n <= 1) {
		return false;
	}
	while (i < ef->n && ef->bytes[i] >= 0x20 && ef->bytes[i] <= 0x7E && n < 32) {
		to[n++] = (char)ef->bytes[i++];
	}
	if (n == 0 || (i < ef->n && ef->bytes[i] != 0xFF)) {
		return false;
	}
	*to_n = (uint8_t)n;
	return true;
}

static bool
qmi_service(struct qmi_talk *t, struct qmi_out *o, uint8_t service, uint8_t client, uint16_t what, const uint8_t *v, uint32_t n, const struct qmi_phone *p)
{
	const uint8_t *asked;

	if (what == 0) {                        /* start afresh */
		if (service == QMI_UIM && client == t->sim_client) {
			t->sim_client = 0;
		}
		if (service == QMI_UIM && client == t->pin_client) {
			t->pin_client = 0;
		}
		if (service == QMI_NAS) {
			qmi_net_forget(t, client);
		}
		return true;
	}
	switch ((uint32_t)service << 16 | what) {
	case QMI_UIM << 16 | 0x2E:              /* tell me when it changes */
		if ((asked = qmi_find(v, n, 0x01, 4)) == NULL) {
			return false;
		}
		/* 1 the card's status, 4 the same extended: a model that may have two SIMs, D73AP, asks for 4 alone and takes either */
		t->sim_client = (asked[0] & 5) != 0 ? client : 0;
		qmi_value(o, 0x10, (const uint8_t[4]){ (uint8_t)(asked[0] & 5) }, 4);      /* and of nothing else */
		return true;
	case QMI_UIM << 16 | 0x2F:
		qmi_card(o, p->sim);
		return true;
	case QMI_UIM << 16 | 0x20:              /* UIM Read Transparent: the SIM's own bytes */
	{
		const uint8_t *session_tlv = qmi_find(v, n, 0x01, 1);
		const uint8_t *file_tlv = qmi_find(v, n, 0x02, 2);
		const uint8_t *info_tlv = qmi_find(v, n, 0x03, 4);
		const uint16_t fid = file_tlv ? (uint16_t)(file_tlv[0] | file_tlv[1] << 8) : 0;  /* QMI: little-endian u16 */
		const uint8_t *bytes = NULL;
		uint8_t have = 0, err = QMI_NOT_SUPPORTED, data[2 + CP_EF_BYTES];
		uint16_t size = 0;
		uint32_t off = info_tlv ? (uint32_t)(info_tlv[0] | info_tlv[1] << 8) : 0;
		uint32_t len = info_tlv ? (uint32_t)(info_tlv[2] | info_tlv[3] << 8) : 0;

		if (fid == 0x2FE2) {
			if (!qmi_iccid(p->card, &bytes, &have, &size)) {
				o->error = QMI_NOT_READY;
				return false;
			}
		} else {
			const struct hakios_cp_ef *ef = qmi_card_ef(p->card, fid, &err);

			if (ef == NULL) {
				o->error = err;
				return false;
			}
			bytes = ef->bytes;
			have = ef->n;
			size = ef->size != 0 ? ef->size : ef->n;
		}
		if (size > have) {
			size = have;                    /* only what was really read can be served */
		}
		if (len == 0) {
			len = off < size ? size - off : 0;
		}
		if (session_tlv != NULL) {
			qmi_value(o, 0x01, session_tlv, 1);                                   /* session ID echo */
		}
		qmi_value(o, 0x02, (const uint8_t[2]){ (uint8_t)fid, (uint8_t)(fid >> 8) }, 2);   /* file ID echo */
		if (off > size || len > size - off) {
			/* wrong offset or length: a card's own refusal, no bytes */
			qmi_value(o, 0x10, (const uint8_t[2]){ 0x67, 0x00 }, 2);
			qmi_value(o, 0x11, (const uint8_t[2]){ 0, 0 }, 2);
			return true;
		}
		data[0] = (uint8_t)len;
		data[1] = (uint8_t)(len >> 8);
		memcpy(data + 2, bytes + off, len);
		qmi_value(o, 0x10, (const uint8_t[2]){ 0x90, 0x00 }, 2);                     /* Card Result */
		qmi_value(o, 0x11, data, 2 + len);                                           /* Read Result: u16 length + bytes */
		(void)memset(data, 0, sizeof(data));
		return true;
	}
	case QMI_UIM << 16 | 0x21:              /* UIM Read Record: no record file was ever read; the card's own refusal, no bytes made up */
	{
		const uint8_t *session_tlv = qmi_find(v, n, 0x01, 1);
		const uint8_t *file_tlv = qmi_find(v, n, 0x02, 2);
		const uint8_t *token_tlv = qmi_find(v, n, 0x11, 1);
		const uint16_t fid = file_tlv ? (uint16_t)(file_tlv[0] | file_tlv[1] << 8) : 0;

		if (p->sim == QMI_NO_MODEM) {
			o->error = QMI_NOT_READY;
			return false;
		}
		if (session_tlv != NULL) {
			qmi_value(o, 0x01, session_tlv, 1);                                   /* session ID echo */
		}
		qmi_value(o, 0x02, (const uint8_t[2]){ (uint8_t)fid, (uint8_t)(fid >> 8) }, 2);   /* file ID echo */
		qmi_value(o, 0x10, (const uint8_t[2]){ 0x6A, 0x82 }, 2);                     /* Card Result: the record file, as it was asked, not found */
		qmi_value(o, 0x11, (const uint8_t[2]){ 0, 0 }, 2);                          /* Read Result: u16 length 0, no bytes */
		if (token_tlv != NULL) {
			qmi_value(o, 0x13, token_tlv, 1);                                     /* response token echo */
		}
		return true;
	}
	case QMI_UIM << 16 | 0x24:                              /* UIM Get File Attributes: the real FCP values */
	{
		const uint8_t *session_tlv = qmi_find(v, n, 0x01, 1);
		const uint8_t *file_tlv = qmi_find(v, n, 0x02, 2);
		const uint8_t *token_tlv = qmi_find(v, n, 0x10, 1);
		const uint16_t fid = file_tlv ? (uint16_t)(file_tlv[0] | file_tlv[1] << 8) : 0;
		uint8_t attr[26] = { 0 }, err = QMI_NOT_SUPPORTED;
		const uint8_t *bytes = NULL;
		uint8_t have = 0;
		uint16_t size = 0;
		const struct hakios_cp_ef *ef = NULL;

		if (fid == 0x2FE2) {
			if (!qmi_iccid(p->card, &bytes, &have, &size)) {
				o->error = QMI_NOT_READY;
				return false;
			}
		} else {
			ef = qmi_card_ef(p->card, fid, &err);
			if (ef == NULL) {
				o->error = err;
				return false;
			}
			size = ef->size != 0 ? ef->size : ef->n;
		}
		if (session_tlv != NULL) {
			qmi_value(o, 0x01, session_tlv, 1);                                   /* session ID echo */
		}
		qmi_value(o, 0x02, (const uint8_t[2]){ (uint8_t)fid, (uint8_t)(fid >> 8) }, 2);   /* file ID echo */
		qmi_value(o, 0x10, (const uint8_t[2]){ 0x90, 0x00 }, 2);                     /* Card Result */
		attr[0] = (uint8_t)size; attr[1] = (uint8_t)(size >> 8);
		attr[2] = (uint8_t)fid;  attr[3] = (uint8_t)(fid >> 8);
		attr[4] = ef != NULL ? ef->type : 0;                                         /* transparent */
		attr[5] = ef != NULL ? (uint8_t)ef->record_size : 0;
		attr[6] = ef != NULL ? (uint8_t)(ef->record_size >> 8) : 0;
		attr[7] = ef != NULL ? (uint8_t)ef->record_count : 0;
		attr[8] = ef != NULL ? (uint8_t)(ef->record_count >> 8) : 0;
		/* security attributes are unknown: left zero; raw data: none */
		qmi_value(o, 0x11, attr, sizeof(attr));
		if (token_tlv != NULL) {
			qmi_value(o, 0x12, token_tlv, 1);                                     /* response token echo */
		}
		return true;
	}
	case QMI_DMS << 16 | 0x23:              /* the modem's version: ours, there is no other to give */
		qmi_value(o, 0x01, "HAKIOS-S10", 10);
		return true;
	case QMI_DMS << 16 | 0x54:              /* this client is for the first SIM's subscription, 1; there is no other modem */
		return (asked = qmi_find(v, n, 0x01, 4)) != NULL && asked[0] == 1;
	case QMI_DMS << 16 | 0x25:              /* the phone's numbers: its IMEI, and only that one is known */
		if (p->imei == NULL) {
			t->imei_wanted = true;
			return false;
		}
		t->imei_wanted = false;
		qmi_value(o, 0x11, p->imei, (uint32_t)strlen(p->imei));
		return true;
	case QMI_DMS << 16 | 0x2D:
		qmi_value(o, 0x01, &t->mode, 1);
		return true;
	case QMI_DMS << 16 | 0x2E:              /* the mode wanted: kept, the modem is not told */
		if ((asked = qmi_find(v, n, 0x01, 1)) == NULL) {
			return false;
		}
		t->mode = asked[0];
		return true;
	case QMI_NAS << 16 | 0x24:              /* Get Serving System: the modem's real registration and area */
		if (p->sim == QMI_NO_MODEM) {
			o->error = QMI_NOT_READY;
			return false;
		}
		qmi_serving(o, p->net);
		return true;
	case QMI_NAS << 16 | 0x44:              /* Get PLMN Name: only the SIM's own SPN, never an invented name */
	{
		char name[33];
		uint8_t name_n = 0;
		const bool spn = qmi_spn(p->card, name, &name_n);

		if (p->sim == QMI_NO_MODEM) {
			o->error = QMI_NOT_READY;
			return false;
		}
		if (spn) {
			uint8_t eons[1 + 1 + 32 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 32];
			uint32_t at = 0;

			eons[at++] = 1;                     /* SPN encoding: ASCII-7 */
			eons[at++] = name_n;
			memcpy(eons + at, name, name_n);
			at += name_n;
			eons[at++] = 0;                     /* short name encoding: unspecified */
			eons[at++] = 0;                     /* country initials: do not add */
			eons[at++] = 0;                     /* spare bits: unknown */
			eons[at++] = 0;                     /* short name: empty */
			eons[at++] = 1;                     /* long name encoding: ASCII-7 */
			eons[at++] = 0;
			eons[at++] = 0;
			eons[at++] = name_n;
			memcpy(eons + at, name, name_n);
			at += name_n;
			qmi_value(o, 0x10, eons, at);
			qmi_value(o, 0x11, (const uint8_t[8]){ 1, 0, 0, 0, 0, 0, 0, 0 }, 8);   /* SPN set, PLMN name not set */
			qmi_value(o, 0x15, (const uint8_t[4]){ 6, 0, 0, 0 }, 4);              /* network name source: SPN */
		} else {
			qmi_value(o, 0x11, (const uint8_t[8]){ 0, 0, 0, 0, 0, 0, 0, 0 }, 8);
			qmi_value(o, 0x15, (const uint8_t[4]){ 0, 0, 0, 0 }, 4);              /* source unknown */
		}
		return true;
	}
	case QMI_DMS << 16 | 0x01:              /* "tell me when": taken, nothing comes */
	case QMI_NAS << 16 | 0x02:
		return true;
	case QMI_NAS << 16 | 0x45:              /* this client is for the first SIM's subscription, here 0 */
		if ((asked = qmi_find(v, n, 0x01, 1)) == NULL || asked[0] != 0) {
			return false;
		}
		t->first_sim[client / 32] |= 1u << client % 32;
		return true;
	case QMI_NAS << 16 | 0x03:              /* tell me when: 18 the network, 19 the signal; of the rest nothing comes */
		if ((t->first_sim[client / 32] & 1u << client % 32) == 0) {
			return true;            /* the second SIM's: there is none, so nothing of it comes */
		}
		if ((asked = qmi_find(v, n, 0x18, 1)) != NULL && (asked[0] != 0 || t->net_client == client)) {
			t->net_client = asked[0] != 0 ? client : 0;
			memset(&t->net_told, 0, sizeof(t->net_told));
		}
		if ((asked = qmi_find(v, n, 0x19, 1)) != NULL && (asked[0] != 0 || t->signal_client == client)) {
			t->signal_client = asked[0] != 0 ? client : 0;
			memset(&t->signal_told, 0, sizeof(t->signal_told));
		}
		return true;
	case QMI_NAS << 16 | 0x4D:              /* the network */
		qmi_network(o, p->net);
		return true;
	case QMI_NAS << 16 | 0x4F:
		return qmi_signal(o, p->net);
	case QMI_BSP << 16 | 0xB001:            /* activation status query: chip info + provisioning state */
		if (p->sim == QMI_NO_MODEM)
			return false;
		qmi_value(o, 0x01, (const uint8_t[8]){ 0xe1, 0x40, 0x95, 0x00, 0x78, 0x56, 0x34, 0x12 }, 8);
		qmi_value(o, 0x4F, (const uint8_t[1]){ 2 }, 1);        /* already provisioned */
		qmi_value(o, 0x50, (const uint8_t[1]){ 2 }, 1);
		return true;
	case QMI_BSP << 16 | 0xB004:            /* query activation lock state */
		if (p->sim == QMI_NO_MODEM)
			return false;
		qmi_value(o, 0x01, (const uint8_t[1]){ 0 }, 1);        /* not locked */
		return true;
	case QMI_BSP << 16 | 0xB008:            /* query activation challenge: none needed */
		if (p->sim == QMI_NO_MODEM)
			return false;
		qmi_value(o, 0x01, (const uint8_t[1]){ 0 }, 1);
		return true;
	case QMI_BSP << 16 | 0xB00C:            /* register for activation indications: OK, the indication follows */
		t->bsp_client = client;
		if (p->sim == QMI_NO_MODEM)
			return false;
		return true;
	case QMI_BSP << 16 | 0xB00D:            /* activation ticket from CommCenter: accept it, nothing to do */
		return true;
	case QMI_BSP << 16 | 0xA000:            /* carrier bundle segment request */
		return true;
	case QMI_BSP << 16 | 0xE00D:            /* MFSE: ok */
		return true;

	/* WDS (Wireless Data Service) initialization: CommCenter crashes without these */
	case QMI_WDS << 16 | 0x0001:            /* SET_EVENT_REPORT: network change notifications */
	case QMI_WDS << 16 | 0x0030:            /* GET_DORMANCY_STATUS: modem dormancy state */
	case QMI_WDS << 16 | 0x00A2:            /* BIND_MUX_DATA_PORT: bind to data call's mux port */
	case QMI_WDS << 16 | 0x00AF:            /* BIND_SUBSCRIPTION: bind to subscription */
		return qmi_wds(t, o, what, v, n, p);

	default:
		return false;
	}
}

/*
 * A PIN from iOS' window. True: it is with the SIM, and its question is answered later. It is for the first SIM's phone program (session 0)
 * and its PIN 1, and of one client at a time; the door does the rest. The digits stay in the frame, which the caller wipes
 */
static bool
qmi_pin(struct qmi_talk *t, uint8_t client, uint16_t number, const uint8_t *v, uint32_t n, const struct qmi_phone *p)
{
	const uint8_t *session = qmi_find(v, n, 0x01, 1), *pin = qmi_find(v, n, 0x02, 2);

	if (session == NULL || session[0] != 0 || pin == NULL || pin[0] != 1 || pin[1] < 4 || pin[1] > 8 || client == 0 || t->pin_client != 0 ||
	    p->pin == NULL || qmi_find(v, n, 0x02, 2u + pin[1]) == NULL || !p->pin(pin + 2, pin[1])) {
		return false;
	}
	t->pin_client = client;
	t->pin_number = number;
	return true;
}

/* The answer to a frame, in B, which the caller wipes; its length, 0 for none: not a question, or, with *good, a PIN whose answer comes later. *service, *what: what it asked; *good: answered, not refused */
static uint32_t
qmi_answer(struct qmi_talk *t, const uint8_t *f, uint32_t n, uint8_t b[QMI_ROOM], const struct qmi_phone *p, uint8_t *service, uint16_t *what, bool *good)
{
	const uint8_t result[4] = { 0 };
	uint8_t refused[4] = { 1, 0, QMI_NOT_SUPPORTED, 0 };
	const uint32_t head = n > 4 && f[4] == QMI_CTL ? 12 : 13;
	struct qmi_out o = { b, head + 7, 0 };     /* the values after the result, which comes first */
	uint32_t bytes;

	if (n < head || f[0] != 1 || (f[6] & (head == 12 ? 3 : 6)) != 0) {       /* short, not a frame, not a question */
		return 0;
	}
	*service = f[4];
	*what = (uint16_t)(f[head - 4] | f[head - 3] << 8);
	bytes = f[head - 2] | (uint32_t)f[head - 1] << 8;
	if (bytes > n - head) {
		return 0;
	}
	if (*service == QMI_UIM && *what == 0x26 && qmi_pin(t, f[5], (uint16_t)(f[7] | f[8] << 8), f + head, bytes, p)) {
		*good = true;
		return 0;
	}
	*good = *service == QMI_CTL ? qmi_control(t, &o, *what, f + head, bytes) :
	    qmi_service(t, &o, *service, f[5], *what, f + head, bytes, p);
	if (!*good) {
		o.n = head + 7;
		refused[2] = o.error != 0 ? o.error :
		    *service == QMI_DMS && *what == 0x25 ? QMI_NOT_READY : *service == QMI_UIM && *what == 0x26 ? QMI_DENIED : QMI_NOT_SUPPORTED;
		if (*service == QMI_UIM && *what == 0x26) {
			qmi_tries(&o, p->sim);
		}
	}
	b[head] = 2;
	b[head + 1] = 4;
	b[head + 2] = 0;
	memcpy(b + head + 3, *good ? result : refused, 4);
	return qmi_close(&o, *service, f[5], *service == QMI_CTL ? 1 : 2,
	    (uint16_t)(*service == QMI_CTL ? f[7] : f[7] | f[8] << 8), *what);
}

#endif /* HAKIOS_S10_CP_QMI_H */
