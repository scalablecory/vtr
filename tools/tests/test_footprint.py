"""tools/footprint/footprint.py: the `--max-size REGEX=BYTES` limit of `check` (the
per-core C++ runtime state gate), `--no-larger REGEX REFERENCE` (vtr::raise against a copy
of its body: core_raise_footprint) and `--alias NAME=TARGET` (an image without an interrupt
hook keeps the HAL's route an alias). Mutations: tools/tests/footprint_mutations.json."""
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


RAISE = [('void vtr::raise<vtr::state_conflict>(vtr::errc)', 86),
         ('void vtr::raise<vtr::io_failure>(vtr::errc)', 86),
         ('void bare_raise<vtr::state_conflict>(vtr::errc)', 86),
         ('void bare_raise<vtr::io_failure>(vtr::errc)', 86)]


class NoLarger(unittest.TestCase):
    def test_the_same_size_as_the_reference_passes(self):
        self.assertEqual(footprint.larger_violations(RAISE, [(r' vtr::raise<', r' bare_raise<')]),
                         [])

    def test_grown_past_the_reference_fails(self):
        grown = [(n, s + 1) if 'vtr::raise<vtr::io' in n else (n, s) for n, s in RAISE]
        found = footprint.larger_violations(grown, [(r' vtr::raise<', r' bare_raise<')])
        self.assertEqual(len(found), 1)
        self.assertIn('take 173 bytes, more than the 172', found[0])

    def test_a_name_listed_twice_counts_once(self):
        # GCC's two manglings of one constrained template function, demangled alike.
        twice = RAISE + [('void bare_raise<vtr::state_conflict>(vtr::errc)', 86)]
        grown = [(n, s + 1) if 'vtr::raise<vtr::state' in n else (n, s) for n, s in twice]
        self.assertEqual(len(footprint.larger_violations(grown, [(r' vtr::raise<', r' bare_raise<')])),
                         1)

    def test_either_side_matching_nothing_is_vacuous(self):
        for pair in [(r'nothing', r' bare_raise<'), (r' vtr::raise<', r'nothing')]:
            found = footprint.larger_violations(RAISE, [pair])
            self.assertEqual(len(found), 1)
            self.assertIn('vacuous', found[0])


NM_ADDRESSES = """0000000000011fd4 T vtr_a64_exception
0000000000011fd4 W vtr_a64_route
0000000000012000 T vtr_isr_dispatch
0000000000012100 T vtr_isr_route
                 U vtr_undefined
"""


class Alias(unittest.TestCase):
    def test_nm_lines_with_an_address(self):
        found = footprint.parse_addresses(NM_ADDRESSES)
        self.assertEqual(found['vtr_a64_route'], 0x11fd4)
        self.assertEqual(found['vtr_isr_route'], 0x12100)
        self.assertNotIn('vtr_undefined', found)

    def test_an_alias_at_its_target(self):
        found = footprint.parse_addresses(NM_ADDRESSES)
        self.assertEqual(footprint.alias_violations(found, ['vtr_a64_route=vtr_a64_exception']),
                         [])

    def test_a_replaced_alias_fails(self):
        found = footprint.parse_addresses(NM_ADDRESSES)
        out = footprint.alias_violations(found, ['vtr_isr_route=vtr_isr_dispatch'])
        self.assertEqual(len(out), 1)
        self.assertIn('not an alias of vtr_isr_dispatch', out[0])

    def test_a_missing_symbol_is_vacuous(self):
        found = footprint.parse_addresses(NM_ADDRESSES)
        for alias in ('vtr_nothing=vtr_a64_exception', 'vtr_a64_route=vtr_nothing'):
            out = footprint.alias_violations(found, [alias])
            self.assertEqual(len(out), 1)
            self.assertIn('vacuous', out[0])


if __name__ == '__main__':
    unittest.main()
