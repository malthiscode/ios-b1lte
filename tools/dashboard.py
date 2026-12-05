#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Tableau de bord du port : l'état du téléphone, les builds et les écritures en cours, rafraîchi toutes les 2 s.

  python3 tools/dashboard.py          en continu (Ctrl-C pour sortir)
  python3 tools/dashboard.py --once   une seule fois

Téléphone : TWRP (adb recovery), Android (adb device), console USB du noyau (/dev/cu.usbmodem01, libre ou occupée par
une capture), ou rien. Builds (noyau, EFI/firmware, pilote Metal, Mesa, paquet BOOT) et écritures (lecture de SYSTEM,
blocs écrits, flash de BOOT) : trouvés par leurs processus. Avancement d'un build = fichiers objets refaits depuis son
départ / fichiers objets du build précédent (une estimation). Journaux : la dernière ligne du plus récent de out/logs/.
Ne lit jamais le port USB (une capture en cours le garde) et n'écrit rien sur le téléphone.
"""
import os, re, subprocess, sys, time
from pathlib import Path

R = Path(__file__).resolve().parents[1]
ADB = Path.home() / 'Developer/android/platform-tools/adb'
PORT = '/dev/cu.usbmodem01'
SYSTEM_BYTES = 7340032000
# (nom, motif du processus, dossier d'objets, extension) ; le dossier sert à l'avancement
BUILDS = [
    ('noyau iOS', r'build-kernel\.sh', R / 'out/xnu-b2l-ref', '.o'),
    ('EFI / firmware', r'build-efi\.sh|build\.py .*-p ', R / 'out/mu/Build', '.obj'),
    ('pilote Metal', r'build-metal-scion\.sh|build-metal-macos\.sh', None, None),
    ('Mesa', r'build-mesa\.sh|ninja -C .*mesa', None, None),
    ('paquet BOOT', r'package-boot\.py', None, None),
    ('arbre source', r'srctree\.py', None, None),
]
WRITES = [
    ('SYSTEM (ajout d\'un set)', r'system-add-set\.sh|system-add-gl\.sh'),
    ('écriture par blocs', r'flash-delta\.sh'),
    ('flash BOOT', r'flash-boot\.sh'),
]


def run(cmd, timeout=3):
    try:
        return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout).stdout
    except (OSError, subprocess.TimeoutExpired):
        return ''


def processes():
    """[(pid, secondes depuis le départ, ligne de commande)]"""
    out = []
    for line in run(['ps', '-axo', 'pid=,etime=,command=']).splitlines():
        m = re.match(r'\s*(\d+)\s+(\S+)\s+(.*)', line)
        if not m:
            continue
        t = [int(x) for x in re.split('[-:]', m.group(2))]
        secs = sum(v * k for v, k in zip(reversed(t), (1, 60, 3600, 86400)))
        out.append((int(m.group(1)), secs, m.group(3)))
    return out


def phone():
    st = run([str(ADB), 'get-state']).strip()
    if st == 'recovery':
        return 'TWRP (adb recovery)'
    if st == 'device':
        return 'Android (adb)'
    if os.path.exists(PORT):
        busy = run(['lsof', PORT]).strip() != ''
        return 'console USB du noyau détectée' + (' (occupée par une capture)' if busy else ' (libre)')
    return 'non vu (ni adb ni console USB)'


def bar(done, total, w=30):
    f = 0 if total <= 0 else min(w, int(done * w / total))
    pct = '' if total <= 0 else f' {min(100, 100 * done // total):3d} %'
    return '[' + '#' * f + '.' * (w - f) + ']' + pct


def objects(folder, ext, since):
    """(refaits depuis `since`, au total) pour les fichiers `ext` sous `folder`"""
    new = total = 0
    for dirpath, _, files in os.walk(folder):
        for f in files:
            if f.endswith(ext):
                total += 1
                try:
                    new += os.stat(os.path.join(dirpath, f)).st_mtime >= since
                except OSError:
                    pass
    return new, total


def last_line(path):
    try:
        with open(path, 'rb') as f:
            f.seek(max(0, os.path.getsize(path) - 4096))
            lines = [l for l in f.read().decode('utf-8', 'replace').splitlines() if l.strip()]
        return lines[-1][:100] if lines else ''
    except OSError:
        return ''


def screen():
    now = time.time()
    ps = processes()
    out = [f'Tableau de bord S10 — {time.strftime("%H:%M:%S")}', '', f'Téléphone : {phone()}', '', 'Builds :']
    any_build = False
    for name, pat, folder, ext in BUILDS:
        mine = [(p, s, c) for p, s, c in ps if re.search(pat, c) and 'dashboard' not in c]
        if not mine:
            continue
        any_build = True
        secs = max(s for _, s, _ in mine)
        line = f'  {name:16} en cours depuis {secs // 60} min {secs % 60:02d} s'
        if folder is not None and folder.exists():
            new, total = objects(folder, ext, now - secs)
            line += f'  {bar(new, total)}  {new}/{total} objets'
        out.append(line)
    if not any_build:
        out.append('  aucun')
    out += ['', 'Écritures sur le téléphone :']
    any_write = False
    for name, pat in WRITES:
        mine = [(p, s, c) for p, s, c in ps if re.search(pat, c)]
        if not mine:
            continue
        any_write = True
        secs = max(s for _, s, _ in mine)
        out.append(f'  {name:24} en cours depuis {secs // 60} min {secs % 60:02d} s')
        if 'SYSTEM' in name:
            live = R / 'out/live/b1l-system-live.img'
            if live.exists() and live.stat().st_mtime > now - 10:
                n = live.stat().st_size
                out.append(f'    lecture de SYSTEM    {bar(n, SYSTEM_BYTES)}  {n >> 20}/{SYSTEM_BYTES >> 20} Mo')
    if not any_write:
        out.append('  aucune')
    logs = sorted((R / 'out/logs').glob('*.log'), key=lambda p: p.stat().st_mtime, reverse=True)[:6]
    if logs:
        out += ['', 'Derniers journaux (out/logs) :']
        for p in logs:
            out.append(f'  {p.name} ({time.strftime("%H:%M", time.localtime(p.stat().st_mtime))}) : {last_line(p)}')
    return '\n'.join(out)


def main(argv):
    if '--once' in argv:
        print(screen())
        return 0
    try:
        while True:
            s = screen()
            sys.stdout.write('\x1b[H\x1b[2J' + s + '\n')
            sys.stdout.flush()
            time.sleep(2)
    except KeyboardInterrupt:
        return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
