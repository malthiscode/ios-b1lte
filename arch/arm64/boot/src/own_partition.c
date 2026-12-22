/* Part of the loader (included by loader.c, not compiled alone): the one partition a write may reach: is this it?. */
/*
 * Is this partition the one a write may reach? Everything about it has to be what it was when the
 * port was set up; one field out of place and nothing is written this run. The name UEFI reports
 * is already in bp->name (ufs_name), in ASCII.
 */
#include "../../../../drivers/board/ufs_window.h"

static struct ufs_window block_window;  /* the blocks of block_write_part a write may reach, kept where the kernel cannot write */

/*
 * The same, for a board that names a partition the phone has (storage { partition }): where it is, is what the GPT says at
 * this boot, and the board gives the window of it that may be written. A firmware that says it caches no writes is one
 * whose driver flushes nothing (the S10's UfsDxe as it came), and then a write is never known to be on the flash.
 */
static int
block_is_named(const efi_partition_info *info, const efi_block_io *bio, const struct loader_block_part *bp)
{
	const char *name = PLAT->own.partition, *why = NULL;

	for (unsigned i = 0; i < sizeof(bp->name); i++) {
		if (bp->name[i] != name[i]) {
			return 0;
		}
		if (name[i] == 0) {
			break;
		}
	}
	if (info->start_lba == 0 || info->end_lba < info->start_lba || info->start_lba != bp->start_lba) {
		why = "its place in the partition table makes no sense";
	} else if (bp->unit != 0) {
		why = "it is not on the first logical unit";
	} else if (bp->block_size != 4096 || bp->blocks != info->end_lba - info->start_lba + 1) {
		why = "its blocks are not what the partition table says";
	} else if (bio->media->read_only) {
		why = "UEFI gives it out read only";
	} else if (!bio->media->write_caching) {
		why = "this UEFI's storage driver does not flush the flash's write cache";
	} else if (!ufs_window_set(&block_window, PLAT->own.write_first, PLAT->own.write_end, bp->blocks)) {
		why = "the board's window is not inside it";
	}
	if (why != NULL) {
		print("ufs: %s: no write will be served: %s\n", name, why);
		return 0;
	}
	print("ufs: %s (LBA %d..%d of unit 0): its blocks %d..%d may be written this run\n", name, info->start_lba,
	    info->end_lba, block_window.first, block_window.end - 1);
	return 1;
}

static int
block_is_darwin(const efi_partition_info *info, const efi_block_io *bio, const struct loader_block_part *bp)
{
	static const char name[] = "darwin";
	const char *why = NULL;

	if (PLAT->own.partition != NULL) {
		return block_is_named(info, bio, bp);
	}
	for (unsigned i = 0; i < sizeof(name); i++) {
		if (bp->name[i] != name[i]) {
			return 0;               /* another partition: nothing to say about it */
		}
	}
	if (BLOCK_DARWIN_LAST == 0 || BLOCK_DARWIN_LAST < BLOCK_DARWIN_FIRST) {
		why = "this board's file does not say which partition that is (storage { })";
	} else if (memcmp(&info->type_guid, &PLAT->own.type, sizeof(efi_guid)) != 0) {
		why = "its type GUID is not the one it had";
	} else if (memcmp(&info->unique_guid, &PLAT->own.unique, sizeof(efi_guid)) != 0) {
		why = "its unique GUID is not the one it had";
	} else if (info->start_lba != BLOCK_DARWIN_FIRST || info->end_lba != BLOCK_DARWIN_LAST) {
		why = "it does not begin and end where it did";
	} else if (bp->unit != 0) {
		/* the first unit UEFI lists: this firmware's device paths say no logical unit number
		 * (device_path_print finds no 3.19 node), so bp->lun is 0xff for every unit */
		why = "it is not on the first logical unit";
	} else if (bp->block_size != 4096 || bp->blocks != BLOCK_DARWIN_LAST - BLOCK_DARWIN_FIRST + 1) {
		why = "its blocks are not what they were";
	} else if (bio->media->read_only) {
		why = "UEFI gives it out read only";
	} else if (!ufs_window_set(&block_window, BLOCK_WRITE_FIRST, bp->blocks, bp->blocks)) {
		why = "the board's first block to write is not inside it";
	}
	if (why != NULL) {
		print("ufs: darwin: no write will be served: %s\n", why);
		return 0;
	}
	print("ufs: darwin (LBA %d..%d of unit 0): its blocks from %d on may be written this run\n",
	    info->start_lba, info->end_lba, BLOCK_WRITE_FIRST);
	return 1;
}
