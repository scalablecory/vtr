#!/usr/bin/env python3
"""Boot an image under QEMU and assert on its serial output: a UEFI image (x86-64 under
KVM, AArch64 virt under TCG), an arm64 kernel Image on a QEMU board (raspi3b, raspi4b,
virt, xlnx-zcu102; --arch aarch64-kernel) or a microcontroller ELF (Cortex-M on
mps2-an505, RV32 on riscv32 virt, both under TCG with no firmware).

Exit protocol: on x86-64 the guest writes a byte v to the isa-debug-exit port 0xf4 and
QEMU exits with status (v << 1) | 1. vtr images write 0x10 for success (status 33) and
0x11 for failure (status 35). Everywhere else the guest exits through semihosting with
the same statuses. Any other status, a timeout, or a missing --expect pattern fails the run.
"""
import argparse
import ctypes
import fcntl
import filecmp
import http.client
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time

import nor_flash

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'netns'))
import run_dir  # noqa: E402

OVMF_CODE = '/usr/share/OVMF/OVMF_CODE_4M.fd'
OVMF_VARS = '/usr/share/OVMF/OVMF_VARS_4M.fd'
AAVMF_CODE = '/usr/share/AAVMF/AAVMF_CODE.fd'
AAVMF_VARS = '/usr/share/AAVMF/AAVMF_VARS.fd'
SUCCESS = 33


class _Output:
    """A child's output the test reads (seek(0), read()) while the child writes: the
    reader keeps its own position and takes the bytes with pread, never through the file
    description's offset, which the child's writes share. A write landing between the
    test's seek and its read, or during it, moves that offset to the end: a read through
    it gave '' or skipped the text before ("link up" seen as "link p" under load). Line
    ends come as text mode gave them."""

    def __init__(self, path):
        self._file = open(path, 'wb+') if path else tempfile.TemporaryFile(mode='wb+')
        flags = fcntl.fcntl(self._file.fileno(), fcntl.F_GETFL)
        fcntl.fcntl(self._file.fileno(), fcntl.F_SETFL, flags | os.O_APPEND)
        self._pos = 0

    def fileno(self):
        return self._file.fileno()

    def seek(self, pos):
        self._pos = pos
        return pos

    def read(self):
        chunks = []
        while True:
            chunk = os.pread(self._file.fileno(), 1 << 16, self._pos)
            if not chunk:
                break
            self._pos += len(chunk)
            chunks.append(chunk)
        text = b''.join(chunks).decode('utf-8', errors='replace')
        return text.replace('\r\n', '\n').replace('\r', '\n')

    def close(self):
        self._file.close()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()


def output_file(path=None):
    """A file for a child's stdout that the test reads (seek(0), read()) while the child
    still writes it: PATH, emptied, or one without a name. Every write appends (O_APPEND,
    whatever the shared offset holds), and the reader takes the text by position
    (_Output)."""
    return _Output(path)


def monitor_command(path, command, timeout=20):
    """Runs COMMAND on the QEMU monitor whose socket is PATH, waiting for the next prompt."""
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
        s.settimeout(timeout)
        s.connect(path)
        for text in (None, command):
            if text is not None:
                s.sendall(text.encode() + b'\n')
            seen = b''
            while b'(qemu) ' not in seen:
                data = s.recv(4096)
                if not data:
                    raise ConnectionError('QEMU closed its monitor before the prompt')
                seen += data


def wait_quiet(read, quiet, within, clock=time.monotonic, sleep=time.sleep):
    """What `read()` (a console so far) gives once it has not changed for QUIET seconds, or
    None when that did not happen WITHIN so many."""
    deadline = clock() + within
    seen, since = read(), clock()
    while clock() < deadline:
        sleep(0.1)
        now = read()
        if now != seen:
            seen, since = now, clock()
        elif clock() - since >= quiet:
            return seen
    return None


def screendump_when_quiet(read, dump, quiet=1.2, within=12.0, clock=time.monotonic,
                          sleep=time.sleep):
    """Calls `dump()`, which takes the picture, with the console `read()` gives quiet for
    QUIET seconds before it and unchanged after it, again until so: that console, or None
    when it was never so WITHIN so many seconds.

    The default QUIET is past an event log's last line and a status refresh: the paint task
    reads the status line once per text_grid::status_period (1 s, log_sink.hpp), so a clock
    step just before the quiet shows only at the next refresh, and the display draws a line
    after the console has printed it and paints it up to text_grid::paint_interval later."""
    deadline = clock() + within
    while True:
        before = wait_quiet(read, quiet, deadline - clock(), clock, sleep)
        if before is None:
            return None
        dump()
        if read() == before:
            return before


def vars_template(arch):
    return AAVMF_VARS if arch == 'aarch64' else OVMF_VARS


def boot_disk_args(image):
    """The disk an x86-64 guest boots from: a VHDX (--vhdx) on a SCSI controller, as a
    Generation 2 Hyper-V VM has it, or a bare ESP on virtio-blk."""
    if image.endswith('.vhdx'):
        return ['-drive', 'format=vhdx,file=' + image + ',if=none,id=esp',
                '-device', 'virtio-scsi-pci', '-device', 'scsi-hd,drive=esp,bootindex=0']
    return ['-drive', 'format=raw,file=' + image + ',if=none,id=esp',
            '-device', 'virtio-blk-pci,drive=esp,bootindex=0']


