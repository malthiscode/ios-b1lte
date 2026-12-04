#!/usr/bin/env python3
"""B1L-0434/0437: QuartzCore backdrop invalidations always finalized (macOS 27.2 26B123, dyld_shared_cache_arm64e.03).

WindowServer aborted at the Language Chooser's first frame:
  Assertion failed: (r.update ()->_backdrop_invalidations_finalized), function prepare_layers_roi, ogl-layer.cpp:7140
CA::Render::Update::add_backdrop_invalidations() finalizes them itself unless the update's "will clip backdrops" bit
(update+0x57b bit 2, CARenderUpdateSetWillClipBackdrops) is set; then the caller must call
CARenderUpdateClipBackdropInvalidations, which WindowServer did not do on this phone. The tbnz that skips the finalize
becomes a nop: finalize_backdrop_invalidations(false) runs every time (unclipped regions: more redraw, same pixels); a
later Clip call finalizes again over it (it frees and rebuilds its shape array).
Every site is checked before anything is written; the CodeDirectory page hashes are refreshed. In place, atomically.

  python3 -I patch-macos27-0434-qc.py .../dsc-system-signoff/dyld_shared_cache_arm64e.03
"""
import hashlib, os, struct, sys

BASE = 0x188400000
PATCHES = [  # name, VA, original bytes, replacement
    ("CA::Render::Update::add_backdrop_invalidations: tbnz w8,#2 (will clip) -> nop", 0x18DD7E5E0, "a8011037",
     bytes.fromhex("1f2003d5")),
    # B1L-0437: no software frame. WindowServer's first CAMetalContextCreate saw no Metal device yet (Metal registers
    # the IOAccelerator a moment later, from the cursor timer), so AccelServer::render_update fell back to
    # Server::render_update and the software renderer, whose first 1440x3040 frame with blurs never ended. With
    # sw_renderer() returning NULL that update draws nothing and the next one asks Metal again.
    ("CA::WindowServer::Server::sw_renderer -> NULL", 0x18E04ACF4, "7f2303d5ff0301d1",
     bytes.fromhex("00008052c0035fd6".replace("00008052", "000080d2"))),   # mov x0,#0; ret
]
HASHES = {1: "sha1", 2: "sha256", 3: "sha256", 4: "sha384"}


def originals(hexs):
    b = bytes.fromhex(hexs)
    return {b, b"\x1f\x20\x03\xd5" + b[4:]} if b[:4] == b"\x7f\x23\x03\xd5" else {b}


def refresh(data, pages_changed):
    sig_off, sig_size = struct.unpack_from("<QQ", data, 0x28)
    magic, blen, count = struct.unpack_from(">III", data, sig_off)
    assert magic == 0xFADE0CC0 and 12 <= blen <= sig_size, "bad superblob"
    n = 0
    for i in range(count):
        _slot, rel = struct.unpack_from(">II", data, sig_off + 12 + 8 * i)
        cd = sig_off + rel
        if struct.unpack_from(">I", data, cd)[0] != 0xFADE0C02:
            continue
        cd_len = struct.unpack_from(">I", data, cd + 4)[0]
        hash_off, _id, _sp, n_code, limit = struct.unpack_from(">IIIII", data, cd + 16)
        hsize, htype, _plat, pexp = data[cd + 36:cd + 40]
        version = struct.unpack_from(">I", data, cd + 8)[0]
        if version >= 0x20300 and cd_len >= 64:
            limit = struct.unpack_from(">Q", data, cd + 56)[0] or limit
        psz = 1 << pexp
        for off in pages_changed:
            p = off // psz
            assert p < n_code and p * psz < limit, "page outside CodeDirectory"
            d = hashlib.new(HASHES[htype], data[p * psz:min(p * psz + psz, limit)]).digest()[:hsize]
            slot = cd + hash_off + p * hsize
            assert slot + hsize <= cd + cd_len
            if data[slot:slot + hsize] != d:
                data[slot:slot + hsize] = d
                n += 1
    return n


def main():
    path = sys.argv[1]
    data = bytearray(open(path, "rb").read())
    assert data.startswith(b"dyld_v1  arm64e") and struct.unpack_from("<Q", data, struct.unpack_from("<I", data, 0x10)[0])[0] == BASE, "not 26B123 .03"
    todo = []
    for name, va, old, new in PATCHES:
        o = va - BASE
        cur = bytes(data[o:o + len(new)])
        if cur == new:
            print(f"  {name}: already patched")
            continue
        if bytes(data[o:o + len(bytes.fromhex(old))]) not in originals(old):
            sys.exit(f"{name}: unexpected bytes {cur.hex()} at {va:#x}; NOT writing")
        todo.append((name, va, new))
    if not todo:
        print("nothing to do")
        return
    for name, va, new in todo:
        o = va - BASE
        data[o:o + len(new)] = new
        print(f"  {name}: {va:#x} -> {new.hex()}")
    print(f"  CodeDirectory page hashes refreshed: {refresh(data, sorted({va - BASE for _n, va, _x in todo}))}")
    tmp = path + ".new"
    open(tmp, "wb").write(data)
    os.chmod(tmp, os.stat(path).st_mode & 0o777)
    assert open(tmp, "rb").read() == data
    os.replace(tmp, path)
    print("output SHA-256:", hashlib.sha256(data).hexdigest())


if __name__ == "__main__":
    main()
