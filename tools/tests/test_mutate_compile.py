"""tools/mutate/compile.py: the compile pre-pass's pieces, with a compile database of the
test's own."""
import contextlib
import importlib
import importlib.util
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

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


build = load('compile')


class Compile(unittest.TestCase):
    """The compile pre-pass's pieces, with a compile database of the test's own."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.d = self.dir.name
        Path(self.d, 'h.hpp').write_text('inline int h() { return 1; }\n')
        Path(self.d, 'a.cpp').write_text('#include "h.hpp"\nint f() { return h(); }\n')
        Path(self.d, 'other.cpp').write_text('int g() { return 2; }\n')
        Path(self.d, 'compile_commands.json').write_text(json.dumps([
            {'directory': self.d, 'file': os.path.join(self.d, f), 'output': f + '.o',
             'command': '/usr/bin/g++-14 -Werror -MD -MT %s.o -MF %s.d -o %s.o -c %s'
                        % (f, f, f, os.path.join(self.d, f))}
            for f in ('other.cpp', 'a.cpp')]))
        self.db = build.CompileDb(self.d)

    def tearDown(self):
        self.dir.cleanup()

    def test_syntax_command_writes_nothing(self):
        cmd = build.syntax_command(self.db.units[0])
        self.assertEqual(cmd[:2], ['/usr/bin/g++-14', '-Werror'])
        self.assertEqual(cmd[cmd.index('-o') + 1], os.devnull)
        for flag in ('-MD', '-MT', '-MF', 'other.cpp.o', 'other.cpp.d'):
            self.assertNotIn(flag, cmd)

    def test_a_header_finds_a_unit_that_includes_it(self):
        self.assertEqual(self.db.unit_for(os.path.join(self.d, 'h.hpp'))['file'],
                         os.path.join(self.d, 'a.cpp'))
        self.assertIsNone(self.db.unit_for(os.path.join(self.d, 'nobody.hpp')))

    def test_ninja_deps_name_the_including_units(self):
        text = ('other.cpp.o: #deps 2, deps mtime 1 (VALID)\n    other.cpp\n    h.hpp\n\n'
                'a.cpp.o: #deps 1, deps mtime 1 (VALID)\n    a.cpp\n\n')
        self.assertEqual(build.parse_ninja_deps(text),
                         {'other.cpp.o': ['other.cpp', 'h.hpp'], 'a.cpp.o': ['a.cpp']})
        Path(self.d, '.ninja_deps').write_text('')
        self.db._deps = {os.path.join(self.d, 'other.cpp.o'): {os.path.join(self.d, 'h.hpp')}}
        self.assertEqual(self.db.unit_for(os.path.join(self.d, 'h.hpp'))['file'],
                         os.path.join(self.d, 'other.cpp'))

    def test_a_unit_of_the_test_is_preferred(self):
        Path(self.d, 'other.cpp').write_text('#include "h.hpp"\n')
        units = json.loads(Path(self.d, 'compile_commands.json').read_text())
        units[1]['output'] = 'CMakeFiles/t.dir/a.cpp.o'
        Path(self.d, 'compile_commands.json').write_text(json.dumps(units))
        db = build.CompileDb(self.d)
        self.assertEqual(db.unit_for(os.path.join(self.d, 'h.hpp'))['file'],
                         os.path.join(self.d, 'other.cpp'))
        self.assertEqual(db.unit_for(os.path.join(self.d, 'h.hpp'), 't')['file'],
                         os.path.join(self.d, 'a.cpp'))

    @unittest.skipUnless(os.path.exists('/usr/bin/g++-14'), 'needs g++-14')
    def test_a_header_mutant_is_compiled_through_its_unit(self):
        h = os.path.join(self.d, 'h.hpp')
        self.assertEqual(build.compile_check(h, self.db)[0], 'built')
        Path(h).write_text('inline int h() { return 1 }\n')
        verdict, why = build.compile_check(h, self.db)
        self.assertEqual(verdict, 'invalid')
        self.assertIn('a.cpp', why)
        self.assertFalse(list(Path(self.d).glob('*.o')))

    def test_a_header_is_compiled_through_every_unit_of_the_test_that_includes_it(self):
        # t's template body is instantiated in t's second source only: a mutant that breaks
        # it compiles in the first.
        h = os.path.join(self.d, 'h.hpp')
        Path(h).write_text('template <class T> int t(T x) { return x + 1; }\n')
        Path(self.d, 'a.cpp').write_text('#include "h.hpp"\nint f() { return 1; }\n')
        Path(self.d, 'b.cpp').write_text('#include "h.hpp"\nint k() { return t(1); }\n')
        units = json.loads(Path(self.d, 'compile_commands.json').read_text())
        b = dict(units[1], file=os.path.join(self.d, 'b.cpp'), output='CMakeFiles/t.dir/b.cpp.o',
                 command=units[1]['command'].replace('a.cpp', 'b.cpp'))
        c = dict(b, file=os.path.join(self.d, 'other.cpp'), output='CMakeFiles/t.dir/c.cpp.o')
        units[1]['output'] = 'CMakeFiles/t.dir/a.cpp.o'
        Path(self.d, 'compile_commands.json').write_text(json.dumps(units + [b, c]))
        db = build.CompileDb(self.d)
        db._deps = {os.path.join(self.d, 'CMakeFiles/t.dir', f + '.o'): {h}
                    for f in ('a.cpp', 'b.cpp')}
        self.assertEqual([os.path.basename(u['file']) for u in db.units_for(h, 't')],
                         ['a.cpp', 'b.cpp'])
        # Another test's, or no test: the first unit alone, as before.
        self.assertEqual([os.path.basename(u['file']) for u in db.units_for(h, 'u')], ['a.cpp'])
        self.assertEqual(len(db.units_for(h)), 1)
        self.assertEqual(db.units_for(os.path.join(self.d, 'nobody.hpp'), 't'), [])
        if not os.path.exists('/usr/bin/g++-14'):
            self.skipTest('needs g++-14')
        self.assertEqual(build.compile_check(h, db, 't')[0], 'built')
        Path(h).write_text('template <class T> int t(T x) { return x.size(); }\n')
        self.assertEqual(build.compile_check(h, db, 'u')[0], 'built')  # a.cpp alone
        verdict, why = build.compile_check(h, db, 't')
        self.assertEqual(verdict, 'invalid')
        self.assertIn('(b.cpp)', why)

    def test_unplaceable_files_are_unchecked(self):
        Path(self.d, 'x.txt').write_text('')
        self.assertEqual(build.compile_check(os.path.join(self.d, 'x.txt'), self.db)[0],
                         'unchecked')
        Path(self.d, 'lone.cpp').write_text('')
        self.assertEqual(build.compile_check(os.path.join(self.d, 'lone.cpp'), self.db)[0],
                         'unchecked')


@unittest.skipUnless(os.path.exists('/usr/bin/g++-14'), 'needs g++-14')
class Pass(unittest.TestCase):
    """compile_pass over a tree of the test's own, its database in build/linux-gcc/."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        root = self.root = self.dir.name
        Path(root, 'a.cpp').write_text('int f() { return 1; }\n')
        Path(root, 'b.cpp').write_text('#include "made_by_the_build.hpp"\n'
                                       'int g() { return 2; }\n')
        os.makedirs(os.path.join(root, 'build', 'linux-gcc'))
        Path(root, 'build', 'linux-gcc', 'compile_commands.json').write_text(json.dumps([
            {'directory': root, 'file': os.path.join(root, f), 'output': f + '.o',
             'command': '/usr/bin/g++-14 -o %s.o -c %s' % (f, os.path.join(root, f))}
            for f in ('a.cpp', 'b.cpp')]))
        self.tree = load('apply').Tree(root, os.path.join(root, 'save'))

    def tearDown(self):
        self.dir.cleanup()

    def test_a_broken_mutant_is_invalid_and_one_whose_unit_never_built_is_unchecked(self):
        muts = [(0, {'file': 'a.cpp', 'from': 'return 1;', 'to': 'return 1'}),
                (1, {'file': 'a.cpp', 'from': 'return 1;', 'to': 'return 3;'}),
                (2, {'file': 'b.cpp', 'from': 'return 2;', 'to': 'return 2'})]
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            keep, invalid = build.compile_pass(muts, 'linux-gcc', self.tree)
        self.assertEqual(invalid, 1, out.getvalue())
        self.assertEqual([i for i, _ in keep], [1, 2])
        self.assertIn('[INVALID] #0 ', out.getvalue())
        self.assertIn('3 mutant(s), 1 built, 1 did not, 1 unchecked', out.getvalue())
        self.assertEqual(Path(self.root, 'a.cpp').read_text(), 'int f() { return 1; }\n')


if __name__ == '__main__':
    unittest.main()
