#!/usr/bin/env python3
"""The S10's boot image for the Mu UEFI path: S-Boot -> BootShim -> Mu FD (HakiOS's loader.efi built in, with
-DPAYLOAD_PARTITION="BOOT") -> the XNUP payload, which follows the boot image on the BOOT partition from a MB boundary.

  mu-boot.py --mu MU_TREE --fd SILICIUM_UEFI.fd --payload-from boot.img --out boot-mu.img
--payload-from takes the XNUP payload out of an image the OpenCore build made (kernel, ramdisk, boot arguments)."""
import argparse
import struct
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'boot/opencore'))
from Library.OcBootImageLib import PAYLOAD_MAGIC, payload_entries  # noqa: E402

FD_BASE, FD_SIZE, PAGE, MB = 0xC9000000, 0x400000, 2048, 0x100000
BOOT_BYTES = 57671680                            # the S10's BOOT partition


def main():
    a = argparse.ArgumentParser(description=__doc__)
    a.add_argument('--mu', type=Path, required=True)
    a.add_argument('--fd', type=Path, required=True)
    a.add_argument('--payload-from', type=Path, required=True)
    a.add_argument('--out', type=Path, required=True)
    a.add_argument('--clang', default='clang')
    a.add_argument('--objcopy', default='llvm-objcopy')
    a.add_argument('--entry', action='append', default=[], metavar='NAME=TEXT',
                   help='an entry added to the payload (usb=: the loader stays and takes fastboot commands)')
    a.add_argument('--cmdline-add', default='', metavar='ARGS', help='boot arguments added to the payload\'s cmdline')
    a.add_argument('--cmdline', metavar='ARGS', help='the payload\'s cmdline replaced by these boot arguments')
    a.add_argument('--file', action='append', default=[], metavar='NAME=PATH',
                   help='the payload entry NAME (ramdisk, resident, ...) made of this file, replaced or added')
    a = a.parse_args()

    fd = a.fd.read_bytes()
    if len(fd) != FD_SIZE:
        sys.exit('the FD must be 4 MiB')
    src = a.payload_from.read_bytes()
    at = src.find(struct.pack('<I', PAYLOAD_MAGIC))
    while at >= 0:
        size = struct.unpack_from('<I', src, at + 4)[0]
        try:
            names = [n for n, _ in payload_entries(src[at:at + 8 + size])]
            break
        except Exception:
            at = src.find(struct.pack('<I', PAYLOAD_MAGIC), at + 1)
    else:
        sys.exit('no XNUP payload in ' + str(a.payload_from))
    entries = payload_entries(src[at:at + 8 + size])
    if 'kernel' not in names:
        sys.exit('the payload has no kernel: ' + ', '.join(names))
    if a.cmdline is not None:
        entries = [(n, a.cmdline.encode() + b'\0' if n == 'cmdline' else d) for n, d in entries]
    if a.cmdline_add:
        entries = [(n, (d.rstrip(b'\0') + b' ' + a.cmdline_add.encode() + b'\0') if n == 'cmdline' else d)
                   for n, d in entries]
    for f in a.file:
        name, _, path = f.partition('=')
        data = Path(path).read_bytes()
        entries = [e for e in entries if e[0] != name] + [(name, data)]
    for e in a.entry:
        name, _, text = e.partition('=')
        entries.append((name, text.encode() + b'\0' if text else b''))
    body = b''.join(struct.pack('<16sII', n.encode(), len(d), 0) + d + bytes(-len(d) % 16) for n, d in entries)
    payload = struct.pack('<II', PAYLOAD_MAGIC, len(body)) + body
    names = [n for n, _ in entries]

    work = a.out.parent / 'mu-boot-parts'
    work.mkdir(parents=True, exist_ok=True)
    subprocess.run([a.clang, '--target=aarch64-linux-gnu', '-c', str(a.mu / 'BootShim/BootShim.S'), '-o',
                    str(work / 'shim.elf'), '-DREQUIRES_KERNEL_HEADER=1', f'-DFD_BASE={FD_BASE}', f'-DFD_SIZE={FD_SIZE}'],
                   check=True)
    subprocess.run([a.objcopy, '-O', 'binary', str(work / 'shim.elf'), str(work / 'shim.bin')], check=True)
    shim = (work / 'shim.bin').read_bytes()
    dtb = (a.mu / 'Resources/DTBs/beyond1lte.dtb').read_bytes()
    (work / 'kernel').write_bytes(shim + fd + dtb)
    (work / 'ramdisk').write_bytes(b'')
    subprocess.run([sys.executable, str(a.mu / 'Resources/Scripts/mkbootimg.py'), '--kernel', str(work / 'kernel'),
                    '--ramdisk', str(work / 'ramdisk'), '--header_version', '1', '--pagesize', str(PAGE),
                    '--board', 'beyond1lte', '--output', str(a.out)], check=True)
    img = a.out.read_bytes()
    img += bytes(-len(img) % MB) + payload       # the loader looks for the payload on MB boundaries
    if len(img) > BOOT_BYTES:
        sys.exit(f'{len(img)} bytes, more than BOOT has ({BOOT_BYTES})')
    a.out.write_bytes(img)
    print(f'{a.out}: {len(img)} bytes, payload ({", ".join(names)}) at {len(img) - len(payload):#x}')


if __name__ == '__main__':
    main()
