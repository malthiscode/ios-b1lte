/*
 * The loader's side of a write (arch/arm64/boot/src/ufs_service.c, block_poll), compiled as it is into a host program,
 * over a made-up disk that keeps every block it was given: whatever the kernel's page asks, only the window of the one
 * partition is ever written, a write is answered well only when what is read back is what was given, and a flush is
 * the firmware's own.
 *
 *   loader_block_write_test SCENARIO
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "efi.h"

#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"

/* (the barriers are another processor's: `__asm__ volatile ("...")' becomes nothing, `volatile' elsewhere stays) */
#define __asm__
#define volatile(...)
#define READ_SYSREG(name) ((uint64_t)1000)

static efi_system_table *ST;
static efi_boot_services *BS;
static void print(const char *format, ...) { }
static void clean_dcache(uint64_t from, uint64_t to) { }
static void flush_dcache(uint64_t from, uint64_t to) { }

#include "src/platform.h"
static const struct platform *PLAT = &platform_phone_window;
#include "src/block_page.h"
#include "src/ufs_block.c"
#include "src/own_partition.c"

/* what the loader's other parts give this one */
#define BLOCK_BUFFER_SIZE (64u << 10)
static uint8_t block_buffer[BLOCK_BUFFER_SIZE] __attribute__((aligned(4096)));
static uint64_t log_len, dsu_bytes;
static unsigned dsu_extents, hc_log_skips;
static int dsu_find(efi_block_io **data) { return 0; }
static efi_status dsu_read(efi_block_io *bio, uint64_t at, uint64_t bytes, void *to) { return 1; }
static void ufs_name(const efi_partition_info *info, char *name, uint64_t size) { }
#include "src/ufs_service.c"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
	fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)

enum { EFS, USERDATA };
#define BLOCKS 30000u
static uint8_t disk[2][BLOCKS][8];              /* the first 8 bytes of each block: enough to tell what was written */
static unsigned writes, flushes, reads;
static bool lose_writes, idle_reads, flush_fails;

static efi_status EFIAPI
bio_read(efi_block_io *io, uint32_t id, uint64_t lba, uint64_t size, void *buf);
static efi_status EFIAPI
bio_write(efi_block_io *io, uint32_t id, uint64_t lba, uint64_t size, void *buf);
static efi_status EFIAPI
bio_flush(efi_block_io *io) { flushes++; return flush_fails ? 0x8000000000000007ULL : 0; }

static efi_block_media media = { .block_size = 4096, .write_caching = 1, .last_block = BLOCKS - 1 };
static efi_block_io bios[2] = {
	{ .media = &media, .read_blocks = bio_read, .write_blocks = bio_write, .flush_blocks = bio_flush },
	{ .media = &media, .read_blocks = bio_read, .write_blocks = bio_write, .flush_blocks = bio_flush },
};

static efi_status EFIAPI
bio_read(efi_block_io *io, uint32_t id, uint64_t lba, uint64_t size, void *buf)
{
	reads++;
	for (uint64_t i = 0; !idle_reads && i < size / 4096; i++) {
		memset((uint8_t *)buf + i * 4096, 0, 4096);
		memcpy((uint8_t *)buf + i * 4096, disk[io - bios][lba + i], 8);
	}
	return 0;
}

static efi_status EFIAPI
bio_write(efi_block_io *io, uint32_t id, uint64_t lba, uint64_t size, void *buf)
{
	writes++;
	for (uint64_t i = 0; i < size / 4096; i++) {
		CHECK(io == &bios[USERDATA] && lba + i >= 10000 && lba + i < 20000, "WROTE block %llu of %d", (unsigned long long)(lba + i), (int)(io - bios));
		if (!lose_writes && lba + i < BLOCKS) {
			memcpy(disk[io - bios][lba + i], (uint8_t *)buf + i * 4096, 8);
		}
	}
	return 0;
}

static void
loader(void)
{
	for (int p = 0; p < 2; p++) {
		block_part_kept[p].block_size = 4096;
		block_part_kept[p].blocks = BLOCKS;
		block_bios[p] = &bios[p];
	}
	block_parts_kept = 2;
	block_write_part = USERDATA;
	CHECK(ufs_window_set(&block_window, PLAT->own.write_first, PLAT->own.write_end, BLOCKS), "the board's window");
}

/* a request, as the kernel makes one; whether it was answered well */
static bool
ask(uint32_t op, uint32_t part, uint64_t lba, uint64_t count, uint64_t mark)
{
	if (op != BLOCK_OP_READ && op != BLOCK_OP_FLUSH) {
		memset(block_buffer, 0, sizeof(block_buffer));
		for (uint64_t i = 0; i < count && i < BLOCK_BUFFER_SIZE / 4096; i++) {
			uint64_t v = mark + i;

			memcpy(block_buffer + i * 4096, &v, 8);
		}
	}
	block_shared.ask.op = op;
	block_shared.ask.part = part;
	block_shared.ask.lba = lba;
	block_shared.ask.count = count;
	block_shared.ask.request++;
	block_poll();
	CHECK(block_shared.answer.answered == block_shared.ask.request, "answered");
	return block_shared.answer.status == 0;
}

