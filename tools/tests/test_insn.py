"""tools/perf/insn.py: callgrind instructions per operation of a benchmark binary.

The smoke case compiles a two-benchmark fixture against tools/bench's harness into a
temporary directory and measures it under callgrind (about 3 s); it is skipped without
valgrind or clang++-20. The rest parses canned callgrind_annotate output."""
import importlib.util
import io
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from contextlib import redirect_stdout
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
s = importlib.util.spec_from_file_location('vtr_insn', TOOLS / 'perf' / 'insn.py')
insn = importlib.util.module_from_spec(s)
s.loader.exec_module(insn)

FIXTURE = r'''
#include <cstdint>
#include <vtr/bench/bench.hpp>
[[gnu::noinline]] std::uint64_t spin(std::uint64_t n) {
  std::uint64_t x = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    x = x * 3 + i;
    vtr::bench::do_not_optimize(x);
  }
  return x;
}
BENCHMARK("fixture: one hundred steps", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(spin(100));
}
BENCHMARK("fixture: one thousand steps", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(spin(1000));
}
VTR_BENCH_MAIN
'''

ANNOTATE = '''--------------------------------------------------------------------------------
Ir
--------------------------------------------------------------------------------
1,000  PROGRAM TOTALS

--------------------------------------------------------------------------------
Ir           file:function
--------------------------------------------------------------------------------
600  /src/a.cpp:spin(unsigned long) [/tmp/x/bench]
300  ./string/../sysdeps/x86_64/memchr.S:__memchr_avx2 [/usr/lib/libc.so.6]
 50  /usr/include/c++/14/string_view:spin(unsigned long) [/tmp/x/bench]
 50  ???:0x0000000000001234 [/tmp/x/bench]
'''


class Parsing(unittest.TestCase):
    def test_a_function_is_counted_once_under_its_name_across_files(self):
        done = subprocess.CompletedProcess([], 0, ANNOTATE, '')
        with mock.patch.object(insn.subprocess, 'run', return_value=done):
            costs = insn.by_function('cg')
        self.assertEqual(costs['spin(unsigned long)'], 650)
        self.assertEqual(costs['__memchr_avx2'], 300)
        self.assertNotIn('PROGRAM TOTALS', ' '.join(costs))
        self.assertEqual(sum(costs.values()), 1000)

    def base_rev(self, binary, *rev):
        """The program built for `insn.py BINARY --base-rev REV`, and what is printed."""
        def revision(root, name=None):
            self.assertEqual(root, insn.ROOT)
            return ('the merge base', None) if name is None else ('commit of ' + name, 'moved on')
        err = io.StringIO()
        with mock.patch.object(insn.build_at, 'program', return_value='old') as program, \
                mock.patch.object(insn.merge_base, 'base_revision', revision), \
                mock.patch.object(insn.shutil, 'which', return_value='x'), \
                mock.patch.object(insn, 'names', return_value=['op']), \
                mock.patch.object(insn, 'measure', side_effect=lambda b, *_: (
                    200.0 if b == 'old' else 100.0, [])), \
                mock.patch('sys.stderr', err), redirect_stdout(io.StringIO()) as out:
            insn.main([binary, '--base-rev', *rev])
        return program.call_args.args[:3], out.getvalue(), err.getvalue()

    def test_base_rev_compares_with_the_same_binary_at_the_revision(self):
        got, out, err = self.base_rev(insn.ROOT + '/build/linux-clang/vtr/x/x_bench', 'v1')
        self.assertEqual(got, ('commit of v1', 'linux-clang', 'x_bench'))
        self.assertIn('(base 200.0, -50.0%)', out)
        self.assertIn('note: moved on', err)

    def test_base_rev_without_a_revision_is_the_merge_base(self):
        got, out, err = self.base_rev(insn.ROOT + '/build/linux-clang/vtr/x/x_bench')
        self.assertEqual(got, ('the merge base', 'linux-clang', 'x_bench'))
        self.assertIn('(base 200.0, -50.0%)', out)
        self.assertNotIn('note', err)

    def test_base_rev_needs_a_binary_of_the_build_tree(self):
        for binary in ('/tmp/x_bench', insn.ROOT + '/build/x_bench'):
            for rev in (['v1'], []):
                with self.assertRaises(SystemExit):
                    self.base_rev(binary, *rev)

    # {benchmark: instructions per operation}: two names hold the first one.
    NESTED = {'parse': 7, 'parse a head': 100, 'parse a head again': 1000, 'send': 5}

    def nested(self, *args, base=None):
        """What insn.py prints for a binary of NESTED's benchmarks, selected by substring as
        the harness does (`base`: the benchmarks of the binary `old`)."""
        def of(binary, text):
            return [n for n in (base if binary == 'old' else self.NESTED) if text in n]

        def callgrind(binary, text, iterations, _dir):
            costs = {n: self.NESTED[n] * iterations for n in of(binary, text)}
            return 9999 + sum(costs.values()), costs
        with mock.patch.object(insn, 'names', of), \
                mock.patch.object(insn, 'callgrind', callgrind), \
                mock.patch.object(insn, 'by_function', lambda costs: costs), \
                mock.patch.object(insn.shutil, 'which', return_value='x'), \
                redirect_stdout(io.StringIO()) as out:
            insn.main(['bin', '--iterations', '10', *args])
        return out.getvalue().splitlines()

    def test_a_name_that_others_hold_is_counted_alone(self):
        self.assertEqual(self.nested('--filter', 'parse'), [
            '%s: %d.0 instructions per operation' % (n, self.NESTED[n])
            for n in ('parse', 'parse a head', 'parse a head again')])
        self.assertEqual(self.nested('--exact', 'parse', '--by-function', '3'), [
            'parse: 7.0 instructions per operation', '        7.0  parse',
            '        0.0  (the rest)'])

    def test_an_exact_name_that_is_none_is_refused_with_those_that_hold_it(self):
        with self.assertRaisesRegex(SystemExit, "named 'a head'; names that hold it: parse a "
                                                'head, parse a head again$'):
            self.nested('--exact', 'a head')
        for name in ('gone', ''):
            with self.assertRaisesRegex(SystemExit, "is named '%s'$" % name):
                self.nested('--exact', name)

    def test_a_benchmark_the_base_lacks_has_no_base(self):
        self.assertEqual(self.nested('--exact', 'parse', '--base', 'old', base=['parse a head']),
                         ['parse: 7.0 instructions per operation (the base has none)'])
        self.assertEqual(self.nested('--exact', 'parse', '--base', 'old',
                                     base=['parse', 'parse a head']),
                         ['parse: 7.0 instructions per operation (base 7.0, +0.0%)'])

    def test_two_benchmarks_of_one_name_are_refused(self):
        with mock.patch.object(insn, 'names', return_value=['op', 'op']), \
                self.assertRaisesRegex(SystemExit, "bin has 2 benchmarks named 'op'"):
            insn.cost('bin', 'op', 10, '', 0)

    def test_iterations_below_one_are_refused(self):
        with self.assertRaises(SystemExit), mock.patch('sys.stderr', io.StringIO()):
            insn.main(['bin', '--iterations', '0'])


