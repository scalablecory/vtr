"""tools/usage/run_example.py: an example's output against the file that states it.
Mutations: tools/tests/usage_mutations.json."""
import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
sys.path.insert(0, str(TOOLS / 'usage'))
import cmake_tests  # noqa: E402
import run_example as rx  # noqa: E402


class Matching(unittest.TestCase):
    def test_every_line_must_be_there_in_order(self):
        self.assertTrue(rx.matches('a\nb\n', 'a\nb\n'))
        for printed in ('a\n', 'b\na\n', 'a\nb\nc\n', 'a\nx\nb\n', 'a b\n', ''):
            with self.subTest(printed):
                self.assertFalse(rx.matches('a\nb\n', printed))

    def test_the_last_line_end_and_windows_line_ends_do_not_count(self):
        self.assertTrue(rx.matches('a\nb', 'a\r\nb\r\n\n'))

    def test_dots_stand_for_text_within_a_line(self):
        self.assertTrue(rx.matches('took ... us (ok)', 'took 12.5 us (ok)'))
        self.assertTrue(rx.matches('n=...', 'n='))
        self.assertFalse(rx.matches('took ... us', 'took 1\n2 us'))
        self.assertFalse(rx.matches('took ... us', 'it took 12 us'))
        self.assertFalse(rx.matches('a.c ...', 'abc x'))

    def test_a_line_of_dots_stands_for_any_lines(self):
        for printed in ('a\nz', 'a\nb\nz', 'a\nb\nc\nz\nz'):
            with self.subTest(printed):
                self.assertTrue(rx.matches('a\n...\nz', printed))
        self.assertFalse(rx.matches('a\n...\nz', 'a\nb'))
        self.assertTrue(rx.matches('a\n...', 'a'))

    def test_an_expected_text_without_a_word_checks_nothing(self):
        for text in ('', '\n', '...\n', '... ...\n---\n'):
            self.assertTrue(rx.checks_nothing(text), text)
        self.assertFalse(rx.checks_nothing('...\nn=...\n'))


