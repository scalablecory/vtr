"""tools/footprint/size_table.py: the rows it measures, what it says of a README that has others,
and what --write changes. The build and the programs' sections are stand-ins. Mutations:
size_table_mutations.json."""
import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'footprint'))
import size_table  # noqa: E402

SPEC = {'programs': 'x_size', 'rows': [{'part': 1, 'over': 0, 'text': 'calls `a()`'},
                                       {'part': 2, 'over': 1, 'text': 'and `b()`'},
                                       {'part': 3, 'over': 1, 'text': 'or `c()`'}]}
SIZES = {0: (1000, 10), 1: (76840, 1010), 2: (78552, 1010), 3: (76800, 1000)}
ROWS = ['| calls `a()` | 75,840 | 1,000 |', '| and `b()` | +1,712 | +0 |',
        '| or `c()` | -40 | -10 |']


class SizeTable(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.dir = self.root / 'libraries/core/x'
        (self.dir / 'tests').mkdir(parents=True)
        (self.dir / 'CMakeLists.txt').write_text('')
        (self.dir / 'tests/sizes.json').write_text(json.dumps(SPEC))
        self.readme(ROWS)

    def readme(self, rows):
        (self.dir / 'README.md').write_text('\n'.join(['# x', '', '| the program | code | c |',
                                                       '|---|---|---|', *rows, '', 'End.', '']))

    def run_it(self, *argv, builds=True):
        """(the exit status, what it prints, the programs that were built)."""
        built = []

        def run(cmd, **_):
            built.extend(cmd[-1].split(','))
            return mock.Mock(returncode=0 if builds else 1)

        def sections(path):
            text, constants = SIZES[int(path[-1])]
            return {'.text': text, '.rodata': constants, '.data': 7}
        out = io.StringIO()
        with mock.patch.object(size_table.subprocess, 'run', side_effect=run), \
                mock.patch.object(size_table.build_at, 'built_file', side_effect=lambda _, n: n), \
                mock.patch.object(size_table.footprint, 'sections', side_effect=sections), \
                contextlib.redirect_stdout(out):
            status = size_table.main([*argv], self.root)
        return status, out.getvalue(), built

    def test_a_readme_that_has_the_rows_passes(self):
        status, out, built = self.run_it('x')
        self.assertEqual((status, built), (0, ['x_size_0', 'x_size_1', 'x_size_2', 'x_size_3']))
        self.assertEqual(out, '\n'.join(ROWS) + '\nsize_table: libraries/core/x/README.md has '
                         'these 3 rows\n')

    def test_an_old_row_is_told_and_written_when_asked(self):
        self.readme(['| calls `a()` | 75,000 | 1,000 |', *ROWS[1:]])
        before = (self.dir / 'README.md').read_text()
        status, out, _ = self.run_it('x')
        self.assertEqual((status, (self.dir / 'README.md').read_text()), (1, before))
        self.assertIn('is old in 1 of 3 rows:\n  calls `a()`: the README says 75,000 | 1,000 |\n',
                      out)
        status, out, _ = self.run_it('x', '--write')
        self.assertEqual(status, 0)
        self.assertTrue(out.endswith('size_table: written\n'))
        self.assertEqual((self.dir / 'README.md').read_text(),
                         before.replace('75,000', '75,840'))

    def test_a_row_without_a_place_fails_also_when_written(self):
        self.readme([ROWS[0], ROWS[0], ROWS[1]])
        for more in ([], ['--write']):
            status, out, _ = self.run_it('x', *more)
            self.assertEqual(status, 1)
            self.assertIn('  calls `a()`: 2 such rows\n  or `c()`: no such row\n', out)
        self.assertIn('written, but for: calls `a()`: 2 such rows; or `c()`: no such row\n', out)

    BUILT = ['--built', *('/b/x_size_%d' % part for part in SIZES)]

    def test_the_test_of_built_programs_builds_none_and_lets_a_number_be_a_little_old(self):
        for old, status in (('75,840 | 1,000', 0), ('74,324 | 1,256', 0), ('77,356 | 744', 0),
                            ('74,323 | 1,000', 1), ('77,357 | 1,000', 1), ('75,840 | 1,257', 1),
                            ('75,840 | 743', 1), ('75,840 | none', 1)):
            self.readme(['| calls `a()` | %s |' % old, *ROWS[1:]])
            before = (self.dir / 'README.md').read_text()
            got, out, built = self.run_it('x', *self.BUILT)
            self.assertEqual((got, built, (self.dir / 'README.md').read_text()),
                             (status, [], before), old)
            self.assertIn('is old in 1 of 3' if status else 'has these 3 rows, or nearly', out)
            self.assertEqual('size_table.py x --write puts them in' in out, bool(status))

    def test_built_programs_need_every_row_and_every_program(self):
        self.readme(ROWS[:2])
        self.assertEqual(self.run_it('x', *self.BUILT)[0], 1)
        self.readme(ROWS)
        self.assertEqual(self.run_it('x', *self.BUILT[:-1])[:2],
                         (2, 'size_table: not among --built: x_size_3\n'))

    def test_alike_names_rows_over_one_program_that_add_nearly_the_same_code(self):
        # Over program 0: 100,000. Over 1: 10,000, 10,099 and 10,102, so that the first and
        # the last differ by more than 1 %. Over 2: 10,000 again.
        sizes = {0: (0, 0), 1: (100000, 0), 2: (110000, 9), 3: (110099, 0), 4: (110102, 0),
                 5: (120000, 0)}
        spec = {'programs': 'x_size', 'rows': [
            {'part': p, 'over': o, 'text': 'row %d' % p}
            for p, o in ((1, 0), (2, 1), (3, 1), (4, 1), (5, 2))]}
        (self.dir / 'tests/sizes.json').write_text(json.dumps(spec))
        with mock.patch.dict(SIZES, sizes):
            status, out, built = self.run_it('x', '--alike')
        self.assertEqual((status, len(built)), (0, 6))
        self.assertEqual(out, 'size_table: libraries/core/x: 2 pairs of 5 rows add nearly the same '
                         'code\n  row 2: +10000\n    row 3: +10099\n'
                         '  row 3: +10099\n    row 4: +10102\n')

    def test_what_cannot_be_measured_is_no_pass(self):
        status, out, _ = self.run_it('x', builds=False)
        self.assertEqual((status, out), (2, 'size_table: the programs do not build\n'))
        self.assertEqual(self.run_it('y')[::2], (2, []))
        (self.dir / 'tests/sizes.json').unlink()
        self.assertEqual(self.run_it('x')[:2],
                         (2, 'size_table: libraries/core/x has no tests/sizes.json\n'))


if __name__ == '__main__':
    unittest.main()
