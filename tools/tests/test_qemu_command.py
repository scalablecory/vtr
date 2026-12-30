"""qemu_run's QEMU command line for an x86-64 image: which accelerator a CPU model gets, and
the disk the image is on."""
import contextlib
import io
from pathlib import Path
import re
import shutil
import sys
import tempfile
import threading
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools' / 'test-runner'))
import nor_flash  # noqa: E402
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


class FarCores(unittest.TestCase):
    def command(self, **options):
        with mock.patch.object(qemu_run, 'qemu_binary', lambda name: name):
            return ' '.join(qemu_run.qemu_command('a.img', 'vars.fd', **options))

    def test_cores_are_numbered_from_0_without_it(self):
        cmd = self.command(smp=4)
        self.assertIn('-smp 4 ', cmd)
        self.assertNotIn('irqchip', cmd)

    def test_each_core_has_a_socket_of_its_own(self):
        cmd = self.command(smp=3, cpu='host,hv-time', far_cores='named')
        self.assertIn('-machine q35,accel=kvm,kernel-irqchip=split ', cmd)
        self.assertIn('-smp 1,sockets=3,cores=129,threads=1,maxcpus=387 ', cmd)
        self.assertEqual(re.findall(r'host-x86_64-cpu,socket-id=(\d),core-id=(\d),', cmd),
                         [('1', '1'), ('2', '2')])

    def test_the_kernels_io_apic_leaves_them_unnamed(self):
        self.assertIn('kernel-irqchip=on ', self.command(smp=2, far_cores='unnamed'))

    def test_it_is_refused_without_kvm(self):
        for args in (['--arch', 'aarch64'], ['--cpu', 'max']):
            said = io.StringIO()
            with contextlib.redirect_stderr(said), self.assertRaises(SystemExit):
                qemu_run.main(['--image', 'x', '--far-cores', 'named', *args])
            self.assertIn('--far-cores is for x86-64 with --cpu host', said.getvalue())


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


class SdCard(unittest.TestCase):
    def command(self, machine, devices=()):
        with mock.patch.object(qemu_run, 'qemu_binary', lambda name: name):
            return ' '.join(qemu_run.qemu_command('a.elf', None, arch='aarch64-kernel',
                                                  machine=machine, devices=devices,
                                                  sd_card='sd.img'))

    def test_a_board_with_a_slot_gets_the_card_there(self):
        self.assertIn('-drive if=sd,format=raw,file=sd.img', self.command('raspi3b'))

    def test_virt_has_no_slot_and_gets_a_drive_for_a_device(self):
        cmd = self.command('virt', ['sdhci-pci', 'sd-card,drive=sd0'])
        self.assertIn('-drive if=none,id=sd0,format=raw,file=sd.img', cmd)
        self.assertNotIn('if=sd', cmd)


class Riscv32Boards(unittest.TestCase):
    def command(self, **options):
        with mock.patch.object(qemu_run, 'qemu_binary', lambda name: name):
            return ' '.join(qemu_run.qemu_command('a.elf', None, arch='riscv32', **options))

    def test_virt_is_the_default_and_has_one_hart(self):
        cmd = self.command()
        self.assertIn('-machine virt ', cmd)
        self.assertIn('-smp 1 ', cmd)
        self.assertNotIn('-drive', cmd)

    def test_sifive_u_has_a_hart_beside_its_management_core_and_the_flash(self):
        cmd = self.command(machine='sifive_u', flash='flash.img')
        self.assertIn('-machine sifive_u ', cmd)
        self.assertIn('-smp 2 ', cmd)
        self.assertIn('-drive if=mtd,format=raw,file=flash.img ', cmd)
        self.assertIn('-smp 3 ', self.command(machine='sifive_u', smp=3))

    def refused(self, *args):
        said = io.StringIO()
        with contextlib.redirect_stderr(said), self.assertRaises(SystemExit):
            qemu_run.main(['--image', 'x', *args])
        return said.getvalue()

    def test_a_board_of_another_architecture_is_refused(self):
        for arch, machine in (('riscv32', 'q35'), ('riscv32', 'raspi3b'), ('x86_64', 'sifive_u'),
                              ('aarch64-kernel', 'sifive_u'), ('cortex-m', 'virt')):
            self.assertIn('machine %s does not go with --arch %s' % (machine, arch),
                          self.refused('--arch', arch, '--machine', machine))

    def test_only_sifive_u_takes_a_flash(self):
        self.assertIn('--flash-check is for --machine sifive_u',
                      self.refused('--arch', 'riscv32', '--flash-check', '32'))


