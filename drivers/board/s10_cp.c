/*
 * The Galaxy S10's modem (Samsung calls it the CP: a Shannon 5000 on the Exynos 9820's own die), then its first
 * start. Boot-arg s10_cp=N:
 *
 *   0 (default)  nothing read
 *   1            on sysctl kern.hakios.cp=1, in the log: is the modem on (the PMU), what its mailbox says, does its
 *                memory meet any of ours, the RADIO partition's table and whether each section is whole (CRC); then,
 *                last because EL3 could refuse it, whether what S-Boot left in the modem's memory is still that firmware
 *   2            also, on kern.hakios.cp=2: the modem's program (MAIN) and its voice part (VSS) copied from RADIO to where
 *                they run in its memory, and read back by CRC. Only with the modem off, that memory apart from ours and
 *                still, and both sections good in RADIO. EL3 may refuse the first write and restart the phone; a restart
 *                undoes all of it
 *   3            also, on kern.hakios.cp=3, once per start of the phone: all its sections but its settings (NV, whose place is
 *                cleared), then the modem STARTED, listened to until its first message or for 7 s, and switched off
 *                (s10_cp_start.h). It could transmit in that time. Nothing is answered to it; a watchdog switches it off
 *                after 15 s
 *   4            also, on kern.hakios.cp=4, in place of 3 and once too: past its boot code, by the two boot words that Samsung's
 *                own starter says, then the handshake up to the message before INIT_END, which is never said here; its
 *                requests for files answered from memory (s10_cp_ipc.h); off after half a minute at most, by the watchdog after 45 s
 *   5            also, on kern.hakios.cp=5, the modem not touched: its settings, nv_data.bin, read out of EFS into memory, their
 *                sum checked, and forgotten (s10_cp_efs.h). They hold the calibration and the IMEI: nothing of them is said
 *   6            also, on kern.hakios.cp=6, in place of 3 and 4: with those settings, INIT_END said and the modem listened to
 *                for 20 s. IT TRANSMITS as it does under Android, if it does as the Galaxy S20's. Nothing is asked of it
 *   7            also, on kern.hakios.cp=7, in place of 6: for a minute, and asked for the SIM's state, its PIN's tries and its registration
 *   8            also, on kern.hakios.cp=8, in place of 7: for five minutes, and one PIN, typed by the owner in our app SIM PIN
 *                (userland/sim-pin), given to the SIM when it asks for one and has 3 tries left (s10_cp_sim.h)
 *   9            also, on kern.hakios.cp=9, in place of 8: the 4G attach, on a network of the SIM's own country, then, once
 *                registered at home, never abroad, one mobile data connection asked for on the APN of kern.hakios.cp_apn (s10_cp_data.h),
 *                its packets carried by en1 (s10_cp_net.h, cell.c): what iOS sends goes out
 *   10           also, on kern.hakios.cp=10, in place of 9: the same without an end; kern.hakios.cp=0 switches the modem off, at
 *                any level from 4. Refused where iOS may sleep by itself (syssleep=1 or 3)
 *
 * With s10_cell (iOS' own telephony) 9 and 10 only attach: no connection is asked for and en1 is not used.
 *
 * With 9 and 10 the SIM is also asked, once it is open, whose it is (s10_cp_card.h), and root's cellular (userland/cellular) chooses the
 * APN from iOS' own carrier settings. Texts are taken only after kern.hakios.cp_sms=1 (s10_cp_text.h); that daemon keeps them.
 *
 * Without 3 no register is written, no secure call made and the modem not started. No partition is ever written: what the modem
 * writes in its settings is kept in memory and lost. Without 5 EFS is not opened; SEC_EFS and CPEFS never are.
 *
 * Facts from Samsung's modem_v1, mcu_ipc and cal-if (LineageOS android_kernel_samsung_exynos9820, GPL-2.0: read as data,
 * nothing copied) and from the phone's own device tree. The way on: Documentation/s10-modem-plan.md.
 */
#include <kern/kalloc.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <libkern/crc.h>
#include <libkern/crypto/md5.h>
#include <libkern/libkern.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/board/input.h>
#include <sys/board/ipa.h>
#include <sys/errno.h>
#include <sys/kauth.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/ubc.h>
#include <sys/systm.h>
#include "kernel.h"
#include "board.h"
#include "log.h"
#include "s10_cp_calc.h"
#include "s10_i2c.h"
#include "time.h"

extern void hakios_s10_cp_init(void);
extern unsigned long gPhysBase, gPhysSize;     /* osfmk/arm64/arm_vm_init.c: the memory this kernel manages */

#define PMU_PA          0x15860000ull
#define MAILBOX_PA      0x15920000ull
#define AP2CP_CFG_PA    0x15020000ull   /* the device tree's ap2cp_cfg_addr */
#define WINDOW_PA       0xF0000000ull   /* the device tree's modem_if */
#define WINDOW_BYTES    0xB900000u
#define FIRMWARE_BYTES  0x8000000u      /* of it, the modem's own memory (0x7800000) and VSS: what is loaded goes there */
#define LOG_BYTES       0x2000000u      /* cp_ram_logging, right behind the window */
#define SPARE_PA        0xD0000000ull   /* modem_spare, the map's ZMC */
#define SPARE_BYTES     0x1600000u
#define IPC_AT          0xB200000u
#define CHUNK           (1u << 20)
/* shortcut: this very phone's (androidboot.revision, lcdtype in S-Boot's command line); read them for another S10 */
#define PHONE_REVISION  26u
#define PHONE_PANEL     0xA10013u

enum cp_block { CP_PMU, CP_BOX, CP_CFG, CP_IPC, CP_BLOCKS };
static volatile uint8_t *block[CP_BLOCKS];
static bool cp_gave_up;

static uint32_t
cp_rd(enum cp_block b, uint32_t offset)
{
	return s10_rd(block[b], offset);
}

static void
cp_wr(enum cp_block b, uint32_t offset, uint32_t value)
{
	s10_wr(block[b], offset, value);
}

