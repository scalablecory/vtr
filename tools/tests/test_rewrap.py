"""tools/lint/rewrap.py: rewraps a paragraph of a docstring, a `#` or `//` comment block or
Markdown to the line limit, on the fixtures in tools/tests/rewrap/ (X.in rewrapped at
width 60 is X.out) and on texts of the tests' own, in a temporary directory.
Mutations: tools/tests/rewrap_mutations.json."""
import contextlib
import importlib.util
import io
from pathlib import Path
import shutil
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1]
FIXTURES = Path(__file__).resolve().parent / 'rewrap'
_spec = importlib.util.spec_from_file_location('rewrap', TOOLS / 'lint' / 'rewrap.py')
rewrap = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(rewrap)

KINDS = {'python': 'py', 'cxx': 'cpp', 'markdown': 'md'}


class Fixtures(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.dir.cleanup()

    def copy(self, kind, name='in'):
        path = Path(self.dir.name, 't.' + KINDS[kind])
        shutil.copyfile(FIXTURES / ('%s.%s' % (kind, name)), path)
        return path

    def run_tool(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            status = rewrap.main(list(args))
        return status, out.getvalue()

    def test_fix_rewraps_every_long_paragraph_and_nothing_else(self):
        for kind in KINDS:
            path = self.copy(kind)
            status, out = self.run_tool('--fix', '--width', '60', str(path))
            self.assertEqual(status, 0, out)
            self.assertEqual(path.read_text(), (FIXTURES / (kind + '.out')).read_text(), kind)

    def test_a_second_run_changes_nothing(self):
        for kind in KINDS:
            path = self.copy(kind, 'out')
            status, out = self.run_tool('--check', '--width', '60', str(path))
            self.assertEqual((status, out), (0, ''), kind)
            status, out = self.run_tool('--fix', '--width', '60', str(path))
            self.assertEqual(out, '', kind)
            self.assertEqual(path.read_text(), (FIXTURES / (kind + '.out')).read_text(), kind)

    def test_check_lists_the_long_paragraphs(self):
        path = self.copy('python')
        status, out = self.run_tool('--check', '--width', '60', str(path))
        self.assertEqual(status, 1)
        self.assertEqual(out.splitlines(), ['%s:%s: a line over 60 characters' % (path, r)
                                            for r in ('2-2', '10-10', '11-13', '15-16')])
        self.assertEqual(path.read_text(), (FIXTURES / 'python.in').read_text())

    def test_a_line_rewraps_its_paragraph_alone(self):
        path = self.copy('python')
        status, out = self.run_tool('--width', '60', str(path), '12')
        self.assertEqual(status, 0, out)
        self.assertEqual(out, '%s:11-13: rewrapped to 3 line(s)\n' % path)
        before = (FIXTURES / 'python.in').read_text().split('\n')
        after = (FIXTURES / 'python.out').read_text().split('\n')
        want = before[:10] + after[12:15] + before[13:]
        self.assertEqual(path.read_text().split('\n'), want)
        status, out = self.run_tool('--width', '60', str(path), '12')
        self.assertEqual((status, out), (0, '%s: already wrapped\n' % path))

    def test_a_line_of_code_is_refused(self):
        path = self.copy('python')
        status, out = self.run_tool('--width', '60', str(path), '17')
        self.assertEqual(status, 1)
        self.assertIn('t.py:17: not in a paragraph of prose', out)
        self.assertEqual(path.read_text(), (FIXTURES / 'python.in').read_text())

    def test_the_limit_is_the_linters(self):
        self.assertEqual(rewrap.limit_of('a.py'), 100)
        self.assertEqual(rewrap.limit_of('a.hpp'), 100)
        self.assertEqual(rewrap.limit_of('a.md'), 90)
        # Each kind's from its own linter's file.
        root = Path(self.dir.name)
        (root / 'tools' / 'lint').mkdir(parents=True)
        (root / 'tools' / 'lint' / 'py_lint.py').write_text('LIMIT = 79\n')
        (root / '.clang-format').write_text('ColumnLimit: 120\n')
        self.assertEqual(rewrap.limit_of('a.py', root), 79)
        self.assertEqual(rewrap.limit_of('a.hpp', root), 120)


def para(text, lead='', rest='', suffix=''):
    return rewrap.Paragraph(0, 0, lead, rest, text, suffix)


class Fill(unittest.TestCase):
    def test_a_code_span_is_one_word(self):
        self.assertEqual(rewrap.atoms('a `b c` d ``e ` f`` g'), ['a', '`b c`', 'd',
                                                                 '``e ` f``', 'g'])

    def test_no_line_starts_with_a_marker(self):
        self.assertEqual(rewrap.fill(para('aaaa bbbb - cc'), 10), ['aaaa', 'bbbb - cc'])
        self.assertEqual(rewrap.fill(para('aaaa bbbb 2. cc'), 10), ['aaaa', 'bbbb 2. cc'])
        # Nowhere to break: the line stays long.
        self.assertEqual(rewrap.fill(para('aaaaaaaaa - cc'), 10), ['aaaaaaaaa -', 'cc'])

    def test_a_long_word_keeps_its_own_line(self):
        self.assertEqual(rewrap.fill(para('a bbbbbbbbbbbbbbb c'), 10),
                         ['a', 'bbbbbbbbbbbbbbb', 'c'])

    def test_the_closing_quotes_fit_on_the_last_line(self):
        self.assertEqual(rewrap.fill(para('aaaa bbbb', '"""', '', '"""'), 12),
                         ['"""aaaa', 'bbbb"""'])
        self.assertEqual(rewrap.fill(para('aaaa bb', '"""', '', '"""'), 13), ['"""aaaa bb"""'])

    def test_leads_and_hanging_indents(self):
        self.assertEqual(rewrap.fill(para('aaa bbb ccc', '  - ', '    '), 11),
                         ['  - aaa bbb', '    ccc'])


class Kinds(unittest.TestCase):
    def test_a_doctest_is_no_prose(self):
        text = 'def f():\n    """Doc.\n\n    >>> f()\n    """\n'
        self.assertEqual([(p.start, p.end) for p in rewrap.paragraphs('a.py', text)],
                         [(1, 1)])

    def test_a_line_of_another_indentation_ends_a_comment_paragraph(self):
        text = '# text\n#   indented\n'
        self.assertEqual([(p.start, p.end) for p in rewrap.paragraphs('a.py', text)],
                         [(0, 0)])

    def test_check_leaves_out_what_a_rewrap_cannot_shorten(self):
        self.assertEqual(rewrap.overlong('a.md', 'b' * 95 + '\n', 90), [])
        self.assertEqual(len(rewrap.overlong('a.md', 'a ' + 'b' * 95 + '\n', 90)), 1)


class Markdown(unittest.TestCase):
    def spans(self, text):
        return [(p.start, p.end) for p in rewrap.paragraphs('a.md', text)]

    def test_an_indented_paragraph_is_prose_only_in_a_list(self):
        self.assertEqual(self.spans('- item\n\n  more of it\n'), [(0, 0), (2, 2)])
        self.assertEqual(self.spans('text\n\n    code\n'), [(0, 0)])

    def test_a_list_item_ends_the_paragraph_before_it(self):
        self.assertEqual(self.spans('text\n- item\n'), [(0, 0), (1, 1)])
        self.assertEqual(self.spans('- aaa\n  - bbb\n'), [(0, 0), (1, 1)])

    def test_fenced_code_is_no_prose(self):
        self.assertEqual(self.spans('```\nlong text\n```\n'), [])

    def test_a_hard_break_ends_nothing_it_does_not_hold(self):
        self.assertEqual(self.spans('one  \ntwo\n'), [(1, 1)])


if __name__ == '__main__':
    unittest.main()
