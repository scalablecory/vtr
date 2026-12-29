"""tools/gate_record.py and what `check.py gate` does with it: a component is not tested again
while everything its tests were built from is the same, the time a gate says it will take, the
files its formatter rewrote and the skips known on a machine, both on its last line. On a small
repository with a real ninja and ctest. Mutations: tools/tests/gate_record_mutations.json."""
import argparse
import contextlib
import io
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import MagicMock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import check  # noqa: E402
import gate  # noqa: E402
import gate_fakes  # noqa: E402
import gate_price  # noqa: E402
import gate_progress  # noqa: E402
import gate_record  # noqa: E402

gate.deps_passed.passed = lambda root: None  # not what ran in this checkout
Memory = gate.Memory
FACTOR = gate_price.factor  # Estimate's tests put 1 in its place, but for those of itself
A, B, C, S = ('libraries/core/' + n for n in 'abcs')
FILES = {
    '.gitignore': 'build/\n*.local\n',
    'README.md': 'words\n',
    'plan/tools.md': 'words\n',
    'tools/t.py': 'x = 1\n',
    'cmake/vtr.cmake': '# helpers\n',
    A + '/CMakeLists.txt': 'vtr_library(NAME a)\n',
    A + '/tests/a_test.cpp': 'int a;\n',
    A + '/tests/run.py': 'DATA = "%s/data.txt"\n' % S,
    A + '/benchmarks/a_bench.cpp': 'int bench;\n',
    B + '/CMakeLists.txt': 'vtr_library(NAME b)\n',
    B + '/include/b.hpp': 'int b;\n',
    C + '/CMakeLists.txt': 'vtr_library(NAME c)\n',
    C + '/src/c.cpp': 'int c;\n',
    S + '/CMakeLists.txt': 'vtr_library(NAME s)\n',
    S + '/data.txt': 'data\n',
}
NINJA = '''rule cc
  command = cp $in $out && echo "$out: $in $more" > $out.d
  depfile = $out.d
  deps = gcc
rule link
  command = cat $in > $out
build vtr/a/a_test.o: cc ROOT/libraries/core/a/tests/a_test.cpp
  more = ROOT/libraries/core/b/include/b.hpp
build vtr/a/a_bench.o: cc ROOT/libraries/core/a/benchmarks/a_bench.cpp
  more = ROOT/libraries/core/c/src/c.cpp
build a_test: link vtr/a/a_test.o
build a_bench: link vtr/a/a_bench.o
build vtr/a/all: phony a_test a_bench
'''


class Repository(unittest.TestCase):
    def setUp(self):
        super().setUp()
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = os.path.realpath(d.name)
        for path, text in FILES.items():
            self.write(path, text)
        self.build = self.root + '/build/p'
        self.write('build/p/build.ninja', NINJA.replace('ROOT', self.root))
        self.write('build/p/CTestTestfile.cmake',
                   'add_test(a_test "/bin/sh" "%s/vtr/a/a_test")\n'
                   'add_test(other "/bin/sh" "--data=%s/%s/x")\n' % (
                       self.build, self.root, C))
        self.run_('git', 'init', '-q')
        self.run_('git', 'add', '-A')
        self.run_('ninja', '-C', 'build/p', 'a_test')

    def write(self, path, text):
        p = Path(self.root, path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)

    def run_(self, *cmd):
        subprocess.run(cmd, cwd=self.root, capture_output=True, text=True, check=True)

    def tree(self):
        return gate_record.Tree(self.root, {'a': A, 'b': B, 'c': C, 's': S})


class WhatAComponentIsBuiltFrom(Repository):
    def of(self, *tests, whole=None):
        return self.tree().of_build(self.build, ['a_test'], tests, whole)

    def test_the_directories_of_the_headers_its_objects_included(self):
        self.assertEqual(self.of('a_test'), {A, B})

    def test_what_the_commands_of_its_tests_name(self):
        self.assertEqual(self.of('a_test', 'other'), {A, B, C})

    def test_a_benchmark_counts_once_it_is_built_with_its_headers(self):
        self.assertEqual(self.of('a_test', whole='vtr/a/all'), {A, B})
        self.run_('ninja', '-C', 'build/p', 'a_bench')
        self.assertEqual(self.of('a_test', whole='vtr/a/all'), {A, B, C})

    def test_a_test_that_is_not_built_is_not_told(self):
        with self.assertRaises(gate_record.proven.Unreadable):
            self.tree().of_build(self.build, ['a_bench'])

    def test_what_a_script_in_them_has_the_path_of(self):
        self.assertEqual(self.tree().directories(A, {B}), [A, B, S])

    def test_a_path_in_a_comment_of_a_script_does_not_count(self):
        self.write(A + '/tests/run.py', '# see %s/data.txt\n' % S)
        self.assertEqual(self.tree().directories(A, {B}), [A, B])


class Digest(Repository):
    DIRS = [A, B, S]

    def changes(self, change):
        before = self.tree().digest(self.DIRS)
        self.assertEqual(before, self.tree().digest(self.DIRS))
        change()
        return self.tree().digest(self.DIRS) != before

    def test_each_file_that_can_change_the_result_changes_it(self):
        for path in (A + '/tests/a_test.cpp', B + '/include/b.hpp', S + '/data.txt',
                     'tools/t.py', 'cmake/vtr.cmake', C + '/CMakeLists.txt',
                     B + '/new.hpp', 'new.txt', B + '/ignored.local', 'tools/data.local'):
            with self.subTest(path):
                self.assertTrue(self.changes(lambda p=path: self.write(p, 'changed\n')))

    def test_a_deleted_file_and_a_file_s_mode_change_it(self):
        self.assertTrue(self.changes(lambda: os.chmod(self.root + '/tools/t.py', 0o755)))
        self.assertTrue(self.changes(lambda: os.remove(self.root + '/' + S + '/data.txt')))

    def test_another_component_and_the_documents_do_not(self):
        for path in (C + '/src/c.cpp', 'plan/tools.md', 'README.md', C + '/x.local'):
            with self.subTest(path):
                self.assertFalse(self.changes(lambda p=path: self.write(p, 'changed\n')))

    def test_the_environment_changes_it_but_not_the_number_of_jobs(self):
        now = gate_record.machine()
        for name, same in (('CMAKE_BUILD_PARALLEL_LEVEL', True), ('CTEST_X', False)):
            with patch.dict(os.environ, {name: '4'}):
                self.assertEqual(gate_record.machine() == now, same, name)

    def test_the_machine_changes_it(self):
        before = self.tree().digest(self.DIRS)
        with patch.object(gate_record, 'machine', return_value=['another']):
            self.assertNotEqual(self.tree().digest(self.DIRS), before)
        now = gate_record.machine()
        with patch.object(gate_record.shutil, 'which', return_value='/bin/sh'):
            self.assertNotEqual(gate_record.machine(), now)


