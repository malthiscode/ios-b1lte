#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Source trees made from an upstream release + our files + our patches (xnu: kernel/, Mesa: gpu/mesa/).

  srctree.py CONFIG assemble [--tree DIR] [--force]   make the tree that is compiled
  srctree.py CONFIG export   [--tree DIR]             write the tree's changes back into the repository
  srctree.py CONFIG verify   [--tree DIR]             the tree is exactly what the repository assembles (exit 1 if not)

CONFIG is a directory of the repository (kernel, gpu/mesa) holding:
  UPSTREAM        TREE=<default tree, relative to the repository>, and either GIT_URL + GIT_COMMIT, or
                  TARBALL_URL + TARBALL_SHA256 + UPSTREAM_TREE (the git tree object of the unpacked release)
                  optional SUBMODULES=<paths>: submodules of a GIT_URL upstream the build needs, fetched at the pinned commits
  places          "repository-path  tree-path" lines: our files (a directory, or one file) and where they go;
                  the place whose tree path is "." takes files that are new in the tree
  patches/series  "name.patch  patterns...": our changes to upstream's files, one patch a topic; a file belongs
                  to the first line with a matching pattern (directory ending in /, path or glob);
                  an indented line goes on with the line above
  excludes        (optional) patterns of files the build makes in the tree: never sources

The tree is a git repository whose HEAD is the upstream release; its changes are never committed there.
assemble refuses to overwrite changes that are not exported yet, unless --force.
Method after hakios-xnu-kernel's kernel/lib.sh, written again.
"""
import argparse
import atexit
import fnmatch
import hashlib
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
ALWAYS_EXCLUDED = ['*.before-*', '*bak', '*.orig', '*.rej', '*.[0-9][0-9][0-9][0-9]', '.DS_Store', '__pycache__/', '*.pyc']


def die(msg):
    sys.exit(f'srctree.py: {msg}')


def words(path):
    """Lines of a config file, comments removed; an indented line continues the one above."""
    result = []
    for line in path.read_text().splitlines() if path.exists() else []:
        w = line.split('#', 1)[0].split()
        if w and line[0].isspace() and result:
            result[-1].extend(w)
        elif w:
            result.append(w)
    return result


class Config:
    def __init__(self, name):
        self.dir = REPO / name
        if not (self.dir / 'UPSTREAM').exists():
            die(f'{name}/UPSTREAM missing')
        self.up = dict(w[0].split('=', 1) for w in words(self.dir / 'UPSTREAM') if '=' in w[0])
        self.patches = self.dir / 'patches'
        self.excludes = ALWAYS_EXCLUDED + [w[0] for w in words(self.dir / 'excludes')]
        self.places = [(w[0], w[1]) for w in words(self.dir / 'places')]
        self.series = [(w[0], w[1:]) for w in words(self.patches / 'series')]
        if not any(t == '.' for _, t in self.places):
            die(f'{name}/places has no place for the tree\'s top (".")')

    def excluded(self, path):
        for p in self.excludes:
            if p.endswith('/'):
                if path.startswith(p) or f'/{p}' in f'/{path}':
                    return True
            elif fnmatch.fnmatch(path, p) or fnmatch.fnmatch(os.path.basename(path), p):
                return True
        return False

    def overlay_files(self):
        """{tree path: repository path} of every file our places add to the tree."""
        files, file_places = {}, self._file_places()

        def add(tree_path, repo_path):
            tree_path = os.path.normpath(tree_path)
            if tree_path in files:
                die(f'{tree_path} comes from two places: {files[tree_path]} and {repo_path}')
            files[tree_path] = repo_path
        for repo_dir, tree_dir in self.places:
            root = REPO / repo_dir
            if root.is_file():
                add(tree_dir, repo_dir)
            elif root.is_dir():
                for p in sorted(root.rglob('*')):
                    rel = p.relative_to(root).as_posix()
                    if p.is_file() and rel != 'README.md' and not self.excluded(rel) and \
                            p.resolve() not in file_places:
                        add(f'{tree_dir}/{rel}', f'{repo_dir}/{rel}')
        return files

    def _file_places(self):
        # a file named by its own place line is not also part of a directory place above it
        return {(REPO / r).resolve() for r, _ in self.places if (REPO / r).is_file()}

    def patch_for(self, path):
        for patch, patterns in self.series:
            for p in patterns:
                if (p.endswith('/') and path.startswith(p)) or fnmatch.fnmatch(path, p):
                    return patch
        return None


# Set by isolate(): reading a tree (export, verify) writes nothing into it, not even git objects or its index.
ISOLATION = {'env': {}, 'config': []}


def git(tree, *args, env=None, input=None, check=True):
    cmd = ['git', '-C', str(tree), '-c', 'core.quotepath=false', '-c', 'diff.noprefix=false',
           '-c', 'diff.mnemonicPrefix=false', '-c', 'core.autocrlf=false', '-c', 'user.name=srctree',
           '-c', 'user.email=srctree@localhost', *ISOLATION['config'], *args]
    # bytes in, bytes out: no newline translation (Mu's sources are CRLF), any encoding kept
    r = subprocess.run(cmd, env={**(env or os.environ), **ISOLATION['env']}, capture_output=True,
                       input=None if input is None else input.encode('utf-8', 'surrogateescape'))
    if check and r.returncode:
        die(f'git {" ".join(args[:3])}: {r.stderr.decode(errors="replace").strip()}')
    return r.stdout.decode('utf-8', 'surrogateescape')


def upstream_tree(cfg, tree):
    if 'GIT_COMMIT' in cfg.up:
        return git(tree, 'rev-parse', f'{cfg.up["GIT_COMMIT"]}^{{tree}}').strip()
    return cfg.up['UPSTREAM_TREE']


def check_tree(cfg, tree):
    if not (tree / '.git').exists():
        die(f'{tree} is not an assembled tree (run assemble)')
    if git(tree, 'rev-parse', 'HEAD^{tree}').strip() != upstream_tree(cfg, tree):
        die(f'{tree}: its HEAD is not the release of {cfg.dir.name}/UPSTREAM')
    isolate(cfg, tree)


def isolate(cfg, tree):
    """New git objects go to a scratch directory, the excludes come from a scratch file, no index refresh."""
    ISOLATION.update(env={}, config=[])
    objects = git(tree, 'rev-parse', '--path-format=absolute', '--git-path', 'objects').strip()
    scratch = Path(tempfile.mkdtemp(prefix='srctree-'))
    atexit.register(shutil.rmtree, scratch, True)
    (scratch / 'objects').mkdir()
    (scratch / 'excludes').write_text(''.join(p + '\n' for p in cfg.excludes))
    ISOLATION['env'] = {'GIT_OPTIONAL_LOCKS': '0', 'GIT_OBJECT_DIRECTORY': str(scratch / 'objects'),
                        'GIT_ALTERNATE_OBJECT_DIRECTORIES': objects}
    ISOLATION['config'] = ['-c', f'core.excludesFile={scratch / "excludes"}']


def write_excludes(cfg, tree):
    """assemble only: the tree's own git status then leaves out what the build makes."""
    info = Path(git(tree, 'rev-parse', '--path-format=absolute', '--git-path', 'info').strip())
    info.mkdir(parents=True, exist_ok=True)
    (info / 'exclude').write_text('# tools/srctree.py: made by the build, not sources\n' + ''.join(p + '\n' for p in cfg.excludes))


