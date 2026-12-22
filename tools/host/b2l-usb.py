#!/usr/bin/env python3
"""b2l-usb.py -- work on the Galaxy S10's iOS from the Mac over USB alone (B1L-0376..0378).

The phone is a USB serial port (/dev/cu.usbmodem*, 1209:0001, bsd/dev/redwood_dwc3.c) once iOS is up and the cable has
been plugged in again. Everything below is a console line to the kernel; the answers are its log lines ("usb: ...").

  logs and processes
    log [SECONDS]                 the kernel's and the programs' logs live ("U NAME| ..." = a program's os_log/NSLog)
    ps                            every process: pid, parent, name
    kill PID [SIG] | pkill NAME [SIG]   (signal 9 by default; launchd starts a daemon again, which then logs here)
    sysctl NAME[=VALUE]           read (or set) a kernel sysctl
    cmd LINE...                   any console line (help: the list), its answer for 3 s
  screen and input
    sshot ID [OUT.png] [N]        an IOSurface's picture (B1L-0444)
    shot [OUT.png] [N]            the screen now (every Nth pixel, default 4: 360x760; shortcut: N=2 stalls, B1L-0379)
    tap X Y                       a tap at X,Y pixels of the full screen (1440x3040)
    swipe X1 Y1 X2 Y2 [MS]        a finger drawn from X1,Y1 to X2,Y2 (pixels) in MS ms (default 300)
    hold X Y [MS]                 a long press (default 800 ms)
    press home|lock|up|down|shot [MS] a hardware button (100 ms by default)
  files (as root, anywhere; absolute paths)
    ls PATH | stat PATH | mkdir PATH | rm PATH | rmdir PATH | mv FROM TO
    pull REMOTE [LOCAL]           a file from the phone (CRC checked)
    push LOCAL REMOTE [MODE]      a file to the phone (written beside, then renamed over REMOTE; CRC checked)
  apps (the agent in SpringBoard, b2l-springboard-v9)
    apps                          every installed app: ID | name | path | type
    launch BUNDLE_ID [--log S]    open an app (then its log and the rest for S seconds)
    open URL [--log S]            open a URL (settings: App-prefs:root=General, web: https://..., b2ldiag://all)
    install APP.ipa|APP.app [--launch] [--no-respring]   sideload: copied to /Applications (CRC checked), LaunchServices
                                  rebuilt, SpringBoard restarted (a few seconds of spinner: without it the icon does not
                                  show and the others turn grey for a while, B1L-0379)
    uninstall NAME.app [--no-respring]   moved to /private/var/b2l-sideload/removed/, LaunchServices rebuilt
    lsreset [sb]                  LaunchServices rebuilt from /Applications (lsd restarted; "sb": SpringBoard too)
    uiperf [SECONDS] [--sc]       B2L Diag's UI perf (b2ldiag://uiperf) with real finger swipes in its "doigt" phase;
                                  frame rates, cores, the processes that used the CPU and the services messaged, per
                                  phase, with the kernel's B2L PROF lines; all kept in out/logs/uiperf-DATE.txt
                                  --sc: the kernel also counts backboardd's syscalls and messages by caller (B2L SC, B1L-0383)
  phone (for sessions that test on their own: the owner's iOS has no passcode)
    wait [SECONDS]                until iOS answers over USB and SpringBoard's agent is up (default 300 s)
    unlock                        screen on, swiped up: the home screen (no passcode)
    reboot [--ready]              restart iOS (B1L-0380); --ready: then wait and unlock
    reboot recovery               restart into TWRP, then wait for it in adb (to flash; back: adb reboot system)
"""
import glob, os, plistlib, re, select, struct, subprocess, sys, termios, time, zipfile, zlib

LIVE = os.path.expanduser('~/Developer/s10-port/beyond2lte-ios/out/logs/usb-live.txt')
SCREEN_W, SCREEN_H = 1440, 3040
ADB = os.environ.get('ADB', 'adb')


