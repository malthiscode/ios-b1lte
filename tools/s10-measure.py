#!/usr/bin/env python3
"""s10-measure.py -- one minute of the phone, over its USB console: which cores run, how busy each is, each group's rate
and load, the temperatures, frames shown and late, the kernel's threads, writes to the flash.

  tools/s10-measure.py OUT.json [--seconds 60] [--swipe] [--lock DIR] [--sysctl NAME=VALUE ...]
  tools/s10-measure.py --compare BEFORE.json AFTER.json
  tools/s10-measure.py --self-test

--swipe draws the same page swipes every time (the home screen in front), so that two runs did the same work; without it
the phone is only watched. --lock DIR is made while the port is used and removed after (the agents' usb.lock).
--sysctl sets one first, e.g. kern.hakios.s10_gov_floor=50, and leaves it. A run's start temperature is in the
table: compare runs that began within 3 C of each other.
"""
import argparse, errno, fcntl, glob, json, os, re, select, sys, termios, time, tty

COUNTERS = {'frames': 'kern.redwood.b2l_fb_swaps', 'late': 'kern.redwood.b2l_fb_late',
            'writes': 'kern.hakios.ufs_writes', 'write_bytes': 'kern.hakios.ufs_write_bytes'}
GROUPS = ('A55', 'A75', 'M4', 'G3D')
CORE = re.compile(r'usb: core (\d+) \((0x[0-9a-f]+)\): busy (\d+) ms \((\d+)%\), (\d+) ms in interrupts, asleep (\d+)')
THREAD = re.compile(r'usb: kernel thread (.+?)\s+(?:0x[0-9a-f]+|0): (\d+) ms \((\d+)%\), on (\d+) times')
TASK = re.compile(r'usb: top +\d+ (.+?) +user +(\d+) ms +kernel +(\d+) ms +(\d+)% of a core')
THERMAL = re.compile(r's10_thermal: big (-?\d+) mid (-?\d+) little (-?\d+) g3d (-?\d+) C; kHz A55 (\d+) A75 (\d+) M4 (\d+) '
                     r'G3D (\d+) \(at most (\d+) (\d+) (\d+) (\d+)\); load (\d+) (\d+) (\d+) (\d+) %')


def counters(text):
    found = {}
    for key, name in COUNTERS.items():
        values = re.findall(rf'usb: {re.escape(name)} = (\d+)', text)
        if values:
            found[key] = int(values[-1])
    return found


def result(before, during, after, seconds):
    """The three stretches of the console's text, made one table: before (counters), the minute, after (counters, top)"""
    first, last, table = counters(before), counters(after), {}
    delta = {key: last[key] - first[key] for key in first if key in last}
    if 'frames' in delta:
        table['frames a second'] = round(delta['frames'] / seconds, 1)
    if 'late' in delta:
        table['late frames a second'] = round(delta['late'] / seconds, 1)
    if 'writes' in delta:
        table['flash writes a second'] = round(delta['writes'] / seconds, 1)
        if delta['writes'] and 'write_bytes' in delta:
            table['KB a flash write'] = round(delta['write_bytes'] / delta['writes'] / 1024, 1)
    looks = [[int(v) for v in m] for m in THERMAL.findall(during)]
    if looks:
        for i, name in enumerate(('M4', 'A75', 'A55', 'G3D')):
            values = [look[i] for look in looks]
            table[f'{name} C, first'], table[f'{name} C, most'] = values[0], max(values)
        for i, name in enumerate(GROUPS):
            table[f'{name} MHz'] = round(sum(look[4 + i] for look in looks) / len(looks) / 1000)
            table[f'{name} MHz allowed, least'] = min(look[8 + i] for look in looks) // 1000
            table[f'{name} load %'] = round(sum(look[12 + i] for look in looks) / len(looks))
    cores = CORE.findall(after)
    table['cores that worked'] = sum(int(ms) > 0 for _, _, ms, *_ in cores)
    for _, phys, _, busy, _, asleep in cores:
        table[f'core {phys} busy %'], table[f'core {phys} sleeps a second'] = int(busy), int(asleep)
    for name, _, _, percent in TASK.findall(after)[:6]:
        table[f'{name} % of a core'] = int(percent)
    for name, _, percent, times in THREAD.findall(after):
        key = f'thread {name} wakeups a second'
        table[key] = table.get(key, 0) + int(times)
    return table


def show(tables):
    keys = list(dict.fromkeys(key for table in tables for key in table))
    for key in keys:
        print(f'{key:46}' + ''.join(f'{table.get(key, "-"):>12}' for table in tables))


