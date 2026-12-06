#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run every host test (tests/test*.py, tests/test*.sh) and print "name<TAB>exit code" lines, then a summary.

  python3 tests/run.py [-j N] [--out FILE.tsv] [--compare OLD.tsv] [NAME_GLOB ...]

--compare lists the tests whose result changed against an earlier --out file (pass->fail is a regression).
Each test runs from the repository root with a 600 s limit; its output goes to out/tests/NAME.log.
A test that takes the kernel tree as its argument (sys.argv[1], or argparse 'xnu'/'overlay') gets the assembled tree
$XNU_PATH (default xnu/, built by: python3 tools/srctree.py kernel assemble); our files are there at their xnu paths.
scripts/ is on PYTHONPATH (b2l_board and the other script modules). Exit code 77 means skipped (a tool or data is missing).
"""
import argparse, concurrent.futures, fnmatch, os, pathlib, subprocess, sys

R = pathlib.Path(__file__).resolve().parents[1]
XNU = os.environ.get('XNU_PATH', str(R / 'xnu'))


def run(t, logs):
    cmd = [sys.executable, str(t)] if t.suffix == '.py' else ['bash', str(t)]
    src = t.read_text(errors='replace')
    if 'sys.argv[1]' in src or "add_argument('xnu'" in src:
        cmd += [XNU] * (2 if "add_argument('overlay'" in src else 1)
    with open(logs / f'{t.name}.log', 'wb') as log:
        try:
            env = dict(os.environ, PYTHONPATH=os.pathsep.join(filter(None, [str(R / 'scripts'), os.environ.get('PYTHONPATH')])))
            return subprocess.run(cmd, cwd=R, env=env, stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                                  timeout=600).returncode
        except subprocess.TimeoutExpired:
            return 'timeout'


def main():
    a = argparse.ArgumentParser()
    a.add_argument('-j', type=int, default=4)
    a.add_argument('--out')
    a.add_argument('--compare')
    a.add_argument('names', nargs='*')
    o = a.parse_args()
    tests = sorted(t for t in (R / 'tests').iterdir()
                   if t.name.startswith('test') and t.suffix in ('.py', '.sh')
                   and (not o.names or any(fnmatch.fnmatch(t.name, n) for n in o.names)))
    logs = R / 'out/tests'
    logs.mkdir(parents=True, exist_ok=True)
    with concurrent.futures.ThreadPoolExecutor(o.j) as ex:
        res = dict(zip((t.name for t in tests), ex.map(lambda t: run(t, logs), tests)))
    lines = [f'{n}\t{c}' for n, c in res.items()]
    print('\n'.join(lines))
    if o.out:
        pathlib.Path(o.out).write_text('\n'.join(lines) + '\n')
    bad = [n for n, c in res.items() if c not in (0, 77)]
    skipped = [n for n, c in res.items() if c == 77]
    print(f'{len(res) - len(bad) - len(skipped)} passed, {len(skipped)} skipped, {len(bad)} failed', file=sys.stderr)
    if o.compare:
        old = dict(l.split('\t') for l in pathlib.Path(o.compare).read_text().splitlines() if l)
        for n, c in res.items():
            was = old.get(n)
            if was is not None and (was in ('0', '77')) != (c in (0, 77)):
                print(f'CHANGED {n}: {was} -> {c}', file=sys.stderr)
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