class Port:
    def __init__(self):
        ports = sorted(glob.glob('/dev/cu.usbmodem*'))
        if not ports:
            sys.exit('no /dev/cu.usbmodem*: the phone is not seen (plug the cable in again once iOS is up)')
        self.fd = os.open(ports[0], os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        t = termios.tcgetattr(self.fd)
        t[3] &= ~(termios.ICANON | termios.ECHO | termios.ISIG | termios.IEXTEN)
        t[1] &= ~termios.OPOST
        t[0] &= ~(termios.ICRNL | termios.IXON | termios.IXOFF | termios.INLCR | termios.ISTRIP | termios.BRKINT)
        termios.tcsetattr(self.fd, termios.TCSANOW, t)
        self.buf = bytearray()   # grown in place: bytes were copied whole at every read (1.7 KB/s at 4 MB)
        os.makedirs(os.path.dirname(LIVE), exist_ok=True)
        self.live = open(LIVE, 'ab', buffering=0)   # kept even when the tool is stopped

    def write(self, data):
        view = memoryview(data)
        while view:
            try:
                view = view[os.write(self.fd, view):]
            except BlockingIOError:
                select.select([], [self.fd], [], 1)

    def send(self, line):
        if len(line.encode()) > 1000:   # the phone drops a longer line (1024-byte console buffer, B1L-0379)
            sys.exit(f'line too long for the phone ({len(line.encode())} bytes): {line[:80]}...')
        self.write(line.encode() + b'\r\n')

    def fill(self, timeout):
        r, _, _ = select.select([self.fd], [], [], max(timeout, 0))
        if r:
            try:
                self.buf += os.read(self.fd, 1 << 16)
            except BlockingIOError:
                pass

    def pop_line(self):
        i = self.buf.index(b'\n')
        raw, self.buf = self.buf[:i + 1], self.buf[i + 1:]
        self.live.write(raw)
        return raw.rstrip(b'\r\n').decode(errors='replace')

    def lines(self, seconds):
        """every text line for SECONDS"""
        end = time.time() + seconds
        while time.time() < end:
            if b'\n' not in self.buf:
                self.fill(min(0.5, end - time.time()))
                continue
            yield self.pop_line()

    def wait(self, pattern, seconds=10, echo=False):
        """the first line matching PATTERN (a regex), or exit"""
        for l in self.lines(seconds):
            if echo and l.startswith(('usb', 'U SpringBoard| sb:')):
                print(l)
            m = re.search(pattern, l)
            if m:
                return m
        sys.exit(f'no answer matching {pattern!r} in {seconds} s')

    def blob(self, head, fail, seconds=60):
        """a binary answer: a line starting with HEAD, then the bytes it announces, then END\\n"""
        end = time.time() + seconds
        while time.time() < end:
            if self.buf.startswith(head):
                if b'\n' not in self.buf:
                    self.fill(1)
                    continue
                line = self.pop_line()
                n = int(line.split()[-1])
                last, shown = (len(self.buf), time.time()), 0
                while len(self.buf) < n + 4:
                    self.fill(1)
                    if len(self.buf) != last[0]:
                        last = (len(self.buf), time.time())
                    elif time.time() - last[1] > 10:
                        sys.exit(f'transfer stalled at {len(self.buf)} of {n} bytes')
                    if time.time() - shown > 2:
                        shown = time.time()
                        print(f'  {len(self.buf) * 100 // (n + 4)} % ({len(self.buf)} of {n} bytes)', file=sys.stderr)
                data, self.buf = self.buf[:n], self.buf[n + 4:]
                return line, data
            if b'\n' in self.buf:
                l = self.pop_line()
                if re.search(fail, l):
                    sys.exit(l)
                continue
            self.fill(1)
        sys.exit('no data in time')


def png(path, w, h, rgb):
    raw = b''.join(b'\0' + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
                chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))


def thousandths(x, y):
    return min(1000, max(0, round(int(x) * 1000 / SCREEN_W))), min(1000, max(0, round(int(y) * 1000 / SCREEN_H)))


def console(p, line, done=None, seconds=3):
    p.send(line)
    if done:
        return p.wait(done, seconds, echo=True)
    for l in p.lines(seconds):
        if l.startswith('usb'):
            print(l)


def pull(p, remote, local):
    p.send(f'get {remote}')
    _, data = p.blob(b'FILE ', r'usb: get failed', 600)
    m = p.wait(r'usb: get done .* (\d+) crc ([0-9a-f]{8}) error (-?\d+)', 20)
    if int(m[3]) != 0 or int(m[2], 16) != zlib.crc32(data) or int(m[1]) != len(data):
        sys.exit(f'pull {remote}: error {m[3]}, crc {m[2]} / {zlib.crc32(data):08x}, {len(data)} bytes')
    with open(local, 'wb') as f:
        f.write(data)
    return len(data)


