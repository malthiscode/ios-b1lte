#!/usr/bin/env python3
"""smooth-test.py OUT.txt : the same walk over the phone's interface each time, by USB, and what the frames did meanwhile.

Apps opened and closed, cover sheet, Control Center, pages, lock and unlock: about 80 s, the phone in nobody's hands and
without a passcode. OUT.txt keeps every console line, with a "== STEP" line before each gesture; OUT.txt.mtl2 the lines the
native Metal driver wrote during the walk. The kernel's per-second "fps:" lines need the boot-arg tl_console=1; without them
a step has no figures of its own and only the totals are said.
"""
import importlib.util, os, re, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
MTL2 = '/var/local/mtl2.log'
UP, HOME = 'touch 500 995 500 300 200', 'touch 500 997 500 450 120'
COVER_DOWN, CC_DOWN = 'touch 300 3 300 850 350', 'touch 930 3 930 600 300'
LEFT, RIGHT = 'touch 850 500 150 500 200', 'touch 150 500 850 500 200'
APPS = ('com.apple.Preferences', 'com.apple.mobilesafari', 'com.apple.calculator')
STEPS = [(f'{a} {n}', c) for n in (1, 2) for app in APPS
         for a, c in ((f'open {app.split(".")[-1]}', f'sb launch {app}'), (f'close {app.split(".")[-1]}', HOME))]
STEPS += [(f'{a} {n}', c) for n in (1, 2) for a, c in (
    ('cover sheet down', COVER_DOWN), ('cover sheet up', UP), ('control center', CC_DOWN), ('control center away', UP),
    ('page left', LEFT), ('page right', RIGHT), ('lock', 'button lock'), ('wake', 'button home'), ('unlock', UP))]
WAITS = ('creates', 'imports', 'compiles', 'queued', 'cache sync', 'submits', 'scheduled to done')
GAP = re.compile(r'([\d.]+) since the last commit: \d+ passes, new to commit ([\d.]+) \(creates \d+ in ([\d.]+), imports \d+ in '
                 r'([\d.]+), compiles \d+ in ([\d.]+)\), queued ([\d.]+), cache sync ([\d.]+), submits ([\d.]+), '
                 r'scheduled to done ([\d.]+)')


def summary(lines, mtl2):
    """[text lines] of a walk's console lines and the driver's new lines"""
    out, step, steps = [], '(before)', {}
    for l in lines:
        if l.startswith('== '):
            step = l[3:]
        m = re.search(r'fps: \S+ (\d+) frames, ([\d.]+) a second .*longest (\d+) ms, (\d+) over 20 ms, (\d+) over 34', l)
        if m:
            s = steps.setdefault(step, [0, 0, 0, 0])
            s[0] += int(m[1])
            s[1] = max(s[1], int(m[3]))
            s[2] += int(m[4])
            s[3] += int(m[5])
    for name, s in steps.items():
        out.append(f'{name:28} {s[0]:4} frames, longest {s[1]:5} ms, {s[2]:3} over 20 ms, {s[3]:3} over 34')
    five = [(int(m[1]), int(m[2])) for l in lines if (m := re.search(r'(\d+) frames in (\d+) ms \(.*in the driver', l))]
    late = sum(int(m[1]) for l in lines if (m := re.search(r'(\d+) swaps came a refresh late', l)))
    out.append(f'total: {sum(f for f, _ in five)} frames in {sum(t for _, t in five) / 1000:.0f} s, {late} swaps late, '
               f'{sum("did not finish" in l for l in lines)} failed GPU jobs, '
               f'{sum("crossed memory high" in l for l in lines)} programs killed at their memory limit')
    gaps = [[float(x) for x in m.groups()] for l in mtl2 if 'backboardd]' in l and 'slowest gaps' in l for m in GAP.finditer(l)]
    for g in sorted(gaps, reverse=True)[:15]:
        why = max(zip(g[2:], WAITS))
        out.append(f'gap {g[0]:7.1f} ms: ' + (f'{why[1]} {why[0]:.1f} ms' if why[0] > 0.3 * g[0] else
                                              'not in the driver (CPU, an earlier frame, or nothing to draw)'))
    ms, names = {}, {}
    for l in mtl2:
        m = re.search(r'\[\d+ ([^\]]+)\]: mali-metal: B2L compiled \w+ (\w+) in (\d+) ms', l)
        if m:
            k = f'{m[1]} {m[2]}'
            names[k], ms[k] = names.get(k, 0) + 1, ms.get(k, 0) + int(m[3])
    out += [f'compiled {names[k]} x {k}: {ms[k]} ms' for k in sorted(ms, key=ms.get, reverse=True)[:10]]
    return out


def main(path):
    spec = importlib.util.spec_from_file_location('b2l_usb', os.path.join(HERE, 'b2l-usb.py'))
    usb = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(usb)
    p, lines = usb.Port(), []
    list(p.lines(0.3))
    usb.unlock(p)
    before = usb.pull(p, MTL2, path + '.mtl2')
    for name, command in STEPS:
        lines.append(f'== {name}')
        p.send(command)
        lines += p.lines(2.6)
    lines += p.lines(4)         # the last five-second line, the driver's last ten seconds
    usb.pull(p, MTL2, path + '.mtl2')
    data = open(path + '.mtl2', 'rb').read()[before:]
    open(path + '.mtl2', 'wb').write(data)
    open(path, 'w').write('\n'.join(lines) + '\n')
    print('\n'.join(summary(lines, data.decode(errors='replace').split('\n'))))


def self_test():
    gap = ('MTL2[36 backboardd]: mali-metal: slowest gaps (ms): 1030.9 since the last commit: 31 passes, new to commit 964.8 '
           '(creates 4 in 943.3, imports 9 in 3.8, compiles 0 in 0.0), queued 0.5, cache sync 4.3, submits 11.8, scheduled to '
           'done 983.5, waitUntilScheduled 19.1')
    out = summary(['== lock 1', 'fps: 1.2: 30 frames, 29.0 a second while moving (29 in 999 ms), longest 80 ms, 5 over 20 ms, 2 over 34'], [gap])
    assert out[0].split()[:3] == ['lock', '1', '30'] and out[2].endswith('scheduled to done 983.5 ms'), out


if len(sys.argv) != 2:
    sys.exit(__doc__)
self_test()
main(sys.argv[1])
