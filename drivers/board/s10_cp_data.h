/*
 * One mobile data connection on the Galaxy S10: the four messages that ask for it, and the modem's answer with an IPv4 address.
 * Included by s10_cp_ipc.h.
 *
 * Every byte from this phone's libsec-ril.so (read as data, nothing copied): IpcTxSetLteAttachProfile, IpcTxPsAttach,
 * IpcTxDefinePdpContext, IpcTxSetPdpContext, IpcRxIpConfiguration, HandleIpAddr, IpcRxGprsCallStatus, IpcRxNetRegState. Their lengths
 * are the Galaxy S20's, and so are the order and the connection's number, 2 (Jesvi, tools/cellular/live-modem.c, MIT).
 *
 * In the library's order (DataCallManager::DoSetInitialAttachApn, OnSetLteAttachProfileDone): the attach's APN and the attach do not wait
 * for a registration. On 4G they are what registers: without them this phone's modem stayed at state 7, limited service (boot-hw79). Then
 * the connection, once registered at home.
 *
 * Each asked once, and never abroad: roaming can cost money. So the attach waits until the network heard is of the SIM's own country, the
 * first three digits of both codes, or the modem says that it is at home; the connection for the latter only. The APN comes from the
 * carrier's settings on the phone (userland/cellular), or from the owner; neither it, nor its user and password, nor the address are ever logged.
 * shortcut: a connection that the network ends is not asked for again; do so, further and further apart, once one has been held
 */
#ifndef HAKIOS_S10_CP_DATA_H
#define HAKIOS_S10_CP_DATA_H

#define CP_APN_MOST     100u            /* the library takes 101; one 0 behind it */
#define CP_USER_MOST    100u
#define CP_PASS_MOST    32u             /* of the attach message */
#define CP_GIVEN_MOST   (CP_APN_MOST + 1 + CP_USER_MOST + 1 + CP_PASS_MOST + 2)
#define CP_DATA_CID     2u
#define CP_IPV4         2u              /* DataProtocol 1; 5 is IPv6, 6 both */
#define CP_IP_BYTES     0x9Au           /* of 0d 09, up to the MTU */

struct cp_session {
	uint8_t address[4], dns1[4], dns2[4];   /* in the network's order */
	uint16_t mtu;
};

struct cp_apn {
	char apn[CP_APN_MOST + 1], user[CP_USER_MOST + 1], password[CP_PASS_MOST + 1];
	uint8_t auth;                           /* 0 none, 1 PAP, 2 CHAP: the library's 1 and 2; its 3, "either", is sent as 1 */
};

enum cp_given { APN_NONE, APN_WRITTEN, APN_SET, APN_USED };

static struct cp_data {
	struct cp_apn apn;
	uint32_t given;                         /* enum cp_given; the sysctl's thread and the talk's both change it, by compare and swap */
	bool looked, attached, asked;           /* once each: cp_data_ask()'s settings, the attach, the connection */
	bool home, abroad, up;
	bool attach_only;                       /* iOS' own telephony is there (s10_cell): the modem registers by itself, nothing is asked of it */
	char network[5];                        /* the operator's code of the network heard, its first digits; never logged */
	struct cp_session session;
} cp_data;

/* "APN", or "APN\nuser\npassword\nP" (PAP) or "...\nC" (CHAP). False: not that, and nothing changes */
static bool
cp_apn_read(const char *text, struct cp_apn *a)
{
	char *const to[] = { a->apn, a->user, a->password };
	static const uint32_t most[] = { CP_APN_MOST, CP_USER_MOST, CP_PASS_MOST };

	memset(a, 0, sizeof(*a));
	for (unsigned part = 0; part < 3; part++) {
		for (uint32_t n = 0; *text != 0 && *text != '\n'; text++, n++) {
			const char c = *text;

			if (n == most[part] || c < ' ' || c > '~' || (part == 0 && !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
			    (c >= '0' && c <= '9') || c == '.' || c == '-'))) {
				return false;
			}
			to[part][n] = c;
		}
		if (*text == 0) {
			return part == 0 && a->apn[0] != 0;
		}
		text++;
	}
	a->auth = text[0] == 'P' ? 1 : text[0] == 'C' ? 2 : 0;
	return a->apn[0] != 0 && a->auth != 0 && text[1] == 0;
}

