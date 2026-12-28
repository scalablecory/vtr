"""tools/mutants_build.py: whether the mutants of new mutation entries compile, within a time, in a
repository of the test's own with a compile database. Mutations:
tools/tests/mutants_build_mutations.json."""
import contextlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mutants_build  # noqa: E402
import mutate_tree  # noqa: E402

GCC = '/usr/bin/g++-14'


@unittest.skipUnless(os.path.exists(GCC), 'needs g++-14')
class NewEntries(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(d.name).resolve()
        self.write('.gitignore', 'build/\n')
        self.write('a.cpp', 'int f() { return 1; }\n')
        self.write('broken.cpp', '#include "not_made_yet.hpp"\nint g() { return 1; }\n')
        self.write('t.py', 'x = 1\n')
        self.database()
        self.spec(self.entry('a.cpp', ' return 1;', ' return'))
        mutate_tree.git(self.root, 'init', '-q')
        mutate_tree.git(self.root, 'add', '-A')
        mutate_tree.git(self.root, 'commit', '-q', '-m', 'x')
        self.old = self.entry('a.cpp', ' return 1;', ' return')

    def write(self, path, text):
        path = self.root / path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def database(self, before=''):
        self.write('build/linux-gcc/compile_commands.json', json.dumps([
            {'directory': str(self.root), 'file': str(self.root / f), 'output': f + '.o',
             'command': '%s%s -o %s.o -c %s' % (before, GCC, f, self.root / f)}
            for f in ('a.cpp', 'broken.cpp')]))

    @staticmethod
    def entry(file, old, new, **more):
        return dict({'file': file, 'from': old, 'to': new, 'cmd': 'true', 'why': new}, **more)

    def spec(self, *entries):
        self.write('x_mutations.json', json.dumps(entries))

    def run_it(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = mutants_build.main(list(args), str(self.root))
        return status, out.getvalue()

    def test_a_new_entry_whose_mutant_does_not_compile_fails(self):
        self.assertEqual(self.run_it(), (0, 'mutants_build: 0 new, 0 built, 0 did not, '
                                            '0 not known\n'))  # the old one is main's to mend
        self.spec(self.old, self.entry('a.cpp', 'return 1;', 'return 2;'),
                  self.entry('a.cpp', 'return 1;', 'return 1'), self.entry('t.py', '1', '('))
        status, out = self.run_it()
        self.assertEqual(status, 1)
        self.assertIn('[INVALID] x_mutations.json#2: the mutant does not build (a.cpp): ', out)
        self.assertIn('[INVALID] x_mutations.json#3: the mutant does not compile: ', out)
        self.assertIn('mutants_build: 3 new, 1 built, 2 did not, 0 not known\n', out)
        self.assertEqual((self.root / 'a.cpp').read_text(), 'int f() { return 1; }\n')

    def old_ones(self):
        """Two entries that main has: of a line, and of one twelve lines below it."""
        self.write('b.cpp', 'int g(int one) {\n  const int two = one;\n  return two;\n}\n' + (
            '\n' * 8) + 'int h() { return 1; }\n' + '\n' * 5)
        self.write('build/linux-gcc/compile_commands.json', json.dumps([
            {'directory': str(self.root), 'file': str(self.root / 'b.cpp'), 'output': 'b.o',
             'command': GCC + ' -Werror=unused-variable -o b.o -c %s' % (self.root / 'b.cpp')}]))
        self.spec(self.entry('b.cpp', 'return two;', 'return one;'),
                  self.entry('b.cpp', 'return 1;', 'return 2'))  # never built
        mutate_tree.git(self.root, 'add', '-A')
        mutate_tree.git(self.root, 'commit', '-q', '-m', 'two')

    def test_an_old_entry_near_a_changed_line_whose_mutant_no_longer_builds_fails(self):
        self.old_ones()
        text = (self.root / 'b.cpp').read_text()
        self.assertIn(' 0 new, 0 built', self.run_it()[1])
        self.write('b.cpp', text.replace('one', 'first'))
        status, out = self.run_it()
        self.assertEqual(status, 1)
        self.assertIn('[INVALID] x_mutations.json#0: the mutant does not build (b.cpp): ', out)
        self.assertIn('mutants_build: 0 new and 1 old within 5 lines of a change, 0 built, 1 did '
                      'not, 0 not known\n', out)
        self.assertEqual(self.run_it('--of', 'b.cpp')[0], 1)
        self.assertEqual(self.run_it('--of', 'a.cpp', 'x_mutations.json')[0], 0)
        self.write('b.cpp', text + '// six lines below the second\n')
        self.assertIn(' 0 new, 0 built', self.run_it()[1])
        # One that has lost its line is --check-spec's to tell.
        self.write('b.cpp', text.replace('return two', 'return  two'))
        self.assertEqual(self.run_it()[0], 0)

    def test_an_old_entry_that_a_run_proved_at_this_code_is_not_compiled(self):
        self.old_ones()
        self.write('b.cpp', (self.root / 'b.cpp').read_text().replace('one', 'first'))
        with patch.object(mutants_build.proven.Proofs, 'proven',
                          side_effect=lambda entries: {id(m) for m in entries}):
            self.assertIn(' 0 new, 0 built', self.run_it()[1])

    def test_old_entries_near_a_line_that_a_merge_brings_are_not_compiled(self):
        self.old_ones()
        first = mutate_tree.git(self.root, 'rev-parse', 'HEAD')
        text = (self.root / 'b.cpp').read_text()
        for branch, file, new in (('work', 'b.cpp', text.replace('one', 'first')),
                                  ('main', 'z.txt', '')):
            mutate_tree.git(self.root, 'checkout', '-q', '-B', branch, first)
            self.write(file, new)
            mutate_tree.git(self.root, 'add', '-A')
            mutate_tree.git(self.root, 'commit', '-q', '-m', branch)
        mutate_tree.git(self.root, 'merge', '-q', '--no-commit', '--no-ff', 'work')
        self.assertIn('mutants_build: 0 new, 0 built', self.run_it()[1])
        self.write('b.cpp', text.replace('one', 'mine'))  # the merger's own
        self.assertIn(' 1 old within', self.run_it()[1])

    def test_of_looks_at_the_named_specs_only(self):
        self.spec(self.old, self.entry('a.cpp', 'return 1;', 'return 1'))
        self.write('y_mutations.json', json.dumps([self.entry('a.cpp', 'return 1;', 'return 2;')]))
        self.assertIn(': 2 new, 1 built, 1 did not', self.run_it()[1])
        self.assertIn(': 1 new, 1 built, 0 did not', self.run_it('--of', 'y_mutations.json')[1])
        self.assertIn(': 0 new', self.run_it('--of')[1])

    def test_what_cannot_be_compiled_here_is_named_and_is_no_failure(self):
        self.spec(self.old, self.entry('broken.cpp', 'return 1;', 'return 2;'),
                  self.entry('broken.cpp', 'return 1;', 'return 3;'),
                  self.entry('a.cpp', 'return 1;', 'return 2;', preset='qemu'))
        status, out = self.run_it()
        self.assertEqual(status, 0, out)
        self.assertIn('[note] not known to build: x_mutations.json: 1-2 (its file does not build '
                      'unchanged either)\n', out)
        self.assertIn('[note] not known to build: x_mutations.json: 3 (', out)

    def test_it_ends_in_time_and_names_the_rest(self):
        self.database('/bin/sh -c "sleep 3" ')
        self.spec(self.old, *(self.entry('a.cpp', 'return 1;', 'return %d;' % n)
                              for n in range(2, 5)))
        began = time.monotonic()
        status, out = self.run_it('--seconds', '0.5', '-j', '1')
        self.assertLess(time.monotonic() - began, 8)  # they take 9
        self.assertIn('[note] not known to build: x_mutations.json: 1-3 (its compile timed out)\n',
                      out)
        self.assertEqual(status, 0)

    def test_each_of_a_long_list_is_judged_and_none_is_prepared_after_the_time(self):
        self.spec(self.old, self.entry('a.cpp', 'return 1;', 'return 1'),
                  *(self.entry('a.cpp', 'return 1;', 'return %d;' % n) for n in range(2, 9)))
        self.assertIn(' 8 new, 7 built, 1 did not', self.run_it('-j', '1')[1])
        with patch.object(mutants_build.compile_, 'Check') as begun:
            status, out = self.run_it('--seconds', '0')
        self.assertEqual((status, begun.call_count), (0, 0))
        self.assertIn(' 8 new, 0 built, 0 did not, 8 not known', out)

    def test_an_entry_that_a_run_has_judged_is_not_compiled_again(self):
        self.spec(self.old, self.entry('a.cpp', 'return 1;', 'return 1'))
        for verdict, new in (('survived', 0), ('killed', 0), ('invalid', 1), (None, 1)):
            with patch.object(mutants_build.unproven, 'unproven',
                              return_value=([('x_mutations.json', 1, verdict)], 1)):
                self.assertIn('mutants_build: %d new' % new, self.run_it()[1])

    def test_the_entries_that_a_merge_brings_are_not_compiled(self):
        broken = self.entry('a.cpp', 'return 1;', 'return 1')
        first = mutate_tree.git(self.root, 'rev-parse', 'HEAD')
        for branch, spec in (('work', 'y_mutations.json'), ('main', 'z.txt')):
            mutate_tree.git(self.root, 'checkout', '-q', '-B', branch, first)
            self.write(spec, json.dumps([broken]))
            mutate_tree.git(self.root, 'add', '-A')
            mutate_tree.git(self.root, 'commit', '-q', '-m', branch)
        mutate_tree.git(self.root, 'merge', '-q', '--no-commit', '--no-ff', 'work')
        self.assertIn('mutants_build: 0 new', self.run_it()[1])
        self.spec(self.old, broken)  # the merger's own
        self.assertIn('mutants_build: 1 new, 0 built, 1 did not', self.run_it()[1])

    def test_without_namespaces_only_python_is_compiled(self):
        self.spec(self.old, self.entry('a.cpp', 'return 1;', 'return 1'),
                  self.entry('t.py', '1', '2'))
        with patch.object(mutants_build.compile_.shown, 'works', return_value=False):
            status, out = self.run_it()
        self.assertEqual(status, 0)
        self.assertIn('x_mutations.json: 1 (a mutant cannot be shown', out)
        self.assertIn(' 2 new, 1 built,', out)


if __name__ == '__main__':
    unittest.main()
