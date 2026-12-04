#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The kernel's sources: Apple's xnu (kernel/UPSTREAM) + our files (kernel/places) + our changes to Apple's files
(kernel/patches/series). The method is HakiOS's (hakios-xnu-kernel kernel/lib.sh), written again here.

  kernel.py assemble [--tree xnu] [--force]   make the tree that is compiled from the repository
  kernel.py export   [--tree xnu]             write the tree's changes back into the repository
  kernel.py verify   [--tree xnu]             the tree is exactly what the repository assembles (exit 1 if not)

The tree is a git checkout of UPSTREAM; its own changes are never committed there. assemble refuses to overwrite a
tree whose changes are not exported yet, unless --force.
"""
import argparse
import fnmatch
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

KERNEL = Path(__file__).resolve().parent
REPO = KERNEL.parent
PATCHES = KERNEL / 'patches'

# What the build makes or stages in the tree, and old copies: never the kernel's sources.
EXCLUDES = [
    'bsd/b2l_hfs/upstream/', 'bsd/pthread/b2l_libpthread/', 'libkern/crypto/b2l_bearssl/',  # staged (scripts/stage-*.py)
    'bsd/kern/b2l_userspace_payload.h', 'bsd/kern/b2l-userspace-payload.json',               # generated from the IPSW
    'iokit/Kernel/arm/b2l_build_epoch.h',                                                    # written by each build
    '*.before-*', '*bak', '*.orig', '*.rej', '*.[0-9][0-9][0-9][0-9]', '.DS_Store', '__pycache__/', '*.pyc',
]


def die(msg):
    sys.exit(f'kernel.py: {msg}')


def upstream():
    values = dict(line.split('=', 1) for line in (KERNEL / 'UPSTREAM').read_text().split() if '=' in line)
    return values['XNU_URL'], values['XNU_COMMIT']


def excluded(path):
    for pattern in EXCLUDES:
        if pattern.endswith('/'):
            if path.startswith(pattern) or f'/{pattern}' in f'/{path}':
                return True
        elif fnmatch.fnmatch(path, pattern) or fnmatch.fnmatch(os.path.basename(path), pattern):
            return True
    return False


def places():
    """[(repository dir, tree dir)]; the first whose tree dir is '.' takes new files."""
    result = []
    for line in (KERNEL / 'places').read_text().splitlines():
        line = line.split('#', 1)[0].split()
        if line:
            result.append((line[0], line[1]))
    if not any(t == '.' for _, t in result):
        die('kernel/places has no place for the tree\'s top (".")')
    return result


def overlay_files():
    """{tree path: repository path} of every file our places add to the tree."""
    files = {}
    for repo_dir, tree_dir in places():
        root = REPO / repo_dir
        if not root.is_dir():
            continue
        for p in sorted(root.rglob('*')):
            rel = p.relative_to(root).as_posix()
            if not p.is_file() or p.name == 'README.md' or excluded(rel):
                continue
            tree_path = os.path.normpath(f'{tree_dir}/{rel}')
            if tree_path in files:
                die(f'{tree_path} is in two places: {files[tree_path]} and {repo_dir}/{rel}')
            files[tree_path] = f'{repo_dir}/{rel}'
    return files


def series():
    """[(patch, [patterns])] in order; an indented line goes on with the patterns of the line above."""
    result = []
    for line in (PATCHES / 'series').read_text().splitlines():
        words = line.split('#', 1)[0].split()
        if words and line[0].isspace() and result:
            result[-1][1].extend(words)
        elif words:
            result.append((words[0], words[1:]))
    return result


def patch_for(path):
    for patch, patterns in series():
        for pattern in patterns:
            if (pattern.endswith('/') and path.startswith(pattern)) or fnmatch.fnmatch(path, pattern):
                return patch
    return None


def git(tree, *args, env=None, input=None, check=True):
    cmd = ['git', '-C', str(tree), '-c', 'core.quotepath=false', '-c', 'diff.noprefix=false',
           '-c', 'diff.mnemonicPrefix=false', '-c', 'core.autocrlf=false', *args]
    r = subprocess.run(cmd, env=env, input=input, capture_output=True, text=True)
    if check and r.returncode:
        die(f'git {" ".join(args[:3])}: {r.stderr.strip()}')
    return r.stdout


def write_excludes(tree):
    info = Path(tree) / '.git' / 'info'
    info.mkdir(parents=True, exist_ok=True)
    (info / 'exclude').write_text('# kernel/kernel.py EXCLUDES: made by the build, not sources\n' +
                                  ''.join(p + '\n' for p in EXCLUDES))


def check_tree(tree):
    if not (Path(tree) / '.git').exists():
        die(f'{tree} is not an assembled tree (run assemble)')
    head = git(tree, 'rev-parse', 'HEAD').strip()
    if head != upstream()[1]:
        die(f'{tree} is at {head}, not at UPSTREAM {upstream()[1]}')
    write_excludes(tree)


def with_index(tree, fn):
    with tempfile.TemporaryDirectory() as d:
        env = dict(os.environ, GIT_INDEX_FILE=f'{d}/index')
        git(tree, 'read-tree', 'HEAD', env=env)
        return fn(env)


def current_tree(tree):
    """The tree object of the tree as it is on disk (EXCLUDES left out)."""
    def fn(env):
        git(tree, 'add', '-A', '.', env=env)
        return git(tree, 'write-tree', env=env).strip()
    return with_index(tree, fn)


def assembled_tree(tree):
    """The tree object of UPSTREAM + places + patches as the repository has them."""
    files = overlay_files()
    shadow = [p for p in files
              if subprocess.run(['git', '-C', str(tree), 'cat-file', '-e', f'HEAD:{p}'], capture_output=True).returncode == 0]
    if shadow:
        die('our places hold whole copies of Apple files (make them patches): ' + ', '.join(shadow[:5]))

    def fn(env):
        if files:
            paths = [str(REPO / r) for r in files.values()]
            hashes = git(tree, 'hash-object', '-w', '--stdin-paths', input='\n'.join(paths) + '\n').split()
            info = ''.join(f'{"100755" if os.access(REPO / r, os.X_OK) else "100644"} {h}\t{t}\n'
                           for (t, r), h in zip(files.items(), hashes))
            git(tree, 'update-index', '--add', '--index-info', env=env, input=info)
        for patch, _ in series():
            if (PATCHES / patch).exists():
                git(tree, 'apply', '--cached', '--whitespace=nowarn', str(PATCHES / patch), env=env)
        return git(tree, 'write-tree', env=env).strip()
    return with_index(tree, fn)


def differences(tree, a, b):
    return git(tree, 'diff-tree', '-r', '--name-status', '--no-renames', a, b).strip()


def cmd_assemble(tree, force):
    url, commit = upstream()
    tree = Path(tree)
    if not tree.exists():
        tree.mkdir(parents=True)
        git(tree, 'init', '-q')
        git(tree, 'remote', 'add', 'origin', url)
        print(f'fetching xnu {commit[:12]}…')
        git(tree, 'fetch', '-q', '--depth', '1', 'origin', commit)
        git(tree, 'checkout', '-q', '--detach', 'FETCH_HEAD')
    check_tree(tree)
    want = assembled_tree(tree)
    have = current_tree(tree)
    pristine = git(tree, 'rev-parse', 'HEAD^{tree}').strip()
    if have == want:
        print(f'{tree}: already assembled')
        return
    if have != pristine and not force:
        die(f'{tree} has changes the repository does not have (run export first, or --force to lose them):\n' +
            differences(tree, want, have)[:3000])
    git(tree, 'checkout', '-q', '--', '.')
    git(tree, 'clean', '-q', '-fd')          # (EXCLUDES are in .git/info/exclude: kept)
    for tree_path, repo_path in overlay_files().items():
        dst = tree / tree_path
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(REPO / repo_path, dst)
    for patch, _ in series():
        if (PATCHES / patch).exists():
            git(tree, 'apply', '--whitespace=nowarn', str(PATCHES / patch))
    if current_tree(tree) != want:
        die('assembled tree differs from what the repository describes (bug)')
    print(f'{tree}: assembled')


def cmd_export(tree):
    tree = Path(tree)
    check_tree(tree)
    modified = [l.split('\t', 1) for l in git(tree, 'diff', '--name-status', '--no-renames', 'HEAD').splitlines()]
    new = [p for p in git(tree, 'ls-files', '--others', '--exclude-standard').splitlines()]
    by_patch, unthemed = {}, []
    for status, path in modified:
        patch = patch_for(path)
        if patch is None:
            unthemed.append(path)
        by_patch.setdefault(patch, []).append(path)
    if unthemed:
        die('no patch of kernel/patches/series takes: ' + ', '.join(unthemed))

    # our files: update, add (at the place that already has the file, else the top place), remove
    files = overlay_files()
    top = next(r for r, t in places() if t == '.')
    for path in new:
        repo_path = files.get(path, f'{top}/{path}')
        if not files.get(path):
            print(f'new file {path} -> {repo_path}')
        dst = REPO / repo_path
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(tree / path, dst)
    for path, repo_path in files.items():
        if path not in new:
            print(f'removed (not in the tree, or now an Apple file\'s patch): {repo_path}')
            (REPO / repo_path).unlink()

    # Apple's files: one patch a topic
    names = {p for p, _ in series()}
    for patch in names:
        out = PATCHES / patch
        paths = sorted(by_patch.get(patch, []))
        if paths:
            out.write_text(git(tree, 'diff', '--no-color', '--no-ext-diff', '--binary', '--no-renames',
                               '--diff-algorithm=myers', '-U3', 'HEAD', '--', *paths))
        elif out.exists():
            out.unlink()
    for stale in PATCHES.glob('*.patch'):
        if stale.name not in names:
            die(f'{stale} is not in kernel/patches/series')
    cmd_verify(tree)


def cmd_verify(tree):
    tree = Path(tree)
    check_tree(tree)
    want, have = assembled_tree(tree), current_tree(tree)
    if want != have:
        print(differences(tree, want, have))
        die(f'{tree} differs from the repository (lines above: what the tree has that the repository does not)')
    print(f'{tree}: identical to the repository ({want[:12]})')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('command', choices=['assemble', 'export', 'verify'])
    ap.add_argument('--tree', default=str(REPO / 'xnu'))
    ap.add_argument('--force', action='store_true', help='assemble: overwrite changes not exported')
    a = ap.parse_args()
    {'assemble': lambda: cmd_assemble(a.tree, a.force), 'export': lambda: cmd_export(a.tree),
     'verify': lambda: cmd_verify(a.tree)}[a.command]()


if __name__ == '__main__':
    main()
