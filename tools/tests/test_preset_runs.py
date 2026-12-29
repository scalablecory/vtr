"""tools/preset_runs.py: the presets of one `check.py test` beside each other. Its processes, locks
and signals are real; the tests and builds in them are stand-ins that write down when they begin and
end. Mutations: preset_runs_mutations.json."""
import argparse
import contextlib
import io
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import textwrap
import time
import unittest
from unittest.mock import patch

TOOLS = str(Path(__file__).resolve().parents[1])
sys.path.insert(0, TOOLS)
import check  # noqa: E402
import failures  # noqa: E402
import preset_runs  # noqa: E402
import test_jobs  # noqa: E402
import test_tmp  # noqa: E402

ROUNDS = 50


class Diary(unittest.TestCase):
    """A file to which processes write one line at a time, in the order in which it happens."""

    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.dir = d.name
        self.path = os.path.join(d.name, 'diary')

    def write(self, *words):
        with open(self.path, 'a', encoding='ascii') as f:
            f.write(' '.join(map(str, words)) + '\n')

    @contextlib.contextmanager
    def during(self, name, seconds=0.004):
        self.write('+', name)
        yield time.sleep(seconds)
        self.write('-', name)

    def read(self):
        """[(what began or ended, what else ran then)]."""
        running, out = [], []
        for line in Path(self.path).read_text(encoding='ascii').splitlines():
            sign, name = line.split()
            if sign == '-':
                running.remove(name)
            out.append((name, list(running)))
            if sign == '+':
                running.append(name)
        self.assertEqual(running, [])
        return out


class Sharing(Diary):
    def rounds(self, count, jobs=4, tests=4):
        """Two presets, each with `count` times two tests, one that must run alone and a build."""
        def one(preset):
            room, build_dir = preset_runs.room, os.path.join(self.dir, preset)
            some = [(preset + '_a', ([], {})), (preset + '_b', ([], {})),
                    (preset + '_alone', ([], {'RESOURCE_LOCK': ['port']}))]

            def run(test):
                with self.during(test[0]):
                    return 0, '', 0.0
            for _ in range(count):
                with room.build(1), self.during(preset + '_build'):
                    pass
                test_jobs.run_all(build_dir, some, tests, run, lambda *_: 0, room)
            return count
        gave = list(preset_runs.run_all(['p', 'q'], one, jobs, tests))
        self.assertEqual([(p, answer, status) for p, _, answer, status in gave],
                         [('p', count, 0), ('q', count, 0)])
        return self.read()

    def test_what_runs_alone_never_meets_a_test_or_build_of_another_preset(self):
        seen = self.rounds(ROUNDS)
        alone = [(name, beside) for name, beside in seen if name.endswith('_alone')]
        self.assertEqual(len(alone), 4 * ROUNDS)
        self.assertEqual([a for a in alone if a[1]], [])
        self.assertEqual([s for s in seen if [b for b in s[1] if b.endswith('_alone')]], [])
        # The control: the others of the two presets do meet.
        self.assertTrue([s for s in seen if s[0] == 'p_a' and [b for b in s[1] if b[0] == 'q']])

    def test_no_more_tests_run_than_one_preset_would_have(self):
        for jobs, tests in ((1, 2), (8, 3), (2, 2)):
            seen = self.rounds(6, jobs, tests)
            most = max(len([b for b in beside if not b.endswith('_build')]) + 1
                       for name, beside in seen if not name.endswith('_build'))
            self.assertLessEqual(most, tests, (jobs, tests))
            os.remove(self.path)


class Builds(Diary):
    def test_the_jobs_of_a_build(self):
        def shares(jobs):
            with contextlib.closing(preset_runs.Room(jobs, 1)) as room:
                return [room.share(steps) for steps in (1, 3, 4, 6, 7, 999, 'ninja: error')]
        self.assertEqual(shares(1), [1] * 7)
        self.assertEqual(shares(3), [1, 1, 3, 3, 3, 3, 3])
        self.assertEqual(shares(4), [2, 2, 2, 2, 4, 4, 4])
        self.assertEqual(shares(9), [4] * 7)

    def test_a_build_is_told_its_jobs_and_the_limit_comes_back(self):
        name = 'CMAKE_BUILD_PARALLEL_LEVEL'
        room = preset_runs.Room(4, 2)
        self.addCleanup(room.close)
        for before in ({name: '4'}, {}):
            with patch.dict(os.environ, before, clear=True):
                with room.build(2):
                    self.assertEqual(os.environ[name], '2')
                with self.assertRaises(ValueError), room.build(99):
                    self.assertEqual(os.environ[name], '4')
                    raise ValueError
                self.assertEqual(dict(os.environ), before)

    def test_a_big_build_has_the_machine_and_a_small_one_shares_it(self):
        for steps, meet in ((1, True), (99, False)):
            def one(preset, steps=steps):
                with preset_runs.room.build(steps), self.during(preset, 0.5):
                    pass
            list(preset_runs.run_all(['p', 'q'], one, 4, 4))
            self.assertEqual(any(beside for _, beside in self.read()), meet, steps)
            os.remove(self.path)


