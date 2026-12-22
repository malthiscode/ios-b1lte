#!/usr/bin/env python3
"""compiler-id.py [OUT.h] : 64 bits of a hash over everything of ours that decides a shader's code (the AIR front end, src/air.c, the compiler's
patches). In libmali_metal and in every shader pack: one made by another compiler is not read (src/air.c, mm_pack_open)."""
import glob, hashlib, os, sys

here = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../..")
files = [f for p in ("tools/mesa/air/*.[ch]", "tools/mesa/air/*.py", "mali-metal/src/air.c", "tools/ios27/mesa-ios/mesa26-*bifrost*.patch")
         for f in sorted(glob.glob(os.path.join(here, p)))]
h = hashlib.sha256()
for f in files:
    h.update(os.path.basename(f).encode() + b"\0" + hashlib.sha256(open(f, "rb").read()).digest())
value = h.hexdigest()[:16]
if len(sys.argv) < 2:
    print(value)
else:
    text = f"#define MM_COMPILER_ID 0x{value}ull\n"
    if not os.path.exists(sys.argv[1]) or open(sys.argv[1]).read() != text:
        open(sys.argv[1], "w").write(text)
