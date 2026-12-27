"""tools/perf/browser_bench.py: what it reads of the two runs, and the table it makes."""
import importlib.util
import unittest
from pathlib import Path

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


if __name__ == '__main__':
    unittest.main()
