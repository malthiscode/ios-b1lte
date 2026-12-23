#!/usr/bin/env python3
"""quartzcore-pipelines.py JOURNAL NAMES > OUT : the pipelines QuartzCore can ask of fixed_frag_lph_cph on this phone, as
a journal for mm-pipelines.

A specialized name spells its constants: TimgBvcmA3Xhf_IsrcCcl is texture function img, blend vcm, three attachments,
image src clamped. constants() is that spelling (iOS 27.2, 24B119; the codes are the indices of QuartzCore's own tables of
names) and must give every name of the journal exactly. NAMES holds QuartzCore's list of pipelines to prepare, one a line
(P<format>_<name>, strings of the dyld cache): made for other displays, so only its texture functions, blends and images
are taken; formats and targets are those of the journal."""
import collections, itertools, re, sys

BASE = "fixed_frag_lph_cph"
TEXTURE = dict(img=1, ida=2, cim=3, mua=5, spl=0xb, cma=0xd, bds=0xf, c33=0x12, c3s=0x14, c4b=0x15, c4p=0x16, vcm=0x35,
               dff=0x3c, dfg=0x3d, kfh=0x43, dkf=0x44, sdr=0x68)
BLEND = dict(pld=0x1a, ovl=0x1d, bcm=0x2a, vcm=0x2b, dso=0x32, dfu=0x3a)
# an image function: sampled from an image, computed from its coordinates, or read from the target
SAMPLED = dict(src=0, xrg=1, ara=6, rrg=0xe, red=0x18, alp=0x19, srg=0x23, grn=0x26, dfr=0x2e)
COMPUTED = dict(sqr=9, cir=0xa, sup=0xb, si0=0xc, si1=0xd, rsd=0x14, scd=0x15)
TARGET = dict(dst=0x2a)
COLOUR = dict(nl=0, mt=1, c0=2, c1=3, c2=4, c3=5, c4=6)
NAME = re.compile(r"(?:T([a-z0-9]{3}))?(?:B([a-z]{3}))?A(\d)(S1)?(Lln)?Xh(v?)f(u?)(n?)((?:_I[a-z0-9]{3}(?:Ccl)?(?:M\d)?(?:N3O\w+?)?(?=_|$))*)$")
APPLE = re.compile(r"P\w+?_(?:T([a-z0-9]{3}))?(?:B([a-z]{3}))?A\d(?:S1)?(Lln)?Xh[a-z]*((?:_I\w+?)*)$")
IMAGE = re.compile(r"_I([a-z0-9]{3})(Ccl)?(?:M(\d))?(?:N3O((?:[a-z][a-z0-9]){5,6}?)(Xq)?)?(?=_|$)")


def constants(name, zero):
    """The constants a name spells, or None for a piece no journal has shown."""
    m = NAME.match(name)
    if not m or m[1] and m[1] not in TEXTURE or m[2] and m[2] not in BLEND:
        return None
    images = IMAGE.findall(m[9])
    if len(images) != m[9].count("_I"):
        return None
    k = dict.fromkeys(zero, 0)
    k["framebuffer_fetch"], k["blend_function"], k["attachment_count"] = 1, BLEND[m[2]] if m[2] else 0x3f, int(m[3])
    k["texture_function"] = TEXTURE[m[1]] if m[1] else 0
    k["dest_index"], k["unbounded_range"], k["perspective"], k["vertex_layout"] = bool(m[4]), bool(m[7]), bool(m[6]), bool(m[5])
    k["dest_count"] = bool(m[2]) or m[1] in ("bds", "vcm")
    if m[8]:
        k["has_noise_scale"] = k["has_noise_tex"] = 1
        k["noise_width"] = 0x20
    k["image_count"] = len(images)
    for i, (f, ccl, memoryless, ops, opaque) in enumerate(images):
        code = {**SAMPLED, **COMPUTED, **TARGET}.get(f)
        if code is None:
            return None
        k[f"image_function{i}"], k[f"coord_function{i}"] = code, 5 if ccl else 0
        if f in TARGET:
            k["dest_count"] = 1
        else:
            k[f"texcoord_count{i}"] = 1
        if f in SAMPLED:
            k["has_lod_bias"] = k[f"plane_count{i}"] = 1
            k[f"memoryless_index{i}"] = int(memoryless) + 1 if memoryless else 0
            k[f"has_image_{i}A"] = not memoryless
        if ops:
            codes = [COLOUR.get(ops[j:j + 2]) for j in range(0, 8, 2)]
            if None in codes:
                return None
            k[f"color_opcodes{i}"] = int.from_bytes(bytes(codes), "big")
            k[f"color_inputs{i}"], k[f"color_opaque{i}"], k["has_color_params"] = 3, bool(opaque), 1
    if m[1] == "dfg":
        k["has_image_1A"] = 1
    return {f"fc_{a}": f"{zero[a][0]}:{int(v):0{zero[a][1]}x}" for a, v in k.items()}