static uint64_t
cp_smc(uint64_t function, uint64_t first, uint64_t second, uint64_t third)
{
	register uint64_t x0 __asm__("x0") = function, x1 __asm__("x1") = first, x2 __asm__("x2") = second;
	register uint64_t x3 __asm__("x3") = third;

	__asm__ volatile ("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) : : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
	    "x12", "x13", "x14", "x15", "x16", "x17", "memory");
	return x0;
}

static bool
cp_given_up(void)
{
	return __atomic_load_n(&cp_gave_up, __ATOMIC_ACQUIRE);
}

#define cp_wait_ms(ms)  sleep_ms(ms)
#define cp_say(...)     ((void)hakios_say(__VA_ARGS__))
#include "s10_cp_ipc.h"

/*
 * en1's packets (cell.c), once the network gave an address. The lock: nobody is in the modem's memory once the talk has ended.
 */
static LCK_GRP_DECLARE(cp_net_group, "s10-cp-net");
static LCK_MTX_DECLARE(cp_net_lock, &cp_net_group);
static struct cp_link *cp_net;

static bool
cp_net_ready(void)
{
	return __atomic_load_n(&cp_net, __ATOMIC_ACQUIRE) != NULL;
}

static bool
cp_net_transmit(uint8_t mux, const void *packet, size_t length)
{
	bool good;

	lck_mtx_lock(&cp_net_lock);
	good = cp_net != NULL && mux == CP_NET_MUX && cp_packet_out(cp_net, packet, length);
	lck_mtx_unlock(&cp_net_lock);
	return good;
}

static unsigned
cp_net_poll(cp_packet_to receive)
{
	unsigned n = 0;

	if (cp_net_ready()) {
		lck_mtx_lock(&cp_net_lock);
		n = cp_net != NULL ? cp_packets_in(cp_net, receive) : 0;
		lck_mtx_unlock(&cp_net_lock);
	}
	return n;
}

static void
cp_net_status(char *to, size_t size)
{
	lck_mtx_lock(&cp_net_lock);
	if (cp_net != NULL) {
		snprintf(to, size, "s10_cp: %u in, %u out, %u dropped, %u without room", cp_net->net.in, cp_net->net.out, cp_net->net.dropped,
		    cp_net->net.full);
	} else {
		strlcpy(to, "s10_cp: off", size);
	}
	lck_mtx_unlock(&cp_net_lock);
}

static const struct hakios_cell_way cp_net_way = {
	.name = "the Galaxy S10's modem", .hide = true, .transmit = cp_net_transmit, .poll = cp_net_poll, .ready = cp_net_ready,
	.status = cp_net_status,
};

static void
cp_carry(struct cp_link *l, const struct cp_session *s)
{
	if (s == NULL && !l->carried) {
		return;
	}
	lck_mtx_lock(&cp_net_lock);
	l->carried = s != NULL;
	cp_net = s != NULL ? l : NULL;
	lck_mtx_unlock(&cp_net_lock);
	if (s == NULL) {                /* cell.c sees that it is not ready any more, and takes the link down */
		cp_say("s10_cp: data: the packets stop: %u in, %u out, %u dropped, %u without room\n", l->net.in, l->net.out, l->net.dropped,
		    l->net.full);
		return;
	}
	hakios_cell_attach_on(&cp_net_way);
	hakios_cell_session(true, OSReadBigInt32(s->address, 0), 0, 0, OSReadBigInt32(s->dns1, 0), OSReadBigInt32(s->dns2, 0), s->mtu);
}

/* s10_cp=10 has no end of its own: the watchdog is put off each second, so a talk that hangs still ends the modem */
static thread_call_t cp_dog;
static bool cp_told_off, cp_stays;

static bool
cp_go_on(void)
{
	uint64_t deadline;

	if (__atomic_load_n(&cp_told_off, __ATOMIC_ACQUIRE)) {
		return false;
	}
	if (cp_stays) {
		clock_interval_to_deadline(35, NSEC_PER_SEC, &deadline);
		thread_call_enter_delayed(cp_dog, deadline);
	}
	return true;
}

static uint32_t
cp_now_ms(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return (uint32_t)(ns / NSEC_PER_MSEC);
}

static int
cp_efs_read(uint64_t at, uint8_t *out, uint32_t n)
{
	return hakios_ufs_read_partition("efs", at, out, n, NULL);
}

static void
cp_md5(const uint8_t *data, uint32_t n, const char *salt, uint32_t salt_n, uint8_t sum[16])
{
	MD5_CTX context;

	MD5Init(&context);
	MD5Update(&context, data, n);
	MD5Update(&context, salt, salt_n);
	MD5Final(sum, &context);
}

#include "s10_cp_efs.h"

/* all of it is mapped once: the mapping cannot be undone */
static uint8_t *
window_map(void)
{
	static uint8_t *window;

	if (window == NULL) {
		window = (uint8_t *)ml_io_map_wcomb(WINDOW_PA, FIRMWARE_BYTES);
	}
	return window;
}

/* true: the modem is seen to be off */
static bool
look_registers(void)
{
	volatile uint8_t *pmu, *box;
	uint32_t word[10];

	if (block[CP_PMU] == NULL) {
		block[CP_PMU] = (volatile uint8_t *)ml_io_map(PMU_PA, 0x4000);
		block[CP_BOX] = (volatile uint8_t *)ml_io_map(MAILBOX_PA, 0x1000);
	}
	pmu = block[CP_PMU];
	box = block[CP_BOX];
	if (pmu == NULL || box == NULL) {
		hakios_say("s10_cp: the PMU or the mailbox is not mapped\n");
		return false;
	}
	hakios_say("s10_cp: PMU: configuration %x status %x in %x: the modem is %s\n", s10_rd(pmu, PMU_CP_CONFIG),
	    s10_rd(pmu, PMU_CP_STATUS), s10_rd(pmu, PMU_CP_IN), (s10_rd(pmu, PMU_CP_STATUS) & 1) != 0 ? "powered" : "off");
	for (unsigned i = 0; i < 10; i++) {
		word[i] = s10_rd(box, BOX_WORD(i));
	}
	hakios_say("s10_cp: mailbox: to the modem %x (%s), from it %x (%s); state ours %x, its %x (boot state %u, LTE %u); "
	    "speeds asked %x %x %x; time %x\n", word[0], cp_message_name(word[0]), word[1], cp_message_name(word[1]), word[2], word[3],
	    word[3] >> 1 & 0xF, word[3] >> 5 & 1, word[5], word[6], word[7], word[9]);
	hakios_say("s10_cp: mailbox: interrupts masked %x pending %x here, masked %x pending %x there\n", s10_rd(box, 0x10), s10_rd(box, 0x14),
	    s10_rd(box, 0x24), s10_rd(box, 0x28));
	return ((s10_rd(pmu, PMU_CP_CONFIG) | s10_rd(pmu, PMU_CP_STATUS)) & 1) == 0;
}

