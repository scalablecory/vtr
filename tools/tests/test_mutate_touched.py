"""`tools/mutate.py --touched`: which mutation entries a change of a source or a header made
stale, in a repository of the test's own with a compile database. Mutations:
tools/tests/mutate_touched_mutations.json."""
import contextlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mutate_tree  # noqa: E402
from mutate import cli  # noqa: E402
from mutate import touched  # noqa: E402

GCC = '/usr/bin/g++-14'
NEAR, FAR = 'lib/include/near.hpp', 'lib/include/far.hpp'
FILES = {
    FAR: 'inline int size() { return 1; }\ninline int unused() { return 1; }\n',
    NEAR: '#include "far.hpp"\n',
    'near.cpp': '#include "near.hpp"\nint n() { return 1; }\nint* p() { return nullptr; }\n',
    'far.cpp': '#include "far.hpp"\nint f() { return 1; }\n',
    'alone.cpp': 'int a() { return 1; }\n',
    't.py': 'x = 1\n',
    '.gitignore': 'build/\n',
}
DOC = 'Mutates.\n\nHelp.\n'


@unittest.skipUnless(os.path.exists(GCC), 'needs g++-14')
class Touched(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(d.name).resolve()
        for path, text in FILES.items():
            self.write(path, text)
        self.write('build/linux-gcc/compile_commands.json', json.dumps([
            {'directory': str(self.root), 'file': str(self.root / f), 'output': f + '.o',
             'command': '%s -Werror -Wall -Ilib/include -o %s.o -c %s' % (GCC, f, self.root / f)}
            for f in FILES if f.endswith('.cpp')]))
        # In the order in which nothing is likelier: by their distance to far.hpp alone.
        self.entries = [
            self.entry('alone.cpp', 'return 1;', 'return 2;'),
            self.entry('near.cpp', 'return 1;', 'return 2;'),
            self.entry('near.cpp', 'return 1;', 'return size();'),
            self.entry('far.cpp', 'return 1;', 'return 2;'),
            self.entry('t.py', '1', '2')]
        self.spec(*self.entries)
        self.git('init', '-q', '-b', 'main')
        self.commit('base')
        self.git('checkout', '-q', '-b', 'work')

    def git(self, *args):
        return mutate_tree.git(self.root, *args)

    def commit(self, name):
        self.git('add', '-A')
        self.git('commit', '-q', '-m', name)

    def write(self, path, text):
        path = self.root / path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    @staticmethod
    def entry(file, old, new, **more):
        return dict({'file': file, 'from': old, 'to': new, 'cmd': 'true', 'why': 'because'}, **more)

    def spec(self, *entries, name='x_mutations.json'):
        self.write(name, json.dumps(entries))

    def run_it(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = cli.main(DOC, ['--touched', *args], str(self.root))
        return status, out.getvalue()

    def chosen(self, rev=None):
        return [i for _, i in touched.chosen(str(self.root),
                                             touched.base_of(str(self.root), rev))[0]]

    def test_a_changed_type_names_the_entry_whose_mutant_used_it(self):
        self.write(FAR, FILES[FAR].replace('int size()', 'char* size()').replace('return 1;',
                                                                                'return 0;', 1))
        self.commit('a char*')  # committed or not, it is the branch's change
        status, out = self.run_it()
        self.assertEqual(status, 1, out)
        self.assertIn('[INVALID] x_mutations.json#2: the mutant does not build (near.cpp): ', out)
        self.assertIn('; its why: because\n', out)
        self.assertEqual(out.count('[INVALID]'), 1)
        self.assertIn('1 file(s) of code changed since ', out)
        self.assertIn(': 3 entries of them or of what includes them, 0 proven at this code, 3 to '
                      'compile\n', out)
        self.assertTrue(out.endswith('mutate: --touched: 2 built, 1 did not, 0 not known, 0 not '
                                     'reached\n'), out)
        self.assertEqual((self.root / 'near.cpp').read_text(), FILES['near.cpp'])

    def test_a_lost_line_is_named_once(self):
        self.write('alone.cpp', 'int a() { return 3; }\n')
        status, out = self.run_it()
        self.assertEqual(status, 1)
        self.assertEqual(out.count('x_mutations.json#0'), 1, out)
        self.assertIn('[STALE] x_mutations.json#0', out)
        self.assertIn('0 not reached; and entries without their line, above\n', out)

    def test_the_likeliest_are_compiled_first(self):
        self.write(FAR, FILES[FAR].replace('size()', 'size(int = 0)'))
        self.assertEqual(self.chosen(), [2, 3, 1])  # it names size(); then the nearer one
        self.write('near.cpp', FILES['near.cpp'] + 'int more;\n')
        self.assertEqual(self.chosen(), [1, 2, 3])  # a changed file's own come before
        self.spec(*self.entries, self.entry('alone.cpp', '1', '3'))
        self.assertEqual(self.chosen(), [1, 2, 5, 3])  # and a new entry, whatever it is of

    def test_a_rare_name_comes_before_a_common_one(self):
        self.spec(self.entry('near.cpp', 'return 1;', 'return 2;'),
                  *(self.entry('far.cpp', 'return 1;', 'return count(%d);' % n) for n in (3, 4)),
                  self.entry('near.cpp', 'return 1;', 'return size();'))
        self.commit('entries')
        self.write(FAR, FILES[FAR] + 'int count(int);\n#define size size\n')
        self.assertEqual(self.chosen('HEAD'), [3, 1, 2, 0])

    def test_a_comment_and_an_unrelated_file_touch_none(self):
        self.write(FAR, '// What it is.\n' + FILES[FAR])
        self.write('new.cpp', 'int x;\n')
        status, out = self.run_it()
        self.assertEqual((status, self.chosen()), (0, []))
        self.assertIn('0 entries of them', out)

    def test_a_rev_takes_the_changes_since_it(self):
        self.write('alone.cpp', FILES['alone.cpp'] + 'int x;\n')
        self.commit('one')
        self.write('t.py', 'x = 1\ny = 2\n')
        self.assertEqual((self.chosen(), self.chosen('HEAD')), ([0, 4], [4]))
        status, out = self.run_it('nosuch')
        self.assertEqual(status, 2)
        self.assertIn('no commit to compare with: nosuch', out)

    def test_what_an_open_merge_brings_does_not_count(self):
        self.write('alone.cpp', FILES['alone.cpp'] + 'int x;\n')
        self.commit('mine')
        self.git('checkout', '-q', 'main')
        self.write(FAR, FILES[FAR] + 'int y();\n')
        self.commit('theirs')
        self.git('checkout', '-q', 'work')
        self.git('merge', '-q', '--no-commit', '--no-ff', 'main')
        self.assertEqual(self.chosen(), [0])
        self.commit('merged')
        self.assertEqual(self.chosen(), [0])

    def test_it_stops_in_time_and_says_what_it_did_not_reach(self):
        self.write(FAR, FILES[FAR] + 'int y();\n')
        with patch.object(touched, 'LIMIT', 0):
            status, out = self.run_it()
            self.assertEqual(status, 3, out)
            self.assertIn('the likeliest first: 3 mutants not compiled, of 1 specs; --yes', out)
            self.assertIn('0 built, 0 did not, 0 not known, 3 not reached\n', out)
            self.assertNotIn('[note]', out)
            status, out = self.run_it('--yes')
            self.assertEqual(status, 0, out)
            self.assertIn('3 built, 0 did not, 0 not known, 0 not reached\n', out)

    def test_an_entry_proven_at_this_code_is_not_compiled(self):
        self.write('alone.cpp', FILES['alone.cpp'] + 'int x;\n')
        with patch.object(touched.proven.Proofs, 'proven', lambda _, ms: {id(m) for m in ms}):
            self.assertIn('1 proven at this code, 0 to compile', self.run_it()[1])

    def test_it_refuses_beside_a_run_and_with_another_selection(self):
        with patch.object(touched.held, 'holder', return_value='?'):
            status, out = self.run_it()
        self.assertEqual(status, 2)
        self.assertIn('[REFUSED] tools/mutate.py (PID ?)', out)
        for more in (['--only', 'new'], ['--spec', 'x_mutations.json'], ['-p', 'p'], ['--list']):
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()) as err:
                self.run_it('HEAD', *more)
            self.assertIn('--touched picks the entries itself', err.getvalue())


if __name__ == '__main__':
    unittest.main()
