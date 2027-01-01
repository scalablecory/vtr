"""tools/ci/run.py's ctest label selections match whole labels: every test also carries
build-target:<target> (cmake/vtr.cmake), and a target's name may contain a label's word
(core_example, uring_test), which an unanchored -LE would exclude. Every selection lists
at least one test, and `ci.sh build-test` runs the same selection as the tiers."""
import contextlib
import io
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'ci'))
import run  # noqa: E402


class LabelSelections(unittest.TestCase):
    def selections(self):
        return [(preset, args[1]) for preset, args in run.PRESETS if args[0] in ('-L', '-LE')]

    def test_there_are_label_selections(self):
        self.assertGreater(len(self.selections()), 5)

    def test_each_matches_its_labels_whole_and_no_build_target(self):
        for preset, rx in self.selections():
            words = re.findall(r'[a-z][a-z-]*', rx)
            for word in words:
                self.assertTrue(re.search(rx, word), (preset, rx, word))
                for label in ('build-target:%s' % word, 'build-target:core_%s_test' % word,
                              '%s-x' % word):
                    self.assertFalse(re.search(rx, label), (preset, rx, label))

    def test_interop_runner_cases_run_in_their_last_line_stage_alone(self):
        # Decision 0221: the runner's cases (Docker, one at a time) are left out of every
        # hosted preset's stage and run in the last line's interop-runner stage.
        for preset in ('linux-gcc', 'linux-clang', 'linux-asan'):
            flag, rx = dict(run.PRESETS)[preset]
            self.assertEqual(flag, '-LE')
            self.assertTrue(re.search(rx, 'interop-runner'), preset)
        self.assertTrue(re.search(run.DEFAULT_SELECT[1], 'interop-runner'))
        self.assertEqual(run.INTEROP_RUNNER[0], '-L')
        self.assertTrue(re.search(run.INTEROP_RUNNER[1], 'interop-runner'))
        self.assertFalse(re.search(run.INTEROP_RUNNER[1], 'build-target:interop-runner'))
        self.assertIn('interop-runner', run.LAST_LINE)
        self.assertNotIn('interop-runner', run.OUTER)


class NameSelections(unittest.TestCase):
    """A name selection (-R) matches tests the preset registers, read from the CMake files
    (tools/cmake_tests.py) without a configured tree: a regex that matches none would build
    the preset and test nothing. Label selections are checked at run time (run.py fails a
    stage, and `run.py ctest`, when a selection lists no test)."""

    def test_each_name_selection_matches_a_test_of_its_preset(self):
        sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
        import cmake_tests
        checked = 0
        for preset, args in run.PRESETS:
            if args[0] != '-R':
                continue
            names = cmake_tests.test_names(preset)
            matched = [n for n in names if re.search(args[1], n)]
            self.assertTrue(matched, (preset, args[1]))
            checked += 1
        self.assertGreaterEqual(checked, 2)  # linux-tsan and linux-fma

    def test_the_tsan_selection_names_each_threaded_test(self):
        for name in ('executor_test', 'uring_test', 'sync_rings_test_1', 'core_cache_test'):
            self.assertTrue(re.search(run.selection('linux-tsan')[1], name), name)

    def test_build_test_and_the_tiers_share_one_selection(self):
        self.assertEqual(run.selection('linux-tsan'),
                         run.scope.selection(dict(run.PRESETS)['linux-tsan']))
        self.assertEqual(run.selection('linux-fuzz'), run.scope.selection(run.DEFAULT_SELECT))
        ci = (Path(__file__).resolve().parents[1] / 'ci.sh').read_text()
        self.assertIn('tools/ci/run.py ctest "$preset"', ci)
        self.assertNotIn("ctest --preset \"$preset\" -", ci)


CTEST_FAILED = """
 98%% tests passed, 2 tests failed out of 133

The following tests FAILED:
\t 60 - kernel_bcm_raspi3b_qemu (Timeout)                  qemu
\t 71 - rpi_3b_sd_qemu (%s)                                qemu
Errors while running CTest
"""


