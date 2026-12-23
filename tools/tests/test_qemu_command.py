"""qemu_run's QEMU command line for an x86-64 image: which accelerator a CPU model gets, and
the disk the image is on."""
import contextlib
import io
from pathlib import Path
import re
import sys
import threading
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools' / 'test-runner'))
import qemu_run  # noqa: E402


def machine_and_cpu(cpu):
    with mock.patch.object(qemu_run, 'qemu_binary', lambda name: name):
        cmd = qemu_run.qemu_command('image.img', 'vars.fd', cpu=cpu)
    return cmd[cmd.index('-machine') + 1], cmd[cmd.index('-cpu') + 1]


class Accelerator(unittest.TestCase):
    def test_the_host_cpu_runs_under_kvm(self):
        self.assertEqual(machine_and_cpu('host'), ('q35,accel=kvm', 'host'))

    def test_the_host_cpu_with_properties_runs_under_kvm_and_keeps_them(self):
        cpu = 'host,hv-time,-x2apic'
        self.assertEqual(machine_and_cpu(cpu), ('q35,accel=kvm', cpu))

    def test_another_model_is_emulated(self):
        self.assertEqual(machine_and_cpu('max'), ('q35,accel=tcg', 'max'))
        self.assertEqual(machine_and_cpu('max,-rdseed'), ('q35,accel=tcg', 'max,-rdseed'))


class BootDisk(unittest.TestCase):
    def command(self, image):
        with mock.patch.object(qemu_run, 'qemu_binary', lambda name: name):
            return ' '.join(qemu_run.qemu_command(image, 'vars.fd'))

    def test_an_esp_is_a_raw_virtio_disk(self):
        cmd = self.command('esp.img')
        self.assertIn('format=raw,file=esp.img,if=none,id=esp -device virtio-blk-pci,drive=esp',
                      cmd)
        self.assertNotIn('scsi', cmd)

    def test_a_vhdx_is_a_scsi_disk(self):
        cmd = self.command('disk.vhdx')
        self.assertIn('format=vhdx,file=disk.vhdx,if=none,id=esp -device virtio-scsi-pci '
                      '-device scsi-hd,drive=esp,bootindex=0', cmd)
        self.assertNotIn('virtio-blk', cmd)

    def test_the_debug_exit_port_can_be_left_out(self):
        with mock.patch.object(qemu_run, 'qemu_binary', lambda name: name):
            without = qemu_run.qemu_command('esp.img', 'vars.fd', semihosting=False)
        port = 'isa-debug-exit,iobase=0xf4,iosize=0x04'
        self.assertIn('-device ' + port, self.command('esp.img'))
        self.assertNotIn(port, without)

    def converted(self, failing):
        """vhdx_of with commands that fail when they name `failing`; the commands run."""
        ran = []

        def run(cmd, **_):
            ran.append(cmd)
            return mock.Mock(returncode=int(failing in cmd), stdout='', stderr='why not')
        with mock.patch.object(qemu_run, 'qemu_binary', lambda name: name), \
                mock.patch.object(qemu_run.subprocess, 'run', run):
            return qemu_run.vhdx_of('esp.img', '/tmp/x'), ran

    def test_a_converted_image_is_checked_before_it_is_used(self):
        path, ran = self.converted('nothing')
        self.assertEqual(path, '/tmp/x/disk.vhdx')
        self.assertEqual([cmd[1] for cmd in ran[1:]], ['check', 'compare'])
        for failing in ('esp.img', 'check', 'compare'):
            with self.assertRaisesRegex(SystemExit, 'failed: why not'):
                self.converted(failing)

    def test_only_an_x86_guest_takes_a_vhdx(self):
        said = io.StringIO()
        with contextlib.redirect_stderr(said), self.assertRaises(SystemExit):
            qemu_run.main(['--image', 'x', '--arch', 'aarch64', '--vhdx'])
        self.assertIn('--vhdx is for x86-64', said.getvalue())


class ConsoleReader(unittest.TestCase):
    def test_a_pause_comes_after_each_line_that_matches_and_no_other(self):
        guest = qemu_run.Guest.__new__(qemu_run.Guest)
        guest.proc = mock.Mock(stdout=io.BytesIO(b'one\nstop here\ntwo\nstop here\n'))
        guest.lock, guest.output, guest.echo = threading.Lock(), '', False
        guest.pause_after, guest.pause_seconds = re.compile('stop'), 2.5
        had = []
        with mock.patch.object(qemu_run.time, 'sleep',
                               lambda seconds: had.append((seconds, guest.output))):
            guest._read()
        self.assertEqual(had, [(2.5, 'one\nstop here\n'),
                               (2.5, 'one\nstop here\ntwo\nstop here\n')])


if __name__ == '__main__':
    unittest.main()
