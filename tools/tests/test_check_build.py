"""check.py build: the status line says what ninja did, and an [ok] means nothing named is
left out of date (a fast [ok] was once taken for a stale image, 2026-12-14).

The fixture is a hand-written build.ninja whose rules touch files, so the tests need
ninja but no compiler and no CMake configure."""
import contextlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check

NINJA = """\
rule cc
  command = cp $in $out
  description = Building CXX object $out
rule link
  command = cat $in > $out
  description = Linking CXX executable $out
rule always
  command = true
  description = Generating stamp
build a.o: cc ../../a.cpp
build img.elf: link a.o
build img: phony img.elf
build other.o: cc ../../other.cpp
build other.elf: link other.o
build stamp: always
rule CUSTOM_COMMAND
  command = $COMMAND
  description = $DESC
  restat = 1
build gen.hpp | ${cmake_ninja_workdir}gen.hpp: CUSTOM_COMMAND ../../gen.in
  COMMAND = cp ../../gen.in gen.hpp
  DESC = Generating gen.hpp
build gen: phony gen.hpp
build CMakeFiles/always_t | ${cmake_ninja_workdir}CMakeFiles/always_t: CUSTOM_COMMAND
  COMMAND = true
  DESC = always_t
build always_t: phony CMakeFiles/always_t
build after.hpp | ${cmake_ninja_workdir}after.hpp: CUSTOM_COMMAND always_t
  COMMAND = touch after.hpp
  DESC = Generating after.hpp
build after: phony after.hpp
"""


