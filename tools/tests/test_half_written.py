"""tools/half_written.py: what a crash left half written is named, and --delete takes the products
of a build away and nothing else; tools/in_use.py: who works in a directory. In a checkout of the
test's own."""
import contextlib
import importlib.util
import io
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1]
_spec = importlib.util.spec_from_file_location('half_written', TOOLS / 'half_written.py')
half_written = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(half_written)
in_use = half_written.in_use

ZEROS = bytes(5000)
ZERO_HEAD = bytes(1000) + b'data'  # as a disk image begins


def elf(wide=True, table=True, length=None):
    """An ELF file with three sections, the first all zeros as it is in each."""
    each, at = (64, 200) if wide else (40, 200)
    head = b'\x7fELF' + bytes([2 if wide else 1, 1]) + bytes(200)
    head = bytearray(head[:200])
    struct.pack_into('<Q' if wide else '<I', head, 40 if wide else 32, at)
    struct.pack_into('<HH', head, 58 if wide else 46, each, 3)
    sections = bytes(each) + (b'\1' * each + bytes(each - 1) + b'\2' if table else bytes(2 * each))
    return (bytes(head) + sections)[:length]


class HalfWritten(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(os.path.realpath(d.name)) / 'checkout'
        self.write('.git', b'gitdir: elsewhere\n')
        self.write('build/p/build.ninja', b'rule\n')
        self.write('build/p/.ninja_log', b'# ninja log v5\n' + b''.join(
            b'1\t2\t3\t%s\tabc\n' % name for name in
            (b'a.stamp', b'logged.txt', b'vtr/disk.img', b'vtr/a.o')))

    def write(self, path, data, mode=0o644, top=None):
        path = (top or self.root) / path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        path.chmod(mode)
        return path

    def files(self):
        return {str(p.relative_to(self.root.parent)): p.is_symlink() or p.read_bytes()
                for p in self.root.parent.rglob('*') if p.is_symlink() or p.is_file()}

    def run_it(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = half_written.main(list(args), str(self.root))
        return status, out.getvalue()

    def broken(self):
        """What a crash leaves of a build, each with why."""
        return {str(self.write('build/p/' + name, data, mode).relative_to(self.root)): why
                for name, data, mode, why in (
                    ('vtr/a.o', b'', 0o644, 'is empty'),
                    ('vtr/b.o', ZEROS, 0o644, 'begins with zeros'),
                    ('vtr/c.o', ZERO_HEAD, 0o644, 'begins with zeros'),
                    ('vtr/lib.a', b'', 0o644, 'is empty'),
                    ('vtr/a.o.d', ZEROS, 0o644, 'begins with zeros'),
                    ('vtr/libx.so.1.2', ZEROS, 0o644, 'begins with zeros'),
                    ('vtr/x.exe', b'', 0o644, 'is empty'),
                    ('vtr/desk', ZEROS, 0o755, 'begins with zeros'),
                    ('vtr/cut', elf(length=300), 0o755, 'has no end'),
                    ('vtr/cut32.o', elf(wide=False, length=300), 0o644, 'has no end'),
                    ('vtr/zero_end', elf(table=False), 0o755, 'has no end'),
                    ('logged.txt', ZEROS, 0o644, 'begins with zeros'))}

    def whole(self):
        """What is as it should be, or not a build's, and has zeros all the same."""
        self.write('src/a.o', ZEROS)  # a source, whatever its name
        self.write('libraries/x/program', b'', 0o755)
        for name, data, mode in (
                ('p/a.stamp', b'', 0o644), ('p/other.txt', b'', 0o644),
                ('p/not_logged.txt', ZEROS, 0o644), ('p/vtr/disk.img', ZERO_HEAD, 0o644),
                ('p/vtr/ok.o', elf(), 0o644), ('p/vtr/ok32.o', elf(wide=False), 0o644),
                ('p/vtr/run.sh', b'#!/bin/sh\n', 0o755), ('p/vtr/no_table', elf()[:40] +
                                                          bytes(100), 0o755),
                ('p/x_fuzz.corpus/a.o', ZEROS, 0o644), ('p/x_corpus/in/b', ZEROS, 0o755),
                ('logs/empty.log', b'', 0o644)):
            self.write('build/' + name, data, mode)
        # Links out of build/, to a file and to a directory, both with what a crash leaves.
        (self.root / 'build/p/link.o').symlink_to(self.root / 'src/a.o')
        (self.root / 'build/p/out').symlink_to(self.root / 'src')
        (self.root / 'build/p/up').symlink_to(self.root)

    def test_it_names_what_is_half_written_and_changes_nothing(self):
        self.whole()
        self.assertEqual(self.run_it(), (0, '%s/build: 0 of 7 files are half written\n'
                                                    % self.root))
        broken, before = self.broken(), self.files()
        status, out = self.run_it()
        lines = out.splitlines()
        self.assertEqual(sorted(line.rsplit(' (', 1)[0] for line in lines[:-2]),
                         sorted('%s %s' % item for item in broken.items()))
        self.assertEqual((status, lines[-2]), (1, '%s/build: 12 of 19 files are half written'
                                               % self.root))
        self.assertEqual(self.files(), before)

    def test_delete_takes_the_products_and_nothing_else(self):
        self.whole()
        before = self.files()
        self.broken()
        outside = self.write('build/scratch/mine.o', ZEROS)
        status, out = self.run_it('--delete')
        self.assertIn('\ndeleted 12; 1 are outside a folder that ninja builds in: delete them '
                      'yourself\n', out)
        self.assertEqual(status, 1)
        self.assertTrue(outside.exists())
        outside.unlink()
        self.assertEqual(self.files(), before)
        self.assertEqual(self.run_it('--delete')[0], 0)

    def test_a_folder_of_ninja_may_lie_deeper_and_may_have_lost_its_files(self):
        self.write('build/standalone/x/CMakeCache.txt', b'')
        deep = self.write('build/standalone/x/vtr/a.o', ZEROS)
        beside = self.write('build/standalone/y/a.o', ZEROS)
        status, out = self.run_it('--delete')
        self.assertEqual((status, deep.exists(), beside.exists()), (1, False, True))
        self.assertIn('its configuration lost a file, so configure it again: '
                      'build/standalone/x\n', out)

    def test_a_build_that_is_a_link_is_not_touched(self):
        elsewhere = self.root.parent / 'elsewhere'
        (self.root / 'build').rename(elsewhere)
        victim = self.write('p/a.o', b'', top=elsewhere)
        (self.root / 'build').symlink_to(elsewhere)
        status, out = self.run_it('--delete')
        self.assertEqual((status, victim.exists()), (2, True))
        self.assertIn('is a link, which is not followed', out)

    def test_nothing_is_deleted_while_a_process_works_in_the_build(self):
        broken = self.root / next(iter(self.broken()))
        with subprocess.Popen(['sleep', '60'], cwd=self.root / 'build/p') as p:
            try:
                status, out = self.run_it('--delete')
                self.assertEqual((status, broken.exists()), (2, True))
                self.assertIn('(%d): works in it' % p.pid, out)
                self.assertEqual(self.run_it()[0], 1)  # to look is no harm
            finally:
                p.kill()
        self.assertEqual(self.run_it('--delete')[0], 0)
        self.assertFalse(broken.exists())

    def test_a_file_made_again_meanwhile_stays(self):
        path = self.write('build/p/vtr/a.o', ZEROS)
        found, _ = half_written.look(str(self.root / 'build'))
        self.assertEqual([f[0] for f in found], [str(path)])
        path.write_bytes(elf())
        half_written.delete(found)
        self.assertTrue(path.exists())

    def test_a_directory_that_is_no_checkout_is_refused(self):
        victim = self.write('build/p/a.o', b'', top=self.root.parent / 'home')
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
            self.run_it('--delete', str(self.root.parent / 'home'))
        self.assertTrue(victim.exists())


class InUse(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.dir = Path(os.path.realpath(d.name)) / 'a'
        self.dir.mkdir()

    def why(self, command, programs_only=False, **kwargs):
        with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              **kwargs) as p:
            try:
                p.stdout.read(1)  # it runs
                return [u.split(': ')[1] for u in in_use.users(str(self.dir), programs_only)
                        if '(%d)' % p.pid in u]
            finally:
                p.kill()

    def test_who_uses_a_directory(self):
        waits = [sys.executable, '-c', 'print(1, flush=True); input()']
        beside = self.dir.parent / 'ab'
        beside.mkdir()
        self.assertEqual(self.why(waits), [])
        self.assertEqual(self.why(waits, cwd=beside), [])
        self.assertEqual(self.why([*waits, str(beside)]), [])
        self.assertEqual(self.why(waits, cwd=self.dir), ['works in it'])
        self.assertEqual(self.why(waits, True, cwd=self.dir), ['works in it'])
        self.assertEqual(self.why([*waits, str(self.dir / 'x')]), ['names it in its command'])
        self.assertEqual(self.why([*waits, str(self.dir / 'x')], True), [])
        with open(self.dir / 'log', 'w', encoding='utf-8') as log:
            self.assertEqual(self.why(waits, stderr=log), ['has a file of it open'])
        program = shutil.copy('/usr/bin/cat', self.dir / 'program')
        with subprocess.Popen([program], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as p:
            p.stdin.write(b'x')
            p.stdin.flush()
            p.stdout.read(1)
            self.assertIn('program (%d): is a program of it' % p.pid,
                          in_use.users(str(self.dir), True))
            p.kill()


if __name__ == '__main__':
    unittest.main()
