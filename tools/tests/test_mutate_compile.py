"""tools/mutate/compile.py: the compile pre-pass's pieces, with a compile database of the
test's own."""
import importlib
import importlib.util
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

    def test_unplaceable_files_are_unchecked(self):
        Path(self.d, 'x.txt').write_text('')
        self.assertEqual(build.compile_check(os.path.join(self.d, 'x.txt'), self.db)[0],
                         'unchecked')
        Path(self.d, 'lone.cpp').write_text('')
        self.assertEqual(build.compile_check(os.path.join(self.d, 'lone.cpp'), self.db)[0],
                         'unchecked')


if __name__ == '__main__':
    unittest.main()
