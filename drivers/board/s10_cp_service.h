/*
 * What the Galaxy S10's modem says of the network, kept for iOS' own telephony (drivers/iokit/BoardBaseband.cpp): registration,
 * the network's code, signal. Included by s10_cp_ipc.h. In memory only, wiped with the modem's end, never logged.
 *
 * The messages, from this phone's libsec-ril.so (read as data, nothing copied): IpcRxNetRegState (08 05: radio, domain 2 calls 3 data,
 * state), IpcRxNetServingNetworkGsm (08 03: state, radio, the code, '#' after 5 digits), ConvertIpcToRssiBaseInfo (07 06).
 */
#ifndef HAKIOS_S10_CP_SERVICE_H
#define HAKIOS_S10_CP_SERVICE_H

static struct {
	uint32_t turn;                          /* odd: being changed */
	struct hakios_cp_service now;
} cp_service;

static void
cp_service_set(const struct hakios_cp_service *to)
{
	__atomic_fetch_add(&cp_service.turn, 1, __ATOMIC_ACQ_REL);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	cp_service.now = *to;
	__atomic_fetch_add(&cp_service.turn, 1, __ATOMIC_RELEASE);
}

/* the talk's thread alone */
static void
cp_service_told(const struct cp_ipc *m)
{
	struct hakios_cp_service s = cp_service.now;
	const uint8_t *d = m->data;

	if (m->type != 2 && m->type != 3) {
		return;
	}
	if (m->group == 8 && m->index == 5 && m->n >= 3 && (d[1] == 2 || d[1] == 3)) {
		s.kind[d[1] - 2] = d[0];
		s.state[d[1] - 2] = d[2];
	} else if (m->group == 8 && m->index == 3 && m->n >= 9) {
		uint32_t n = 0;

		memset(s.code, 0, sizeof(s.code));
		while (n < 6 && d[3 + n] >= '0' && d[3 + n] <= '9') {
			n++;
		}
		if (n >= 5) {
			memcpy(s.code, d + 3, n);
		}
		if (m->n >= 11) {               /* data[9..10]: the area, low byte first; 0: the modem did not give one */
			const uint16_t lac = (uint16_t)(d[9] | (uint16_t)d[10] << 8);

			s.lac = lac;
			s.lac_known = lac != 0;
		} else {
			s.lac = 0;
			s.lac_known = false;
		}
	} else if (m->group == 7 && m->index == 6 && m->n >= sizeof(s.signal)) {
		memcpy(s.signal, d, sizeof(s.signal));
	} else {
		return;
	}
	cp_service_set(&s);
	cp_wipe(&s, sizeof(s));
}

/* the modem is off */
static void
cp_service_end(void)
{
	cp_service_set(&(const struct hakios_cp_service){ 0 });
}

/* False: it is being changed just now, and TO is empty */
static bool
cp_service_give(struct hakios_cp_service *to)
{
	for (unsigned i = 0; i < 100; i++) {
		const uint32_t turn = __atomic_load_n(&cp_service.turn, __ATOMIC_ACQUIRE);

		*to = cp_service.now;
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (turn % 2 == 0 && __atomic_load_n(&cp_service.turn, __ATOMIC_RELAXED) == turn) {
			return true;
		}
		cp_wait_ms(1);                  /* the talk's thread is stopped in the middle of it */
	}
	cp_wipe(to, sizeof(*to));
	return false;
}

#endif /* HAKIOS_S10_CP_SERVICE_H */
