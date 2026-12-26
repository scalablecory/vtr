"""The virtual machine of the Windows experiment (decision 0254): QEMU with KVM, firmware with
Secure Boot, a TPM of swtpm, a sound card that plays into a WAV file. No window, no network.

The disk with its snapshots is one file, `disk.qcow2`, in a folder that may be on a drive of the
PC. All else is in `Machine.home`, which needs a file system with sockets and locks:

    vars.fd  tpm/  stick.img     the firmware's settings, the TPM's state, a USB stick
    snapshots/NAME/              the first two at a snapshot
    runs/NN-JOB/                 what each start left: sound, console, files, pictures

A snapshot is taken and restored while the machine is off.
"""
import contextlib
import fcntl
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import time

TOOLS = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TOOLS / 'screenshots'), str(TOOLS / 'test-runner')]
import png  # noqa: E402
from qemu_run import qemu_binary  # noqa: E402

FIRMWARE = Path('/usr/share/OVMF/OVMF_CODE_4M.ms.fd')
# With Microsoft's keys, so that Secure Boot is on, and with none, so that it is off.
VARS_SECURE = Path('/usr/share/OVMF/OVMF_VARS_4M.ms.fd')
VARS_OPEN = Path('/usr/share/OVMF/OVMF_VARS_4M.fd')

GIB = 1 << 30
DISK_BYTES = 64 * GIB
# (most that the files take, least that must stay free) where the disk is, and where the rest is.
# The rest may be in WSL's own disk file, which grows and does not shrink.
DISK_ROOM = 80 * GIB, 60 * GIB
HOME_ROOM = 10 * GIB, 45 * GIB
PC_DRIVE = Path('/mnt/c')  # which holds WSL's disk file
MEMORY_MIB = 8192
CORES = 6
USB_STICK = 'usb-storage,bus=usb.0,removable=on'
USB_CARD = 'usb-audio,bus=usb.0,audiodev=sound,id=card'  # it can be taken out while it runs
# The second leaves the volume to Windows. QEMU records two channels at most, so what the last one
# plays is no sound in the recording.
SOUND = {
    'card': ('intel-hda', 'hda-output,audiodev=sound'),
    'card without volume': ('intel-hda', 'hda-output,audiodev=sound,mixer=off'),
    'card with microphone': ('intel-hda', 'hda-duplex,audiodev=sound'),
    'two cards': ('intel-hda', 'hda-output,audiodev=sound', 'usb-audio,bus=usb.0,audiodev=sound'),
    'two alike': ('intel-hda', 'hda-output,audiodev=sound', 'hda-output,audiodev=sound'),
    'usb': (USB_CARD,),
    'usb with 8 channels': ('usb-audio,bus=usb.0,audiodev=sound,multi=on',),
}
CHECK_S = 5  # between two looks at the space and at the machine


class Stopped(Exception):
    """The machine must not go on, or did not do what it was started for. Says why."""


def used_bytes(folder):
    """What the files below `folder` take on the disk: a hole in a sparse file takes nothing."""
    total = 0
    for base, _, names in os.walk(folder):
        for name in names:
            with contextlib.suppress(FileNotFoundError):  # a file may go while we look
                total += os.lstat(os.path.join(base, name)).st_blocks * 512
    return total


def refuse_without_room(what, used, free, room):
    most, least = room
    if used > most:
        raise Stopped(f'{what} takes {used / GIB:.1f} GiB, more than {most // GIB}')
    if free < least:
        raise Stopped(f'{what}: {free / GIB:.1f} GiB are free there, less than {least // GIB}')


class Qmp:
    """QEMU's control socket: one question at a time."""

    def __init__(self, path, within=20):
        end = time.monotonic() + within
        while True:
            self._socket = socket.socket(socket.AF_UNIX)
            try:
                self._socket.connect(str(path))
                break
            except OSError:
                self._socket.close()
                if time.monotonic() > end:
                    raise Stopped('QEMU does not answer on its control socket') from None
                time.sleep(0.1)
        self._socket.settimeout(within)
        self._lines = self._socket.makefile('rb')
        json.loads(self._lines.readline())  # its greeting
        self.ask('qmp_capabilities')

    def ask(self, command, **arguments):
        question = {'execute': command, 'arguments': arguments}
        self._socket.sendall(json.dumps(question).encode() + b'\n')
        for line in self._lines:
            answer = json.loads(line)
            if 'return' in answer:
                return answer['return']
            if 'error' in answer:
                raise Stopped(f'{command}: {answer["error"]["desc"]}')
        raise Stopped(f'{command}: QEMU has gone')

    def close(self):
        self._lines.close()
        self._socket.close()