def push_bytes(p, data, remote, mode=0o644):
    if not data:
        sys.exit(f'push {remote}: an empty file is not sent (put needs SIZE > 0)')
    p.send(f'put {remote} {len(data)} {mode:o}')
    if p.wait(r'usb: put (ready|failed)', 10)[1] == 'failed':
        sys.exit(f'push {remote}: put failed')
    p.write(data)
    m = p.wait(r'usb: put (done|failed) .* (\d+) of (\d+) crc ([0-9a-f]{8}) error (-?\d+)', 60 + len(data) / 200000)
    if m[1] != 'done' or int(m[4], 16) != zlib.crc32(data):
        sys.exit(f'push {remote}: {m[0]} (local crc {zlib.crc32(data):08x})')


def remote_exists(p, path):
    p.send(f'stat {path}')
    return p.wait(r'usb: stat (\S+) ', 10)[1] in ('f', 'd', 'l')   # "usb: stat f 0644 ..." / "usb: stat PATH: error 2"


def sb(p, request, seconds=15):
    """a request to SpringBoard's agent; its answer lines (sb: SEQ ...)"""
    p.send(f'sb {request}')
    seq = p.wait(r'usb: sb (\d+) queued', 5)[1]
    out = []
    end_pat = re.compile(rf'sb: {seq} (apps end|launch|open|\S+: unknown|\S+ failed)')
    for l in p.lines(seconds):
        if l.startswith(f'U SpringBoard| sb: {seq} '):
            msg = l.split('| ', 1)[1]
            out.append(msg)
            if end_pat.search(msg):
                return out
    if not out:
        print('no answer from SpringBoard\'s agent (is b2l-springboard-v9 loaded? the port must have been open when '
              'SpringBoard started: "pkill SpringBoard" once)', file=sys.stderr)
    return out


def install(p, src, launch, respring):
    if src.endswith('.ipa'):
        z = zipfile.ZipFile(src)
        names = [n for n in z.namelist() if re.match(r'Payload/[^/]+\.app/', n)]
        if not names:
            sys.exit('no Payload/NAME.app in the .ipa')
        app = names[0].split('/')[1]
        files = []
        for n in names:
            info = z.getinfo(n)
            rel = n[len(f'Payload/{app}/'):]
            if n.endswith('/'):
                files.append((rel.rstrip('/'), None, 0))
            elif ((info.external_attr >> 16) & 0o170000) == 0o120000:
                print(f'skipped symlink {rel}')
            else:
                files.append((rel, z.read(n), (info.external_attr >> 16) & 0o777))
    else:
        app = os.path.basename(src.rstrip('/'))
        files = []
        for root, dirs, fs in os.walk(src):
            for d in dirs:
                files.append((os.path.relpath(os.path.join(root, d), src), None, 0))
            for f in fs:
                full = os.path.join(root, f)
                if os.path.islink(full):
                    print(f'skipped symlink {full}')
                    continue
                files.append((os.path.relpath(full, src), open(full, 'rb').read(), os.stat(full).st_mode & 0o777))
    info = plistlib.loads(dict((f[0], f[1]) for f in files if f[1] is not None)['Info.plist'])
    ident, exe = info['CFBundleIdentifier'], info.get('CFBundleExecutable', '')
    stamp = time.strftime('%Y%m%d-%H%M%S')
    stage = f'/private/var/b2l-sideload/{stamp}'
    final = f'/Applications/{app}'
    print(f'{app}: {ident}, {sum(1 for f in files if f[1] is not None)} files, '
          f'{sum(len(f[1]) for f in files if f[1] is not None)} bytes -> {final}')
    for d in ('/private/var/b2l-sideload', stage, f'{stage}/{app}'):
        console(p, f'mkdir {d}', r'usb: mkdir .*: (done|exists)', 15)
    for rel, data, mode in sorted(files, key=lambda f: (f[1] is not None, f[0])):
        path = f'{stage}/{app}/{rel}'
        if data is None:
            console(p, f'mkdir {path}', r'usb: mkdir .*: (done|exists)', 15)
            continue
        if rel == exe or data[:4] in (b'\xcf\xfa\xed\xfe', b'\xca\xfe\xba\xbe') or mode & 0o111:
            mode = 0o755
        else:
            mode = 0o644
        if data:
            push_bytes(p, data, path, mode)
        print(f'  {rel} ({len(data)})')
    if remote_exists(p, final):
        console(p, f'mv {final} {stage}/old-{app}', r'usb: mv .*: (done|error)')
        print(f'the previous {app} kept in {stage}/old-{app}')
    m = console(p, f'mv {stage}/{app} {final}', r'usb: mv .*: (done|error)')
    if m[1] != 'done':
        sys.exit('the bundle could not be put in /Applications')
    ls_rebuild(p, ident, True, respring)
    if launch:
        for l in sb(p, f'launch {ident}'):
            print(l)
    print(f'installed {ident} at {final}')


