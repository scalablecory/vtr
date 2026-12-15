"""tools/mutate/estimate.py: the oracle kinds and the rough cost `--list` and `--estimate`
print, read from a fixture tree's ctest cost file."""
import importlib
import importlib.util
from pathlib import Path
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1]


def load(name):
    """tools/mutate/NAME, imported by path under the package name vtr_mutate (a plain
    `mutate` could be another tool's module in one discover run)."""
    if 'vtr_mutate' not in sys.modules:
        s = importlib.util.spec_from_file_location(
            'vtr_mutate', TOOLS / 'mutate' / '__init__.py',
            submodule_search_locations=[str(TOOLS / 'mutate')])
        pkg = importlib.util.module_from_spec(s)
        sys.modules['vtr_mutate'] = pkg
        s.loader.exec_module(pkg)
    return importlib.import_module('vtr_mutate.' + name)


estimate = load('estimate')


def tests(preset):
    # host_test is a harness binary, lab_test a script; a preset it cannot read is None.
    if preset == 'linux-asan':
        return None
    return {'host_test': ['a.cpp'], 'lab_test': None}


class Kind(unittest.TestCase):
    def test_kinds(self):
        self.assertEqual(estimate.kind({'cmd': 'true'}, 'linux-gcc', tests), 'cmd')
        self.assertEqual(estimate.kind({'test': 'host_test'}, 'linux-gcc', tests), 'host')
        self.assertEqual(estimate.kind({'test': 'lab_test'}, 'linux-gcc', tests), 'image')
        self.assertEqual(estimate.kind({'test': 'host_test,lab_test'}, 'linux-gcc', tests),
                         'image')
        self.assertEqual(estimate.kind({'test': 'host_test', 'preset': 'kvm-x86_64'},
                                       'linux-gcc', tests), 'image')
        self.assertEqual(estimate.kind({'test': 'host_test'}, 'qemu-aarch64', tests), 'image')
        # An unknown name, or a preset it cannot read: a host test.
        self.assertEqual(estimate.kind({'test': 'gone'}, 'linux-gcc', tests), 'host')
        self.assertEqual(estimate.kind({'test': 'lab_test'}, 'linux-asan', tests), 'host')


class Cost(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        d = Path(self.dir.name, 'build', 'linux-gcc', 'Testing', 'Temporary')
        d.mkdir(parents=True)
        (d / 'CTestCostData.txt').write_text('host_test 4 2.5\nlab_test 1 40\nbad x y\n'
                                             '---\nfailed_test\n')

    def tearDown(self):
        self.dir.cleanup()

    def test_ctest_costs_read_the_averages_and_not_the_failed_list(self):
        self.assertEqual(estimate.ctest_costs(self.dir.name, 'linux-gcc'),
                         {'host_test': 2.5, 'lab_test': 40.0})
        self.assertEqual(estimate.ctest_costs(self.dir.name, 'linux-clang'), {})

    def test_summary_counts_kinds_and_adds_each_oracle_s_baseline(self):
        host = {'test': 'host_test'}
        groups = [('a.json', [(0, host), (1, dict(host, why='same oracle')),
                              (2, {'cmd': 'true'})]),
                  ('b.json', [(0, {'test': 'lab_test'})])]
        lines = estimate.summary(groups, 'linux-gcc', tests, self.dir.name)
        # a: two host mutants at 30 + 2.5, a cmd at 10, baselines 32.5 + 10: 117.5 s.
        self.assertEqual(lines[0], 'mutate: a.json: 3 entries (cmd 1, host 2), 2 oracle(s), '
                                   '~118 s')
        # b: an image build of 120 s and the measured 40 s run, and its baseline: 320 s.
        self.assertEqual(lines[1], 'mutate: b.json: 1 entry (image 1), 1 oracle(s), ~5 min')
        self.assertEqual(lines[2], 'mutate: estimate: 2 spec(s), 4 entries, ~7 min (rough: '
                                   'tools/mutate/estimate.py)')
        self.assertEqual(len(estimate.summary(groups[:1], 'linux-gcc', tests,
                                              self.dir.name)), 1)

    def test_an_untimed_test_takes_the_kind_s_default(self):
        k, secs = estimate.entry_cost({'test': 'host_test,other'}, 'linux-gcc', tests,
                                      lambda p: {'host_test': 2.0})
        self.assertEqual((k, secs), ('host', estimate.COST['build host'] + 2.0
                                     + estimate.COST['run host']))

    def test_duration(self):
        self.assertEqual(estimate.duration(119.4), '119 s')
        self.assertEqual(estimate.duration(120), '2 min')
        self.assertEqual(estimate.duration(7199), '120 min')
        self.assertEqual(estimate.duration(9000), '2.5 h')


if __name__ == '__main__':
    unittest.main()