class CountedInstructions(unittest.TestCase):
    """--icount, and --at-most's bound on a number of the output."""
    SAID = 'clock 163\nensemble 1843\nensemble 7\nclock of clocks -3\n'

    def run_with(self, *args, status=qemu_run.SUCCESS):
        """main()'s status and output for a guest that printed SAID."""
        def start(guest, *_, icount, **__):
            guest.reader, guest.output = mock.Mock(), self.SAID
            self.icount = icount
        said = io.StringIO()
        with mock.patch.multiple(qemu_run.Guest, __init__=start, kill=lambda guest: None,
                                 wait_exit=lambda guest, _: status), \
                contextlib.redirect_stdout(said):
            code = qemu_run.main(['--image', 'x', '--arch', 'cortex-m', *args])
        return code, said.getvalue()

    def test_a_number_at_its_bound_passes_and_one_above_fails(self):
        self.assertEqual(self.run_with('--at-most', '^clock ([0-9]+)=163'), (0, ''))
        self.assertEqual(self.run_with('--at-most', '^clock ([0-9]+)=162'),
                         (1, "qemu_run: 163 is over 162: '^clock ([0-9]+)'\n"))

    def test_every_number_that_matches_is_compared(self):
        self.assertEqual(self.run_with('--at-most', '^ensemble (.*)=1842')[0], 1)
        self.assertEqual(self.run_with('--at-most', '^ensemble (.*)=1843')[0], 0)
        self.assertEqual(self.run_with('--at-most', '^[ce].* ([0-9]+)$=163')[0], 1)

    def test_a_bound_that_finds_no_number_fails(self):
        self.assertEqual(self.run_with('--at-most', '^gone (.*)=9'),
                         (1, "qemu_run: no number matches '^gone (.*)'\n"))
        self.assertEqual(self.run_with('--at-most', '^clock of clocks (.*)=9')[0], 1)

    def test_a_bound_is_a_regex_of_one_group_and_a_number(self):
        for text in ('clock=5', '(a)(b)=5', '(a)=', '(a)=x', '5', '(a=5'):
            said = io.StringIO()
            with contextlib.redirect_stderr(said), self.assertRaises(SystemExit):
                qemu_run.main(['--image', 'x', '--at-most', text])
            self.assertIn('is not REGEX=N with one group', said.getvalue())
        self.assertEqual(qemu_run.parse_bound('a=(b)=12'), ('a=(b)', 12))

    def test_the_option_reaches_the_guest_and_its_command(self):
        for given in (True, False):
            self.run_with(*['--icount'] * given)
            self.assertEqual(self.icount, given)
            with mock.patch.object(qemu_run.subprocess, 'Popen') as popen, \
                    mock.patch.object(qemu_run, 'qemu_binary', lambda name: name), \
                    mock.patch.object(qemu_run.shutil, 'copy'), \
                    mock.patch.object(qemu_run.threading, 'Thread'):
                guest = qemu_run.Guest('x', 'cortex-m', icount=given)
            self.addCleanup(shutil.rmtree, guest.tmp, True)
            self.assertEqual('-icount shift=0' in ' '.join(popen.call_args.args[0]), given)

    def test_only_the_microcontrollers_count(self):
        said = io.StringIO()
        with contextlib.redirect_stderr(said), self.assertRaises(SystemExit):
            qemu_run.main(['--image', 'x', '--arch', 'aarch64', '--icount'])
        self.assertIn('--icount is for cortex-m and riscv32', said.getvalue())


