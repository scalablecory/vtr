"""tools/lint/py_lint.py: a changed Python file compiles, imports nothing unused, and keeps
added lines within 100 characters; in a repository of the test's own.
Mutations: tools/tests/py_lint_mutations.json."""
import contextlib
import importlib.util
import io
from pathlib import Path
import subprocess
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1]
_spec = importlib.util.spec_from_file_location('py_lint', TOOLS / 'lint' / 'py_lint.py')
py_lint = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(py_lint)

LONG = 'x = "' + 'a' * 100 + '"\n'


class Problems(unittest.TestCase):
    def test_a_clean_file_has_none(self):
        self.assertEqual(py_lint.problems('a.py', 'import os\nprint(os.sep)\n'), [])

    def test_a_syntax_error(self):
        self.assertEqual(py_lint.problems('a.py', 'def f(:\n'),
                         [(1, 'does not compile: invalid syntax')])

    def test_an_unused_import(self):
        self.assertEqual(py_lint.problems('a.py', 'import os\nimport sys as s\nprint(1)\n'),
                         [(1, 'imports os, which it does not use'),
                          (2, 'imports s, which it does not use')])
        self.assertEqual(py_lint.problems('a.py', 'from os import path, sep\nprint(sep)\n'),
                         [(1, 'imports path, which it does not use')])
        self.assertEqual(py_lint.problems('a.py', 'import os.path\nprint(os.sep)\n'), [])

    def test_imports_it_leaves_alone(self):
        for text in ('from __future__ import annotations\n',
                     'import os  # noqa: F401\n',
                     "import os\n__all__ = ['os']\n"):
            self.assertEqual(py_lint.problems('a.py', text), [], text)
        self.assertEqual(py_lint.problems('pkg/__init__.py', 'import os\n'), [])

    def test_a_long_line_counts_where_it_was_added(self):
        text = 'print(1)\n' + LONG
        self.assertEqual(py_lint.problems('a.py', text),
                         [(2, 'line of 106 characters (at most 100)')])
        self.assertEqual(py_lint.problems('a.py', text, added={1}), [])
        self.assertEqual(len(py_lint.problems('a.py', text, added={2})), 1)
        self.assertEqual(py_lint.problems('a.py', 'x = "' + 'a' * 94 + '"\n'), [])  # 100

    def test_a_long_comment_line_names_the_refill(self):
        comment = '# ' + 'word ' * 21 + 'end\n'  # 110 characters
        text = 'x = 1\n' + comment + LONG + 's = """' + 'doc ' * 25 + '"""\n'
        self.assertEqual(py_lint.problems('t/a.py', text), [
            (2, 'line of 110 characters (at most 100); refill it: '
                'tools/lint/rewrap.py t/a.py 2'),
            (3, 'line of 106 characters (at most 100)'),  # code: no refill
            (4, 'line of 110 characters (at most 100)'),  # a string, not a docstring
        ])


class Spaces(unittest.TestCase):
    def found(self, text):
        return [(line, why.split('`')[1] if '`' in why else why)
                for line, why in py_lint.problems('a.py', text)]

    def test_an_operator_with_a_space_on_one_side_only(self):
        self.assertEqual(self.found('lines =[1]\nx= 2\nx +=1\nx-= 1\nif x ==1 or x< 2:\n'
                                    "    print('%s'% x, sep= '')\n"),
                         [(1, '='), (2, '='), (3, '+='), (4, '-='), (5, '<'), (5, '=='), (6, '%'),
                          (6, '=')])

    def test_both_or_none_is_a_style(self):
        self.assertEqual(self.found(
            'x=1\ny = 2\nx += y\nprint(x, sep="", end=\'\')\nz = x<y\n'
            'def f(a, /, b: int=3, *, c=-1, **d) -> int:\n    return a\n'
            'z = (x ==\n     y)\nz = x \\\n    == y\nz = x[y:-1]\n'), [])

    def test_an_f_string_s_own_signs_are_no_operators(self):
        self.assertEqual(self.found("x = 1\nprint(f'{x = } {x =} {x =:>5} {x =!r} {x:<5}')\n"), [])

    def test_a_comment_behind_code_has_two_spaces(self):
        why = 'one space before the comment, not two'
        self.assertEqual(self.found('# one\nx = 1 # two\nx = 2  # three\n# four\n'
                                    'if x:\n # five\n    x = 3#six\n'), [(2, why)])

    def test_a_comma_without_a_space_where_the_file_has_them(self):
        wide = 'print(%s)\n' % ', '.join('1' * 22)  # 21 commas
        self.assertEqual(self.found(wide + 'x = (1,2)\ny = (1,)\nz = [1,\n     2]\n'),
                         [(2, 'no space after a comma')])
        self.assertEqual(self.found(wide + 'x = (1,2)\ny = (1,2)\n'), [])  # written that way


