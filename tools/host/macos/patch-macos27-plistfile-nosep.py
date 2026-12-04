#!/usr/bin/env python3
"""B1L-0462: make PlistFile treat every user as not eligible for a SEP credential.

With no SEP, the first password check of an admin (autologin of s10) took the "eligible" path:
_plistfile_verify_password_and_update_record -> sepCredential_create_first_user_credential ->
securetoken_helpers_create_first_unlockrecord, which locks a NULL SecureToken context -> opendirectoryd
SIGSEGV -> ODRecordVerifyPassword 10002 -> PAM refuses the login. That path also adds a SEP credential and
can remove the ShadowHash from the record, so the branch is cut before it, not after:
  bl _plistfile_attrs_is_eligible_for_sepCredential ; tbz w0, #0, NOT_ELIGIBLE  ->  ... ; b NOT_ELIGIBLE
NOT_ELIGIBLE is Apple's own path for an ineligible user (logs and goes on with the verified password).
Run on PlistFile after patch-macos27-plistfile.py (both arm64e slices). Reuses that script's Mach-O helpers.

Usage: patch-macos27-plistfile-nosep.py FILE   # patch in place
"""
import hashlib
import importlib.util
import struct
import sys
from pathlib import Path

spec = importlib.util.spec_from_file_location("pf", Path(__file__).with_name("patch-macos27-plistfile.py"))
pf = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pf)

CALLER = "__plistfile_verify_password_and_update_record"
CALLEE = "__plistfile_attrs_is_eligible_for_sepCredential"


def sym(buf, base, size, name):
    pf.LIST_SYMBOL = name  # macho_metadata keeps only this one name
    symbols, segments, sig = pf.macho_metadata(buf, base, size)
    if name not in symbols:
        raise pf.PatchError(f"missing symbol {name}")
    return symbols[name], segments, sig


def patch_slice(buf, base, size):
    caller, segments, sig = sym(buf, base, size, CALLER)
    callee, _, _ = sym(buf, base, size, CALLEE)
    start = base + pf.vm_to_fileoff(caller, segments)
    hits = []
    for i in range(0, 0x4000, 4):  # the caller is about 0x1300 bytes long
        ins = struct.unpack_from("<I", buf, start + i)[0]
        if ins >> 26 == 0x25:  # bl
            imm = ins & 0x3FFFFFF
            if imm & 0x2000000:
                imm -= 0x4000000
            if caller + i + imm * 4 == callee:
                hits.append(i)
    if len(hits) != 1:
        raise pf.PatchError(f"expected one call to {CALLEE}, found {len(hits)}; NOT writing")
    off = start + hits[0] + 4
    tbz = struct.unpack_from("<I", buf, off)[0]
    if tbz & 0xFFF8001F != 0x36000000:  # tbz w0, #0, label
        raise pf.PatchError(f"expected tbz w0, #0 after the call, found {tbz:08x}; NOT writing")
    imm14 = (tbz >> 5) & 0x3FFF
    if imm14 & 0x2000:
        imm14 -= 0x4000
    new = 0x14000000 | (imm14 & 0x3FFFFFF)  # b label (same target)
    struct.pack_into("<I", buf, off, new)
    pages = pf.refresh_code_directory(buf, base, sig)
    pf.verify_code_directory(buf, base, sig)
    return f"call at {CALLER}+0x{hits[0]:x}: {tbz:08x} -> {new:08x} (target +0x{imm14 * 4:x}), pages {pages}"


def main():
    path = Path(sys.argv[1])
    data = path.read_bytes()
    buf = bytearray(data)
    for base, size, _subtype, label in pf.macho_slices(buf):
        print(label, patch_slice(buf, base, size))
    pf.atomic_replace(path, bytes(buf))
    print("input SHA-256: ", hashlib.sha256(data).hexdigest())
    print("output SHA-256:", hashlib.sha256(buf).hexdigest())


if __name__ == "__main__":
    try:
        main()
    except pf.PatchError as exc:
        sys.exit(f"patch-macos27-plistfile-nosep: {exc}")
