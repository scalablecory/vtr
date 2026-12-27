"""tools/size_tests.py: which tests of other components compare a size of a program with a change in
it. The sources are a repository of the test's own; what the CMake files say is given as the
interpreter would (test_preset_reach.py's `preset`). Mutations: gate_progress_mutations.json."""
import contextlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import gate_checks  # noqa: E402
import size_tests  # noqa: E402
from test_preset_reach import preset  # noqa: E402

LOW = 'libraries/core/low'
TREE = {
    LOW + '/CMakeLists.txt': 'vtr_library(NAME low)\n',
    LOW + '/include/vtr/low.hpp': '',
    LOW + '/tests/low.cpp': '#include <vtr/low.hpp>\n',
    'libraries/net/near/CMakeLists.txt': 'vtr_library(NAME near DEPS low)  # not far\n',
    'libraries/net/near/include/vtr/near.hpp': '#include <vtr/low.hpp>\n',
    'libraries/net/near/examples/cost.cpp': '#include <vtr/near.hpp>\n',
    'libraries/net/far/CMakeLists.txt': 'vtr_library(NAME far DEPS near)  # and so low\n',
    'libraries/net/far/tests/far.cpp': '#include <vtr/near.hpp>\n',
    'libraries/net/other/CMakeLists.txt': 'vtr_library(NAME other)\n',
    'libraries/net/other/tests/other.cpp': '',
}
# {test: (the directory of its CMake file, its source)}
TESTS = {'low_frames': (LOW, 'tests/low.cpp'),
         'near_cost_runs': ('libraries/net/near', 'examples/cost.cpp'),
         'near_guide_cost_runs': ('libraries/net/near', 'examples/cost.cpp'),
         'near_runs': ('libraries/net/near', 'examples/cost.cpp'),
         'a_frames': ('libraries/net/far', 'tests/far.cpp'),
         'far_bench_counts': ('libraries/net/far', 'tests/far.cpp'),
         'far_size_table': ('libraries/net/far', 'tests/far.cpp'),
         'far_cost_uefi': ('libraries/net/far', 'tests/far.cpp'),
         'other_frames': ('libraries/net/other', 'tests/other.cpp')}


class SizeTests(unittest.TestCase):
    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.root = os.path.realpath(there.name)
        for path, text in TREE.items():
            Path(self.root, path).parent.mkdir(parents=True, exist_ok=True)
            Path(self.root, path).write_text(text)
        subprocess.run(['git', 'init', '-q'], cwd=self.root, check=True)
        for one in (patch.object(size_tests.cmake_tests, 'interpret', side_effect=self.read),
                    patch.object(size_tests.cmake_tests, 'dirs_of',
                                 return_value={t: d for t, (d, _) in TESTS.items()}),
                    patch.object(gate_checks, 'ROOT', self.root)):
            one.start()
            self.addCleanup(one.stop)

    def read(self, name, _):
        if name == 'strange':
            raise size_tests.cmake_tests.Unsupported('x() is not known')
        return preset(self.root, {t: ['%s/%s' % where] for t, where in TESTS.items()}, {},
                      {t: ([t], []) for t in (TESTS if name == 'linux' else ())})

    def of(self, *changed, presets=('linux',), seen=None):
        return size_tests.of(changed, list(presets), self.root, seen or {})

    def test_those_that_have_the_change_in_them_by_other_headers_the_nearest_first(self):
        self.assertEqual(self.of(LOW + '/include/vtr/low.hpp'), ({'linux': (
            ['near_cost_runs', 'near_guide_cost_runs', 'a_frames', 'far_bench_counts',
             'far_size_table'], [])}, {}))
        self.assertEqual(self.of('libraries/net/near/include/vtr/near.hpp'), ({'linux': (
            ['a_frames', 'far_bench_counts', 'far_size_table'], [])}, {}))

    def test_what_runs_anyway_is_left_out(self):
        self.assertEqual(self.of(LOW + '/include/vtr/low.hpp', seen={
            'linux': {'near_cost_runs', 'a_frames'}, 'other': {'far_bench_counts'}})[0],
            {'linux': (['near_guide_cost_runs', 'far_bench_counts', 'far_size_table'], [])})

    def test_a_change_that_no_program_of_others_holds_asks_nothing(self):
        for path in (LOW + '/tests/low.cpp', LOW + '/README.md', LOW + '/CMakeLists.txt'):
            self.assertEqual(self.of(path), ({}, {}))
        size_tests.cmake_tests.interpret.assert_not_called()

    def test_most_run_and_the_others_are_named_with_their_command(self):
        with patch.object(size_tests, 'MOST', 3):
            (some, later), = self.of(LOW + '/include/vtr/low.hpp')[0].values()
        self.assertEqual((len(some), later), (3, ['far_bench_counts', 'far_size_table']))
        self.assertEqual(size_tests.left('p', some, later), (
            '[skip] sizes p: 2 of 5 tests that compare a size of a program with the change in it '
            '(3 run): tools/check.py test -p p far_bench_counts,far_size_table'))

    def test_a_preset_that_cannot_be_read_is_named_and_one_without_a_test_is_not(self):
        found, unknown = self.of(LOW + '/include/vtr/low.hpp', presets=('strange', 'bare', 'linux'))
        self.assertEqual((list(found), unknown), (['linux'], {'strange': 'x() is not known'}))

    def test_a_gate_asks_for_the_changes_of_its_own_components(self):
        dirs = {'near': 'libraries/net/near'}
        changed = {LOW + '/include/vtr/low.hpp', 'libraries/net/near/include/vtr/near.hpp'}
        with contextlib.redirect_stdout(io.StringIO()) as out:
            found = gate_checks.size_steps(['near'], dirs, changed, {'strange', 'linux'})
            for given in (None, {LOW + '/include/vtr/low.hpp'}):
                self.assertEqual(gate_checks.size_steps(['near'], dirs, given, {'linux'}), {})
        self.assertEqual(found, {'linux': (['a_frames', 'far_bench_counts', 'far_size_table'], [])})
        self.assertIn('sizes on strange have the change in them is not known', out.getvalue())


if __name__ == '__main__':
    unittest.main()
