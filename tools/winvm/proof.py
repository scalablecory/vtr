"""What can be shown of the machine before there is a Windows for it (`winvm.py prove`).

The kernel of WSL stands in for Windows. It is not signed with Microsoft's keys for firmware, so
it also shows that Secure Boot refuses what it should. It has no driver for the sound card, so
that is played from outside, through QEMU's test socket, while the machine stands in its
firmware. The proof has a machine of its own and deletes it at the end.
"""
import base64
import contextlib
import gzip
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import time

import machine
import sound
import stick

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from kernel_vm import cpio_newc  # noqa: E402

KERNEL = Path('/mnt/c/Program Files/WSL/tools/kernel')
SIGNED = Path('/mnt/c/Windows/Boot/EFI/bootmgfw.efi')  # by Microsoft: Windows' own loader
APPLETS = 'sh cat mount mkdir echo dd od poweroff head ls sleep'.split()
INIT = """#!/bin/sh
mount -t proc none /proc; mount -t sysfs none /sys; mount -t devtmpfs none /dev
mount -t efivarfs none /sys/firmware/efi/efivars
echo "tpm: $(cat /sys/class/tpm/tpm0/tpm_version_major)"
echo "secure: $(od -An -tu1 /sys/firmware/efi/efivars/SecureBoot-*)" # its last byte says it
echo "network: $(ls /sys/class/net)"
echo "disk: $(head -c 16 /dev/nvme0n1)"
mkdir /stick; mount -t vfat /dev/vda /stick
if [ -f /stick/write.txt ]; then
  dd if=/stick/write.txt of=/dev/nvme0n1 conv=fsync
fi
cat /stick/question.txt /stick/question.txt > /stick/out/answer.txt
mount -o remount,ro /stick
poweroff -f
"""
STICK_AS = 'virtio-blk-pci'  # the kernel of WSL has no driver for the USB of the machine
TONE_HZ, TONE_DB = 1000, -12.0


def _initramfs():
    """The base system's busybox with the libraries that it needs, and INIT."""
    busybox = Path(shutil.which('busybox')).resolve()
    linked = subprocess.run(['ldd', busybox], capture_output=True, text=True, check=True).stdout
    entries = [(name, 0o040755, b'') for name in
               ('bin', 'dev', 'proc', 'sys', 'lib', 'lib64', 'lib/x86_64-linux-gnu')]
    entries += [('init', 0o100755, INIT.encode()), ('bin/busybox', 0o100755, busybox.read_bytes())]
    entries += [(f'bin/{name}', 0o120777, b'busybox') for name in APPLETS]
    for library in re.findall(r'/lib\S+', linked):
        entries.append((library.lstrip('/'), 0o100755, Path(library).resolve().read_bytes()))
    return gzip.compress(cpio_newc(entries), compresslevel=1)


class _Sockets:
    """The stand-in for a sound driver: reads and writes the guest's memory from outside."""

    def __init__(self, path):
        self._socket = socket.socket(socket.AF_UNIX)
        self._socket.connect(str(path))
        self._socket.settimeout(20)
        self._lines = self._socket.makefile('rb')

    def ask(self, text):
        self._socket.sendall(text.encode() + b'\n')
        answer = self._lines.readline().split()
        if not answer or answer[0] != b'OK':
            raise machine.Stopped(f'{text[:40]}: {answer}')
        return int(answer[1], 16) if len(answer) > 1 else 0

    def close(self):
        self._lines.close()
        self._socket.close()