/* 0, or why not: EINVAL, or EBUSY once a connection was asked for with the one before */
static int
cp_apn_set(const char *text)
{
	struct cp_apn a;
	const bool good = cp_apn_read(text, &a);
	int error = good ? 0 : EINVAL;

	if (good) {
		if (__sync_bool_compare_and_swap(&cp_data.given, APN_NONE, APN_WRITTEN) ||
		    __sync_bool_compare_and_swap(&cp_data.given, APN_SET, APN_WRITTEN)) {
			cp_data.apn = a;
			(void)__sync_bool_compare_and_swap(&cp_data.given, APN_WRITTEN, APN_SET);
		} else {
			error = EBUSY;
		}
	}
	cp_wipe(&a, sizeof(a));
	return error;
}

/* The messages in their order, 0 to 3; m holds 0x151 bytes. Their length */
static uint32_t
cp_data_message(unsigned step, const struct cp_apn *a, uint8_t *m)
{
	static const struct { uint16_t length; uint8_t index, first; } message[] = { { 0x151, 0x14, 1 }, { 0xA, 3, 1 }, { 0x95, 1, 1 }, { 0xF8, 4, 1 } };
	uint32_t length;

	length = message[step].length;
	memset(m, 0, length);
	m[0] = (uint8_t)length;
	m[1] = (uint8_t)(length >> 8);
	m[4] = 0x0D;
	m[5] = message[step].index;
	m[6] = 3;
	m[7] = message[step].first;
	if (step == 1) {                        /* attach */
		return length;
	}
	m[8] = step == 0 ? 1 : CP_DATA_CID;     /* 1: the attach's own connection */
	if (step != 3) {                        /* 3 names a connection that 2 defined */
		m[9] = CP_IPV4;
		memcpy(m + 10, a->apn, strlen(a->apn));
	}
	if (step == 0) {
		m[0x14F] = CP_IPV4;             /* abroad */
	}
	if (a->auth != 0 && step != 2) {
		memcpy(m + (step == 0 ? 0x86 : 0xD), a->user, strlen(a->user));
		memcpy(m + (step == 0 ? 0xEA : 0x71), a->password, strlen(a->password));
		m[step == 0 ? 0x14E : 0xF5] = a->auth;
		if (step == 3) {                /* which of the three are there */
			m[9] = 0x10 | (a->user[0] != 0 ? 1 : 0) | (a->password[0] != 0 ? 2 : 0);
		}
	}
	return length;
}

/* the modem's 0d 09. False: not an IPv4 address of ours */
static bool
cp_session_read(const struct cp_ipc *m, struct cp_session *s)
{
	static const uint8_t none[4];
	const uint8_t *d = m->data;

	if (m->group != 0x0D || m->index != 9 || m->type != 3 || m->n < CP_IP_BYTES || d[0] != CP_DATA_CID || (d[1] & 1) == 0 ||
	    memcmp(d + 3, none, 4) == 0) {
		return false;
	}
	memcpy(s->address, d + 3, 4);
	memcpy(s->dns1, d + 7, 4);
	memcpy(s->dns2, d + 11, 4);
	s->mtu = (uint16_t)(d[0x98] | d[0x99] << 8);
	if ((d[2] & 1u << 5) == 0 || s->mtu < 576 || s->mtu > 1500) {   /* bit 13: it says one; the library's own else */
		s->mtu = 1500;
	}
	return true;
}

