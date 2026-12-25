"""tools/mutate/estimate.py and times.py: the oracle kinds and the cost `--list` and
`--estimate` print, from a fixture tree's ctest cost file and recorded times."""
import importlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]


def load(name):
    """tools/mutate/NAME, imported by path under the package name vtr_mutate (a plain
    `mutate` could be another tool's module in one discover run)."""
    if 'vtr_mutate' not in sys.modules:
        s = importlib.util.spec_from_file_location(
            'vtr_mutate', TOOLS / 'mutate' / '__init__.py',
            submodule_search_locations=[str(TOOLS / 'mutate')])
        pkg = importlib.util.module_from_spec(s)
        sys.modules['vtr_mutate'] = pkg
        s.loader.exec_module(pkg)
    return importlib.import_module('vtr_mutate.' + name)


apply = load('apply')
estimate = load('estimate')
times = load('times')


def tests(preset):
    # host_test is a harness binary, lab_test a script; a preset it cannot read is None.
    if preset == 'linux-asan':
        return None
    return {'host_test': ['a.cpp'], 'lab_test': None}


class Kind(unittest.TestCase):
    def test_kinds(self):
        self.assertEqual(estimate.kind({'cmd': 'true'}, 'linux-gcc', tests), 'cmd')
        self.assertEqual(estimate.kind({'test': 'host_test'}, 'linux-gcc', tests), 'host')
        self.assertEqual(estimate.kind({'test': 'lab_test'}, 'linux-gcc', tests), 'image')
        self.assertEqual(estimate.kind({'test': 'host_test,lab_test'}, 'linux-gcc', tests),
                         'image')
        self.assertEqual(estimate.kind({'test': 'host_test', 'preset': 'kvm-x86_64'},
                                       'linux-gcc', tests), 'image')
        self.assertEqual(estimate.kind({'test': 'host_test'}, 'qemu-aarch64', tests), 'image')
        # An unknown name, or a preset it cannot read: a host test.
        self.assertEqual(estimate.kind({'test': 'gone'}, 'linux-gcc', tests), 'host')
        self.assertEqual(estimate.kind({'test': 'lab_test'}, 'linux-asan', tests), 'host')


