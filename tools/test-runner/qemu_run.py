#!/usr/bin/env python3
"""Boot an image under QEMU and assert on its serial output: a UEFI image (x86-64 under
KVM, AArch64 virt under TCG) or a microcontroller ELF (Cortex-M on mps2-an505, RV32 on
riscv32 virt, both under TCG with no firmware).

Exit protocol: on x86-64 the guest writes a byte v to the isa-debug-exit port 0xf4 and
QEMU exits with status (v << 1) | 1. vtr images write 0x10 for success (status 33) and
0x11 for failure (status 35). Everywhere else the guest exits through semihosting with
the same statuses. Any other status, a timeout, or a missing --expect pattern fails the run.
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
AAVMF_CODE = '/usr/share/AAVMF/AAVMF_CODE.fd'
AAVMF_VARS = '/usr/share/AAVMF/AAVMF_VARS.fd'
SUCCESS = 33


def vars_template(arch):
    return AAVMF_VARS if arch == 'aarch64' else OVMF_VARS


def drive_args(drives):
    """Extra raw disks, each a virtio-blk-pci device after the boot ESP (modern only)."""
    args = []
    for i, path in enumerate(drives):
        args += ['-drive', 'format=raw,file=%s,if=none,id=disk%d' % (path, i),
                 '-device', 'virtio-blk-pci,drive=disk%d,disable-legacy=on' % i]
    return args


def nic_device(mac, queues):
    """The virtio-net device; with several queue pairs, multiqueue (the netdev must be
    opened with as many queues) and an MSI-X vector per queue plus config and control."""
    dev = 'virtio-net-pci,netdev=n0,disable-legacy=on,romfile=,mac=' + (mac or '52:54:00:12:34:56')
    if queues > 1:
        dev += ',mq=on,vectors=%d' % (2 * queues + 2)
    return dev


def qemu_command_cortex_m(image):
    # The constrained profile (phase 8): QEMU's MPS2 board with the AN505 FPGA image, a
    # Cortex-M33, under TCG. No firmware: QEMU loads the ELF and the core starts at the
    # vector table it holds. No network. Semihosting carries the exit status, as on AArch64.
    return ['qemu-system-arm', '-machine', 'mps2-an505', '-cpu', 'cortex-m33',
            '-display', 'none', '-serial', 'stdio', '-no-reboot',
            '-semihosting-config', 'enable=on,target=native', '-kernel', image]


# The RP2350's Hazard3 cores as configured there (datasheet 3.8.1): RV32IMAC, Zicsr,
# Zifencei, Zba, Zbb, Zbs, Zbkb, Zcb, Zcmp, PMP; no floating point. QEMU's rv32 model has
# more (it cannot drop every extension); the image's -march uses only these.
HAZARD3_CPU = ('rv32,i=true,m=true,a=true,c=true,f=false,d=false,zfa=false,zicsr=true,'
               'zifencei=true,zba=true,zbb=true,zbs=true,zbkb=true,zca=true,zcb=true,'
               'zcmp=true,pmp=true')


def qemu_command_riscv32(image, smp=1, semihosting=True):
    # The RV32 constrained profile (decision 0041): QEMU's virt board under TCG, one hart
    # with the Hazard3 ISA, no firmware (-bios none: every hart starts at the ELF in DRAM
    # in machine mode). No network. Semihosting carries the exit status, as on Cortex-M;
    # without it (as on a chip with no debugger) the image must halt instead.
    cmd = ['qemu-system-riscv32', '-machine', 'virt', '-cpu', HAZARD3_CPU, '-smp', str(smp),
           '-m', '128', '-bios', 'none', '-display', 'none', '-serial', 'stdio', '-no-reboot']
    if semihosting:
        cmd += ['-semihosting-config', 'enable=on,target=native']
    return cmd + ['-kernel', image]


# Profiles that boot a bare ELF: no firmware, so no variable store.
MCU_ARCHES = ('cortex-m', 'riscv32')


def qemu_command(image, vars_copy, netdev=None, mac=None, memory=256, cpu='host', arch='x86_64',
                 smp=1, queues=1, semihosting=True, machine='q35', devices=(), drives=()):
    if arch == 'cortex-m':
        return qemu_command_cortex_m(image)
    if arch == 'riscv32':
        return qemu_command_riscv32(image, smp, semihosting)
    if arch == 'aarch64':
        return qemu_command_aarch64(image, vars_copy, netdev, mac, memory, smp, queues) + \
            drive_args(drives)
    # cpu 'host' runs under KVM; 'max' runs QEMU's TCG emulator with every feature it models
    # (RDSEED, for instance, which some hosts lack). TCG is much slower.
    accel = 'kvm' if cpu == 'host' else 'tcg'
    # q35 (PCIe, with an MCFG); 'pc' (i440FX: conventional PCI, no MCFG) tests the ports path.
    cmd = ['qemu-system-x86_64', '-machine', machine + ',accel=' + accel, '-cpu', cpu, '-smp', str(smp),
           '-m', str(memory), '-display', 'none', '-serial', 'stdio', '-no-reboot',
           '-drive', 'if=pflash,format=raw,readonly=on,file=' + OVMF_CODE,
           '-drive', 'if=pflash,format=raw,file=' + vars_copy,
           '-drive', 'format=raw,file=' + image + ',if=none,id=esp',
           '-device', 'virtio-blk-pci,drive=esp,bootindex=0',
           '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x04']
    if netdev:
        cmd += ['-netdev', netdev, '-device', nic_device(mac, queues)]
    else:
        cmd += ['-nic', 'none']
    for d in devices:
        cmd += ['-device', d]
    return cmd + drive_args(drives)


def qemu_command_aarch64(image, vars_copy, netdev, mac, memory, smp=1, queues=1):
    # QEMU's virt machine under TCG (the host is x86-64), AAVMF firmware. acpi=off: the
    # firmware then publishes the device tree the platform reads; gic-version=2: the
    # platform drives a GICv2 with v2m MSIs. -cpu max has FEAT_RNG (the entropy source).
    # Semihosting carries the exit status (the platform's finish), as isa-debug-exit does
    # on x86: status 33 for success, 35 for failure.
    cmd = ['qemu-system-aarch64', '-machine', 'virt,acpi=off,gic-version=2', '-cpu', 'max',
           '-smp', str(smp), '-m', str(memory), '-display', 'none', '-serial', 'stdio',
           '-no-reboot', '-semihosting-config', 'enable=on,target=native',
           '-drive', 'if=pflash,format=raw,readonly=on,file=' + AAVMF_CODE,
           '-drive', 'if=pflash,format=raw,file=' + vars_copy,
           '-drive', 'format=raw,file=' + image + ',if=none,id=esp',
           '-device', 'virtio-blk-pci,drive=esp,bootindex=0']
    if smp > 1:
        # One TCG thread per vCPU: the cores then really run in parallel (and race).
        cmd[cmd.index('-machine'):cmd.index('-machine')] = ['-accel', 'tcg,thread=multi']
    if netdev:
        cmd += ['-netdev', netdev, '-device', nic_device(mac, queues)]
    else:
        cmd += ['-nic', 'none']
    return cmd


class Guest:
    """A running QEMU guest whose serial output is collected in the background."""

    def __init__(self, image, netdev=None, mac=None, echo=True, cpu='host', arch='x86_64',
                 smp=1, queues=1, semihosting=True, machine='q35', devices=(), drives=()):
        self.tmp = tempfile.mkdtemp(prefix='vtr-qemu-')
        vars_copy = os.path.join(self.tmp, 'vars.fd')
        if arch not in MCU_ARCHES:
            shutil.copy(vars_template(arch), vars_copy)
        img_copy = os.path.join(self.tmp, 'esp.img')
        shutil.copy(image, img_copy)
        self.start = time.monotonic()
        self.proc = subprocess.Popen(qemu_command(img_copy, vars_copy, netdev, mac, cpu=cpu,
                                                  arch=arch, smp=smp, queues=queues,
                                                  semihosting=semihosting, machine=machine,
                                                  devices=devices, drives=drives),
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


def halts(g, args, quiet=2.0):
    """Every expected pattern appears, then the output stops and QEMU keeps running."""
    deadline = time.monotonic() + args.timeout
    for e in args.expect:
        if not g.wait_for(e, max(0.0, deadline - time.monotonic())):
            print('qemu_run: missing expected output: %r' % e)
            return 1
    with g.lock:
        before = len(g.output)
    if g.wait_exit(quiet) is not None:
        print('qemu_run: guest exited (status %d) instead of halting' % g.proc.returncode)
        return 1
    with g.lock:
        grew = g.output[before:]
    if grew:
        print('qemu_run: output went on after the expected lines: %r' % grew[:200])
        return 1
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--image', required=True)
    ap.add_argument('--expect', action='append', default=[])
    ap.add_argument('--timeout', type=float, default=60)
    ap.add_argument('--netdev')
    ap.add_argument('--expect-status', type=int, default=SUCCESS)
    ap.add_argument('--cpu', default='host', help="'host' (KVM) or a TCG model such as 'max'")
    ap.add_argument('--arch', default='x86_64', choices=['x86_64', 'aarch64', 'cortex-m', 'riscv32'])
    ap.add_argument('--smp', type=int, default=1, help='virtual CPUs')
    ap.add_argument('--queues', type=int, default=1,
                    help='virtio-net queue pairs (the --netdev needs queues=N too)')
    ap.add_argument('--halts', action='store_true',
                    help='riscv32 without semihosting: the guest must print every --expect '
                         'and then go quiet without exiting (a halted hart)')
    ap.add_argument('--machine', default='q35', choices=['q35', 'pc'],
                    help="x86-64 machine: q35 (PCIe, MCFG) or pc (i440FX, no MCFG)")
    ap.add_argument('--device', action='append', default=[],
                    help='an extra QEMU -device (repeatable)')
    args = ap.parse_args()
    g = Guest(args.image, args.netdev, cpu=args.cpu, arch=args.arch, smp=args.smp,
              queues=args.queues, semihosting=not args.halts, machine=args.machine,
              devices=args.device)
    try:
        if args.halts:
            return halts(g, args)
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