class Changed(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.root = self.dir.name
        self.git('init', '-q', '-b', 'main')
        self.write('old.py', LONG + 'print(1)\n')
        self.write('other.py', 'print(2)\n')
        self.write('notes.txt', 'import os\n')
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'base')
        self.git('checkout', '-q', '-b', 'work')

    def git(self, *args):
        return subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                              cwd=self.root, capture_output=True, text=True,
                              check=True).stdout

    def write(self, path, text):
        p = Path(self.root, path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)

    def test_changed_files_and_added_lines(self):
        self.write('old.py', LONG + 'print(1)\nprint(3)\n' + LONG)  # line 4 added
        self.git('commit', '-q', '-am', 'grow')
        self.write('new.py', LONG)  # untracked: every line is new
        base, files = py_lint.changed_python('main', self.root)
        self.assertEqual(files, ['new.py', 'old.py'])
        self.assertEqual(py_lint.added_lines('old.py', base, self.root), {3, 4})
        self.assertIsNone(py_lint.added_lines('new.py', base, self.root))
        found = py_lint.check(files, base, self.root)
        self.assertEqual([(f, line) for f, line, _ in found], [('new.py', 1), ('old.py', 4)])

    def test_uncommitted_changes_count_and_untouched_files_do_not(self):
        self.write('other.py', 'import os\nprint(2)\n')
        base, files = py_lint.changed_python('main', self.root)
        self.assertEqual(files, ['other.py'])
        self.assertEqual(py_lint.added_lines('other.py', base, self.root), {1})  # "+1" hunk
        self.assertEqual(py_lint.check(files, base, self.root),
                         [('other.py', 1, 'imports os, which it does not use')])

    def test_an_added_search_that_follows_links_is_refused(self):
        text = ('import glob\nimport os\nprint(glob.glob("**/a", recursive=True))\n'
                'print(list(os.walk(".", followlinks=True)))\nprint(list(os.walk(".")))\n'
                'print(glob.glob("**/a", recursive=False))\n')
        self.assertEqual([(line, why.split('=')[0]) for line, why in
                          py_lint.problems('a.py', text)], [(3, 'recursive'), (4, 'followlinks')])
        self.assertEqual([line for line, _ in py_lint.problems('a.py', text, {1, 4})], [4])

    def main(self, *argv):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            return py_lint.main(list(argv), self.root), out.getvalue()

    def test_what_is_not_there_is_named_and_nothing_passes(self):
        gone = str(Path(self.root, 'gone.py'))
        self.assertEqual(self.main(str(Path(self.root, 'other.py')), gone), (
            2, 'py_lint: no such file, so nothing was checked: %s\n' % gone))
        self.assertEqual(self.main('--changed', 'nosuch'), (
            2, 'py_lint: nosuch is no commit here, so nothing was checked\n'))
        self.assertEqual(self.main('--changed', 'main', 'work')[0], 2)
        self.assertEqual(self.main('--changed'), (0, 'py_lint: 0 file(s), 0 problem(s)\n'))
        self.assertEqual(self.main(str(Path(self.root, 'other.py'))), (
            0, 'py_lint: 1 file(s), 0 problem(s)\n'))

    def test_a_file_given_by_name_is_checked_whole(self):
        self.assertEqual([line for _, line, _ in py_lint.check(['old.py'], None, self.root)],
                         [1])

    def test_a_tool_with_a_shebang_is_executable(self):
        script = '#!/usr/bin/env python3\nprint(1)\n'
        for path in ('tools/run_me.py', 'tools/may_run.py', 'libraries/x/seeds.py'):
            self.write(path, script)
        self.write('tools/module.py', 'print(1)\n')
        Path(self.root, 'tools/may_run.py').chmod(0o755)
        files = ['libraries/x/seeds.py', 'tools/may_run.py', 'tools/module.py',
                 'tools/run_me.py']
        self.assertEqual(py_lint.check(files, None, self.root),
                         [('tools/run_me.py', 1, 'has a #! line and is not executable: '
                                                 'chmod +x tools/run_me.py')])


if __name__ == '__main__':
    unittest.main()
