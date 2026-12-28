"""tools/probe.py and tools/probe_build.py: on a small tree of the test's own, with two libraries, a
git history and a preset whose build.ninja is written here, compiled by the real compilers; and
--like on the build tree of linked_tree.py, whose compiler writes what it was told. Mutations:
probe_mutations.json."""
import contextlib
import importlib
import importlib.util
import io
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TOOLS), str(TOOLS / 'tests')]
import linked_tree  # noqa: E402
import probe_build  # noqa: E402
s = importlib.util.spec_from_file_location('vtr_probe', TOOLS / 'probe.py')
probe = importlib.util.module_from_spec(s)
s.loader.exec_module(probe)

A, B = 'libraries/core/low-a/include/vtr/a/a.hpp', 'libraries/core/b/include/vtr/b/b.hpp'
TREE = {
    A: '#pragma once\nint a();\nclass keeper { struct node { char c[3]; }; node n; };\n'
       'inline int twice(int x) { return 2 * x; }\n',
    'libraries/core/low-a/src/a.cpp': '#include <vtr/a/a.hpp>\nint a() { return 1; }\n',
    B: '#pragma once\nint b();\n',
    'libraries/core/b/src/b.cpp': '#include <vtr/a/a.hpp>\n#include <vtr/b/b.hpp>\n'
                                  'int b() { return a() + 10; }\n',
    'libraries/core/b/CMakeLists.txt': '', 'libraries/core/low-a/CMakeLists.txt': '',
    'tools/testing/include/vtr/testing/testing.hpp': 'int cases();\n',
    'tools/testing/src/main.cpp': '#include <cstdio>\nint cases();\n'
                                  'int main() { std::printf("%d case(s)\\n", cases()); }\n',
    'hal/linux/x/include/vtr/system.hpp': '#define SYSTEM "linux"\n',
    'hal/windows/x/include/vtr/system.hpp': '#define SYSTEM "windows"\n',
    '.gitignore': 'build\n'}
NINJA = '''
rule CXX
  command = /usr/bin/g++-14 %(dirs)s -MD -MF $out.d -c $in -o $out
  depfile = $out.d
  deps = gcc
rule CXX_STATIC_LIBRARY_LINKER__any
  command = rm -f $out && ar qc $out $in
build a.o: CXX %(root)s/libraries/core/low-a/src/a.cpp
build b.o: CXX %(root)s/libraries/core/b/src/b.cpp
build main.o: CXX %(root)s/tools/testing/src/main.cpp
build vtr/low-a/libvtr_low_a.a: CXX_STATIC_LIBRARY_LINKER__any a.o
build vtr/b/libvtr_b.a: CXX_STATIC_LIBRARY_LINKER__any b.o || vtr/low-a/libvtr_low_a.a
build vtr/testing/libvtr_testing_main.a: CXX_STATIC_LIBRARY_LINKER__any main.o
build vtr_low_a: phony vtr/low-a/libvtr_low_a.a
build vtr_b: phony vtr/b/libvtr_b.a
build vtr_testing_main: phony vtr/testing/libvtr_testing_main.a
'''