static bool
apart(const char *what, uint64_t pa, uint64_t bytes)
{
	bool meets = cp_ranges_meet(WINDOW_PA, WINDOW_BYTES + LOG_BYTES, pa, bytes) || cp_ranges_meet(SPARE_PA, SPARE_BYTES, pa, bytes);

	hakios_say("s10_cp: %s: %llx, %llx bytes: %s\n", what, pa, bytes, meets ? "IN THE MODEM'S MEMORY" : "apart");
	return !meets;
}

/* what this kernel knows of its own memory; what UEFI may have put there shows as a changed firmware in look_window() */
static bool
look_ranges(void)
{
	uint64_t lowdma = 0, lowdma_mb = 0, page = 0, ramlog = 0;
	bool free;

	(void)PE_parse_boot_argn("lowdma", &lowdma, sizeof(lowdma));
	(void)PE_parse_boot_argn("lowdma_mb", &lowdma_mb, sizeof(lowdma_mb));
	(void)PE_parse_boot_argn("ufs_shared_pa", &page, sizeof(page));
	(void)PE_parse_boot_argn("ramlog", &ramlog, sizeof(ramlog));
	free = apart("the kernel's memory", gPhysBase, gPhysSize);
	free &= apart("the drivers' low memory", lowdma, lowdma_mb << 20);
	free &= apart("the loader's storage page", page, page != 0 ? PAGE_SIZE : 0);
	free &= apart("the log kept in RAM", ramlog, ramlog != 0 ? 0x200000 : 0);
	free &= apart("the screen", 0xCA000000, 1440 * 3040 * 4);       /* device/samsung/beyond1lte/board.mk, this and the next */
	free &= apart("the loader's payload", 0x8E000000, 0x8000000);
	hakios_say("s10_cp: the modem's memory, %llx, %x bytes, its log behind it and %llx, %x bytes, is %s\n", WINDOW_PA, WINDOW_BYTES,
	    SPARE_PA, SPARE_BYTES, free ? "free of these" : "NOT FREE");
	return free;
}

/* the RADIO partition's table and sections; the table's entries, 0 without one. *good: bit i, entry i has its CRC */
static unsigned
look_radio(uint8_t *buffer, struct cp_toc_entry entry[CP_TOC_ENTRIES], uint32_t *good)
{
	uint64_t partition = 0;
	int error = hakios_ufs_read_partition("radio", 0, buffer, CP_TOC_BYTES, &partition);
	unsigned n = error == 0 ? cp_toc_read(buffer, entry) : 0;

	hakios_say("s10_cp: RADIO: error %d, %llu bytes, %u entries\n", error, partition, n);
	for (unsigned i = 0; i < n; i++) {
		const struct cp_toc_entry *e = &entry[i];
		enum cp_place place = cp_toc_place(e, partition);
		const char *state = place == CP_ELSEWHERE ? "not in this partition" : place == CP_BAD ? "OUTSIDE THE PARTITION" : "no CRC";
		uint32_t crc = 0;

		for (uint32_t at = 0; place == CP_IN_PARTITION && e->crc != 0 && at < e->size; at += CHUNK) {
			uint32_t bytes = MIN(CHUNK, e->size - at);

			error = hakios_ufs_read_partition("radio", (uint64_t)e->offset + at, buffer, bytes, NULL);
			if (error != 0) {
				state = "NOT READ";
				break;
			}
			crc = crc32(crc, buffer, bytes);
			state = crc == e->crc ? "CRC good" : "CRC BAD";
			if (at + bytes == e->size && crc == e->crc) {
				*good |= 1u << i;
			}
		}
		hakios_say("s10_cp: RADIO: %-11s at %8x, %8x bytes, for %8x, crc %08x, number %u: %s\n", e->name, e->offset, e->size,
		    e->load, e->crc, e->id, state);
	}
	return n;
}

static uint32_t
window_crc(const uint8_t *window, uint64_t at, uint32_t size, uint8_t *buffer)
{
	uint32_t crc = 0;

	for (uint32_t done = 0; done < size; done += CHUNK) {
		uint32_t bytes = MIN(CHUNK, size - done);

		memcpy(buffer, window + at + done, bytes);
		crc = crc32(crc, buffer, bytes);
	}
	return crc;
}

