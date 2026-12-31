/*
 * What the Galaxy S10's modem last said of the network, from its driver (drivers/board/s10_cp.c) to iOS' own telephony
 * (drivers/iokit/BoardBaseband.cpp), in the modem's own numbers. It names the operator: never logged, and wiped by who reads it.
 */
#ifndef HAKIOS_S10_CP_SHARE_H
#define HAKIOS_S10_CP_SHARE_H

#include <stdbool.h>
#include <stdint.h>

struct hakios_cp_service {
	uint8_t kind[2], state[2];      /* the radio and the registration, for calls and for data; state 0: not said */
	char code[7];                   /* the network heard, 5 or 6 digits; empty: not said */
	uint8_t signal[8];              /* its message 07 06: -dBm, -, -, LTE there (not 99), -rsrp, -rsrq, noise ratio */
	uint16_t lac;                   /* its area, from 08 03; real */
	bool lac_known;                 /* true only when the modem said a non-zero one */
};

/* Of the PIN that iOS' own window gave: what became of it */
enum hakios_cp_pin { CP_PIN_NONE, CP_PIN_WAITS, CP_PIN_RIGHT, CP_PIN_WRONG, CP_PIN_NOT_SENT, CP_PIN_UNKNOWN };

#endif /* HAKIOS_S10_CP_SHARE_H */
