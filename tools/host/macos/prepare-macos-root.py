#!/usr/bin/env python3
"""M4 launchd settings for the macOS 27 HFS root (docs/macos/dual-boot.md, section 7, M4).

Ideas from ios-guacamole macos27 (tools/macos27-extras.sh, launchd-fips-noverify.py), rewritten:
- /sbin/launchd embeds its Boot tasks as XML. Same-length key renames, scoped to one task dict, in every copy:
    Boot.fips            RequireSuccess  -> B2LTolerantFip  (cc_fips_test fails after PAC translation: not fatal)
    Boot.sysstatuscheck  RebootOnSuccess -> B2LNoRebootOnSu (no reboot loop)
  launchd ignores unknown keys. Every copy must change, or nothing is written.
- private/var/db/com.apple.xpc.launchd/disabled.plist: clocksyncd, bluetoothd, AppSSODaemon, fskitd disabled.
- System/Volumes/Data (empty dir) -> symlink to the root ("../..").
The Data template merge (cp -Rpn) is done by build-macos-root.sh. The global dyld-cache signature bypass is NOT here.

  prepare-macos-root.py ROOT [--dry-run]     prepare-macos-root.py --self-test
"""
import os, plistlib, re, sys

EDITS = [(b'fips', b'RequireSuccess', b'B2LTolerantFip'),
         (b'sysstatuscheck', b'RebootOnSuccess', b'B2LNoRebootOnSu')]
DISABLED = ['com.apple.clocksyncd', 'com.apple.bluetoothd', 'com.apple.AppSSODaemon', 'com.apple.filesystems.fskitd']


def patch_launchd(blob):
    """Return (new blob, number of changes). Raises if a copy is missing or ambiguous."""
    out = bytearray(blob)
    total = 0
    for task, old, new in EDITS:
        assert len(old) == len(new)
        hits = [m.start() for m in re.finditer(rb'<key>' + task + rb'</key>\s*<dict>', blob)]
        if not hits:
            raise SystemExit(f'Boot task {task.decode()} not found in launchd')
        for start in hits:
            end = blob.index(b'</dict>', start)          # task dicts hold no nested dict
            body = blob[start:end]
            n = body.count(b'<key>' + old + b'</key>')
            if n != 1:
                raise SystemExit(f'{task.decode()} at {start:#x}: {n} {old.decode()} keys, expected 1')
            at = start + body.index(b'<key>' + old + b'</key>') + 5
            out[at:at + len(old)] = new
            total += 1
    return bytes(out), total


def main(argv):
    if argv[1:] == ['--self-test']:
        x = b'<key>Boot</key><dict><key>fips</key>\n<dict>\n<key>RequireSuccess</key>\n<true/>\n</dict>' \
            b'<key>sysstatuscheck</key><dict><key>RebootOnSuccess</key><true/></dict><key>RequireSuccess</key></dict>'
        y, n = patch_launchd(x + x)
        assert n == 4 and len(y) == 2 * len(x) and y.count(b'RequireSuccess') == 2  # keys outside the tasks untouched
        assert b'RebootOnSuccess' not in y
        print('self-test ok'); return 0
    root, dry = argv[1], '--dry-run' in argv
    launchd = os.path.join(root, 'sbin/launchd')
    blob = open(launchd, 'rb').read()
    if b'B2LTolerantFip' in blob:
        print('launchd: already patched')
    else:
        new, n = patch_launchd(blob)
        print(f'launchd: {n} key renames')
        if not dry:
            with open(launchd, 'r+b') as f:   # in place: same size, inode, owner
                f.write(new); f.flush(); os.fsync(f.fileno())
    db = os.path.join(root, 'private/var/db/com.apple.xpc.launchd')
    path = os.path.join(db, 'disabled.plist')
    cur = plistlib.load(open(path, 'rb')) if os.path.exists(path) else {}
    cur.update({label: True for label in DISABLED})
    print('disabled.plist:', sorted(k for k, v in cur.items() if v))
    if not dry:
        os.makedirs(db, exist_ok=True)
        with open(path, 'wb') as f:
            plistlib.dump(cur, f)
        os.chmod(path, 0o644)
    data = os.path.join(root, 'System/Volumes/Data')
    if os.path.islink(data):
        print('System/Volumes/Data: already', os.readlink(data))
    else:
        if os.listdir(data):
            raise SystemExit('System/Volumes/Data is not empty')
        print('System/Volumes/Data -> ../..')
        if not dry:
            os.rmdir(data); os.symlink('../..', data)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