seen, vertex, formats = {}, {}, collections.defaultdict(set)
for line in open(sys.argv[1], errors="replace"):
    m = re.match(r"S .*? name=(\S+)->(\S+) k=(.*?)(?: \||$)", line)
    if m and m[1] == BASE:
        seen[m[2]] = dict(k.split(":", 1) for k in m[3].split())
    m = re.search(r"label=com\.apple\.coreanimation\.\S+ (.*?) \| v (.*?) *\| f (\S+)", line) if line[:2] == "R " else None
    if m and m[3] in seen:
        k = seen[m[3]]
        vertex[k["fc_texcoord_count0"], k["fc_texcoord_count1"], k["fc_vertex_layout"], k["fc_perspective"]] = m[2]
        formats[k["fc_attachment_count"]].add(tuple(c.split(":")[0][3:] for c in m[1].split() if c[0] == "c"))
zero = {k[3:]: (v.split(":")[0], len(v.split(":")[1])) for k, v in next(iter(seen.values())).items()}
for name, k in seen.items():
    got = constants(name, zero)
    if got != k:
        sys.exit(f"{name}: {got and {a: (got[a], v) for a, v in k.items() if got[a] != v}}: the spelling is not understood")

shapes, blends = set(), collections.defaultdict(set)
for name in seen:
    m = NAME.match(name)
    shapes.add((m[1], m[5], m[9]))
    blends[m[1]].add(m[2])
for name in open(sys.argv[2]).read().split():
    m = APPLE.match(name)
    if m:
        shapes.add((m[1], m[3], m[4]))
        blends[m[1]].add(m[2])
blends["img"] = blends["cim"] = blends["img"] | blends["cim"]

names, unknown = {}, set()
for (t, l, i), a, s, n in itertools.product(sorted(shapes, key=str), "23", ("", "u", "S1u"), ("", "n")):
    for b in sorted(blends[t], key=str):
        if n and t not in ("img", "cim", "mua"):      # noise: only with these in the journal
            continue
        name = (f"T{t}" if t else "") + (f"B{b}" if b else "") + f"A{a}" + s[:-1] + (l or "") + "Xhf" + s[-1:] + n + i
        k = constants(name, zero)
        if k:
            names[name] = k
        else:
            unknown.add(f"T{t}B{b}{i}")
names.update(seen)
lines = 0
for name, k in names.items():
    v = vertex.get((k["fc_texcoord_count0"], k["fc_texcoord_count1"], k["fc_vertex_layout"], k["fc_perspective"]))
    spelled = " ".join(f"{x}:{y}" for x, y in k.items())
    print(f"S t=0 us=1 ok=1 name={BASE}->{name} k={spelled} | qc")
    for f in formats[k["fc_attachment_count"]] if v else ():
        colours = " ".join(f"c{j}={c}:15:0:1:0:0:1:0:0" for j, c in enumerate(f))
        print(f"R t=0 tid=1 main=0 us=1 ok=1 samples=1 topo=0 ds=0/0 label={name} {colours} | v {v} | f {name} {spelled} | qc")
        lines += 1
print(f"{len(seen)} names of the journal spelled right; {len(names)} names, {lines} pipelines; "
      f"{len(unknown)} shapes left out, a piece of theirs is in no journal: {' '.join(sorted(unknown))}", file=sys.stderr)