def _play(running, tests, seconds):
    """Programs the HDA controller and its codec as a driver would (Intel's HD Audio
    Specification 1.0a, chapters 3 and 7), and plays TONE_HZ."""
    card = next(device for bus in running.qmp.ask('query-pci') for device in bus['devices']
                if device['class_info'].get('class') == 0x0403)
    base = card['regions'][0]['address']
    # Bus mastering and memory access on; the firmware has no driver that would have done it.
    tests.ask(f'outl 0xcf8 {0x80000000 | card["slot"] << 11 | card["function"] << 8 | 4:#x}')
    tests.ask('outw 0xcfc 0x6')

    def put(size, register, value):
        tests.ask(f'write{size} {base + register:#x} {value:#x}')

    def verb(node, value):
        put('w', 0x68, 2)
        put('l', 0x60, node << 20 | value)
        put('w', 0x68, 1)
        if not machine.wait_for(lambda: tests.ask(f'readw {base + 0x68:#x}') & 3 == 2, 2):
            raise machine.Stopped('the sound card does not answer')
        return tests.ask(f'readl {base + 0x64:#x}')

    put('l', 0x08, 1)  # out of reset
    time.sleep(0.1)
    if verb(0, 0xF0000) == 0:
        raise machine.Stopped('the sound card has no codec')
    dac, pin, stream, form = 2, 3, 1, 0x11  # 48 kHz, 16 bits, 2 channels
    verb(dac, 0x70600 | stream << 4)
    verb(dac, 0x20000 | form)
    verb(dac, 0x3B000 | verb(dac, 0xF0012) & 0x7F)  # unmuted, at the step that is 0 dB
    verb(pin, 0x70740)
    path = running.run / 'tone.wav'
    sound.tone(path, TONE_HZ, TONE_DB, 1.0)
    samples = path.read_bytes()[44:]
    ring, table = 6 << 30, (6 << 30) - 4096  # memory that the firmware does not use
    for at in range(0, len(samples), 30000):
        part = samples[at:at + 30000]
        tests.ask(f'b64write {ring + at:#x} {len(part):#x} {base64.b64encode(part).decode()}')
    half = len(samples) // 2
    for index in (0, 1):
        tests.ask(f'writeq {table + 16 * index:#x} {ring + half * index:#x}')
        tests.ask(f'writeq {table + 16 * index + 8:#x} {half:#x}')
    out = 0x80 + 0x20 * (tests.ask(f'readw {base:#x}') >> 8 & 15)  # behind the inputs
    put('l', out + 0x08, len(samples))
    put('w', out + 0x0C, 1)
    put('w', out + 0x12, form)
    put('l', out + 0x18, table & 0xFFFFFFFF)
    put('l', out + 0x1C, table >> 32)
    put('l', out, stream << 20 | 2)
    time.sleep(seconds)
    put('l', out, 0)


def prove(home, images, say=print):
    """Says each thing as it is shown. Returns those that were not."""
    failed = []

    def shown(what, true, detail=''):
        say(f'{"shown " if true else "FAILED"}  {what}' + (f'  ({detail})' if detail else ''))
        if not true:
            failed.append(what)

    for need in (KERNEL, SIGNED, machine.FIRMWARE, machine.VARS_SECURE, machine.VARS_OPEN):
        if not need.exists():
            raise machine.Stopped(f'the proof needs {need}')
    home, images = Path(home) / 'proof', Path(images) / 'proof'
    images.mkdir(parents=True, exist_ok=True)
    vm = machine.Machine(home, images)
    with vm.alone():
        vm.delete()  # what a failed proof left to look at
        vm.make()
        _prove_secure_boot(vm, shown)
        _prove_sound(vm, shown)
        _prove_other_devices(vm, shown)
        _prove_guest(vm, shown)
    if not failed:
        shutil.rmtree(home)
        vm.disk.unlink()
        images.rmdir()
    return failed


def _files(vm, **files):
    folder = vm.home / 'files'
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir()
    for name, data in files.items():
        (folder / f'{name}.txt').write_bytes(data)
    return folder