class Passed(Repository):
    NOW = 1_000_000

    def record(self, **steps):
        start = self.tree()
        return gate_record.record(start, 'a', A, steps or {'tests p': {B}}, start, self.NOW)

    def passed(self, steps=('tests p',), later=10, env=()):
        return gate_record.passed(self.tree(), 'a', list(steps), self.NOW + later, dict(env))

    def test_it_holds_until_a_file_changes(self):
        self.assertIsNone(self.passed())
        self.assertEqual(self.record(), ['tests p'])
        self.assertIsNotNone(self.passed())
        self.write(C + '/src/c.cpp', 'changed\n')
        self.assertIsNotNone(self.passed())
        self.write(B + '/include/b.hpp', 'changed\n')
        self.assertIsNone(self.passed())
        self.write(B + '/include/b.hpp', FILES[B + '/include/b.hpp'])
        self.assertIsNotNone(self.passed())

    def test_another_build_option_or_no_build_tree_runs_it_again(self):
        cache = 'CMAKE_CXX_FLAGS:STRING=%s\nVTR_X:BOOL=ON\nOTHER:PATH=%s\n'
        self.write('build/p/CMakeCache.txt', cache % ('', self.root))
        self.record()
        self.write('build/p/CMakeCache.txt', cache % ('', '/elsewhere'))
        self.assertIsNotNone(self.passed())
        self.write('build/p/CMakeCache.txt', cache % ('-O0', self.root))
        self.assertIsNone(self.passed())
        os.remove(self.root + '/build/p/CMakeCache.txt')
        self.assertIsNone(self.passed())

    def test_a_pass_in_another_checkout_counts_while_its_files_are_the_same(self):
        self.write('build/p/CMakeCache.txt', 'VTR_ROOT:PATH=%s/x\n' % self.root)
        other = self.root + '-other'
        self.addCleanup(shutil.rmtree, other, True)
        shutil.copytree(self.root, other)
        self.write('build/p/CMakeCache.txt', 'VTR_ROOT:PATH=%s/x\n' % other)
        os.replace(self.root + '/build/p/CMakeCache.txt', other + '/build/p/CMakeCache.txt')
        self.write('build/p/CMakeCache.txt', 'VTR_ROOT:PATH=%s/x\n' % self.root)
        there = gate_record.Tree(other, {'a': A, 'b': B, 'c': C, 's': S})
        gate_record.record(there, 'a', A, {'tests p': {B}, 'standalone': {B}}, there, self.NOW,
                           {'tests p': ['a_test', 'late'], 'standalone': ['a_test']})

        def gated(wanted=None, later=10, env=()):
            return gate_record.gated(self.tree(), wanted or {'p': {'a_test', 'x'}},
                                     [self.root, other], self.NOW + later, dict(env))
        self.assertEqual(gated(), {'p': {'a_test': other}})
        self.assertEqual(gated({'q': {'a_test'}}), {})
        self.assertEqual(gated(env={'CI': 'true'}), {})
        self.assertEqual(gated(later=gate_record.A_WEEK), {})
        self.write(B + '/include/b.hpp', '// changed\n')
        self.assertEqual(gated(), {})

    def test_every_step_must_have_passed(self):
        self.record()
        self.assertIsNone(self.passed(['tests p', 'standalone']))
        self.assertIsNone(self.passed([]))
        self.record(standalone={C})
        self.assertIsNotNone(self.passed(['tests p', 'standalone']))
        self.write(C + '/src/c.cpp', 'changed\n')
        self.assertIsNone(self.passed(['tests p', 'standalone']))

    def test_not_after_a_week_nor_in_ci(self):
        self.record()
        self.assertIsNotNone(self.passed(later=gate_record.A_WEEK - 1))
        self.assertIsNone(self.passed(later=gate_record.A_WEEK))
        self.assertIsNone(self.passed(env={'CI': 'true'}))
        self.assertIsNone(self.passed(env={'GITHUB_ACTIONS': 'true'}))

    def test_a_file_edited_while_the_gate_ran_leaves_no_record(self):
        start = self.tree()
        self.write(B + '/include/b.hpp', 'edited\n')
        self.assertEqual(gate_record.record(self.tree(), 'a', A, {'tests p': {B}}, start,
                                            self.NOW), [])
        self.assertIsNone(self.passed())

    def test_a_record_that_cannot_be_read_is_none(self):
        self.record()
        self.write('build/gate/passed.json', '{"a": ')
        self.assertIsNone(self.passed())