def fetch_upstream(cfg, tree):
    tree.mkdir(parents=True)
    git(tree, 'init', '-q')
    if 'GIT_COMMIT' in cfg.up:
        git(tree, 'remote', 'add', 'origin', cfg.up['GIT_URL'])
        print(f'fetching {cfg.up["GIT_COMMIT"][:12]}…')
        git(tree, 'fetch', '-q', '--depth', '1', 'origin', cfg.up['GIT_COMMIT'])
        git(tree, 'checkout', '-q', '--detach', 'FETCH_HEAD')
        if cfg.up.get('SUBMODULES'):
            git(tree, 'submodule', 'update', '--init', '--depth', '1', '--', *cfg.up['SUBMODULES'].split())
        return
    url, sha = cfg.up['TARBALL_URL'], cfg.up['TARBALL_SHA256']
    cache = Path(os.environ.get('B2L_CACHE', REPO / 'out' / 'cache')) / os.path.basename(url)
    if not cache.exists():
        cache.parent.mkdir(parents=True, exist_ok=True)
        print(f'downloading {url}…')
        urllib.request.urlretrieve(url, cache)
    if hashlib.sha256(cache.read_bytes()).hexdigest() != sha:
        die(f'{cache}: sha256 is not TARBALL_SHA256')
    with tempfile.TemporaryDirectory() as d, tarfile.open(cache) as t:
        t.extractall(d)
        (top,) = Path(d).iterdir()
        for p in top.iterdir():
            shutil.move(str(p), tree)
    git(tree, 'add', '-A', '-f', '.')
    git(tree, 'commit', '-q', '-m', f'upstream {os.path.basename(url)}',
        env=dict(os.environ, GIT_AUTHOR_DATE='2000-01-01T00:00:00Z', GIT_COMMITTER_DATE='2000-01-01T00:00:00Z'))


def with_index(tree, fn):
    with tempfile.TemporaryDirectory() as d:
        env = dict(os.environ, GIT_INDEX_FILE=f'{d}/index')
        git(tree, 'read-tree', 'HEAD', env=env)
        return fn(env)


def current_tree(tree):
    def fn(env):
        git(tree, 'add', '-A', '.', env=env)
        return git(tree, 'write-tree', env=env).strip()
    return with_index(tree, fn)


def in_upstream(tree, path):
    return subprocess.run(['git', '-C', str(tree), 'cat-file', '-e', f'HEAD:{path}'], capture_output=True).returncode == 0