def ls_rebuild(p, ident, present, respring):
    """LaunchServices read /Applications again (lsd's registration calls are refused to SpringBoard: B1L-0378); wait until
    IDENT is (or is no longer) among the apps"""
    console(p, 'lsreset sb' if respring else 'lsreset', r'usb: (lsreset: \d+ stores found|pkill: signal 9 to \d+ lsd)', 30)
    if respring:
        p.wait(r'U SpringBoard\| sb: agent ready', 90)
    end = time.time() + 90
    while time.time() < end:
        time.sleep(5)
        listed = any(f' app {ident} |' in l for l in sb(p, 'apps', 30))
        if listed == present:
            print(f'LaunchServices: {ident} {"registered" if present else "gone"}')
            return
    sys.exit(f'LaunchServices: {ident} still {"missing" if present else "listed"} after 90 s')


def wait_ios(seconds):
    """the port back, the console answering, SpringBoard's agent up"""
    end = time.time() + seconds
    while time.time() < end:
        if glob.glob('/dev/cu.usbmodem*'):
            try:
                p = Port()
                p.send('uptime')
                for l in p.lines(3):
                    if l.startswith('usb: up '):
                        p.send('sb ping')   # an unknown verb: the agent answers "ping: unknown"
                        for k in p.lines(5):
                            if re.search(r'U SpringBoard\| sb: \d+ ping: unknown', k):
                                print(f'iOS ready ({l[5:]})')
                                return p
                        break
                os.close(p.fd)
            except OSError:
                pass
        time.sleep(3)
    sys.exit(f'iOS not ready in {seconds} s (no USB port: plug the cable in again)')


def unlock(p):
    console(p, 'button home', r'usb: button')
    time.sleep(1.2)
    x, y1 = thousandths(720, 2980)
    _, y2 = thousandths(720, 1000)
    console(p, f'touch {x} {y1} {x} {y2} 250', r'usb: touch')
    time.sleep(1.5)