class Cost(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        d = Path(self.dir.name, 'build', 'linux-gcc', 'Testing', 'Temporary')
        d.mkdir(parents=True)
        (d / 'CTestCostData.txt').write_text('host_test 4 2.5\nlab_test 1 40\nbad x y\n'
                                             '---\nfailed_test\n')
        self.tree = apply.Tree(self.dir.name, os.path.join(self.dir.name, 'save'))
        self.load = 0.0
        p = mock.patch.object(estimate.os, 'getloadavg', lambda: (self.load, 0, 0))
        p.start()
        self.addCleanup(p.stop)

    def tearDown(self):
        self.dir.cleanup()

    def test_ctest_costs_read_the_averages_and_not_the_failed_list(self):
        self.assertEqual(estimate.ctest_costs(self.dir.name, 'linux-gcc'),
                         {'host_test': 2.5, 'lab_test': 40.0})
        self.assertEqual(estimate.ctest_costs(self.dir.name, 'linux-clang'), {})

    def test_summary_counts_kinds_and_adds_each_oracle_s_baseline(self):
        host = {'file': 'a.cpp', 'test': 'host_test'}
        groups = [('a.json', [(0, host), (1, dict(host, why='same oracle')),
                              (2, {'file': 'a.py', 'cmd': 'true'})]),
                  ('b.json', [(0, {'file': 'a.cpp', 'test': 'lab_test'})])]
        lines, whole = estimate.summary(groups, 'linux-gcc', tests, self.tree)
        # Nothing was timed, so GUESS. a, low: two C++ compiles 0.2, mutants 2 + 2 (the test's
        # 2.5 s in ctest) + 0.3,
        # baselines 2.5 * 0.8 (ctest's) + 0.3; high: 10.1, 20 + 20 + 10, 2 + 2.5 * 1.3, 10.
        self.assertEqual(lines[0], 'mutate: a.json: 3 entries (cmd 1, host 2), 2 oracle(s), '
                                   '7 to 75 s (0 of 3 entries measured, 3 guessed)')
        # b: the 40 s ctest measured, in the mutant's run and the baseline's.
        self.assertEqual(lines[1], 'mutate: b.json: 1 entry (image 1), 1 oracle(s), 64 s to '
                                   '4 min, first builds up to 2 min more (0 of 1 entries '
                                   'measured, 1 guessed)')
        # The whole, and the tool's own part once: 1 to 15.
        self.assertEqual(lines[2], 'mutate: estimate: 2 spec(s), 4 entries, 72 s to 6 min, '
                                   'first builds up to 2 min more (0 of 4 entries measured, '
                                   '4 guessed)')
        self.assertAlmostEqual(whole.low, 71.9)
        lines = estimate.summary(groups[:1], 'linux-gcc', tests, self.tree)[0]
        self.assertEqual(len(lines), 1)
        self.assertIn(' 8 to 90 s ', lines[0])
        # Nothing selected takes nothing.
        self.assertEqual(estimate.summary([('a', [])], 'linux-gcc', tests, self.tree)[1].high, 0)

    def record(self, *runs, own=0, since=None):
        """Records (entry, [baseline seconds, ...], [mutant seconds, ...], build seconds), and
        that the run took `own` seconds more than they add up to."""
        log = times.Recorder(self.tree, 'linux-gcc',
                             lambda m: estimate.kind(m, 'linux-gcc', tests))
        for m, base, mutants, built in runs:
            for s in base:
                log.baseline(m, s, '[ok] build linux-gcc x (%.1f s)\n[ok] test x (1.0 s)\n'
                             % built)
            for s in mutants:
                log.mutant(m, s)
            log.compile(m, 1)
        if own:
            parts = sum(sum(base) + sum(mutants) + 1 for _, base, mutants, _ in runs)
            log.whole([m for m, *_ in runs], since, parts + own)
        log.save()

    def cost(self, *entries, **kw):
        return estimate.summary([('s', [(0, m) for m in entries])], 'linux-gcc', tests,
                                self.tree, **kw)[1]

    def test_what_a_run_likely_takes_is_the_middle_of_what_was_measured(self):
        m = {'file': 'a.py', 'cmd': 'x'}
        self.record((m, [10], [100], 0), own=2)
        # A mutant of 80 to 130 s twice, the baseline of 8 to 13 s once, and the low ends of
        # two compiles of 1 s and of the tool's 2 s.
        self.assertAlmostEqual(self.cost(m, m).likely, 2 * 105 + 10.5 + 2 * 0.8 + 1.6)
        # What was not timed counts with its low end; the load changes nothing.
        other = {'file': 'b.sh', 'cmd': 'y'}
        self.load = 1000.0
        guess = estimate.GUESS
        self.assertAlmostEqual(self.cost(other).likely, guess['mutant cmd'][0]
                               + guess['run cmd'][0] + 1.6)

    def test_a_part_ends_before_the_entry_that_passes_the_limit(self):
        def of(name, n):
            return name, [(i, {'file': 'a.sh', 'cmd': '%s %d' % (name, i)}) for i in range(n)]
        a, b = of('a', 2), of('b', 3)
        self.record(*[(m, [1], [100], 0) for _, sel in (a, b) for _, m in sel], own=40)

        def part(limit, load=0):
            whole, some = estimate.part([a, b], 'linux-gcc', tests, self.tree, limit, load=load)
            return [n for n, _ in whole], [i for i, _ in some]
        # Each entry: 105 s, 1.05 s of baseline and as much of a compile; the tool 42 s once.
        self.assertEqual(part(140), ([], []))
        self.assertEqual(part(160), ([], [0]))
        self.assertEqual(part(270), (['a'], []))
        self.assertEqual(part(370), (['a'], [0]))
        self.assertEqual(part(600), (['a', 'b'], []))
        # At a load of the machine's threads the high end is 2.5 times as long.
        self.assertEqual(part(300, os.cpu_count()), ([], [0]))

    def test_measured_times_replace_the_guesses(self):
        m = {'file': 'a.cpp', 'test': 'host_test'}
        self.record((m, [50, 60], [4, 6], 40), own=5)
        t = self.cost(m, m)
        # Two compiles of 1 s, two mutants of 4 to 6 s, one baseline whose build is apart but
        # for the 6 s of a mutant's at most, and the tool's own 5 s.
        self.assertAlmostEqual(t.low, (2 * 1 + 2 * 4 + 10 + 5) * 0.8)
        self.assertAlmostEqual(t.high, (2 * 1 + 2 * 6 + 20 + 6 + 5) * 1.3)
        self.assertAlmostEqual(t.builds, (40 - 6) * 1.3)
        self.assertTrue(t.text().endswith('(measured)'), t.text())
        self.assertAlmostEqual(self.cost(m, baseline=False).low, (1 + 4 + 5) * 0.8)

    def test_a_build_no_longer_than_a_mutant_s_is_in_the_range(self):
        m = {'file': 'a.cpp', 'test': 'host_test'}
        self.record((m, [5], [6], 2), own=5)
        t = self.cost(m)
        self.assertAlmostEqual(t.low, (1 + 6 + 3 + 2 + 5) * 0.8)
        self.assertAlmostEqual(t.high, (1 + 6 + 3 + 2 + 5) * 1.3)
        self.assertEqual(t.builds, 0)

    def test_the_tool_s_own_part_is_that_of_runs_of_the_same_presets_and_choice(self):
        m, other = {'file': 'a.py', 'cmd': 'true'}, {'file': 'a.cpp', 'test': 'host_test'}
        self.record((m, [10], [1], 0), own=20)
        alone = (1 + 1 + 10) * 0.8
        self.assertAlmostEqual(self.cost(m).low, alone + 20 * 0.8)
        self.assertAlmostEqual(self.cost(m, since='main').low, alone + 1)
        self.record((m, [10], [1], 0), own=40, since='main')
        self.assertAlmostEqual(self.cost(m, since='main').low, alone + 40 * 0.8)
        # A preset more is another key: a guess.
        self.assertAlmostEqual(self.cost(m, other).low,
                               self.cost(m).low - 20 * 0.8 + self.cost(other).low)

    def test_a_run_with_an_oracle_that_has_no_time_says_nothing_of_the_tool(self):
        m = {'file': 'a.py', 'cmd': 'true'}
        log = times.Recorder(self.tree, 'linux-gcc', lambda m: 'cmd')
        log.mutant(m, 1)
        log.untimed()
        log.whole([m], None, 300)
        log.save()
        self.assertEqual(times.known(self.tree)['tool'], {})

    def test_an_oracle_never_timed_takes_the_middle_of_its_kind(self):
        def cmd(i):
            return {'file': '%d.py' % i, 'cmd': 'test %d' % i}
        self.record(*[(cmd(i), [s], [s], 0) for i, s in enumerate((1, 2, 3, 4, 100))])
        t = self.cost(cmd(9))
        # Five are few: GUESS's ends where they are wider (0.3 and 10); the directory's
        # compiles took 1 s.
        self.assertAlmostEqual(t.low, 0.8 + 0.3 + 0.3 + 1)
        self.assertAlmostEqual(t.high, 1.3 + 10 + 10 + 15)
        self.assertIn('(0 of 1 entries measured, 1 from similar ones)', t.text())
        # Twelve speak for themselves: 2 to 4 s, less than GUESS says.
        self.record(*[(cmd(10 + i), [s], [s], 0)
                      for i, s in enumerate((1, 2, 3, 4, 4, 2, 3))])
        t = self.cost(cmd(99))
        self.assertAlmostEqual(t.low, 0.8 + 2 + 2 + 1)
        self.assertAlmostEqual(t.high, 1.3 + 4 + 4 + 15)
        # A kind with fewer than three timed oracles says nothing: a host test is a guess.
        self.record(({'file': 'b.cpp', 'test': 'host_test', 'filter': 'x'}, [9], [9], 0))
        self.assertIn('1 guessed', self.cost({'file': 'c.cpp', 'test': 'gone'}).text())

    def test_a_case_never_timed_takes_what_the_test_s_others_took(self):
        def case(name, test='host_test'):
            return {'file': 'a.cpp', 'test': test, 'filter': name}
        self.record((case('one'), [5], [4], 0), (case('two'), [7], [6], 0),
                    (case('x', 'host_test_more'), [90], [90], 0))
        t = self.cost(case('three'))
        self.assertAlmostEqual(t.low, (1 + 4 + 5) * 0.8 + 1)
        self.assertAlmostEqual(t.high, (1 + 6 + 7) * 1.3 + 15)
        self.assertIn('1 from similar ones', t.text())

    def test_ctest_s_time_of_a_whole_test_bounds_a_case_from_above_only(self):
        m = {'file': 'a.cpp', 'test': 'lab_test'}
        with mock.patch.object(estimate, 'kind', return_value='host'):
            whole, one = self.cost(m), self.cost(dict(m, filter='x'))
        self.assertAlmostEqual(whole.low - one.low, 40 * 0.8 * 2 - 0.5 - 0.2)
        self.assertGreater(one.high, 40 * 1.3)

    def test_a_compile_takes_what_its_component_s_files_took(self):
        def compiles(path, seconds):
            log = times.Recorder(self.tree, 'linux-gcc', lambda m: 'host')
            log.compile({'file': path}, seconds)
            log.save()
        costs = lambda: estimate.Costs(times.known(self.tree), 'linux-gcc', tests, '')
        near, far = {'file': 'libraries/a/x/src/b.hpp'}, {'file': 'libraries/a/y/b.hpp'}
        script = {'file': 'tools/x/a.py'}
        for i in range(3):
            compiles('tools/x/%d.py' % i, 0.05)
        # The scripts' checks say nothing of a C++ file's.
        self.assertEqual(costs().compile(far), estimate.GUESS['compile c'])
        self.assertAlmostEqual(costs().compile(script)[1], 0.05 * 1.3)
        for i, seconds in enumerate((3, 4, 9)):
            compiles('libraries/a/x/%d.hpp' % i, seconds)
        low, high = costs().compile(near)
        self.assertAlmostEqual(low, 3 * 0.8)
        self.assertAlmostEqual(high, 9 * 1.3)
        self.assertEqual(costs().compile(far), (0.1, 9))
        self.assertEqual(costs().compile(dict(near, preset='linux-clang')), (0.1, 9))
        self.assertEqual(costs().compile({'file': 'a.cmake'}), (0, 0))

    def test_the_load_raises_the_high_end_and_is_said(self):
        m = {'file': 'a.cpp', 'test': 'host_test'}
        self.record((m, [10], [10], 0), own=10)
        self.assertIn('25 to 40 s (measured)', self.cost(m).text())
        with mock.patch.object(estimate.os, 'cpu_count', return_value=32):
            self.load = 32
            self.assertIn('25 to 101 s at a load of 32 (measured)', self.cost(m).text())
            self.load = 5  # less than half as long again: not said
            self.assertIn('25 to 50 s (measured)', self.cost(m).text())

    def test_the_cases_of_one_test_build_its_binary_once(self):
        case = [{'file': 'a.cpp', 'test': 'host_test', 'filter': f} for f in 'ab']
        self.assertEqual(self.cost(*case).builds, 30)
        self.assertEqual(self.cost(case[0], {'file': 'a.cpp', 'test': 'other_test'}).builds, 60)

    def test_a_baseline_shared_by_two_specs_counts_once(self):
        m = {'file': 'a.cpp', 'test': 'host_test'}
        self.record((m, [10], [1], 0))
        whole = estimate.summary([('a', [(0, m)]), ('b', [(0, m)])], 'linux-gcc', tests,
                                 self.tree)[1]
        self.assertAlmostEqual(whole.low, (1 + 1 + 10 + 1 + 1) * 0.8 + 1)

    def test_a_wrapper_of_a_built_binary_is_a_host_test(self):
        class Tables:
            def __call__(self, preset):
                return tests(preset)

            def wraps(self, preset):
                return {'lab_test': preset == 'linux-gcc'}
        self.assertEqual(estimate.kind({'test': 'lab_test'}, 'linux-gcc', Tables()), 'host')
        self.assertEqual(estimate.kind({'test': 'lab_test'}, 'linux-clang', Tables()), 'image')
        self.assertEqual(estimate.kind({'test': 'lab_test'}, 'kvm-x86_64', Tables()), 'image')

    def test_span_says_a_shared_unit_once(self):
        self.assertEqual(estimate.span(240, 540), '4 to 9 min')
        self.assertEqual(estimate.span(64, 240), '64 s to 4 min')
        self.assertEqual(estimate.span(5.1, 5.2), '5 s')

    def test_duration(self):
        self.assertEqual(estimate.duration(119.4), '119 s')
        self.assertEqual(estimate.duration(120), '2 min')
        self.assertEqual(estimate.duration(7199), '120 min')
        self.assertEqual(estimate.duration(9000), '2.5 h')


class Times(unittest.TestCase):
    """The file of recorded times, in a repository of the test's own with a worktree."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.main, self.other = (os.path.join(self.dir.name, d) for d in ('main', 'other'))
        os.mkdir(self.main)
        for args in (['init', '-q', '-b', 'main'],
                     ['commit', '-q', '--allow-empty', '-m', 'base'],
                     ['worktree', 'add', '-q', '--detach', self.other]):
            subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                           cwd=self.main, check=True, capture_output=True)

    def tearDown(self):
        self.dir.cleanup()

    def record(self, root, **mutants):
        log = times.Recorder(apply.Tree(root), 'linux-gcc', lambda m: 'cmd')
        for cmd, values in mutants.items():
            for s in values:
                log.mutant({'cmd': cmd}, s)
        log.save()

    def test_another_worktree_s_times_fill_in_what_this_one_never_ran(self):
        self.record(self.main, a=[1], b=[2])
        self.record(self.other, b=[7])
        self.assertEqual(times.known(apply.Tree(self.other))['mutant'],
                         {'cmd a': [1], 'cmd b': [7]})
        # A run whose originals are elsewhere (a unit test's) reads only its own.
        apart = apply.Tree(self.other, os.path.join(self.dir.name, 'save'))
        self.assertEqual(times.known(apart)['mutant'], {})

    def test_the_last_eight_are_kept_and_a_broken_file_is_replaced(self):
        path = Path(times.path_of(apply.Tree(self.main).save))
        path.parent.mkdir(parents=True)
        for text in ('{"version": 1, "mutant": {"cm', '[]',
                     '{"version": 0, "mutant": {"cmd a": [9]}}'):
            path.write_text(text)
            self.assertEqual(times.read(str(path))['mutant'], {})
        self.record(self.main, a=range(5))
        self.record(self.main, a=range(5, 10))
        self.assertEqual(json.loads(path.read_text())['mutant'], {'cmd a': list(range(2, 10))})
        self.assertEqual([p.name for p in path.parent.iterdir()], ['times.json'])


if __name__ == '__main__':
    unittest.main()