def vhdx_of(image, directory):
    """The ESP `image` converted by mkvhdx.py (decision 0204), in `directory`. Exits unless
    qemu-img finds the file sound and the disk in it unchanged."""
    vhdx, raw = os.path.join(directory, 'disk.vhdx'), os.path.join(directory, 'disk.raw')
    tool = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                        'image-builder', 'mkvhdx.py')
    qemu_img = qemu_binary('qemu-img')
    for cmd in ([sys.executable, tool, image, vhdx, '--raw', raw],
                [qemu_img, 'check', '-q', '-f', 'vhdx', vhdx],
                [qemu_img, 'compare', '-q', '-f', 'vhdx', '-F', 'raw', vhdx, raw]):
        done = subprocess.run(cmd, capture_output=True, text=True, check=False)
        if done.returncode != 0:
            sys.exit('qemu_run: %s failed: %s%s' % (' '.join(cmd), done.stdout, done.stderr))
    return vhdx


def drive_args(drives, nvme_drives=()):
    """Extra raw disks, each a virtio-blk-pci device after the boot ESP (modern only), then
    each of `nvme_drives` as the namespace of its own NVMe controller."""
    args = []
    for i, path in enumerate(drives):
        args += ['-drive', 'format=raw,file=%s,if=none,id=disk%d' % (path, i),
                 '-device', 'virtio-blk-pci,drive=disk%d,disable-legacy=on' % i]
    for i, path in enumerate(nvme_drives):
        args += ['-drive', 'format=raw,file=%s,if=none,id=nvme%d' % (path, i),
                 '-device', 'nvme,serial=vtr%d,drive=nvme%d' % (i, i)]
    return args


def sd_pattern_image(path, mib):
    """An SD card image of `mib` MiB (QEMU needs a power of two) in which 512-byte block i
    starts with i (32 bits, little-endian) and byte j > 3 is (i * 131) ^ (j * 7) ^ (j >> 8),
    modulo 256: what platforms/aarch64-kernel/demo/sd_demo.cpp checks."""
    with open(path, 'wb') as f:
        for i in range(mib * 2048):
            b = bytearray(((i * 131) ^ (j * 7) ^ (j >> 8)) & 0xff for j in range(512))
            b[0:4] = i.to_bytes(4, 'little')
            f.write(b)


def blank_image(path, mib, texts=()):
    """A disk image of `mib` MiB of zeros, which take no room until they are written, and
    `texts` (offset, bytes)."""
    with open(path, 'wb') as f:
        f.truncate(mib << 20)
        for at, text in texts:
            f.seek(at)
            f.write(text)


def disk_changed(path, mib, texts):
    """Whether the image is no longer what blank_image() made."""
    with tempfile.TemporaryDirectory() as tmp:
        made = os.path.join(tmp, 'disk.img')
        blank_image(made, mib, texts)
        return not filecmp.cmp(path, made, shallow=False)


def parse_disk_text(text):
    """`OFFSET=TEXT` as (offset, bytes)."""
    offset, equals, wanted = text.partition('=')
    if not equals or not wanted or not offset.isdecimal():
        raise argparse.ArgumentTypeError('%r is not OFFSET=TEXT' % text)
    return int(offset), wanted.encode()


def parse_bound(text):
    """--at-most's argument: (the regex, whose group 1 is a number; the most it may be)."""
    pattern, eq, most = text.rpartition('=')
    try:
        if not eq or re.compile(pattern).groups != 1 or not most.isdigit():
            raise ValueError
    except (re.error, ValueError):
        raise argparse.ArgumentTypeError('%r is not REGEX=N with one group in REGEX' % text)
    return pattern, int(most)


def over_bound(output, bounds):
    """[what is wrong] with the numbers in `output`: one over its bound, or none there."""
    wrong = []
    for pattern, most in bounds:
        found = re.findall(pattern, output, re.MULTILINE)
        if not found:
            wrong.append('no number matches %r' % pattern)
        for n in found:
            if not n.isdigit() or int(n) > most:
                wrong.append('%s is over %d: %r' % (n, most, pattern))
    return wrong


def disk_lacks(path, texts):
    """The first of `texts` (offset, bytes) that the image does not hold, as a message."""
    with open(path, 'rb') as f:
        for offset, wanted in texts:
            f.seek(offset)
            found = f.read(len(wanted))
            if found != wanted:
                return 'the disk holds %r at %d, not %r' % (found, offset, wanted)
    return None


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
    return [qemu_binary('qemu-system-arm'), '-machine', 'mps2-an505', '-cpu', 'cortex-m33',
            '-display', 'none', '-serial', 'stdio', '-no-reboot',
            '-semihosting-config', 'enable=on,target=native', '-kernel', image]


# The RP2350's Hazard3 cores as configured there (datasheet 3.8.1): RV32IMAC, Zicsr,
# Zifencei, Zba, Zbb, Zbs, Zbkb, Zcb, Zcmp, PMP; no floating point. QEMU's rv32 model has
# more (it cannot drop every extension); the image's -march uses only these.
HAZARD3_CPU = ('rv32,i=true,m=true,a=true,c=true,f=false,d=false,zfa=false,zicsr=true,'
               'zifencei=true,zba=true,zbb=true,zbs=true,zbkb=true,zca=true,zcb=true,'
               'zcmp=true,pmp=true')


