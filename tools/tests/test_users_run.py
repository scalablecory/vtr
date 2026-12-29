"""tools/users_run.py: which lists of tests of others a gate runs itself, what it says of the rest,
and that a failure there is the gate's. Stand-ins give the lists and the times; the runs are of a
`tools/check.py` of the test's own. Mutations: header_users_mutations.json."""
import contextlib
import io
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402
import cmake_tests  # noqa: E402
import failures  # noqa: E402
import users_run  # noqa: E402

# Prints and ends as the file `says` in its directory asks: a line `PRESET STATUS SECONDS TEXT`.
CHECK = '''import sys, time
with open('calls', 'a') as f:
    f.write(' '.join(sys.argv[1:]) + '\\n')
for line in open('says').read().splitlines():
    preset, status, seconds, text = line.split(' ', 3)
    if preset == sys.argv[3]:
        print(text.replace('|', '\\n'), flush=True)
        time.sleep(float(seconds))
        sys.exit(int(status))
'''


class Tree:
    """In the place of merge_cost.Tree: a test takes what its name ends with, its build ten."""
    why = None

    def __init__(self, root, preset, jobs):
        self.costs = {}
        if preset == 'kvm-x86_64':
            self.why = 'it is not configured here'

    def run(self, names):
        return 10.0, float(sum(int(re.search(r'\d+$', n).group()) for n in names))


