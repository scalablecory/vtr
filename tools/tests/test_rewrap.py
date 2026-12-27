"""tools/lint/rewrap.py: rewraps a paragraph of a docstring, a `#` or `//` comment block or
Markdown to the line limit, on the fixtures in tools/tests/rewrap/ (X.in rewrapped at
width 60 is X.out) and on texts of the tests' own, in a temporary directory.
Mutations: tools/tests/rewrap_mutations.json."""
import contextlib
import importlib.util
import io
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest import mock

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

    def test_nothing_is_written_when_one_argument_is_wrong(self):
        path = self.copy('python')
        before = path.read_text()
        broken = Path(self.dir.name, 'bad.py')
        broken.write_text('def f(:\n')
        for second in (str(broken), str(Path(self.dir.name, 'gone.md'))):
            status, out = self.run_tool('--fix', '--width', '60', str(path), second)
            self.assertEqual(status, 1, out)
            self.assertIn(second, out)
            self.assertIn('rewrap: nothing was written\n', out)
            self.assertEqual(path.read_text(), before)
        # A line beside --fix is no file: the call meant one paragraph.
        with self.assertRaises(SystemExit):
            self.run_tool('--fix', '--width', '60', str(path), '12')
        status, out = self.run_tool('--width', '60', str(path), '12', '17')
        self.assertEqual((status, path.read_text()), (1, before), out)

    def test_only_what_the_working_tree_changed_unless_the_whole_file(self):
        root = Path(self.dir.name)
        path = root / 'plan/a.md'
        path.parent.mkdir()

        def git(*args):
            subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args], cwd=root,
                           check=True)
        long, mine, short = 'word ' * 20, 'mine ' * 20, 'word ' * 12
        path.write_text('%s\n\nshort\n' % long.strip())
        git('init', '-q')
        self.assertEqual(self.run_tool('--check', str(path))[0], 1)  # untracked: all is new
        git('add', '-A')
        self.assertEqual(self.run_tool('--check', str(path))[0], 1)  # so is a file of no commit
        git('commit', '-q', '-m', 'c')
        note = '[note] %s: 1 paragraph(s) over 90 characters that did not change are left ' \
               'alone (--whole)\n' % path
        self.assertEqual(self.run_tool('--check', str(path)), (0, note))
        path.write_text('%s\n\nshort\n\n%s\n%s\n' % (long.strip(), mine.strip(), 'end'))
        git('add', '-A')  # staged counts as well
        self.assertEqual(self.run_tool('--check', str(path)), (
            1, note + '%s:5-6: a line over 90 characters\n' % path))
        self.assertEqual(self.run_tool('--check', '--whole', str(path))[1].count('a line over'), 2)
        self.assertEqual(self.run_tool('--fix', str(path))[0], 0)
        text = path.read_text()
        self.assertTrue(text.startswith(long.strip() + '\n\nshort\n\nmine'), text)
        self.assertLessEqual(max(map(len, text.splitlines()[3:])), 90)
        with contextlib.redirect_stderr(io.StringIO()) as err, self.assertRaises(SystemExit):
            rewrap.main(['--fix', '--whole', str(path)], root=str(root))
        self.assertIn("other sessions' items", err.getvalue())
        self.assertEqual(path.read_text(), text)
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(rewrap.main(['--fix', '--whole', str(path)], root=str(path)), 0)
        self.assertTrue(path.read_text().startswith(short.strip()))
        self.assertLessEqual(max(map(len, path.read_text().splitlines())), 90)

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

    def test_the_lines_of_an_item_with_a_checkbox_hang_under_the_bullet_or_the_box(self):
        for first, hang in (('- [ ] ', '  '), ('- [x] ', '      '), ('  * [ ] ', '    ')):
            text = first + 'aaa bbb\n' + hang + 'ccc\n' + first + 'd\n'
            self.assertEqual(self.spans(text), [(0, 1), (2, 2)], first)
            new = rewrap.rewrap('a.md', text, [1], len(first) + 4)[0]
            filled = 'bbb ccc\n' if len(hang) + 7 <= len(first) + 4 else 'bbb\n' + hang + 'ccc\n'
            self.assertEqual(new, first + 'aaa\n' + hang + filled + first + 'd\n')
        self.assertEqual(rewrap.rewrap('a.md', '- [ ] aaa bbb\n', [0], 9)[0],
                         '- [ ] aaa\n  bbb\n')

    def test_a_list_item_ends_the_paragraph_before_it(self):
        self.assertEqual(self.spans('text\n- item\n'), [(0, 0), (1, 1)])
        self.assertEqual(self.spans('- aaa\n  - bbb\n'), [(0, 0), (1, 1)])

    def test_a_wrapped_number_with_a_full_stop_begins_no_item(self):
        self.assertEqual(self.spans('- [x] It showed\n  3. The rest\n  follows.\n'), [(0, 2)])
        self.assertEqual(rewrap.rewrap('a.md', '- aaaa bbbb\n  3. cc\n', [0], 11)[0],
                         '- aaaa\n  bbbb 3.\n  cc\n')
        self.assertEqual(self.spans('text\n2026. More\n'), [(0, 1)])
        # Lists: from 1, with a neighbour above or below, and after a colon.
        self.assertEqual(self.spans('text\n1. a\n'), [(0, 0), (1, 1)])
        self.assertEqual(self.spans('1. a\nlazy\n2. b\n'), [(0, 0), (1, 1), (2, 2)])
        self.assertEqual(self.spans('text\n3. a\n4. b\n'), [(0, 0), (1, 1), (2, 2)])
        self.assertEqual(self.spans('the rest:\n3. a\n'), [(0, 0), (1, 1)])
        # A number of another list, or behind a blank line, is no neighbour.
        self.assertEqual(self.spans('- a\n  3. b\n\n  4. c\n'), [(0, 1), (3, 3)])
        self.assertEqual(self.spans('text\n3. a\n   4. b\n'), [(0, 1), (2, 2)])
        found = rewrap.paragraphs('a.cpp', '// text\n// 3. a\n//\n// 4. b\n')
        self.assertEqual([(p.start, p.end) for p in found], [(0, 1), (3, 3)])

    def test_fenced_code_is_no_prose(self):
        self.assertEqual(self.spans('```\nlong text\n```\n'), [])

    def test_what_a_tool_writes_is_left_to_it(self):
        prose = 'word ' * 30 + 'end'
        block = '<!-- generated by tools/plan.py: do not edit by hand -->\n%s\n' % prose
        text = '%s\n%s<!-- end generated -->\n%s\n' % (prose, block, prose)
        self.assertEqual(self.spans(text), [(0, 0), (4, 4)])
        new, changed = rewrap.rewrap('a.md', text, None, 90)
        self.assertEqual(len(changed), 2)
        self.assertIn(block, new)
        with self.assertRaisesRegex(ValueError, 'a.md:3: a tool writes this part'):
            rewrap.rewrap('a.md', text, [2], 90)
        # A file that is generated whole has no end marker.
        self.assertEqual(self.spans(block + '\n' + prose + '\n'), [])

    def test_a_field_that_a_tool_reads_as_one_line_stays_one(self):
        words = ' word' * 30
        for field in ('Untrusted input:', 'Footprint gate:', 'Compliance matrices (`d/`):',
                      'Versions follow [decision 0003](x.md)'):
            text = 'Short.\n%s%s\nmore%s\n' % (field, words, words)
            new, _ = rewrap.rewrap('a.md', text, None, 90)
            self.assertEqual(new.split('\n')[:2], text.split('\n')[:2], field)
            self.assertGreater(new.count('\n'), text.count('\n'))  # the prose is filled
            with self.assertRaisesRegex(ValueError, 'a.md:2: a field that a tool reads'):
                rewrap.rewrap('a.md', text, [1], 90)
        # Prose that only names one is prose.
        self.assertEqual(self.spans('The\nfield Untrusted input: x\n'), [(0, 1)])

    def test_a_field_that_may_go_on_begins_a_paragraph(self):
        text = 'Status: experimental (0.1.0).\nNames: target `a`,\nnamespace `b`.\n'
        self.assertEqual(self.spans(text), [(0, 0), (1, 2)])
        text = '- An entry.\n  Usage guide unchanged: a\n  reason.\n'
        self.assertEqual(self.spans(text), [(0, 0), (1, 2)])
        # Not in a comment, where the word begins nothing.
        self.assertEqual(len(rewrap.paragraphs('a.cpp', '// One\n// Names: b\n')), 1)

    def test_a_hard_break_ends_nothing_it_does_not_hold(self):
        self.assertEqual(self.spans('one  \ntwo\n'), [(1, 1)])


