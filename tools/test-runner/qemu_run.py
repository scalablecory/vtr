#!/usr/bin/env python3
"""Boot a UEFI image under QEMU/KVM and assert on its serial output.

Exit protocol: the guest writes a byte v to the isa-debug-exit port 0xf4 and QEMU exits
with status (v << 1) | 1. vtr images write 0x10 for success (status 33) and 0x11 for failure
(status 35). Any other status, a timeout, or a missing --expect pattern fails the run.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

OVMF_CODE = '/usr/share/OVMF/OVMF_CODE_4M.fd'
OVMF_VARS = '/usr/share/OVMF/OVMF_VARS_4M.fd'
SUCCESS = 33


def qemu_command(image, vars_copy, netdev=None, mac=None, memory=256, cpu='host'):
    # cpu 'host' runs under KVM; 'max' runs QEMU's TCG emulator with every feature it models
    # (RDSEED, for instance, which some hosts lack). TCG is much slower.
    accel = 'kvm' if cpu == 'host' else 'tcg'
    cmd = ['qemu-system-x86_64', '-machine', 'q35,accel=' + accel, '-cpu', cpu, '-smp', '1',
           '-m', str(memory), '-display', 'none', '-serial', 'stdio', '-no-reboot',
           '-drive', 'if=pflash,format=raw,readonly=on,file=' + OVMF_CODE,
           '-drive', 'if=pflash,format=raw,file=' + vars_copy,
           '-drive', 'format=raw,file=' + image + ',if=none,id=esp',
           '-device', 'virtio-blk-pci,drive=esp,bootindex=0',
           '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x04']
    if netdev:
        cmd += ['-netdev', netdev,
                '-device', 'virtio-net-pci,netdev=n0,disable-legacy=on,romfile=,mac=' +
                (mac or '52:54:00:12:34:56')]
    else:
        cmd += ['-nic', 'none']
    return cmd


class Guest:
    """A running QEMU guest whose serial output is collected in the background."""

    def __init__(self, image, netdev=None, mac=None, echo=True, cpu='host'):
        self.tmp = tempfile.mkdtemp(prefix='vtr-qemu-')
        vars_copy = os.path.join(self.tmp, 'vars.fd')
        shutil.copy(OVMF_VARS, vars_copy)
        img_copy = os.path.join(self.tmp, 'esp.img')
        shutil.copy(image, img_copy)
        self.start = time.monotonic()
        self.proc = subprocess.Popen(qemu_command(img_copy, vars_copy, netdev, mac, cpu=cpu),
                                     stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                     stderr=subprocess.STDOUT)
        self.output = ''
        self.lock = threading.Lock()
        self.echo = echo
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()

    def _read(self):
        for raw in iter(lambda: self.proc.stdout.readline(), b''):
            line = raw.decode('utf-8', 'replace')
            with self.lock:
                self.output += line
            if self.echo:
                sys.stdout.write('[%6.2f] %s' % (time.monotonic() - self.start, line))
                sys.stdout.flush()

    def wait_for(self, pattern, timeout):
        deadline = time.monotonic() + timeout
        rx = re.compile(pattern)
        while time.monotonic() < deadline:
            with self.lock:
                m = rx.search(self.output)
            if m:
                return m
            if self.proc.poll() is not None:
                self.reader.join(1)
                with self.lock:
                    return rx.search(self.output)
            time.sleep(0.05)
        return None

    def wait_exit(self, timeout):
        try:
            return self.proc.wait(timeout)
        except subprocess.TimeoutExpired:
            return None

    def kill(self):
        if self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait()
        self.reader.join(1)
        shutil.rmtree(self.tmp, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--image', required=True)
    ap.add_argument('--expect', action='append', default=[])
    ap.add_argument('--timeout', type=float, default=60)
    ap.add_argument('--netdev')
    ap.add_argument('--expect-status', type=int, default=SUCCESS)
    ap.add_argument('--cpu', default='host', help="'host' (KVM) or a TCG model such as 'max'")
    args = ap.parse_args()
    g = Guest(args.image, args.netdev, cpu=args.cpu)
    try:
        status = g.wait_exit(args.timeout)
        g.reader.join(2)
        ok = True
        if status is None:
            print('qemu_run: timeout after %.0f s' % args.timeout)
            ok = False
        elif status != args.expect_status:
            print('qemu_run: guest exit status %d (expected %d)' % (status, args.expect_status))
            ok = False
        for e in args.expect:
            if not re.search(e, g.output):
                print('qemu_run: missing expected output: %r' % e)
                ok = False
        return 0 if ok else 1
    finally:
        g.kill()


if __name__ == '__main__':
    sys.exit(main())
