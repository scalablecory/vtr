"""tools/perf/insn.py: callgrind instructions per operation of a benchmark binary.

The smoke case compiles a two-benchmark fixture against tools/bench's harness into a
temporary directory and measures it under callgrind (about 3 s); it is skipped without
valgrind or clang++-20. The rest parses canned callgrind_annotate output, and makes a program with
other headers in the build tree of linked_tree.py, whose compiler writes down what it is told."""
import importlib.util
import io
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import unittest
from contextlib import redirect_stdout
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
s = importlib.util.spec_from_file_location('vtr_insn', TOOLS / 'perf' / 'insn.py')
insn = importlib.util.module_from_spec(s)
s.loader.exec_module(insn)
import image_insn  # noqa: E402  (insn.py put its directory on the path)
sys.path.insert(0, str(TOOLS / 'tests'))
import linked_tree  # noqa: E402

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

    def test_a_count_is_that_of_a_plain_processor_with_the_callers_other_variables(self):
        done = subprocess.CompletedProcess([], 0, '', 'Collected : 5')
        with mock.patch.object(insn.subprocess, 'run', return_value=done) as run, \
                mock.patch.dict('os.environ', {'GLIBC_TUNABLES': 'other', 'KEPT': '1'}):
            self.assertEqual(insn.callgrind('bin', 'op', 1, '/')[0], 5)
        env = run.call_args.kwargs['env']
        self.assertEqual((env['GLIBC_TUNABLES'], env['KEPT']), (insn.PLAIN, '1'))
        self.assertIn('-ERMS', insn.PLAIN)

    def setUp(self):
        there = Path(self.enterContext(tempfile.TemporaryDirectory()))
        for preset in ('linux-clang', 'probe'):
            (there / 'build' / preset / 'vtr/x').mkdir(parents=True)
        (there / 'build/linux-clang/CMakeCache.txt').touch()
        self.enterContext(mock.patch.object(insn, 'ROOT', str(there)))
        self.built = []
        self.enterContext(mock.patch.object(
            insn, 'build', lambda preset, target, _: self.built.append((preset, target))))

    def test_a_program_of_the_build_tree_is_built_before_it_is_counted(self):
        for at in ('build/linux-clang/vtr/x/x_bench', 'build/probe/x_bench', 'x_bench'):
            def names(binary, _):
                self.assertEqual(self.built, [('linux-clang', 'x_bench')] * ('clang' in binary))
                return ['op']
            with mock.patch.object(insn, 'names', names), redirect_stdout(io.StringIO()), \
                    mock.patch.object(insn.shutil, 'which', return_value='x'), \
                    mock.patch.object(insn, 'measure', return_value=(1.0, [])):
                insn.main([insn.ROOT + '/' + at])
            self.built.clear()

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