class Remembered(Repository):
    """gate.Memory: which steps a component needs, and which passed."""

    def memory(self, steps=(('tests', 'p'), ('release', None), ('standalone', None)),
               why=None, force=False, interop='a reason', cdir=A):
        for target, name, value in (
                (gate, 'ROOT', self.root), (gate, 'changed_since_main', lambda *_: set()),
                (gate, 'standalone_inputs', lambda *_: set()),
                (gate.gate_reach, 'standalone_why', lambda *_: why),
                (gate.gate_reach, 'interop_left_out', lambda *_: interop),
                (check, 'components', lambda: [(n, 'libraries/core/' + n, [], n)
                                               for n in 'abcs'])):
            one = patch.object(target, name, value)
            one.start()
            self.addCleanup(one.stop)
        return Memory({'a': list(steps)}, {'a': cdir}, force)

    TESTS = {'tests p': ('build/p', ['a_test'], ['a_test'])}

    def keep(self, memory, **more):
        built = self.TESTS | more
        memory.keep('a', {s: (os.path.join(self.root, b), t, n)
                          for s, (b, t, n) in built.items()})

    def test_what_passed_is_not_run_again(self):
        memory = self.memory()
        self.assertEqual(memory.unchanged(), {})
        self.keep(memory)
        self.assertEqual(list(memory.unchanged()), ['a'])
        self.write(B + '/include/b.hpp', 'changed\n')
        self.assertEqual(memory.unchanged(), {})

    def test_a_standalone_build_that_would_run_must_have_passed(self):
        self.keep(self.memory())
        self.assertEqual(self.memory(why='a file changed').unchanged(), {})
        self.assertEqual(self.memory(force=True).unchanged(), {})
        memory = self.memory(why='a file changed')
        self.keep(memory, standalone=('build/p', ['a_test'], []))
        self.assertEqual(list(memory.unchanged()), ['a'])

    def test_a_standalone_build_has_no_target_of_the_component_s_directory(self):
        self.write('build/s/build.ninja', NINJA.replace('ROOT', self.root).replace(
            'vtr/a/all', 'all_of_it'))
        self.write('build/s/CTestTestfile.cmake', '')
        self.run_('ninja', '-C', 'build/s', 'a_test')
        memory = self.memory(why='a file changed')
        self.keep(memory, standalone=('build/s', ['a_test'], []))
        self.assertEqual(list(memory.unchanged()), ['a'])

    def test_a_pass_without_the_interop_runner_s_cases_does_not_stand_for_them(self):
        self.keep(self.memory())
        self.assertEqual(self.memory(interop=None).unchanged(), {})

    def test_a_step_whose_build_cannot_be_told_runs_again(self):
        memory = self.memory()
        memory.keep('a', {'tests p': (self.build, ['none'], ['a_test'])})
        self.assertEqual(memory.unchanged(), {})

    def test_what_changed_since_the_start_is_not_noted(self):
        memory = self.memory()
        self.write(B + '/include/b.hpp', 'edited\n')
        self.keep(memory)
        self.assertEqual(memory.unchanged(), {})


