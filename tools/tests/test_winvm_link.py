"""`winvm.py link` (tools/winvm/for_machine.py), on the build tree of linked_tree.py, whose compiler
writes what it was told: a program for the test machine alone, and a build that keeps its guard
against listening beyond loopback. That each program of the real build has the guard is the ctest
test windows_programs_guarded. Mutations: winvm_mutations.json."""
import contextlib
import importlib.util
import io
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'tools/tests'), str(ROOT / 'tools/winvm')]
import answer  # noqa: E402
import check  # noqa: E402
import for_machine  # noqa: E402
import linked_tree  # noqa: E402
import winvm  # noqa: E402

_SPEC = importlib.util.spec_from_file_location(
    'guarded_programs', ROOT / 'tests/windows/guarded_programs.py')
guarded = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(guarded)
GUARD = 'iocp_loopback_only.cpp.obj'


@unittest.skipUnless(shutil.which('ninja'), 'no ninja')
class Link(unittest.TestCase):
    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.root = Path(os.path.realpath(there.name))
        self.build = linked_tree.make(self.root / 'tree', 'windows-clang')
        self.home = self.root / 'home'
        self.made = self.home / 'programs/lamp.test-machine-only.exe'
        self.built = []
        for one in (patch.object(winvm, 'BUILT', self.build),
                    patch.object(check, 'build', side_effect=lambda preset, targets:
                                 self.built.append((preset, targets)) or True)):
            one.start()
            self.addCleanup(one.stop)

    def link(self, target='lamp', home=None):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = winvm.main(['--home', str(home or self.home), 'link', target])
        return status, out.getvalue(), err.getvalue()

    def files(self):
        return {p: p.read_bytes() for p in self.root.rglob('*')
                if p.is_file() and self.home not in p.parents and p.name != '.ninja_log'}

    def test_the_guard_of_the_machine_stands_where_the_other_stood(self):
        status, out, err = self.link()
        self.assertEqual((status, err), (0, ''))
        self.assertIn(str(self.made), out)
        self.assertEqual(self.built, [('windows-clang', ['lamp'])])
        words = linked_tree.built(self.made)[1]
        self.assertEqual([w for w in words if w.endswith(GUARD)], [])
        mine = [w for w in words if w.endswith('/only_here.obj')]
        self.assertEqual(len(mine), 1)
        self.assertTrue(mine[0].startswith(str(self.home)))
        self.assertEqual([w for w in words if w.startswith('v/lamp/CMakeFiles')],
                         [o for o in linked_tree.OBJECTS if not o.endswith(GUARD)])

    def test_the_guard_is_told_the_machine(self):
        with patch.object(for_machine, 'run', wraps=for_machine.run) as run:
            self.assertEqual(self.link()[0], 0)
        words = run.call_args_list[0].args[0]
        self.assertIn('-DCOMPUTER=L"%s"' % answer.COMPUTER, words)
        self.assertIn('-DMAKER=L"QEMU"', words)
        self.assertIn(str(for_machine.HERE), words)
        # What the machine's own scripts ask for before they do anything.
        job = (ROOT / 'tools/winvm/guest/job.ps1').read_text(encoding='utf-8')
        self.assertIn("$env:COMPUTERNAME -ne '%s'" % answer.COMPUTER, job)
        self.assertIn("Manufacturer -ne '%s'" % for_machine.MAKER, job)

    def test_the_build_keeps_its_program_and_the_guard_in_it(self):
        before = self.files()
        self.assertEqual(self.link()[0], 0)
        self.assertEqual(self.files(), before)
        programs = guarded.programs((self.build / 'build.ninja').read_text(encoding='utf-8'))
        self.assertIn('iocp_loopback_only', programs['v/lamp/lamp.exe'])

    def test_no_build_can_take_the_other_guard(self):
        named = subprocess.run(['git', 'grep', '-l', 'only_here', '--', '*.cmake',
                                '*CMakeLists.txt', '*.json', ':!*mutations.json'], cwd=ROOT,
                               capture_output=True, text=True, check=False)
        self.assertEqual((named.returncode, named.stdout), (1, ''))

    def test_a_checkout_is_refused_before_anything_is_built(self):
        (self.root / '.git').write_text('gitdir: elsewhere\n')  # as a worktree has it
        outside = tempfile.TemporaryDirectory()
        self.addCleanup(outside.cleanup)
        into = Path(outside.name) / 'into'
        into.symlink_to(self.root / 'tree')
        for home in (self.home, self.root, into):
            status, _, err = self.link(home=home)
            self.assertEqual(status, 1)
            self.assertIn('--home has to be outside of any', err)
        self.assertEqual(self.built, [])
        self.assertFalse(self.home.exists())

    def test_a_program_without_the_guard_needs_no_other(self):
        text = (self.build / 'compile_commands.json').read_text()
        (self.build / 'compile_commands.json').write_text(
            text.replace('iocp_loopback_only.cpp"', 'other_guard.cpp"'))
        status, _, err = self.link()
        self.assertEqual(status, 1)
        self.assertIn('it can go to the machine as it is', err)
        self.assertFalse(self.made.exists())

    def test_a_link_that_fails_leaves_no_older_program(self):
        self.assertEqual(self.link()[0], 0)
        run = for_machine.run

        def fails(words, where, what):
            run([sys.executable, '-c', 'raise SystemExit("undefined symbol: refuse_binds")']
                if 'link' in what else words, where, what)
        with patch.object(for_machine, 'run', side_effect=fails):
            status, _, err = self.link()
        self.assertEqual(status, 1)
        self.assertIn('undefined symbol: refuse_binds', err)
        self.assertFalse(self.made.exists())
        self.assertEqual(self.link('nosuch')[0], 1)


if __name__ == '__main__':
    unittest.main()