class Processes(Diary):
    def test_the_answers_come_in_the_order_asked_for_and_two_run_at_a_time(self):
        def one(preset):
            with self.during(preset, 0.5 if preset == 'p' else 0.1):
                print('says', preset)
            subprocess.run(['echo', 'a child of', preset], check=True)
            return {'of': preset}
        gave = list(preset_runs.run_all(['p', 'q', 'r'], one, 2, 2))
        self.assertEqual(gave, [(p, 'says %s\na child of %s\n' % (p, p), {'of': p}, 0)
                                for p in 'pqr'])
        self.assertEqual(max(len(beside) for _, beside in self.read()), 1)

    def test_a_process_that_dies_gives_no_answer_and_its_places_back(self):
        def one(preset):
            if preset == 'p':
                with preset_runs.room.alone():
                    print('before', flush=True)
                    os.kill(os.getpid(), signal.SIGKILL)
            with preset_runs.room.alone():
                return 'q'
        self.assertEqual(list(preset_runs.run_all(['p', 'q'], one, 2, 2)),
                         [('p', 'before\n', None, -signal.SIGKILL), ('q', '', 'q', 0)])

    def left_after(self, how):
        """How many of the two programs that two presets' processes run, one as a test and one as a
        build, go on after their parent got the signal."""
        script = textwrap.dedent('''
            import subprocess, sys
            sys.path.insert(0, %r)
            import preset_runs
            from mutate import contain
            def one(preset):
                run = contain.run if preset == 'p' else subprocess.run
                run(['sleep', '61.' + sys.argv[1]])
            list(preset_runs.run_all(['p', 'q'], one, 2, 2))
            ''' % TOOLS)
        mark = str(os.getpid())

        def running():
            return len(subprocess.run(['pgrep', '-xf', 'sleep 61.' + mark], capture_output=True,
                                      text=True, check=False).stdout.split())

        def wait_for(count):
            until = time.monotonic() + 15
            while running() != count and time.monotonic() < until:
                time.sleep(0.05)
            return running()
        p = subprocess.Popen([sys.executable, '-c', script, mark], stderr=subprocess.DEVNULL)
        self.assertEqual(wait_for(2), 2)
        p.send_signal(how)
        p.wait(20)
        return wait_for(0)

    def test_however_it_ends_nothing_that_it_started_goes_on(self):
        for how in (signal.SIGINT, signal.SIGTERM, signal.SIGKILL):
            self.assertEqual(self.left_after(how), 0, how)


class Check(unittest.TestCase):
    """`check.py test -p p,q` over it."""

    def ask(self, one, **more):
        args = argparse.Namespace(preset='p,q', test='a_test', filter=None, timeout=None, jobs=2)
        vars(args).update(more)
        with patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(check, 'test_preset', side_effect=one), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            status = check.cmd_test(args)
        return status, out.getvalue().splitlines()

    def test_the_lines_and_the_failures_of_each_come_back(self):
        def one(_args, preset, several):
            several.append('a_test')
            print('its own line', preset, os.getpid() != parent)
            if preset == 'q':
                failures.note('q a_test', 'why')
            return int(preset == 'q')
        parent = os.getpid()
        status, lines = self.ask(one)
        self.assertEqual(status, 1)
        self.assertRegex(lines[0], r'^\[ok\] p: 1 test\(s\) \(')  # a pass is one line
        self.assertEqual(lines[1], 'its own line q True')
        self.assertRegex(lines[2], r'^\[FAIL\] q: 1 test\(s\) \(')
        self.assertEqual(lines[3:], ['test: FAILED: q a_test: why'])

    def test_a_preset_whose_process_died_has_failed(self):
        def one(_args, preset, several):
            several.append('a_test')
            if preset == 'p':
                print('half', flush=True)
                os.kill(os.getpid(), signal.SIGTERM)
            return 0
        with patch.object(test_tmp.run_dir, 'kept', set()) as kept:
            status, lines = self.ask(one)
            self.assertEqual(kept, {test_tmp.base(False)})  # nobody knows what its tests left
        self.assertEqual(status, 1)
        self.assertEqual(lines[:2], ['half', '[FAIL] p: its run ended without an answer (signal '
                                     '15)'])
        self.assertRegex(lines[2], r'^\[ok\] q: 1 test')
        self.assertEqual(lines[3], 'test: FAILED: p: its run ended without an answer (signal 15)')

    def test_the_tests_of_both_have_folders_in_one_place_and_a_failed_ones_stays(self):
        def one(_args, preset, several):
            several.append('a_test')
            for _ in range(20):
                folder = test_tmp.given(preset)[1]
                Path(folder, preset).touch(exist_ok=False)
                self.assertEqual(os.listdir(folder), [preset])
            test_tmp.left(folder, preset == 'q')
            return 0
        with patch.object(test_tmp.run_dir, 'kept', set()) as kept:
            self.assertEqual(self.ask(one)[0], 0)
            self.assertEqual(kept, {test_tmp.base(False)})
        self.assertEqual(len([f for f in os.listdir(test_tmp.base(False)) if f.isdigit()]), 39)

    def test_a_run_that_is_timed_has_the_machine_alone(self):
        def one(_args, _preset, several):
            several.append('a_test')
            here.append(os.getpid())
            return 0
        for more in ({'repeat': 2}, {'plan': True, 'jobs': None}):
            here = []
            self.assertEqual(self.ask(one, **more)[0], 0)
            self.assertEqual(here, [os.getpid()] * 2, more)


if __name__ == '__main__':
    unittest.main()