class Build(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = self.tmp.name
        self.bdir = os.path.join(self.root, 'build', 'p')
        os.makedirs(self.bdir)
        Path(self.bdir, 'build.ninja').write_text('cmake_ninja_workdir = %s/\n' % self.bdir +
                                                  NINJA)
        for f in ('a.cpp', 'other.cpp', 'gen.in'):
            Path(self.root, f).write_text('x\n')

    def tearDown(self):
        self.tmp.cleanup()

    def build(self, targets, fake_build=None):
        """check.build with cmake --build replaced by ninja on the fixture (or by
        `fake_build`, a function of the command)."""
        def run(cmd, log, timeout=None, env=None):
            if fake_build:
                os.makedirs(os.path.dirname(log), exist_ok=True)
                Path(log).write_text(fake_build(cmd)[1])
                return fake_build(cmd)
            names = [cmd[i + 1] for i, a in enumerate(cmd) if a == '--target']
            p = subprocess.run(['ninja', '-C', self.bdir] + names, capture_output=True,
                               text=True)
            return p.returncode, p.stdout + p.stderr, 0.1
        out = io.StringIO()
        with patch.object(check, 'ROOT', self.root), \
                patch.object(check, 'LOGS', os.path.join(self.root, 'logs')), \
                patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(check, 'run', side_effect=run), contextlib.redirect_stdout(out):
            ok = check.build('p', targets)
        return ok, out.getvalue()

    def test_reports_steps_then_up_to_date(self):
        ok, out = self.build(['img'])
        self.assertTrue(ok, out)
        self.assertIn('[ok] build p img (2 steps)', out)
        ok, out = self.build(['img'])
        self.assertTrue(ok, out)
        self.assertIn('[ok] build p img (up to date)', out)

    def test_one_step_is_singular(self):
        self.build(['img'])
        time.sleep(0.01)
        Path(self.root, 'a.cpp').write_text('y\n')
        os.utime(os.path.join(self.bdir, 'a.o'), (0, 0))
        os.utime(os.path.join(self.bdir, 'img.elf'), (time.time() + 100,) * 2)
        ok, out = self.build(['a.o'])
        self.assertTrue(ok, out)
        self.assertIn('(1 step)', out)

    def test_a_build_that_left_its_target_stale_fails(self):
        ok, out = self.build(['img'], fake_build=lambda cmd: (0, 'ninja: no work to do.\n', 0.2))
        self.assertFalse(ok)
        self.assertIn('[FAIL] build p img (up to date): still out of date after the build', out)
        self.assertIn('ninja would still run: Building CXX object a.o', out)
        self.assertIn('ninja would still run: Linking CXX executable img.elf', out)

    def test_only_the_named_targets_are_checked(self):
        ok, out = self.build(['img'])
        self.assertTrue(ok, out)
        self.assertNotIn('other', out)

    def test_an_always_dirty_custom_step_is_not_stale(self):
        ok, out = self.build(['stamp'])
        self.assertTrue(ok, out)
        self.assertIn('[ok] build p stamp (1 step)', out)

    def test_a_custom_command_left_undone_fails(self):
        noop = lambda cmd: (0, 'ninja: no work to do.\n', 0.2)  # noqa: E731
        ok, out = self.build(['gen'], fake_build=noop)
        self.assertFalse(ok, out)
        self.assertIn('custom command still out of date: gen.hpp (missing)', out)
        ok, out = self.build(['gen'])
        self.assertTrue(ok, out)
        self.assertIn('[ok] build p gen (1 step)', out)
        ok, out = self.build(['gen'])
        self.assertIn('[ok] build p gen (up to date)', out)
        # Its input changed since, and the build did not run it.
        os.utime(os.path.join(self.root, 'gen.in'), (time.time() + 100,) * 2)
        ok, out = self.build(['gen'], fake_build=noop)
        self.assertFalse(ok, out)
        self.assertIn('custom command still out of date: gen.hpp (older than ../../gen.in)', out)

    def test_a_custom_command_after_an_always_run_target_is_not_stale(self):
        for _ in range(2):
            ok, out = self.build(['after'])
            self.assertTrue(ok, out)
            self.assertNotIn('still out of date', out)

    def test_custom_explanation_variants_reach_build_result(self):
        noop = lambda cmd: (0, '', 0.2)  # noqa: E731
        for prefix in ('output ', 'restat of output ', 'recorded mtime of '):
            with self.subTest(prefix=prefix):
                explanation = ('ninja explain: ' + prefix + 'gen.hpp older than most recent '
                               'input ../../gen.in (100 vs 200)\n')
                result = subprocess.CompletedProcess([], 0, '[1/1] Generating gen.hpp\n',
                                                     explanation)
                with patch.object(check.subprocess, 'run', return_value=result):
                    ok, out = self.build(['gen'], fake_build=noop)
                self.assertFalse(ok, out)
                self.assertIn('gen.hpp (older than ../../gen.in)', out)
        for explanation in ('ninja explain: gen.hpp is dirty\n',
                            'ninja explain: output CMakeFiles/always_t doesn\'t exist\n',
                            'ninja explain: recorded mtime of unrelated.hpp older than most '
                            'recent input ../../gen.in (100 vs 200)\n'):
            with self.subTest(explanation=explanation):
                result = subprocess.CompletedProcess([], 0, '[1/1] Generating gen.hpp\n',
                                                     explanation)
                with patch.object(check.subprocess, 'run', return_value=result):
                    ok, out = self.build(['gen'], fake_build=noop)
                self.assertTrue(ok, out)

    def test_custom_command_line_change_left_undone_fails(self):
        self.assertTrue(self.build(['gen'])[0])
        path = Path(self.bdir, 'build.ninja')
        path.write_text(path.read_text().replace('cp ../../gen.in gen.hpp',
                                                'cp ../../gen.in gen.hpp && true'))
        ok, out = self.build(['gen'], fake_build=lambda cmd: (0, '', 0.2))
        self.assertFalse(ok, out)
        self.assertIn('gen.hpp (command line changed)', out)
        self.assertTrue(self.build(['gen'])[0])

    def test_custom_outputs_leave_out_symbolic_ones(self):
        text = ('build a$ b.efi c.img | ${w}a$ b.efi: CUSTOM_COMMAND x\n'
                'build CMakeFiles/t | ${w}CMakeFiles/t: CUSTOM_COMMAND\n'
                'build lib/CMakeFiles/u.util: CUSTOM_COMMAND\n'
                'build d.o: CXX_COMPILER d.cpp\n')
        self.assertEqual(check.custom_outputs(text), {'a b.efi', 'c.img'})

    def test_a_failed_dry_run_fails(self):
        ok, out = self.build(['nosuch'], fake_build=lambda cmd: (0, '', 0.1))
        self.assertFalse(ok)
        self.assertIn("ninja -n failed: ninja: error: unknown target 'nosuch'", out)

    def test_targets_may_be_separated_by_commas(self):
        import argparse
        with patch.object(check, 'build', return_value=True) as build:
            args = argparse.Namespace(preset='p', targets=['a,b', 'c', 'd,,'], keep_going=False)
            self.assertEqual(check.cmd_build(args), 0)
        build.assert_called_once_with('p', ['a', 'b', 'c', 'd'], False)

    def test_several_presets_are_built_in_turn_and_one_failure_fails(self):
        import argparse
        import contextlib
        import io

        def run(preset, **kw):
            built = []
            args = argparse.Namespace(preset=preset, targets=['a'], keep_going=False, **kw)
            with patch.object(check, 'build', side_effect=lambda p, *_: (
                    built.append(p), p != 'q')[1]), contextlib.redirect_stdout(io.StringIO()):
                return check.cmd_build(args), built
        self.assertEqual(run('p,q,r,p'), (1, ['p', 'q', 'r']))
        self.assertEqual(run('p,r'), (0, ['p', 'r']))
        self.assertEqual(run('no-os'), (0, list(check.NO_OS)))
        self.assertEqual(run(','), (2, []))
        self.assertEqual(run('p,r', at='HEAD', out='d'), (2, []))

    def test_a_failed_build_shows_its_errors(self):
        ok, out = self.build(['img'], fake_build=lambda cmd: (1, 'a.cpp:1:1: error: boom\n', 1.0))
        self.assertFalse(ok)
        self.assertIn('[FAIL] build p img (1.0 s)', out)
        self.assertIn('a.cpp:1:1: error: boom', out)

    def test_a_failed_build_s_log_outlives_the_next_build(self):
        logs = Path(self.root, 'logs')
        for i in range(check.KEEP_FAILED + 2):  # of any target: the bound is the preset's
            targets = ['img', 'dir/lib.a'] if i % 2 else ['img']
            out = self.build(targets, fake_build=lambda cmd: (1, 'error: boom %d\n' % i, 1.0))[1]
        kept = sorted(p.name for p in logs.iterdir() if '.failed-' in p.name)
        self.assertEqual(len(kept), check.KEEP_FAILED)
        named = Path(self.root, 'logs', out.rpartition('/')[2].strip())
        self.assertRegex(named.name, r'^p-build\.failed-\d{8}-\d{6}(-\d\d)?\.img\.log$')
        self.assertIn('.img+dir_lib_a.log', ' '.join(kept))
        self.assertTrue(self.build(['img'])[0])
        self.assertEqual(named.read_text(), 'error: boom %d\n' % i)

    def test_a_failed_configure_s_log_is_kept_too_and_a_passing_one_s_is_not(self):
        logs = Path(self.root, 'logs')
        for status in (1, 0):
            def run(cmd, log, **_):
                Path(log).write_text('CMake Error: %d\n' % status)
                return status, 'CMake Error: %d\n' % status, 1.0
            out = io.StringIO()
            with patch.object(check, 'LOGS', str(logs)), patch.object(check, 'ROOT', self.root), \
                    patch.object(check, 'run', side_effect=run), contextlib.redirect_stdout(out):
                self.assertEqual(check.configure('p'), status == 0)
            kept = [p for p in logs.iterdir() if '.failed-' in p.name]
            self.assertEqual([p.read_text() for p in kept], ['CMake Error: 1\n'])
            if status:
                self.assertIn('log: logs/' + kept[0].name, out.getvalue())


if __name__ == '__main__':
    unittest.main()