class Case(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        self.check = importlib.import_module('check')
        self.built = []
        for module in (probe, probe_build):
            self.enterContext(mock.patch.object(module, 'ROOT', str(self.root)))
        self.configured = self.enterContext(
            mock.patch.object(self.check, 'ensure_configured', return_value=True))
        self.enterContext(mock.patch.object(self.check, 'build', self.build))

    def build(self, preset, targets):
        self.assertTrue(targets, 'to build nothing by name is to build the whole tree')
        self.built.append((preset, *targets))
        return subprocess.run(['ninja', '-C', self.root / 'build' / preset, *targets],
                              stdout=subprocess.DEVNULL, check=False).returncode == 0

    def write(self, path, text):
        (self.root / path).parent.mkdir(parents=True, exist_ok=True)
        (self.root / path).write_text(text)
        return str(self.root / path)

    def told(self, *args):
        """(exit status, what is printed, the program's lines among it), by a run of its own."""
        with tempfile.TemporaryFile('w+') as out:
            real = subprocess.run

            def run(cmd, **kw):
                kw.update({} if 'stdout' in kw or 'capture_output' in kw else {'stdout': out})
                return real(cmd, **kw)
            with contextlib.redirect_stdout(out), mock.patch.object(subprocess, 'run', run):
                status = probe.main([str(a) for a in args])
            out.seek(0)
            return status, out.read().replace(str(self.root) + '/', '')


class Arguments(unittest.TestCase):
    def test_words_after_the_separator_are_the_program_s(self):
        a = probe.parse_args(['f.cpp', '--cxx', 'gcc', '--', '-x', '--no-run', '--', 'y'])
        self.assertEqual((a.file, a.no_run, a.args), ('f.cpp', False, ['-x', '--no-run', '--',
                                                                          'y']))

    def test_options_after_the_file_and_plain_arguments_still_work(self):
        a = probe.parse_args(['f.cpp', 'a', 'b', '--cxx', 'clang'])
        self.assertEqual((a.args, a.cxx), (['a', 'b'], ['clang']))
        a = probe.parse_args(['f.cpp', 'a', '--', '-b'])
        self.assertEqual(a.args, ['a', '-b'])

    def test_what_would_be_ignored_is_refused(self):
        for args, why in (
                (['--cxx', 'gcc', '-p', 'linux-gcc'], 'a preset says which compiler'),
                (['--cxx', 'gcc', '--like', 'x'], 'a preset says which compiler'),
                (['--cxx', 'icc'], 'gcc, clang or both'),
                (['--against', 'x', '--no-run'], 'leave --no-run out'),
                (['--sizeof', 'T', '--', '3'], 'no use for 3'),
                (['--no-run', '--', '3'], 'no use for 3'),
                (['--functions', '--link', 'a'], 'no use for --link'),
                (['--against', 'x', '--link', 'a'], 'no use for --link'),
                (['--functions', '--sizeof', 'T'], 'not allowed with')):
            with self.subTest(args), contextlib.redirect_stderr(io.StringIO()) as err, \
                    self.assertRaises(SystemExit):
                probe.parse_args(['f.cpp', *args])
            self.assertIn(why, err.getvalue())
        self.assertEqual(probe.parse_args(['f', '--insn', '--against', 'x', '--link', 'a', '--',
                                           '--filter', 'y']).args, ['--filter', 'y'])


@unittest.skipUnless(shutil.which('ninja') and all(map(shutil.which, (
    *probe_build.COMPILERS.values(), probe_build.NM, probe.OBJDUMP))), 'a tool is missing')
class Compiled(Case):
    def setUp(self):
        super().setUp()
        for path, text in TREE.items():
            self.write(path, text)
        include = ' '.join('-I%s/%s' % (self.root, d) for d in (
            'libraries/core/low-a/include', 'libraries/core/b/include'))
        for preset in ('linux-gcc', 'linux-clang'):
            self.write('build/%s/build.ninja' % preset, NINJA % {
                'root': self.root, 'dirs': include})
            self.units(preset)

    def units(self, preset='linux-gcc', a='', b='', main=''):
        """The preset's compile database, with these definitions for the libraries' objects."""
        build = self.root / 'build' / preset
        self.write('build/%s/compile_commands.json' % preset, json.dumps([
            {'directory': str(build), 'file': f, 'output': o, 'command': 'g++ %s -o %s -c %s' % (
                more, o, f)} for f, o, more in (('a.cpp', 'a.o', a), ('b.cpp', 'b.o', b),
                                                ('main.cpp', 'main.o', main))]
            + [{'directory': str(build), 'file': 'x.cpp', 'command': 'g++ -DX -c x.cpp'}]))

    def commit(self):
        for args in (['init', '-q'], ['add', '-A'], ['-c', 'user.name=t', '-c', 'user.email=t@t',
                                                     'commit', '-q', '-m', 'c']):
            subprocess.run(['git', *args], cwd=self.root, check=True)

    def uses(self, header, value, name='try.cpp'):
        return self.write('scratch/' + name, '#include <cstdio>\n#include <%s>\nint main(int n, '
                          'char**) { std::printf("%%d %%d\\n", %s, n); return 3; }\n' % (
                              header, value))

    def test_a_program_without_libraries_runs_and_no_preset_is_configured(self):
        status, out = self.told(self.uses('vtr/a/a.hpp', 'twice(4)'), '--cxx', 'gcc,clang', '--',
                                'x', '-y')
        self.assertEqual(status, 3)
        self.assertRegex(out, r'(?s)^\[ok\] compiled \S+ \(gcc\) -> build/probe/try-0\n8 3\n'
                              r'\[ok\] compiled \S+ \(clang\) -> build/probe/try-1\n8 3\n$')
        self.assertEqual((self.built, self.configured.call_count), ([], 0))

    def test_the_libraries_of_its_headers_are_linked_as_the_tree_is_now(self):
        source = self.uses('vtr/b/b.hpp', 'b()')
        self.assertIn('linked with b, low-a -> build/probe/try\n11 1\n', self.told(source)[1])
        self.assertEqual(self.built, [('linux-gcc', 'vtr_b', 'vtr_low_a')])
        self.write('libraries/core/low-a/src/a.cpp', 'int a() { return 5; }\n')
        self.assertIn('\n15 1\n', self.told(source, '--cxx', 'clang')[1])
        self.assertEqual(self.built[1][0], 'linux-clang')

    SHOWS = ('#include <cstdio>\n#include <vtr/b/b.hpp>\n#ifndef F\n#define F -1\n#endif\n'
             '#ifndef G\n#define G -1\n#endif\n#ifdef NDEBUG\n#define N 1\n#else\n#define N 0\n'
             '#endif\nint main() { std::printf("%d %d %d %d\\n", F, G, N, b()); }\n')

    def test_a_program_has_the_definitions_of_the_libraries_that_it_links(self):
        source = self.write('scratch/try.cpp', self.SHOWS)
        self.assertRegex(self.told(source)[1], r'low-a -> \S+\n-1 -1 0 11\n$')
        self.units(a='-DF=3 -D NDEBUG', b='-DNDEBUG -DF=3 -D G')
        status, out = self.told(source)
        self.assertRegex(out, r'linked with b, low-a, and with -DF=3 -DG=1 as they are -> \S+\n'
                              r'3 1 0 11\n$')
        self.units(a='-DF=3', b='')  # a library of a library counts too
        self.assertIn('\n3 -1 0 11\n', self.told(source)[1])
        # what the program has already is not said again
        self.assertRegex(self.told(source, '--flags=-DF=3')[1], r'low-a -> \S+\n3 -1 0 11\n$')
        self.units(main='-DF=3')  # a library that is not linked does not count
        self.assertIn('\n-1 -1 0 11\n', self.told(source)[1])

    def test_a_definition_that_some_of_a_library_s_objects_have_is_their_own(self):
        source = self.write('scratch/try.cpp', self.SHOWS)
        ninja = self.root / 'build/linux-gcc/build.ninja'
        ninja.write_text(ninja.read_text().replace('__any a.o\n', '__any a.o main.o\n'))
        self.units(a='-DF=3 -DG=2', main='-DG=2')
        with mock.patch.object(probe_build.Libraries, 'files', return_value=[]):
            self.assertIn('undefined', self.told(source)[1])
        self.assertEqual(probe_build.Libraries('linux-gcc').defined(['vtr/low-a/libvtr_low_a.a']),
                         {'G': '2'})

    def test_other_values_than_the_libraries_have_are_refused(self):
        source = self.write('scratch/try.cpp', self.SHOWS)
        self.units(a='-DF=3', b='-DF=3')
        for flag in ('-DF=4', '-DF', '-UF'):
            status, out = self.told(source, '--flags=' + flag)
            self.assertEqual(status, 2)
            self.assertIn('its libraries were compiled with -DF=3, and it is compiled with %s: two '
                          'layouts of one class' % flag.replace('-DF', '-DF=1')
                          if flag == '-DF' else 'is compiled with %s: two' % flag, out)
        self.assertFalse((self.root / 'build/probe/try').exists())
        self.units(a='-DF=3', b='-DF=4')
        self.assertIn('vtr/b/libvtr_b.a has F=4 and vtr/low-a/libvtr_low_a.a has F=3: no one '
                      'program links both', self.told(source)[1])

    def test_a_header_that_only_a_definition_brings_in_has_its_library_linked(self):
        source = self.write('scratch/try.cpp', '#include <vtr/a/a.hpp>\n#ifdef F\n#include <vtr/b/'
                            'b.hpp>\n#else\nint b() { return 0; }\n#endif\n'
                            'int main() { return a() + b(); }\n')
        self.units(a='-DF', b='-DG')
        status, out = self.told(source)
        self.assertEqual(status, 12)
        self.assertIn('linked with low-a, b, and with -DF=1 -DG=1 as they are', out)

    def test_a_missing_name_is_looked_up_in_the_libraries(self):
        self.build('linux-gcc', ['vtr_b', 'vtr_low_a'])
        source = self.write('scratch/try.cpp', 'int b(), nowhere();\n'
                                               'int main() { return b() + nowhere(); }\n')
        status, out = self.told(source)
        self.assertEqual(status, 2)
        self.assertIn('[FAIL] undefined:\n    b(): in b\n    nowhere(): in no library\n'
                      'give --link b\n2 of the 3 libraries of linux-gcc are built', out)
        self.write('scratch/try.cpp', 'int b();\nint main() { return b(); }\n')
        self.assertEqual(self.told(source, '--link', 'b')[0], 11)
        self.assertIn('--link c: no component', self.told(source, '--link', 'c')[1])

    def test_a_file_with_cases_gets_the_runner_s_main(self):
        source = self.write('scratch/try.cpp', '#include <vtr/testing/testing.hpp>\n'
                                               'int cases() { return 7; }\n')
        self.assertIn('\n7 case(s)\n', self.told(source)[1])
        source = self.write('scratch/try.cpp', 'int f() { return 7; }\n')
        self.assertIn('it has no main(): --functions compiles it alone', self.told(source)[1])

    def test_a_program_of_an_earlier_time_is_never_left(self):
        source = self.uses('vtr/a/a.hpp', '1')
        self.assertEqual(self.told(source, '--no-run')[0], 0)
        self.assertTrue((self.root / 'build/probe/try').is_file())
        self.uses('vtr/a/a.hpp', 'gone()')
        status, out = self.told(source)
        self.assertEqual(status, 1)
        self.assertRegex(out, r"scratch/try.cpp does not compile \(gcc\)\n.*error: .*gone")
        self.assertFalse((self.root / 'build/probe/try').exists())

    def test_each_string_of_flags_is_a_variant(self):
        source = self.uses('vtr/a/a.hpp', 'X')
        status, out = self.told(source, '--flags=-DX=1', '--flags=-DX=2', '--cxx', 'gcc')
        self.assertIn('(gcc -DX=1) -> build/probe/try-0\n1 1\n', out)
        self.assertIn('(gcc -DX=2) -> build/probe/try-1\n2 1\n', out)

    def test_a_header_is_compiled_alone(self):
        self.assertEqual(self.told(self.root / A, '--cxx', 'clang'), (
            0, '[ok] %s compiles alone (clang)\n' % A))
        self.write(A, 'std::size_t n();\n')
        self.assertEqual(self.told(self.root / A)[0], 1)

    def test_the_size_of_a_private_type_now_and_at_a_revision(self):
        self.commit()
        self.assertEqual(self.told(self.root / A, '--sizeof', 'keeper::node', '--cxx',
                                   'gcc,clang'), (0, ''.join(
                                       '%s: keeper::node: 3 bytes, aligned to 1\n' % c
                                       for c in ('gcc', 'clang'))))
        self.write(A, TREE[A].replace('char c[3]', 'int c[4]'))
        self.assertEqual(self.told(self.root / A, '--sizeof', 'keeper::node', '--sizeof', 'int',
                                   '--against', 'HEAD'), (
            0, 'gcc: keeper::node: 3 -> 16 bytes, aligned to 1 -> 4\n'
               'gcc: int: 4 -> 4 bytes, aligned to 4\n'))
        self.assertIn("'nope'", self.told(self.root / A, '--sizeof', 'nope')[1].replace('‘', "'")
                      .replace('’', "'"))

    def test_a_program_with_the_headers_and_libraries_of_a_revision(self):
        self.commit()
        self.write(A, TREE[A].replace('2 * x', '3 * x'))
        source = self.uses('vtr/a/a.hpp', 'twice(4)')
        self.assertIn('\n12 1\n', self.told(source)[1])
        self.assertIn('with the headers of HEAD -> build/probe/try\n8 1\n',
                      self.told(source, '--at', 'HEAD')[1])
        old = self.root / 'old/vtr_low_a'
        self.build('linux-gcc', ['vtr_low_a'])
        old.mkdir(parents=True)
        shutil.copy(self.root / 'build/linux-gcc/vtr/low-a/libvtr_low_a.a', old)
        self.write('libraries/core/low-a/src/a.cpp', 'int a() { return 5; }\n')
        self.built.clear()
        with mock.patch.object(probe_build.build_at, 'cached',
                               return_value=({'vtr_low_a': str(old)}, [])) as cached:
            out = self.told(self.uses('vtr/a/a.hpp', 'a()'), '--at', 'HEAD')[1]
        self.assertIn('\n1 1\n', out)
        self.assertEqual((cached.call_args.args[2:4], self.built), (
            ('linux-gcc', ['vtr_low_a']), []))

    def test_a_header_of_the_tree_is_no_answer_about_a_revision(self):
        self.commit()
        source = self.write('scratch/try.cpp', '#include "../%s"\nint main() {}\n' % A)
        status, out = self.told(source, '--at', 'HEAD')
        self.assertEqual(status, 2)
        self.assertIn("reads the tree's %s, and not that of HEAD" % A, out)
        self.write('scratch/beside.hpp', '')  # the program's own
        source = self.write('scratch/try.cpp', '#include "beside.hpp"\nint main() {}\n')
        self.assertEqual(self.told(source, '--at', 'HEAD')[0], 0)
        self.assertIn('nosuch is no file, no folder of headers and no revision',
                      self.told(source, '--against', 'nosuch')[1])

    def test_the_headers_of_three_revisions_are_kept(self):
        for i in range(4):
            self.write(A, TREE[A] + '// %d\n' % i)
            self.commit()
            there = Path(probe_build.extracted(probe_build.git('rev-parse', 'HEAD').strip()))
            self.assertEqual((there / A).read_text(), TREE[A] + '// %d\n' % i)
        self.assertEqual(len(list(there.parent.iterdir())), 3)
        self.assertFalse((there / 'libraries/core/b/src').exists())

    def test_a_folder_s_header_goes_before_the_tree_s(self):
        source = self.uses('vtr/a/a.hpp', 'twice(4)')
        mine = self.root / 'mine'
        self.write('mine/vtr/c/new.hpp', '')
        status, out = self.told(source, '--at', mine)
        self.assertEqual(status, 2)
        self.assertIn('try.cpp reads no header of', out)
        for folder in ('libraries', 'scratch'):  # with the tree's own, and with the program alone
            self.assertEqual(self.told(source, '--at', self.root / folder)[0], 2)
        self.write('mine/vtr/a/a.hpp', TREE[A].replace('2 * x', '5 * x'))
        self.assertIn('\n20 1\n', self.told(source, '--at', mine)[1])
        source = self.write('scratch/f.cpp', '#include <vtr/a/a.hpp>\n'
                                             'int f(int x) { return twice(x); }\n')
        status, out = self.told(source, '--against', mine)
        self.assertEqual(status, 1)
        self.assertIn('  f(int)\n', out)

    def test_a_folder_s_header_that_a_library_was_compiled_with_is_refused(self):
        mine = self.write('mine/vtr/a/a.hpp', TREE[A] + '#define MINE 4\n')
        self.build('linux-gcc', ['vtr_b', 'vtr_low_a'])
        both = self.uses('vtr/a/a.hpp>\n#include <vtr/b/b.hpp', 'b()')
        status, out = self.told(both, '--at', self.root / 'mine')
        self.assertEqual(status, 2)
        self.assertIn("it would link b, low-a, compiled with the tree's vtr/a/a.hpp", out)
        Path(mine).unlink()
        self.write('mine/vtr/c/new.hpp', '#define MINE 4\n')  # the tree has none
        both = self.uses('vtr/c/new.hpp>\n#include <vtr/b/b.hpp', 'b() + MINE')
        self.assertIn('\n15 1\n', self.told(both, '--at', self.root / 'mine')[1])

    def test_functions_by_size_and_by_name(self):
        source = self.write('scratch/try.cpp', 'int f(int x) { return x * 1000 / 7; }\n'
                                               'int g(int x) { return x; }\n')
        status, out = self.told(source, '--functions', '--cxx', 'gcc,clang')
        self.assertEqual(status, 0)
        self.assertRegex(out, r'(?s)^gcc: 2 of 2 function\(s\), \d+ bytes\n +\d+ bytes +\d+ '
                              r'instructions  f\(int\)\n +\d+ bytes +\d+ instructions  g\(int\)\n'
                              r'clang: .* +3 bytes +2 instructions  g\(int\)\n$')
        self.assertRegex(self.told(source, '--functions', r'^g\(int', '--cxx', 'clang')[1],
                         r'^clang: 1 of 2 function\(s\), 3 bytes\n.*g\(int\)\n$')
        self.assertEqual(self.told(source, '--functions', 'nosuch')[0], 2)
        self.assertEqual(self.told(source, '--against', source, '--functions', 'nosuch')[0], 2)

    def test_the_same_code_whatever_the_file_and_its_folder_are_called(self):
        text = '#include <source_location>\nconst char* f() { return __FILE__; }\n' \
               'const char* g() { return std::source_location::current().file_name(); }\n' \
               'int h(); int x = h();\n'
        one, two = self.write('scratch/a.cpp', text), self.write('other/b.cpp', text)
        self.assertEqual(self.told(one, '--against', two, '--cxx', 'gcc,clang')[0], 0)

    def test_what_differs(self):
        old = self.write('scratch/old.cpp', 'int f(int x) { return x; }\n'
                                            'const char* g() { return "a"; }\n')
        new = self.write('scratch/new.cpp', 'int f(int x) { return x + 1; }\n'
                                            'const char* g() { return "a"; }\nvoid h() {}\n')
        status, out = self.told(new, '--same-code', old, '--cxx', 'clang')
        self.assertEqual(status, 1)
        self.assertRegex(out, r'^\[DIFFERS\] clang: 3 function\(s\), 2 differ\n')
        self.assertIn('    3 bytes, 2 instructions -> 4 bytes, 2 instructions  f(int)\n', out)
        self.assertIn('    none -> 1 bytes, 1 instructions  h()\n', out)
        self.assertEqual(self.told(new, '--against', old, '--functions', '^g')[0], 0)
        self.write('scratch/new.cpp', Path(old).read_text().replace('"a"', '"b"'))
        status, out = self.told(new, '--against', old)
        self.assertEqual(status, 1)
        self.assertRegex(out, r'^\[DIFFERS\] gcc: 2 function\(s\), the same code, other constants '
                              r'or data\n    \.rodata\S*: 0000 6100 a\. -> 0000 6200 b\.\n$')

    def test_a_source_without_a_function_or_that_does_not_compile_is_no_answer(self):
        source = self.write('scratch/try.cpp', 'int x;\n')
        for args in (['--functions'], ['--against', source]):
            status, out = self.told(source, *args)
            self.assertEqual(status, 2)
            self.assertRegex(out, r'^\[INCOMPLETE\] gcc: \S+ has no function that is compiled')
        bad = self.write('scratch/bad.cpp', 'int x\n')
        self.assertEqual(self.told(source, '--against', bad)[0], 2)

    def test_instructions_are_counted_by_insn_py_with_those_of_the_other_headers(self):
        self.commit()
        self.write('tools/perf/insn.py', 'import sys\nprint(sys.argv[1:])\nsys.exit(4)\n')
        source = self.write('scratch/try.cpp', '#include <vtr/a/a.hpp>\n// BENCHMARK\n'
                                               'int main() {}\n')
        status, out = self.told(source, '--insn', '--against', 'HEAD', '--', '-k')
        self.assertEqual(status, 4)
        self.assertIn("['build/probe/try', '-k', '--base', 'build/probe/try-base']", out)
        self.assertIn("['build/probe/try', '-k']", self.told(source, '--insn', '--', '-k')[1])
        self.assertIn('--insn counts what a BENCHMARK repeats', self.told(
            self.uses('vtr/a/a.hpp', '1'), '--insn')[1])

    def test_nothing_is_read_while_a_mutant_is_in_the_tree(self):
        with mock.patch.object(probe.held, 'refusal', return_value='[REFUSED] x'):
            self.assertEqual(self.told(self.uses('vtr/a/a.hpp', '1')), (2, '[REFUSED] x\n'))

    def database(self, preset, *sources):
        self.write('build/%s/compile_commands.json' % preset, json.dumps([
            {'directory': str(self.root), 'file': source, 'command':
             '/usr/bin/g++-14 -O1 -DUNIT=%d -Werror -MD -MF x.d -o x.o -c %s' % (i, source)}
            for i, source in enumerate(sources)]))

    def test_a_preset_compiles_a_source_by_its_own_command_or_a_library_test_s(self):
        self.database('linux-gcc', 'examples/a.cpp', 'libraries/core/b/src/b.cpp',
                      'libraries/core/b/tests/t.cpp', 'scratch/own.cpp')
        self.assertIn('(linux-gcc) -> build/probe/try\n2 1\n', self.told(
            self.uses('vtr/a/a.hpp', 'UNIT'), '-p', 'linux-gcc')[1])
        self.assertIn('\n3 1\n', self.told(self.uses('vtr/a/a.hpp', 'UNIT', 'own.cpp'), '-p',
                                           'linux-gcc')[1])

    def test_an_image_s_source_is_compiled_and_not_linked(self):
        self.database('qemu-cortex-m', 'libraries/core/b/tests/t.cpp')
        status, out = self.told(self.uses('vtr/a/a.hpp', '1'), '-p', 'qemu-cortex-m')
        self.assertEqual(status, 0)
        self.assertIn('a program of qemu-cortex-m needs its board: --like TARGET', out)

    def test_the_headers_of_another_system_are_not_there(self):
        def systems(preset):
            return [d.split('/')[-3] for d in probe_build.include_dirs(preset) if '/hal/' in d]
        self.assertEqual([systems(p) for p in (None, 'linux-asan', 'windows-clang', 'kvm-x86_64')],
                         [['linux'], ['linux'], ['windows'], []])

    def test_a_program_of_windows_has_its_libraries_and_the_guard(self):
        self.database('windows-clang', 'libraries/core/b/tests/t.cpp')
        self.write('build/windows-clang/build.ninja', (
            'build vtr/b/vtr_b.lib: CXX_STATIC_LIBRARY_LINKER__any b.o || vtr/iocp/vtr_iocp.lib\n'
            'build vtr/iocp/vtr_iocp.lib: CXX_STATIC_LIBRARY_LINKER__any c.o\n'
            '  LINK_LIBRARIES = vtr/b/vtr_b.lib  -lws2_32.lib -lkernel32 -ldelayimp.lib\n'))
        self.write(probe_build.GUARD, 'int guard;\n')
        with mock.patch.object(self.check, 'build', return_value=True), \
                mock.patch.object(probe_build, 'link') as link:
            self.told(self.uses('vtr/b/b.hpp', 'b()'), '-p', 'windows-clang', '--no-run')
        words = link.call_args.args[1]
        exe = str(self.root / 'build/probe/try.exe')
        where = str(self.root / 'build/windows-clang/vtr') + '/'
        at = words.index(exe + '.o')
        self.assertIn('-fuse-ld=lld', words[:at])
        self.assertEqual(words[at + 1:], [exe + '.guard.o', where + 'b/vtr_b.lib',
                                          where + 'iocp/vtr_iocp.lib', '-lws2_32.lib', '-o', exe])


class Dumps(unittest.TestCase):
    """What functions() reads of objdump's text, and the names of functions on one line."""
    DUMP = ('Contents of section .strtab:\n 0000 61\nContents of section .rodata.CSWTCH.%d:\n'
            ' 0000 %s\nDisassembly of section .text._Z1fi:\n\n0000000000000000 <_Z1fi>:\n'
            '       0: 8d 47 01                     \tleal\t0x1(%%rdi), %%eax\n'
            '       3: f000 f800    \tbl\t0x8 <x>\n'
            '\t\t0000000000000004:  R_X86_64_PLT32\t.rodata.CSWTCH.%d-0x4\n')

    def test_bytes_and_instructions_of_a_function(self):
        code, data, size = probe.functions(self.DUMP % (7, '68', 7))
        self.assertEqual(size, {'_Z1fi': 7})
        self.assertEqual(probe.instructions(code['_Z1fi']), 2)
        self.assertEqual(code['_Z1fi'][0], 'leal 0x1(%rdi), %eax')
        self.assertEqual(len(data), 1)  # .strtab holds the names of the source

    def test_a_table_goes_by_what_it_holds_and_not_by_its_number(self):
        one = probe.functions(self.DUMP % (7, '68', 7))
        self.assertEqual(one, probe.functions(self.DUMP % (9, '68', 9)))
        self.assertNotEqual(one[0], probe.functions(self.DUMP % (7, '69', 7))[0])

    def test_a_long_name_is_shortened_from_its_inside(self):
        self.assertEqual(probe.brief('f<int>(x)'), 'f<int>(x)')
        long = 'vtr::a<vtr::b<%s>, int>::run(vtr::c<2>)' % ('x' * 200)
        self.assertEqual(probe.brief(long), 'vtr::a<vtr::b<>, int>::run(vtr::c<>)')
        self.assertEqual(probe.brief(long.replace('int', 'n' * 100)), 'vtr::a<>::run(vtr::c<>)')
        self.assertEqual(len(probe.brief('y' * 300)), probe.NAME)

    def test_the_component_of_a_public_header(self):
        for path, name in (('/r/libraries/core/b/include/vtr/b.hpp', 'b'),
                           ('/r/hal/virtio/include/vtr/x.hpp', 'virtio'),
                           ('/r/hal/linux/net-linux/include/vtr/x.hpp', 'net-linux'),
                           ('/r/tools/testing/include/vtr/x.hpp', 'testing'),
                           ('/usr/include/stdio.h', None)):
            self.assertEqual(probe_build.component_of(path), name)


@unittest.skipUnless(shutil.which('ninja'), 'no ninja')
class Like(Case):
    """--like, on the build tree of linked_tree.py."""

    def setUp(self):
        super().setUp()
        self.builds = True
        self.source = self.write('s/try.cpp', '')

    def build(self, preset, targets):
        self.built.append((preset, *targets))
        return self.builds

    def test_the_source_takes_the_place_of_the_first_and_the_guard_stays(self):
        build = linked_tree.make(self.root)
        status, out = self.told(self.source, '--like', 'lamp', '-p', 'windows-clang',
                                '--flags=-DY', '--no-run')
        self.assertEqual(status, 0, out)
        exe = str(self.root / 'build/probe/try.exe')
        self.assertEqual(linked_tree.built(exe + '.o')[1], [
            '-I%s/src/include' % self.root, '-Dx=1', '-DY', '-Wno-error', '-MD', '-MF',
            exe + '.o.d', '-c', self.source, '-o', exe + '.o'])
        where, words = linked_tree.built(exe)
        self.assertEqual(where, str(build))
        self.assertEqual(words[1:4], [exe + '.o', *linked_tree.OBJECTS[1:]])
        self.assertIn('v/net/vtr_net.lib', words)
        self.assertRegex(out, r'\(windows-clang\), in place of lamp.cpp of lamp -> ')
        self.assertFalse((build / 'v/lamp').exists())  # nothing is written into the build

    def test_a_program_for_another_machine_is_linked_and_not_run(self):
        for preset in ('kvm-x86_64', 'linux-aarch64'):
            linked_tree.make(self.root, preset)
            status, out = self.told(self.source, '--like', 'lamp', '-p', preset)
            self.assertEqual(status, 0)
            self.assertRegex(out, r'\[ok\] compiled .*\n\[note\] not run: ')

    def test_what_stops_it(self):
        linked_tree.make(self.root, 'linux-gcc')
        self.assertEqual(self.told(self.write('s/bad.cpp', ''), '--like', 'lamp')[0], 1)
        status, out = self.told(self.source, '--like', 'both')
        self.assertEqual((status, out), (1, '[FAIL] --like: both is a group of targets, not one '
                                            'program\n'))
        self.builds = False
        self.assertEqual(self.told(self.source, '--like', 'lamp'), (
            2, '[FAIL] lamp is not built, so nothing is linked like it\n'))

    def test_the_other_sources_of_a_program_keep_the_headers_of_the_tree(self):
        linked_tree.make(self.root, 'linux-gcc')
        for path, text in (('src/lamp.cpp', ''), ('src/more.cpp', '#include <vtr/one.hpp>\n'),
                           ('src/iocp_loopback_only.cpp', ''), ('src/include/vtr/one.hpp', ''),
                           ('libraries/net/tests/other.cpp', ''),
                           ('libraries/core/c/include/vtr/one.hpp', ''), ('mine/vtr/one.hpp', ''),
                           ('s/try.cpp', '#include <vtr/one.hpp>\n')):
            self.write(path, text)
        shutil.rmtree(self.root / 'libraries/core/c/include')
        (self.root / 'libraries/core/c/include').symlink_to(self.root / 'src/include')
        subprocess.run(['ninja', '-C', self.root / 'build/linux-gcc', 'lamp'], check=True,
                       stdout=subprocess.DEVNULL)
        status, out = self.told(self.source, '--like', 'lamp', '--at', self.root / 'mine')
        self.assertEqual(status, 2, out)
        self.assertIn('more.cpp.obj, compiled with the tree\'s vtr/one.hpp', out)

    def test_code_is_compiled_as_it_is(self):
        linked_tree.make(self.root, 'linux-gcc')
        way, = probe_build.ways(['linux-gcc'], None, 'lamp', ['-DY'], 'f.hpp')
        self.assertEqual((way.name, way.command), ('linux-gcc', [
            str(self.root / 'cc'), '-I%s/src/include' % self.root, '-Dx=1', '-DY']))


if __name__ == '__main__':
    unittest.main()