class Limit(unittest.TestCase):
    """A run of insn.py on a stand-in program of two benchmarks, under a stand-in valgrind that
    counts seven per operation, and the second only once the file `go` is there."""
    VALGRIND = ('#!/usr/bin/env python3\nimport os, sys, time\nn, name = int(sys.argv[5]), '
                'sys.argv[7]\nend = time.monotonic() + 40\n'
                'while name == "second" and not os.path.exists("go") and '
                'time.monotonic() < end:\n    time.sleep(0.05)\n'
                'print("Collected :", 7 * n, file=sys.stderr)\n')

    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        program = ('#!/usr/bin/env python3\nimport sys\nwant = sys.argv[4:]\n'
                   'for name in ("first", "second"):\n    if not want or want[0] == name:\n'
                   '        print(name + "    0 iters")\n')
        for name, text in (('bench', program), ('valgrind', self.VALGRIND),
                           ('callgrind_annotate', '')):
            (self.root / name).write_text(text)
            (self.root / name).chmod(0o755)

    def start(self, *words):
        p = subprocess.Popen(
            [sys.executable, str(TOOLS / 'perf/insn.py'), './bench', *words], cwd=self.root,
            env={**os.environ, 'PATH': '%s:%s' % (self.root, os.environ['PATH'])},
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        watch = threading.Timer(30, p.kill)
        watch.start()
        for clean in (p.stdout.close, p.stderr.close, p.wait, p.kill, watch.cancel):
            self.addCleanup(clean)  # the last one first
        return p

    def test_at_the_limit_it_stops_and_names_the_benchmark(self):
        out, err = self.start('--limit', '0.1', '--iterations', '500').communicate(timeout=25)
        self.assertEqual(out, 'first: 7.0 instructions per operation\n')
        self.assertEqual(err, "insn: stopped at the limit of 0.1 min in 'second': 1 of 2 "
                              'benchmarks counted. Go on with fewer operations (--iterations '
                              '50), one benchmark (--exact NAME) or more time (--limit '
                              'MINUTES)\n')

    def test_each_line_comes_as_its_benchmark_is_counted(self):
        for limit in ('0.3', '0'):  # 18 s, and none
            (self.root / 'go').unlink(missing_ok=True)
            p = self.start('--limit', limit)
            self.assertEqual(p.stdout.readline(), 'first: 7.0 instructions per operation\n')
            (self.root / 'go').touch()
            out, err = p.communicate()
            self.assertEqual((p.returncode, out, err),
                             (0, 'second: 7.0 instructions per operation\n', ''))


@unittest.skipUnless(shutil.which('ninja'), 'no ninja')
class Headers(unittest.TestCase):
    FILES = {'src/include/vtr/a/one.hpp': 'a', 'libraries/c/include/vtr/c/one.hpp': 'c',
             'src/lamp.cpp': '#include <vtr/a/one.hpp>\n', 'src/more.cpp': '\n',
             'src/iocp_loopback_only.cpp': '\n', 'libraries/net/tests/other.cpp': '\n',
             'tools/check.py': 'import subprocess, sys\nprint(sys.argv[1:])\n'
                               'sys.exit(subprocess.call(["ninja", "-C", "build/linux-clang", '
                               'sys.argv[-1]]))\n',
             'mine/vtr/a/one.hpp': 'mine'}

    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.root = Path(os.path.realpath(there.name))
        linked_tree.make(self.root, 'linux-clang')
        for path, text in self.FILES.items():
            (self.root / path).parent.mkdir(parents=True, exist_ok=True)
            (self.root / path).write_text(text)
        subprocess.run(['git', 'init', '-q'], cwd=self.root, check=True)

    def variant(self, folder='mine'):
        """(what with_headers gives, what it says), run in the fixture's root."""
        with tempfile.TemporaryFile('w+') as err, mock.patch('sys.stderr', err), \
                mock.patch.object(insn.subprocess, 'run', self.there(subprocess.run)):
            insn.build('linux-clang', 'lamp', str(self.root))
            got = insn.with_headers(str(self.root / folder), 'linux-clang', 'lamp',
                                    str(self.root / 'out'), str(self.root))
            err.seek(0)
            return got, err.read()

    def there(self, run):
        return lambda *args, **more: run(*args, **{'cwd': self.root, **more})

    def test_the_base_is_the_program_with_the_folders_header(self):
        got, said = self.variant()
        self.assertTrue((self.root / 'build/linux-clang/v/lamp/lamp.exe').is_file(), said)
        self.assertEqual((self.root / 'out/program/include/vtr/a/one.hpp').read_text(), 'mine')
        self.assertIn(str(self.root / 'out/program/0.o'), linked_tree.built(got)[1])
        self.assertIn('the base has vtr/a/one.hpp of ', said)
        self.assertIn(', 1 source(s) compiled again', said)

    def test_a_folder_without_a_file_and_one_with_no_header_of_the_tree_are_refused(self):
        for folder, why in (('gone', 'no file in '), ('src', 'no headers iocp_loopback_only.cpp')):
            with self.assertRaisesRegex(SystemExit, why):
                self.variant(folder)

    def test_a_program_that_does_not_build_is_not_counted(self):
        (self.root / 'src/lamp.cpp').unlink()
        with self.assertRaisesRegex(SystemExit, 'lamp of linux-clang is not built, so nothing'):
            self.variant()

    def test_base_headers_compares_with_that_program(self):
        self.enterContext(mock.patch.object(insn, 'ROOT', str(self.root)))
        with mock.patch.object(insn, 'with_headers', return_value='old') as made, \
                mock.patch.object(insn.shutil, 'which', return_value='x'), \
                mock.patch.object(insn, 'names', return_value=['op']), \
                mock.patch.object(insn, 'measure', side_effect=lambda b, *_: (
                    200.0 if b == 'old' else 100.0, [])), \
                redirect_stdout(io.StringIO()) as out:
            insn.main([insn.ROOT + '/build/linux-clang/vtr/x/x_bench', '--base-headers', 'mine'])
        self.assertEqual(made.call_args.args[:3], ('mine', 'linux-clang', 'x_bench'))
        self.assertIn('(base 200.0, -50.0%)', out.getvalue())


class Image(unittest.TestCase):
    """--image: a run of an image under QEMU, whose plugin's report is canned."""
    # Thumb addresses are odd in the symbol table; `.isra.0` is GCC's clone.
    SYMBOLS = ('10000000 R vectors\n10000101 T start\n10000201 t spin(int) (.isra.0)\n'
               '10000280 r table\n10000301 W __aeabi_dmul\n20000000 B data\n')
    REPORT = ('collected 5 entries in the hash table\npc, tcount, icount, ecount\n'
              '0x0000000010000200, 1, 2, 100\n0x00000000100002fe, 2, 1, 50\n'
              '0x0000000010000300, 1, 7, 100\n0x0000000010000100, 1, 5, 1\n'
              '0x0000000000000010, 1, 3, 1\n')

    def setUp(self):
        self.dir = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.elf = self.dir / 'image.elf'
        self.header(40)

    def header(self, machine, elf_class=1):
        self.elf.write_bytes(b'\x7fELF' + bytes([elf_class]) + bytes(13)
                             + machine.to_bytes(2, 'little'))

    def run_tool(self, *args, status=33, report=REPORT, slow=False):
        """What `insn.py --image` prints; the QEMU command is in self.command."""
        def run(cmd, **kw):
            if cmd[0] == 'llvm-nm-20':
                return subprocess.CompletedProcess(cmd, 0, self.SYMBOLS, '')
            self.command = cmd
            if slow:
                raise subprocess.TimeoutExpired(cmd, kw['timeout'])
            Path(cmd[cmd.index('-D') + 1]).write_text(report)
            return subprocess.CompletedProcess(cmd, status, 'the guest said this', '')
        out = io.StringIO()
        with mock.patch.object(image_insn.subprocess, 'run', run), \
                mock.patch.object(image_insn, 'plugin', return_value='/p/libhotblocks.so'), \
                mock.patch.object(image_insn.qemu_run, 'qemu_binary', lambda name: name), \
                redirect_stdout(out):
            self.assertEqual(insn.main(['--image', str(self.elf), *args]), 0)
        return out.getvalue().splitlines()

    def test_blocks_count_for_the_function_that_holds_them(self):
        self.assertEqual(self.run_tool(), [
            'image.elf: 958 instructions from reset to exit',
            '              700  73.1%  __aeabi_dmul',
            '              250  26.1%  spin(int)',
            '                5   0.5%  start',
            '                3   0.3%  (no function)'])

    def test_the_rest_is_one_line(self):
        self.assertEqual(self.run_tool('--by-function', '1')[1:], [
            '              700  73.1%  __aeabi_dmul',
            '              258  26.9%  (the rest)'])

    def test_the_command_is_that_of_the_processor_with_every_block_counted(self):
        for machine, qemu in ((40, 'system-arm'), (243, 'system-riscv32')):
            self.header(machine)
            self.run_tool()
            self.assertTrue(self.command[0].endswith(qemu), self.command[0])
            self.assertIn('-icount shift=0 -plugin /p/libhotblocks.so,limit=0,inline=true '
                          '-d plugin', ' '.join(self.command))

    def test_another_processor_and_a_file_that_is_no_image_are_refused(self):
        for machine, elf_class in ((62, 1), (243, 2)):
            self.header(machine, elf_class)
            with self.assertRaisesRegex(SystemExit, 'is no 32-bit Arm or RISC-V ELF'):
                self.run_tool()
        self.elf.unlink()
        with self.assertRaisesRegex(SystemExit, 'No such file'):
            self.run_tool()

    def test_a_run_that_failed_did_not_end_or_counted_nothing_gives_no_numbers(self):
        with self.assertRaisesRegex(SystemExit, 'status 35, not 33:\nthe guest said this'):
            self.run_tool(status=35)
        with self.assertRaisesRegex(SystemExit, 'did not end in 300 s'):
            self.run_tool(slow=True)
        with self.assertRaisesRegex(SystemExit, 'counted nothing'):
            self.run_tool(report='collected 0 entries in the hash table\n')

    def test_the_plugin_is_found_in_the_source_or_the_installed_tree(self):
        with mock.patch.dict('os.environ', {'VTR_QEMU_SRC': str(self.dir / 'src'),
                                            'VTR_QEMU_PREFIX': str(self.dir / 'opt')}):
            with self.assertRaisesRegex(image_insn.Failed, 'VTR_QEMU_SRC names another'):
                image_insn.plugin()
            for place in ('opt/lib/qemu/plugins', 'src/build/contrib/plugins'):
                path = self.dir / place / 'libhotblocks.so'
                path.parent.mkdir(parents=True)
                path.touch()
                self.assertEqual(image_insn.plugin(), str(path))

    def test_an_image_takes_no_option_of_a_benchmark(self):
        for args in ([], ['bin', '--image', 'x'], ['--image', 'x', '--filter', 'a'],
                     ['--image', 'x', '--base-rev'], ['--image', 'x', '--exact', 'a'],
                     ['--image', 'x', '--base', 'y']):
            with self.assertRaises(SystemExit) as e, mock.patch('sys.stderr', io.StringIO()):
                insn.main(args)
            self.assertEqual(e.exception.code, 2, args)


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
