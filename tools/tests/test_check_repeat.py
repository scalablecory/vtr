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
        self.assertEqual(got, [('', 'fail', '2 of 4 passed, 2 failed; 1.0 / 2.5 / 9.0 s (min / '
                                'median / max); load 0.5 to 2.0',
                                ['run 2 (9.0 s): why; log: kept-b',
                                 'run 4 (2.0 s): why; log: kept-d'])])

    def test_two_sides_run_in_turn(self):
        order = []

        def side(name):
            return name, lambda: order.append(name) or ('ok', 1.0, '', [])
        got = self.repeat([side('before'), side('now')], 3)
        self.assertEqual(order, ['before', 'now'] * 3)
        self.assertEqual([(label, ok) for label, ok, _, _ in got],
                         [('before', 'ok'), ('now', 'ok')])

    def test_runs_that_skip_are_counted_apart_and_the_others_still_run(self):
        ok, skip, fail = ('ok', 1.0, 'a'), ('skip', 1.0, 'b'), ('fail', 1.0, 'c')
        skipped = 'SKIPPED, whole or in part, and not passed: run '
        for runs, verdict, text, said in (
                ((skip, ok, skip), 'skip', '1 of 3 passed, 2 skipped; ', [skipped + '1, 3']),
                ((skip, fail, ok), 'fail', '1 of 3 passed, 1 skipped, 1 failed; ',
                 ['run 2 (1.0 s): why; log: kept-c', skipped + '1']),
                ((skip, skip, skip), 'skip', '0 of 3 passed, 3 skipped; ',
                 [skipped + '1, 2, 3'])):
            [(_, got, line, failed)] = self.repeat([('', self.side(*runs))], 3)
            self.assertEqual((got, line[:len(text)], failed), (verdict, text, said))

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


