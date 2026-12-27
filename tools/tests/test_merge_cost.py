"""tools/merge_cost.py: how long the runs of `merge.py tests --run` take, by what the build trees
recorded, and the one preset of an application that changed. ninja, ctest and the CMake files
are stood in for. Mutations: tools/tests/merge_mutations.json."""
import contextlib
from pathlib import Path
import sys
import tempfile
import types
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import merge_cost  # noqa: E402

LABELS = {'app_test': ['sim'], 'app_week': ['sim', 'long'], 'app_time': ['quiet'], 'x': []}


class Application(unittest.TestCase):
    ALL = {'app_test', 'app_week', 'app_time'}

    def setUp(self):
        patch = mock.patch.object(merge_cost.cmake_tests, 'test_labels', return_value=LABELS)
        self.read = patch.start()
        self.addCleanup(patch.stop)

    def application(self, runs):
        return merge_cost.application('app', runs, merge_cost.labelled('/r'))

    def test_it_runs_on_asan_without_the_long_ones_and_the_rest_is_named(self):
        run = (['--component-set', 'app'], self.ALL)
        one, lines = self.application({'linux-clang': run, 'linux-asan': run, 'other': run})
        self.assertEqual(one, ('linux-asan', ['--component-set', 'app', '--without',
                                              'long,quiet,interop-runner'], {'app_test'}))
        self.assertEqual(lines, [
            '[note] app: an application, so only 1 tests on linux-asan. The rest, when the change '
            'needs it:',
            '    tools/check.py test -p linux-clang,other --component-set app --without '
            'long,quiet,interop-runner',
            '    tools/check.py test -p linux-clang app_time,app_week'])

    def test_without_a_test_on_asan_the_first_preset_that_has_one_runs_it(self):
        one, lines = self.application({'windows-clang': (['--like', 'app'], {'app_test'})})
        self.assertEqual((one[0], one[2], lines), ('windows-clang', {'app_test'}, []))

    def test_one_with_long_tests_alone_runs_nothing_and_says_so(self):
        one, lines = self.application({'linux-asan': (['--like', 'app'], {'app_week'})})
        self.assertIsNone(one)
        self.assertEqual(lines[1:], ['    tools/check.py test -p linux-asan app_week'])

    def test_the_labels_of_a_preset_are_read_once(self):
        left_out = merge_cost.labelled('/r')
        self.assertEqual(left_out('p'), {'app_week', 'app_time'})
        left_out('p')
        self.assertEqual(self.read.call_count, 1)


class Estimate(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = d.name
        self.steps = {}  # {target: the commands that ninja would run for it}
        self.changed = False  # whether a CMake file is newer than the tree

    def tree(self, preset, times, configured=True):
        at = Path(self.root, 'build', preset, 'Testing/Temporary')
        at.mkdir(parents=True)
        (at / 'CTestCostData.txt').write_text(
            ''.join('%s 1 %d\n' % t for t in times.items()) + '---\n')
        if configured:
            (at.parents[1] / 'build.ninja').write_text('')

    def commands(self, bdir, targets):
        if targets == ['build.ninja']:
            return ['cmake --regenerate-during-build'] if self.changed else []
        return [c for t in targets for c in self.steps.get(t, ())]

    def estimate(self, *runs, jobs=2):
        """The lines for RUNS, (preset, word, tests); a step costs 100 s, a test `t` is built
        by the target `t`."""
        names = {n for _, _, tests in runs for n in tests}
        tests = [{'name': n, 'command': [], 'properties': [
            {'name': 'LABELS', 'value': ['build-target:' + n]}]} for n in names]
        prices = types.SimpleNamespace(total=lambda steps: 100 * len(steps))
        with contextlib.ExitStack() as patches:
            for on, name, how in (
                    (merge_cost.cost, 'ninja_commands', {'side_effect': self.commands}),
                    (merge_cost.cost, 'tree_prices', {'return_value': prices}),
                    (merge_cost.tiers, 'listing', {'return_value': {'tests': tests}})):
                patches.enter_context(mock.patch.object(on, name, **how))
            return merge_cost.estimate(self.root, [(p, w, [], set(t)) for p, w, t in runs], jobs)

    def test_a_run_costs_its_build_and_its_tests_over_the_jobs(self):
        self.tree('p', {'a': 60, 'b': 40, 'c': 80})
        self.steps = {'a': ['s1', 's2'], 'b': ['s2']}
        # 200 s of steps and 100 s of tests at 2 jobs; then `b` is built and lasts 40 s.
        self.assertEqual(self.estimate(('p', 'ab', 'ab'), ('p', 'b', 'b')), [
            'estimate: p 3 min; side by side, the longest says when all are done'])
        self.assertIn('p 80 s', self.estimate(('p', 'c', 'c'))[0])  # no shorter than its test

    def test_a_run_over_five_minutes_is_named(self):
        self.tree('p', {'a': 300, 'b': 102})
        self.tree('q', {'b': 300})
        self.steps = {'a': ['s1', 's2', 's3', 's4']}
        self.assertEqual(self.estimate(('p', 'app', 'ab'), ('q', 'x', 'b')), [
            'estimate: p 8 min, q 5 min; side by side, the longest says when all are done',
            '[note] over 5 minutes: p app, about 8 min (2 tests 5 min, their build 3 min)'])

    def test_what_another_preset_timed_stands_for_a_test_new_here(self):
        self.tree('p', {'a': 10})
        self.tree('q', {'a': 200, 'b': 50})  # `a` has a time of p's own
        self.tree('r', {'b': 80})
        self.assertEqual(self.estimate(('p', 'x', 'ab')), [
            'estimate: p 80 s; side by side, the longest says when all are done'])

    def test_what_it_cannot_know_is_said(self):
        self.tree('p', {'a': 10}, configured=False)
        self.assertEqual(self.estimate(('p', 'x', 'an'))[1:], [
            '[note] p: it is not configured here, so its build is not in the estimate',
            '[note] p: 1 of 2 tests were never timed in this checkout, so it can take much longer'])
        self.tree('q', {'a': 10})
        self.changed = True
        self.assertEqual(self.estimate(('q', 'x', 'a'))[1:], [
            '[note] q: CMake files changed since it was configured, so its build is not in the '
            'estimate'])

    def test_one_run_takes_from_other_checkouts_what_this_one_never_timed(self):
        self.tree('p', {'a': 10})
        here, self.root = self.root, self.root + '/other'
        self.tree('p', {'a': 500, 'b': 90})
        self.tree('q', {'c': 500})
        there, self.root = self.root, here
        with mock.patch.object(merge_cost.cost, 'ninja_commands', side_effect=self.commands), \
                mock.patch.object(merge_cost.cost, 'tree_prices'), \
                mock.patch.object(merge_cost.tiers, 'listing', return_value={'tests': []}):
            self.assertEqual(merge_cost.one_run(here, 'p', ['a', 'b'], 1, []), (0, 20, 1))
            self.assertEqual(merge_cost.one_run(here, 'p', ['b', 'a'], 1, [there]), (0, 100, 0))
            self.assertEqual(merge_cost.one_run(here, 'p', ['a', 'c'], 1, [there])[2], 1)

    def test_no_run_has_no_estimate(self):
        self.assertEqual(self.estimate(), [])


if __name__ == '__main__':
    unittest.main()