# The riscv32 boards, and the fewest harts of each: sifive_u's hart 0 is a management core
# with an ISA of its own, and its images run on hart 1.
RISCV32_MACHINES = {'virt': 1, 'sifive_u': 2}


def qemu_command_riscv32(image, smp=1, semihosting=True, machine='virt', flash=None):
    # The RV32 constrained profile (decision 0041): a QEMU board under TCG, its harts with
    # the Hazard3 ISA, no firmware (-bios none: every hart starts at the ELF in DRAM
    # in machine mode). No network. Semihosting carries the exit status, as on Cortex-M;
    # without it (as on a chip with no debugger) the image must halt instead.
    cmd = [qemu_binary('qemu-system-riscv32'), '-machine', machine, '-cpu', HAZARD3_CPU,
           '-smp', str(max(smp, RISCV32_MACHINES[machine])), '-m', '128', '-bios', 'none',
           '-display', 'none', '-serial', 'stdio', '-no-reboot']
    if semihosting:
        cmd += ['-semihosting-config', 'enable=on,target=native']
    if flash:  # sifive_u: the NOR part on its first SPI controller
        cmd += ['-drive', 'if=mtd,format=raw,file=' + flash]
    return cmd + ['-kernel', image]


# Every QEMU run uses the QEMU built from source (decision 0049, tools/qemu/build-qemu.sh),
# never the distribution's: Ubuntu noble's apt has only 8.2, which lacks raspi4b and newer
# devices (the owner, 2026-12-13: the newest QEMU in the user directory is the one to use).
# VTR_QEMU_PREFIX names another build. xlnx-zcu102 needs pixman: the build is configured
# with the pixman headers of Ubuntu's libpixman-1-dev unpacked into the user directory
# (design/hardware/qemu-boards.md), linking the system's libpixman.
PINNED_QEMU = os.path.expanduser('~/.local/opt/qemu-11.1.4')


def qemu_binary(name):
    """The path of qemu-system-<arch> (`name`) in the pinned build; exits if it is missing."""
    prefix = os.environ.get('VTR_QEMU_PREFIX') or PINNED_QEMU
    path = os.path.join(prefix, 'bin', name)
    if not os.access(path, os.X_OK):
        sys.exit('qemu_run: %s not found: run tools/qemu/build-qemu.sh (decision 0049)' % path)
    return path


# The kernel-image profile's machines (decision 0050): QEMU loads the arm64 Image with
# -kernel and passes the tree in x0, as the Pi firmware does with kernel8.img. QEMU makes
# the tree for virt only; the others take the platform's (--dtb). The Raspberry Pi
# machines have their RAM and cores fixed by the board; virt runs -cpu max (FEAT_RNG) with
# a GICv2 and v2m; xlnx-zcu102 has four A53s entered at EL1 with PSCI by SMC. The -el2
# forms turn on EL2 (virtualization=on): the image, and every core PSCI starts, enter at
# EL2, as on a board whose firmware boots its kernel there.
KERNEL_MACHINES = {
    'raspi3b': ['-machine', 'raspi3b'],
    'raspi4b': ['-machine', 'raspi4b'],
    'virt': ['-machine', 'virt,gic-version=2', '-cpu', 'max', '-m', '256'],
    'xlnx-zcu102': ['-machine', 'xlnx-zcu102', '-m', '2G'],
    'virt-el2': ['-machine', 'virt,gic-version=2,virtualization=on', '-cpu', 'max', '-m', '256'],
    'xlnx-zcu102-el2': ['-machine', 'xlnx-zcu102,virtualization=on', '-m', '2G'],
}


def qemu_command_kernel(image, machine, dtb=None, serial=0, semihosting=True, smp=1,
                        netdev=None, mac=None):
    cmd = [qemu_binary('qemu-system-aarch64')] + KERNEL_MACHINES[machine]
    # virt takes its core count from -smp (and writes it into its tree); the boards' are fixed.
    if machine in ('virt', 'virt-el2') and smp > 1:
        cmd += ['-smp', str(smp)]
    cmd += ['-display', 'none', '-no-reboot']
    # A netdev (its id n0) goes to the board's first on-board NIC (xlnx-zcu102: GEM0);
    # without one the NICs exist with no backend (a frame sent goes nowhere).
    if netdev:
        cmd += ['-netdev', netdev, '-net', 'nic,netdev=n0,macaddr=' + (mac or '52:54:00:12:34:56')]
    else:
        cmd += ['-nic', 'none']
    # Serial port `serial` (0: the PL011 or Cadence UART 0; 1: the raspi's mini UART) is
    # the console; the ports before it go nowhere.
    for _ in range(serial):
        cmd += ['-serial', 'null']
    cmd += ['-serial', 'stdio']
    if semihosting:
        cmd += ['-semihosting-config', 'enable=on,target=native']
    if dtb:
        cmd += ['-dtb', dtb]
    return cmd + ['-kernel', image]


# A tree given with -dtb reaches the guest with every /chosen/rng-seed property already
# replaced by random bytes: QEMU's arm boot code does it at each reset
# (qemu_fdt_randomize_seeds), so our trees' placeholder (platforms/aarch64-kernel/dts,
# decision 0066) needs nothing from this harness. Under -seed the bytes are deterministic.

# Profiles that boot a bare ELF: no firmware, so no variable store.
MCU_ARCHES = ('cortex-m', 'riscv32', 'aarch64-kernel')


