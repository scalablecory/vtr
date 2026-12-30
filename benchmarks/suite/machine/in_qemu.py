"""The databases' machine in QEMU, for trials of its disk and of the way into it without Windows.

Its network is QEMU's own for this user: this computer reaches the ports that are named, by
127.0.0.1, and nobody else does. The disk is not written; what a start changes goes with it.
"""
import os
import shutil
import signal
import subprocess
import sys
import tempfile

import control
import make_disk

sys.path[:0] = [os.path.dirname(make_disk.HERE)]
import database  # noqa: E402

START = 90  # seconds until it says its address
SPARE = 16  # GiB of the blank disk, as the runner on Windows makes it


class Machine:
    """`ports` are more of the machine's that this computer is to reach, and ports[N] says where:
    at the `same` ones, or at others."""

    def __init__(self, folder, ports=(), cores=2, memory=2048, spare=True, same=False):
        self.folder = tempfile.mkdtemp(prefix='databases-machine-', dir=folder)
        self.key = os.path.join(os.path.abspath(folder), 'key')
        self.log = os.path.join(self.folder, 'console.txt')
        self.way = None
        own = self.disk('own.qcow2', '-b', os.path.join(os.path.abspath(folder), 'databases.raw'),
                        '-F', 'raw')
        words = [*make_disk.machine_of_qemu(self.folder, cores, memory),
                 '-drive', 'if=virtio,format=qcow2,file=' + own]
        if spare:
            words += ['-drive', 'if=virtio,format=qcow2,file=' +
                      self.disk('spare.qcow2', size='%dG' % SPARE)]
        self.ports = {22: database.free_port(),
                      **{there: there if same else database.free_port() for there in ports}}
        words += ['-nic', 'user,model=virtio-net-pci' + ''.join(
            ',hostfwd=tcp:127.0.0.1:%d-:%d' % (here, there) for there, here in self.ports.items())]
        with open(self.log, 'wb') as out:
            self.process = subprocess.Popen(words, stdin=subprocess.DEVNULL, stdout=out, stderr=out,
                                            preexec_fn=database.ends_with_us(signal.SIGKILL))

    def disk(self, name, *words, size=None):
        name = os.path.join(self.folder, name)
        make_disk.run('qemu-img', 'create', '-q', '-f', 'qcow2', *words, name,
                      *([size] if size else []))
        return name

    def console_file(self):
        return os.path.abspath(self.log)

    def console(self):
        with open(self.log, encoding='utf-8', errors='replace') as f:
            return f.read()

    def control(self):
        """Once the machine has said its address and its key."""
        said = control.wait_for(self.console, START, lambda: self.process.poll() is not None)
        self.way = control.Control(self.key, said['key'], [
            '-o', 'HostName=127.0.0.1', '-p', str(self.ports[22])])
        return self.way

    def __enter__(self):
        return self

    def __exit__(self, *_):
        if self.way:
            self.way.close()
        self.process.kill()
        self.process.wait()
        shutil.rmtree(self.folder, ignore_errors=True)