class Machine:
    def __init__(self, home, images):
        self.home = Path(home)
        self.disk = Path(images) / 'disk.qcow2'
        self.vars = self.home / 'vars.fd'
        self.tpm = self.home / 'tpm'
        self.stick = self.home / 'stick.img'
        self.snapshots = self.home / 'snapshots'
        self.runs = self.home / 'runs'

    @contextlib.contextmanager
    def alone(self):
        """One user of the machine at a time."""
        self.home.mkdir(parents=True, exist_ok=True)
        with open(self.home / 'lock', 'w') as lock:
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                raise Stopped('another run uses this machine') from None
            yield

    def check_room(self):
        images = self.disk.parent
        refuse_without_room('the disk', used_bytes(images), shutil.disk_usage(images).free,
                            DISK_ROOM)
        refuse_without_room('the rest', used_bytes(self.home), shutil.disk_usage(PC_DRIVE).free,
                            HOME_ROOM)

    def make(self):
        """A new machine with an empty disk. An old one is not overwritten."""
        if self.disk.exists():
            raise Stopped(f'there is a machine already, {self.disk}: `delete` it first')
        self.check_room()
        self._run([qemu_binary('qemu-img'), 'create', '-q', '-f', 'qcow2', self.disk,
                   str(DISK_BYTES)])
        self.secure_boot(True)
        shutil.rmtree(self.tpm, ignore_errors=True)
        self.tpm.mkdir()
        self._run(['swtpm_setup', '--tpm2', '--tpmstate', self.tpm, '--pcr-banks', 'sha256'])

    def secure_boot(self, on):
        """Gives the firmware new settings. The entry for Windows goes with the old ones: the
        firmware then starts the disk's fallback, EFI/BOOT/BOOTX64.EFI."""
        shutil.copyfile(VARS_SECURE if on else VARS_OPEN, self.vars)

    def _run(self, command):
        done = subprocess.run([str(part) for part in command], capture_output=True, text=True)
        if done.returncode != 0:
            raise Stopped(f'{Path(command[0]).name}: {(done.stderr or done.stdout).strip()}')
        return done.stdout

    def snapshot(self, name):
        kept = self.snapshots / name
        if kept.exists():
            raise Stopped(f'there is a snapshot {name}')
        self._run([qemu_binary('qemu-img'), 'snapshot', '-c', name, self.disk])
        part = self.snapshots / (name + '.part')
        shutil.rmtree(part, ignore_errors=True)
        part.mkdir(parents=True)
        shutil.copyfile(self.vars, part / 'vars.fd')
        shutil.copytree(self.tpm, part / 'tpm')
        part.rename(kept)

    def restore(self, name):
        kept = self.snapshots / name
        if not kept.is_dir():
            raise Stopped(f'there is no snapshot {name}')
        self._run([qemu_binary('qemu-img'), 'snapshot', '-a', name, self.disk])
        shutil.copyfile(kept / 'vars.fd', self.vars)
        shutil.rmtree(self.tpm)
        shutil.copytree(kept / 'tpm', self.tpm)

    def delete(self):
        """Removes the machine with all of its snapshots and recordings, and nothing beside it."""
        self.disk.unlink(missing_ok=True)
        for file in (self.vars, self.stick, *self.home.glob('*.sock')):
            file.unlink(missing_ok=True)
        for folder in (self.tpm, self.snapshots, self.runs):
            shutil.rmtree(folder, ignore_errors=True)

    def command(self, run, iso=None, more=(), stick_as=USB_STICK, sound_as='card'):
        """QEMU's command line for one start whose files go to the folder `run`."""
        sound = SOUND[sound_as]
        line = [
            qemu_binary('qemu-system-x86_64'), '-name', 'vtr-winvm', '-nodefaults',
            '-no-user-config',
            # The firmware keeps its settings in memory that only its own mode (SMM) may write.
            '-machine', 'q35,smm=on,vmport=off,hpet=off,accel=kvm',
            '-global', 'driver=cfi.pflash01,property=secure,value=on',
            # Without nested virtualization Windows starts no hypervisor of its own in here.
            '-cpu', 'host,svm=off,hv-relaxed=on,hv-vapic=on,hv-time=on,hv-spinlocks=0x1fff',
            '-smp', f'{CORES},sockets=1,cores={CORES}', '-m', str(MEMORY_MIB),
            '-rtc', 'base=localtime',
            '-drive', f'if=pflash,unit=0,format=raw,readonly=on,file={FIRMWARE}',
            '-drive', f'if=pflash,unit=1,format=raw,file={self.vars}',
            '-chardev', f'socket,id=tpm,path={self.home / "tpm.sock"}',
            '-tpmdev', 'emulator,id=tpm0,chardev=tpm', '-device', 'tpm-crb,tpmdev=tpm0',
            # A drive of the PC, as WSL shows it, cannot be written past the cache.
            '-drive', 'if=none,id=disk,format=qcow2,cache=writeback,aio=threads,discard=unmap,'
                      f'detect-zeroes=unmap,file={self.disk}',
            '-device', 'nvme,serial=vtr,drive=disk,bootindex=1',
            '-device', 'qemu-xhci,id=usb',
            '-drive', f'if=none,id=stick,format=raw,file={self.stick}',
            '-device', f'{stick_as},drive=stick',
            '-device', 'usb-tablet,bus=usb.0', '-device', 'usb-kbd,bus=usb.0',
            '-audiodev', f'wav,id=sound,path={run / "sound.wav"},out.frequency=48000,'
                         'out.channels=2,out.format=s16',
            *(part for device in sound for part in ('-device', device)),
            '-device', 'VGA', '-display', 'none', '-nic', 'none',
            '-chardev', f'file,id=com1,path={run / "console.txt"}',
            '-device', 'isa-serial,chardev=com1',
            '-qmp', f'unix:{self.home / "qmp.sock"},server=on,wait=off',
        ]
        if iso is not None:
            line += ['-drive', f'if=none,id=dvd,media=cdrom,readonly=on,format=raw,file={iso}',
                     '-device', 'ide-cd,bus=ide.1,drive=dvd,bootindex=2']
        return [str(part) for part in line] + [str(part) for part in more]

    @contextlib.contextmanager
    def started(self, run, **how):
        """The machine at work: yields a `Running`. It ends with the block, whatever happens."""
        self.check_room()
        run.mkdir(parents=True, exist_ok=True)
        for name in ('tpm.sock', 'qmp.sock'):
            (self.home / name).unlink(missing_ok=True)
        with open(run / 'swtpm.txt', 'w') as tpm_log, open(run / 'qemu.txt', 'w') as qemu_log:
            tpm = subprocess.Popen(
                ['swtpm', 'socket', '--tpm2', '--tpmstate', f'dir={self.tpm}',
                 '--ctrl', f'type=unixio,path={self.home / "tpm.sock"}', '--terminate',
                 '--log', f'file={run / "tpm.txt"},level=5'],
                stdout=tpm_log, stderr=subprocess.STDOUT)
            qemu = None
            try:
                wait_for(lambda: (self.home / 'tpm.sock').exists() or tpm.poll() is not None, 10)
                if tpm.poll() is not None:
                    raise Stopped(f'swtpm ended at once: {run / "swtpm.txt"}')
                qemu = subprocess.Popen(self.command(run, **how),
                                        stdin=subprocess.DEVNULL, stdout=qemu_log,
                                        stderr=subprocess.STDOUT)
                running = Running(self, qemu, run)
                try:
                    yield running
                finally:
                    running.end()
            finally:
                for process in (qemu, tpm):  # neither outlives us
                    if process is not None and process.poll() is None:
                        process.terminate()
                        with contextlib.suppress(subprocess.TimeoutExpired):
                            process.wait(10)
                        if process.poll() is None:
                            process.kill()
                            process.wait()


