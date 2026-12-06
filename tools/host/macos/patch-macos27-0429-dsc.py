#!/usr/bin/env python3
"""B1L-0429/0431: guacamole's current dsc.01 Security + LaunchServices patches (macOS 27.2 26B123).

B1L-0431: run on a fresh copy of dsc-system-lowered's .01 (NOT on top of the old prep-codesign-off.sh output,
which bypassed validateDirectory(): no certificate chain, defaultDesignatedRequirement() NULL, lsd/secinitd/authd
crash in SecStaticCode::signingInformation). Only the public entry points are bypassed, as guacamole's
patch-macos27-codesign-public.py; then patch-macos27-security-cms.py (and --extend) lets validateDirectory pass.

  - Security: the *WithErrors entry points and the C++ validation cores (guacamole
    tools/patch-macos27-codesign-off.py). The C wrappers, validateDirectory() and
    validateNonResourceComponents() are already bypassed by our patch-macos27-codesign-off.py.
  - LaunchServices LinkBinding::resolveBinding: a volume binding that resolves to itself is
    released instead of asserting (guacamole tools/patch-macos27-ls-linkbinding.py), lsd's abort.

Our cache is PAC-lowered: the original 'pacibsp' (7f2303d5) is a 'nop' (1f2003d5) here, so the
expected bytes accept either. Every site is checked before anything is written; the CodeDirectory
page hashes covering changed pages are recalculated. In place, atomically (.new then rename).

  python3 -I patch-macos27-0429-dsc.py .../dsc-system-signoff/dyld_shared_cache_arm64e.01
"""
import hashlib, os, struct, sys

BASE = 0x180400000
SUCCESS = bytes.fromhex("00008052c0035fd6")                          # mov w0,#0; ret
SUCCESS_CLEAR_X3 = bytes.fromhex("430040b47f0000f900008052c0035fd6")  # cbz x3,+8; str xzr,[x3]; mov w0,#0; ret
PATCHES = [  # name, VA, original bytes (pacibsp form), replacement -- B1L-0431: guacamole codesign-public set
    ("SecStaticCodeCheckValidity", 0x18516342C, "030080d201000014", SUCCESS),
    ("SecStaticCodeCheckValidityWithErrors", 0x185163434, "7f2303d5ffc301d1fa6702a9f85f03a9", SUCCESS_CLEAR_X3),
    ("SecCodeCheckValidity", 0x18515DD5C, "030080d201000014", SUCCESS),
    ("SecCodeCheckValidityWithErrors", 0x18515DD64, "7f2303d5ff4301d1f85f01a9f65702a9", SUCCESS_CLEAR_X3),
    ("SecTaskValidateForRequirement", 0x185192230, "7f2303d5ff0301d1f65701a9", SUCCESS),   # OSStatus: 0
    ("SecRequirementEvaluate", 0x185160DF4, "7f2303d5ffc303d1", SUCCESS),
    ("LinkBinding::resolveBinding", 0x185C82B30, "1f0013eb40070054e00314aa2a000014",
     bytes.fromhex("f50314aa1f0013ebc004005429000014")),  # mov x21,x20; cmp x0,x19; b.eq BD0; b BE0
    # B1L-0438: SkyLight WSSystemCanCompositeWithMetal. At WindowServer's start MTLCopyAllDevicesWithObserver lists no
    # device yet ("Metal device initially absent"), the observer does not fire within its 30 s wait, and SkyLight keeps
    # the software compositor for good (a 1440x3040 frame with blurs that never ends). The Metal device is there a
    # moment later (Metal registers it at the next MTLCopyAllDevices), so the answer is forced to yes: the cbnz on the
    # wait's timeout becomes a nop and the flag is set after the 30 s.
    ("SkyLight WSSystemCanCompositeWithMetal: cbnz x21 (timeout) -> nop", 0x1828BEE38, "750200b5",
     bytes.fromhex("1f2003d5")),
    # B1L-0441: 0438 set the flag but WindowServer still composes with CompositorSW (0440's stack). The display's
    # accelerator is 0 here (no IOAccelerator tied to our framebuffer), and WSGetCompositorForAccelerator gives
    # CompositorSW for 0; with a non-zero one, CompositorMetal::new_compositor keeps only the Metal device whose
    # -acceleratorPort equals it. So 0 becomes 1, and the first Metal device (the Mali) is taken whatever its port.
    ("SkyLight WSGetCompositorForAccelerator: cbz w19 (no accelerator) -> mov w19,#1", 0x1828178D0, "13030034",
     bytes.fromhex("33008052")),
    ("SkyLight CompositorMetal::new_compositor: b.eq (acceleratorPort match) -> b", 0x1828C3200, "80010054",
     bytes.fromhex("0c000014")),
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
    assert data.startswith(b"dyld_v1  arm64e") and struct.unpack_from("<Q", data, 0xE0)[0] == BASE, "not 26B123 .01"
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