def built(case):
    """No program is stale until `case` ends (test_ci_stale.py has those that are)."""
    patcher = mock.patch.object(run.stale, 'stale_tests', return_value={})
    patcher.start()
    case.addCleanup(patcher.stop)


class LoadTimeouts(unittest.TestCase):
    """`run.py ctest` runs again alone each QEMU test that timed out, when every failure
    is one: passing alone, it is a load timeout and the run passes; failing alone, it
    fails the run. Any other failure stands, with nothing rerun."""

    def setUp(self):
        built(self)
        self.saved = run.subprocess.run, run.ctest_streamed
        self.old_state = run.STATE
        self.state = tempfile.TemporaryDirectory()
        run.STATE = self.state.name
        self.alone = []

    def tearDown(self):
        run.subprocess.run, run.ctest_streamed = self.saved
        run.STATE = self.old_state
        self.state.cleanup()

    def ctest(self, second, alone_rc, labels=('qemu',)):
        tests = [{'name': n, 'properties': [{'name': 'LABELS', 'value': list(labels)}]}
                 for n in ('kernel_bcm_raspi3b_qemu', 'rpi_3b_sd_qemu', 'core_test')]

        def fake(cmd, **kw):
            if '--show-only=json-v1' in cmd:
                return subprocess.CompletedProcess(cmd, 0, json.dumps({'tests': tests}), '')
            self.alone.append(cmd[cmd.index('-R') + 1])
            rc = alone_rc(cmd[cmd.index('-R') + 1])
            return subprocess.CompletedProcess(cmd, rc, 'alone output %d\n' % rc, '')
        run.subprocess.run = fake
        run.ctest_streamed = lambda cmd: (8, CTEST_FAILED % second)
        with contextlib.redirect_stdout(io.StringIO()) as out:
            rc = run.run_ctest('qemu-aarch64-kernel')
        return rc, out.getvalue()

    def test_failed_tests_reads_ctest_summary(self):
        self.assertEqual(run.failed_tests(CTEST_FAILED % 'Failed'), [
            ('kernel_bcm_raspi3b_qemu', 'Timeout'), ('rpi_3b_sd_qemu', 'Failed')])
        self.assertEqual(run.failed_tests('100% tests passed'), [])
        # A test's own output before the list is not read as a failure.
        self.assertEqual(run.failed_tests(' 3 - step (Failed)\n' + CTEST_FAILED % 'Failed'),
                         run.failed_tests(CTEST_FAILED % 'Failed'))

    def test_timeouts_that_pass_alone_are_load_timeouts(self):
        rc, out = self.ctest('Timeout', lambda rx: 0)
        self.assertEqual(rc, 0, out)
        self.assertEqual(self.alone, ['^kernel_bcm_raspi3b_qemu$', '^rpi_3b_sd_qemu$'])
        self.assertRegex(out, r'run.py ctest: load timeout \(passed alone in \d+ s\): '
                              r'kernel_bcm_raspi3b_qemu\n')
        self.assertIn('): rpi_3b_sd_qemu\n', out)

    def test_a_timeout_that_fails_alone_fails(self):
        rc, out = self.ctest('Timeout', lambda rx: 1 if 'rpi' in rx else 0)
        self.assertEqual(rc, 1, out)
        self.assertIn('run.py ctest: rpi_3b_sd_qemu timed out, and fails alone too', out)
        self.assertIn('alone output 1', out)
        self.assertIn('load timeout (passed alone', out)

    def test_another_failure_stands_and_nothing_reruns(self):
        rc, out = self.ctest('Failed', lambda rx: 0)
        self.assertEqual((rc, self.alone), (8, []))

    def test_a_timeout_of_a_test_not_on_qemu_stands(self):
        rc, out = self.ctest('Timeout', lambda rx: 0, labels=('netns',))
        self.assertEqual((rc, self.alone), (8, []))

    def test_a_failed_run_with_no_summary_stands(self):
        run.ctest_streamed = lambda cmd: (8, 'ctest crashed\n')
        tests = [{'name': 'x'}]
        run.subprocess.run = lambda cmd, **kw: subprocess.CompletedProcess(
            cmd, 0, json.dumps({'tests': tests}), '')
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(run.run_ctest('qemu-aarch64-kernel'), 8)