/* S-Boot copies the firmware there: a section that still has its CRC says that nobody wrote over it since */
static void
look_window(uint8_t *buffer, const struct cp_toc_entry *entry, unsigned n)
{
	const uint8_t *window = window_map();
	const struct cp_toc_entry *boot = cp_toc_find(entry, n, "BOOT");
	struct cp_toc_entry there[CP_TOC_ENTRIES];
	struct cp_map map;
	unsigned found;

	if (window == NULL) {
		hakios_say("s10_cp: the modem's memory is not mapped\n");
		return;
	}
	hakios_say("s10_cp: reading the modem's memory: if this line is the last, EL3 refuses it\n");
	memcpy(buffer, window, CP_TOC_BYTES);
	found = cp_toc_read(buffer, there);
	hakios_say("s10_cp: its memory: %s\n", found == 0 ? "no table at its start" : found == n && memcmp(there, entry, n * 32) == 0 ?
	    "RADIO's table at its start" : "another table than RADIO's at its start");
	for (unsigned i = 0; i < n && boot != NULL; i++) {
		const struct cp_toc_entry *e = &entry[i];
		uint64_t loaded = (uint64_t)e->load - boot->load;

		if (e->offset == 0 || e->crc == 0) {
			continue;
		}
		/* as in the partition, which is how S-Boot leaves it, or each section where the table wants it to run */
		if (cp_toc_place(e, FIRMWARE_BYTES) == CP_IN_PARTITION && window_crc(window, e->offset, e->size, buffer) == e->crc) {
			hakios_say("s10_cp: its memory: %s whole, as in the partition\n", e->name);
		} else if (e->load >= boot->load && loaded <= FIRMWARE_BYTES && e->size <= FIRMWARE_BYTES - loaded &&
		    window_crc(window, loaded, e->size, buffer) == e->crc) {
			hakios_say("s10_cp: its memory: %s whole, in its place to run\n", e->name);
		} else {
			hakios_say("s10_cp: its memory: %s not there whole\n", e->name);
		}
	}
	if (boot == NULL || boot->offset > FIRMWARE_BYTES - CP_MAP_IN_BOOT - CP_MAP_BYTES) {
		return;
	}
	memcpy(buffer, window + boot->offset + CP_MAP_IN_BOOT, CP_MAP_BYTES);
	if (!cp_map_read(buffer, &map)) {
		hakios_say("s10_cp: no memory map in the firmware there: %x %x %x %x\n", map.version, map.dram, map.extra, map.count);
		return;
	}
	hakios_say("s10_cp: the firmware's memory map: %x of its own, %x more\n", map.dram, map.extra);
	for (uint32_t i = 0; i < map.count; i++) {
		hakios_say("s10_cp:   %s at %x, %x bytes\n", map.part[i].tag, map.part[i].at, map.part[i].size);
	}
}

/* the modem's settings in memory, wiped before it is given back: they name the phone. NULL: none, or not whole */
static uint8_t *
settings_get(void)
{
	uint8_t *nv = kalloc_data(CP_NV_BYTES, Z_WAITOK | Z_ZERO);
	struct cp_efs *e = kalloc_data(sizeof(*e), Z_WAITOK | Z_ZERO);
	bool good = nv != NULL && e != NULL && cp_settings_read(e, nv);

	if (e != NULL) {
		(void)memset_s(e, sizeof(*e), 0, sizeof(*e));
	}
	kfree_data(e, sizeof(*e));
	if (!good && nv != NULL) {
		(void)memset_s(nv, CP_NV_BYTES, 0, CP_NV_BYTES);
		kfree_data(nv, CP_NV_BYTES);
	}
	return good ? nv : NULL;
}

/*
 * The settings' place: the phone's own, or blank (all ones, as Samsung's cbd leaves it for a phone without any): what an earlier
 * start of the phone left there is not to be taken for settings
 */
static bool
place_settings(uint8_t *window, const struct cp_toc_entry *entry, unsigned n, const uint32_t *at, const struct cp_toc_entry *const *part,
    unsigned parts, const uint8_t *settings)
{
	const struct cp_toc_entry *nv = cp_toc_find(entry, n, "NV");
	uint32_t where = 0;

	if (nv == NULL || !cp_load_offset(nv, cp_toc_find(entry, n, "BOOT"), 0, FIRMWARE_BYTES, &where) || ((where | nv->size) & 3) != 0 ||
	    (settings != NULL && nv->size != CP_NV_BYTES)) {
		return false;
	}
	for (unsigned i = 0; i < parts; i++) {
		if (cp_ranges_meet(where, nv->size, at[i], part[i]->size)) {
			return false;
		}
	}
	for (uint32_t done = 0; done < nv->size; done += 4) {
		uint32_t word = UINT32_MAX;

		if (settings != NULL) {
			memcpy(&word, settings + done, 4);
		}
		*(volatile uint32_t *)(window + where + done) = word;
	}
	__builtin_arm_dsb(0xf);
	hakios_say("s10_cp: NV: %x bytes at %llx %s\n", nv->size, WINDOW_PA + where,
	    settings != NULL ? "filled with the phone's own settings" : "blank, no settings given");
	return true;
}

/*
 * The firmware from RADIO to where it runs, true once read back: MAIN and VSS; and to start it, BOOT and the table, over what
 * S-Boot left at the start.
 */
static bool
load_sections(uint8_t *buffer, const struct cp_toc_entry *entry, unsigned n, uint32_t good, bool start, const uint8_t *settings)
{
	const struct cp_toc_entry *boot = cp_toc_find(entry, n, "BOOT");
	const struct cp_toc_entry *part[4] = { cp_toc_find(entry, n, "MAIN"), cp_toc_find(entry, n, "VSS"), boot, cp_toc_find(entry, n, "TOC") };
	static const char *const name[4] = { "MAIN", "VSS", "BOOT", "TOC" };
	unsigned parts = start ? 4 : 2;
	uint8_t *window = window_map();
	uint32_t at[4], before[4];
	bool whole = true;

	for (unsigned i = 0; i < parts; i++) {
		/* (the table has no CRC, i == 3) */
		if (window == NULL || boot == NULL || part[i] == NULL || (i != 3 && (good >> (part[i] - entry) & 1) == 0) ||
		    !cp_load_offset(part[i], boot, start ? 0 : boot->offset + boot->size, FIRMWARE_BYTES, &at[i])) {
			hakios_say("s10_cp: load refused: %s has no good copy or no place\n", name[i]);
			return false;
		}
		for (unsigned j = 0; j < i; j++) {
			if (cp_ranges_meet(at[i], part[i]->size, at[j], part[j]->size)) {
				hakios_say("s10_cp: load refused: %s and %s meet\n", name[i], name[j]);
				return false;
			}
		}
	}
	/* UEFI keeps this memory reserved; should something use it all the same, it would likely change */
	for (unsigned i = 0; i < parts; i++) {
		before[i] = window_crc(window, at[i], part[i]->size, buffer);
	}
	sleep_ms(2000);
	for (unsigned i = 0; i < parts; i++) {
		if (window_crc(window, at[i], part[i]->size, buffer) != before[i]) {
			hakios_say("s10_cp: load refused: something writes where %s goes\n", part[i]->name);
			return false;
		}
	}
	hakios_say("s10_cp: first write to the modem's memory: if this line is the last, EL3 refuses it\n");
	sleep_ms(200);                  /* the line is out */
	for (unsigned i = 0; i < parts; i++) {
		volatile uint32_t *first = (volatile uint32_t *)(window + at[i]);
		uint32_t was = *first;

		*first = ~was;
		__builtin_arm_dsb(0xf);
		if (*first != ~was) {
			hakios_say("s10_cp: load refused: a write where %s goes does not stay\n", part[i]->name);
			return false;
		}
	}
	for (unsigned i = 0; i < parts; i++) {
		uint32_t copied = 0;

		for (uint32_t done = 0; done < part[i]->size; done += CHUNK) {
			uint32_t bytes = MIN(CHUNK, part[i]->size - done);
			int error = hakios_ufs_read_partition("radio", (uint64_t)part[i]->offset + done, buffer, bytes, NULL);

			if (error != 0) {
				hakios_say("s10_cp: load stopped: RADIO at %x: error %d\n", part[i]->offset + done, error);
				return false;
			}
			memcpy(window + at[i] + done, buffer, bytes);
			copied = crc32(copied, buffer, bytes);
		}
		__builtin_arm_dsb(0xf);
		before[i] = part[i]->crc != 0 ? part[i]->crc : copied;
	}
	for (unsigned i = 0; i < parts; i++) {
		bool same = window_crc(window, at[i], part[i]->size, buffer) == before[i];

		hakios_say("s10_cp: %s, %x bytes at %llx: read back, CRC %s\n", part[i]->name, part[i]->size, WINDOW_PA + at[i],
		    same ? "good" : "BAD");
		whole &= same;
	}
	return whole && (!start || place_settings(window, entry, n, at, part, parts, settings));
}

