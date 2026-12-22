"""tools/kernel_vm.py without QEMU: the kernel choice, the module closure from a fixture
modules tree, the initramfs (unpacked again from its cpio bytes), the guest command, the
QEMU line and the exit status read back from the status port's text."""
import gzip
import importlib.util
import io
import lzma
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import types
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
s = importlib.util.spec_from_file_location('vtr_kernel_vm', TOOLS / 'kernel_vm.py')
kvm = importlib.util.module_from_spec(s)
s.loader.exec_module(kvm)


def unpack_cpio(data):
    """(name, mode, body, (rdevmajor, rdevminor)) per member, the trailer excluded; checks
    the magic and the four-byte alignment the kernel requires."""
    out, at = [], 0
    while True:
        assert at % 4 == 0
        assert data[at:at + 6] == b'070701', data[at:at + 6]
        f = [int(data[at + 6 + 8 * i:at + 14 + 8 * i], 16) for i in range(13)]
        mode, size, rdev, namesize = f[1], f[6], (f[9], f[10]), f[11]
        name_at = at + 110
        name = data[name_at:name_at + namesize]
        assert name.endswith(b'\0')
        body_at = name_at + namesize + (-(name_at + namesize) % 4)
        body = data[body_at:body_at + size]
        at = body_at + size + (-(body_at + size) % 4)
        if name == b'TRAILER!!!\0':
            assert at == len(data)
            return out
        out.append((name[:-1].decode(), mode, body, rdev))


def write(path, data=b''):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)


class Kernel(unittest.TestCase):
    def test_version_from_the_name_and_through_a_symlink(self):
        self.assertEqual(kvm.kernel_version('/boot/vmlinuz-6.14.0-37-generic'),
                         '6.14.0-37-generic')
        with tempfile.TemporaryDirectory() as d:
            write(os.path.join(d, 'vmlinuz-7.0.0-44-generic'))
            os.symlink('vmlinuz-7.0.0-44-generic', os.path.join(d, 'vmlinuz'))
            self.assertEqual(kvm.kernel_version(os.path.join(d, 'vmlinuz')),
                             '7.0.0-44-generic')

    def test_a_name_without_a_release_is_refused(self):
        for bad in ('/boot/bzImage', '/boot/vmlinuz-'):
            with self.assertRaises(SystemExit):
                kvm.kernel_version(bad)

    def test_ci_kernel_is_the_newest_6_14_by_version(self):
        with tempfile.TemporaryDirectory() as d:
            for n in ('vmlinuz-6.14.0-9-generic', 'vmlinuz-6.14.0-37-generic',
                      'vmlinuz-6.14.0-100-generic', 'vmlinuz-6.140.0-1-generic',
                      'vmlinuz-7.0.0-44-generic', 'vmlinuz-6.8.0-200-generic',
                      'initrd.img-6.14.0-200-generic'):
                write(os.path.join(d, n))
            self.assertEqual(kvm.ci_kernel(d), os.path.join(d, 'vmlinuz-6.14.0-100-generic'))

    def test_no_ci_kernel_is_an_error(self):
        with tempfile.TemporaryDirectory() as d:
            write(os.path.join(d, 'vmlinuz-7.0.0-44-generic'))
            with self.assertRaises(SystemExit):
                kvm.ci_kernel(d)


DEP = """kernel/fs/netfs/netfs.ko.zst:
kernel/fs/9p/9p.ko.zst: kernel/net/9p/9pnet.ko.zst kernel/fs/netfs/netfs.ko.zst
kernel/net/9p/9pnet.ko.zst: kernel/fs/netfs/netfs.ko.zst
kernel/net/9p/9pnet_virtio.ko.zst: kernel/net/9p/9pnet.ko.zst kernel/fs/netfs/netfs.ko.zst
kernel/fs/overlayfs/overlay.ko.xz:
kernel/fs/nfs/nfs.ko.zst: kernel/fs/netfs/netfs.ko.zst
"""


