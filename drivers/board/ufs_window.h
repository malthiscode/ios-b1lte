/*
 * The blocks of one partition a write may reach, and whether the partition table on the flash agrees about where that
 * partition is: the arithmetic alone, the same for the two who check every write, the loader
 * (arch/arm64/boot/src/own_partition.c, ufs_service.c) and the kernel (ufs.c). Plain C, tested in
 * workbench/ufs_window_test.c. No sum here can wrap: a length is compared with what is left, never added to a start.
 */
#ifndef BOARD_UFS_WINDOW_H
#define BOARD_UFS_WINDOW_H

struct ufs_window {
	uint64_t first, end;            /* blocks of the partition, END the first past the window; 0, 0: nothing is written */
};

/* The window [FIRST, END) of a partition of BLOCKS; what is not wholly inside it, or begins at its block 0, is none */
static inline int
ufs_window_set(struct ufs_window *w, uint64_t first, uint64_t end, uint64_t blocks)
{
	int good = first != 0 && first < end && end <= blocks;

	w->first = good ? first : 0;
	w->end = good ? end : 0;
	return good;
}

static inline int
ufs_window_holds(const struct ufs_window *w, uint64_t lba, uint64_t count)
{
	return count != 0 && lba >= w->first && lba < w->end && count <= w->end - lba;
}

static inline uint64_t
ufs_window_le(const uint8_t *p, unsigned bytes)
{
	uint64_t v = 0;

	while (bytes-- > 0) {
		v = v << 8 | p[bytes];
	}
	return v;
}

/* a GPT entry's name (UTF-16) is NAME */
static inline int
ufs_gpt_named(const uint8_t *entry, const char *name)
{
	for (unsigned i = 0; i < 36; i++) {
		if (ufs_window_le(entry + 56 + 2 * i, 2) != (uint8_t)name[i]) {
			return 0;
		}
		if (name[i] == 0) {
			return 1;
		}
	}
	return 0;
}

/*
 * The GPT of a logical unit, as read off the flash -- HEADER its block 1, TABLE the entries' blocks (TABLE_BYTES of
 * them), CRC the CRC-32 -- against what is believed of the partition NAME: that it is START, BLOCKS long. NULL when the
 * table is sound, has one partition of that name and has it there, and no other partition has a block of it; else why not.
 */
static inline const char *
ufs_gpt_disagrees(uint8_t *header, const uint8_t *table, uint64_t table_bytes, const char *name, uint64_t start,
    uint64_t blocks, uint32_t (*crc)(const uint8_t *, uint64_t))
{
	uint64_t size = ufs_window_le(header + 12, 4), count = ufs_window_le(header + 80, 4), entry = ufs_window_le(header + 84, 4);
	uint32_t want = (uint32_t)ufs_window_le(header + 16, 4);
	unsigned found = 0;

	if (memcmp(header, "EFI PART", 8) != 0 || size < 92 || size > 4096) {
		return "the unit's block 1 is no GPT header";
	}
	memset(header + 16, 0, 4);              /* (the sum is taken with its own field zero) */
	if (crc(header, size) != want) {
		return "the GPT header's checksum is wrong";
	}
	if (entry < 128 || entry > 4096 || count == 0 || count > table_bytes / entry) {
		return "the GPT's table is not one this kernel reads";
	}
	if (crc(table, count * entry) != (uint32_t)ufs_window_le(header + 88, 4)) {
		return "the GPT table's checksum is wrong";
	}
	if (blocks == 0 || start == 0 || blocks - 1 > UINT64_MAX - start) {
		return "the partition's place makes no sense";
	}
	for (uint64_t i = 0; i < count; i++) {
		const uint8_t *e = table + i * entry;
		uint64_t first = ufs_window_le(e + 32, 8), last = ufs_window_le(e + 40, 8);

		if (ufs_window_le(e, 8) == 0 && ufs_window_le(e + 8, 8) == 0) {
			continue;               /* an unused entry */
		}
		if (ufs_gpt_named(e, name)) {
			if (first != start || last != start + (blocks - 1)) {
				return "the GPT has the partition elsewhere";
			}
			found++;
		} else if (first <= start + (blocks - 1) && last >= start) {
			return "another partition has blocks of it";
		}
	}
	return found == 1 ? NULL : found == 0 ? "the GPT has no partition of that name" : "the GPT has two partitions of that name";
}

#endif /* BOARD_UFS_WINDOW_H */