/* the firmware's own map, from RADIO: it must keep to the memory that look_ranges() saw free */
static bool
map_known(uint8_t *buffer, const struct cp_toc_entry *boot)
{
	struct cp_map map;

	if (boot == NULL || boot->size < CP_MAP_IN_BOOT + CP_MAP_BYTES ||
	    hakios_ufs_read_partition("radio", (uint64_t)boot->offset + CP_MAP_IN_BOOT, buffer, CP_MAP_BYTES, NULL) != 0 ||
	    !cp_map_read(buffer, &map) || !cp_map_within(&map, WINDOW_BYTES + LOG_BYTES, SPARE_BYTES)) {
		hakios_say("s10_cp: start refused: the firmware's memory map is not read, or leaves the memory we know\n");
		return false;
	}
	return true;
}

static void
cp_watchdog(__unused thread_call_param_t a, __unused thread_call_param_t b)
{
	__atomic_store_n(&cp_gave_up, true, __ATOMIC_RELEASE);
	hakios_say("s10_cp: WATCHDOG: the start hangs: the modem is %s\n", cp_stop() ? "off (PMU)" : "STILL ON: restart the phone");
}

/* past its boot code: s10_cp=4 and more. What it needs is there before the modem starts */
#define CHIP_PA         0x10000000ull   /* the chip's identity and OTP; LOS write_cp_etdac_otp_to_shmem(), both words */
#define CHIP_OTP        0xA038u
#define CP_FILES_ROOM   (CP_NV_BYTES / 2 + 64)  /* libsec-ril.so takes no request of more than half of them */

static bool
talk_ready(struct cp_link **link, struct cp_files *files, uint8_t *settings, unsigned level)
{
	volatile uint8_t *chip = (volatile uint8_t *)ml_io_map(CHIP_PA, 0x10000);
	struct cp_link *l = kalloc_data(sizeof(*l), Z_WAITOK | Z_ZERO);

	*link = l;
	*files = (struct cp_files){ .nv = settings != NULL ? settings : kalloc_data(CP_NV_BYTES, Z_WAITOK | Z_ZERO),
		.known = kalloc_data(CP_NV_BYTES / 8, Z_WAITOK | Z_ZERO),
		.in = kalloc_data(CP_FILES_ROOM, Z_WAITOK | Z_ZERO), .out = kalloc_data(CP_FILES_ROOM, Z_WAITOK | Z_ZERO), .room = CP_FILES_ROOM };
	if (l == NULL || chip == NULL || files->known == NULL) {
		return false;
	}
	if (settings != NULL) {
		memset(files->known, 0xFF, CP_NV_BYTES / 8);
	}
	l->otp[0] = s10_rd(chip, CHIP_OTP);
	l->otp[1] = s10_rd(chip, CHIP_OTP + 4);
	l->ipc = (uint8_t *)(uintptr_t)block[CP_IPC];
	l->spare = (uint8_t *)ml_io_map_wcomb(SPARE_PA, level >= 9 ? SPARE_BYTES : PKT_MAPPED);
	return l->spare != NULL && files->nv != NULL && files->in != NULL && files->out != NULL;
}

static void
talk_done(struct cp_link *l, struct cp_files *files)
{
	cp_pin_end(l);
	cp_card_end();
	cp_imei_end();
	cp_service_end();
	/* what it read and wrote names the phone */
	(void)memset_s(l, sizeof(*l), 0, sizeof(*l));
	(void)memset_s(files->nv, CP_NV_BYTES, 0, CP_NV_BYTES);
	(void)memset_s(files->in, CP_FILES_ROOM, 0, CP_FILES_ROOM);
	(void)memset_s(files->out, CP_FILES_ROOM, 0, CP_FILES_ROOM);
	kfree_data(l, sizeof(*l));
	kfree_data(files->nv, CP_NV_BYTES);
	kfree_data(files->known, CP_NV_BYTES / 8);
	kfree_data(files->in, CP_FILES_ROOM);
	kfree_data(files->out, CP_FILES_ROOM);
}

uint32_t hakios_s10_sim(void);
bool hakios_s10_imei(char to[16]);
static volatile bool cp_talking;         /* what the SIM said is of now */

static uint32_t
talk_ms(unsigned level)
{
	return level >= 8 ? 300000 : level == 7 ? 60000 : level == 6 ? 20000 : level == 4 ? 10000 : 0;
}