class Memory(unittest.TestCase):
    def memory_of(self, *args):
        """What QEMU's -m says when main() is called with `args`."""
        ran = []

        def started(cmd, **_):
            ran.append(cmd)
            return mock.Mock()
        with mock.patch.object(qemu_run.subprocess, 'Popen', started), \
                mock.patch.object(qemu_run, 'qemu_binary', lambda name: name), \
                mock.patch.object(qemu_run.shutil, 'copy'), \
                mock.patch.object(qemu_run.threading, 'Thread'), \
                mock.patch.multiple(qemu_run.Guest, wait_exit=lambda *_: qemu_run.SUCCESS,
                                    kill=lambda guest: shutil.rmtree(guest.tmp, True)):
            self.assertEqual(qemu_run.main(['--image', 'x', *args]), 0)
        return ran[0][ran[0].index('-m') + 1]

    def test_a_machine_has_what_is_asked_for(self):
        self.assertEqual(self.memory_of(), '256')
        self.assertEqual(self.memory_of('--memory', '3500'), '3500')
        self.assertEqual(self.memory_of('--memory', '512', '--arch', 'aarch64'), '512')

    def test_a_board_has_a_fixed_amount(self):
        said = io.StringIO()
        with contextlib.redirect_stderr(said), self.assertRaises(SystemExit):
            qemu_run.main(['--image', 'x', '--arch', 'riscv32', '--memory', '512'])
        self.assertIn('--memory is for x86-64 and aarch64', said.getvalue())


class FlashCheck(unittest.TestCase):
    """The run fails unless the guest left in the flash what it was to write."""
    MIB = 32

    def run_with(self, change):
        """main()'s status and output for a guest that made `change` to the flash's bytes."""
        def start(guest, *_, flash_mib, **__):
            guest.tmp = self.enterContext(tempfile.TemporaryDirectory())
            guest.flash = str(Path(guest.tmp) / 'flash.img')
            nor_flash.write_before(guest.flash, flash_mib)
            guest.reader, guest.output = mock.Mock(), ''
        done = []

        def finish(guest, _):
            flash = bytearray(Path(guest.flash).read_bytes())
            change(flash)
            Path(guest.flash).write_bytes(flash)
            done.append(guest)
            return qemu_run.SUCCESS
        said = io.StringIO()
        with mock.patch.multiple(qemu_run.Guest, __init__=start, wait_exit=finish,
                                 kill=lambda guest: None), contextlib.redirect_stdout(said):
            status = qemu_run.main(['--image', 'x', '--arch', 'riscv32', '--machine', 'sifive_u',
                                    '--flash-check', str(self.MIB)])
        self.assertEqual(len(done), 1)
        return status, said.getvalue()

    @staticmethod
    def as_the_guest(flash):
        for at in (0x10000, 0x1235000):
            flash[at:at + 4096] = b'\xff' * 4096
            for i in range(600):
                flash[at + 0x80 + i] = (i * 7 + (at >> 12)) % 256

    def test_what_the_guest_writes_passes(self):
        self.assertEqual(self.run_with(self.as_the_guest), (0, ''))

    def test_an_untouched_flash_and_one_wrong_byte_fail(self):
        self.assertEqual(self.run_with(lambda flash: None),
                         (1, 'qemu_run: the flash at 0x10000 is 5a, not ff\n'))

        def and_past_a_sector(flash):
            self.as_the_guest(flash)
            flash[0x1236000] = 0xff
        self.assertEqual(self.run_with(and_past_a_sector),
                         (1, 'qemu_run: the flash at 0x1236000 is ff, not 5a\n'))

    def test_a_flash_of_another_size_fails(self):
        def and_longer(flash):
            self.as_the_guest(flash)
            flash.append(0)
        status, said = self.run_with(and_longer)
        self.assertEqual(status, 1)
        self.assertIn('33554433 bytes, not 33554432', said)


