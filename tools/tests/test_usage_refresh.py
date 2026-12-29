"""tools/usage/usage_refresh.py and usage_numbers.py, and their commands in usage.py: the
order of the steps, what is written from a run and what is left alone, and the numbers of a
guide that nothing holds. The trees and the example programs are the test's own.
Mutations: tools/tests/usage_mutations.json."""
from pathlib import Path
import sys
import types
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_usage  # noqa: E402
import usage_numbers  # noqa: E402
import usage_refresh as refresh  # noqa: E402

RUN = str(test_usage.TOOLS / 'usage' / 'run_example.py')
usage, X = test_usage.usage, test_usage.X


class Refresh(test_usage.Tree):
    def setUp(self):
        super().setUp()
        self.d = self.root / X
        self.calls, self.lines, self.tests = [], [], []
        self.write(X + '/examples/a.cpp', 'int main() {}\n')
        self.write(X + '/examples/b/c.hpp', '')
        self.write(X + '/examples/d.py', '')

    def example(self, name, code, status=(), **props):
        """A ctest entry whose program is a line of Python."""
        self.tests.append({
            'command': [sys.executable, RUN, *status, str(self.d / 'examples' / name), '--',
                        sys.executable, '-c', code],
            'properties': [{'name': k, 'value': v} for k, v in props.items()]})

    def out(self, name):
        return (self.d / 'examples' / name).read_text()

    def refresh(self, targets=('a',), fails=None, preset='linux-gcc', builds=None):
        """Over self.tests, the programs `targets` for each of their outputs on `preset`; or
        with `builds`, {a preset: (its tests, the outputs that it writes)}."""
        def run(command, cwd):
            self.assertEqual(cwd, self.root)
            self.calls.append(command[1:])
            return int(command[2] == fails)
        if builds is None:
            names = {Path(t['command'][t['command'].index('--') - 1]).name for t in self.tests}
            builds = {preset: (self.tests, names)} if targets else {}
        return refresh.refresh(
            self.root, self.d,
            [(p, {self.d / 'examples' / n: set(targets) for n in names})
             for p, (_, names) in builds.items()],
            self.lines.append, run, lambda root, built: builds[built][0])

    def test_it_formats_builds_and_writes_what_the_programs_print(self):
        self.write(X + '/examples/a.out', 'old\n')
        self.example('a.out', 'print(1)')
        self.assertTrue(self.refresh(['a', 'b']))
        self.assertEqual(self.calls, [
            ['tools/check.py', 'lint', '--fix', '--format-only', X + '/examples/a.cpp',
             X + '/examples/b/c.hpp'],
            ['tools/check.py', 'build', '-p', 'linux-gcc', 'a,b']])
        self.assertEqual(self.out('a.out'), '1\n')
        self.assertIn('a.out is new: read it', self.lines[0])
        self.lines.clear()
        self.assertTrue(self.refresh())
        self.assertEqual(self.lines, [])

    def test_nothing_follows_a_failed_step(self):
        self.example('a.out', 'print(1)')
        for step, calls in (('lint', 1), ('build', 2)):
            self.calls.clear()
            self.assertFalse(self.refresh(fails=step))
            self.assertEqual(len(self.calls), calls)
            self.assertFalse((self.d / 'examples/a.out').exists())

    def test_an_output_keeps_its_dots_and_those_without_a_place_are_told(self):
        self.write(X + '/examples/a.out', 'at ...\n')
        self.example('a.out', 'print("at 5")')
        self.assertTrue(self.refresh())
        self.assertEqual((self.out('a.out'), self.lines), ('at ...\n', []))
        self.tests.clear()
        self.example('a.out', 'print("on 5")')
        self.assertTrue(self.refresh())
        self.assertEqual(self.out('a.out'), 'on 5\n')
        self.assertIn('a.out is new: read it', self.lines[0])
        self.assertEqual(self.lines[1:], ['run_example: a `...` lost its place: at ...'])

    def test_a_program_that_fails_writes_nothing_and_the_others_still_run(self):
        self.write(X + '/examples/a.out', 'old\n')
        self.example('a.out', 'print(1); raise SystemExit(3)')
        self.example('b.out', 'print(2); raise SystemExit(3)', ('--status', '3'))
        self.example('slow.out', 'import time; time.sleep(30)', TIMEOUT=0.2)
        self.assertFalse(self.refresh())
        self.assertEqual((self.out('a.out'), self.out('b.out')), ('old\n', '2\n'))
        self.assertTrue([x for x in self.lines if x == 'usage: a.out: not written'])
        self.assertTrue([x for x in self.lines if x.startswith('usage: slow.out: its')])

    def test_a_program_that_reads_anothers_file_runs_after_it_in_its_directory(self):
        self.write('w/keep', '')
        where = {'WORKING_DIRECTORY': str(self.root / 'w')}
        self.example('a.out', 'print(open("f").read())', FIXTURES_REQUIRED=['f'], **where)
        self.example('b.out', 'open("f", "w").write("5"); print(2)', FIXTURES_SETUP=['f'],
                     **where)
        self.assertTrue(self.refresh())
        self.assertEqual(self.out('a.out'), '5\n')

    def test_only_the_components_own_tests_run(self):
        self.tests.append({'command': ['x']})
        self.tests.append({})
        self.tests.append({'command': [sys.executable, RUN, str(self.root / 'y/examples/a.out'),
                                       '--', sys.executable, '-c', 'print(1)']})
        self.assertEqual(refresh.runs(self.tests, self.d / 'examples'), [])

    def test_examples_that_no_output_is_compared_for_are_said(self):
        self.assertFalse(self.refresh(targets=()))
        self.assertIn('an output that linux-gcc or linux-clang or windows-clang compares',
                      self.lines[0])

    def test_clang_writes_only_the_outputs_that_gcc_does_not(self):
        self.example('a.out', 'print("gcc")')
        gcc, self.tests = self.tests, []
        self.example('a.out', 'print("clang")')
        self.example('b.out', 'print("clang")')
        builds = {'linux-gcc': (gcc, ['a.out']), 'linux-clang': (self.tests, ['b.out'])}
        self.assertTrue(self.refresh(builds=builds))
        self.assertEqual([c[3] for c in self.calls[1:]], ['linux-gcc', 'linux-clang'])
        self.assertEqual((self.out('a.out'), self.out('b.out')), ('gcc\n', 'clang\n'))

    def test_a_program_that_fails_on_gcc_ends_it_before_clang(self):
        self.example('a.out', 'raise SystemExit(3)')
        builds = {'linux-gcc': (self.tests, ['a.out']), 'linux-clang': ([], ['b.out'])}
        self.assertFalse(self.refresh(builds=builds))
        self.assertEqual(self.calls[-1][3], 'linux-gcc')

    def outputs(self, *names, fails=None):
        """usage.py output over self.tests, each with the name of its file."""
        for t in self.tests:
            if '--' in t['command']:
                t['name'] = Path(t['command'][t['command'].index('--') - 1]).stem + '_runs'

        def run(command, cwd):
            self.assertEqual(cwd, self.root)
            self.calls.append(command[1:])
            return int(command[2] == fails)
        return refresh.outputs(self.root, 'a-preset', names, self.lines.append, run,
                               lambda root, preset: self.tests if preset == 'a-preset' else [])

    def test_output_writes_the_file_of_a_test_wherever_it_is(self):
        self.write('site/c.out', 'two  spaces\nat ...\n')
        self.tests.append({
            'command': [sys.executable, RUN, str(self.root / 'site/c.out'), '--', sys.executable,
                        '-c', 'print("two spaces \\nat 5")'],
            'properties': [{'name': 'LABELS', 'value': ['long', 'build-target:c']}]})
        self.example('a.out', 'print(1)', LABELS=['build-target:a', 'build-target:help'])
        self.example('b.out', 'print(2)', LABELS=['build-target:b'])
        self.assertTrue(self.outputs('c_runs', 'a_runs'))
        self.assertEqual(self.calls, [['tools/check.py', 'build', '-p', 'a-preset', 'a,c,help']])
        self.assertEqual((self.root / 'site/c.out').read_text(), 'two spaces \nat ...\n')
        self.assertEqual(self.out('a.out'), '1\n')
        self.assertFalse((self.d / 'examples/b.out').exists())  # not asked for

    def test_output_writes_nothing_when_a_name_is_wrong_or_the_build_fails(self):
        self.example('a.out', 'print(1)', LABELS=['build-target:a'])
        self.tests.append({'name': 'a_test', 'command': ['/a_test']})
        self.assertFalse(self.outputs('a_runs', 'a_test', 'gone'))
        self.assertEqual(self.calls, [])
        self.assertIn('on a-preset no test that compares', self.lines[0])
        self.assertTrue(self.lines[0].endswith(': a_test, gone'))
        self.assertFalse(self.outputs('a_runs', fails='build'))
        self.assertFalse((self.d / 'examples/a.out').exists())

    def test_output_goes_on_after_a_program_that_fails_and_says_so(self):
        self.example('a.out', 'raise SystemExit(3)')
        self.example('b.out', 'print(2)')
        self.assertFalse(self.outputs('a_runs', 'b_runs'))
        self.assertIn('usage: a.out: not written', self.lines)
        self.assertEqual(self.out('b.out'), '2\n')

    def registered(self, *names):
        """A preset's interpreter whose tests compare a.out (`a`), b.out (`b`), another
        component's z.out (`z`) or nothing (`t`)."""
        words = {'a': ['p', RUN, str(self.d / 'examples/a.out'), '--', 'a'],
                 'b': ['p', RUN, str(self.d / 'examples/b.out'), '--', 'b'],
                 'z': ['p', RUN, str(self.root / 'z/examples/z.out'), '--', 'z'],
                 't': ['t', '--', 'x']}
        return types.SimpleNamespace(tests=list(names), words=words,
                                     wrapped={n: {n} for n in words})

    def test_the_programs_come_from_the_tests_that_compare_an_output(self):
        it = self.registered('a', 'z', 't')
        self.assertEqual(refresh.programs_of(it, self.d / 'examples'),
                         {self.d / 'examples/a.out': {'a'}})

    def programs(self, gcc, clang, windows):
        """[(a preset, the names of the outputs it writes)] for presets with these tests."""
        has = {'linux-gcc': self.registered(*gcc), 'linux-clang': self.registered(*clang),
               'windows-clang': self.registered(*windows)}
        return [(preset, ''.join(sorted(e.stem for e in outputs)))
                for preset, outputs in refresh.programs(has.get, self.d / 'examples')]

    def test_each_output_is_written_by_the_first_linux_preset_that_compares_it(self):
        self.assertEqual(self.programs('az', 'az', 'az'), [('linux-gcc', 'a')])
        self.assertEqual(self.programs('az', 'abz', 'ab'),
                         [('linux-gcc', 'a'), ('linux-clang', 'b')])
        self.assertEqual(self.programs('z', 'b', 'ab'), [('linux-clang', 'b')])

    def test_a_windows_backends_examples_are_built_and_run_on_windows_clang(self):
        self.assertEqual(self.programs('zt', 'z', 'az'), [('windows-clang', 'a')])
        self.assertEqual(self.programs('z', 'z', 't'), [])
        self.example('a.out', 'print(1)')
        self.assertTrue(self.refresh(preset='windows-clang'))
        self.assertEqual(self.calls[-1], ['tools/check.py', 'build', '-p', 'windows-clang', 'a'])
        self.assertEqual(self.out('a.out'), '1\n')

    def command(self, names, good=True):
        def step(root, d, builds, out):
            self.assertEqual(builds, [])
            return good
        return usage.cmd_refresh(self.root, test_usage.DIRS, names,
                                 lambda preset: self.registered(), self.lines.append, step)

    def test_the_command_syncs_after_a_refresh_that_went_well(self):
        self.complete()
        self.write(X + '/examples/first.cpp', 'one\n')
        guide = self.d / 'USAGE.md'
        self.assertEqual(self.command(['x'], good=False), 1)
        self.assertNotIn('one\n', guide.read_text())
        self.assertEqual(self.command(['x']), 0)
        self.assertIn('one\n', guide.read_text())
        self.assertEqual(self.command(['v']), 0)  # it has no guide
        self.assertEqual(self.command(['nobody']), 2)


