"""tools/perf/counts.py: what a counts.json holds a benchmark to, and how it is written. The
program is a script that prints as the bench harness does; insn.cost is a stand-in, which
test_insn.py runs for real. Mutations: counts_mutations.json."""
import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'perf'))
import counts  # noqa: E402

BENCH = '''#!/bin/sh
echo '# compiler: Ubuntu Clang 20.1.2 (0ubuntu1~24.04.3)'
echo '# optimized: yes'
for name in 'x: find' 'x: find "a b"' 'x: other'; do
  echo "$name              0 iters         0.00 ns/op"
done
'''


class Counts(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        self.binary = self.dir / 'x_bench'
        self.binary.write_text(BENCH)
        self.binary.chmod(0o755)
        self.spec = self.dir / 'counts.json'
        self.cost = {'x: find': 1000.0, 'x: find "a b"': 40.0, 'x: other': 1e8}
        self.asked = []
        self.limits({'x: find': (500, 1000.0), 'x: find "a b"': (9, 40.0)})

    def limits(self, cases, compiler='Ubuntu Clang 20.1.2'):
        self.spec.write_text(json.dumps({'compiler': compiler, 'cases': {
            n: {'iterations': i, 'instructions': c} for n, (i, c) in cases.items()}}))

    def written(self):
        spec = json.loads(self.spec.read_text())
        return spec['compiler'], {n: (c['iterations'], c['instructions'])
                                  for n, c in spec['cases'].items()}

    def run_it(self, command, *names, valgrind=True, binary=None):
        """(the exit status, what it prints)."""
        def cost(binary, name, iterations, _dir, top):
            self.assertEqual((binary, top), (str(self.binary), 0))
            self.asked.append((name, iterations))
            return self.cost[name], {}
        out = io.StringIO()
        with mock.patch.object(counts.insn, 'cost', cost), contextlib.redirect_stdout(out), \
                mock.patch.object(counts.shutil, 'which', lambda _: valgrind or None):
            status = counts.main([command, str(self.spec), binary or str(self.binary), *names])
        return status, out.getvalue()

    def test_counts_as_they_were_pass_and_a_case_without_a_limit_is_named(self):
        status, out = self.run_it('check')
        self.assertEqual(status, 0, out)
        self.assertIn('counts: 2 of 2 within 5 %; without a limit: x: other\n', out)
        self.assertEqual(self.asked, [('x: find', 500), ('x: find "a b"', 9)])

    def test_up_to_five_percent_either_way_passes(self):
        for cost, status in ((1050.0, 0), (950.0, 0), (1050.1, 1), (949.9, 1)):
            self.cost['x: find'] = cost
            self.assertEqual(self.run_it('check')[0], status, cost)

    def test_more_instructions_fail_with_the_command_that_shows_where(self):
        self.cost['x: find "a b"'] = 42.2
        status, out = self.run_it('check')
        self.assertEqual(status, 1)
        self.assertIn('[MORE] x: find "a b": 42.2 instructions an operation, +5.5 % of the 40.0 '
                      'in counts.json', out)
        self.assertIn('[ok] x: find: 1000.0', out)
        self.assertIn('counts: 1 of 2 within', out)
        self.assertIn('''--exact 'x: find "a b"' --iterations 9 --by-function 10 --base-rev''', out)
        self.assertIn('counts.py write %s %s' % (self.spec, self.binary), out)
        self.assertNotIn('counted with', out)

    def test_far_fewer_fail_too_and_ask_for_the_lower_count(self):
        self.cost['x: find'] = 940.0
        status, out = self.run_it('check')
        self.assertEqual(status, 1)
        self.assertIn('[FEWER] x: find: 940.0 instructions an operation, -6.0 %', out)

    def test_a_failure_with_another_compiler_says_so(self):
        self.limits({'x: find': (500, 900.0)}, 'Clang 21.0.0')
        status, out = self.run_it('check')
        self.assertEqual(status, 1)
        self.assertIn('counted with Clang 21.0.0, and this program is of Ubuntu Clang 20.1.2', out)

    def test_a_case_that_the_program_no_longer_has_fails(self):
        self.limits({'x: gone': (5, 1.0), 'x: find': (500, 1000.0)})
        status, out = self.run_it('check')
        self.assertEqual(status, 1)
        self.assertIn('[GONE] x: gone', out)
        self.assertIn('[ok] x: find', out)
        self.assertNotIn('--exact', out)  # there is nothing to look into

    def test_without_valgrind_it_is_a_skip(self):
        status, out = self.run_it('check', valgrind=False)
        self.assertEqual((status, self.asked), (77, []))
        self.assertIn('nothing was counted', out)

    def test_what_cannot_be_compared_is_no_pass(self):
        self.assertEqual(self.run_it('check', binary='/no/such/bench')[0], 2)
        for text in ('', '{}', '{"compiler": "c", "cases": {}}',
                     '{"cases": {"x: find": {"iterations": 5, "instructions": 1}}}',
                     '{"compiler": "c", "cases": {"x: find": {"iterations": 5}}}',
                     '{"compiler": "c", "cases": {"x: find": '
                     '{"iterations": 0, "instructions": 1}}}',
                     '{"compiler": "c", "cases": {"x: find": '
                     '{"iterations": 5, "instructions": 0}}}'):
            self.spec.write_text(text)
            self.assertEqual(self.run_it('check')[0], 2, text)
        self.spec.unlink()
        self.assertEqual(self.run_it('check')[0], 2)

    def test_write_counts_the_cases_again_and_says_what_changed(self):
        self.cost['x: find'] = 1200.0
        status, out = self.run_it('write')
        self.assertEqual(status, 0)
        self.assertEqual(out, 'x: find: 1200.0, was 1000.0 (+20.0 %)\n')
        self.assertEqual(self.written(), ('Ubuntu Clang 20.1.2', {
            'x: find': (500, 1200.0), 'x: find "a b"': (9, 40.0)}))
        self.assertEqual(self.run_it('check')[0], 0)

    def test_write_of_one_name_leaves_the_others(self):
        self.cost.update({'x: find': 1200.0, 'x: find "a b"': 80.0})
        self.run_it('write', 'x: find "a b"')
        self.assertEqual(self.written()[1], {'x: find': (500, 1000.0), 'x: find "a b"': (9, 80.0)})

    def test_write_drops_a_case_that_is_gone(self):
        self.limits({'x: gone': (5, 1.0), 'x: find': (500, 1000.0)})
        self.assertEqual(self.run_it('write'), (0, 'x: gone: gone\n'))
        self.assertEqual(self.written()[1], {'x: find': (500, 1000.0)})

    def test_a_new_case_gets_iterations_for_its_cost_and_a_file(self):
        self.spec.unlink()
        self.cost['x: find "a b"'] = 25000.0
        status, out = self.run_it('write', 'x: find', 'x: find "a b"', 'x: other')
        self.assertEqual(status, 0, out)
        self.assertIn('x: find: 1000.0, new, over 5000 iterations\n', out)
        self.assertEqual(self.written()[1], {
            'x: find': (5000, 1000.0), 'x: find "a b"': (200, 25000.0), 'x: other': (2, 1e8)})
        self.assertEqual([counts.iterations_for(n) for n in (0.0, 40.0)], [10000, 10000])

    def test_write_refuses_a_name_that_the_program_lacks_and_an_empty_request(self):
        before = self.spec.read_text()
        status, out = self.run_it('write', 'x: fin')
        self.assertEqual((status, self.spec.read_text()), (2, before))
        self.assertIn("has no benchmark 'x: fin'; it has: x: find; ", out)
        self.spec.unlink()
        status, out = self.run_it('write')
        self.assertEqual((status, self.spec.exists()), (2, False))
        self.assertIn('name the benchmarks', out)


if __name__ == '__main__':
    unittest.main()
