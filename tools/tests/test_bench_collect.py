"""tools/bench/collect.py: results keyed by binary and benchmark (a saved base copy beside
the new build stays its own row), and `--ab A B` with both columns and B/A. The
binaries are the test's own scripts in a fixture build tree; the machine lock is
replaced by a no-op. Mutations: tools/tests/bench_collect_mutations.json."""
import contextlib
import importlib.util
import io
from pathlib import Path
import tempfile
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
_spec = importlib.util.spec_from_file_location('bench_collect', TOOLS / 'bench' / 'collect.py')
collect = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(collect)


@contextlib.contextmanager
def no_lock(*_args, **_kw):
    yield {'load_start': 0.0}


class Collect(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.root = Path(self.dir.name)
        for p in (mock.patch.object(collect, 'ROOT', self.root),
                  mock.patch.object(collect.lock, 'measuring', no_lock)):
            p.start()
            self.addCleanup(p.stop)

    def bench(self, rel, rows):
        """An executable at `rel` printing `rows` [(name, ns)] as a bench binary does; a
        list of rows per run cycles through them."""
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        runs = rows if isinstance(rows[0], list) else [rows]
        state = p.with_suffix('.n')
        cases = '\n'.join('  %d) printf "%s";;' % (
            i, ''.join('%s  100 iters  %.1f ns/op\\n' % r for r in run))
            for i, run in enumerate(runs))
        p.write_text('#!/bin/sh\nn=$(cat %s 2>/dev/null || echo 0)\n'
                     'echo $(( (n + 1) %% %d )) > %s\n'
                     'echo "# machine: test"\ncase $n in\n%s\nesac\n'
                     % (state, len(runs), state, cases))
        p.chmod(0o755)
        return p

    def run_main(self, *argv):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = collect.main(list(argv))
        return code, out.getvalue()

    def built(self, name, rows):
        return self.bench('build/linux-clang/vtr/%s/%s' % (name.split('_')[0], name), rows)

    def test_every_binary_by_default_with_the_fastest_run(self):
        self.built('tcp_bench', [[('send', 30.0)], [('send', 20.0)], [('send', 25.0)]])
        self.built('http_bench', [('parse', 12.5)])
        code, out = self.run_main('--runs', '3')
        self.assertEqual(code, 0, out)
        self.assertIn('# machine: test\n', out)
        self.assertIn('| `tcp_bench` | send | 20.0 |\n', out)
        self.assertIn('| `http_bench` | parse | 12.5 |\n', out)

    def test_a_windows_presets_binaries_are_named_without_exe(self):
        self.bench('build/windows-clang/vtr/rio/rio_bench.exe', [('send', 3.0)])
        self.bench('build/windows-clang/vtr/iocp/iocp_bench.exe', [('post', 4.0)])
        for names, others in ((['rio_bench'], False), ([], True)):
            code, out = self.run_main('--preset', 'windows-clang', '--runs', '1', *names)
            self.assertEqual(code, 0, out)
            self.assertIn('| `rio_bench` | send | 3.0 |\n', out)
            self.assertEqual('| `iocp_bench` | post | 4.0 |\n' in out, others)

    def test_a_base_copy_and_the_build_stay_two_rows(self):
        base = self.bench('saved/json_bench', [('parse', 40.0)])
        self.built('json_bench', [('parse', 30.0)])
        code, out = self.run_main('--runs', '2', str(base), 'json_bench')
        self.assertEqual(code, 0, out)
        self.assertIn('| `%s` | parse | 40.0 |\n' % base, out)
        self.assertIn('| `json_bench` | parse | 30.0 |\n', out)

    def test_one_name_built_twice_is_told_apart_by_path(self):
        a = self.bench('build/linux-clang/vtr/a/x_bench', [('op', 1.0)])
        b = self.bench('build/linux-clang/vtr/b/x_bench', [('op', 2.0)])
        code, out = self.run_main('--runs', '1', 'x_bench')
        self.assertEqual(code, 0, out)
        self.assertIn('| `%s` | op | 1.0 |\n' % a, out)
        self.assertIn('| `%s` | op | 2.0 |\n' % b, out)

    def test_ab_prints_both_columns_and_the_ratio(self):
        base = self.bench('saved/json_bench', [('parse', 40.0), ('old only', 5.0)])
        self.built('json_bench', [('parse', 30.0), ('new only', 7.0)])
        code, out = self.run_main('--runs', '2', '--ab', str(base), 'json_bench')
        self.assertEqual(code, 0, out)
        self.assertIn('A: `%s`, B: `json_bench`\n' % base, out)
        self.assertIn('| Benchmark | A ns/op | B ns/op | B/A |\n', out)
        self.assertIn('| parse | 40.0 | 30.0 | 0.750 |\n', out)
        self.assertIn('| old only | 5.0 | - | - |\n', out)
        self.assertIn('| new only | - | 7.0 | - |\n', out)

    def test_ab_ratio_of_a_zero_b_is_zero(self):
        self.built('a_bench', [('folded', 2.0)])
        self.built('b_bench', [('folded', 0.0)])
        code, out = self.run_main('--runs', '1', '--ab', 'a_bench', 'b_bench')
        self.assertIn('| folded | 2.0 | 0.0 | 0.000 |\n', out)

    def test_ab_runs_alternate(self):
        log = self.root / 'order'
        for name in ('a_bench', 'b_bench'):
            p = self.built(name, [('op', 1.0)])
            p.write_text(p.read_text().replace('echo "# machine',
                                               'echo %s >> %s\necho "# machine' % (name, log)))
        self.run_main('--runs', '2', '--ab', 'a_bench', 'b_bench')
        self.assertEqual(log.read_text().split(), ['a_bench', 'b_bench', 'a_bench', 'b_bench'])

    def test_ab_refuses_the_same_binary_twice(self):
        self.built('json_bench', [('parse', 30.0)])
        with self.assertRaises(SystemExit) as e:
            self.run_main('--ab', 'json_bench', 'json_bench')
        self.assertIn('--ab needs two different binaries', str(e.exception))

    def test_ab_rev_compares_with_the_binary_built_at_the_revision(self):
        self.built('json_bench', [('parse', 30.0)])
        old = self.bench('old/json_bench', [('parse', 40.0)])
        with mock.patch.object(collect.build_at, 'program', return_value=str(old)) as program:
            code, out = self.run_main('--runs', '1', '--ab-rev', 'v1', 'json_bench')
            self.assertEqual(program.call_args.args[:3], ('v1', 'linux-clang', 'json_bench'))
            self.assertIn('A: `json_bench at v1`, B: `json_bench`\n', out)
            self.assertIn('| parse | 40.0 | 30.0 | 0.750 |\n', out)
            with self.assertRaisesRegex(SystemExit, 'name no others'):
                self.run_main('--ab-rev', 'v1', 'json_bench', 'json_bench')

    def filtered(self, rel, *rows):
        """A binary that takes --iterations and --filter as the harness does, and logs its
        options."""
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text('#!/bin/sh\necho "$0" "$@" >> %s\necho "# machine: test"\n'
                     'while [ $# -gt 0 ]; do [ "$1" = --filter ] && text=$2; shift; done\n'
                     'printf "%s" | grep -F -- "$text"\nexit 0\n' % (
                         self.root / 'log', ''.join('%s  100 iters  %.1f ns/op\\n' % r
                                                    for r in rows)))
        p.chmod(0o755)
        return p

    def test_a_filter_goes_to_each_binary_that_has_such_a_benchmark(self):
        tcp = self.filtered('build/linux-clang/vtr/tcp/tcp_bench', ('send', 3.0), ('ack', 4.0))
        self.filtered('build/linux-clang/vtr/http/http_bench', ('parse', 5.0))
        code, out = self.run_main('--runs', '2', '--filter', 'send')
        self.assertEqual(code, 0, out)
        self.assertEqual([line for line in out.splitlines() if '_bench' in line],
                         ['| `tcp_bench` | send | 3.0 |'])
        log = (self.root / 'log').read_text().splitlines()
        self.assertEqual(log[2:], ['%s --filter send' % tcp] * 2)

    def test_a_filter_that_selects_nothing_is_refused_before_the_lock(self):
        self.filtered('build/linux-clang/vtr/tcp/tcp_bench', ('send', 3.0))
        with mock.patch.object(collect.lock, 'measuring') as lock, \
                self.assertRaisesRegex(SystemExit, "no benchmark of tcp_bench holds 'gone'"):
            self.run_main('--filter', 'gone')
        lock.assert_not_called()

    def test_ab_with_a_filter_only_one_binary_has_keeps_both_columns(self):
        self.filtered('build/linux-clang/vtr/a/a_bench', ('old', 3.0))
        self.filtered('build/linux-clang/vtr/b/b_bench', ('new', 4.0))
        _, out = self.run_main('--runs', '1', '--filter', 'new', '--ab', 'a_bench', 'b_bench')
        self.assertIn('A: `a_bench`, B: `b_bench`\n', out)
        self.assertIn('| new | - | 4.0 | - |\n', out)

    def test_a_missing_binary_is_named(self):
        self.built('json_bench', [('parse', 30.0)])
        with self.assertRaises(SystemExit) as e:
            self.run_main('nope_bench', 'saved/x_bench')
        self.assertIn(': nope_bench, saved/x_bench', str(e.exception))


if __name__ == '__main__':
    unittest.main()