class Differing(unittest.TestCase):
    def test_what_each_run_printed_alike_is_no_difference(self):
        self.assertEqual(repeat_test.differing([['a', 'b', 'a'], ['b', 'a', 'a']]), [])

    def test_a_line_that_some_runs_lack_is_counted(self):
        self.assertEqual(repeat_test.differing([['a', 'lost 1'], ['a'], ['a', 'lost 2'],
                                                ['a', 'a', 'lost 1']]), [
            'the runs did not print the same: 2 line(s) are not in each as often, 0 have other '
            'numbers',
            '  a: 2 times in 1 run(s), 1 times in 3 run(s)',
            '  lost 1: 1 times in 3 run(s), not in 1 run(s)'])

    def test_other_numbers_are_told_apart_from_other_lines(self):
        self.assertEqual(repeat_test.differing([['took 1.5 s'], ['took 12 s'], ['took 1.5 s']]), [
            'the runs did not print the same: 0 line(s) are not in each as often, 1 have other '
            'numbers', '  took 1.5 s: other numbers in 1 of 3 runs'])

    def test_no_more_than_some_are_printed(self):
        got = repeat_test.differing([[c for c in 'abcdefghijkl'], []])
        self.assertEqual((len(got), got[-1]), (repeat_test.MOST + 2, '  and 4 more'))

    def test_only_the_test_s_own_lines_count(self):
        out = '$ ctest\nStart 7\n7: x in /tmp/vtr-t-a_b1/12\n7: \n1/1 Test #7: a Passed 1.2 sec\n'
        self.assertEqual(repeat_test.own_lines(out, False), ['x in /tmp/TMPDIR'])
        self.assertEqual(repeat_test.own_lines(
            '$ ./a\n7: x\n\ncheck.py: peak resident size 9 MB\n', True), ['7: x'])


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
        self.assertIn('not passed: run 1, 2', lines[-1])

    def test_one_skip_that_is_not_known_or_a_failure_makes_it_fail(self):
        self.program(self.build, 'echo x >> n; echo "SKIP: $(wc -l < n)"; '
                                 'test $(wc -l < n) != "$E" || exit 3; exit 77')
        for third, whys in (('none', ['a', None]), ('2', ['a'])):
            (self.root / 'n').unlink(missing_ok=True)
            with patch.object(check.known_skips, 'why', side_effect=whys):
                status, lines = self.repeat({'WORKING_DIRECTORY': str(self.root), 'ENVIRONMENT': [
                    'E=' + third]}, before=False, filt='case')
            self.assertEqual((status, lines[0][:6]), (1, '[FAIL]'), lines)

    def test_a_skip_known_here_ends_as_that_of_one_run(self):
        self.program(self.build, 'echo "SKIP: no kvm"; exit 77')
        for why, want, mark in (('no /dev/kvm', check.KNOWN_SKIPS, 'SKIP'), (None, 1, 'FAIL')):
            with patch.object(check.known_skips, 'why', return_value=why):
                status, lines = self.repeat(before=False, filt='case')
            self.assertEqual(status, want)
            self.assertTrue(lines[0].startswith('[%s] repeat p app' % mark), lines)
            self.assertEqual('known on this machine: no /dev/kvm' in lines[0], bool(why))

    def test_runs_that_pass_and_print_other_lines_are_told(self):
        self.program(self.build, 'test -e seen || echo first; touch seen')
        status, lines = self.repeat({'WORKING_DIRECTORY': str(self.root)}, before=False,
                                    filt='case')
        self.assertEqual((status, lines[2]), (0, '      first: 1 times in 1 run(s), not in 1 '
                                                 'run(s)'))

    SETTINGS = 'echo "$PYTHONUNBUFFERED <$E> $PWD $(test -w "$TMPDIR" && echo own)"; ' \
               'touch "$TMPDIR/log"; '

    def settings(self, repeat, filt):
        """What a failed run of a test printed of its settings, run once or repeated."""
        self.program(self.build, self.SETTINGS + 'exit 1')
        props = {'ENVIRONMENT': ['E=a'], 'WORKING_DIRECTORY': '/'}
        args = argparse.Namespace(timeout=None, filter=filt, repeat=2, load=None, before=None,
                                  show=None)
        run = check.repeat_one_test if repeat else check.run_one_test
        with contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(run(args, 'p', str(self.build), 'app', [self.app], props), 1)
        log = (self.root / 'logs' / 'p-test-app.log').read_text().splitlines()
        return log[1], out.getvalue()

    def test_a_test_has_the_same_settings_run_once_and_repeated(self):
        once, said = self.settings(False, 'case')
        self.assertEqual(once, '1 <a> / own')
        self.assertIn('left in the temporary directory: log, in ', said)
        again, said = self.settings(True, 'case')
        self.assertEqual(again, once)
        # The directory of the first that failed is kept, not that of each.
        [kept] = [l for l in said.splitlines() if 'left in its temporary directory' in l]
        folder = Path(kept.split(', in ')[1])
        self.assertEqual([p.name for p in folder.iterdir()], ['log'])
        self.assertEqual([p for p in folder.parent.iterdir()
                          if p.is_dir() and int(p.name) > int(folder.name)], [])

    def test_a_run_without_ctest_has_ctest_s_limit(self):
        args = argparse.Namespace(timeout=None, filter='case')
        self.assertEqual(check.test_command(args, 'p', str(self.build), 'app', [self.app],
                                            {'TIMEOUT': 30.0})[3], 30)
        args.filter = None  # ctest ends it itself; ours is for a ctest that hangs
        self.assertEqual(check.test_command(args, 'p', str(self.build), 'app', [self.app],
                                            {'TIMEOUT': 30.0})[3], 60)
        args.timeout = 7
        self.assertEqual(check.test_command(args, 'p', str(self.build), 'app', [self.app],
                                            {'TIMEOUT': 30.0})[3], 7)

    def test_a_test_ctest_judges_is_refused_with_before(self):
        self.program(self.old, 'exit 0')
        status, lines = self.repeat({'WILL_FAIL': True})
        self.assertEqual((status, len(lines)), (1, 1))
        self.assertIn('ctest judges it by WILL_FAIL', lines[0])


if __name__ == '__main__':
    unittest.main()