class Step(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        (self.root / 'tools').mkdir()
        (self.root / 'tools/check.py').write_text(CHECK)
        self.says('')
        self.lists, self.unknown, self.not_here = [], [], {}
        self.times = {}  # of another checkout

    def says(self, text):
        (self.root / 'says').write_text(text)

    def calls(self):
        path = self.root / 'calls'
        return path.read_text().splitlines() if path.exists() else []

    def one(self, preset, *tests, kind='users', count=0, component='a'):
        self.lists.append(users_run.List(component, kind, preset, list(tests),
                                         count or len(tests)))
        self.times.setdefault(preset, {}).update(
            {t: 1 for t in tests if not t.startswith('never')})

    def with_stand_ins(self, f):
        with patch.object(users_run, 'gather', return_value=(self.lists, self.unknown)), \
                patch.object(users_run.merge_cost, 'Tree', Tree), \
                patch.object(users_run.mutate_times, 'worktrees', return_value=['/w']), \
                patch.object(users_run.merge_cost.cost, 'test_costs', side_effect=lambda d: (
                    self.times.get(Path(d).name, {}))), \
                patch.object(users_run.Reader, 'not_here', side_effect=lambda preset, test: (
                    self.not_here.get(test))), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            got = f()
        return got, out.getvalue()

    def step(self, share=100, stop=30, dirs=('a',)):
        status, out = self.with_stand_ins(lambda: users_run.step(
            dict.fromkeys(dirs, 'd'), None, str(self.root), 3, share, stop))
        self.assertEqual([l for l in out.splitlines() if status == 0
                          and not l.startswith('[note] users: ')], [])
        return status, [l.removeprefix('[note] users: ') for l in out.splitlines()]

    def test_the_shortest_lists_run_while_they_fit_together(self):
        self.one('linux-gcc', 'long_60')
        self.one('windows-clang', 'w_20', 'w_10', kind='dependents')
        self.one('linux-gcc', 's_5')
        self.says('linux-gcc 0 0 [ok] one\nwindows-clang 0 0 [ok] two')
        status, lines = self.step(share=55)  # 15 and 40; 70 more do not fit
        self.assertEqual(status, 0)
        self.assertEqual(self.calls(), ['test -p linux-gcc s_5', 'test -p windows-clang w_20,w_10'])
        self.assertEqual(lines[:3], [
            'passed on linux-gcc: 1 tests of others that use a: s_5',
            'passed on windows-clang: 2 tests of others that use a: w_20, w_10',
            'not run, on linux-gcc, likely 70 s, 10 s of it to build: tools/check.py test --users '
            'a -p linux-gcc (long_60)'])
        self.assertRegex(lines[3], r'^2 of 3 lists were run in \d+ s, 3 tests; a gate runs the '
                                   r'shortest while they likely take 55 s together$')
        self.assertEqual(self.step(share=54)[1][0], 'passed on linux-gcc: 1 tests of others that '
                                                    'use a: s_5')

    def test_the_time_is_that_of_all_lists_together(self):
        for name in 'ab':
            self.one('linux-gcc', name + '_10')
        self.says('linux-gcc 0 0 [ok]')
        self.assertRegex(self.step(share=39)[1][-1], '^1 of 2 lists were run')
        self.assertRegex(self.step(share=40)[1][-1], '^2 of 2 lists were run')

    def test_the_others_are_named_shortest_first_and_those_without_a_price_last(self):
        self.one('kvm-x86_64', 'k_1', 'k_2')
        self.one('linux-gcc', *('t%d_100' % i for i in range(6)), count=9)
        self.one('windows-clang', *('w%d_30' % i for i in range(7)), kind='dependents')
        status, lines = self.step()
        self.assertEqual((status, self.calls()), (0, []))
        self.assertEqual(lines[:3], [
            'not run, on windows-clang, likely 4 min, 10 s of it to build: tools/check.py test '
            '--dependents a -p windows-clang (w0_30, w1_30, w2_30, w3_30 and 3 more)',
            'not run, on linux-gcc, likely 10 min, 10 s of it to build: tools/check.py test '
            '--users a -p linux-gcc (t0_100, t1_100, t2_100, t3_100 and 2 more; one of each '
            'program, 9 have a)',
            'not run, on kvm-x86_64, no price, for it is not configured here: tools/check.py '
            'test --users a -p kvm-x86_64 (k_1, k_2)'])
        self.assertIn('0 of 3 lists were run', lines[3])

    def test_a_test_never_timed_is_not_cheap_and_one_not_for_here_does_not_run(self):
        self.one('linux-gcc', 'a_1', 'never_1', 'q_1', 'q_2')
        self.one('linux-gcc', 'never_2')
        self.not_here = {'q_1': 'labelled quiet', 'q_2': 'labelled quiet'}
        self.says('linux-gcc 0 0 [ok]')
        lines = self.step()[1]
        self.assertEqual(self.calls(), ['test -p linux-gcc a_1'])
        self.assertEqual(lines[1:4], [
            'left out, labelled quiet: tools/check.py test -p linux-gcc q_1,q_2',
            'left out, never timed on this machine: tools/check.py test -p linux-gcc never_1',
            'not run, on linux-gcc, no price, for none of its tests may run here: never timed on '
            'this machine: tools/check.py test --users a -p linux-gcc (never_2)'])

    def test_lists_of_one_preset_are_one_run_with_each_test_once(self):
        self.one('linux-gcc', 'a_1', 'b_1')
        self.one('linux-gcc', 'b_1', 'c_1', component='z')
        self.says('linux-gcc 0 0 [ok]')
        self.assertEqual(self.step(dirs=('a', 'z'))[1][0],
                         'passed on linux-gcc: 3 tests of others that use a, z: a_1, b_1, c_1')
        self.assertEqual(self.calls(), ['test -p linux-gcc a_1,b_1,c_1'])

    def test_a_failure_is_the_last_thing_said_and_named_in_the_gate_s_last_line(self):
        self.one('linux-gcc', 'a_1')
        self.one('windows-clang', 'web_server_system_test_1', 'w_1')
        self.says('linux-gcc 0 0 [ok]\nwindows-clang 1 0 [ok] w_1|[FAIL] web_server_system_test_1'
                  '|    a.cpp:3: check failed: x == 1|test: FAILED: web_server_system_test_1: '
                  'a.cpp:3: check failed: x == 1')
        status, lines = self.step()
        self.assertEqual(status, 1)
        self.assertIn('    a.cpp:3: check failed: x == 1', lines)
        self.assertNotIn('[ok] w_1', lines)
        last = 'the tests of others that use a, on windows-clang: web_server_system_test_1: ' \
               'a.cpp:3: check failed: x == 1'
        self.assertEqual(lines[-2:], [
            'again: tools/check.py test -p windows-clang web_server_system_test_1,w_1',
            'test: FAILED: ' + last])
        self.assertEqual(failures.first(lines), last)

    def test_a_run_that_says_nothing_of_its_failure_is_one(self):
        self.one('linux-gcc', 'a_1')
        for says, told in (('linux-gcc 3 0 odd', 'exit status 3'),
                           ('linux-gcc 2 0 [REFUSED] test: no', '[REFUSED] test: no'),
                           ('linux-gcc 0 0 [FAIL] b, and yet 0', '[FAIL] b, and yet 0')):
            with self.subTest(says):
                self.says(says)
                status, lines = self.step()
                self.assertEqual((status, lines[-1]), (
                    1, 'test: FAILED: the tests of others that use a, on linux-gcc: ' + told))

    def test_what_this_machine_skips_is_no_failure_and_is_said(self):
        self.one('linux-gcc', 'a_1')
        self.says('linux-gcc %d 0 [SKIP] a_1: no disk' % check.KNOWN_SKIPS)
        status, lines = self.step()
        self.assertEqual((status, lines[0]), (0, 'linux-gcc: [SKIP] a_1: no disk'))

    def test_the_time_is_a_bound_and_what_it_ended_is_no_pass(self):
        self.one('linux-gcc', 'a_1')
        self.one('windows-clang', 'w_2')
        self.says('linux-gcc 0 30 [ok] so far\nwindows-clang 0 0 [ok]')
        start = time.monotonic()
        with patch.object(users_run.contain, 'run', side_effect=users_run.contain.run) as begun:
            status, lines = self.step(stop=1.5)
        self.assertLess(time.monotonic() - start, 25)
        self.assertEqual(begun.call_count, 1)
        self.assertEqual((status, lines[:2]), (0, [
            'NOT run to the end, for 1 s were over: tools/check.py test -p linux-gcc a_1',
            'NOT run to the end, for 1 s were over: tools/check.py test -p windows-clang w_2']))
        self.assertIn('0 of 2 lists were run', lines[2])
        self.assertEqual(self.calls(), ['test -p linux-gcc a_1'])

    def test_a_failure_seen_before_the_end_of_the_time_counts(self):
        self.one('linux-gcc', 'a_1')
        self.says('linux-gcc 0 30 [FAIL] a_1')
        self.assertEqual(self.step(stop=1.5)[0], 1)

    def test_which_tests_are_not_known_is_said(self):
        self.unknown = [('a', 'qemu-riscv32', 'why')]
        lines = self.step()[1]
        self.assertEqual(lines[0], 'which tests of qemu-riscv32 have a is not known: why')
        self.assertIn('0 of 0 lists were run', lines[1])

    def test_the_price_is_that_of_the_lists_that_run(self):
        self.one('linux-gcc', 'a_30')
        self.one('windows-clang', 'w_500')

        def takes():
            return self.with_stand_ins(lambda: users_run.takes({'a': 'd'}, None, 'r', 3))[0]
        self.assertEqual(takes(), (40, users_run.STOP))
        self.lists = self.lists[1:]
        self.assertEqual(takes(), (0, 0))

    def test_a_list_may_not_likely_take_longer_than_the_time_after_which_it_is_ended(self):
        self.assertLess(users_run.SHARE, users_run.STOP)


class Lists(unittest.TestCase):
    def gather(self, directory, configured=True, old=False, refreshed=True, refresh=True,
               tests=('t2', 't1')):
        with patch.object(check, 'configured_here', return_value=configured), \
                patch.object(check, 'manifest_is_old', return_value=old), \
                patch.object(check, 'refreshed', return_value=refreshed) as again, \
                patch.object(check, 'test_names', return_value=[]), \
                patch.object(check, 'dependents_tests', return_value=tests):
            got = users_run.gather({'a': directory}, lambda *_: (
                [('kvm-x86_64', ['k'], 4)], [('qemu-riscv32', 'why')]), 'r', refresh)
        return *got, again.call_count

    def test_the_tests_of_other_libraries_are_on_the_component_s_own_system(self):
        users = users_run.List('a', 'users', 'kvm-x86_64', ['k'], 4)
        for directory, preset in (('hal/windows/a', 'windows-clang'),
                                  ('libraries/net/a', 'linux-gcc'), ('hal/linux/a', 'linux-gcc')):
            self.assertEqual(self.gather(directory)[:2], (
                [users, users_run.List('a', 'dependents', preset, ['t1', 't2'], 2)],
                [('a', 'qemu-riscv32', 'why')]))
        self.assertEqual(self.gather('d', tests=())[0], [users])

    def test_what_is_not_known_has_its_command(self):
        command = '; tools/check.py test --dependents a -p linux-gcc'
        old = 'CMake files changed since it was configured' + command
        for more, why, again in (
                ({'configured': False}, 'it is not configured here' + command, 0),
                ({'old': True, 'refreshed': False}, old, 1),
                ({'old': True, 'refresh': False}, old, 0),  # --price changes no build
                ({'tests': None}, 'the reason is above' + command, 0)):
            _, unknown, count = self.gather('d', **more)
            self.assertEqual((unknown[1:], count), ([('a', 'linux-gcc', why)], again))
        self.assertEqual(self.gather('d', old=True)[1:], ([('a', 'qemu-riscv32', 'why')], 1))


TOP = '''enable_testing()
set(WIN32 1)
add_library(sound sound.cpp)
foreach(t asks quiet plays shows hears fine web_server_system_test)
  add_executable(${t} ${t}.cpp)
  add_test(NAME ${t}_runs COMMAND ${t})
endforeach()
target_link_libraries(plays PRIVATE sound)
set_target_properties(asks web_server_system_test PROPERTIES VTR_GUARD_ASKS_NAMES "TRUE")
set_target_properties(fine PROPERTIES VTR_GUARD_ASKS_NAMES "FALSE")
set_tests_properties(quiet_runs PROPERTIES LABELS "example;quiet")
'''


class NotHere(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = folder.name
        for path, text in (
                ('CMakePresets.json', '{"configurePresets": [{"name": "windows-clang"}, '
                                      '{"name": "linux-gcc"}]}'),
                ('CMakeLists.txt', TOP), ('sound.cpp', 'waveOutOpen(&h);'),
                ('window.hpp', '::MessageBoxW(nullptr);'), ('shows.cpp', '#include "window.hpp"'),
                ('hears.cpp', '// a waveOut of its own\nint CreateWindows();'),
                *((n + '.cpp', '') for n in ('asks', 'quiet', 'plays', 'fine',
                                             'web_server_system_test'))):
            Path(self.root, path).write_text(text)
        subprocess.run(['git', 'init', '-q'], cwd=self.root, check=True)

    def test_what_a_gate_does_not_start(self):
        reader = users_run.Reader(self.root)
        self.assertEqual({t: reader.not_here('windows-clang', t + '_runs') for t in (
            'asks', 'quiet', 'plays', 'shows', 'hears', 'fine', 'web_server_system_test', 'gone')},
            {'asks': 'asks may ask a name server', 'quiet': 'labelled quiet',
             'plays': 'sound.cpp can play a sound or open a window',
             'shows': 'window.hpp can play a sound or open a window',
             'hears': None, 'fine': None, 'web_server_system_test': None,
             'gone': 'its CMake line is not understood'})
        # A test on Linux has a network of its own, and no sound there is a person's.
        self.assertEqual([reader.not_here('linux-gcc', t + '_runs') for t in (
            'asks', 'quiet', 'plays')], [None, 'labelled quiet', None])

    def test_each_program_that_was_read_still_asks_for_names_in_this_tree(self):
        """One that no longer does is taken from the list, or the next of its name is trusted."""
        it = cmake_tests.interpret('windows-clang')
        self.assertEqual(users_run.ASK_NOBODY - it.asks_names, set())


if __name__ == '__main__':
    unittest.main()
