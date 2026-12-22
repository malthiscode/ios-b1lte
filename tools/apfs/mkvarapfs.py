#!/usr/bin/env python3
"""mkvarapfs.py OUT [BLOCKS] [MKAPFS]: the empty data volume of iOS, as the blocks init writes the first time.

An APFS container of BLOCKS blocks of 4096 (default 2097147: darwin from block 3145728 to its end, what the kernel gives
out as /dev/rufs_darwin_var -- board/ufs.c, UFS_VAR_FIRST) with one volume, "Data", case-sensitive as iOS's
are, made by apfsprogs' mkapfs in a sparse file; what mkapfs wrote of it (the file's data, not its holes: 79 blocks for
8 GiB) goes into OUT:

    "HKVAPFS1"  u32 version 1, u32 block size, u64 container blocks, u32 runs, u32 0, u64 FNV-1a of what follows
    runs:       u64 first block, u64 blocks; then every run's bytes, in order

The checkpoint rings' first blocks (the container superblocks' own ring, whole) are in it whether they were written or not:
over an older volume, what is not written there would be read as that volume's last checkpoint. Without apfsprogs' mkapfs
(it wants Linux) MKAPFS may be this repository's own tools/apfs/mkapfs.py; macOS's fsck_apfs finds its volumes sound.

The node limit of the internal pool's free queue is raised to what the kernel's writer may need: Apple's (3 nodes for 64 GiB)
is less than apfs_w_queues_full asks for once a container has some 120 chunks (15 GiB), and the kernel then committed at
every single change.

init/init.c (var_apfs=1) writes them into /dev/rufs_darwin_var when its block 0 is no container yet.
"""
import os
import struct
import subprocess
import sys
import tempfile

BS = 4096


def fnv(data, h=0xcbf29ce484222325):
    for b in data:
        h = ((h ^ b) * 0x100000001b3) & 0xffffffffffffffff
    return h


def fletcher64(block):
    lo = hi = 0
    for (w,) in struct.iter_unpack('<I', block[8:]):
        lo = (lo + w) % 0xffffffff
        hi = (hi + lo) % 0xffffffff
    c1 = 0xffffffff - (lo + hi) % 0xffffffff
    c2 = 0xffffffff - (lo + c1) % 0xffffffff
    return struct.pack('<Q', c2 << 32 | c1)


def raise_ip_limit(img, nx):
    """The space manager's internal-pool free queue, given room for three transactions that change every chunk."""
    first, count = struct.unpack_from('<Q', nx, 120)[0], struct.unpack_from('<I', nx, 108)[0] & 0x7fffffff
    done = 0
    with open(img, 'r+b') as f:
        for b in range(first, first + min(count, 64)):
            f.seek(b * BS)
            block = bytearray(f.read(BS))
            if struct.unpack_from('<I', block, 24)[0] & 0xffff != 5:       # the space manager's object type
                continue
            if fletcher64(block) != block[:8]:
                sys.exit('mkvarapfs: the space manager in block %d has a wrong checksum' % b)
            chunks, cibs = struct.unpack_from('<QI', block, 56)
            limit = 3 * (chunks + cibs + 8) // 142 + 2
            struct.pack_into('<H', block, 224, max(limit, struct.unpack_from('<H', block, 224)[0]))
            block[:8] = fletcher64(block)
            f.seek(b * BS)
            f.write(block)
            done += 1
    if done != 1:
        sys.exit('mkvarapfs: %d space managers in the checkpoint' % done)


def main():
    out = sys.argv[1]
    blocks = int(sys.argv[2]) if len(sys.argv) > 2 else 2097147
    mkapfs = sys.argv[3] if len(sys.argv) > 3 else os.path.expanduser('~/hakios/apfsprogs/mkapfs/mkapfs')
    with tempfile.TemporaryDirectory() as tmp:
        img = os.path.join(tmp, 'data.img')
        with open(img, 'wb') as f:
            f.truncate(blocks * BS)
        if mkapfs.endswith('.py'):
            empty = os.path.join(tmp, 'empty')
            os.mkdir(empty)
            # (it takes the blocks to leave free, not the container's size: asked again with what it adds to them)
            slack = blocks - blocks // 256
            for _ in range(8):
                subprocess.run([sys.executable, mkapfs, '-o', img, '--slack', str(slack), 'Data=' + empty], check=True,
                               stdout=subprocess.DEVNULL)
                over = os.path.getsize(img) // BS - blocks
                if over == 0:
                    break
                slack -= over
            if over > 0:
                sys.exit('mkvarapfs: %d blocks more than %d' % (over, blocks))
            blocks += over
        else:
            subprocess.run([mkapfs, '-s', '-L', 'Data', img], check=True, stdout=subprocess.DEVNULL)
        with open(img, 'rb') as f:
            raise_ip_limit(img, f.read(BS))
        fd = os.open(img, os.O_RDONLY)
        runs, at, size = [], 0, blocks * BS
        while at < size:
            try:
                d = os.lseek(fd, at, os.SEEK_DATA)
            except OSError:
                break
            h = os.lseek(fd, d, os.SEEK_HOLE)
            d0, h0 = d // BS * BS, (h + BS - 1) // BS * BS
            runs.append((d0 // BS, (h0 - d0) // BS))
            at = h0
        nx = os.pread(fd, BS, 0)
        ring = struct.unpack_from('<Q', nx, 112)[0] + struct.unpack_from('<I', nx, 104)[0]
        if nx[32:36] != b'NXSB' or not 1 < ring <= 1024:
            sys.exit('mkvarapfs: a container whose superblocks\' ring ends at block %d' % ring)
        runs = [(0, ring)] + [(max(s, ring), s + n - max(s, ring)) for s, n in runs if s + n > ring]
        body = b''.join(struct.pack('<QQ', s, n) for s, n in runs)
        for s, n in runs:
            body += os.pread(fd, n * BS, s * BS)
        os.close(fd)
    if not runs or runs[0][0] != 0:
        sys.exit('mkvarapfs: mkapfs wrote no superblock at block 0')
    head = b'HKVAPFS1' + struct.pack('<IIQIIQ', 1, BS, blocks, len(runs), 0, fnv(body))
    with open(out, 'wb') as f:
        f.write(head + body)
    print('mkvarapfs: %s: %d blocks, %d runs, %d blocks written (%d bytes)' % (out, blocks, len(runs),
          sum(n for _, n in runs), len(head) + len(body)))


main()