def assembled_tree(cfg, tree):
    files = cfg.overlay_files()
    shadow = [p for p in files if in_upstream(tree, p)]
    if shadow:
        die('our places hold whole copies of upstream files (make them patches): ' + ', '.join(shadow[:5]))

    def fn(env):
        if files:
            hashes = git(tree, 'hash-object', '-w', '--stdin-paths',
                         input=''.join(f'{REPO / r}\n' for r in files.values())).split()
            git(tree, 'update-index', '--add', '--index-info', env=env, input=''.join(
                f'{"100755" if os.access(REPO / r, os.X_OK) else "100644"} {h}\t{t}\n'
                for (t, r), h in zip(files.items(), hashes)))
        for patch, _ in cfg.series:
            if (cfg.patches / patch).exists():
                git(tree, 'apply', '--cached', '--whitespace=nowarn', str(cfg.patches / patch), env=env)
        return git(tree, 'write-tree', env=env).strip()
    return with_index(tree, fn)


def differences(tree, a, b):
    return git(tree, 'diff-tree', '-r', '--name-status', '--no-renames', a, b).strip()


def assemble(cfg, tree, force):
    if not tree.exists():
        fetch_upstream(cfg, tree)
    check_tree(cfg, tree)
    write_excludes(cfg, tree)
    want, have = assembled_tree(cfg, tree), current_tree(tree)
    if have == want:
        print(f'{tree}: already assembled')
        return
    if have != upstream_tree(cfg, tree) and not force:
        die(f'{tree} has changes the repository does not have (run export first, or --force to lose them):\n' +
            differences(tree, want, have)[:3000])
    git(tree, 'checkout', '-q', '--', '.')
    git(tree, 'clean', '-q', '-fd')          # (the excludes are kept: core.excludesFile)
    for tree_path, repo_path in cfg.overlay_files().items():
        dst = tree / tree_path
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(REPO / repo_path, dst)
    for patch, _ in cfg.series:
        if (cfg.patches / patch).exists():
            git(tree, 'apply', '--whitespace=nowarn', str(cfg.patches / patch))
    if current_tree(tree) != want:
        die('the assembled tree differs from what the repository describes (bug)')
    print(f'{tree}: assembled')


def export(cfg, tree):
    check_tree(cfg, tree)
    modified = [l.split('\t', 1) for l in
                git(tree, 'diff', '--name-status', '--no-renames', '--ignore-submodules=all', 'HEAD').splitlines()]
    new = git(tree, 'ls-files', '--others', '--exclude-standard').splitlines()
    by_patch = {}
    for _, path in modified:
        by_patch.setdefault(cfg.patch_for(path), []).append(path)
    if None in by_patch:
        die(f'no line of {cfg.dir.name}/patches/series takes: ' + ', '.join(by_patch[None]))

    files = cfg.overlay_files()
    top = next(r for r, t in cfg.places if t == '.')
    for path in new:
        repo_path = files.get(path) or f'{top}/{path}'
        if path not in files:
            print(f'new file {path} -> {repo_path}')
        dst = REPO / repo_path
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(tree / path, dst)
    for path, repo_path in files.items():
        if path not in new:
            print(f'removed (gone from the tree, or now a patch of an upstream file): {repo_path}')
            (REPO / repo_path).unlink()

    names = [p for p, _ in cfg.series]
    for patch in names:
        out, paths = cfg.patches / patch, sorted(by_patch.get(patch, []))
        if paths:
            out.write_bytes(git(tree, 'diff', '--no-color', '--no-ext-diff', '--binary', '--no-renames', '--ignore-submodules=all',
                               '--diff-algorithm=myers', '-U3', 'HEAD', '--', *paths).encode('utf-8', 'surrogateescape'))
        elif out.exists():
            out.unlink()
    for stale in cfg.patches.glob('*.patch'):
        if stale.name not in names:
            die(f'{stale} is not in {cfg.dir.name}/patches/series')
    verify(cfg, tree)


def verify(cfg, tree):
    check_tree(cfg, tree)
    want, have = assembled_tree(cfg, tree), current_tree(tree)
    if want != have:
        print(differences(tree, want, have))
        die(f'{tree} differs from the repository (above: "M/A" = the tree has it, the repository does not)')
    print(f'{tree}: identical to the repository ({want[:12]})')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('config', help='kernel or gpu/mesa')
    ap.add_argument('command', choices=['assemble', 'export', 'verify'])
    ap.add_argument('--tree', help='default: TREE of CONFIG/UPSTREAM')
    ap.add_argument('--force', action='store_true', help='assemble: overwrite changes that are not exported')
    a = ap.parse_args()
    cfg = Config(a.config)
    tree = Path(a.tree).resolve() if a.tree else REPO / cfg.up['TREE']
    {'assemble': lambda: assemble(cfg, tree, a.force), 'export': lambda: export(cfg, tree),
     'verify': lambda: verify(cfg, tree)}[a.command]()


if __name__ == '__main__':
    main()
