#!/usr/bin/env python3
"""M4, option (a): make Security.framework code-signature checks pass in the PAC-translated macOS dyld cache.

Owner's decision (2026-11-27). We rewrote the code bytes of every arm64e Mach-O (PAC lowering), so their cdhashes
no longer match their code directories and the OS would reject them. This neutralises the validation entry points,
like ios-guacamole option (a) but rewritten (their licence is NOASSERTION): idea only, no code copied.

Patched functions (public entry points return success; the internal SecStaticCode validators become no-ops):
  _SecCodeCheckValidity _SecStaticCodeCheckValidity _SecRequirementEvaluate _SecCodeValidateFileResource
    -> mov w0,#0 ; ret                       (OSStatus errSecSuccess)
  _SecTaskValidateForRequirement
    -> mov w0,#1 ; ret                        (Boolean true)
  SecStaticCode::validateDirectory  SecStaticCode::validateNonResourceComponents  SecStaticCode::staticValidate
    -> ret                                    (void; these throw on a signature mismatch, so an early return passes)

Residual risk (verify at M6 boot): short-circuiting staticValidate leaves the C++ mValidated state unset, and the
executable page-hash path (CodeDirectory::validateExecutableSlots) is only reached through staticValidate, so it is
covered transitively, not patched directly. If a direct internal caller still rejects, extend this list.

Addresses are resolved from the matching Security dylib with nm, not hardcoded, so a different cache build still works
as long as the symbols exist. shortcut: assumes these symbols stay present; if a macOS update renames them, nm finds
nothing and the tool aborts -- re-derive the list then.

  patch-macos27-codesign-off.py CACHE_DIR SECURITY_DYLIB [--orig ORIG_DIR] [--dry-run]
  patch-macos27-codesign-off.py --self-test
"""
import os, struct, subprocess, sys

RET = 0xD65F03C0
RETURN0 = (0x52800000, RET)   # mov w0,#0 ; ret
RETURN1 = (0x52800020, RET)   # mov w0,#1 ; ret
VOIDRET = (RET,)              # ret
# symbol (as nm prints it, leading underscore included) -> patch words
TARGETS = {
    '_SecCodeCheckValidity': RETURN0,
    '_SecStaticCodeCheckValidity': RETURN0,
    '_SecRequirementEvaluate': RETURN0,
    '_SecCodeValidateFileResource': RETURN0,
    '_SecTaskValidateForRequirement': RETURN1,
    '__ZN8Security11CodeSigning13SecStaticCode17validateDirectoryEv': VOIDRET,
    '__ZN8Security11CodeSigning13SecStaticCode29validateNonResourceComponentsEv': VOIDRET,
    '__ZN8Security11CodeSigning13SecStaticCode14staticValidateEjPKNS0_14SecRequirementE': VOIDRET,
}


def load_maps(cache_dir):
    """[(address, size, fileoffset, filename)] over all split-cache subfiles."""
    maps = []
    for f in sorted(os.listdir(cache_dir)):
        with open(os.path.join(cache_dir, f), 'rb') as fh:
            h = fh.read(0x40)
            if h[:7] != b'dyld_v1':
                continue
            mo, mc = struct.unpack_from('<II', h, 0x10)
            fh.seek(mo)
            m = fh.read(32 * mc)
        for i in range(mc):
            a, s, o = struct.unpack_from('<QQQ', m, 32 * i)
            maps.append((a, s, o, f))
    return maps


def locate(maps, va):
    for a, s, o, f in maps:
        if a <= va < a + s:
            return f, o + (va - a)
    return None


def resolve(dylib):
    """symbol -> virtual address, from nm on the extracted dylib."""
    out = subprocess.run(['nm', '-arch', 'arm64e', '-n', dylib],
                         capture_output=True, text=True, check=True).stdout
    found = {}
    for line in out.splitlines():
        p = line.split(maxsplit=2)
        if len(p) == 3 and p[2] in TARGETS and p[0].strip():
            found[p[2]] = int(p[0], 16)
    missing = set(TARGETS) - set(found)
    if missing:
        raise SystemExit('symbols not found: ' + ', '.join(sorted(missing)))
    return found


