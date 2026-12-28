"""check.py lint runs `mutate.py --check-spec` on the specs a change touches: a spec that
changed, and one quoting a file that changed (its `from` may have moved); and a format
failure names `tools/lint/rewrap.py FILE LINE` for a long comment line, which `lint --fix`
refills before clang-format."""
import argparse
import contextlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check

SPECS = {
    'libraries/a/tests/mutations.json': [{'file': 'libraries/a/src/a.cpp', 'from': 'x'}],
    'tools/tests/b_mutations.json': [{'file': 'tools/b.py', 'from': 'y'},
                                     {'file': 'tools/c.py', 'from': 'z'}],
    'tools/tests/broken_mutations.json': None,
}


class TouchedSpecs(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        for spec, entries in SPECS.items():
            path = Path(self.tmp.name, spec)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('{not json' if entries is None else json.dumps(entries))
        self.patches = [patch.object(check, 'ROOT', self.tmp.name),
                        patch.object(check, 'LOGS', os.path.join(self.tmp.name, 'logs')),
                        patch.object(check.spec_tools, 'tracked_specs',
                                     return_value=sorted(s for s in SPECS if 'broken' not in s))]
        for p in self.patches:
            p.start()

    def tearDown(self):
        for p in self.patches:
            p.stop()
        self.tmp.cleanup()

    def test_a_spec_quoting_a_changed_file(self):
        self.assertEqual(check.touched_specs(['tools/c.py']), ['tools/tests/b_mutations.json'])

    def test_a_changed_spec(self):
        self.assertEqual(check.touched_specs(['libraries/a/tests/mutations.json']),
                         ['libraries/a/tests/mutations.json'])

    def test_an_unrelated_change_touches_none(self):
        self.assertEqual(check.touched_specs(['libraries/z/src/z.cpp', 'README.md']), [])

    def test_an_unreadable_spec_is_checked(self):
        with patch.object(check.spec_tools, 'tracked_specs',
                          return_value=['tools/tests/broken_mutations.json']):
            self.assertEqual(check.touched_specs(['x.py']), ['tools/tests/broken_mutations.json'])

    def lint(self, files, spec_status, told='[STALE] a spec\n'):
        calls = []

        def run(cmd, log, timeout=None, env=None):
            calls.append(cmd)
            if 'tools/mutate.py' not in cmd:
                return 0, '$ clang-format\n', 0.1  # the format step passes
            return spec_status, '$ cmd\n' + told, 0.1
        for path in (Path(self.tmp.name, f) for f in files):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch()
        args = argparse.Namespace(files=files, all=False, base=None, fix=False,
                                  format_only=True)
        with patch.object(check, 'run', side_effect=run), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            code = check.cmd_lint(args)
        return code, calls, out.getvalue()

    def test_lint_runs_check_spec_on_the_touched_specs(self):
        code, calls, out = self.lint(['tools/b.py', 'libraries/a/src/a.cpp'], 0)
        self.assertEqual(calls[0][1:], ['tools/mutate.py', '--check-spec',
                                        'libraries/a/tests/mutations.json',
                                        'tools/tests/b_mutations.json'])
        self.assertIn('[ok] mutation specs (2 touched)', out)

    def test_a_stale_spec_fails_lint_with_no_cpp_change(self):
        code, calls, out = self.lint(['tools/b.py'], 1)
        self.assertEqual(code, 1)
        self.assertIn('[FAIL] mutation specs (1 touched)', out)
        self.assertIn('[STALE] a spec', out)

    def test_lint_says_how_much_of_the_stale_specs_it_left_to_the_log(self):
        many = ''.join('line %d\n' % i for i in range(1, 63))
        _, _, out = self.lint(['tools/b.py'], 1, many)
        self.assertIn('line 60\n', out)
        self.assertNotIn('line 61', out)
        self.assertIn('(2 more lines in the log)', out)

    def test_a_stale_spec_fails_lint_with_a_cpp_change(self):
        with patch.object(check, 'lint_source', return_value=True):
            code, calls, out = self.lint(['libraries/a/src/a.cpp'], 1)
        self.assertEqual(code, 1, out)
        self.assertIn('[FAIL] mutation specs', out)
        self.assertIn('[ok] format', out)
        code, calls, out = self.lint(['libraries/a/src/a.cpp'], 0)
        self.assertEqual(code, 0, out)

    def format_failure(self, text):
        """The lines after `needs formatting` of a lint whose format step fails on
        libraries/a/src/a.cpp, holding `text`."""
        Path(self.tmp.name, 'libraries/a/src').mkdir(parents=True)
        Path(self.tmp.name, 'libraries/a/src/a.cpp').write_text(text)

        def run(cmd, log, timeout=None, env=None):
            return 1, '%s/libraries/a/src/a.cpp:2:1: error: code should be clang-formatted\n' % (
                self.tmp.name), 0.1
        args = argparse.Namespace(files=['libraries/a/src/a.cpp'], all=False, base=None,
                                  fix=False, format_only=True)
        with patch.object(check, 'run', side_effect=run), \
                patch.object(check, 'lint_source', return_value=True), \
                patch.object(check, 'check_touched_specs', return_value=True), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            code = check.cmd_lint(args)
        self.assertEqual(code, 1)
        lines = [l.strip() for l in out.getvalue().splitlines()]
        return lines[lines.index('needs formatting: libraries/a/src/a.cpp') + 1:]

    def test_a_format_failure_names_the_refill_of_a_long_comment(self):
        comment = '// ' + 'word ' * 21 + 'end'  # 111 characters
        # Line 3, short, is in the paragraph; line 4, code, is as long: neither is named.
        lines = self.format_failure('int a;\n%s\n// more.\nint b = %s;\n' % (
            comment, '1 + ' * 30 + '1'))
        self.assertEqual(lines[:2], [
            'overlong comment: tools/lint/rewrap.py libraries/a/src/a.cpp 2',
            'fix with: tools/check.py lint --fix (it refills those comments with rewrap '
            'before clang-format)'])

    def test_a_format_failure_with_no_long_comment_names_no_refill(self):
        self.assertEqual(self.format_failure('int  a;\n')[:1],
                         ['fix with: tools/check.py lint --fix'])

    def fix(self, text):
        """(the file after `lint --fix` on libraries/a/src/a.cpp holding `text`, what its
        clang-format saw, the output); clang-format itself is not run."""
        Path(self.tmp.name, 'libraries/a/src').mkdir(parents=True)
        path = Path(self.tmp.name, 'libraries/a/src/a.cpp')
        path.write_text(text)
        seen = []

        def run(cmd, log, timeout=None, env=None):
            seen.append(path.read_text())
            return 0, '$ clang-format\n', 0.1
        args = argparse.Namespace(files=['libraries/a/src/a.cpp'], all=False, base=None,
                                  fix=True, format_only=True)
        with patch.object(check, 'run', side_effect=run), \
                patch.object(check, 'lint_source', return_value=True), \
                patch.object(check, 'check_touched_specs', return_value=True), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(check.cmd_lint(args), 0)
        return path.read_text(), seen, out.getvalue()

    def guides(self, *files, status=0, reformats=True):
        """(the status, the names that usage.py was given or None, the output) of `lint --fix` on
        `files`, which the formatter rewrites."""
        asked = []

        def run(cmd, log, timeout=None, env=None):
            if 'tools/usage/usage.py' in cmd:
                asked.append(cmd[2:])
                return status, '$ usage\nusage: a: USAGE.md is written\n', 0.1
            for f in files if reformats else ():
                Path(self.tmp.name, f).write_text('int a;\n')
            return 0, '$ clang-format\n', 0.1
        for f in files:
            Path(self.tmp.name, f).parent.mkdir(parents=True, exist_ok=True)
            Path(self.tmp.name, f).write_text('int  a;\n')
        args = argparse.Namespace(files=list(files), all=False, base=None, fix=True,
                                  format_only=True)
        with patch.object(check, 'run', side_effect=run), \
                patch.object(check, 'lint_source', return_value=True), \
                patch.object(check, 'check_touched_specs', return_value=True), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            code = check.cmd_lint(args)
        return code, asked[0] if asked else None, out.getvalue()

    def test_fix_syncs_the_guides_of_the_examples_that_it_reformats(self):
        Path(self.tmp.name, 'libraries/a').mkdir(parents=True, exist_ok=True)
        Path(self.tmp.name, 'libraries/a/USAGE.md').write_text('')
        one, other = 'libraries/a/examples/one.cpp', 'libraries/b/examples/two.cpp'
        code, asked, out = self.guides(one, other)  # b has no guide
        self.assertEqual((code, asked), (0, ['sync', 'a']))
        self.assertIn('    usage: a: USAGE.md is written\n', out)
        self.assertEqual(self.guides(one, status=1)[0], 1)
        for files, how in (((one,), {'reformats': False}), (('libraries/a/src/a.cpp',), {}),
                           ((other,), {})):
            self.assertEqual(self.guides(*files, **how)[:2], (0, None))

    def test_fix_syncs_all_when_the_root_readme_shows_the_file(self):
        Path(self.tmp.name, 'README.md').write_text('<!-- example: tests/first/x.cpp -->\n')
        self.assertEqual(self.guides('tests/first/x.cpp')[:2], (0, ['sync']))

    def test_fix_refills_a_long_comment_before_clang_format(self):
        words = ' '.join('word%d' % i for i in range(30))  # 199 characters
        # The second comment, short but unevenly broken, is left as it is.
        text, seen, out = self.fix('int a;\n// %s\n// end.\nint b;\n// short\n// lines.\n'
                                   % words)
        lines = text.split('\n')
        self.assertEqual(seen, [text])
        self.assertEqual(lines[0], 'int a;')
        self.assertEqual((len(lines), lines[-4:]),  # three lines of the first comment
                         (8, ['int b;', '// short', '// lines.', '']))
        self.assertTrue(all(len(l) <= 100 for l in lines), lines)
        self.assertEqual(' '.join(l[3:] for l in lines[1:-4]), words + ' end.')
        self.assertIn('    refilled long comments (tools/lint/rewrap.py): '
                      'libraries/a/src/a.cpp\n', out)

    def test_fix_leaves_short_comments_and_long_code_alone(self):
        code = 'int a;\n// short.\nint b = %s;\n' % ('1 + ' * 30 + '1')
        text, seen, out = self.fix(code)
        self.assertEqual((text, seen), (code, [code]))
        self.assertNotIn('refilled', out)

    def test_no_touched_spec_runs_nothing(self):
        code, calls, out = self.lint(['README.md'], 1)
        self.assertEqual((code, calls), (0, []))
        self.assertIn('[skip] lint has no check for: README.md\n', out)

    def test_a_name_that_is_no_file_here_is_refused(self):
        for name, why in (('nosuch.py', 'nosuch.py (not there)'), ('tools', 'tools (a directory'),
                          (__file__, '(outside of this checkout)')):
            with contextlib.redirect_stdout(io.StringIO()) as out:
                self.assertIsNone(check.named_sources(['tools/tests/b_mutations.json', name]))
            self.assertIn(why, out.getvalue())
            args = argparse.Namespace(files=[name], all=False, base=None)
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(check.cmd_lint(args), check.DID_NOT_RUN)

    def test_an_absolute_path_and_one_from_a_directory_below_are_the_same_file(self):
        want = 'tools/tests/b_mutations.json'
        before = os.getcwd()
        os.chdir(os.path.join(self.tmp.name, 'tools'))
        try:
            self.assertEqual(check.named_sources([
                want, os.path.join(self.tmp.name, want), 'tests/b_mutations.json']), [want] * 3)
        finally:
            os.chdir(before)

    def test_a_revision_that_is_none_is_refused_and_does_not_read_as_no_change(self):
        for given in ({'base': 'nosuch'}, {'base': None, 'changed': 'nosuch'}):
            with contextlib.redirect_stdout(io.StringIO()) as out:
                self.assertEqual(check.cmd_lint(argparse.Namespace(files=[], all=False, **given)),
                                 check.DID_NOT_RUN)
            self.assertIn('[FAIL] lint: nosuch is no commit', out.getvalue())


class Embedded(unittest.TestCase):
    """What a source takes in by #embed is built before clang-tidy reads it."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        tree = self.root / 'build/win'
        for name, text in (('carry.cpp', '  #embed "x.dll"\n#embed "here.bin"\n'), ('here.bin', ''),
                           ('plain.cpp', '// #embed "y.dll"\n'), ('far.cpp', '#embed "z.dll"\n')):
            path = self.root / 'lib' / name
            path.parent.mkdir(exist_ok=True)
            path.write_text(text)
        tree.mkdir(parents=True)
        (tree / 'compile_commands.json').write_text(json.dumps([
            {'directory': str(tree), 'file': '../../lib/' + name, 'command': 'c++ --embed-dir=%s -c'
             % at} for name, at in (('carry.cpp', tree / 'vtr/x'), ('plain.cpp', tree / 'vtr/y'),
                                    ('far.cpp', self.root / 'lib/made'))]))

    def tidy(self, units, builds=True):
        """(lint_tidy's result, the targets built, whether clang-tidy ran)."""
        built = []

        def build(preset, targets):
            built.append(targets)
            return builds or targets == ['build.ninja']
        with patch.object(check, 'ROOT', str(self.root)), \
                patch.object(check, 'tidy_units', side_effect=list), \
                patch.object(check, 'tidy_groups', side_effect=lambda units: {'win': units}), \
                patch.object(check, 'absent_here', return_value=False), \
                patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(check, 'gcc_cross_tidy_args', return_value=[]), \
                patch.object(check, 'log_path', return_value='log'), \
                patch.object(check, 'build', side_effect=build), \
                patch.object(check, 'run_parallel', return_value=(0, '', 1.0)) as ran, \
                contextlib.redirect_stdout(io.StringIO()):
            return check.lint_tidy(units), built[1:], ran.called

    def test_the_product_is_built_first(self):
        self.assertEqual(self.tidy(['lib/carry.cpp', 'lib/plain.cpp']),
                         (True, [['vtr/x/x.dll']], True))
        self.assertEqual(self.tidy(['lib/carry.cpp'], builds=False),
                         (False, [['vtr/x/x.dll']], False))

    def test_nothing_is_built_for_a_source_without_one(self):
        self.assertEqual(self.tidy(['lib/plain.cpp']), (True, [], True))
        self.assertEqual(self.tidy(['lib/far.cpp']), (True, [], True))  # not a build product


if __name__ == '__main__':
    unittest.main()
