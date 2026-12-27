"""tools/probe.py: its command line. Everything after `--` goes to the program word for
word, options before it included; nothing is compiled here (main's compile and run are
mocked: a run would write build/probe/ in the checkout)."""
import contextlib
import importlib.util
import io
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))  # what it imports of the other tools
sys.path.insert(0, str(TOOLS / 'tests'))
import linked_tree  # noqa: E402
s = importlib.util.spec_from_file_location('vtr_probe', TOOLS / 'probe.py')
probe = importlib.util.module_from_spec(s)
s.loader.exec_module(probe)


class Arguments(unittest.TestCase):
    def test_words_after_the_separator_are_the_program_s(self):
        a = probe.parse_args(['f.cpp', '--no-run', '--', '-x', '--no-run', '--', 'y'])
        self.assertEqual((a.file, a.no_run, a.args), ('f.cpp', True, ['-x', '--no-run', '--',
                                                                         'y']))

    def test_options_after_the_file_and_plain_arguments_still_work(self):
        a = probe.parse_args(['f.cpp', 'a', 'b', '--cxx', 'clang'])
        self.assertEqual((a.args, a.cxx), (['a', 'b'], 'clang'))
        a = probe.parse_args(['f.cpp', 'a', '--', '-b'])
        self.assertEqual(a.args, ['a', '-b'])

    def test_main_passes_them_to_the_program(self):
        runs = []

        def fake(cmd, **kw):
            runs.append(cmd)
            return subprocess.CompletedProcess(cmd, 0, '', '')
        with mock.patch.object(probe.subprocess, 'run', fake), \
                mock.patch.object(probe.os, 'makedirs'), \
                mock.patch('builtins.print'):
            self.assertEqual(probe.main(['f.cpp', '-p', 'linux-gcc', '--', '-v', '3']), 0)
        self.assertEqual(runs[-1][1:], ['-v', '3'])
        self.assertTrue(runs[-1][0].endswith('/build/probe/f'))

    def test_a_list_of_presets_is_for_the_forms_that_run_nothing(self):
        self.assertEqual(probe.parse_args(['f.hpp', '--sizeof', 'T', '-p', 'a,b']).preset, 'a,b')
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            probe.parse_args(['f.cpp', '-p', 'a,b'])


DUMP = '''
a.o:	file format elf64-x86-64
Contents of section .strtab:
 0000 %(file)s
Contents of section .rodata.str1.1:
 0000 %(data)s

Disassembly of section .text._Z1fi:

0000000000000000 <_Z1fi>:
       0:      	leal	%(f)s(%%rdi), %%eax
       3:      	callq	0x8 <_Z1fi+0x8>
		0000000000000004:  R_X86_64_PLT32	%(callee)s-0x4
Disassembly of section .text.main:

0000000000000000 <main>:
       0:      	retq
'''


