"""tools/mutate/selection.py: what `mutate.py --near-hunks N` and `--only never-ran` keep of the
entries that `--since` selects, and the reason of each that they leave out. The tool runs in a
repository of the test's own. Mutations: mutate_mutations.json."""
import json
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from mutate import selection  # noqa: E402
import test_mutate_since  # noqa: E402

LINES = ['A%d = %d' % (i, i) for i in range(1, 31)]


def entry(line, why, file='tools/t.py', **more):
    return {'file': file, 'from': line, 'to': line.replace('A', 'B'),
            'cmd': 'grep -q "^%s$" %s' % (line, file), 'why': why, **more}


class Closing(test_mutate_since.WithTool):
    """main has a spec with entries for seven of a file's 30 lines, all of which `--since` selects
    once the file's scope changed."""

    def setUp(self):
        super().setUp()
        self.write('.gitignore', 'build/\n')
        self.write('tools/t.py', '\n'.join(LINES) + '\n')
        self.old = [entry(LINES[i], 'line %d' % (i + 1)) for i in (1, 6, 9, 10, 12, 20, 29)]
        self.spec(self.old)
        self.commit('specs')
        self.git('checkout', '-q', '-b', 'work')

    def spec(self, entries, name='one'):
        self.write(name + '_mutations.json', json.dumps(entries))

    def commit(self, text):
        self.git('add', '-A')
        self.git('commit', '-q', '-m', text)

    def change(self, *lines, gone=()):
        text = [t + ' + 0' if i in lines else t for i, t in enumerate(LINES, 1)
                if i not in gone]
        self.write('tools/t.py', '\n'.join(text) + '\n')

    def shown(self, *args, status=0):
        p = self.run_tool(*args)
        self.assertEqual(p.returncode, status, p.stdout + p.stderr)
        return p

    def near(self, number, *more):
        return self.shown('--since', 'main', '--near-hunks', str(number), '--indices',
                          *more).stdout

    def test_an_old_entry_within_n_lines_of_a_changed_one_runs(self):
        self.change(8)  # entries at 2, 7, 10, 11, 13, 21, 30
        self.assertIn('one_mutations.json: 1\n', self.near(1))
        self.assertIn('one_mutations.json: 1-2\n', self.near(2))
        self.assertIn('one_mutations.json: 1-3\n', self.near(3))
        self.commit('the change')
        self.assertIn('one_mutations.json: 1-3\n', self.near(3))

    def test_the_changed_line_may_be_an_entry_s_own(self):
        self.write('tools/t.py', '\n'.join(LINES).replace('A9 = 9', 'A9 = 9\nC = 1\nD = 1'))
        self.old.append(entry('A9 = 9\nC = 1\nD', 'more lines', cmd='true'))
        self.spec(self.old)
        self.commit('on the branch')
        self.git('branch', '-f', 'main')
        self.write('tools/t.py', '\n'.join(LINES).replace('A9 = 9', 'A9 = 9\nC = 1\nD = 2'))
        self.assertIn('one_mutations.json: 7\n', self.near(0))

    def test_lines_that_went_are_a_change_of_their_neighbors(self):
        self.change(gone=(8,))
        self.assertIn('one_mutations.json: 1\n', self.near(0))
        self.assertIn('one_mutations.json: 1-2\n', self.near(1))

    def test_one_question_gives_the_changed_lines_of_every_file(self):
        before = ''.join('line %d\n' % i for i in range(1, 9))
        for name in ('a b.txt', 'gone.txt', 'looks.txt', 'went.txt', 'same.txt', 'sträng.txt'):
            self.write(name, before + name)
        self.commit('files')
        # Lines that look like a diff's own, two hunks apart, before the next file.
        self.write('looks.txt', before.replace(
            'line 2\n', '++ b/same.txt\n@@ -1 +1 @@\r+ x\n-- a/x\n').replace('line 7', 'other')
            + 'looks.txt')
        self.write('a b.txt', before.replace('line 3', 'other') + 'a b.txt')
        self.write('sträng.txt', 'new\n' + before + 'sträng.txt')
        self.write('went.txt', before.replace('line 4\nline 5\n', '') + 'went.txt')
        self.git('mv', 'gone.txt', 'moved.txt')
        self.write('untracked.txt', before)
        self.assertEqual(selection.every_differing('HEAD', str(self.root)), {
            'a b.txt': [(3, 3)], 'gone.txt': [(0, 1)], 'looks.txt': [(2, 4), (9, 9)],
            'moved.txt': [(1, 9)], 'sträng.txt': [(1, 1)], 'went.txt': [(3, 4)]})
        self.assertEqual(selection.differing('HEAD', 'looks.txt', str(self.root)),
                         [(2, 4), (9, 9)])
        self.assertIsNone(selection.differing('HEAD', 'same.txt', str(self.root)))
        self.assertIsNone(selection.differing('nothing', 'looks.txt', str(self.root)))

    def test_each_entry_left_out_is_listed_with_its_reason_and_counted(self):
        self.spec([dict(entry('import unittest', 'its program', 'tools/tests/test_u.py',
                              cmd='grep -q "import u" tools/tests/test_u.py lib/a/src/a.cpp'),
                        to='import os')], 'two')
        self.commit('two')
        self.git('branch', '-f', 'main')
        self.change(8)
        self.write('lib/a/src/a.cpp', 'int a() { return 1; }\nint b;\n')
        self.spec(self.old + [entry(LINES[4], 'new')])
        p = self.shown('--since', 'main', '--near-hunks', '2', '--list')
        self.assertIn(
            'mutate: left out: one_mutations.json: 0,3-6: no changed line within 2 of its own; '
            'because: file scope\n'
            'mutate: left out: one_mutations.json: 7: the branch added it; --only never-ran takes '
            'those that no run saw pass\n'
            'mutate: left out: two_mutations.json: 0: no line of its own file changed; because: '
            'program (lib/a/src/a.cpp)\n'
            'mutate: 2 of 9 entries: 2 near a changed line; 7 left out, 6 of them without a run on '
            'this machine\n', p.stdout)
        self.assertIn('[grep -q "^A7 = 7$" tools/t.py]  because: file scope\n', p.stdout)
        self.assertNotIn('selected since', p.stdout)
        self.shown('--spec', 'one_mutations.json', '--only', '0,5', '-q')
        p = self.shown('--since', 'main', '--near-hunks', '2', '-q')
        self.assertIn('mutate: 2 of 9 entries: 2 near a changed line; 7 left out, 4 of them '
                      'without a run on this machine (--list names each with its reason)\n',
                      p.stdout)
        self.assertNotIn('mutate: left out: ', p.stdout)
        self.assertTrue(p.stdout.endswith('\nmutate: 2 of 2 killed; 7 left out, 4 of them without '
                                          'a run on this machine\n'), p.stdout)

    def test_an_entry_whose_named_case_changed_runs_and_one_without_a_filter_does_not(self):
        test = 'tools/tests/test_t.py'
        case = 'import unittest\n\n\nclass T(unittest.TestCase):\n    def test_x(self):\n' \
               '        self.assertTrue(%s)\n'
        self.write(test, case % 1)
        cmd = 'python3 -m unittest -q %s' % test
        self.spec([entry(LINES[1], 'filter', cmd=cmd + ' -k test_x'),
                   entry(LINES[1], 'all', cmd=cmd)])
        self.commit('a test')
        self.git('branch', '-f', 'main')
        self.write(test, case % 2)
        p = self.shown('--since', 'main', '--near-hunks', '2', '--estimate')
        self.assertIn('one_mutations.json: 1: no line of its own file changed; because: case (',
                      p.stdout)
        self.assertIn('mutate: 1 of 2 entries: 1 whose case changed; 1 left out, ', p.stdout)

    def test_code_that_is_gone_is_told_and_not_left_out(self):
        self.change(gone=(2,))
        p = self.run_tool('--since', 'main', '--near-hunks', '0')
        self.assertEqual(p.returncode, 1)
        self.assertIn('[STALE] one_mutations.json#0', p.stdout)
        self.assertIn('mutate: 1 of 7 entries: 1 near a changed line; 6 left out, ', p.stdout)

    def test_never_ran_takes_the_branch_s_entries_until_they_passed(self):
        self.spec(self.old + [entry(LINES[4], 'five'), entry(LINES[5], 'six', cmd='true')])
        p = self.shown('--only', 'never-ran', '--list')
        self.assertIn('mutate: 2 of 2 entries: 2 that never ran; 0 left out\n', p.stdout)
        self.shown('--spec', 'one_mutations.json', '--only', 'never-ran', '-q', status=1)
        p = self.shown('--only', 'never-ran', '--list')
        self.assertIn('mutate: left out: one_mutations.json: 7: the branch added it, and it has '
                      'passed\nmutate: 1 of 2 entries: 1 whose last run did not pass; 1 left out\n',
                      p.stdout)
        self.assertIn('\n#8 tools/t.py: six  [true]\n', p.stdout)
        self.spec(self.old + [entry(LINES[4], 'five')])
        p = self.shown('--only', 'never-ran', status=1)
        self.assertTrue(p.stdout.endswith(
            '.json: 7: the branch added it, and it has passed\nmutate: 0 of 1 entries; 1 left out\n'
            'mutate: nothing to run: no entry is selected\n'), p.stdout)

    def test_both_take_what_either_does_and_since_alone_nothing_old(self):
        self.change(8)
        self.spec(self.old + [entry(LINES[4], 'five')])
        self.assertIn('one_mutations.json: 1-2,7\n', self.near(2, '--only', 'never-ran'))
        p = self.shown('--since', 'main', '--only', 'never-ran', '--list')
        self.assertIn('one_mutations.json: 0-6: the branch did not add it; --near-hunks N takes '
                      'those near a change\nmutate: 1 of 8 entries: 1 that never ran; 7 left out\n',
                      p.stdout)

    def test_an_entry_whose_oracle_skips_here_is_left_out_as_that(self):
        skip = 'python3 -c "import unittest; T = type(\'T\', (unittest.TestCase,), dict(' \
               'test_x=unittest.skip(\'no\')(lambda s: 0))); unittest.main()"'
        self.spec(self.old + [entry(LINES[4], 'five', cmd=skip)])
        p = self.run_tool('--only', 'never-ran')
        self.assertEqual(p.returncode, 4, p.stdout + p.stderr)
        p = self.shown('--only', 'never-ran', '--list', status=1)
        self.assertIn('one_mutations.json: 7: its oracle skips on this machine\n', p.stdout)

    def test_the_other_selectors_choose_first(self):
        self.change(8)
        p = self.shown('--since', 'main', '--near-hunks', '3', '--match', 'line 1', '--list')
        self.assertIn('mutate: 2 of 3 entries: 2 near a changed line; 1 left out, ', p.stdout)

    def test_what_it_refuses(self):
        for words, said in (
                (['--near-hunks', '3', '--only', 'new'], 'goes with --since'),
                (['--near-hunks', '-1', '--since', 'main'], '0 or more'),
                (['--only', 'never-ran,new'], '--only never-ran,new: the word goes alone'),
                (['--only', 'never-ran', '--at', 'HEAD', '--list'], "not of --at's"),
                (['--near-hunks', '3', '--near-hunks', '4', '--since', 'main'], 'given twice')):
            p = self.run_tool(*words)
            self.assertEqual(p.returncode, 2, p.stdout)
            self.assertIn(said, p.stderr)


if __name__ == '__main__':
    unittest.main()