class EmptySelections(unittest.TestCase):
    """A selection that lists no test fails, in `run.py ctest` and in a tier's stage."""

    def setUp(self):
        built(self)
        self.saved = (run.subprocess.run, run.stage_build, run.test_units, run.LOGS,
                      run.ctest_streamed)
        self.logs = tempfile.TemporaryDirectory()
        self.old_state = run.STATE
        run.STATE = self.logs.name
        run.LOGS = self.logs.name  # a stage truncates its log: never the checkout's
        self.calls = []
        run.ctest_streamed = lambda cmd: (self.calls.append(cmd), (0, ''))[1]

    def tearDown(self):
        (run.subprocess.run, run.stage_build, run.test_units, run.LOGS,
         run.ctest_streamed) = self.saved
        self.logs.cleanup()
        run.STATE = self.old_state

    def fake_ctest(self, tests):
        def fake(cmd, **kw):
            self.calls.append(cmd)
            out = json.dumps({'tests': [{'name': t} for t in tests]})
            return subprocess.CompletedProcess(cmd, 0, out, '')
        run.subprocess.run = fake

    def test_run_ctest_refuses_a_selection_of_no_test(self):
        self.fake_ctest([])
        with contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(run.run_ctest('linux-tsan'), 1)
        self.assertIn('matches no test', out.getvalue())
        self.assertEqual(len(self.calls), 1)  # listed, never run

    def test_run_ctest_runs_the_selection(self):
        self.fake_ctest(['executor_test'])
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(run.run_ctest('linux-tsan'), 0)
        junit = self.calls[-1].index('--output-junit')
        del self.calls[-1][junit:junit + 2]
        self.assertEqual(self.calls[-1], ['ctest', '--preset', 'linux-tsan'] + run.ctest_jobs() +
                         ['--no-tests=error'] + run.known_skips.JUNIT_OUTPUT +
                         run.selection('linux-tsan'))

    def test_ctest_streamed_prints_and_keeps_the_output(self):
        run.ctest_streamed = self.saved[4]
        with contextlib.redirect_stdout(io.StringIO()) as out:
            rc, text = run.ctest_streamed([sys.executable, '-c', 'print("a"); print("b"); '
                                           'raise SystemExit(3)'])
        self.assertEqual((rc, text, out.getvalue()), (3, 'a\nb\n', 'a\nb\n'))

    def test_a_stage_whose_selection_lists_no_test_fails(self):
        run.stage_build = lambda *a, **k: None
        run.test_units = lambda preset, select, only=None: []
        self.assertIn('matches no test', run.stage_preset('linux-tsan', ['-R', 'x'],
                                                          run.Deadline(60), True))
        r = run.stage_preset('linux-tsan', ['-R', 'x'], run.Deadline(60), False)
        self.assertEqual(r.state, 'FAIL')


class TestJobs(unittest.TestCase):
    """A ctest run gets one job per physical core, at most JOBS: two tests on one core's
    threads are slower each than one each, and 8 at once timed out the last line's
    whole-tree heaviest on a 4-core, 8-thread machine."""

    def test_one_job_per_physical_core_at_most_the_jobs(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d, 'cpuinfo')
            path.write_text(''.join('processor\t: %d\nphysical id\t: %d\ncore id\t\t: %d\n\n'
                                    % (n, 0, n % 2) for n in range(4)))  # 2 cores, 4 threads
            self.assertEqual(run.physical_cores(str(path)), 2)
            path.write_text('processor\t: 0\n\n')  # a kernel that names no cores
            self.assertIsNone(run.physical_cores(str(path)))
        self.assertIsNone(run.physical_cores('/nonexistent/cpuinfo'))
        with mock.patch.object(run, 'JOBS', 8):
            for cores, words in ((2, ['-j', '2']), (16, ['-j', '8']), (None, [])):
                with mock.patch.object(run, 'physical_cores', lambda cores=cores: cores):
                    self.assertEqual(run.ctest_jobs(), words)


if __name__ == '__main__':
    unittest.main()