class BlankDisk(unittest.TestCase):
    def started_with(self, **options):
        """A Guest whose QEMU is not started, and the command it would run."""
        ran = []
        with mock.patch.object(qemu_run, 'qemu_binary', lambda name: name), \
                mock.patch.object(qemu_run.subprocess, 'Popen',
                                  lambda cmd, **_: ran.append(cmd) or mock.Mock()), \
                mock.patch.object(qemu_run.shutil, 'copy'), \
                mock.patch.object(qemu_run.threading, 'Thread'):
            guest = qemu_run.Guest('a.elf', arch='riscv32', machine='virt', **options)
        self.addCleanup(qemu_run.shutil.rmtree, guest.tmp)
        return guest, ran[0]

    def test_a_drive_names_the_disk_in_the_runs_directory(self):
        guest, cmd = self.started_with(options=['if=none,id=d0,file={tmp}/disk.img'],
                                       blank_mib=3 << 20)
        self.assertEqual(cmd[-2:], ['-drive', 'if=none,id=d0,file=%s/disk.img' % guest.tmp])
        about = Path(guest.blank_disk).stat()
        self.assertEqual(about.st_size, 3 << 40)
        self.assertLess(about.st_blocks, 100)

    def test_more_networks_come_without_a_card(self):
        _, cmd = self.started_with(more_netdevs=['user,id=n1', 'user,id=n2'])
        self.assertEqual(cmd[-4:], ['-netdev', 'user,id=n1', '-netdev', 'user,id=n2'])
        self.assertNotIn('virtio-net', ' '.join(cmd))

    def test_without_the_options_there_is_no_disk(self):
        guest, cmd = self.started_with()
        self.assertNotIn('-drive', cmd)
        self.assertFalse(Path(guest.blank_disk).exists())

    def test_the_disk_starts_with_the_texts_given(self):
        guest, _ = self.started_with(blank_mib=1, disk_texts=[(0, b'one'), (5000, b'two')])
        held = Path(guest.blank_disk).read_bytes()
        self.assertTrue(held == b'one' + bytes(4997) + b'two' + bytes((1 << 20) - 5003))

    def run_with(self, *texts, writes=b'left', more=()):
        """main()'s status and output for a guest that wrote `writes` at byte 1000."""
        def start(guest, *_, blank_mib, disk_texts, **__):
            guest.blank_disk = str(Path(self.enterContext(tempfile.TemporaryDirectory())) / 'd')
            qemu_run.blank_image(guest.blank_disk, blank_mib, disk_texts)
            guest.reader, guest.output = mock.Mock(), ''

        def finish(guest, _):
            with open(guest.blank_disk, 'r+b') as disk:
                disk.seek(1000)
                disk.write(writes)
            return qemu_run.SUCCESS
        said = io.StringIO()
        with mock.patch.multiple(qemu_run.Guest, __init__=start, wait_exit=finish,
                                 kill=lambda guest: None), contextlib.redirect_stdout(said):
            status = qemu_run.main(['--image', 'x', '--blank-disk', '1', *more,
                                    *(arg for text in texts for arg in ('--disk-holds', text))])
        return status, said.getvalue()

    def test_a_text_the_guest_wrote_passes_and_any_that_is_not_there_fails(self):
        self.assertEqual(self.run_with('1000=left', '1002=ft'), (0, ''))
        self.assertEqual(self.run_with('1000=left', '1001=left'),
                         (1, "qemu_run: the disk holds b'eft\\x00' at 1001, not b'left'\n"))

    def test_a_disk_that_must_stay_as_it_was_fails_on_any_byte_written(self):
        more = ['--disk-text', '1000=as it was', '--disk-unchanged']
        self.assertEqual(self.run_with(writes=b'as it was', more=more), (0, ''))
        self.assertEqual(self.run_with(writes=b'as it Was', more=more),
                         (1, 'qemu_run: the disk was written\n'))

    def test_a_text_needs_an_offset_and_a_disk(self):
        for args, why in ((['--disk-holds', '0=a'], 'need a --blank-disk image'),
                          (['--disk-text', '0=a'], 'need a --blank-disk image'),
                          (['--disk-unchanged'], 'need a --blank-disk image'),
                          (['--blank-disk', '1', '--disk-text', '1048575=ab'], 'past the end'),
                          (['--blank-disk', '1', '--disk-holds', 'a'], 'is not OFFSET=TEXT'),
                          (['--blank-disk', '1', '--disk-holds', '1='], 'is not OFFSET=TEXT'),
                          (['--blank-disk', '1', '--disk-holds=-1=a'], 'is not OFFSET=TEXT')):
            said = io.StringIO()
            with contextlib.redirect_stderr(said), self.assertRaises(SystemExit):
                qemu_run.main(['--image', 'x', *args])
            self.assertIn(why, said.getvalue())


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