def far_core_args(smp, cpu, far_cores):
    """What gives core N of `smp` the APIC id 257 * N: a socket for each, with so many cores
    that the socket's number starts at bit 8 of the id, and one core plugged into each, as
    `-smp` alone would fill the first socket. KVM offers extended destination ids, by which
    an MSI names an id over 255, only where QEMU has the I/O APIC ('named')."""
    topology = '1,sockets=%d,cores=129,threads=1,maxcpus=%d' % (smp, 129 * smp)
    others = []
    for n in range(1, smp):
        others += ['-device', '%s-x86_64-cpu,socket-id=%d,core-id=%d,thread-id=0'
                   % (cpu.split(',')[0], n, n)]
    return ',kernel-irqchip=' + ('split' if far_cores == 'named' else 'on'), topology, others


def qemu_command(image, vars_copy, netdev=None, mac=None, memory=256, cpu='host', arch='x86_64',
                 smp=1, queues=1, semihosting=True, machine='q35', devices=(), dtb=None,
                 serial=0, drives=(), nvme_drives=(), sd_card=None, flash=None, far_cores=None):
    if arch == 'aarch64-kernel':
        # The boards have no virtio NIC. With no --device, the netdev goes to the board's
        # on-board NIC (xlnx-zcu102: GEM0); with one, --netdev is only the backend and the
        # --device names the NIC on it (usb-net,netdev=n0 on raspi3b's USB).
        # The board's SD slot (raspi3b: on the SDHCI until the GPIOs move it). virt has none:
        # there the card is the drive `sd0`, for a --device sd-card,drive=sd0.
        slot = 'if=none,id=sd0' if machine == 'virt' else 'if=sd'
        sd = ['-drive', slot + ',format=raw,file=' + sd_card] if sd_card else []
        if not devices:
            return qemu_command_kernel(image, machine, dtb, serial, semihosting, smp, netdev,
                                       mac) + sd + drive_args(drives, nvme_drives)
        extra = ['-netdev', netdev] if netdev else []
        for d in devices:
            extra += ['-device', d]
        return qemu_command_kernel(image, machine, dtb, serial, semihosting, smp) + extra + sd + \
            drive_args(drives, nvme_drives)
    if arch == 'cortex-m':
        return qemu_command_cortex_m(image)
    if arch == 'riscv32':
        board = machine if machine in RISCV32_MACHINES else 'virt'
        return qemu_command_riscv32(image, smp, semihosting, board, flash)
    if arch == 'aarch64':
        cmd = qemu_command_aarch64(image, vars_copy, netdev, mac, memory, smp, queues)
        for d in devices:
            cmd += ['-device', d]
        return cmd + drive_args(drives, nvme_drives)
    # cpu 'host', with or without properties ('host,hv-time,-x2apic'), runs under KVM; 'max'
    # runs QEMU's TCG emulator with every feature it models (RDSEED, for instance, which some
    # hosts lack). TCG is much slower.
    accel = 'kvm' if cpu.split(',')[0] == 'host' else 'tcg'
    # q35 (PCIe, with an MCFG); 'pc' (i440FX: conventional PCI, no MCFG) tests the ports path.
    chip, topology, others = far_core_args(smp, cpu, far_cores) if far_cores else ('', str(smp), [])
    cmd = [qemu_binary('qemu-system-x86_64'), '-machine', machine + ',accel=' + accel + chip,
           '-cpu', cpu, '-smp', topology, *others, '-m', str(memory), '-display', 'none',
           '-serial', 'stdio', '-no-reboot',
           '-drive', 'if=pflash,format=raw,readonly=on,file=' + OVMF_CODE,
           '-drive', 'if=pflash,format=raw,file=' + vars_copy,
           *boot_disk_args(image)]
    if semihosting:  # here, the port whose writes end QEMU
        cmd += ['-device', 'isa-debug-exit,iobase=0xf4,iosize=0x04']
    if netdev:
        cmd += ['-netdev', netdev, '-device', nic_device(mac, queues)]
    else:
        cmd += ['-nic', 'none']
    for d in devices:
        cmd += ['-device', d]
    return cmd + drive_args(drives, nvme_drives)


def qemu_command_aarch64(image, vars_copy, netdev, mac, memory, smp=1, queues=1):
    # QEMU's virt machine under TCG (the host is x86-64), AAVMF firmware. acpi=off: the
    # firmware then publishes the device tree the platform reads; gic-version=2: the
    # platform drives a GICv2 with v2m MSIs. -cpu max has FEAT_RNG (the entropy source).
    # Semihosting carries the exit status (the platform's finish), as isa-debug-exit does
    # on x86: status 33 for success, 35 for failure.
    cmd = [qemu_binary('qemu-system-aarch64'), '-machine', 'virt,acpi=off,gic-version=2',
           '-cpu', 'max', '-smp', str(smp), '-m', str(memory), '-display', 'none',
           '-serial', 'stdio', '-no-reboot', '-semihosting-config', 'enable=on,target=native',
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


def parse_forward(text):
    """'HOST:GUEST' (or 'PORT' for both) as a pair of TCP ports, each 1 to 65535."""
    parts = text.split(':')
    try:
        ports = [int(p, 10) for p in parts]
    except ValueError:
        ports = []
    if len(parts) not in (1, 2) or len(ports) != len(parts) or \
            not all(0 < p < 65536 for p in ports):
        raise argparse.ArgumentTypeError('not HOST:GUEST TCP ports (1 to 65535): %r' % text)
    return ports[0], ports[-1]


def user_netdev(forwards):
    """QEMU's user-mode network (slirp: its own DHCP server, the guest at 10.0.2.15) with id
    n0; each (host, guest) pair of `forwards` forwards TCP port `host` of the host's
    loopback (not its other interfaces) to port `guest` of the guest."""
    spec = 'user,id=n0'
    for host, guest in forwards:
        spec += ',hostfwd=tcp:127.0.0.1:%d-:%d' % (host, guest)
    return spec


def http_answers(port, timeout=2.0):
    """Whether an HTTP server answers GET / on the host's loopback port `port`, with any
    status. A slirp forward accepts the connection before the guest listens and then closes
    it, so a connection alone says nothing: only a status line does."""
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=timeout)
    try:
        c.request('GET', '/')
        c.getresponse().read()
        return True
    except (OSError, http.client.HTTPException):
        return False
    finally:
        c.close()