class Program(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.expected = Path(d.name) / 'a.out'

    def run_it(self, code, *options):
        """(exit status, output) for a program that is this Python code."""
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = rx.main([*options, str(self.expected), '--', sys.executable, '-c', code])
        return status, out.getvalue()

    def test_the_command_sees_a_reader_s_settings_whoever_runs_the_test(self):
        self.expected.write_text('None 1\n')
        code = "import os; print(os.environ.get('PYTHONUNBUFFERED'), os.environ['OTHER'])"
        with mock.patch.dict(rx.os.environ, PYTHONUNBUFFERED='1', OTHER='1'):
            self.assertEqual(self.run_it(code), (0, 'None 1\n'))

    def test_the_output_and_the_exit_status_must_both_be_right(self):
        self.expected.write_text('hello\n')
        self.assertEqual(self.run_it('print("hello")'), (0, 'hello\n'))
        status, out = self.run_it('print("help")')
        self.assertEqual(status, 1)
        self.assertIn('-hello\n+help', out)
        status, out = self.run_it('print("hello"); raise SystemExit(3)')
        self.assertEqual(status, 1)
        self.assertIn('exit status 3', out)

    def test_a_skip_has_its_exit_status_and_says_why(self):
        self.expected.write_text('hello\n')
        code = 'print("$ a"); print("%s"); raise SystemExit(%d)'
        self.assertEqual(self.run_it(code % ('SKIP: no ring', 77)), (77, '$ a\nSKIP: no ring\n'))
        self.assertEqual(self.run_it(code % ('SKIP: no ring', 77), '--write')[0], 77)
        self.assertEqual(self.expected.read_text(), 'hello\n')
        for line, status in (('no ring', 77), ('SKIP: no ring', 1), ('SKIP: no ring', 0)):
            with self.subTest(line=line, status=status):
                self.assertEqual(self.run_it(code % (line, status))[0], 1)
        self.assertEqual(self.run_it('raise SystemExit(77)')[0], 1)

    def test_only_qemu_s_own_line_is_left_out_and_only_where_qemu_runs_the_program(self):
        line = 'qemu: uncaught target signal %s - %score dumped\n'
        said = line % ('6 (Aborted)', '') + line % ('5 (Trace/breakpoint trap)', 'not ')
        self.assertEqual(rx.without_qemu('panic: a\n' + said + 'end'), 'panic: a\nend')
        for other in ('qemu: could not open it\n', 'a qemu: uncaught target signal 6 (A) - '
                      'core dumped\n', 'qemu: uncaught target signal 6 (Aborted)\n'):
            self.assertEqual(rx.without_qemu(other), other)
        self.expected.write_text('hello\n')
        code = 'import sys\nsys.stdout.write("hello\\n" + %r)' % said
        self.assertEqual(self.run_it(code)[0], 1)
        for word in ('/usr/bin/qemu-aarch64', '/b/emulated/a'):
            with self.subTest(word), contextlib.redirect_stdout(io.StringIO()) as out:
                status = rx.main([str(self.expected), '--', sys.executable, '-c', code, word])
                self.assertEqual((status, out.getvalue()), (0, 'hello\n'))

    def test_a_refusal_has_the_exit_status_it_says(self):
        self.assertEqual(self.run_it('print("no"); raise SystemExit(3)', '--status', '3',
                                     '--write')[0], 0)
        self.assertEqual(self.run_it('print("no"); raise SystemExit(3)', '--status', '3')[0], 0)
        status, out = self.run_it('print("no")', '--status', '3')
        self.assertEqual(status, 1)
        self.assertIn('exit status 0, not 3', out)

    def test_a_missing_or_empty_expected_output_is_refused(self):
        status, out = self.run_it('print("hello")')
        self.assertEqual(status, 2)
        self.assertIn('--write', out)
        self.expected.write_text('...\n')
        self.assertEqual(self.run_it('print("hello")')[0], 2)

    def test_another_output_is_said_with_the_command_that_writes_it(self):
        self.expected.write_text('old\n')
        status, out = self.run_it('print("new")')
        self.assertEqual(status, 1)
        self.assertRegex(out, r'-old\n\+new\nrun_example: the output is not \S+a\.out; when the '
                              r'new one is right, tools/usage/usage\.py output TEST writes it, ')

    def test_write_keeps_what_a_good_run_printed(self):
        self.assertEqual(self.run_it('print("new")', '--write')[0], 0)
        self.assertEqual(self.expected.read_text(), 'new\n')
        self.assertEqual(self.run_it('print("bad"); raise SystemExit(1)', '--write')[0], 1)
        self.assertEqual(self.expected.read_text(), 'new\n')

    def test_write_keeps_the_dots_that_still_have_their_place(self):
        old = 'a\n...\nb\n... s: hello\nc\n... s: gone\nend\n'
        for printed, new, lost in (
                # As before, but for what the dots stand for: not a byte changes.
                ('a 1 2 b,1 s: hello,c,2 s: gone,end', None, []),
                # Other lines came, one of them went, and one says something else.
                ('new,a 1 2 b,1 s: hello,mid,2 s: lost,end',
                 'new\na\n...\nb\n... s: hello\nmid\n2 s: lost\nend\n', ['... s: gone']),
                # A line beside the dots changed: what they stood for is shown whole.
                ('a 1 2 B,1 s: hello,c,2 s: gone,end',
                 'a\n1\n2\nB\n... s: hello\nc\n... s: gone\nend\n', ['...']),
                # They stood for nothing this time.
                ('a b,1 s: hello,c,2 s: gone,tail',
                 'a\n...\nb\n... s: hello\nc\n... s: gone\ntail\n', [])):
            with self.subTest(printed):
                self.expected.write_text(old)
                lines = printed.replace('a ', 'a,', 1).replace('1 2 ', '1,2,').split(',')
                status, out = self.run_it('print(%r)' % '\n'.join(lines), '--write')
                self.assertEqual((status, self.expected.read_text()), (0, new or old))
                self.assertEqual([line.split('place: ')[1] for line in out.splitlines()
                                  if 'lost its place' in line], lost)
                self.assertEqual(self.run_it('print(%r)' % '\n'.join(lines))[0], 0)

    def test_a_difference_shows_a_matched_pattern_as_equal(self):
        diff = rx.difference('t=...\nb\n', 't=5\nc\n')
        self.assertIn(' t=5', diff)
        self.assertIn('-b', diff)


class Registration(unittest.TestCase):
    """cmake/vtr.cmake's vtr_example, read by tools/cmake_tests.py in a project of its own."""

    def commands(self, call, **variables):
        """The command of the test a_runs that `call` registers."""
        it, d = self.read(call, **variables)
        return [w.replace(d + '/', '') for w in it.words['a_runs']]

    def read(self, call, **variables):
        """(the interpreter that ran `call` in a project, the project's directory)"""
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / 'CMakeLists.txt').write_text(
                'project(x VERSION 0.1.0 LANGUAGES CXX)\ninclude(%s/cmake/vtr.cmake)\n%s\n'
                % (TOOLS.parent, call))
            it = cmake_tests.Interp({
                'CMAKE_SOURCE_DIR': d, 'CMAKE_CURRENT_SOURCE_DIR': d, 'PROJECT_SOURCE_DIR': d,
                'CMAKE_BINARY_DIR': d + '/b', 'CMAKE_HOST_SYSTEM_NAME': 'Linux',
                'CMAKE_SYSTEM_NAME': 'Linux',
                # Off by default in a project outside vtr's directory.
                'VTR_BUILD_TESTS': 'ON', 'VTR_BUILD_EXAMPLES': 'ON', **variables}, d)
            it.run_file(d + '/CMakeLists.txt', new_scope=True)
            return it, d

    def test_a_status_reaches_the_comparison(self):
        words = self.commands('vtr_example(NAME a SOURCES a.cpp OUTPUT a.out STATUS 1)')
        self.assertEqual(words[2:], ['--status', '1', 'a.out', '--', '$<TARGET_FILE:a>'])
        with self.assertRaises(cmake_tests.Unsupported):
            self.commands('vtr_example(NAME a SOURCES a.cpp STATUS 0)')

    def test_a_boards_code_is_built_where_it_compiles_and_never_run(self):
        call = 'vtr_example(NAME a SOURCES a.cpp BOARD arm)'
        for variables, built in (({}, True),
                                 ({'VTR_FREESTANDING': 'ON', 'CMAKE_SYSTEM_PROCESSOR': 'arm'},
                                  True),
                                 ({'VTR_FREESTANDING': 'ON', 'CMAKE_SYSTEM_PROCESSOR': 'x'},
                                  False)):
            with self.subTest(variables):
                it, d = self.read(call, **variables)
                self.assertEqual(it.targets.get('a'), 'OBJECT_LIBRARY' if built else None)
                self.assertEqual(it.global_properties.get('VTR_BOARD_EXAMPLES'),
                                 d + '/a.cpp' if built else None)
                self.assertNotIn('a_runs', it.tests)
                self.assertEqual('a_compiles' in it.tests, built)
        self.assertIn('$<TARGET_OBJECTS:a>', self.read(call)[0].words['a_compiles'])
        for extra in ('RUN', 'OUTPUT a.out', 'FOOTPRINT a'):
            with self.assertRaises(cmake_tests.Unsupported):
                self.read(call[:-1] + ' ' + extra + ')')

    def test_output_runs_the_comparison(self):
        words = self.commands('vtr_example(NAME a SOURCES a.cpp OUTPUT a.out ARGS 1)')
        self.assertTrue(words[1].endswith('tools/usage/run_example.py'))
        self.assertEqual(words[2:], ['a.out', '--', '$<TARGET_FILE:a>', '1'])

    def test_the_program_is_started_with_its_emulator(self):
        words = self.commands('vtr_example(NAME a SOURCES a.cpp OUTPUT a.out)',
                              CMAKE_CROSSCOMPILING_EMULATOR='emu;-L')
        self.assertEqual(words[2:], ['a.out', '--', 'emu', '-L', '$<TARGET_FILE:a>'])

    def test_a_driver_gets_the_program_as_one_word_whatever_starts_it(self):
        call = 'vtr_example(NAME a SOURCES a.cpp OUTPUT a.out DRIVER d.py)'
        for emulator, program in (('', '$<TARGET_FILE:a>'), ('emu;-L', 'bin/emulated/a')):
            words = self.commands(call, CMAKE_CROSSCOMPILING_EMULATOR=emulator,
                                  CMAKE_CURRENT_BINARY_DIR='bin')
            self.assertEqual(words[2:4] + words[5:], ['a.out', '--', 'd.py', program])

    def test_run_alone_is_the_program(self):
        self.assertEqual(self.commands('vtr_example(NAME a SOURCES a.cpp RUN)'), ['a'])

    def test_a_driver_without_an_output_is_refused(self):
        with self.assertRaises(cmake_tests.Unsupported):
            self.commands('vtr_example(NAME a SOURCES a.cpp DRIVER d.py)')


if __name__ == '__main__':
    unittest.main()
