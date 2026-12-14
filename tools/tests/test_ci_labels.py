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
        self.assertEqual(run.selection('linux-tsan'), dict(run.PRESETS)['linux-tsan'])
        self.assertEqual(run.selection('linux-fuzz'), run.DEFAULT_SELECT)
        ci = (Path(__file__).resolve().parents[1] / 'ci.sh').read_text()
        self.assertIn('tools/ci/run.py ctest "$preset"', ci)
        self.assertNotIn("ctest --preset \"$preset\" -", ci)


class EmptySelections(unittest.TestCase):
    """A selection that lists no test fails, in `run.py ctest` and in a tier's stage."""

    def setUp(self):
        self.saved = run.subprocess.run, run.stage_build, run.test_units, run.LOGS
        self.logs = tempfile.TemporaryDirectory()
        run.LOGS = self.logs.name  # a stage truncates its log: never the checkout's
        self.calls = []

    def tearDown(self):
        run.subprocess.run, run.stage_build, run.test_units, run.LOGS = self.saved
        self.logs.cleanup()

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
        self.assertEqual(self.calls[-1], ['ctest', '--preset', 'linux-tsan', '--no-tests=error'] +
                         run.selection('linux-tsan'))

    def test_a_stage_whose_selection_lists_no_test_fails(self):
        run.stage_build = lambda *a, **k: None
        run.test_units = lambda preset, select: []
        self.assertIn('matches no test', run.stage_preset('linux-tsan', ['-R', 'x'],
                                                          run.Deadline(60), True))
        r = run.stage_preset('linux-tsan', ['-R', 'x'], run.Deadline(60), False)
        self.assertEqual(r.state, 'FAIL')


if __name__ == '__main__':
    unittest.main()
