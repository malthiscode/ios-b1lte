/* Part of the loader (included by loader.c, not compiled alone): the payload read from the end of a partition, for a
 * UEFI that does not put it in RAM itself (the Mu UEFI of the Samsung S10, started from the BOOT partition: the payload
 * follows its boot image there). -DPAYLOAD_PARTITION="BOOT" turns it on. Every partition that starts with an Android
 * boot header is searched (the names seen go to the log); the payload starts on a MB boundary. */
#ifdef PAYLOAD_PARTITION
static int
payload_in(efi_block_io *bio, const char *name)
{
	struct payload_header *ph = (struct payload_header *)PAYLOAD_BASE;
	uint64_t bs = bio->media->block_size, end = (bio->media->last_block + 1) * bs;

	if (bs < 8 || 0x100000 % bs != 0 || EFI_ERROR(bio->read_blocks(bio, bio->media->media_id, 0, bs, ph)) ||
	    memcmp(ph, "ANDROID!", 8) != 0) {
		return 0;
	}
	for (uint64_t off = 0x100000; off + bs <= end; off += 0x100000) {
		if (EFI_ERROR(bio->read_blocks(bio, bio->media->media_id, off / bs, bs, ph))) {
			break;
		}
		if (ph->magic != PAYLOAD_MAGIC) {
			continue;
		}
		uint64_t n = (sizeof(*ph) + (uint64_t)ph->size + bs - 1) / bs * bs;
		if (n > PAYLOAD_MAX_SIZE || off + n > end ||
		    EFI_ERROR(bio->read_blocks(bio, bio->media->media_id, off / bs, n, ph))) {
			print("payload: %x bytes at %x of %s do not fit or do not read\n", n, off, name);
			break;
		}
		print("payload: %x bytes from %s at %x\n", n, name, off);
		return 1;
	}
	print("payload: a boot image without one in %s\n", name);
	ph->magic = 0;
	return 0;
}

static int
payload_from_partition(void)
{
	static const efi_guid part_guid = EFI_PARTITION_INFO_GUID;
	static const efi_guid blk_guid = EFI_BLOCK_IO_GUID;
	efi_handle *handles;
	uint64_t count, at = PAYLOAD_BASE;
	int found = 0;

	if (EFI_ERROR(BS->allocate_pages(AllocateAddress, EfiLoaderData, PAYLOAD_MAX_SIZE >> 12, &at))) {
		print("payload: the RAM at %x is not free\n", PAYLOAD_BASE);
		return 0;
	}
	((struct payload_header *)PAYLOAD_BASE)->magic = 0;
	if (EFI_ERROR(BS->locate_handle_buffer(ByProtocol, &blk_guid, NULL, &count, &handles))) {
		print("payload: no Block I/O at all\n");
		return 0;
	}
	print("payload: %d Block I/O handles, looking for %s\n", count, PAYLOAD_PARTITION);
	for (uint64_t i = 0; i < count && !found; i++) {
		efi_block_io *bio;
		efi_partition_info *info;
		char name[40] = "?";

		if (EFI_ERROR(BS->handle_protocol(handles[i], &blk_guid, (void **)&bio)) || !bio->media->logical) {
			continue;
		}
		if (!EFI_ERROR(BS->handle_protocol(handles[i], &part_guid, (void **)&info)) && info->type == 2) {
			ufs_name(info, name, sizeof(name));
		}
		found = payload_in(bio, name);
	}
	BS->free_pool(handles);
	if (!found) {
		print("payload: none in any boot image\n");
	}
	return found;
}
#endif
