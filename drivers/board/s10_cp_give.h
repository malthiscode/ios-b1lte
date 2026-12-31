/*
 * What the Galaxy S10's modem driver hands to our small daemon, userland/cellular, and to nobody else: two structures, read by root
 * through sysctls that no listing shows. Plain C, included by both sides. None of it goes to a log, on either side.
 */
#ifndef HAKIOS_S10_CP_GIVE_H
#define HAKIOS_S10_CP_GIVE_H

#include <stdint.h>

#define CP_GIVE_VERSION 2u
#define CP_GID_BYTES    16u
#define CP_GID_UNKNOWN  0xFFu
#define CP_ICCID_DIGITS 20u             /* the whole card number, as its 10 BCD bytes hold it */
#define CP_ICCID_BYTES  10u
#define CP_IMSI_DIGITS  15u
#define CP_EF_COUNT     6u              /* the real files read from the card: 2FE2, 6F07, 6FAD, 6F3E, 6F3F, 6F46 */
#define CP_EF_BYTES     64u             /* enough for each of them as it is kept */
#define CP_TEXT_BYTES   255u

/* one file as the SIM gave it: its size (from its FCP), its bytes, and whether all of it was really read */
struct hakios_cp_ef {
	uint16_t fid;
	uint8_t known;                          /* 1: bytes are the card's own */
	uint8_t type;                           /* 0: transparent (the files kept here) */
	uint16_t size;                          /* bytes, as the card's FCP said */
	uint16_t record_size, record_count;     /* 0: transparent */
	uint8_t n;                              /* bytes read into bytes[] */
	uint8_t bytes[CP_EF_BYTES];
};

/* kern.hakios.cp_card: what a carrier's settings are chosen by, and what iOS' UIM reads. EBUSY until the SIM has said it */
struct hakios_cp_card {
	uint32_t version;
	uint8_t code_digits;                    /* 5 or 6, how many of code are the operator's; 0: the SIM did not say */
	uint8_t gid_n[2];                       /* bytes of its groups 1 and 2; 0: it has none; CP_GID_UNKNOWN: it did not say */
	uint8_t gid[2][CP_GID_BYTES];
	char code[7];                           /* country and network. Empty: the SIM did not say */
	char iccid[CP_ICCID_DIGITS + 1];        /* its card's number, every digit the SIM gave */
	/* appended for version 2: the real values the SIM gave, never invented */
	uint8_t imsi_n;                         /* digits in imsi; 0: the SIM did not say */
	char imsi[CP_IMSI_DIGITS + 1];
	uint8_t iccid_raw_n;                    /* EF_ICCID content bytes in iccid_raw */
	uint8_t iccid_raw[CP_ICCID_BYTES];
	struct hakios_cp_ef ef[CP_EF_COUNT];
};

/* kern.hakios.cp_text: the oldest text that is not kept yet; EBUSY: none. Its number written back: it is kept, tell the network */
struct hakios_cp_text {
	uint32_t version, number;
	uint8_t kind, reference, n;
	uint8_t bytes[CP_TEXT_BYTES];           /* the centre's number, then the text's own bytes, as the modem gave them */
};

#endif /* HAKIOS_S10_CP_GIVE_H */
