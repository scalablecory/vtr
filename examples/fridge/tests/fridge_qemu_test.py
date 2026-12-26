#!/usr/bin/env python3
"""The fridge's image on a PC of QEMU (ctest fridge_qemu), with a name server and a web server
outside it, on this machine's loopback in a namespace of the test's own. QEMU's user network is
the fridge's router: it has the DHCP server, and hands questions for names on to ours.

1. The fridge starts with nothing said to it, and its first report arrives, by name.
2. Its cable is out for two seconds: the display says nothing of it, and the next report arrives.
3. Its cable is out for longer: the display says that, and after its return a report arrives.
4. The web server goes: the display says that nobody answers there.

usage: fridge_qemu_test.py IMAGE [--arch x86_64|aarch64]"""
import argparse
import http.server
import os
import pathlib
import shutil
import subprocess
import sys
import threading
import time

ROOT = pathlib.Path(__file__).resolve().parents[3]
for place in ('libraries/net/dns/examples', 'tools/netns', 'tools/test-runner'):
    sys.path.insert(0, str(ROOT / place))
import qemu_run  # noqa: E402
import run_dir  # noqa: E402
from small_network import A, enter  # noqa: E402

LAB = '10.0.2.2'  # QEMU's name for this machine's loopback
SLOWER = {'x86_64': 1, 'aarch64': 3}  # emulated, not run by the processor


class Lab(http.server.BaseHTTPRequestHandler):
    """Takes the reports."""
    reports = []

    def do_POST(self):
        body = self.rfile.read(int(self.headers['Content-Length'])).decode()
        self.reports.append((self.headers['Host'], self.path, body))
        self.send_response(200)
        self.send_header('Content-Length', '0')
        self.end_headers()

    def log_message(self, *args):
        pass


class Fridge:
    """The image as it runs, its display and its cable."""

    def __init__(self, image, arch):
        self.tmp = run_dir.make('fridge')
        self.out = qemu_run.output_file()
        variables, disk = os.path.join(self.tmp, 'vars.fd'), os.path.join(self.tmp, 'esp.img')
        shutil.copy(qemu_run.vars_template(arch), variables)
        shutil.copy(image, disk)
        self.monitor = os.path.join(self.tmp, 'monitor')
        command = qemu_run.qemu_command(disk, variables, arch=arch,
                                        devices=['e1000e,netdev=n0,romfile='])
        command += ['-netdev', 'user,id=n0', '-monitor', 'unix:%s,server,nowait' % self.monitor]
        self.proc = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=self.out,
                                     stderr=subprocess.STDOUT)

    def display(self):
        self.out.seek(0)
        return self.out.read()

    def cable(self, state):
        qemu_run.monitor_command(self.monitor, 'set_link n0 ' + state)

    def within(self, seconds, what, true):
        """Waits until `true()`."""
        end = time.monotonic() + seconds
        while not true():
            if self.proc.poll() is not None or time.monotonic() > end:
                raise AssertionError('%s: not within %d s' % (what, seconds))
            time.sleep(0.05)


def story(fridge, slower):
    def reported(what, within=15):
        before = len(Lab.reports)
        fridge.within(within * slower, what, lambda: len(Lab.reports) > before)

    def says(text, within=25):
        fridge.within(within * slower, 'the display: ' + text,
                      lambda: text in fridge.display()[seen:])

    seen = 0
    start = time.monotonic()
    reported('the first report', 30)
    print('first report after %.1f s' % (time.monotonic() - start))
    assert Lab.reports[0] == ('lab.example', '/fridges/3', '4.0'), Lab.reports[0]
    says('sent')

    fridge.cable('off')
    time.sleep(2)
    fridge.cable('on')
    reported('a report after two seconds without the cable')
    says('sent\nsent')  # and nothing between them

    seen = len(fridge.display())
    fridge.cable('off')
    says('this machine has no link: no cable is plugged in, or its other end is off')
    fridge.cable('on')
    reported('a report after the cable is back')
    print('all of it after %.1f s' % (time.monotonic() - start))


def main():
    options = argparse.ArgumentParser(description=__doc__)
    options.add_argument('image')
    options.add_argument('--arch', default='x86_64', choices=SLOWER)
    options = options.parse_args()
    enter({'lab.example': [(A, LAB)]})
    lab = http.server.ThreadingHTTPServer(('127.0.0.1', 80), Lab)
    threading.Thread(target=lab.serve_forever, daemon=True).start()
    fridge = Fridge(options.image, options.arch)
    try:
        story(fridge, SLOWER[options.arch])
        seen = len(fridge.display())
        lab.shutdown()
        lab.server_close()
        fridge.within(25 * SLOWER[options.arch], 'the display says that the server is gone',
                      lambda: 'nobody answers there' in fridge.display()[seen:])
    except AssertionError as wrong:
        print('FAIL:', wrong)
        return 1
    finally:
        fridge.proc.kill()
        fridge.proc.wait()
        print(fridge.display())
    print('%d reports' % len(Lab.reports))
    return 0


if __name__ == '__main__':
    sys.exit(main())