LONG = ' '.join('word%d' % i for i in range(40))  # 289 characters
TREE = {
    'a.py': '# %s\nx = 1\n\n\ndef f():\n    """%s"""\n' % (LONG, LONG),
    'b.cpp': '// %s\nint b;\n' % LONG,
    'c.md': '%s\n' % LONG,
    'bad.py': 'def f(:\n',  # does not parse: skipped
    'd.txt': LONG + '\n',  # no kind rewrap knows: not swept
}


class SelftestTree(unittest.TestCase):
    """--selftest-tree on a git tree of the test's own, with fill broken in each way the
    sweep must catch."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = Path(self.dir.name)
        for name, text in TREE.items():
            (self.root / name).write_text(text)
        (self.root / 'untracked.md').write_text(LONG + '\n')
        subprocess.run(['git', 'init', '-q'], cwd=self.root, check=True)
        subprocess.run(['git', 'add'] + list(TREE), cwd=self.root, check=True)

    def tearDown(self):
        self.dir.cleanup()

    def sweep(self, fill=None):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), \
                mock.patch.object(rewrap, 'fill', fill or rewrap.fill):
            status = rewrap.main(['--selftest-tree', str(self.root)])
        for name, text in TREE.items():
            self.assertEqual((self.root / name).read_text(), text, 'wrote ' + name)
        lines = out.getvalue().splitlines()
        self.assertRegex(lines[-1], r'^rewrap --selftest-tree: 4 file\(s\), 1 skipped '
                         r'\(unreadable or not parsed\), \d+ failure\(s\), [\d.]+ s$')
        return status, lines[:-1], lines[-1]

    def test_a_sound_tree_passes_and_nothing_is_written(self):
        status, failures, summary = self.sweep()
        self.assertEqual((status, failures), (0, []))
        self.assertIn(' 0 failure(s)', summary)

    def test_a_lost_word(self):
        real = rewrap.fill

        def drop_last(p, width):
            out = real(p, width)
            out[-1] = out[-1].rsplit(' ', 1)[0] + p.suffix
            return out
        status, failures, summary = self.sweep(drop_last)
        self.assertEqual(status, 1)
        for where in ('a.py:1:', 'a.py:6:', 'b.cpp:1:', 'c.md:1:'):
            self.assertIn(where + ' a word lost, added or moved', failures)
        self.assertIn(' %d failure(s)' % len(failures), summary)

    def test_a_second_refill_that_changes_the_text(self):
        real, calls = rewrap.fill, []

        def narrower_each_time(p, width):
            calls.append(p)
            return real(p, width - 5 * len(calls))
        status, failures, _ = self.sweep(narrower_each_time)
        self.assertEqual(status, 1)
        self.assertEqual(failures, ['%s:1: a second refill changes it (line of the refilled '
                                    'text)' % f for f in ('a.py', 'b.cpp', 'c.md')])

    def test_python_that_no_longer_parses(self):
        real = rewrap.fill

        def no_marker(p, width):
            p.rest = ''
            return real(p, width)
        status, failures, _ = self.sweep(no_marker)
        self.assertEqual(status, 1)
        self.assertTrue(any(f.startswith('a.py:2: no longer parses') for f in failures),
                        failures)


class SelftestChanged(unittest.TestCase):
    """--selftest-tree --changed sweeps only what the branch changed since main."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = Path(self.dir.name)
        for name, text in TREE.items():
            (self.root / name).write_text(text)
        (self.root / 'e.md').write_text('e\n')  # unlike f.md's: its deletion is no rename
        self.git('init', '-q', '-b', 'main')
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'base')
        self.git('checkout', '-q', '-b', 'work')

    def tearDown(self):
        self.dir.cleanup()

    def git(self, *args):
        subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                       cwd=self.root, check=True, capture_output=True)

    def sweep(self):
        """(status, the failures, the file count) of a sweep with a fill that drops a word,
        so every swept paragraph fails."""
        real = rewrap.fill

        def drop_last(p, width):
            out = real(p, width)
            out[-1] = out[-1].rsplit(' ', 1)[0] + p.suffix
            return out
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err), \
                mock.patch.object(rewrap, 'fill', drop_last):
            status = rewrap.main(['--selftest-tree', str(self.root), '--changed'])
        lines = out.getvalue().splitlines()
        if not lines:
            return status, err.getvalue(), None
        return status, sorted({f.split(':')[0] for f in lines[:-1]}), lines[-1].split(',')[0]

    def test_only_the_files_changed_since_main_are_swept(self):
        self.git('checkout', '-q', 'main')
        (self.root / 'b.cpp').write_text(TREE['b.cpp'] + '\n')  # main's change after the
        self.git('commit', '-q', '-am', 'main moves on')        # branch left it
        self.git('checkout', '-q', 'work')
        (self.root / 'a.py').write_text(TREE['a.py'] + '\n')  # modified, not staged
        (self.root / 'c.md').write_text(TREE['c.md'] + '\n')
        self.git('add', 'c.md')  # staged
        (self.root / 'f.md').write_text(LONG + '\n')
        self.git('add', 'f.md')
        self.git('commit', '-q', '-m', 'f')  # committed on the branch
        (self.root / 'g.md').write_text(LONG + '\n')  # untracked: not swept
        self.git('rm', '-q', 'e.md')  # deleted: nothing to sweep
        status, failures, count = self.sweep()
        self.assertEqual((status, failures, count),
                         (1, ['a.py', 'c.md', 'f.md'], 'rewrap --selftest-tree: 3 file(s)'))

    def test_a_branch_with_no_change_sweeps_nothing(self):
        self.assertEqual(self.sweep(), (0, [], 'rewrap --selftest-tree: 0 file(s)'))

    def test_no_main_is_refused(self):
        self.git('branch', '-q', '-D', 'main')
        status, err, _ = self.sweep()
        self.assertEqual(status, 2)
        self.assertIn('no merge base of main and HEAD', err)

    def test_changed_goes_with_selftest_tree(self):
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as e:
            rewrap.main(['--changed', 'a.py', '1'])
        self.assertEqual(e.exception.code, 2)


if __name__ == '__main__':
    unittest.main()
