#!/usr/bin/env python3
"""Count post-v8.2 AArch64 instructions in the exec mappings of a dyld shared cache.

Usage: python3 -I scan-isa.py [--self-test] [cache_main_file]
Counts include false positives from data embedded in text (literal pools, etc.).
"""
import glob, os, struct, sys, time
from array import array
from itertools import compress

DEFAULT = "/Users/mathis/Developer/s10-port/static-work/orig/dyld_shared_cache_arm64e"

# name -> list of (mask, value)
CLASSES = {
    "FJCVTZS (v8.3 JSCVT)":        [(0xfffffc00, 0x1e7e0000)],
    # FCMLA vector: size!=00 not enforced (size=00 is reserved, so negligible)
    "FCMLA vector (v8.3 FCMA)":    [(0xbf20e400, 0x2e00c400)],
    "FCMLA by-element (v8.3 FCMA)": [(0xbf009400, 0x2f001000)],
    "FCADD vector (v8.3 FCMA)":    [(0xbf20ec00, 0x2e00e400)],
    "LDAPR (v8.3 LRCPC) [emulated]": [(0x3ffffc00, 0x38bfc000)],
    "LDAPUR/STLUR (v8.4 LRCPC2)":  [(0x3f200c00, 0x19000000)],
    "CFINV (v8.4 FlagM)":          [(0xffffffff, 0xd500401f)],
    "RMIF (v8.4 FlagM)":           [(0xffe07c10, 0xba000400)],
    "SETF8/SETF16 (v8.4 FlagM)":   [(0xfffffc1f, 0x3a00080d), (0xfffffc1f, 0x3a00480d)],
    "AXFLAG (v8.5 FlagM2)":        [(0xffffffff, 0xd500405f)],
    "XAFLAG (v8.5 FlagM2)":        [(0xffffffff, 0xd500403f)],
    "FRINT32/64 Z/X scalar (v8.5)": [(0xffbcfc00, 0x1e284000)],
    "SB (v8.5)":                   [(0xffffffff, 0xd50330ff)],
    "MSR DIT, #imm (v8.4)":        [(0xfffff0ff, 0xd503405f)],
    "MSR SSBS, #imm (v8.5)":       [(0xfffff0ff, 0xd503403f)],
    "PACGA (v8.3) [ref]":          [(0xffe0fc00, 0x9ac03000)],
}
NAMES = list(CLASSES)
FLAT = [(n, m, v) for n in NAMES for (m, v) in CLASSES[n]]


# extra predicates: size field (bits 23:22) must be non-zero for FCMLA/FCADD vector,
# and 01 or 10 for FCMLA by-element (size 00 is reserved there; removes many data hits)
PRED = {
    "FCMLA vector (v8.3 FCMA)": lambda w: (w >> 22) & 3 != 0,
    "FCADD vector (v8.3 FCMA)": lambda w: (w >> 22) & 3 != 0,
    "FCMLA by-element (v8.3 FCMA)": lambda w: (w >> 22) & 3 in (1, 2),
}


def classify(w):
    return [n for n, m, v in FLAT if (w & m) == v and PRED.get(n, lambda _: True)(w)]


# 65536-entry prefilter on the high halfword (all masks cover >=16 high bits)
TAB = bytes(
    1 if any(((h & (m >> 16)) == (v >> 16)) for _, m, v in FLAT) else 0
    for h in range(65536)
)


def self_test():
    pos = {
        0x1e7e0020: "FJCVTZS (v8.3 JSCVT)",
        0x6e82c420: "FCMLA vector (v8.3 FCMA)",
        0x6f821020: "FCMLA by-element (v8.3 FCMA)",
        0x6e82e420: "FCADD vector (v8.3 FCMA)",
        0x38bfc020: "LDAPR (v8.3 LRCPC) [emulated]",
        0x99400020: "LDAPUR/STLUR (v8.4 LRCPC2)",
        0xd500401f: "CFINV (v8.4 FlagM)",
        0xba000400: "RMIF (v8.4 FlagM)",
        0x3a00080d: "SETF8/SETF16 (v8.4 FlagM)",
        0x3a00480d: "SETF8/SETF16 (v8.4 FlagM)",
        0xd500405f: "AXFLAG (v8.5 FlagM2)",
        0xd500403f: "XAFLAG (v8.5 FlagM2)",
        0x1e284020: "FRINT32/64 Z/X scalar (v8.5)",
        0xd50330ff: "SB (v8.5)",
        0xd503415f: "MSR DIT, #imm (v8.4)",
        0xd503413f: "MSR SSBS, #imm (v8.5)",
        0x9ac23020: "PACGA (v8.3) [ref]",
    }
    for w, n in pos.items():
        assert n in classify(w), (hex(w), n, classify(w))
        assert TAB[w >> 16], hex(w)
    for w in (0xd503201f, 0xd65f03c0, 0x910003fd, 0x1e202800, 0x9ac20800, 0xd503233f):
        assert classify(w) == [], (hex(w), classify(w))
    for w in (0x6e02c420, 0x6f021020, 0x2f1e7000):  # size 00 / 11 reserved
        assert classify(w) == [], (hex(w), classify(w))
    print("self-test OK")