class Estimate(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root, *self.others = (os.path.join(d.name, n) for n in 'abcdef')
        same = patch.object(gate_price, 'factor', return_value=1)
        self.same_machine = same.start()
        self.addCleanup(same.stop)

    def took(self, *times, root=None):
        gate_record.took(root or self.root, times)

    def sum(self, *steps):
        return gate_price.Times(self.root, self.others).sum(steps)

    def line(self, *steps):
        return gate_price.line(gate_price.Times(self.root, self.others), steps)

    def test_a_step_s_own_times_else_the_middle_one_of_its_kind(self):
        for secs in (10, 15, 30):
            self.took(('tests p a', secs), ('deps', 100))
        self.took(('tests p b', 50), ('tests q b', 900), ('link probe y', 70))
        self.assertEqual(self.sum('tests p a'), (10, 30, 15, []))
        self.assertEqual(self.sum('tests p c', 'deps'), (115, 115, 115, []))
        self.assertEqual(self.sum('release a', 'link probe x', 'deps'),
                         (100, 100, 100, ['release a', 'link probe x']))

    def test_what_this_checkout_never_ran_has_the_first_times_of_the_others(self):
        for root, secs in zip(self.others, (500, 40, 60, 50, 1)):
            self.took(('tests p a', secs), ('link probe x', 7), root=root)
            self.took(('tests p a', 2), root=root)  # warm by then
        self.assertEqual(self.sum('tests p a', 'link probe x'), (47, 67, 57, []))
        self.assertEqual(self.sum('tests p new'), (50, 50, 50, []))
        self.took(('deps', 3), ('lint', 4))
        self.assertEqual(self.line('deps', 'lint', 'tests p a', 'tests p new'), 'estimate: likely '
                         '107.0 s (97.0 s to 117.0 s) for 4 steps, 1 of them guessed from other '
                         'presets or components; 2 of them run here for the first time, which '
                         'has taken up to 4 times as long')
        # After its first, which held a build from nothing, the others' later ones.
        self.took(('tests p a', 90))
        self.assertEqual(self.sum('tests p a'), (2, 90, 2, []))
        self.took(('tests p a', 9), ('link probe x', 6))
        self.assertEqual(self.sum('tests p a', 'link probe x'), (15, 96, 55.5, []))
        for root in self.others:
            self.took(('link probe x', 8), root=root)
        self.assertEqual(self.sum('link probe x'), (6, 6, 6, []))

    def test_a_step_never_timed_is_priced_by_the_component_s_other_presets_first(self):
        self.took(('tests linux-asan slow', 536), ('tests linux-gcc slow', 400))
        self.took(('tests linux-gcc small', 12), ('tests linux-clang small', 16),
                  ('tests kvm-x86_64 small', 90), root=self.others[0])
        self.assertEqual(self.sum('tests linux-asan small')[2], 12)
        self.assertEqual(self.sum('tests qemu-aarch64 small')[2], 90)
        # A component of which nothing is known: the middle one of all, here and elsewhere.
        for root, secs in zip(self.others[1:], (5, 7)):
            self.took(('tests linux-asan other%d' % secs, secs), root=root)
        self.assertEqual(self.sum('tests linux-asan new')[2], 7)

    def test_the_others_are_the_repository_s_checkouts(self):
        with patch.object(gate_price.mutate_times, 'worktrees', return_value=self.others):
            self.took(('deps', 5), root=self.others[0])
            self.assertEqual(gate_price.Times(self.root).likely(['deps']), 5)
            # Records that are elsewhere are a test's: no checkout is asked.
            with patch.object(gate_record, 'WHERE', self.root), \
                    patch.object(gate_price.mutate_times, 'worktrees') as asked:
                gate_price.Times(self.root)
            asked.assert_not_called()

    def test_the_last_times_are_kept(self):
        for secs in range(1, 9):
            self.took(('deps', secs))
        self.assertEqual(self.sum('deps'), (4, 8, 6, []))

    def test_the_load_and_the_jobs_lie_beside_each_time(self):
        def beside():
            return gate_record.load(self.root, 'beside.json')['deps']
        with patch.object(os, 'sched_getaffinity', return_value=range(4)):  # of more, by taskset
            for asked, noted in (('2', 2), ('9', 4), (None, 4)):
                gate_record.took(self.root, [('deps', 1)], {'deps': 3.24}, {
                    'CMAKE_BUILD_PARALLEL_LEVEL': asked} if asked else {})
                self.assertEqual(beside()[-1], [3.2, noted])
        self.assertEqual(len(beside()), 3)
        for secs in range(9):
            self.took(('deps', secs))
        self.assertEqual(len(beside()), len(gate_record.load(self.root, 'times.json')['deps']))
        # A time that an older tool noted alone keeps its place.
        gate_record.save(self.root, 'times.json', {'deps': [5, 6]})
        gate_record.save(self.root, 'beside.json', {'deps': [[1, 1]]})
        self.took(('deps', 7))
        self.assertEqual(beside()[:2], [None, [1, 1]])

    def test_a_time_is_made_that_of_the_present_load_and_jobs(self):
        self.same_machine.side_effect = FACTOR
        env, other = {'CMAKE_BUILD_PARALLEL_LEVEL': '2'}, self.others[0]
        for root, loads in ((self.root, (8, 8)), (other, (48, 0))):
            for secs, load in zip((100, 10), loads):
                gate_record.took(root, [(s, secs) for s in ('tests p a', 'deps')],
                                 dict.fromkeys(('tests p a', 'deps'), load), env)
        for now, a, deps in (((4, '2'), (10, 100), (10, 100)), ((4, '1'), (10, 200), (10, 100)),
                             ((4, 4), (10, 50), (10, 100)), ((4, 99), (10, 25), (10, 100)),
                             ((4, 'x'), (10, 25), (10, 100)), ((32, '2'), (20, 200), (20, 200))):
            with patch.object(gate_price.os, 'cpu_count', return_value=16):
                times = gate_price.Times(self.root, [], now)
                others = gate_price.Times(self.root + '-new', [other], now)
            self.assertEqual((times.of('tests p a')[:2], times.of('deps')[:2]), (a, deps), now)
            # That one's first ran at three times what the processors can carry.
            self.assertAlmostEqual(others.likely(['deps']), deps[1] / 3)
        # An older tool's times have nothing beside them, and are taken as they are.
        gate_record.save(self.root, 'beside.json', {'deps': [[8, 2]]})
        times = gate_price.Times(self.root, [], (99999, 1))
        self.assertEqual(times.of('tests p a')[:2], (10, 100))
        self.assertGreater(times.of('deps')[0], 10)

    def test_the_lint_step_is_priced_by_its_own_jobs(self):
        def took(seconds, jobs):
            gate_record.took(self.root, [('lint', seconds), ('deps', seconds)],
                             env={'VTR_TIDY_JOBS': jobs})
        gate_record.took(self.root, [('lint', 50)])
        gate_record.save(self.root, 'tidy.json', {})  # an older tool's: taken as it is
        took(100, '4')
        took(30, '8')

        def of(step, jobs):
            return gate_price.Times(self.root, [], (0, 1), jobs).own[step]
        self.assertEqual(of('lint', 4), [50, 100, 60])
        self.assertEqual(of('lint', 2), [50, 200, 120])
        self.assertEqual(of('deps', 2), [100, 30])
        self.took(('lint', 1), root=self.others[0])  # with those of this process
        with patch.object(os, 'sched_getaffinity', return_value=range(2)), \
                patch.dict(os.environ, VTR_TIDY_JOBS=''):
            self.assertEqual(gate_price.Times(self.root, []).own['lint'], [50, 200, 120])

    def test_the_lint_step_keeps_to_the_limit_of_a_build(self):
        tidy = gate_price.processors.tidy_jobs
        with patch.object(os, 'sched_getaffinity', return_value=range(16)):
            self.assertEqual(tidy({}), 16)
            self.assertEqual(tidy({'CMAKE_BUILD_PARALLEL_LEVEL': '4'}), 4)
            self.assertEqual(tidy({'CMAKE_BUILD_PARALLEL_LEVEL': '4', 'VTR_TIDY_JOBS': '6'}), 6)

    def test_the_oldest_time_that_is_left_of_many_is_no_build_from_nothing(self):
        self.same_machine.side_effect = FACTOR
        for secs in range(10, 10 + gate_record.KEPT):
            gate_record.took(self.root, [('tests p a', secs)], {}, {
                'CMAKE_BUILD_PARALLEL_LEVEL': '8'})
        self.assertEqual(gate_price.Times(self.root, [], (0, 1)).of('tests p a')[1],
                         9 + gate_record.KEPT)

    def test_the_present_is_what_a_gate_notes(self):
        with patch.object(gate_price.os, 'getloadavg', return_value=(1, 2, 3)), \
                patch.object(os, 'sched_getaffinity', return_value=range(4)):
            for asked, jobs in (('3', 3), ('32', 4), ('x', 4)):
                self.assertEqual(gate_price.present({'CMAKE_BUILD_PARALLEL_LEVEL': asked}),
                                 (2, jobs))
            self.assertEqual(gate_price.present({}), (2, 4))
            self.took(('deps', 5))
            gate_price.Times(self.root)
        self.assertEqual(self.same_machine.call_args.args[1][0], 2)

    def test_the_line(self):
        self.assertIn('none, no step like these', self.line('deps'))
        self.took(('deps', 1100), ('lint', 100))
        self.assertEqual(self.line('deps', 'lint'), 'estimate: 20 min 00 s for 2 steps')
        self.assertEqual(self.line('deps', 'lint', 'release a'),
                         'estimate: 20 min 00 s for 3 steps, and release a, never timed')
        # The time of half the steps or fewer is not the gate's, unless it is too long already.
        self.assertEqual(self.line('deps', 'lint', 'release a', 'tests p a'),
                         'estimate: none, 2 of 4 steps were never timed: release a, tests p a')
        self.took(('precheck', 1))
        self.assertIn('20 min 01 s for 6 steps', self.line('deps', 'lint', 'precheck', 'release a',
                                                           'tests p a', 'standalone a'))

    def test_a_gate_over_the_limit_is_cut_by_components(self):
        self.took(('deps', 100), ('tests p a', 700), ('tests p b', 500), ('tests p c', 400))
        own = {n: ['tests p ' + n] for n in 'abc'}

        def over(*names):
            return gate_price.over(gate_price.Times(self.root, []),
                                   ['deps', *(s for n in names for s in own[n])],
                                   {n: own[n] for n in names})
        self.assertIsNone(over('a', 'c'))  # 1200 s are not over 20 minutes
        why, parts, alone = over('a', 'b', 'c')
        # Not a with c, which are as long as the limit: the load changes until somebody starts it.
        self.assertEqual((parts, alone), ([['a'], ['b', 'c']], []))
        self.assertEqual(why, 'likely over the 20 minutes for the end of a batch; the longest '
                              'steps: tests p a 11 min 40 s, tests p b 8 min 20 s, tests p c '
                              '6 min 40 s')
        # What fits alone, but for the room, is a part; what does not, is none.
        self.took(('tests p d', 1100), ('tests p e', 1101))
        own.update({n: ['tests p ' + n] for n in 'de'})
        self.assertEqual(over('d', 'e', 'c')[1:], ([['d'], ['c']], ['e']))

    def test_a_part_of_a_gate_is_one_that_starts(self):
        # Of the whole gate most steps ran here, so the likely time counts; of b and c none did.
        self.took(('deps', 100), *[('tests %s a' % p, 250) for p in 'pqrst'])
        self.took(('tests p b', 450), ('tests p c', 450), root=self.others[0])
        each = {'a': ['tests %s a' % p for p in 'pqrst'], 'b': ['tests p b'], 'c': ['tests p c']}

        def over(*names):
            return gate_price.over(gate_price.Times(self.root, self.others), [
                *(s for n in names for s in each[n])], {n: each[n] for n in names})
        _, parts, alone = over('a', 'b', 'c')
        self.assertIsNotNone(over('b', 'c'))
        self.assertEqual((parts, alone), ([['b'], ['c']], ['a']))
        for part in parts:
            self.assertIsNone(over(*part))

    def test_what_warm_built_elsewhere_is_no_price_of_a_build(self):
        other, third = self.others[:2]
        gate_record.save(other, 'warm.json', {'p': ['a']})
        self.took(('tests p a', 85), root=other)
        self.assertEqual(self.sum('tests p a'), (85, 85, 85, []))  # all that is known
        self.took(('tests q a', 226), root=third)
        self.assertEqual(self.sum('tests p a'), (226, 226, 226, []))  # that preset was built
        self.took(('tests q a', 20), root=other)
        self.took(('tests p a', 300), root=third)
        self.assertEqual(self.sum('tests p a'), (300, 300, 300, []))
        # With what the build took there, it is a price like the third's.
        gate_record.warmed(other, 'p', 'a', 200)
        self.assertEqual(self.sum('tests p a'), (285, 300, 292.5, []))
        # Built here by warm too, it takes what it took there.
        gate_record.save(self.root, 'warm.json', {'p': ['a']})
        self.assertEqual(self.sum('tests p a'), (85, 85, 85, []))

    def test_a_build_that_warm_made_is_priced_by_its_jobs_and_the_tests_after_it_are_not(self):
        self.same_machine.side_effect = FACTOR
        other, env = self.others[0], {'CMAKE_BUILD_PARALLEL_LEVEL': '4'}
        with patch.object(os, 'sched_getaffinity', return_value=range(8)), \
                patch.object(gate_price.os, 'getloadavg', return_value=(0, 0, 0)):
            gate_record.warmed(other, 'p', 'a', 200, env)
        gate_record.save(other, 'warm.json', {'p': ['a']})
        gate_record.took(other, [('tests p a', 85)], {}, env)
        self.assertEqual(gate_price.Times(self.root, [other], (0, 2)).likely(['tests p a']), 485)

    def test_a_gate_most_of_whose_steps_never_ran_here_goes_by_the_upper_estimate(self):
        self.took(('deps', 100))
        for root, secs in zip(self.others, (10, 300, 300, 300, 2000)):
            self.took(*[('tests p ' + n, secs) for n in 'abc'], root=root)
        each = {n: ['tests p ' + n] for n in 'abc'}
        steps = ['deps', *(s for own in each.values() for s in own)]

        def asked():
            times = gate_price.Times(self.root, self.others)
            return gate_price.line(times, steps), gate_price.over(times, steps, each), \
                gate_price.heaviest(times, steps, each)
        line, over, _ = asked()  # likely 1000 s, which is under the limit
        self.assertEqual(line, 'estimate: 16 min 40 s to 31 min 40 s for 4 steps, and the upper '
                               'one counts: 3 of them never ran here')
        self.assertEqual(over, (
            'most of its steps never ran here, so perhaps over the 20 minutes for the end of a '
            'batch; the longest steps: tests p a 10 min 00 s, tests p b 10 min 00 s, tests p c '
            '10 min 00 s', [['a'], ['b'], ['c']], []))
        # Two built by `check.py warm`: no longer most.
        gate_record.save(self.root, 'warm.json', {'p': ['a', 'b'], 'q': ['c']})
        line, over, _ = asked()
        self.assertTrue(line.startswith('estimate: 16 min 40 s for 4 steps; 3 of them run'), line)
        self.assertIsNone(over)
        gate_record.save(self.root, 'warm.json', {})
        for root in self.others:  # at most 850 s by what they took, and 1600 s by COLD
            self.took(*[('tests p ' + n, 250) for n in 'abc'] * 9, root=root)
        with patch.object(gate_price, 'LIMIT', 9999):
            self.assertEqual(asked()[2], 'a')

    def test_near_the_limit_the_component_that_weighs_most_is_known(self):
        self.took(('deps', 100), ('tests p a', 100), ('tests p b', 400), ('tests p b', 700))
        own = {n: ['tests p ' + n] for n in 'ab'}

        def heaviest(*names, steps=('deps', 'tests p a', 'tests p b')):
            return gate_price.heaviest(gate_price.Times(self.root, []), steps,
                                       {n: own[n] for n in names})
        self.assertIsNone(heaviest('a', 'b'))  # at most 900 s, likely less
        self.took(('lint', 1))
        steps = ('deps', 'lint', 'tests p a', 'tests p b')
        self.assertEqual(heaviest('a', 'b', steps=steps), 'b')
        self.assertIsNone(heaviest('b', steps=steps))


class Gate(gate_fakes.Alone):
    """cmd_gate with fakes for its steps: what is left out, and its last line."""

    OUT = {'pass': '1/1 Test #1: x ....   Passed    0.50 sec\n100% tests passed, 0 tests '
                   'failed out of 1\n',
           'known': '    Start 1: x\n1: SKIP: no fork\n1/1 Test #1: x ...***Skipped   0.50 sec\n'
                    '100% tests passed, 0 tests failed out of 1\n',
           'new': '    Start 1: x\n1: SKIP: no spoon\n1/1 Test #1: x ...***Skipped   0.50 sec\n'
                  '100% tests passed, 0 tests failed out of 1\n'}

    def gate(self, ctest='pass', same=(), ids=None, **kw):
        args = argparse.Namespace(component='a,b', presets='p', base='main', no_fix=False,
                                  only=None, keep_going=False)
        vars(args).update(kw)
        self.tested, self.kept = [], {}
        self.memory = MagicMock()
        self.memory.unchanged.side_effect = [dict.fromkeys(s, 'Mon 10:00') for s in same]
        self.memory.keep.side_effect = lambda n, built: self.kept.update({n: list(built)})
        gate.Memory.return_value = self.memory
        gate.file_ids.side_effect = ids

        def run(cmd, log, **_):
            if cmd[0] == 'ctest':
                return 0, self.OUT[ctest], 1.0
            return 0, '', 0.0

        def tests(preset, name, **_):
            self.tested.append(name)
            return [('x', '/b/x', [])], True
        out = io.StringIO()
        known = [{'test': '.', 'reason': 'no fork', 'why': 'no fork on this machine'}]
        with patch.object(check, 'cmd_lint', return_value=0), \
                patch.object(check, 'component_dir', side_effect=lambda n: 'examples/' + n), \
                patch.object(gate, 'gate_script', return_value=True), \
                patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(check, 'hosted_components', return_value=set()), \
                patch.object(check, 'component_tests', side_effect=tests), \
                patch.object(check, 'build', return_value=True), \
                patch.object(check, 'run', side_effect=run), \
                patch.object(gate, 'changed_since_main', return_value=set()), \
                patch.object(gate.known_skips, 'here', return_value=known), \
                contextlib.redirect_stdout(out):
            status = gate.cmd_gate(args)
        return status, out.getvalue().splitlines()

    def test_what_passed_on_these_files_is_not_tested_and_a_line_says_so(self):
        status, out = self.gate(same=[['a']])
        self.assertEqual((status, self.tested, self.kept), (0, ['b'], {'b': ['tests p']}))
        self.assertIn('[skip] a: its tests passed Mon 10:00 on these same files, and nothing '
                      'else they are built from changed since (--again runs them)', out)
        self.assertIn('all steps passed', out[-1])
        self.assertTrue(any('tests p b (step 4 of 4' in line for line in out), out)
        # Its release check still ran, with precheck's.
        self.assertEqual(self.prechecks.call_args.args[0], ['a', 'b'])

    def test_again_runs_them_and_only_some_steps_ask_no_record(self):
        self.gate(same=[['a']], again=True)
        self.assertEqual((self.tested, list(self.kept)), (['a', 'b'], ['a', 'b']))
        self.gate(same=[['a']], only='tests')
        self.assertEqual((self.tested, list(self.kept)), (['a', 'b'], ['a', 'b']))

    def test_a_failed_step_is_not_noted(self):
        self.gate('new', same=[[]])
        self.assertEqual(self.kept, {'a': [], 'b': []})

    def test_what_the_formatter_rewrote_is_tested_again_and_named_on_the_last_line(self):
        status, out = self.gate(same=[['a', 'b'], ['b']], ids=[
            {'x.cpp': 1, 'y.cpp': 1}, {'x.cpp': 2, 'y.cpp': 1}])
        self.assertEqual((status, self.tested), (0, ['a']))
        self.assertTrue(out[-1].endswith('; its formatter rewrote x.cpp: read and commit them'))
        self.assertTrue(any('tests p a (step 4 of 4' in line for line in out), out)
        self.assertNotIn('rewrote', self.gate(same=[[]])[1][-1])

    def test_a_gate_that_failed_only_by_known_skips_says_so_and_fails(self):
        status, out = self.gate('known', same=[[]])
        self.assertEqual((status, out[-1]), (1, (
            'gate a,b: FAILED only by skips known on this machine: x (no fork on this machine); '
            'every other test passed')))

    def test_a_skip_that_is_not_known_is_named_with_its_reason(self):
        status, out = self.gate('new', same=[[]])
        self.assertEqual((status, out[-1]), (1, (
            'gate a,b: FAILED only by skips, and these are not known here: x (no spoon)')))

    def test_another_failure_beside_the_skips_is_a_failure(self):
        with patch.object(gate, 'gate_component', side_effect=self.fails):
            status, out = self.gate('known', same=[[]])
        self.assertEqual((status, out[-1]), (1, 'gate a,b: FAILED'))

    @staticmethod
    def fails(n, cdir, presets, steps, force, failed, slowest, progress):
        if n == 'a':
            progress.skips.append(({'x': 'known'}, {}))
        failed.append('tests p')
        return False

    def test_the_times_of_the_steps_that_passed_are_kept(self):
        self.gate('new', same=[[]])
        times = gate_record.load(gate.ROOT, 'times.json')
        self.assertEqual(sorted(times), ['deps', 'lint', 'precheck'])
        self.gate(same=[[]])
        self.assertIn('tests p a', gate_record.load(gate.ROOT, 'times.json'))


    def test_one_that_likely_takes_too_long_runs_nothing_and_says_what_goes_on(self):
        gate_record.took(gate.ROOT, [('tests p a', 700), ('tests p b', 600)])
        argv = ['tools/check.py', 'gate', '--presets', 'p', 'a,b']
        with patch.object(sys, 'argv', argv), patch.object(gate_record, 'in_ci',
                                                           return_value=False) as ci:
            status, out = self.gate(same=[[]])
            self.assertEqual((status, self.tested), (check.DID_NOT_RUN, []))
            self.prechecks.assert_not_called()
            self.assertEqual(out[-6:], [
                '[REFUSED] gate: likely over the 20 minutes for the end of a batch; the longest '
                'steps: tests p a 11 min 40 s, tests p b 10 min 00 s, precheck 0.0 s:',
                '    tools/check.py gate --yes --presets p a,b',
                '  or a part that fits:', '    tools/check.py gate --presets p a',
                '  and then:', '    tools/check.py gate --presets p b'])
            # What passed on these files is no part of its price.
            self.assertEqual(self.gate(same=[['a']])[0], 0)
            dear = [('tests p a', 1300)] * 9  # again each time: a gate that ran keeps its own
            for asked, runs in (({}, False), ({'yes': True}, True)):
                gate_record.took(gate.ROOT, dear)
                status, out = self.gate(same=[[]], component='a', **asked)
                self.assertEqual((status, self.tested), (0, ['a']) if runs else (2, []))
                self.assertNotIn('or a part', ''.join(out))
                self.assertNotIn('which alone', ''.join(out))
            gate_record.took(gate.ROOT, dear)
            ci.return_value = True
            self.assertEqual(self.gate(same=[[]])[0], 0)

    def test_its_price_alone_runs_nothing_and_names_the_parts_that_fit(self):
        argv = ['tools/check.py', 'gate', '--presets', 'p', '--price', 'a,b']
        last = 'gate a,b: NOT RUN: --price asks for the time alone'
        with patch.object(sys, 'argv', argv), patch.object(gate_record, 'in_ci',
                                                           return_value=False):
            gate_record.took(gate.ROOT, [('tests p a', 700), ('tests p b', 5), ('lint', 0),
                                         ('deps', 0), ('precheck', 0)])
            status, out = self.gate(same=[[]], price=True)
            self.assertEqual((status, self.tested, self.kept, out[-1]), (0, [], {}, last))
            self.assertIn('estimate: 11 min 45 s for ', '\n'.join(out))
            gate_record.took(gate.ROOT, [('tests p a', 700), *[('tests p b', 1500)] * 9])
            status, out = self.gate(same=[[]], price=True)
            # Priced by another checkout's first time: `warm` makes it shorter.
            with patch.object(gate_price.Times, 'new', return_value={'tests p b'}):
                _, cold = self.gate(same=[[]], price=True, presets='p')
        self.assertEqual((status, self.tested, out[-1]), (0, [], last))
        self.prechecks.assert_not_called()
        self.assertIn('[note] without --yes this gate would refuse to run: likely over the 20 '
                      'minutes', '\n'.join(out))
        self.assertEqual(out[-5:-1], [
            '  or a part that fits:', '    tools/check.py gate --presets p a',
            '  and b, which alone may take over 20 minutes:',
            '    tools/check.py gate --presets p b --yes'])
        self.assertEqual(cold[-3:-1], [
            '  b is priced with builds from nothing; build it first, side by side:',
            '    tools/check.py warm b --presets p'])
        status, out = self.gate(same=[[]], price=True, yes=True)
        self.assertEqual((status, out), (check.DID_NOT_RUN, [
            '[FAIL] gate: nothing ran: --price runs nothing, which --yes cannot change']))

    def test_near_the_limit_it_runs_and_names_what_to_gate_first_next_time(self):
        note = '[note] it may take over 15 minutes. b weighs most (15 min 00 s): when nothing ' \
               'changes it any more, gate it before the end of the batch, beside your work on ' \
               'the rest: tools/check.py gate b --only lint,tests,release'
        with patch.object(gate_record, 'in_ci', return_value=False):
            for asked, said in (({}, True), ({'yes': True}, False), ({'only': 'tests'}, False),
                                ({'component': 'b'}, False)):
                gate_record.took(gate.ROOT, [('tests p a', 5), *[('tests p b', 900)] * 9])
                status, out = self.gate(same=[[]], **asked)
                self.assertEqual((status, note in out), (0, said), (asked, out))

    def test_the_price_leaves_out_what_a_check_will_leave_out(self):
        gate_record.took(gate.ROOT, [('deps', 1000), ('tests p a', 1), ('standalone a', 1100)])
        names = ['deps', 'tests p a', 'standalone a']

        def long(passed=None, why=None, force=False, only=None):
            out = io.StringIO()
            with patch.object(gate.deps_passed, 'passed', return_value=passed), \
                    patch.object(gate, 'changed_since_main', return_value=set()), \
                    patch.object(gate, 'standalone_inputs', return_value=set()), \
                    patch.object(gate_record, 'in_ci', return_value=False), \
                    patch.object(sys, 'argv', ['tools/check.py', 'gate', 'a']), \
                    patch.object(gate.gate_reach, 'standalone_why', return_value=why), \
                    contextlib.redirect_stdout(out):
                over = gate.too_long(argparse.Namespace(component='a', only=only), names,
                                     {'a': [('tests', 'p'), ('standalone', None)]}, force,
                                     {'a': 'libraries/a'}, {'a': names[1:]})
            return over, out.getvalue().splitlines()[0]
        self.assertEqual(long('12:34', None), (False, 'estimate: 1.0 s for 1 steps'))
        self.assertEqual(long(None, None), (False, 'estimate: 16 min 41 s for 2 steps'))
        self.assertEqual(long('12:34', 'x.cpp changed'),
                         (False, 'estimate: 18 min 21 s for 2 steps'))
        self.assertEqual(long('12:34', force=True)[1], 'estimate: 18 min 21 s for 2 steps')
        self.assertTrue(long(None, 'x.cpp changed')[0])
        self.assertTrue(long('12:34', 'x.cpp changed', only='deps,tests,standalone')[0])

    def test_a_green_gate_says_what_has_not_passed_on_windows(self):
        self.windows_note.return_value = '[note] windows'
        status, out = self.gate(same=[[]])
        self.assertEqual((status, out[-2]), (0, '[note] windows'))
        self.assertIn('all steps passed', out[-1])
        self.windows_note.assert_called_with({'a': 'examples/a', 'b': 'examples/b'})
        self.assertNotIn('[note] windows', self.gate('new', same=[[]])[1])
        self.assertNotIn('[note] windows', self.gate(same=[[]], only='release,lint')[1])


class WindowsAfterAGate(Repository):
    """windows_note over the record that class Memory writes: a fake for either hides that the two
    disagree about whose a file is."""

    def test_a_pass_that_a_gate_has_just_kept_is_one(self):
        self.write('platforms/host/include/h.hpp', 'int h;\n')  # a header set's, no component's
        where = {'root': self.root, 'components': [('a', A, None, None), ('b', B, None, None)]}
        with patch.object(gate, 'ROOT', where['root']), \
                patch.object(gate.gate_checks, 'ROOT', where['root']), \
                patch.object(gate_record, 'in_ci', return_value=False), \
                patch.object(gate.gate_checks, 'absent_here', return_value=False), \
                patch.object(gate.cmake_tests, 'test_dirs', return_value={'a_test': A}), \
                patch.object(gate.check, 'components', return_value=where['components']), \
                patch.object(gate.registry, 'header_sets', return_value=['h']), \
                patch.object(gate.registry, 'header_set',
                             side_effect={'h': ('platforms/host', 'b')}.get):
            memory = gate.Memory({'a': [('tests', 'windows-clang')]}, {'a': A}, False)
            self.assertIn('code: a;', gate.gate_checks.windows_note({'a': A}))
            memory.keep('a', {'tests windows-clang': (self.build, ['a_test'], ['a_test'])})
            self.assertIsNone(gate.gate_checks.windows_note({'a': A}))
            self.write(A + '/tests/a_test.cpp', 'int changed;\n')
            self.assertIn('code: a;', gate.gate_checks.windows_note({'a': A}))


class Windows(unittest.TestCase):
    """gate_checks.windows_note, with the tests that windows-clang registers and the passes
    given."""

    def note(self, passed=(), absent=False):
        asked = []

        def was(tree, name, steps):
            asked.extend(steps)
            return 'Mon' if (name, *steps) in passed else None
        with patch.object(gate.gate_checks, 'absent_here', return_value=absent), \
                patch.object(gate.cmake_tests, 'test_dirs', return_value={
                    'a_test': 'libraries/x/a', 'b_test': 'libraries/x/b/tests'}), \
                patch.object(gate.gate_record, 'Tree'), \
                patch.object(gate, 'owners', return_value={}), \
                patch.object(gate.gate_record, 'passed', side_effect=was):
            return gate.gate_checks.windows_note({'a': 'libraries/x/a', 'b': 'libraries/x/b',
                                                  'bb': 'libraries/x/bb'})

    def test_the_components_with_tests_there_that_did_not_pass(self):
        self.assertEqual(self.note(), (
            '[note] not passed on windows-clang at this code: a, b; tools/check.py gate a,b '
            '--presets windows-clang --only tests'))
        self.assertIn(' code: b;', self.note([('a', 'tests windows-clang')]))
        self.assertIsNone(self.note([('a', 'tests windows-clang'),
                                     ('b', 'tests windows-clang +interop')]))

    def test_nothing_without_the_toolchain(self):
        self.assertIsNone(self.note(absent=True))


class Skips(unittest.TestCase):
    def test_one_that_is_not_known_among_known_ones(self):
        progress = gate_progress.Progress()
        progress.skips = [({'x': 'no fork here'}, {}), ({}, {'y': []})]
        self.assertEqual(progress.only_skips(), 'FAILED only by skips, and these are not known '
                                                'here: y (it does not say why)')


if __name__ == '__main__':
    unittest.main()