def apply(cache_dir, dylib, orig_dir=None, dry=False):
    maps = load_maps(cache_dir)
    vas = resolve(dylib)
    plan = []  # (filename, offset, words)
    for sym, va in vas.items():
        loc = locate(maps, va)
        if not loc:
            raise SystemExit(f'{sym} {va:#x} not mapped')
        f, off = loc
        plan.append((f, off, TARGETS[sym]))
        print(f'{sym:70} {va:#x} -> {f}+{off:#x}')
    if dry:
        return 0
    touched = {}
    for f, off, words in plan:
        path = os.path.join(cache_dir, f)
        data = b''.join(struct.pack('<I', w) for w in words)
        with open(path, 'r+b') as fh:
            fh.seek(off)
            fh.write(data)
            fh.flush()
            os.fsync(fh.fileno())
        touched.setdefault(f, []).extend(range(off, off + len(data)))
    print(f'patched {len(plan)} functions in {len(touched)} subfile(s)')
    if orig_dir:
        for f, offs in touched.items():
            allow = set(offs)
            a = open(os.path.join(orig_dir, f), 'rb').read()
            b = open(os.path.join(cache_dir, f), 'rb').read()
            if len(a) != len(b):
                raise SystemExit(f'{f}: size changed')
            diff = {i for i in range(len(a)) if a[i] != b[i]}
            extra = diff - allow
            if extra:
                raise SystemExit(f'{f}: {len(extra)} unexpected byte change(s), first at {min(extra):#x}')
            print(f'{f}: only {len(diff)} intended bytes differ from the original cache')
    return 0


def self_test():
    import tempfile
    d = tempfile.mkdtemp()
    # one fake subfile: header with magic + 1 mapping (va 0x1000, size 0x1000, fileoff 0x4000), 0x5000 bytes
    hdr = bytearray(0x4000)
    hdr[0:7] = b'dyld_v1'
    struct.pack_into('<II', hdr, 0x10, 0x100, 1)                 # mappingOffset, count
    struct.pack_into('<QQQ', hdr, 0x100, 0x1000, 0x1000, 0x4000)  # address, size, fileoffset
    blob = bytes(hdr) + b'\x1f\x20\x03\xd5' * 0x400              # code page = NOPs
    cache = os.path.join(d, 'cache'); orig = os.path.join(d, 'orig')
    os.mkdir(cache); os.mkdir(orig)
    for base in (cache, orig):
        open(os.path.join(base, 'dyld_shared_cache_arm64e'), 'wb').write(blob)
    maps = load_maps(cache)
    assert locate(maps, 0x1000) == ('dyld_shared_cache_arm64e', 0x4000)
    # patch one word at va 0x1000 by hand through the same path
    f, off = locate(maps, 0x1000)
    with open(os.path.join(cache, f), 'r+b') as fh:
        fh.seek(off); fh.write(struct.pack('<I', RET))
    a = open(os.path.join(orig, f), 'rb').read(); b = open(os.path.join(cache, f), 'rb').read()
    diff = {i for i in range(len(a)) if a[i] != b[i]}
    assert diff == set(range(off, off + 4)), diff
    print('self-test ok')
    return 0


def main(argv):
    if argv[1:] == ['--self-test']:
        return self_test()
    if len(argv) < 3:
        raise SystemExit(__doc__)
    cache_dir, dylib = argv[1], argv[2]
    orig = argv[argv.index('--orig') + 1] if '--orig' in argv else None
    return apply(cache_dir, dylib, orig, '--dry-run' in argv)


if __name__ == '__main__':
    sys.exit(main(sys.argv))