def wait_for(done, within, every=0.1):
    end = time.monotonic() + within
    while not done():
        if time.monotonic() > end:
            return False
        time.sleep(every)
    return True


class Running:
    def __init__(self, machine, qemu, run):
        self._machine, self._qemu, self.run = machine, qemu, run
        try:
            self.qmp = Qmp(machine.home / 'qmp.sock')
        except Stopped as why:
            qemu.kill()
            qemu.wait()
            said = (run / 'qemu.txt').read_text(errors='replace').strip()
            raise Stopped(f'{why}: {said[-500:]}') from None

    def on(self):
        return self._qemu.poll() is None

    def key(self, name):
        """Presses a key by QEMU's name of it, or several at once: 'meta_l+up'."""
        self.qmp.ask('send-key', keys=[{'type': 'qcode', 'data': one} for one in name.split('+')])

    def take_card_out(self):
        self.qmp.ask('device_del', id='card')

    def put_card_in(self):
        kind, *settings = USB_CARD.split(',')
        self.qmp.ask('device_add', driver=kind, **dict(one.split('=') for one in settings))

    def picture(self, name):
        """The screen as a PNG file of the run's folder."""
        path = self.run / f'{name}.png'
        plain = path.with_suffix('.ppm')  # our QEMU is built without PNG
        self.qmp.ask('screendump', filename=str(plain))
        png.write_png(path, *png.read_ppm(plain))
        plain.unlink()
        return path

    def console(self):
        with contextlib.suppress(FileNotFoundError):
            return (self.run / 'console.txt').read_text(errors='replace')
        return ''

    def until_off(self, within, look=lambda: None):
        """Waits until the guest has switched the machine off. `look` is called now and then."""
        end = time.monotonic() + within
        while self.on():
            if time.monotonic() > end:
                with contextlib.suppress(Stopped, OSError):
                    self.picture('too-late')
                raise Stopped(f'not done after {within} s: {self.run}')
            self._machine.check_room()
            look()
            wait_for(lambda: not self.on(), CHECK_S)

    def end(self):
        """Presses the power button, and pulls the plug if nothing comes of it."""
        if self.on():
            with contextlib.suppress(Stopped, OSError, ValueError):
                self.qmp.ask('system_powerdown')
                wait_for(lambda: not self.on(), 60)
        self.unplug()
        self.qmp.close()

    def unplug(self):
        """Off at once. QEMU still completes the WAV file."""
        if self.on():
            with contextlib.suppress(Stopped, OSError, ValueError):
                self.qmp.ask('quit')
            wait_for(lambda: not self.on(), 10)