class Numbers(test_usage.Tree):
    def loose(self, prose):
        return [words for _, words in usage_numbers.loose(self.root / X, prose)]

    def setUp(self):
        super().setUp()
        self.write(X + '/README.md', '# x\n\nIt takes 9 ns and 2,048 bytes, 7 times.\n')
        self.write(X + '/examples/a.out', 'time (us)\n12.5\n')

    def test_a_number_that_the_readme_or_an_output_has_is_held(self):
        self.assertEqual(self.loose('In 9 nanoseconds, 2048 bytes and 12.5 us.\n'), [])

    def test_another_number_or_another_unit_is_loose(self):
        for text in ('In 8 ns.', 'In 9 ms.', 'In 12.6 us.', 'A 9-byte head.', 'By 7%.',
                     'In 9\n  minutes.'):
            with self.subTest(text):
                self.assertEqual(self.loose(text), [' '.join(text.split())])

    def test_a_number_without_a_unit_and_code_are_not_asked_about(self):
        self.assertEqual(self.loose('Step 8 of 9, `wait(8 ms)`, v1.8 s8.\n\n```cpp\n'
                                    'wait(8 ms);\n```\n8\n\nms.\n'), [])

    def test_the_command_lists_them_and_the_check_only_counts_them(self):
        self.complete()
        guide = self.root / X / 'USAGE.md'
        guide.write_text(guide.read_text().replace('It counts.', 'It counts.\nIn 8 ns.'))
        lines = []
        usage.cmd_index(self.root, test_usage.DIRS, out=lines.append)
        lines.clear()
        self.assertEqual(usage.cmd_numbers(self.root, test_usage.DIRS, (), lines.append), 0)
        self.assertEqual(lines[0].split(' ')[0], X + '/USAGE.md:8:')
        self.assertIn('In 8 ns.', lines[0])
        self.assertTrue(lines[1].startswith('usage: 1 numbers'))
        lines.clear()
        self.assertEqual(usage.cmd_check(self.root, test_usage.DIRS, lines.append), 0)
        self.assertIn('no failure: 1 numbers', lines[0])
        self.assertEqual(usage.cmd_numbers(self.root, test_usage.DIRS, ('q',), lines.append), 2)


if __name__ == '__main__':
    unittest.main()