static void
only_the_window(void)
{
	static const struct { uint32_t part; uint64_t lba, count; } outside[] = {
		{ USERDATA, 0, 1 }, { USERDATA, 9999, 1 }, { USERDATA, 9999, 2 }, { USERDATA, 9990, 16 }, { USERDATA, 19999, 2 }, { USERDATA, 20000, 1 },
		{ USERDATA, 29999, 1 }, { USERDATA, 30000, 1 }, { USERDATA, UINT64_MAX, 1 }, { USERDATA, UINT64_MAX, 10002 }, { USERDATA, 10000, 0 },
		{ USERDATA, 10000, UINT64_MAX }, { USERDATA, 10000, 17 }, { EFS, 10000, 1 }, { EFS, 0, 1 }, { 2, 10000, 1 }, { UINT32_MAX, 10000, 1 },
	};

	loader();
	for (unsigned i = 0; i < sizeof(outside) / sizeof(outside[0]); i++) {
		CHECK(!ask(BLOCK_OP_WRITE, outside[i].part, outside[i].lba, outside[i].count, 7), "case %u", i);
		CHECK(!ask(BLOCK_OP_WRITE_UNFLUSHED, outside[i].part, outside[i].lba, outside[i].count, 7), "case %u", i);
	}
	CHECK(writes == 0, "%u writes reached the firmware", writes);
	CHECK(ask(BLOCK_OP_WRITE, USERDATA, 10000, 16, 100) && ask(BLOCK_OP_WRITE_UNFLUSHED, USERDATA, 19984, 16, 200) && writes == 2, "its two ends");
	CHECK(ask(BLOCK_OP_READ, USERDATA, 19999, 1, 0) && block_buffer[0] == 215, "read again: %u", block_buffer[0]);
	/* the shared page is the kernel's to spoil: what it says of the window and the partitions is not asked */
	block_shared.write_first = 0;
	block_shared.write_part_plus_one = EFS + 1;
	block_shared.part[EFS].blocks = BLOCKS;
	CHECK(!ask(BLOCK_OP_WRITE, EFS, 10000, 1, 7) && !ask(BLOCK_OP_WRITE, USERDATA, 5, 1, 7) && writes == 2, "still refused");
	/* and a run that was not started with ufs_write=1 has no such partition */
	block_write_part = -1;
	CHECK(!ask(BLOCK_OP_WRITE, USERDATA, 10000, 1, 7) && !ask(BLOCK_OP_FLUSH, USERDATA, 10000, 1, 0) && writes == 2, "nothing");
	CHECK(!ask(99, USERDATA, 10000, 1, 7), "an operation it does not know");
}

static void
written_or_said(void)
{
	loader();
	flushes = 0;
	CHECK(ask(BLOCK_OP_WRITE, USERDATA, 10001, 1, 1) && flushes == 1, "a write is flushed: %u", flushes);
	CHECK(ask(BLOCK_OP_WRITE_UNFLUSHED, USERDATA, 10002, 1, 2) && flushes == 1, "or not: %u", flushes);
	CHECK(ask(BLOCK_OP_FLUSH, USERDATA, 10000, 1, 0) && flushes == 2, "until it is asked");
	CHECK(!ask(BLOCK_OP_FLUSH, EFS, 0, 1, 0) && flushes == 2, "of the partition that is written");
	flush_fails = true;
	CHECK(!ask(BLOCK_OP_WRITE, USERDATA, 10003, 1, 3) && !ask(BLOCK_OP_FLUSH, USERDATA, 10000, 1, 0), "a flush that failed is said");
	flush_fails = false;
	lose_writes = true;
	CHECK(!ask(BLOCK_OP_WRITE, USERDATA, 10004, 2, 4), "a write that did not take is said");
	lose_writes = false;
	idle_reads = true;
	CHECK(!ask(BLOCK_OP_WRITE, USERDATA, 10006, 2, 5), "and a read back that moved nothing is no proof");
}

int
main(int argc, char **argv)
{
	static const struct { const char *name; void (*run)(void); } scenarios[] = {
		{ "only_the_window", only_the_window }, { "written_or_said", written_or_said },
	};

	for (unsigned i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
		if (argc < 2) {
			printf("%s\n", scenarios[i].name);
		} else if (strcmp(argv[1], scenarios[i].name) == 0) {
			scenarios[i].run();
			fprintf(stderr, "%-30s %s\n", argv[1], failures ? "FAILED" : "ok");
			return failures ? 1 : 0;
		}
	}
	return argc < 2 ? 0 : 2;
}
