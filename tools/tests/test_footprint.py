"""tools/footprint/footprint.py: the `--max-size REGEX=BYTES` limit of `check` (the
per-core C++ runtime state gate). Mutations: tools/tests/footprint_mutations.json."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'footprint'))
import footprint

NM = """80418060 00000290 b vtr::cxxabi::(anonymous namespace)::states
80000010 00000010 T vtr::cxxabi::this_core_state()
80000020 t local_no_size
00000000 00000004 B vtr::exec::states_seen
"""


class MaxSize(unittest.TestCase):
    def test_nm_lines_with_a_size(self):
        self.assertEqual(footprint.parse_sized(NM), [
            ('vtr::cxxabi::(anonymous namespace)::states', 0x290),
            ('vtr::cxxabi::this_core_state()', 0x10),
            ('vtr::exec::states_seen', 4)])

    def test_within_and_over_the_limit(self):
        syms = footprint.parse_sized(NM)
        self.assertEqual(footprint.size_violations(syms, [r'vtr::cxxabi::.*::states$=656']), [])
        found = footprint.size_violations(syms, [r'vtr::cxxabi::.*::states$=655'])
        self.assertEqual(len(found), 1)
        self.assertIn('656 bytes, over the 655-byte limit', found[0])

    def test_the_matches_are_summed(self):
        syms = footprint.parse_sized(NM)
        self.assertEqual(footprint.size_violations(syms, [r'states=660']), [])
        self.assertEqual(len(footprint.size_violations(syms, [r'states=659'])), 1)

    def test_a_limit_nothing_matches_is_vacuous(self):
        found = footprint.size_violations(footprint.parse_sized(NM), [r'vtr::nothing=1'])
        self.assertEqual(len(found), 1)
        self.assertIn('vacuous', found[0])

    def test_a_regex_holding_equals(self):
        syms = [('a=b', 8)]
        self.assertEqual(footprint.size_violations(syms, ['a=b=8']), [])
        self.assertEqual(len(footprint.size_violations(syms, ['a=b=7'])), 1)


if __name__ == '__main__':
    unittest.main()