@unittest.skipUnless(shutil.which('valgrind') and shutil.which('callgrind_annotate')
                     and shutil.which('clang++-20'), 'needs valgrind and clang++-20')
class Smoke(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        src = Path(cls.tmp.name) / 'fixture.cpp'
        src.write_text(FIXTURE)
        cls.bin = str(Path(cls.tmp.name) / 'fixture')
        subprocess.run(['clang++-20', '-O2', '-g', '-std=c++23', f'-I{TOOLS}/bench/include',
                        str(src), '-o', cls.bin], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_tool(self, *args):
        out = io.StringIO()
        with redirect_stdout(out):
            self.assertEqual(insn.main([self.bin, '--iterations', '200', *args]), 0)
        return out.getvalue().splitlines()

    def test_the_count_is_per_operation_and_ten_times_for_ten_times_the_work(self):
        lines = self.run_tool()
        self.assertEqual(len(lines), 2)
        small = float(lines[0].split(': ')[-1].split()[0])
        large = float(lines[1].split(': ')[-1].split()[0])
        self.assertTrue(lines[0].startswith('fixture: one hundred steps: '))
        self.assertGreater(small, 300)  # at least three instructions a step
        self.assertLess(small, 2000)
        self.assertGreater(large / small, 8)
        self.assertLess(large / small, 11)

    def test_by_function_names_the_hot_function_and_base_compares_two_binaries(self):
        lines = self.run_tool('--filter', 'one hundred', '--by-function', '1', '--base', self.bin)
        self.assertEqual(len(lines), 3)
        self.assertIn('(base ', lines[0])
        change = float(lines[0].rsplit(', ', 1)[1].rstrip('%)'))  # the same binary: no change
        self.assertLess(abs(change), 0.5)
        self.assertIn('spin(unsigned long)', lines[1])
        self.assertTrue(lines[2].endswith('(the rest)'))


if __name__ == '__main__':
    unittest.main()
