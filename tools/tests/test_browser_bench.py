"""tools/perf/browser_bench.py: what it reads of the two runs, and the tables it makes."""
import contextlib
import importlib.util
import io
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location('browser_bench', ROOT / 'tools/perf/browser_bench.py')
bench = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(bench)

# As tools/bench/include/vtr/bench/bench.hpp prints it.
NATIVE = '''# cpu: some processor
# load average: 1.00 (1 min), 2.00 (5 min)
raster: area, 1163 x 432: edges                           4096 iters     20000.00 ns/op
a name that is longer than the forty-eight columns for it         16 iters   7908541.25 ns/op
'''
# And tools/bench/page/bench.html.
BROWSER = '''raster: area, 1163 x 432: edges                           1024 iters     50000.00 ns/op
a name that is longer than the forty-eight columns for it          4 iters   7908541.25 ns/op
'''
# The same with ?ab: an old module and a new one, and run_page.py's last line.
AB = ('old\tarea\t100.00 110.00 90.00\nnew\tarea\t50.00 55.00 60.00\n'
      'old\tline\t100.00 200.00 150.00\nnew\tline\t160.00 140.00 120.00\n'
      'old\tgone\t1.00\nnew\tadded\t1.00\nbench.html?ab=: passed (3.0 s)\n')


class Reads(unittest.TestCase):
    def test_a_line_gives_a_name_and_the_nanoseconds_of_one_operation(self):
        self.assertEqual(bench.times(NATIVE), {
            'raster: area, 1163 x 432: edges': 20000.0,
            'a name that is longer than the forty-eight columns for it': 7908541.25})

    def test_a_line_of_another_kind_is_no_benchmark(self):
        self.assertEqual(bench.times('# ns/op: median of 5 runs\nno iters here\n'), {})


class Table(unittest.TestCase):
    def test_a_row_has_both_times_and_how_many_times_longer_the_browser_takes(self):
        lines = bench.table(bench.times(NATIVE), bench.times(BROWSER))
        self.assertEqual(lines[0].split(), ['ns/op', 'native', 'browser', 'ratio'])
        self.assertEqual(lines[1].split()[-3:], ['20000', '50000', '2.50'])
        self.assertEqual(lines[2].split()[-3:], ['7908541', '7908541', '1.00'])
        self.assertEqual(len({len(line) for line in lines}), 1)

    def test_an_operation_that_took_no_time_has_no_ratio(self):
        self.assertEqual(bench.table({'a': 0.0}, {'a': 5.0})[1].split(), ['a', '0', '5', '-'])


class Compares(unittest.TestCase):
    def test_the_same_benchmarks_can_be_compared(self):
        self.assertIsNone(bench.only_in_one({'a': 1.0}, {'a': 2.0}))

    def test_one_that_only_one_of_them_has_is_named(self):
        said = bench.only_in_one({'a': 1.0, 'b': 1.0}, {'a': 2.0, 'c': 2.0})
        self.assertIn('b, c', said)
        self.assertNotIn('a,', said)

    def test_no_benchmark_at_all_is_a_fault_too(self):
        self.assertIn('no benchmark', bench.only_in_one({}, {}))


class TwoModules(unittest.TestCase):
    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.files = [str(Path(there.name).resolve() / name) for name in ('a.wasm', 'b.wasm')]
        for i, name in enumerate(self.files):
            Path(name).write_text(str(i))

    def told(self, *words, said=AB, status=0):
        """(exit status, lines, run_page.py's words) of `--ab WORDS` when the page says SAID."""
        done = subprocess.CompletedProcess([], status, said, '')
        with mock.patch.object(bench.subprocess, 'run', return_value=done) as run, \
                contextlib.redirect_stdout(io.StringIO()) as out:
            status = bench.main(['--ab', *(words or self.files)])
        return status, out.getvalue().splitlines(), run.call_args.args[0]

    def test_a_row_has_the_median_and_the_spread_of_each_and_new_over_old(self):
        status, lines, _ = self.told()
        self.assertEqual(status, 0)
        self.assertEqual(lines[0].split(), ['ns/op', 'old', 'spread', 'new', 'spread', 'new/old'])
        self.assertEqual(lines[1].split(), ['area', '100.0', '20.0%', '55.0', '18.2%', '0.550'])

    def test_a_difference_within_the_spreads_is_marked(self):
        self.assertEqual(self.told()[1][2].split(),
                         ['line', '150.0', '66.7%', '140.0', '28.6%', '0.933', '~'])
        rows = bench.ab_table({'a': [1.0, 2.0], 'b': [3.0, 4.0], 'c': [3.0, 4.0]},
                              {'a': [2.0, 3.0], 'b': [1.0, 2.0], 'c': [5.0, 6.0]})
        self.assertEqual([row.endswith('~') for row in rows[1:]], [True, False, False])

    def test_a_benchmark_of_one_module_alone_is_named_and_stops_nothing(self):
        lines = self.told()[1]
        self.assertEqual(lines[3:], ['[note] only in OLD, not compared: gone',
                                     '[note] only in NEW, not compared: added'])

    def test_two_modules_with_nothing_in_common_are_a_fault(self):
        status, lines, _ = self.told(said='old\ta\t1.00\nnew\tb\t1.00\n')
        self.assertEqual((status, lines), (1, ['the two modules have no benchmark in common']))

    def test_the_page_gets_the_old_module_as_old(self):
        words = self.told()[2]
        self.assertEqual(words[words.index('/old.wasm') + 1], self.files[0])
        self.assertEqual(words[words.index('/new.wasm') + 1], self.files[1])
        self.assertIn('ab=', words[-1])

    def test_the_same_bytes_are_said_to_be_the_same(self):
        self.assertNotIn('the same to the byte', '\n'.join(self.told()[1]))
        Path(self.files[1]).write_text('0')
        self.assertIn('the same to the byte', self.told()[1][-1])

    def test_a_page_that_failed_and_a_machine_without_a_browser_give_their_status(self):
        for given, wanted in ((1, 1), (77, 77)):
            self.assertEqual(self.told(status=given)[0], wanted)

    def test_one_file_twice_and_one_that_is_not_there_are_refused(self):
        for words, why in ((self.files[:1] * 2, 'names .*a.wasm twice'),
                           ((self.files[0], '/gone.wasm'), 'no such file: /gone.wasm')):
            with self.assertRaisesRegex(SystemExit, why):
                self.told(*words)


if __name__ == '__main__':
    unittest.main()