class Modules(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp()
        write(os.path.join(self.d, 'modules.dep'), DEP.encode())

    def tearDown(self):
        shutil.rmtree(self.d)

    def names(self, paths):
        return [os.path.relpath(p, self.d) for p in paths]

    def test_dependencies_come_first_once_each(self):
        self.assertEqual(self.names(kvm.module_files(self.d)), [
            'kernel/fs/netfs/netfs.ko.zst', 'kernel/net/9p/9pnet.ko.zst',
            'kernel/fs/9p/9p.ko.zst', 'kernel/net/9p/9pnet_virtio.ko.zst',
            'kernel/fs/overlayfs/overlay.ko.xz'])

    def test_built_in_modules_are_left_out(self):
        write(os.path.join(self.d, 'modules.builtin'),
              b'kernel/fs/netfs/netfs.ko\nkernel/fs/overlayfs/overlay.ko\n')
        self.assertEqual(self.names(kvm.module_files(self.d)), [
            'kernel/net/9p/9pnet.ko.zst', 'kernel/fs/9p/9p.ko.zst',
            'kernel/net/9p/9pnet_virtio.ko.zst'])

    def test_a_missing_module_is_an_error(self):
        with self.assertRaises(SystemExit):
            kvm.module_files(self.d, ('9p', 'virtiofs'))

    def test_decompression_by_extension(self):
        body = b'\x7fELF module' * 50
        cases = {'m.ko': body, 'm.ko.gz': gzip.compress(body), 'm.ko.xz': lzma.compress(body)}
        if shutil.which('zstd'):
            cases['m.ko.zst'] = subprocess.run(['zstd', '-q', '-c'], input=body,
                                               capture_output=True, check=True).stdout
        for name, data in cases.items():
            write(os.path.join(self.d, name), data)
            self.assertEqual(kvm.decompress(os.path.join(self.d, name)), body, name)


class Initramfs(unittest.TestCase):
    def test_members_modes_and_contents(self):
        image = kvm.initramfs(b'INIT', [('netfs', b'N' * 5), ('9pnet', b'P' * 6)], b'S\0')
        members = unpack_cpio(gzip.decompress(image))
        self.assertEqual([(n, oct(m)) for n, m, _, _ in members], [
            ('dev', '0o40755'), ('dev/console', '0o20600'), ('mods', '0o40755'),
            ('init', '0o100755'), ('spec', '0o100644'), ('mods/00-netfs.ko', '0o100644'),
            ('mods/01-9pnet.ko', '0o100644')])
        by_name = {n: (body, rdev) for n, _, body, rdev in members}
        self.assertEqual(by_name['dev/console'], (b'', (5, 1)))
        self.assertEqual(by_name['init'][0], b'INIT')
        self.assertEqual(by_name['spec'][0], b'S\0')
        self.assertEqual(by_name['mods/00-netfs.ko'][0], b'N' * 5)
        self.assertEqual(by_name['mods/01-9pnet.ko'][0], b'P' * 6)

    def test_module_names_sort_in_load_order_past_ten(self):
        image = kvm.initramfs(b'', [('m%d' % i, b'') for i in range(12)], b'')
        mods = [n for n, _, _, _ in unpack_cpio(gzip.decompress(image))
                if n.startswith('mods/')]
        self.assertEqual(sorted(mods), mods)
        self.assertEqual(mods[-1], 'mods/11-m11.ko')

    def test_spec_words(self):
        self.assertEqual(kvm.spec('/w', [('A', '1'), ('B', 'x y')], ['ls', '-l']),
                         b'/w\0A=1\0B=x y\0\0ls\0-l\0')
        with self.assertRaises(SystemExit):
            kvm.spec('/w', [], ['a\0b'])


class Guest(unittest.TestCase):
    # The fields of a pwd.struct_passwd guest_command reads.
    USER = types.SimpleNamespace(pw_name='dev', pw_uid=1000, pw_gid=1001, pw_dir='/home/dev')

    def test_a_user_runs_through_setpriv_with_its_home(self):
        argv, env = kvm.guest_command(['t', '--x'], self.USER)
        self.assertEqual(argv, ['setpriv', '--reuid=1000', '--regid=1001', '--init-groups',
                                '--', 't', '--x'])
        self.assertIn(('HOME', '/home/dev'), env)
        self.assertIn(('USER', 'dev'), env)
        self.assertIn('PATH', dict(env))

    def test_root_runs_the_command_as_it_is(self):
        argv, env = kvm.guest_command(['t'], None)
        self.assertEqual(argv, ['t'])
        self.assertIn(('HOME', '/root'), env)

    def test_qemu_line(self):
        cmd = kvm.qemu_command('/q', '/boot/vmlinuz-6.14', '/i.gz', '/st', 2, 512)
        joined = ' '.join(cmd)
        self.assertEqual(cmd[0], '/q')
        self.assertIn('accel=kvm', joined)
        self.assertIn('-kernel /boot/vmlinuz-6.14 -initrd /i.gz', joined)
        self.assertIn('-smp 2 -m 512', joined)
        self.assertIn('local,path=/,mount_tag=host,security_model=none,readonly=on', joined)
        self.assertIn('-serial file:/st', joined)
        self.assertIn('console=ttyS0', joined)

    def test_arguments(self):
        a = kvm.parse_args(['--ci-kernel', '--cpus', '2', '--', 't', '--cpus', '9'])
        self.assertEqual((a.ci_kernel, a.cpus, a.command), (True, 2, ['t', '--cpus', '9']))
        for bad in (['--ci-kernel'], ['--', 't'], ['--kernel', 'k', '--ci-kernel', '--', 't']):
            with mock.patch('sys.stderr', io.StringIO()), self.assertRaises(SystemExit):
                kvm.parse_args(bad)


class Status(unittest.TestCase):
    def test_the_reported_status_is_the_exit_status(self):
        self.assertEqual(kvm.exit_status(b'kernel_vm status 0\r\n', False), 0)
        self.assertEqual(kvm.exit_status(b'noise\nkernel_vm status 137\r\n', False), 137)

    def test_no_report_and_a_timeout(self):
        self.assertEqual(kvm.exit_status(b'', False), kvm.INIT_FAILED)
        self.assertEqual(kvm.exit_status(b'kernel_vm status 0\n', True), kvm.TIMED_OUT)

    def test_console_drops_kernel_lines_and_carriage_returns(self):
        self.assertIsNone(kvm.console_line(b'[    1.234567] virtio: up\r\n'))
        self.assertEqual(kvm.console_line(b'[doctest] ok\r\n'), '[doctest] ok\n')

    def test_boot_reads_the_status_port_through_a_stand_in_qemu(self):
        """boot() with a shell script for QEMU: it prints the console, writes the status
        file and exits; the exit status is the file's, not QEMU's."""
        with tempfile.TemporaryDirectory() as d:
            st = os.path.join(d, 'status')
            for text, want in (('kernel_vm status 3', 3), ('', kvm.INIT_FAILED)):
                open(st, 'wb').close()
                script = ("printf '[    0.1] k\\r\\nhello\\r\\n'; printf '%s\\n' > %s; exit 0"
                          % (text, st))
                out = io.StringIO()
                with mock.patch('sys.stderr', io.StringIO()):
                    self.assertEqual(kvm.boot(['sh', '-c', script], st, 30, out), want)
                self.assertEqual(out.getvalue(), 'hello\n')

    def test_boot_stops_a_machine_past_its_timeout(self):
        with tempfile.TemporaryDirectory() as d:
            st = os.path.join(d, 'status')
            open(st, 'wb').close()
            with mock.patch('sys.stderr', io.StringIO()):
                self.assertEqual(kvm.boot(['sleep', '30'], st, 0.2, io.StringIO()),
                                 kvm.TIMED_OUT)


if __name__ == '__main__':
    unittest.main()
