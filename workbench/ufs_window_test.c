/*
 * The window of blocks a write may reach, and the check of the partition table behind it (drivers/board/ufs_window.h):
 * what both the loader and the kernel ask before every write. Each bound is tried at the block before it, on it and
 * after it, and with the numbers a sum of two would wrap on.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "board/ufs_window.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define NONE UINT64_MAX

static uint32_t
crc(const uint8_t *p, uint64_t n)
{
	uint32_t c = ~0u;

	while (n-- > 0) {
		c ^= *p++;
		for (int k = 0; k < 8; k++) {
			c = c >> 1 ^ (0xedb88320u & (0u - (c & 1)));
		}
	}
	return ~c;
}

/* ---- a GPT: header, table ---- */

static uint8_t header[4096], table[65536];

static void
put(uint8_t *p, uint64_t v, unsigned bytes)
{
	for (unsigned i = 0; i < bytes; i++) {
		p[i] = (uint8_t)(v >> 8 * i);
	}
}

static void
entry(unsigned i, const char *name, uint64_t first, uint64_t last)
{
	uint8_t *e = table + i * 128;

	memset(e, 0, 128);
	put(e, 0x1234 + i, 8);
	put(e + 32, first, 8);
	put(e + 40, last, 8);
	for (unsigned c = 0; name[c] != 0; c++) {
		put(e + 56 + 2 * c, (uint8_t)name[c], 2);
	}
}

static void
seal(void)
{
	memset(header, 0, sizeof(header));
	memcpy(header, "EFI PART", 8);
	put(header + 12, 92, 4);
	put(header + 72, 2, 8);
	put(header + 80, 128, 4);
	put(header + 84, 128, 4);
	put(header + 88, crc(table, 128 * 128), 4);
	put(header + 16, crc(header, 92), 4);
}

static void
phone(void)
{
	memset(table, 0, sizeof(table));
	entry(0, "efs", 1024, 6143);
	entry(1, "boot", 6144, 20479);
	entry(3, "userdata", 20480, 120479);
	seal();
}

static int
agrees(uint64_t start, uint64_t blocks)
{
	int yes = ufs_gpt_disagrees(header, table, sizeof(table), "userdata", start, blocks, crc) == NULL;

	seal();         /* (the check zeroes the sum's field) */
	return yes;
}

int
main(void)
{
	/* the S10's numbers: userdata's blocks, and the board's window */
	const uint64_t blocks = 499641200640ull / 4096, first = 8388608, end = 25165824;
	struct ufs_window w = { 1, 2 };

	CHECK(ufs_window_set(&w, first, end, blocks) && w.first == first && w.end == end);
	CHECK(ufs_window_holds(&w, first, 1) && ufs_window_holds(&w, end - 1, 1) && ufs_window_holds(&w, first, end - first));
	CHECK(!ufs_window_holds(&w, first - 1, 1) && !ufs_window_holds(&w, first - 1, 2) && !ufs_window_holds(&w, end, 1));
	CHECK(!ufs_window_holds(&w, end - 1, 2) && !ufs_window_holds(&w, first, end - first + 1) && !ufs_window_holds(&w, first + 1, end - first));
	CHECK(!ufs_window_holds(&w, 0, 1) && !ufs_window_holds(&w, 1694480, 1) && !ufs_window_holds(&w, 4194304, 1) && !ufs_window_holds(&w, blocks, 1));
	CHECK(!ufs_window_holds(&w, first, 0));
	/* sums that wrap: a start and a length whose end comes round into the window */
	CHECK(!ufs_window_holds(&w, NONE, 1) && !ufs_window_holds(&w, NONE, first + 2) && !ufs_window_holds(&w, first, NONE));
	CHECK(!ufs_window_holds(&w, end - 1, NONE) && !ufs_window_holds(&w, first + 5, NONE - 4) && !ufs_window_holds(&w, NONE - 7, 9));

	/* no window: nothing is held */
	CHECK(!ufs_window_set(&w, 0, end, blocks) && !ufs_window_holds(&w, 0, 1) && !ufs_window_holds(&w, first, 1));
	CHECK(!ufs_window_set(&w, end, first, blocks) && !ufs_window_set(&w, first, first, blocks) && !ufs_window_holds(&w, first, 1));
	CHECK(!ufs_window_set(&w, first, blocks + 1, blocks) && !ufs_window_set(&w, first, NONE, blocks) && !ufs_window_holds(&w, first, 1));
	CHECK(ufs_window_set(&w, first, blocks, blocks) && ufs_window_holds(&w, blocks - 1, 1) && !ufs_window_holds(&w, blocks - 1, 2));

	/* the table on the flash */
	phone();
	CHECK(agrees(20480, 100000));
	CHECK(!agrees(20481, 100000) && !agrees(20479, 100000) && !agrees(20480, 100001) && !agrees(20480, 99999));
	CHECK(!agrees(20480, 0) && !agrees(0, 100000) && !agrees(20480, NONE) && !agrees(NONE, 2));
	header[40] ^= 1;
	CHECK(ufs_gpt_disagrees(header, table, sizeof(table), "userdata", 20480, 100000, crc) != NULL);
	phone();
	table[5 * 128 + 70] ^= 1;
	CHECK(ufs_gpt_disagrees(header, table, sizeof(table), "userdata", 20480, 100000, crc) != NULL);
	phone();
	memcpy(header, "EFI PARX", 8);
	CHECK(ufs_gpt_disagrees(header, table, sizeof(table), "userdata", 20480, 100000, crc) != NULL);
	phone();
	entry(4, "omr", 120479, 130000), seal();        /* one block of it is another's too */
	CHECK(!agrees(20480, 100000));
	entry(4, "omr", 120480, 130000), seal();
	CHECK(agrees(20480, 100000));
	entry(5, "all", 1, NONE), seal();
	CHECK(!agrees(20480, 100000));
	phone();
	entry(4, "userdata", 20480, 120479), seal();    /* twice the same name */
	CHECK(!agrees(20480, 100000));
	phone();
	entry(3, "userdata2", 20480, 120479), seal();
	CHECK(!agrees(20480, 100000));
	entry(3, "userdat", 20480, 120479), seal();
	CHECK(!agrees(20480, 100000));
	phone();
	put(header + 80, 0xffffffff, 4), put(header + 16, 0, 4), put(header + 16, crc(header, 92), 4);  /* more entries than were read */
	CHECK(ufs_gpt_disagrees(header, table, sizeof(table), "userdata", 20480, 100000, crc) != NULL);

	printf("ufs_window_test: %s\n", failures ? "FAILED" : "ok");
	return failures != 0;
}
