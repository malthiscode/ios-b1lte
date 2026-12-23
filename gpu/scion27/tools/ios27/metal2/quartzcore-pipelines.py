#!/usr/bin/env python3
"""quartzcore-pipelines.py JOURNAL NAMES > OUT : the pipelines QuartzCore can ask of fixed_frag_lph_cph on this phone, as
a journal for mm-pipelines.

A specialized name spells its constants: TimgBvcmA3Xhf_IsrcCcl is texture function img, blend vcm, three attachments,
image src clamped. constants() is that spelling (iOS 27.2, 24B119; the codes are the indices of QuartzCore's own tables of
names) and must give every name of the journal exactly, or say it does not know a piece. NAMES holds QuartzCore's list of pipelines to prepare, one a line
(P<format>_<name>, strings of the dyld cache): made for other displays, so only its texture functions, blends and images
are taken; formats and targets are those of the journal."""
import collections, itertools, re, sys

BASE = "fixed_frag_lph_cph"


def codes(names):
    return {n: i for i, n in enumerate(names.split())}


TEXTURE = codes("clr img ida cim cid mua m1a lrp lrc lra add spl s1a cma pnc bds bco bim c33 c3b c3s c4b c4p c3a "
                "c3x c4x bia ds4 ds6 ds8 ups db2 db4 nb7 n11 n15 n19 n23 n27 vrd vrc vrb cab cam dpm sb3 rbw axl "
                "rad rac r2e con bvc vcm vdk vlt map mpc crv dfv dff dfg dcg dfs dfp dgh dgd kfh dkf sgr gba gbb "
                "gbc gbd gbe gbf gbg gbh gsa gsb gsc gsd gse gsf gsg gsh gfg gfs hue clm hom rim srm bri brj dgf "
                "dgg bro rio opa met srl ega egm sdr ast alt p3c edc ced edr s2l l2s lub aup alm stl sta sai pc0 "
                "pc1 prc ps0 pcr pbl peo bib irb")
IMAGE_FUNCTION = codes("src xrg sar sxr bra brx ara arx blk sqr cir sup si0 si1 rrg uec ues crf scf ref rsd scd "
                       "usd clr red alp ybr w30 fil fls stk sts inv sa1 sr1 srg ryb wht grn blu r3p y3p dst ayc "
                       "byr ycp dfr dfa")
BLEND = codes("clr cpy dst sov sin sot sap dov din dot dap xor add sbs sbd mul scn min max ldg exc sod adi sbi acp "
              "aml pld pdi mpy ovl drk ltn cdg cbn slt hlt dif sbt div lbn llt pin bcm vcm vds vls vdr vlr vlc vci "
              "dso lso dlc cli hue sat col lum dfu dfs sds adc asb non")
COLOUR = codes("nl mt c0 c1 c2 c3 c4 lc 1d 3d 4d sd cs hd ch pd cp ls pt fs rw r1")
# seen in journals: an image function is sampled from an image, computed from its coordinates, or read from the target
SAMPLED = "src xrg ara red alp srg grn dfr sr1".split()
COMPUTED = "sqr cir sup si0 si1 rrg uec ues rsd scd usd clr".split()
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
        if f not in SAMPLED and f not in COMPUTED and f != "dst":
            return None
        k[f"image_function{i}"], k[f"coord_function{i}"] = IMAGE_FUNCTION[f], 5 if ccl else 0
        if f == "dst":
            k["dest_count"] = 1
        elif f != "clr":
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
wrong = {n: got and {a: (got[a], v) for a, v in k.items() if got[a] != v} for n, k in seen.items() if (got := constants(n, zero)) not in (k, None)}
if wrong:
    sys.exit("spellings not understood:\n" + "\n".join(f"{n}: {w}" for n, w in wrong.items()))

shapes, blends, unknown = set(), collections.defaultdict(set), set()
for m in filter(None, map(NAME.match, seen)):
    shapes.add((m[1], m[5], m[9]))
    blends[m[1]].add(m[2])
known = set(blends)     # what else a texture function needs (dest_count, a second image) is not in its name: seen ones only
for name in open(sys.argv[2]).read().split():
    m = APPLE.match(name)
    if m and m[1] not in known:
        unknown.add(f"T{m[1]}{m[4]}")
    elif m:
        shapes.add((m[1], m[3], m[4]))
        blends[m[1]].add(m[2])
blends["img"] = blends["cim"] = blends["img"] | blends["cim"]

names = {}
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