tot_ascii = {}


def exec_mappings(f):
    hdr = f.read(0x18)
    if hdr[:7] != b"dyld_v1":
        return None
    off, cnt = struct.unpack_from("<II", hdr, 0x10)
    f.seek(off)
    out = []
    for _ in range(cnt):
        addr, size, foff, maxp, initp = struct.unpack("<QQQII", f.read(32))
        if initp & 4:
            out.append((foff, size))
    return out


def printable(w):  # all 4 bytes printable ASCII => almost surely string data, not code
    return all(0x20 <= (w >> s) & 0xff <= 0x7e for s in (0, 8, 16, 24))


def scan(path, tot, first):
    nwords = 0
    per = dict.fromkeys(NAMES, 0)
    with open(path, "rb", buffering=0) as f:
        maps = exec_mappings(f)
        if maps is None:
            return None
        CH = 32 << 20
        for foff, size in maps:
            f.seek(foff)
            done = 0
            while done < size:
                buf = bytearray(min(CH, size - done))
                n = f.readinto(buf)
                if n != len(buf):
                    raise IOError("short read " + path)
                a = array("I")
                a.frombytes(buf)
                hi = array("H")
                hi.frombytes(buf)
                hi = hi[1::2]
                nwords += len(a)
                for i in compress(range(len(a)), map(TAB.__getitem__, hi)):
                    w = a[i]
                    for n_ in classify(w):
                        per[n_] += 1
                        tot[n_] += 1
                        if printable(w):
                            tot_ascii[n_] += 1
                            continue
                        if len(first[n_]) < 3:
                            first[n_].append((os.path.basename(path), foff + done + i * 4, w))
                done += len(buf)
    return nwords, per


def main():
    args = sys.argv[1:]
    if "--self-test" in args:
        self_test()
        return
    self_test()
    base = next((a for a in args if not a.startswith("-")), DEFAULT)
    files = [base] + sorted(
        p for p in glob.glob(base + ".*") if p.rsplit(".", 1)[1].isdigit()
    )
    tot = dict.fromkeys(NAMES, 0)
    tot_ascii.update(tot)
    first = {n: [] for n in NAMES}
    perfile = {}
    t0 = time.time()
    total_words = 0
    for p in files:
        r = scan(p, tot, first)
        if r is None:
            continue
        nw, per = r
        total_words += nw
        perfile[os.path.basename(p)] = per
        print("%-32s %12d exec words  %6.0fs" % (os.path.basename(p), nw, time.time() - t0),
              file=sys.stderr, flush=True)
    print("\nNOTE: counts are raw pattern matches in exec mappings; data embedded in text "
          "gives some false positives (cstrings/ASCII share the exec mapping; 'non-ASCII' drops words whose 4 bytes are all printable ASCII).")
    print("Exec words scanned: %d (%.1f MB)\n" % (total_words, total_words * 4 / 1e6))
    print("%-34s %10s %10s  first 3 non-ASCII (file, offset, word)" % ("class", "raw", "non-ASCII"))
    for n in NAMES:
        ex = "; ".join("%s+0x%x=0x%08x" % x for x in first[n])
        print("%-34s %10d %10d  %s" % (n, tot[n], tot[n] - tot_ascii[n], ex))
    print("\nPer-file non-zero counts:")
    for fn, per in perfile.items():
        nz = {k: v for k, v in per.items() if v}
        print(" ", fn, nz)
    print("\nelapsed %.1fs" % (time.time() - t0))


if __name__ == "__main__":
    main()
