#!/usr/bin/env python3
"""The sensor hub's firmware for the kernel's s10_ssp=3 (drivers/board/s10_ssp.c), out of the phone's own boot image.

It is Samsung's and Broadcom's: the repository has neither it nor what this makes. Samsung's kernel carries one patch for
each kind of board, as text (<... Crc=.. BlobLength=.. PatchAddress=..><Blob=HEX>); the Galaxy S10 of revision 26 takes
the one whose CRC is 236.

usage: shubfw.py BOOT.IMG OUT      OUT: fw/bcm_sensorhub_s10.bin of the small image (firmware/beyond1lte/fw/)
"""
import pathlib, re, struct, sys

LENGTH, CRC, ENTRY = 445094, 236, 0x00800161


def writes(patch):
    """(address, data) of each record: 0xF1, a 16-bit length, a 32-bit address, the data"""
    at = 0
    while at < len(patch):
        kind, size = struct.unpack_from('<BH', patch, at)
        if kind != 0xF1 or size < 5 or at + 3 + size > len(patch):
            sys.exit(f'the patch: not a write at {at}')
        yield struct.unpack_from('<I', patch, at + 3)[0], patch[at + 7:at + 3 + size]
        at += 3 + size


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    image = pathlib.Path(sys.argv[1]).read_bytes()
    for found in re.finditer(rb'<Blob=([0-9A-Fa-f\s]+)>', image):
        head = image[max(0, found.start() - 1024):found.start()]
        head = head[head.rfind(b'<FormatVersion'):]
        patch = bytes.fromhex(b''.join(found[1].split()).decode()) if b'<Crc=%d>' % CRC in head else b''
        if len(patch) != LENGTH:
            continue
        records = list(writes(patch))
        if struct.unpack_from('<I', records[0][1], 4)[0] != ENTRY:
            sys.exit('the patch does not start where the driver starts it')
        pathlib.Path(sys.argv[2]).write_bytes(patch)
        print(f'{sys.argv[2]}: {len(patch)} bytes, {len(records)} writes')
        return
    sys.exit('no patch of CRC 236 in there: not a boot image of a Galaxy S10 (SM-G973F), or compressed')


if __name__ == '__main__':
    main()