class Console:
    def __init__(self):
        ports = sorted(glob.glob('/dev/cu.usbmodem*'))
        if not ports:
            sys.exit('no USB console: is the phone up and plugged in?')
        end = time.time() + 60
        while True:
            try:
                self.fd = os.open(ports[0], os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
                fcntl.ioctl(self.fd, termios.TIOCEXCL)
                break
            except OSError as error:
                if error.errno != errno.EBUSY or time.time() > end:
                    raise
                time.sleep(0.2)
        os.set_blocking(self.fd, True)
        tty.setraw(self.fd, termios.TCSANOW)

    def say(self, lines, seconds):
        """The lines sent, and what came until SECONDS after the last"""
        got = b''
        for line in lines:
            os.write(self.fd, (line + '\n').encode())
            got += self.read(0.3)
        return (got + self.read(seconds)).decode(errors='replace')

    def read(self, seconds):
        end, got = time.time() + seconds, b''
        while (left := end - time.time()) > 0:
            if select.select([self.fd], [], [], left)[0]:
                got += os.read(self.fd, 65536)
        return got


def measure(options):
    console = Console()
    ask = [f'sysctl {name}' for name in COUNTERS.values()]
    if options.sysctl:
        print(console.say([f'sysctl {pair}' for pair in options.sysctl], 1))
    before = console.say(ask + ['top'], 1)
    began = time.time()
    # a stroke of 250 ms each second, left and right in turn
    during = console.say([f'swipe lr {int(options.seconds)} 250 750'] if options.swipe else [], options.seconds)
    after = console.say(ask, 0.5)
    seconds = time.time() - began
    after += console.say(['top'], 3)
    return result(before, during, after, seconds)


def self_test():
    names = COUNTERS
    before = f"usb: {names['frames']} = 100\nusb: {names['late']} = 5\n" \
             f"usb: {names['writes']} = 10\nusb: {names['write_bytes']} = 0\n"
    during = ('s10_thermal: big 78 mid 75 little 74 g3d 72 C; kHz A55 130000 A75 2210000 M4 936000 G3D 650000 (at most 1456000 '
              '2210000 1820000 650000); load 0 69 28 51 %; 0 20 95 11 changes in 10 s\r\n'
              's10_thermal: big 82 mid 77 little 78 g3d 73 C; kHz A55 130000 A75 2210000 M4 1378000 G3D 650000 (at most 1456000 '
              '2210000 1378000 650000); load 0 78 97 54 %; 0 10 12 21 changes in 10 s\r\n')
    after = (f"usb: {names['frames']} = 700\r\nusb: {names['late']} = 25\r\n"
             f"usb: {names['writes']} = 30\r\nusb: {names['write_bytes']} = 163840\r\n"
             'usb: top      0 kernel_task              user      0 ms  kernel    420 ms   21% of a core\r\n'
             'usb: core 0 (0x101): busy 5778 ms (36%), 472 ms in interrupts, asleep 3291 times a second\r\n'
             'usb: core 4 (0x300): busy 0 ms (0%), 0 ms in interrupts, asleep 0 times a second\r\n'
             'usb: kernel thread apfs-commit                  0: 1693 ms (10%), on 1681 times a second\r\n'
             'usb: kernel thread thread call high #2          0xfffffff0073c3f40: 59 ms (0%), on 90 times a second\r\n')
    table = result(before, during, after, 10)
    expected = {'frames a second': 60.0, 'late frames a second': 2.0, 'KB a flash write': 8.0, 'M4 C, first': 78, 'M4 C, most': 82,
                'M4 MHz': 1157, 'M4 MHz allowed, least': 1378, 'A75 load %': 74, 'cores that worked': 1,
                'core 0x101 sleeps a second': 3291, 'kernel_task % of a core': 21,
                'thread apfs-commit wakeups a second': 1681, 'thread thread call high #2 wakeups a second': 90}
    for key, value in expected.items():
        assert table.get(key) == value, (key, table.get(key), value)
    print('s10-measure: ok')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('out', nargs='?')
    parser.add_argument('--seconds', type=float, default=60)
    parser.add_argument('--swipe', action='store_true')
    parser.add_argument('--lock')
    parser.add_argument('--sysctl', action='append', default=[], metavar='NAME=VALUE')
    parser.add_argument('--compare', nargs=2, metavar=('BEFORE', 'AFTER'))
    parser.add_argument('--self-test', action='store_true')
    options = parser.parse_args()
    if options.self_test:
        self_test()
    elif options.compare:
        show([json.load(open(path)) for path in options.compare])
    elif options.out:
        if options.lock:
            os.mkdir(options.lock)          # (there already: somebody has the port, and this ends here)
        try:
            table = measure(options)
        finally:
            if options.lock:
                os.rmdir(options.lock)
        with open(options.out, 'w') as file:
            json.dump(table, file, indent=1)
        show([table])
    else:
        parser.error('OUT.json, --compare or --self-test')


if __name__ == '__main__':
    main()