static void
talk(struct cp_link *l, struct cp_files *files, unsigned level)
{
	static const char *const how_far[] = { "no INIT_START", "the rings, no PHONE_START", "PHONE_START, not PWR_UP",
		"PWR_UP: it is on" };
	enum cp_talk state;
	bool alive;

	if (!cp_boot_words(l)) {
		return;
	}
	cp_talking = true;
	/* INIT_END only with the phone's own settings (s10_cp_thread): without calibration nobody knows how it transmits */
	alive = cp_talk(l, files, level >= 10 ? UINT32_MAX : talk_ms(level), level >= 10 ? CP_STAY : level == 9 ? CP_DATA : level == 8 ? CP_PIN : level == 7 ? CP_ASK : level == 6 ? CP_END : CP_HOLD, &state);
	cp_talking = false;
	cp_look("after the talk");
	hakios_say("s10_cp: talk: the end: %s%s; %u frames, %u refused; settings read %u, written %u, failed %u\n", how_far[state],
	    alive ? "" : ", it says that it CRASHED", l->frames, l->refused, files->reads, files->writes, files->failed);
}

static void
start_modem(const struct cp_toc_entry *entry, unsigned n, unsigned level, uint8_t *settings)
{
	const bool words = level >= 4;
	thread_call_t watchdog = thread_call_allocate(cp_watchdog, NULL);
	struct cp_start s = { .window = (uint32_t)WINDOW_PA, .state = cp_our_state(PHONE_REVISION, 1, PHONE_PANEL),
		.words = words };
	struct cp_link *link = NULL;
	struct cp_files files = { 0 };
	uint64_t deadline;
	enum cp_end end;
	bool off;

	block[CP_CFG] = (volatile uint8_t *)ml_io_map(AP2CP_CFG_PA, 0x1000);
	block[CP_IPC] = (volatile uint8_t *)ml_io_map_wcomb(WINDOW_PA + IPC_AT, CP_IPC_BYTES);
	if (watchdog == NULL || block[CP_CFG] == NULL || block[CP_IPC] == NULL ||
	    (words && !talk_ready(&link, &files, settings, level))) {
		hakios_say("s10_cp: start refused: nothing to watch it, no memory, or a block is not mapped\n");
		if (settings != NULL) {
			(void)memset_s(settings, CP_NV_BYTES, 0, CP_NV_BYTES);
		}
		return;
	}
	cp_look("before the start");
	s.boot_size = cp_toc_find(entry, n, "BOOT")->size;
	s.main_size = cp_toc_find(entry, n, "MAIN")->size;
	clock_interval_to_deadline(words ? 35 + talk_ms(level) / 1000 : 15, NSEC_PER_SEC, &deadline);
	cp_dog = watchdog;
	cp_stays = level >= 10;
	thread_call_enter_delayed(watchdog, deadline);
	end = cp_start(&s);
	hakios_say("s10_cp: start: the end: %s\n", cp_end_name(end));
	if (words && end == CP_BOOTED) {
		talk(link, &files, level);
	}
	/* false: it fired, and is done with the modem */
	off = thread_call_cancel_wait(watchdog) ? cp_stop() : (s10_rd(block[CP_PMU], PMU_CP_STATUS) & 1) == 0;
	hakios_say("s10_cp: the modem is %s\n", off ? "off again (PMU)" : "STILL ON: restart the phone");
	(void)thread_call_free(watchdog);
	if (words) {
		talk_done(link, &files);
	}
}

SYSCTL_DECL(_kern_hakios);              /* battery.c */
static uint32_t cp_level;
static bool cp_busy, cp_started;

static void
s10_cp_thread(void *argument, __unused wait_result_t result)
{
	const unsigned level = (unsigned)(uintptr_t)argument;
	bool load = level >= 2, start = level >= 3;
	uint32_t good = 0;
	struct cp_toc_entry entry[CP_TOC_ENTRIES];
	uint8_t *buffer = kalloc_data(CHUNK, Z_WAITOK);
	uint8_t *settings = level >= 5 ? settings_get() : NULL;
	unsigned n;

	if (level >= 5 && (settings == NULL || level == 5)) {
		hakios_say("s10_cp: done, the modem not started\n");
	} else if (buffer != NULL) {
		bool off = look_registers(), free = look_ranges();

		n = look_radio(buffer, entry, &good);
		if (!load) {
			look_window(buffer, entry, n);
		} else if (off && free) {
			if (!start) {
				(void)load_sections(buffer, entry, n, good, false, NULL);
			} else if (map_known(buffer, cp_toc_find(entry, n, "BOOT")) && load_sections(buffer, entry, n, good, true, settings)) {
				/* once: EL3 may keep that memory shut from now on */
				cp_started = true;
				start_modem(entry, n, level, settings);
				settings = NULL;        /* wiped there */
			}
		} else {
			hakios_say("s10_cp: load refused: %s\n", off ? "its memory is not free" : "the modem is not off");
		}
		hakios_say("s10_cp: done, %s\n", cp_started ? "the modem started and stopped" : load ? "the modem not started" :
		    "nothing written, the modem not started");
	}
	if (settings != NULL) {
		(void)memset_s(settings, CP_NV_BYTES, 0, CP_NV_BYTES);
		kfree_data(settings, CP_NV_BYTES);
	}
	kfree_data(buffer, CHUNK);
	__sync_lock_release(&cp_busy);
}

