"""tools/reference/exact_double.py: the exact binary64 reference, on values whose bits and
texts are known from IEEE 754's definitions (no float arithmetic in the expectations)."""
import importlib.util
import unittest
from fractions import Fraction
from pathlib import Path

_PATH = Path(__file__).resolve().parents[1] / 'reference' / 'exact_double.py'
_SPEC = importlib.util.spec_from_file_location('exact_double', _PATH)
exact = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(exact)

TINY = Fraction(2) ** -1074  # the least subnormal


class NearestBits(unittest.TestCase):
    def test_exact_values_keep_their_bits(self):
        self.assertEqual(exact.nearest_bits(Fraction(1)), 0x3FF0000000000000)
        self.assertEqual(exact.nearest_bits(Fraction(-1)), 0xBFF0000000000000)
        self.assertEqual(exact.nearest_bits(Fraction(0)), 0)
        self.assertEqual(exact.nearest_bits(TINY), 1)
        self.assertEqual(exact.nearest_bits(Fraction(2) ** -1022), 0x0010000000000000)
        self.assertEqual(exact.nearest_bits(Fraction(2) ** -1022 - TINY), 0x000FFFFFFFFFFFFF)
        self.assertEqual(exact.nearest_bits(exact.MAX_FINITE), exact.LARGEST_BITS)

    def test_a_decimal_fraction_rounds_to_nearest(self):
        self.assertEqual(exact.nearest_bits(Fraction(1, 10)), 0x3FB999999999999A)
        self.assertEqual(exact.nearest_bits(Fraction(1, 3)), 0x3FD5555555555555)

    def test_a_tie_rounds_to_the_even_significand(self):
        self.assertEqual(exact.nearest_bits(Fraction(2**53 + 1)), 0x4340000000000000)
        self.assertEqual(exact.nearest_bits(Fraction(2**53 + 3)), 0x4340000000000002)
        self.assertEqual(exact.nearest_bits(TINY / 2), 0)
        self.assertEqual(exact.nearest_bits(TINY * 3 / 2), 2)

    def test_just_off_a_tie_rounds_to_the_nearer(self):
        self.assertEqual(exact.nearest_bits(TINY / 2 + TINY / 2**60), 1)
        self.assertEqual(exact.nearest_bits(Fraction(2**53 + 1) + Fraction(1, 2**40)),
                         0x4340000000000001)

    def test_rounding_up_carries_into_the_exponent(self):
        self.assertEqual(exact.nearest_bits(Fraction(2**54 - 1)), 0x4350000000000000)
        self.assertEqual(exact.nearest_bits(Fraction(2) ** -1022 - TINY / 2), 0x0010000000000000)

    def test_past_the_largest_double_is_none(self):
        half_spacing = Fraction(2) ** 970
        self.assertIsNone(exact.nearest_bits(exact.MAX_FINITE + half_spacing))
        self.assertEqual(exact.nearest_bits(exact.MAX_FINITE + half_spacing - TINY),
                         exact.LARGEST_BITS)
        self.assertIsNone(exact.nearest_bits(-Fraction(2) ** 1024))


class BitsValue(unittest.TestCase):
    def test_normal_subnormal_and_signed_values(self):
        self.assertEqual(exact.bits_value(0x3FF8000000000000), Fraction(3, 2))
        self.assertEqual(exact.bits_value(0x0000000000000003), 3 * TINY)
        self.assertEqual(exact.bits_value(0x8000000000000001), -TINY)
        self.assertEqual(exact.bits_value(0x0010000000000000), Fraction(2) ** -1022)
        self.assertEqual(exact.bits_value(exact.LARGEST_BITS), exact.MAX_FINITE)

    def test_bits_value_and_nearest_bits_invert_each_other(self):
        for bits in (1, 0x000FFFFFFFFFFFFF, 0x0010000000000000, 0x3FB999999999999A,
                     0xC00921FB54442D18, exact.LARGEST_BITS):
            self.assertEqual(exact.nearest_bits(exact.bits_value(bits)), bits)


class TextValue(unittest.TestCase):
    def test_each_form_of_a_decimal_text(self):
        self.assertEqual(exact.text_value('-1.25e-2'), Fraction(-1, 80))
        self.assertEqual(exact.text_value('1.'), 1)
        self.assertEqual(exact.text_value('.5'), Fraction(1, 2))
        self.assertEqual(exact.text_value('1E3'), 1000)
        self.assertEqual(exact.text_value('00120e+1'), 1200)
        self.assertEqual(exact.text_value('7e22'), 7 * 10**22)

    def test_text_bits_keep_a_zeros_sign(self):
        self.assertEqual(exact.text_bits('-0'), exact.SIGN_BIT)
        self.assertEqual(exact.text_bits('-1e-400'), exact.SIGN_BIT)
        self.assertEqual(exact.text_bits('0.0'), 0)
        self.assertEqual(exact.text_bits('-1.5'), 0xBFF8000000000000)
        self.assertIsNone(exact.text_bits('1e309'))

    def test_leading_digits_truncate_and_place_the_point(self):
        self.assertEqual(exact.leading_digits(Fraction(1, 8), 3), ('125', -1))
        self.assertEqual(exact.leading_digits(Fraction(1234), 2), ('12', 3))
        self.assertEqual(exact.leading_digits(Fraction(2, 3), 4), ('6666', -1))
        self.assertEqual(exact.leading_digits(Fraction(1), 1), ('1', 0))
        self.assertEqual(exact.leading_digits(Fraction(10), 1), ('1', 1))

    def test_significant_digits_skip_the_zeros_at_either_end(self):
        self.assertEqual(exact.significant_digits('0.00120e5'), 2)
        self.assertEqual(exact.significant_digits('-100'), 1)
        self.assertEqual(exact.significant_digits('0'), 1)
        self.assertEqual(exact.significant_digits('1.0203'), 5)


class FixedText(unittest.TestCase):
    def test_a_tie_rounds_to_the_even_digit(self):
        self.assertEqual(exact.fixed_text(exact.nearest_bits(Fraction(1, 8)), 2), '0.12')
        self.assertEqual(exact.fixed_text(exact.nearest_bits(Fraction(3, 8)), 2), '0.38')
        self.assertEqual(exact.fixed_text(exact.nearest_bits(Fraction(5, 2)), 0), '2')
        self.assertEqual(exact.fixed_text(exact.nearest_bits(Fraction(7, 2)), 0), '4')

    def test_the_double_is_rounded_not_its_shortest_text(self):
        # 0.15 is 0.1499999999999999944...: one digit gives 0.1.
        self.assertEqual(exact.fixed_text(exact.nearest_bits(Fraction(15, 100)), 1), '0.1')

    def test_padding_and_sign(self):
        self.assertEqual(exact.fixed_text(0x3FF0000000000000, 3), '1.000')
        self.assertEqual(exact.fixed_text(exact.SIGN_BIT, 1), '-0.0')
        self.assertEqual(exact.fixed_text(0xBFF8000000000000, 0), '-2')
        self.assertEqual(exact.fixed_text(1, 3), '0.000')


if __name__ == '__main__':
    unittest.main()