def _prove_secure_boot(vm, shown):
    for name, program, on in (('unsigned', KERNEL, True), ('signed', SIGNED, True),
                              ('unsigned-open', KERNEL, False)):
        folder = _files(vm)
        (folder / 'EFI/BOOT').mkdir(parents=True)
        shutil.copyfile(program, folder / 'EFI/BOOT/BOOTX64.EFI')
        stick.make(vm.stick, folder)
        vm.secure_boot(on)
        first = machine.USB_STICK + ',bootindex=0'
        with vm.started(vm.runs / name, stick_as=first) as running:
            said = re.compile(r'BdsDxe: (starting|failed to load) (Boot\w+) "UEFI QEMU QEMU USB'
                              r'[^\r\n]*?(Access Denied)?[\r\n]')
            machine.wait_for(lambda: said.search(running.console()), 40)
            time.sleep(2)
            running.picture('screen')
            found = said.search(running.console())
            running.unplug()
        if name == 'unsigned':
            shown('Secure Boot refuses a program that is not signed',
                  bool(found) and found[3] == 'Access Denied')
        else:
            shown('and starts one that Microsoft signed' if on
                  else 'the refused one starts when Secure Boot is off',
                  bool(found) and found[1] == 'starting')
    vm.secure_boot(True)
    log = (vm.runs / 'signed/tpm.txt').read_text(errors='replace')
    # 0x182 is TPM2_PCR_Extend, after the command's tag and length.
    count = len(re.findall(r'SWTPM_IO_Read: length \d+\n 80 02 00 00 \w\w \w\w 00 00 01 82', log))
    shown('the firmware measures its start into the TPM', count > 0, f'{count} measurements')


def _prove_sound(vm, shown):
    stick.make(vm.stick, _files(vm))
    path = vm.home / 'qtest.sock'
    path.unlink(missing_ok=True)
    more = ['-qtest', f'unix:{path},server=on,wait=off', '-qtest-log', 'none']
    with vm.started(vm.runs / 'sound', more=more) as running:
        machine.wait_for(lambda: 'No bootable' in running.console(), 40)
        tests = _Sockets(path)
        with contextlib.closing(tests):
            _play(running, tests, 3)
        running.unplug()
    found = sound.levels(vm.runs / 'sound/sound.wav', [TONE_HZ])[TONE_HZ]
    shown('the sound card plays into the WAV file, at the level that it was given',
          len(found) == 2 and all(one and abs(one['db'] - TONE_DB) < 0.1 for one in found),
          str(found))


def _prove_other_devices(vm, shown):
    """The two other sound cards and a disc: only that QEMU takes them, since no driver plays."""
    disc = vm.home / 'disc.iso'
    disc.write_bytes(bytes(1 << 20))
    for name in machine.SOUND:
        with vm.started(vm.runs / 'devices', sound_as=name, iso=disc) as running:
            on = running.on()
            running.unplug()
        shown(f'the machine starts with a disc and the sound of: {name}', on)
    disc.unlink()


def _prove_guest(vm, shown):
    vm.secure_boot(False)
    system = vm.home / 'initramfs.gz'
    system.write_bytes(_initramfs())
    more = ['-kernel', KERNEL, '-initrd', system, '-append', 'console=ttyS0 quiet panic=-1']

    def start(name, **files):
        stick.make(vm.stick, _files(vm, **files))
        with vm.started(vm.runs / name, more=more, stick_as=STICK_AS) as running:
            running.until_off(90)
        said = dict(re.findall(r'^(tpm|secure|network|disk): *(.*?)\s*$', running.console(), re.M))
        shutil.rmtree(vm.home / 'got', ignore_errors=True)
        stick.results(vm.stick, vm.home / 'got')
        return said, (vm.home / 'got/answer.txt').read_bytes()

    said, answer = start('guest-1', question=b'in and out', write=b'first contents..')
    shown('a system starts in it, and switches it off', True)
    shown('it sees a TPM 2.0', said.get('tpm') == '2')
    shown('it sees Secure Boot off when that is asked for', said.get('secure', '1')[-1] == '0')
    shown('it has no network', said.get('network') == 'lo')
    shown('files get in, and results out', answer == b'in and out' * 2)
    vm.snapshot('proof')
    said, _ = start('guest-2', question=b'', write=b'second contents.')
    kept = said.get('disk')
    vm.restore('proof')
    said, _ = start('guest-3', question=b'')
    shown('a snapshot is restored', kept == said.get('disk') == 'first contents..')
    vm.restore('proof')
    said, _ = start('guest-4', question=b'', write=b'second contents.')
    said, _ = start('guest-5', question=b'')
    shown('and without it the disk keeps what was written', said.get('disk') == 'second contents.')
