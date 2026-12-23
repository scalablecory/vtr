"""`check.py test --repeat N [--load K] [--before DIR]` (tools/repeat_test.py): the summary
line, every failed run's log, the processes of --load, and the old files in place of the
build tree's. Mutations: tools/tests/check_mutations.json."""
import argparse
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

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
import check  # noqa: E402
import repeat_test  # noqa: E402


def running(pid):
    try:
        return Path('/proc/%d/stat' % pid).read_text().rpartition(')')[2].split()[0] not in 'ZX'
    except OSError:
        return False


class Repeat(unittest.TestCase):
    def side(self, *runs):
        left = list(runs)
        return lambda: left.pop(0) + (['why'],)

    def repeat(self, sides, count, load=0):
        loads = iter([2.0, 0.5] + [1.0] * 20)
        return repeat_test.repeat(sides, count, load, lambda log: 'kept-' + log,
                                  loadavg=lambda: next(loads))

    def test_the_line_holds_the_passes_times_and_load(self):
        got = self.repeat([('', self.side(('ok', 3.0, 'a'), ('fail', 9.0, 'b'), ('ok', 1.0, 'c'),
                                          ('fail', 2.0, 'd')))], 4)
        self.assertEqual(got, [('', False, '2 of 4 passed; 1.0 / 2.5 / 9.0 s (min / median / '
                                'max); load 0.5 to 2.0',
                                ['run 2 (9.0 s): why; log: kept-b',
                                 'run 4 (2.0 s): why; log: kept-d'])])

    def test_two_sides_run_in_turn(self):
        order = []

        def side(name):
            return name, lambda: order.append(name) or ('ok', 1.0, '', [])
        got = self.repeat([side('before'), side('now')], 3)
        self.assertEqual(order, ['before', 'now'] * 3)
        self.assertEqual([(label, ok) for label, ok, _, _ in got],
                         [('before', True), ('now', True)])

    def test_a_skipped_test_has_not_passed_and_runs_once(self):
        [(_, ok, text, failed)] = self.repeat([('', self.side(('skip', 0.1, 'a')))], 3)
        self.assertFalse(ok)
        self.assertTrue(text.startswith('0 of 3 passed'), text)
        self.assertIn('run 1 SKIPPED', failed[0])

    def test_load_keeps_processors_busy_and_ends_with_the_block(self):
        started, popen = [], subprocess.Popen

        def start(*args, **kwargs):
            started.append(popen(*args, **kwargs))
            return started[-1]
        with patch.object(repeat_test.subprocess, 'Popen', side_effect=start):
            with self.assertRaises(ZeroDivisionError), repeat_test.busy(2):
                self.assertEqual(len(started), 2)
                self.assertTrue(all(running(p.pid) for p in started))
                self.assertEqual([p.poll() for p in started], [None, None])
                raise ZeroDivisionError
        self.assertFalse(any(running(p.pid) for p in started))

    @unittest.skipUnless(sys.platform == 'linux', 'reads /proc')
    def test_load_ends_when_its_program_is_killed(self):
        code = ('import sys, os, signal; sys.path.insert(0, %r); import repeat_test\n'
                'p = repeat_test.subprocess.Popen\n'
                'def start(*a, **k):\n    q = p(*a, **k); print(q.pid, flush=True); return q\n'
                'repeat_test.subprocess.Popen = start\n'
                'with repeat_test.busy(1):\n    os.kill(os.getpid(), signal.SIGKILL)\n'
                % str(TOOLS))
        # Its output goes to a file: the busy process holds the parent's pipes.
        with tempfile.TemporaryFile('w+') as f:
            subprocess.run([sys.executable, '-c', code], stdout=f, timeout=30)
            f.seek(0)
            pid = int(f.read())
        limit = time.monotonic() + 5  # well under the 20 s a mutant's run may take
        while running(pid) and time.monotonic() < limit:
            time.sleep(0.02)
        left = running(pid)
        if left:
            os.kill(pid, 9)
        self.assertFalse(left)


