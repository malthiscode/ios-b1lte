#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run every host test (tests/test*.py, tests/test*.sh) and print "name<TAB>exit code" lines, then a summary.

  python3 tests/run.py [-j N] [--out FILE.tsv] [--compare OLD.tsv] [NAME_GLOB ...]

--compare lists the tests whose result changed against an earlier --out file (pass->fail is a regression).
Each test runs from the repository root with a 600 s limit; its output goes to out/tests/NAME.log.
"""
import argparse, concurrent.futures, fnmatch, pathlib, subprocess, sys

R = pathlib.Path(__file__).resolve().parents[1]


def run(t, logs):
    cmd = [sys.executable, str(t)] if t.suffix == '.py' else ['bash', str(t)]
    with open(logs / f'{t.name}.log', 'wb') as log:
        try:
            return subprocess.run(cmd, cwd=R, stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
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
    bad = [n for n, c in res.items() if c != 0]
    print(f'{len(res) - len(bad)} passed, {len(bad)} failed', file=sys.stderr)
    if o.compare:
        old = dict(l.split('\t') for l in pathlib.Path(o.compare).read_text().splitlines() if l)
        for n, c in res.items():
            was = old.get(n)
            if was is not None and (was == '0') != (c == 0):
                print(f'CHANGED {n}: {was} -> {c}', file=sys.stderr)
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