def die_with_parent():
    """In the child before exec: SIGTERM when the process that started it dies, so a guest
    in its own process group (out of reach of the terminal's Ctrl-C) never outlives a
    killed qemu_run (a ctest timeout, say). prctl(PR_SET_PDEATHSIG = 1)."""
    ctypes.CDLL(None, use_errno=True).prctl(1, signal.SIGTERM, 0, 0, 0)


class Guest:
    """A running QEMU guest whose serial output is collected in the background. With
    `own_group`, QEMU runs in its own process group, so the terminal's Ctrl-C reaches only
    this process, which then stops the guest (serve mode)."""

    def __init__(self, image, netdev=None, mac=None, echo=True, cpu='host', arch='x86_64',
                 smp=1, queues=1, semihosting=True, machine='q35', devices=(), dtb=None,
                 serial=0, drives=(), nvme_drives=(), input_text=None, input_after=None,
                 sd_mib=0, monitor=False, blockdevs=(), own_group=False, no_vga=False,
                 vhdx=False, pause_after=None, pause_seconds=0.0, flash_mib=0, far_cores=None,
                 options=(), blank_mib=0, disk_texts=(), more_netdevs=(), icount=False,
                 memory=256):
        self.pause_after = re.compile(pause_after) if pause_after else None
        self.pause_seconds = pause_seconds
        self.tmp = run_dir.make('qemu')
        sd_card = None
        if sd_mib:
            sd_card = os.path.join(self.tmp, 'sd.img')
            sd_pattern_image(sd_card, sd_mib)
        self.flash = None
        if flash_mib:
            self.flash = os.path.join(self.tmp, 'flash.img')
            nor_flash.write_before(self.flash, flash_mib)
        vars_copy = os.path.join(self.tmp, 'vars.fd')
        if arch not in MCU_ARCHES:
            shutil.copy(vars_template(arch), vars_copy)
        if vhdx:
            img_copy = vhdx_of(image, self.tmp)
        else:
            img_copy = os.path.join(self.tmp, 'esp.img')
            shutil.copy(image, img_copy)
        self.start = time.monotonic()
        cmd = qemu_command(img_copy, vars_copy, netdev, mac, memory, cpu=cpu, arch=arch,
                           smp=smp, queues=queues, semihosting=semihosting, machine=machine,
                           devices=devices, dtb=dtb, serial=serial, drives=drives,
                           nvme_drives=nvme_drives, sd_card=sd_card, flash=self.flash,
                           far_cores=far_cores)
        if icount:
            cmd += ['-icount', 'shift=0']
        for b in blockdevs:
            cmd += ['-blockdev', b]
        for n in more_netdevs:
            cmd += ['-netdev', n]
        for d in options:
            cmd += ['-drive', d.replace('{tmp}', self.tmp)]
        self.blank_disk = os.path.join(self.tmp, 'disk.img')
        if blank_mib:
            blank_image(self.blank_disk, blank_mib, disk_texts)
        if no_vga:
            cmd += ['-vga', 'none']
        if monitor:
            # The console multiplexed with QEMU's monitor: input Ctrl-A c switches between
            # them (the monitor's replies land in the output too).
            cmd = ['mon:stdio' if x == 'stdio' and i and cmd[i - 1] == '-serial' else x
                   for i, x in enumerate(cmd)]
        group = {'process_group': 0, 'preexec_fn': die_with_parent} if own_group else {}
        self.proc = subprocess.Popen(cmd,
                                     stdin=subprocess.PIPE if input_text else subprocess.DEVNULL,
                                     stdout=subprocess.PIPE, stderr=subprocess.STDOUT, **group)
        # '{tmp}' in the input names this run's directory (a screendump's file, say).
        self.input_text = input_text.replace('{tmp}', self.tmp) if input_text else input_text
        self.input_after = input_after
        self.output = ''
        self.lock = threading.Lock()
        self.echo = echo
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()
        if input_text:
            threading.Thread(target=self._type, daemon=True).start()

    def _type(self):
        """Sends input_text to the console once the guest printed input_after."""
        if self.input_after and not self.wait_for(self.input_after, 600):
            return
        try:
            self.proc.stdin.write(self.input_text.encode())
            self.proc.stdin.flush()
        except (BrokenPipeError, ValueError):
            pass

    def _read(self):
        for raw in iter(lambda: self.proc.stdout.readline(), b''):
            line = raw.decode('utf-8', 'replace')
            with self.lock:
                self.output += line
            if self.echo:
                sys.stdout.write('[%6.2f] %s' % (time.monotonic() - self.start, line))
                sys.stdout.flush()
            if self.pause_after and self.pause_after.search(line):
                time.sleep(self.pause_seconds)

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