class WithoutAProgram(unittest.TestCase):
    """--same-code and --sizeof, and windows-clang, their compiler and objdump played."""

    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.runs, self.dumps, self.compiled = [], [], (0, '')
        for one in (mock.patch.object(probe, 'ROOT', there.name),
                    mock.patch.object(probe.subprocess, 'run', self.play),
                    mock.patch.object(probe, 'commands', lambda a: [
                        (p, ['c++', p]) for p in (a.preset or 'gcc').split(',')])):
            one.start()
            self.addCleanup(one.stop)

    def play(self, cmd, **kw):
        self.runs.append(cmd)
        if cmd[0] == probe.OBJDUMP:
            return subprocess.CompletedProcess(cmd, 0, self.dumps.pop(0), '')
        return subprocess.CompletedProcess(cmd, self.compiled[0], '', self.compiled[1])

    def told(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            return probe.main(list(args)), out.getvalue()

    def compare(self, **changed):
        same = {'file': 'a', 'data': '68', 'f': '1', 'callee': 'puts'}
        self.dumps = [DUMP % same, DUMP % {**same, **changed}]
        return self.told('a.cpp', '--same-code', 'b.cpp')

    def test_the_same_code_whatever_the_file_is_called(self):
        self.assertEqual(self.compare(file='b'),
                         (0, '[ok] gcc: 2 function(s), the same code\n'))

    def test_an_instruction_or_what_it_calls_makes_a_function_differ(self):
        for changed in ({'f': '2'}, {'callee': 'gets'}):
            status, out = self.compare(**changed)
            self.assertEqual((status, out), (1, '[DIFFERS] gcc: 2 function(s), 1 differ:\n'
                                                '    _Z1fi: 2 -> 2 instructions\n'))

    def test_other_constants_are_told(self):
        self.assertEqual(self.compare(data='69'), (
            1, '[DIFFERS] gcc: 2 function(s), the same code, other constants or data\n'))

    def test_a_function_that_only_one_has(self):
        self.dumps = [DUMP % {'file': 'a', 'data': '', 'f': '1', 'callee': 'x'}, 'nothing']
        self.assertIn('    main: 1 -> no instructions\n',
                      self.told('a.cpp', '--same-code', 'b.cpp')[1])

    def test_sources_without_a_function_are_no_pass(self):
        self.dumps = ['nothing', 'nothing']
        status, out = self.told('a.cpp', '--same-code', 'b.cpp')
        self.assertEqual(status, 2)
        self.assertIn('[INCOMPLETE] a.cpp has no function', out)

    def test_a_source_that_does_not_compile_is_neither_the_same_nor_different(self):
        self.compiled = 1, 'b.cpp:1: error: no'
        self.assertEqual(self.told('a.cpp', '--same-code', 'b.cpp')[0], 2)

    def test_the_sizes_of_types_on_each_preset_as_both_compilers_name_them(self):
        self.compiled = 1, ("x: error: aggregate 'vtr_probe_is<1, 4, 2> v' has incomplete type\n"
                            "y: error: implicit instantiation of 'vtr_probe_is<0U, 16U, 8U>'\n")
        status, out = self.told('a.hpp', '--sizeof', 'A', '--sizeof', 'B<1, 2>', '-p', 'p,q')
        self.assertEqual(status, 0)
        self.assertEqual(out.splitlines(), [
            p + l for p in 'pq' for l in (': A: 16 bytes, aligned to 8',
                                          ': B<1, 2>: 4 bytes, aligned to 2')])
        source = Path(self.runs[0][-1]).read_text()
        self.assertIn('using vtr_probe_1 = B<1, 2>;\n', source)
        self.assertIn('/a.hpp"\n', source)

    def test_a_type_without_a_size_fails_and_says_why(self):
        self.compiled = 1, "x: error: 'nope' does not name a type\n"
        status, out = self.told('a.hpp', '--sizeof', 'nope')
        self.assertEqual(status, 1)
        self.assertIn("'nope' does not name a type", out)

    def test_windows_programs_are_compiled_as_the_preset_does_and_run(self):
        self.assertEqual(self.told('f.cpp', '-p', 'windows-clang', '--', '3')[0], 0)
        self.assertEqual(self.runs[0][:2], ['c++', 'windows-clang'])
        self.assertIn('-fuse-ld=lld', self.runs[0])
        self.assertTrue(self.runs[1][0].endswith('/build/probe/f.exe'))
        self.assertEqual(self.runs[1][1:], ['3'])

    def test_a_presets_command_is_a_library_tests_without_the_source_and_its_outputs(self):
        def unit(source):
            return {'directory': '/r/build/p', 'file': '/r/' + source, 'command':
                    'cc -O2 -D%s -MD -MF x.d -o x.o -c /r/%s' % (len(source), source)}
        command = probe.command_of([
            unit('examples/a.cpp'), unit('libraries/core/a/src/a.cpp'),
            unit('libraries/core/a/tests/t.cpp'), unit('libraries/core/a/tests/a.S')], '-Dx=1')
        self.assertEqual(command, ['cc', '-O2', '-D28', '-Dx=1'])


@unittest.skipUnless(shutil.which('ninja'), 'no ninja')
class Like(unittest.TestCase):
    """--like, on the build tree of linked_tree.py, whose compiler writes what it was told."""

    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.root, self.ran, self.builds = Path(there.name), [], True
        real = subprocess.run

        def run(cmd, **kw):
            if '/build/probe/' not in cmd[0]:
                return real(cmd, **kw)
            self.ran.append(cmd)
            return subprocess.CompletedProcess(cmd, 5)
        check = importlib.import_module('check')
        for one in (mock.patch.object(probe, 'ROOT', there.name),
                    mock.patch.object(probe.subprocess, 'run', run),
                    mock.patch.object(check, 'ensure_configured', return_value=True),
                    mock.patch.object(check, 'build', side_effect=lambda p, t: self.builds)):
            one.start()
            self.addCleanup(one.stop)

    def told(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            return probe.main(list(args)), out.getvalue()

    def test_the_source_takes_the_place_of_the_first_and_the_guard_stays(self):
        build = linked_tree.make(self.root)
        status, out = self.told('/s/try.cpp', '--like', 'lamp', '-p', 'windows-clang',
                                '--flags=-DY', '--', '-v')
        self.assertEqual(status, 5, out)
        stem = str(self.root / 'build/probe/try-like-lamp-windows-clang')
        self.assertEqual(linked_tree.built(stem + '.o')[1], [
            '-I%s/src/include' % self.root, '-Dx=1', '-Wno-error', '-DY', '-c', '/s/try.cpp',
            '-o', stem + '.o'])
        where, words = linked_tree.built(stem + '.exe')
        self.assertEqual(where, str(build))
        self.assertEqual(words[1:4], [stem + '.o', *linked_tree.OBJECTS[1:]])
        self.assertIn('v/net/vtr_net.lib', words)
        self.assertEqual(self.ran, [[stem + '.exe', '-v']])
        self.assertIn('as lamp is on windows-clang, in place of src/lamp.cpp ->', out)
        self.assertFalse((build / 'v/lamp').exists())  # nothing is written into the build

    def test_a_program_for_another_machine_is_linked_and_not_run(self):
        for preset in ('kvm-x86_64', 'linux-aarch64'):
            linked_tree.make(self.root, preset)
            status, out = self.told('/s/try.cpp', '--like', 'lamp', '-p', preset)
            self.assertEqual((status, self.ran), (0, []))
            self.assertIn('[note] not run: ', out)

    def test_what_stops_it(self):
        linked_tree.make(self.root, 'linux-gcc')
        self.assertEqual(self.told('/s/bad.cpp', '--like', 'lamp')[0], 1)
        status, out = self.told('/s/try.cpp', '--like', 'both')
        self.assertEqual((status, out), (1, '[FAIL] --like: both is a group of targets, not one '
                                            'program\n'))
        self.builds = False
        self.assertEqual(self.told('/s/try.cpp', '--like', 'lamp'), (1, ''))
        self.assertEqual(self.ran, [])
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            probe.parse_args(['f.cpp', '--like', 'lamp', '--cxx', 'gcc'])

    def test_sizes_and_code_are_compiled_as_it_is(self):
        linked_tree.make(self.root, 'linux-gcc')
        a = probe.parse_args(['f.hpp', '--like', 'lamp', '--sizeof', 'T', '--flags=-DY'])
        self.assertEqual(probe.commands(a), [('linux-gcc', [
            str(self.root / 'cc'), '-I%s/src/include' % self.root, '-Dx=1', '-DY'])])


if __name__ == '__main__':
    unittest.main()
