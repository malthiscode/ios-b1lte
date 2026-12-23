#!/usr/bin/env python3
"""pack-mali-metal-cache.py OUT.pack DIR|PACK... : mali-metal shader cache entries (<key>.bin, or earlier packs) in one
file, each distinct body once and deflated. libmali_metal.dylib reads <its read-only directory>.pack and
/private/var/local/shader-pack (src/air.c, mm_pack_open, has the format). The file is stamped with this tree's compiler
(mali-metal/tools/compiler-id.py), so the entries must be made by it; packs of another one, and entries of another
MM_CACHE_VERSION, are refused. An earlier source wins over a later one."""
import os, struct, subprocess, sys, zlib

VERSION, HEAD = 10, 24           # MM_CACHE_VERSION; "mmshade1", then version, info, layout and code sizes
PACK = "<8s4IQ"
COMPILER = int(subprocess.check_output([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                                                     "../../../mali-metal/tools/compiler-id.py")]), 16)


def deflate(body):
    z = zlib.compressobj(9, zlib.DEFLATED, -15)
    return z.compress(body) + z.flush()


def read(source):
    if os.path.isdir(source):
        for name in sorted(os.listdir(source)):
            if name.endswith(".bin"):
                data = open(os.path.join(source, name), "rb").read()
                magic, version, info, layout, code = struct.unpack_from("<8s4I", data)
                key = data[HEAD:HEAD + 32]
                if magic != b"mmshade1" or version != VERSION or key.hex() + ".bin" != name or \
                        len(data) != HEAD + 64 + info + layout + code:
                    sys.exit(f"{source}/{name}: not an entry of version {VERSION}")
                yield (info, layout), key, data[HEAD + 32:]
        return
    data = open(source, "rb").read()
    magic, version, info, layout, count, compiler = struct.unpack_from(PACK, data)
    if magic != b"mmpack3\0" or version != VERSION or compiler != COMPILER:
        sys.exit(f"{source}: not a pack of version {VERSION} and compiler {COMPILER:016x}")
    for i in range(count):
        key, offset, packed, _ = struct.unpack_from("<32s3I", data, struct.calcsize(PACK) + 44 * i)
        yield (info, layout), key, zlib.decompress(data[offset:offset + packed], -15)


def main(out, *sources):
    entries, sizes = {}, set()
    for source in sources:
        for size, key, body in read(source):
            entries.setdefault(key, body)
            sizes.add(size)
    if len(sizes) != 1:
        sys.exit(f"entries of {len(sizes)} builds' structures")
    at, where, blobs = struct.calcsize(PACK) + 44 * len(entries), {}, []
    for body in entries.values():
        if body not in where:
            blobs.append(deflate(body))
            where[body] = (at, len(blobs[-1]), len(body))
            at += len(blobs[-1])
    data = struct.pack(PACK, b"mmpack3\0", VERSION, *sizes.pop(), len(entries), COMPILER) + \
        b"".join(key + struct.pack("<3I", *where[entries[key]]) for key in sorted(entries)) + b"".join(blobs)
    with open(out, "wb") as f:
        f.write(data)
    assert {key: body for _, key, body in read(out)} == entries
    print(f"{out}: {len(entries)} entries, {len(where)} distinct, {len(data)} bytes")


if len(sys.argv) < 3:
    sys.exit(__doc__)
main(*sys.argv[1:])