def main():
    if len(sys.argv) < 2 or sys.argv[1] in ('-h', '--help', 'help'):
        print(__doc__)
        return
    mode, a = sys.argv[1], sys.argv[2:]
    if mode == 'wait':
        wait_ios(float(a[0]) if a else 300)
        return
    p = Port()
    if mode != 'log':
        for _ in p.lines(0.3):   # what the phone queued before this command (still kept in usb-live.txt)
            pass
    if mode == 'log':
        end = time.time() + float(a[0]) if a else float('inf')
        try:
            while time.time() < end:
                for l in p.lines(min(1, end - time.time())):
                    print(l, flush=True)
        except KeyboardInterrupt:
            pass
    elif mode == 'cmd':
        console(p, ' '.join(a))
    elif mode == 'reboot':
        m = console(p, ' '.join(['reboot'] + [x for x in a if x == 'recovery']), r'usb: reboot: (now.*|no reset.*)', 5)
        if not m[1].startswith('now'):
            sys.exit(1)
        os.close(p.fd)
        if 'recovery' in a:
            r = subprocess.run([ADB, 'wait-for-recovery'], timeout=240)
            print('TWRP ready (adb)' if r.returncode == 0 else 'TWRP not seen in adb')
        elif '--ready' in a:
            time.sleep(20)   # the old port goes first
            unlock(wait_ios(300))
    elif mode == 'unlock':
        unlock(p)
    elif mode in ('ps', 'kill', 'pkill', 'sysctl', 'ls', 'stat', 'mkdir', 'rm', 'rmdir', 'mv', 'lsreset'):
        done = {'ls': r'usb: ls (end|.*: error)', 'ps': None}.get(mode)
        console(p, ' '.join([mode] + a), done, 30 if done else 3)
    elif mode == 'shot':
        out, n = (a + ['shot.png'])[0], (a[1:] + ['4'])[0]
        p.send(f'shot {n}')
        head, rgb = p.blob(b'SHOT ', r'usb: shot failed', 60)
        w, h = int(head.split()[1]), int(head.split()[2])
        png(out, w, h, rgb)
        print(f'{out}: {w}x{h}')
    elif mode == 'sshot':   # B1L-0444: sshot ID [OUT.png] [N], an IOSurface's picture
        sid, out, n = a[0], (a[1:] + ['sshot.png'])[0], (a[2:] + ['4'])[0]
        p.send(f'sshot {sid} {n}')
        head, rgb = p.blob(b'SHOT ', r'usb: (s)?shot failed', 60)
        w, h = int(head.split()[1]), int(head.split()[2])
        png(out, w, h, rgb)
        print(f'{out}: {w}x{h}')
    elif mode in ('tap', 'hold', 'swipe'):
        x1, y1 = thousandths(a[0], a[1])
        x2, y2 = thousandths(a[2], a[3]) if mode == 'swipe' else (x1, y1)
        ms = int(a[4] if mode == 'swipe' and len(a) > 4 else a[2] if mode == 'hold' and len(a) > 2 else
                 300 if mode == 'swipe' else 800 if mode == 'hold' else 60)
        console(p, f'touch {x1} {y1}' if mode == 'tap' else f'touch {x1} {y1} {x2} {y2} {ms}', r'usb: touch')
        time.sleep(ms / 1000 + 0.1)   # the next gesture or button is refused while this one goes on
    elif mode == 'press':
        console(p, 'button ' + ' '.join(a), r'usb: button')
        time.sleep(int(a[1]) / 1000 + 0.1 if len(a) > 1 else 0.2)
    elif mode == 'pull':
        local = a[1] if len(a) > 1 else os.path.basename(a[0])
        print(f'{local}: {pull(p, a[0], local)} bytes')
    elif mode == 'push':
        push_bytes(p, open(a[0], 'rb').read(), a[1], int(a[2], 8) if len(a) > 2 else 0o644)
        print(f'{a[1]}: {os.path.getsize(a[0])} bytes, crc checked')
    elif mode == 'apps':
        for l in sb(p, 'apps', 30):
            print(l)
    elif mode in ('launch', 'open'):
        for l in sb(p, f'{mode} {a[0]}'):
            print(l)
        if '--log' in a:   # then the log for N seconds, the port kept open (an app started now logs here)
            for l in p.lines(float(a[a.index('--log') + 1])):
                print(l, flush=True)
    elif mode == 'uiperf':
        console(p, 'pkill B2LDiag', r'usb: (pkill|kill)')   # started again with the port open, so its NSLog comes here
        unlock(p)   # a locked phone refuses to open an app (FBSOpenApplicationErrorDomain 7)
        answer = sb(p, 'open b2ldiag://uiperf' + ('?sc' if '--sc' in a else ''))
        print('\n'.join(answer))
        if not answer or 'failed' in answer[-1]:
            sys.exit('B2L Diag did not open (locked? installed? usb-live.txt has SpringBoard\'s reason)')
        out = os.path.join(os.path.dirname(LIVE), time.strftime('uiperf-%Y%m%d-%H%M%S.txt'))
        swipe_until = next_swipe = 0
        up = True
        with open(out, 'w') as f:
            for l in p.lines(float(a[0]) if a and a[0][0].isdigit() else 150):
                f.write(l + '\n')
                if 'B2LDIAG' in l or l.startswith(('B2L PROF:', 'B2L PROF T:', 'B2L SC')):
                    print(l, flush=True)
                if 'B2LDIAG UI perf | doigt : glissés maintenant' in l:
                    swipe_until = time.time() + 9
                if 'B2LDIAG UI perf | end' in l:
                    break
                if next_swipe <= time.time() < swipe_until:   # a quick fling, up then down, like a thumb
                    p.send('touch 500 780 500 330 140' if up else 'touch 500 330 500 780 140')
                    up, next_swipe = not up, time.time() + 0.6
        print(f'kept in {out}')
    elif mode == 'install':
        install(p, a[0], '--launch' in a, '--no-respring' not in a)
    elif mode == 'uninstall':
        app = a[0] if a[0].endswith('.app') else a[0] + '.app'
        final = f'/Applications/{app}'
        ident = None
        for l in sb(p, 'apps', 30):
            if f'| {final} |' in l:
                ident = l.split(' app ', 1)[1].split(' |')[0]
        console(p, 'mkdir /private/var/b2l-sideload', r'usb: mkdir')
        console(p, 'mkdir /private/var/b2l-sideload/removed', r'usb: mkdir')
        m = console(p, f'mv {final} /private/var/b2l-sideload/removed/{app}.{time.strftime("%Y%m%d-%H%M%S")}',
                    r'usb: mv .*: (done|error)')
        if m[1] != 'done':
            sys.exit(f'{final} could not be moved away')
        if ident:
            ls_rebuild(p, ident, False, '--no-respring' not in a)
    else:
        sys.exit(f'unknown command {mode}; b2l-usb.py help')


if __name__ == '__main__':
    main()