static void
cp_data_told(struct cp_link *l, uint32_t t, const struct cp_ipc *m)
{
	if (cp_data.up && m->group == 0x0D && m->index == 0x10 && m->type == 3 && m->n >= 2 && m->data[0] == CP_DATA_CID && m->data[1] != 1 &&
	    m->data[1] != 0x0A && m->data[1] != 0x0B) {     /* the library: every other state is "disconnected" */
		cp_data.up = false;
		cp_say("s10_cp: data: %u ms: the connection has ended\n", t);
		cp_carry(l, NULL);
	} else if (m->group == 8 && m->index == 5 && m->n >= 3 && m->data[1] == 3) {   /* registered for data: 2 at home, 6 abroad */
		cp_data.home = m->data[2] == 2;
		cp_data.abroad = m->data[2] == 6;
	} else if (m->group == 8 && m->index == 3 && m->n >= 9) {       /* IpcRxNetServingNetworkGsm: state, kind, then the code */
		bool good = true;

		for (unsigned i = 0; i < sizeof(cp_data.network); i++) {
			good = good && m->data[3 + i] >= '0' && m->data[3 + i] <= '9';
		}
		if (good) {
			memcpy(cp_data.network, m->data + 3, sizeof(cp_data.network));
		} else {
			memset(cp_data.network, 0, sizeof(cp_data.network));
		}
	} else if (cp_session_read(m, &cp_data.session)) {
		cp_data.up = true;
		cp_say("s10_cp: data: %u ms: the network gave an IPv4 address (not shown) and %s name server, MTU %u\n", t,
		    (cp_data.session.dns1[0] | cp_data.session.dns2[0]) != 0 ? "a" : "NO", cp_data.session.mtu);
		cp_carry(l, &cp_data.session);
	}
}

/* the network heard is of the SIM's own country. shortcut: a country with several codes counts as several; list them when one needs it */
static bool
cp_data_country(void)
{
	return cp_data.network[0] != 0 && cp_card.give.code[0] != 0 && memcmp(cp_data.network, cp_card.give.code, 3) == 0;
}

static bool
cp_data_send(struct cp_link *l, unsigned from, unsigned to)
{
	uint8_t m[0x151];

	for (unsigned step = from; step < to; step++) {
		const uint32_t n = cp_data_message(step, &cp_data.apn, m);

		m[2] = ++l->number;
		if (!cp_send(l, CH_IPC0, m, n)) {
			cp_say("s10_cp: data: message %u does not go\n", step);
			return false;
		}
	}
	return true;
}

/* the network heard, and once three settings of the modem's that are only read: networks allowed, automatic choice, domain */
static bool
cp_data_ask(struct cp_link *l)
{
	const bool first = !cp_data.looked;

	cp_data.looked = true;
	return cp_ask(l, 8, 3, NULL, 0) && (!first || (cp_ask(l, 8, 0x0A, NULL, 0) && cp_ask(l, 8, 2, NULL, 0) && cp_ask(l, 8, 8, NULL, 0)));
}

/* every ms of the talk once the modem is on, when the owner asked for data */
static void
cp_data_step(struct cp_link *l, uint32_t t)
{
	/*
	 * The modem registers by itself once the SIM is open (boot-hw99: home, both domains, before any attach of ours was
	 * asked for); the Samsung attach profile, asked for only beside iOS' own telephony (en1), DETACHED it again when it
	 * came late, after the registration, and the re-attach never succeeded: with s10_cell, nothing is asked of it.
	 */
	if (!cp_data.attach_only && !cp_data.attached && !cp_data.abroad && (cp_data.home || cp_data_country()) &&
	    __sync_bool_compare_and_swap(&cp_data.given, APN_SET, APN_USED)) {
		cp_data.attached = true;
		if (!cp_data_send(l, 0, 2)) {
			return;
		}
		cp_say("s10_cp: data: %u ms: the attach asked for, once; the network heard is %s\n", t, !cp_data_country() ? "the modem's home" :
		    memcmp(cp_data.network, cp_card.give.code, 5) == 0 ? "the SIM's own" : "another of its country");
		return;
	}
	if (cp_data.attached && !cp_data.asked && cp_data.home && !cp_data.attach_only) {
		cp_data.asked = true;
		if (cp_data_send(l, 2, 4)) {
			cp_say("s10_cp: data: %u ms: a connection asked for, once\n", t);
		}
	}
}

#endif /* HAKIOS_S10_CP_DATA_H */