/* On demand, not at the start: EL3 may refuse the modem's memory and restart the phone, each time it starts. */
static int
cp_sysctl SYSCTL_HANDLER_ARGS
{
	int value = 0, changed = 0;
	int error = sysctl_io_number(req, value, sizeof(value), &value, &changed);
	uint32_t sleep = 0;
	thread_t thread;

	if (error != 0 || !changed) {
		return error;
	}
	if (value < 0 || value > 10 || (uint32_t)value > cp_level) {
		return ENOTSUP;
	}
	if (value == 0) {               /* within a second, once it talks */
		__atomic_store_n(&cp_told_off, true, __ATOMIC_RELEASE);
		return 0;
	}
	/*
	 * shortcut: what the modem and this chip's own sleep do to each other is not known. Refused where iOS may sleep by itself;
	 * to be lifted once the sleep's own code asks whether the modem is on
	 */
	if (value == 10 && PE_parse_boot_argn("syssleep", &sleep, sizeof(sleep)) && (sleep == 1 || sleep == 3)) {
		hakios_say("s10_cp: refused: with syssleep=%u the phone could sleep with the modem on\n", sleep);
		return EPERM;
	}
	if (__sync_lock_test_and_set(&cp_busy, true)) {
		return EBUSY;
	}
	if (cp_started) {
		hakios_say("s10_cp: refused: the modem was started already; restart the phone first\n");
		__sync_lock_release(&cp_busy);
		return EALREADY;
	}
	__atomic_store_n(&cp_told_off, false, __ATOMIC_RELEASE);
	if (kernel_thread_start(s10_cp_thread, (void *)(uintptr_t)value, &thread) != KERN_SUCCESS) {
		__sync_lock_release(&cp_busy);
		return ENOMEM;
	}
	thread_set_thread_name(thread, "s10-cp");
	thread_deallocate(thread);
	return 0;
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cp, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, 0, 0, cp_sysctl, "I",
    "1: look at the modem, read only (boot-arg s10_cp=1); 2: its firmware copied into its memory, not started (s10_cp=2); 3: the modem started, listened to and switched off (s10_cp=3); 4: the same past its boot code (s10_cp=4); 5: its settings read from EFS and checked, the modem not touched (s10_cp=5); 6: the modem started with them for 20 s: IT TRANSMITS (s10_cp=6); 7: for a minute, asked for SIM and registration (s10_cp=7); 8: for five minutes, and the SIM's PIN taken once from the app (s10_cp=8); 9: the same, and one mobile data connection asked for, at home only, its packets carried by en1 (s10_cp=9); 10: the same without an end (s10_cp=10, without syssleep=1 or 3); 0: the modem is switched off, whichever was asked");

/* The same for iOS' own telephony (iokit/Kernel/BoardBaseband.cpp), while the modem is on; all ones: it is not */
uint32_t
hakios_s10_sim(void)
{
	return cp_talking ? cp_sim_state() : UINT32_MAX;
}

/* This phone's own IMEI, as its modem says it, for iOS' telephony alone; false: not known. The caller wipes TO */
bool
hakios_s10_imei(char to[16])
{
	return cp_imei_give(to);
}

/*
 * The PIN typed in iOS' own window, through the app's own door (s10_cp_sim.h): the same one try, under the same conditions. True: it is on its
 * way, and hakios_s10_pin_result() says what became of it; false: refused, the SIM does not hear of it. The caller wipes DIGITS
 */
bool
hakios_s10_pin(const uint8_t *digits, uint32_t n)
{
	bool good;

	return cp_talking && cp_pin_take(digits, n, &good) && good;
}

uint32_t
hakios_s10_pin_result(void)
{
	return cp_sim.result;
}

/* What the modem says of the network, for iOS' telephony alone; false: the modem is off or says nothing. The caller wipes TO */
bool
hakios_s10_service(struct hakios_cp_service *to)
{
	return cp_service_give(to) && cp_talking;
}

/* The SIM's real values and the bytes of its files as it gave them, for iOS' telephony alone; false: not ready yet. The caller wipes TO */
bool
hakios_s10_card(struct hakios_cp_card *to)
{
	if (!cp_talking || !__atomic_load_n(&cp_card.ready, __ATOMIC_ACQUIRE)) {
		return false;
	}
	*to = cp_card.give;
	__atomic_thread_fence(__ATOMIC_ACQUIRE);
	if (!__atomic_load_n(&cp_card.ready, __ATOMIC_ACQUIRE)) {
		cp_wipe(to, sizeof(*to));               /* the modem went off while it was copied */
		return false;
	}
	return true;
}

/* What the app that asks for the PIN shows: cp_sim_state(); nothing of the PIN */
static int
cp_sim_sysctl SYSCTL_HANDLER_ARGS
{
	uint32_t state = cp_sim_state();

#pragma unused(oidp, arg1, arg2)
	return SYSCTL_OUT(req, &state, sizeof(state));
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cp_sim, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, NULL, 0, cp_sim_sysctl, "IU",
    "s10_cp=8: PIN door (1 open, 3 taken, 4 used) << 24 | tries left << 16 | the SIM's state << 8 | its key");

/*
 * The SIM's PIN, its digits, from the owner's fingers through the app's one call: written, never read. Open only while the SIM
 * asks for it (s10_cp_sim.h), and only to that app, so that no other program can use up the try.
 */
static int
cp_pin_sysctl SYSCTL_HANDLER_ARGS
{
	uint8_t digits[8];
	const char *who = cs_identity_get(current_proc());
	const uint32_t n = (uint32_t)req->newlen;
	bool good, taken;
	int error;

#pragma unused(oidp, arg1, arg2)
	if (req->oldptr != USER_ADDR_NULL || req->newptr == USER_ADDR_NULL || who == NULL || strcmp(who, "dev.hakios.simpin") != 0) {
		return EPERM;
	}
	if (req->newlen < 4 || req->newlen > sizeof(digits)) {
		return EINVAL;
	}
	error = SYSCTL_IN(req, digits, n);
	if (error == 0) {
		taken = cp_pin_take(digits, n, &good);
		error = !taken ? ENOENT : !good ? EINVAL : 0;
	}
	cp_wipe(digits, sizeof(digits));
	return error;
}

/* The operator's APN, from the carrier's settings or by hand (cp_apn_read), by root, until a connection was asked for. Read: only
   whether there is one */
static int
cp_apn_sysctl SYSCTL_HANDLER_ARGS
{
	char text[CP_GIVEN_MOST + 1] = "";
	const char *set = cp_data.given >= APN_SET ? "set" : "not set";
	int error = SYSCTL_OUT(req, set, strlen(set) + 1);

#pragma unused(oidp, arg1, arg2)
	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if (req->newlen >= sizeof(text)) {
		return EINVAL;
	}
	error = SYSCTL_IN(req, text, req->newlen);
	if (error == 0) {
		error = cp_apn_set(text);
	}
	cp_wipe(text, sizeof(text));
	return error;
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cp_apn, CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, cp_apn_sysctl, "A",
    "s10_cp=9: the operator's APN for mobile data, before the connection is asked for");

