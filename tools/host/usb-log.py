#!/usr/bin/env python3
# usb-log.py [--seconds N] [--out FILE] [CMD ...] -- B1L-0377: the phone's USB serial port (redwood_dwc3.c, 1209:0001):
# sends each CMD as a console line (e.g. "pkill SpringBoard"), then appends everything the phone sends (the kernel's log,
# "U NAME| ..." lines of the programs' os_log) to FILE (default beyond2lte-ios/out/logs/usb-live.txt) for N seconds
# (default 30; 0: until Ctrl-C). Prints how many lines came, and how many were programs'.
import argparse, glob, os, select, sys, termios, time

a = argparse.ArgumentParser()
a.add_argument('--seconds', type=float, default=30)
a.add_argument('--out', default=os.path.expanduser('~/Developer/s10-port/beyond2lte-ios/out/logs/usb-live.txt'))
a.add_argument('cmd', nargs='*')
o = a.parse_args()
ports = sorted(glob.glob('/dev/cu.usbmodem*'))
if not ports:
    sys.exit('no /dev/cu.usbmodem*: phone not enumerated (replug the cable under iOS)')
fd = os.open(ports[0], os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
t = termios.tcgetattr(fd)
t[3] &= ~(termios.ICANON | termios.ECHO | termios.ISIG)
t[1] &= ~termios.OPOST
t[0] &= ~(termios.ICRNL | termios.IXON)
termios.tcsetattr(fd, termios.TCSANOW, t)
for c in o.cmd:
    os.write(fd, c.encode() + b'\r\n')
end = time.time() + o.seconds if o.seconds > 0 else float('inf')
lines = ulines = 0
with open(o.out, 'ab') as f:
    try:
        while time.time() < end:
            r, _, _ = select.select([fd], [], [], 0.5)
            if not r:
                continue
            try:
                b = os.read(fd, 65536)
            except BlockingIOError:
                continue
            if not b:
                break
            f.write(b)
            lines += b.count(b'\n')
            ulines += b.count(b'\nU ')
    except KeyboardInterrupt:
        pass
os.close(fd)
print(f'{ports[0]}: {lines} lines ({ulines} from programs) appended to {o.out}')