class Before(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.build, self.old = Path(tmp.name, 'build'), Path(tmp.name, 'old')
        for path in ('build/vtr/a/app.img', 'build/board.dtb', 'old/app.img', 'old/board.dtb'):
            Path(tmp.name, path).parent.mkdir(parents=True, exist_ok=True)
            Path(tmp.name, path).write_text(path)

    def swap(self, *command):
        return repeat_test.before_command(list(command), str(self.build), str(self.old))

    def test_every_file_of_the_build_tree_is_the_old_one(self):
        self.assertEqual(
            self.swap('python3', 'q.py', '--image', '%s/vtr/a/app.img' % self.build,
                      '--arg=dtb=%s/board.dtb,x' % self.build, '--out', '%s/vtr/a' % self.build),
            ['python3', 'q.py', '--image', '%s/app.img' % self.old,
             '--arg=dtb=%s/board.dtb,x' % self.old, '--out', '%s/vtr/a' % self.build])

    def test_a_file_that_is_missing_there_is_refused(self):
        (self.old / 'board.dtb').unlink()
        with self.assertRaisesRegex(ValueError, 'has no board.dtb'):
            self.swap('%s/vtr/a/app.img' % self.build, '%s/board.dtb' % self.build)

    def test_a_command_naming_no_built_file_is_refused(self):
        with self.assertRaisesRegex(ValueError, 'names no file of the build tree'):
            self.swap('python3', 'q.py')


class CommandLine(unittest.TestCase):
    """repeat_one_test on small programs in a build tree of the test's own."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.build, self.old = self.root / 'build' / 'p', self.root / 'old'
        self.build.mkdir(parents=True)
        self.old.mkdir()
        for p in (patch.object(check, 'ROOT', tmp.name),
                  patch.object(check, 'LOGS', str(self.root / 'logs'))):
            p.start()
            self.addCleanup(p.stop)
        self.app = self.program(self.build, 'exit 0')

    def program(self, directory, script):
        path = directory / 'app'
        path.write_text('#!/bin/sh\n' + script + '\n')
        path.chmod(0o755)
        return str(path)

    def repeat(self, props=None, before=True, filt=None, count=2):
        args = argparse.Namespace(timeout=None, filter=filt, repeat=count, load=None,
                                  before=str(self.old) if before else None)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = check.repeat_one_test(args, 'p', str(self.build), 'app',
                                           [self.app] + ([] if filt else ['x']), props or {})
        return status, out.getvalue().splitlines()

    def test_before_and_now_each_have_a_line(self):
        self.program(self.old, 'echo "check failed: $1 $E $PWD"; exit 3')
        status, lines = self.repeat({'ENVIRONMENT': ['E=a=b'], 'WORKING_DIRECTORY': '/'})
        self.assertEqual(status, 1)
        self.assertTrue(lines[0].startswith('[FAIL] repeat p app (before): 0 of 2 passed'), lines)
        self.assertIn('check failed: x a=b /; log: logs/p-test-app-before.failed-', lines[1])
        self.assertTrue(lines[3].startswith('[ok] repeat p app (now): 2 of 2 passed'), lines)

    def test_every_failed_run_is_kept(self):
        self.program(self.build, 'echo run; exit 1')
        status, lines = self.repeat(before=False, filt='case', count=7)
        self.assertEqual(status, 1)
        kept = [self.root / l.split('log: ')[1] for l in lines[1:]]
        self.assertEqual(len(kept), 7)
        self.assertTrue(all(p.is_file() for p in kept))

    def test_a_skip_status_has_not_passed(self):
        self.program(self.old, 'exit 0')
        self.program(self.build, 'exit 9')
        status, lines = self.repeat({'SKIP_RETURN_CODE': 9})
        self.assertEqual(status, 1)
        self.assertIn('run 1 SKIPPED', lines[-1])

    def test_a_test_ctest_judges_is_refused_with_before(self):
        self.program(self.old, 'exit 0')
        status, lines = self.repeat({'WILL_FAIL': True})
        self.assertEqual((status, len(lines)), (1, 1))
        self.assertIn('ctest judges it by WILL_FAIL', lines[0])


if __name__ == '__main__':
    unittest.main()
