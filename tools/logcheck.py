#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""What a boot log says, part by part: which drivers came up, which stopped (and the line that says so), which were
switched off by a boot-arg. The first thing to read after a run on the phone.

  python3 tools/logcheck.py LOG...            one summary per log
  python3 tools/logcheck.py --all LOG         also every line each part matched
  python3 tools/logcheck.py --against OLD NEW what changed from one run to the other; exit 1 if a part that was ok is not
  python3 tools/logcheck.py --self-test

A part's state: ok (a line says it came up), STOPPED (a line says it failed or gave up; shown), disabled (a boot-arg
switched it off), said (lines of it, none of those), and absent parts are not listed. Exit 1 when something stopped or
the kernel panicked. Lines of different CPUs can be interleaved character by character in our logs, so patterns are
short literals searched anywhere in a line, and a part may be missed; the SYSTEM ring also wraps, so a log read from it
may start after the drivers came up ("not seen" is then not "stopped").
Method after hakios-xnu-kernel's tools/logcheck.py, written again for our drivers' own words (file:line in each row
was checked on 2026-12-05).
"""
import argparse
import re
import sys
from pathlib import Path

# (part, line prefix regex, came-up regexes, stopped regexes, disabled regexes)
PARTS = [
    ('CPU / SMP', r'B2L (CPU|SMP)', [r'8/8 CPUs initialized', r'timer and remote xcall verified'],      # B2LCPU.cpp:851,863
     [r'CPU_ON failed', r'xcall timeout', r'timed out'], []),
    ('Storage (UFS)', r'B2L (UFS|LOG)', [r'b2lufs0 and /dev/rb2lufs0 ready', r'native BSD devices ready'],  # b2l_ufs_disk.c:528,552
     [r'transport unavailable', r'GPT validation failed', r'invalid geometry', r'device node failed',
      r'command 0x\w+ failed', r'inherited host unavailable', r'rejected error='], []),
    ('Native cache', r'B2L NCACHE', [r'file storage ready', r'journal replay completed'],                # b2l_ufs_disk.c:491
     [r'provisioned file unavailable', r'no worker started', r'I/O failed', r'trim failed'], []),
    ('USB', r'(usb|B2L USB):', [r'usb: steps 1-', r'pull-up on', r'reset done in', r'the host .* the port'],  # redwood_dwc3.c:2588,2649
     [r'could not map the DWC3', r'PHY did not come up', r'usb: 3: failed', r'is not a DWC3', r'soft reset did not finish',
      r'FSYS0A is powered off', r'clock gate is shut', r'does not answer', r'FSYS0A powered off'],
     [r'off \(b2l_usb=0\)', r'no glue']),
    ('Haptic', r'B2L HAPTIC', [r'boot pulse', r'counts per period'],                                    # B2LHaptic.h:155,163
     [r'not taken.*driver off', r'no vibrator', r'stays closed', r'too fast to trust', r'too coarse'], [r'off \(b2l_haptic=0\)']),
    ('Battery', r'B2L (BATT|PWR)', [r'given to iOS', r'start \(read only\)', r'soc='],                 # B2LBattery.h:316,429,460
     [r'power source not made', r'pin map failed', r'read .* failed', r'off until the next start', r'thread start failed'], []),
    ('Panel / backlight', r'B2L (PANEL|BL)', [r'slider linked', r'nits -> AOR', r'setProperties on AppleCLCD'],  # B2LPanel.h:230,267
     [r'slider not linked', r'not mapped or no thread', r'DCS off'], [r'off \(b2l_panel=0\)']),
    ('Audio', r'B2L AUDIO', [r'ios-ready', r'amps-kept', r'ios-play amp=on'],                           # B2LAudio.h:752,913,1000
     [r'map failed', r'skipped', r'amps-off pins-restored', r'ios-fault'], [r'off \(b2l_audio=0\)']),
    ('Bluetooth', r'B2L BLUETOOTH', [r'THE RADIO IS UP', r'bring-up done', r'THE FIRMWARE RUNS', r'THE CHIP ANSWERS',
                                     r'client connected'],                                              # B2LBluetooth.cpp:445-895
     [r'map failed', r'thread start failed', r'no HCI answer', r'firmware not confirmed', r'no download'],
     [r'off \(b2l_bt=0\)']),
    ('Wi-Fi', r'(B2L WIFI[ :]|net:|HakiosWLAN:|wifi:)',
     [r'JOIN: joined', r'first IPv4 address', r'station attached', r'host ready', r'LINK: up after'],   # B2LWifi.cpp:789,2379,2702
     [r'LINK: down', r'unexpected (id|chip), stop', r'did not publish', r'\(secured\), stop', r'thread start failed',
      r'JOIN: failed', r'the link went down', r'IOCTL: .* timeout', r'did not start', r'no thread for the station'],
     [r'write skipped \(b2l_wifi=', r'LINK: skipped', r'FW: not started']),
    ('Touch / buttons', r'B2L (HID|HIDSystem|TOUCH|INPUT)', [r'touch registered', r'buttons registered', r'HIDSystem: published'],
     [r'paused after 3 transfer failures', r'init refused'], []),                                       # B2LHID.cpp:602,648
    ('Keystore', r'B2L AKS', [r'no-passcode service registered'], [], []),                              # B2LKeyStore.cpp:51
    ('GPU (Mali)', r'(mali|HakiosMali|B2L MALI):', [r'the GPU is there for programs', r'HakiosMali started'],  # b2l_mali_core.c:2279
     [r'FAILED', r'not there for programs', r'not going on', r'did not power up', r'the governor stops',
      r'service did not start', r'cannot create the service'], [r'b2l_mali=0: not started', r'mali_gov=1: not started']),
    ('GPU (Metal)', r'B2L METAL', [r'IOAcceleratorES published'],                                      # B2LMetalAccel.cpp:83
     [r'no IOAcceleratorES', r'not made', r'did not start', r'back to B2LMetalV3'], []),
    ('Framebuffer', r'B2L (FB|ZC|SURF)', [r'first frame shown', r'first IOSurface frame copied', r'IOCoreSurfaceRoot registered'],
     [r'no boot framebuffer', r'setup failed', r'no vsync timer', r'zero-copy OFF'], []),               # B2LFramebuffer.cpp:703
    ('Thermal', r'B2L THERMAL', [r'big=.* mid=.* little=', r'kHz \(level', r'code='],                   # B2LCPU.cpp:459,532,538
     [r'TMU map failed', r'thread start failed'], []),
]
STARTED = re.compile(r'Darwin Kernel Version|B2L GIC: GICv2 IRQ ready|commence primary ignition')
PANIC = re.compile(r'panic\(cpu \d+ caller|B2L FIRST PANIC|B2L FAULT: MPIDR|B2L INIT EXIT|B2L HANG:')


def states(text):
    """(started, first panic line or None), {part: (state, deciding line, its lines)}"""
    lines = text.split('\n')
    started = any(STARTED.search(l) for l in lines)
    panic = next(((n, l.strip()) for n, l in enumerate(lines, 1) if PANIC.search(l)), None)
    parts = {}
    for name, prefix, up, stop, off in PARTS:
        own = [l.strip() for l in lines if not l.startswith('U ') and re.search(prefix, l)]
        if not own:
            continue
        hit = lambda pats: next((l for p in pats for l in own if re.search(p, l)), None)   # first pattern wins: they go from furthest to nearest
        stopped, came, disabled = hit(stop), hit(up), hit(off)
        if stopped:
            parts[name] = ('STOPPED', stopped, own)
        elif came:
            parts[name] = ('ok', came, own)
        elif disabled:
            parts[name] = ('disabled', disabled, own)
        else:
            parts[name] = ('said', own[-1], own)
    return (started, panic), parts


def check(text, everything=False, out=sys.stdout):
    (started, panic), parts = states(text)
    print(f'kernel: {"started" if started else "no start line (log starts later, or did not boot)"}; '
          + (f'PANIC at line {panic[0]}: {panic[1][:150]}' if panic else 'no panic'), file=out)
    width = max((len(n) for n in parts), default=0)
    for name, (state, why, own) in parts.items():
        print(f'  {name:{width}}  {state:8}  {why[:150]}', file=out)
        if everything:
            for l in own:
                print(f'  {"":{width}}            {l[:150]}', file=out)
    if not parts:
        print('  (no line of any part)', file=out)
    return panic is not None or any(s == 'STOPPED' for s, _, _ in parts.values())


def against(old_text, new_text, out=sys.stdout):
    (old_k, old), (new_k, new) = states(old_text), states(new_text)
    worse = False
    if (old_k[1] is None) != (new_k[1] is None):
        print(f'kernel panicked: {"no" if old_k[1] is None else "yes"} -> {"no" if new_k[1] is None else "yes"}', file=out)
        worse |= new_k[1] is not None
    changed = 0
    for name in (p[0] for p in PARTS):
        a, b = old.get(name, ('(nothing)', '', [])), new.get(name, ('(nothing)', '', []))
        if a[0] != b[0]:
            changed += 1
            print(f'  {name}: {a[0]} -> {b[0]}' + (f'   {b[1][:140]}' if b[1] else ''), file=out)
            worse |= a[0] == 'ok' and b[0] != 'ok'
    if not changed:
        print('  every part as it was', file=out)
    return worse


def self_test():
    import io
    good = ('Darwin Kernel Version 25.5.0: x\nB2L UFS: /dev/b2lufs0 and /dev/rb2lufs0 ready (read-only)\n'
            'mali: came up to step 9: the GPU is there for programs to draw with\nB2L AUDIO: off (b2l_audio=0)\n'
            'U wifid| B2L WIFI JOIN: failed, error 5\n')
    (started, panic), p = states(good)
    assert started and panic is None
    assert p['Storage (UFS)'][0] == 'ok' and p['GPU (Mali)'][0] == 'ok' and p['Audio'][0] == 'disabled'
    assert 'Wi-Fi' not in p                     # a program's line is not the driver's
    bad = good.replace('came up to step 9: the GPU is there', 'step 4: FAILED; came up to step 3: not there') + \
        'panic(cpu 2 caller 0xfffffe0007a1b2c4): boom\n'
    assert check(bad, out=io.StringIO()) and not check(good, out=io.StringIO())
    o = io.StringIO()
    assert against(good, bad, out=o) and 'GPU (Mali): ok -> STOPPED' in o.getvalue()
    assert not against(good, good, out=io.StringIO())
    print('self-test OK')
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('logs', nargs='*', metavar='LOG')
    ap.add_argument('--all', action='store_true')
    ap.add_argument('--against', metavar='OLD')
    ap.add_argument('--self-test', action='store_true')
    o = ap.parse_args(argv)
    if o.self_test:
        return self_test()
    read = lambda p: Path(p).read_bytes().decode('utf-8', 'replace')
    if o.against:
        if len(o.logs) != 1:
            ap.error('--against OLD NEW')
        print(f'{o.against} -> {o.logs[0]}:')
        return 1 if against(read(o.against), read(o.logs[0])) else 0
    if not o.logs:
        ap.error('name a log')
    bad = False
    for log in o.logs:
        print(f'{log}:')
        bad |= check(read(log), o.all)
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