def serve(g, forwards, probe=http_answers, poll=1.0):
    """Serve mode: no timeout and no expected exit. Prints the URL of the first forward
    once the guest answers HTTP there, then waits until the guest stops (0 when it exits
    with SUCCESS, else 1) or Ctrl-C (0: the caller then stops the guest)."""
    url = 'http://127.0.0.1:%d/' % forwards[0][0] if forwards else None
    print('qemu_run: serving until Ctrl-C' +
          (', forwarding ' + ', '.join('127.0.0.1:%d to guest port %d' % f for f in forwards)
           if forwards else ''), flush=True)
    announced = url is None
    try:
        while True:
            status = g.wait_exit(poll)
            if status is not None:
                g.reader.join(2)
                print('qemu_run: guest exited (status %d)' % status, flush=True)
                return 0 if status == SUCCESS else 1
            if not announced and probe(forwards[0][0]):
                print('qemu_run: ready: %s' % url, flush=True)
                announced = True
    except KeyboardInterrupt:
        print('qemu_run: stopped', flush=True)
        return 0


def read_ppm(path):
    """(width, height, rgb bytes) of a binary PPM (P6, maxval 255), as QEMU's screendump."""
    with open(path, 'rb') as f:
        data = f.read()
    fields, pos = [], 0
    while len(fields) < 4:
        while data[pos:pos + 1].isspace():
            pos += 1
        if data[pos:pos + 1] == b'#':
            pos = data.index(b'\n', pos)
            continue
        end = pos
        while not data[end:end + 1].isspace():
            end += 1
        fields.append(data[pos:end])
        pos = end
    if fields[0] != b'P6' or fields[3] != b'255':
        raise ValueError('not a P6 PPM with maxval 255')
    w, h = int(fields[1]), int(fields[2])
    return w, h, data[pos + 1:pos + 1 + w * h * 3]


def check_pixels(path, pixels):
    """Each 'X,Y,RRGGBB' of pixels is the screendump's colour there."""
    try:
        w, h, rgb = read_ppm(path)
    except (OSError, ValueError, IndexError) as e:
        print('qemu_run: no screendump: %s' % e)
        return False
    print('qemu_run: screendump %dx%d' % (w, h))
    ok = True
    for p in pixels:
        x, y, want = p.split(',')
        x, y = int(x), int(y)
        if not (0 <= x < w and 0 <= y < h):
            print('qemu_run: pixel %d,%d outside the %dx%d screen' % (x, y, w, h))
            ok = False
            continue
        got = rgb[(y * w + x) * 3:(y * w + x) * 3 + 3].hex()
        if got != want.lower():
            print('qemu_run: pixel %d,%d is %s, expected %s' % (x, y, got, want.lower()))
            ok = False
    return ok