/* whose SIM it is (s10_cp_give.h), for root's cellular alone; in no listing, so in no log */
static int
cp_card_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	if (suser(kauth_cred_get(), NULL) != 0) {
		return EPERM;
	}
	if (cp_level < 9) {
		return ENOTSUP;
	}
	if (!__atomic_load_n(&cp_card.ready, __ATOMIC_ACQUIRE)) {
		return EBUSY;          /* not EAGAIN: XNU's sysctl() asks again for ever */
	}
	return SYSCTL_OUT(req, &cp_card.give, sizeof(cp_card.give));
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cp_card, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_MASKED, NULL, 0, cp_card_sysctl, "S",
    "s10_cp=9: what the APN is chosen by, for root");

/* the oldest text not kept yet, for root's cellular alone; a text's number written: it is kept (s10_cp_text.h) */
static int
cp_text_sysctl SYSCTL_HANDLER_ARGS
{
	struct hakios_cp_text text;
	uint32_t number;
	int error;

#pragma unused(oidp, arg1, arg2)
	if (suser(kauth_cred_get(), NULL) != 0) {
		return EPERM;
	}
	if (req->newptr != USER_ADDR_NULL) {
		error = req->newlen != sizeof(number) ? EINVAL : SYSCTL_IN(req, &number, sizeof(number));
		return error != 0 ? error : cp_text_kept(number) ? 0 : ENOENT;
	}
	if (cp_level < 9) {
		return ENOTSUP;
	}
	if (!cp_text_oldest(&text)) {
		return EBUSY;          /* not EAGAIN: XNU's sysctl() asks again for ever */
	}
	error = SYSCTL_OUT(req, &text, sizeof(text));
	cp_wipe(&text, sizeof(text));
	return error;
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cp_text, CTLTYPE_OPAQUE | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_MASKED, NULL, 0, cp_text_sysctl, "S",
    "s10_cp=9, cp_sms=1: a text that came, for root");
SYSCTL_UINT(_kern_hakios, OID_AUTO, cp_sms, CTLFLAG_RW | CTLFLAG_LOCKED, &cp_texts.on, 0,
    "1: texts are taken from the modem, kept by cellular, and the network is told that they arrived (s10_cp=9); 0 (default): not");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cp_pin, CTLTYPE_OPAQUE | CTLFLAG_WR | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, NULL, 0, cp_pin_sysctl, "S",
    "s10_cp=8: the SIM's PIN, once, from the app dev.hakios.simpin; never read back");

void
hakios_s10_cp_init(void)
{
	const struct hakios_board *b = hakios_board();
	uint32_t on = 0, cell = 0;

	/*
	 * s10_cp=N 0 (default) nothing read; 1 a look at the modem on sysctl kern.hakios.cp=1, read only, in the log: its power, its
	 * mailbox, whether its memory is free, the RADIO partition's table and CRCs; 2 also, on kern.hakios.cp=2, MAIN and VSS copied
	 * from RADIO into the modem's memory and read back, the modem not started; 3 also, on kern.hakios.cp=3, once per start of the
	 * phone, the modem STARTED, listened to for 7 s at most and switched off: it could transmit in that time; 4 also, on
	 * kern.hakios.cp=4, in place of 3: past its boot code, up to INIT_END, which is not said, half a minute at most;
	 * 5 also, on kern.hakios.cp=5: its settings read from EFS (read only) and checked, the modem not touched; 6 also, on
	 * kern.hakios.cp=6, in place of 3: started with them, INIT_END said, 20 s: IT TRANSMITS; 7 also, on kern.hakios.cp=7, in place
	 * of 6: for a minute, asked for the SIM's state and the registration; 8 also, on kern.hakios.cp=8, in place of 7: for five minutes, and one PIN typed in the app SIM PIN is given to
	 * the SIM if it asks for one and has 3 tries left; 9 also, on kern.hakios.cp=9, in place of 8: and, registered at home, one
	 * mobile data connection asked for on the APN that kern.hakios.cp_apn was given, its packets carried by en1: what iOS sends
	 * goes out; 10 also, on kern.hakios.cp=10, in place of 9: the same until kern.hakios.cp=0, refused with syssleep=1 or 3
	 */
	if (!PE_parse_boot_argn("s10_cp", &on, sizeof(on)) || on == 0 || b == NULL || b->name == NULL || strcmp(b->name, "beyond1lte") != 0) {
		return;
	}
	cp_level = on;
	cp_data.attach_only = PE_parse_boot_argn("s10_cell", &cell, sizeof(cell)) && cell != 0;
	hakios_say("s10_cp: s10_cp=%u: sysctl kern.hakios.cp=1 looks at the modem%s\n", on, on >= 3 ? ", 2 loads it, 3 STARTS it (4 and 6 to 10 too, if s10_cp is as high), 5 reads its settings" : on >= 2 ? ", 2 loads it, not started" : "");

	/* auto-start: the modem must be on before CommCenter, so the pipes are open when it asks */
	if (on >= 6) {
		thread_t thread;
		uint32_t sleep = 0;
		if (on == 10 && PE_parse_boot_argn("syssleep", &sleep, sizeof(sleep)) && (sleep == 1 || sleep == 3)) {
			hakios_say("s10_cp: auto-start refused: syssleep=%u\n", sleep);
			return;
		}
		(void)__sync_lock_test_and_set(&cp_busy, true);
		if (kernel_thread_start(s10_cp_thread, (void *)(uintptr_t)on, &thread) == KERN_SUCCESS) {
			thread_set_thread_name(thread, "s10-cp");
			thread_deallocate(thread);
			hakios_say("s10_cp: auto-start at level %u\n", on);
		} else {
			__sync_lock_release(&cp_busy);
			hakios_say("s10_cp: auto-start failed\n");
		}
	}
}