def screen_text_module():
    """tools/test-runner/screen_text.py, imported by path (its directory need not be on
    sys.path, as when a test imports this file)."""
    import importlib.util
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'screen_text.py')
    spec = importlib.util.spec_from_file_location('vtr_screen_text', path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def screen_text_matches(serial, ppm):
    """Whether the screendump is the text grid the serial log's `screen:` lines draw."""
    try:
        return screen_text_module().check(serial, ppm, out=lambda s: print('qemu_run: ' + s))
    except (OSError, ValueError, IndexError) as e:
        print('qemu_run: no screendump: %s' % e)
        return False


def save_screen(ppm, args):
    """Keeps the screendump as a PNG where --save-screen or $VTR_SAVE_SCREEN_DIR says."""
    targets = [args.save_screen] if args.save_screen else []
    if os.environ.get('VTR_SAVE_SCREEN_DIR'):
        # The image and its devices: one image shown at two sizes makes two files.
        parts = [os.path.splitext(os.path.basename(args.image))[0]] + list(args.device)
        name = re.sub(r'[^A-Za-z0-9_.=-]+', '_', '_'.join(parts)) + '.png'
        targets.append(os.path.join(os.environ['VTR_SAVE_SCREEN_DIR'], name))
    if not targets or not os.path.exists(ppm):
        return
    st = screen_text_module()
    w, h, rgb = st.read_ppm(ppm)
    for t in targets:
        st.write_png(t, w, h, rgb)
        print('qemu_run: screendump saved as %s' % t)


def arg_parser():
    ap = argparse.ArgumentParser()
    ap.add_argument('--image', required=True)
    ap.add_argument('--expect', action='append', default=[])
    ap.add_argument('--forbid', action='append', default=[],
                    help='a regex (multiline: ^ and $ match at each line) the output must '
                         'not match')
    ap.add_argument('--icount', action='store_true',
                    help='cortex-m and riscv32: the guest\'s clock moves on by 1 ns for each '
                         'instruction (-icount shift=0), so its times are instructions, the '
                         'same in every run')
    ap.add_argument('--at-most', action='append', default=[], metavar='REGEX=N',
                    type=parse_bound,
                    help='the number that the one group of REGEX matches (multiline) is at '
                         'most N; a REGEX that matches nothing fails (repeatable)')
    ap.add_argument('--timeout', type=float, default=60)
    ap.add_argument('--netdev', help='a QEMU -netdev with id n0 (the board NIC or virtio-net)')
    ap.add_argument('--expect-status', type=int, default=SUCCESS)
    ap.add_argument('--cpu', default='host',
                    help="'host' (KVM), with QEMU's properties after a comma ('host,hv-time'), "
                         "or a TCG model such as 'max'")
    ap.add_argument('--arch', default='x86_64',
                    choices=['x86_64', 'aarch64', 'aarch64-kernel', 'cortex-m', 'riscv32'])
    ap.add_argument('--smp', type=int, default=1, help='virtual CPUs')
    ap.add_argument('--memory', type=int, default=256, metavar='MIB',
                    help='x86-64 and aarch64: how much the machine has')
    ap.add_argument('--far-cores', choices=['named', 'unnamed'],
                    help='x86-64 under KVM: core N has the APIC id 257 * N, which an MSI can '
                         'name (extended destination ids) or cannot')
    ap.add_argument('--queues', type=int, default=1,
                    help='virtio-net queue pairs (the --netdev needs queues=N too)')
    ap.add_argument('--halts', action='store_true',
                    help='riscv32 and x86-64, without semihosting or the debug-exit port: the '
                         'guest must print every --expect and then go quiet without exiting '
                         '(a halted hart)')
    ap.add_argument('--machine', default=None,
                    choices=sorted({'q35', 'pc', *KERNEL_MACHINES, *RISCV32_MACHINES}),
                    help="x86-64: q35 (PCIe, MCFG, the default) or pc (i440FX, no MCFG); "
                         "aarch64-kernel and riscv32: the board (raspi3b and virt by default)")
    ap.add_argument('--dtb', help='aarch64-kernel: the device tree to pass (-dtb)')
    ap.add_argument('--serial', type=int, default=0,
                    help='aarch64-kernel: the serial port that is the console (raspi: 1 is '
                         'the mini UART)')
    ap.add_argument('--no-semihosting', action='store_true',
                    help='run without a semihosting host (the guest must end the run itself, '
                         'by reset or power-off)')
    ap.add_argument('--device', action='append', default=[],
                    help='an extra QEMU -device (repeatable)')
    ap.add_argument('--blockdev', action='append', default=[],
                    help='an extra QEMU -blockdev (repeatable), for a --device to name: '
                         'driver=null-co,node-name=d0,size=1M for a usb-storage, say')
    ap.add_argument('--more-netdev', action='append', default=[],
                    help='an extra QEMU -netdev (repeatable), for a --device to name; unlike '
                         '--netdev it brings no card of its own')
    ap.add_argument('--drive', action='append', default=[],
                    help='an extra QEMU -drive (repeatable), for a --device to name; {tmp} in '
                         'it, as in --input, is the run\'s own directory')
    ap.add_argument('--blank-disk', type=int, default=0, metavar='MIB',
                    help='a disk image of MIB MiB of zeros at {tmp}/disk.img, for a --drive')
    ap.add_argument('--disk-text', action='append', default=[], metavar='OFFSET=TEXT',
                    type=parse_disk_text,
                    help='with --blank-disk: the image starts with TEXT at byte OFFSET '
                         '(repeatable)')
    ap.add_argument('--disk-holds', action='append', default=[], metavar='OFFSET=TEXT',
                    type=parse_disk_text,
                    help='with --blank-disk: after the run the image has TEXT at byte OFFSET '
                         '(repeatable)')
    ap.add_argument('--disk-unchanged', action='store_true',
                    help='with --blank-disk: after the run every byte of the image is as '
                         'before (it is read whole)')
    ap.add_argument('--input', help='text typed into the console (backslash escapes: \\n)')
    ap.add_argument('--input-after', help='type --input once the output matches this regex')
    ap.add_argument('--pause-after', metavar='REGEX',
                    help='stop reading the console for --pause-seconds after each line that '
                         'matches: its pipe fills, and the serial port takes nothing more')
    ap.add_argument('--pause-seconds', type=float, default=3.0)
    ap.add_argument('--monitor', action='store_true',
                    help='multiplex the console with the QEMU monitor (-serial mon:stdio): '
                         '--input "\\x01c...\\x01c" types monitor commands')
    ap.add_argument('--sd-pattern', type=int, default=0, metavar='MIB',
                    help='aarch64-kernel: an SD card of MIB MiB (a power of two) with a '
                         'pattern per block (sd_pattern_image) in the board\'s slot; on virt, '
                         'the drive of a --device sd-card,drive=sd0')
    ap.add_argument('--flash-check', type=int, default=0, metavar='MIB',
                    help='riscv32 sifive_u: a NOR flash of MIB MiB (32: the size of its part) '
                         'full of old data, which after the run must hold what nor_flash.py '
                         'says the guest writes')
    ap.add_argument('--screendump-after', metavar='REGEX',
                    help='once the output matches REGEX, save the display through the monitor '
                         '(implies --monitor), then type one byte (g) into the console; the '
                         '--pixel checks read that picture')
    ap.add_argument('--pixel', action='append', default=[], metavar='X,Y,RRGGBB',
                    help='with --screendump-after: the colour the display has at X,Y')
    ap.add_argument('--screen-text', action='store_true',
                    help='with --screendump-after: the whole screendump must be the text grid '
                         'the serial log\'s `screen:` lines draw (screen_text.py)')
    ap.add_argument('--save-screen', metavar='PNG',
                    help='with --screendump-after: keep the screendump as this PNG (also '
                         '$VTR_SAVE_SCREEN_DIR/<image name>.png when that is set)')
    ap.add_argument('--no-vga', action='store_true',
                    help='x86-64: no display device at all (-vga none)')
    ap.add_argument('--vhdx', action='store_true',
                    help='x86-64: boot from a SCSI disk that is the image converted by '
                         'mkvhdx.py, after qemu-img has checked it')
    ap.add_argument('--serve', action='store_true',
                    help='run until the guest stops or Ctrl-C, with no timeout and no expected '
                         'status; prints the first --forward\'s URL once it answers HTTP')
    ap.add_argument('--forward', action='append', default=[], type=parse_forward,
                    metavar='HOST:GUEST',
                    help='user-mode networking (slirp, its DHCP server) with host loopback TCP '
                         'port HOST forwarded to guest port GUEST (repeatable; not with '
                         '--netdev)')
    return ap


def main(argv=None):
    ap = arg_parser()
    args = ap.parse_args(argv)
    if args.forward:
        if args.netdev:
            ap.error('--forward makes its own netdev: not with --netdev')
        args.netdev = user_netdev(args.forward)
    if args.serve and (args.expect or args.forbid or args.halts or args.screendump_after):
        ap.error('--serve checks nothing: not with --expect, --forbid, --halts or '
                 '--screendump-after')
    input_text = args.input.encode().decode('unicode_escape') if args.input else None
    if (args.screen_text or args.save_screen) and not args.screendump_after:
        ap.error('--screen-text and --save-screen read the --screendump-after picture')
    if args.icount and args.arch not in ('cortex-m', 'riscv32'):
        ap.error('--icount is for cortex-m and riscv32')
    if args.memory != ap.get_default('memory') and args.arch not in ('x86_64', 'aarch64'):
        ap.error('--memory is for x86-64 and aarch64 (the boards have what they have)')
    if args.no_vga and args.arch != 'x86_64':
        ap.error('--no-vga is for x86-64 (the other machines have no default display)')
    if args.vhdx and args.arch != 'x86_64':
        ap.error('--vhdx is for x86-64')
    if args.far_cores and (args.arch != 'x86_64' or args.cpu.split(',')[0] != 'host'):
        ap.error('--far-cores is for x86-64 with --cpu host')
    if args.screendump_after:
        if input_text:
            ap.error('--screendump-after types its own input')
        args.monitor = True
        args.input_after = args.screendump_after
        input_text = '\x01cscreendump {tmp}/screen.ppm\n\x01cg'
    default, boards = {'aarch64-kernel': ('raspi3b', KERNEL_MACHINES),
                       'riscv32': ('virt', RISCV32_MACHINES)}.get(args.arch,
                                                                  ('q35', ('q35', 'pc')))
    machine = args.machine or default
    if machine not in boards:
        ap.error('machine %s does not go with --arch %s' % (machine, args.arch))
    if args.flash_check and machine != 'sifive_u':
        ap.error('--flash-check is for --machine sifive_u')
    if (args.disk_text or args.disk_holds or args.disk_unchanged) and not args.blank_disk:
        ap.error('--disk-text, --disk-holds and --disk-unchanged need a --blank-disk image')
    if any(at + len(text) > args.blank_disk << 20 for at, text in args.disk_text):
        ap.error('--disk-text is past the end of the disk')
    g = Guest(args.image, args.netdev, cpu=args.cpu, arch=args.arch, smp=args.smp,
              queues=args.queues, semihosting=not (args.halts or args.no_semihosting),
              machine=machine, devices=args.device, dtb=args.dtb, serial=args.serial,
              input_text=input_text, input_after=args.input_after, sd_mib=args.sd_pattern,
              monitor=args.monitor, blockdevs=args.blockdev, own_group=args.serve,
              no_vga=args.no_vga, vhdx=args.vhdx, memory=args.memory,
              pause_after=args.pause_after, pause_seconds=args.pause_seconds,
              flash_mib=args.flash_check, far_cores=args.far_cores,
              options=args.drive, blank_mib=args.blank_disk,
              disk_texts=args.disk_text, more_netdevs=args.more_netdev, icount=args.icount)
    try:
        if args.serve:
            return serve(g, args.forward)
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
        for f in args.forbid:
            m = re.search(f, g.output, re.MULTILINE)
            if m:
                print('qemu_run: forbidden output: %r matched %r' % (f, m.group(0)[:200]))
                ok = False
        for problem in over_bound(g.output, args.at_most):
            print('qemu_run: ' + problem)
            ok = False
        if args.flash_check and status is not None:
            problem = nor_flash.problem_after(g.flash, args.flash_check)
            if problem:
                print('qemu_run: ' + problem)
                ok = False
        if args.disk_holds and status is not None:
            lacks = disk_lacks(g.blank_disk, args.disk_holds)
            if lacks:
                print('qemu_run: ' + lacks)
                ok = False
        if args.disk_unchanged and disk_changed(g.blank_disk, args.blank_disk, args.disk_text):
            print('qemu_run: the disk was written')
            ok = False
        if args.screendump_after:
            ppm = os.path.join(g.tmp, 'screen.ppm')
            ok = check_pixels(ppm, args.pixel) and ok
            if args.screen_text:
                ok = screen_text_matches(g.output, ppm) and ok
            save_screen(ppm, args)
        return 0 if ok else 1
    finally:
        g.kill()


if __name__ == '__main__':
    sys.exit(main())
