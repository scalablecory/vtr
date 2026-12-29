#!/usr/bin/env python3
"""../../warming.py: when a server has warmed up, on the courses that real ones had. No server runs.

Usage: warming_test.py
"""
import os
import random
import statistics
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '../..'))
import warming  # noqa: E402

# ASP.NET Core 10.0.16 on one processor of a Ryzen 9 5950X, `browse` by HTTP/1.1 at full load: the
# requests of each second from its start on.
SECONDS = [
    2085, 2322, 2338, 2531, 2559, 2660, 2810, 2830, 2615, 3056, 2898, 3026, 3110, 3178, 3055,
    2699, 3060, 3294, 3322, 3330, 3330, 3229, 3078, 3477, 3568, 3462, 3404, 3353, 3691, 3775,
    3651, 3611, 3869, 3802, 3928, 3733, 3992, 3856, 3656, 3724, 4492, 4040, 4450, 5143, 4674,
    5688, 5909, 5539, 5116, 5689, 6476, 7476, 6744, 6718, 6885, 8340, 8328, 7856, 8181, 8415]
# Another start of it, by the mean of 4 seconds each: at the end it no longer changes.
FOURS = [
    2278, 2681, 2939, 3172, 3184, 3221, 3548, 3677, 3766, 3854, 3811, 4154, 4591, 5932, 7210,
    7995, 8105, 8213, 8184, 8309, 8270, 8128, 8244, 8122, 8144, 8196, 8234, 8112, 8076, 8115,
    8054, 8242, 8148, 8270, 8164, 8250, 8181, 8153, 8297, 8026, 8040, 8204, 8165, 8036, 8236,
    8132, 8165, 8206, 8106, 8272, 8060, 8272, 8149, 8217, 8097, 8044, 8209, 8037, 8226, 8112]
# The same with .NET's concurrent collector switched off, by 2 seconds: the flattest climb seen,
# with 3 % in the half minute from the 20th second on.
FLATTEST = [
    2097, 2135, 2368, 2476, 2655, 2694, 2730, 2993, 2999, 3033, 3049, 3004, 3021, 3163, 3090,
    3156, 3136, 3148, 3163, 3122, 3068, 3031, 3037, 3351, 3245, 3287, 3248, 3407, 3441, 3492]


def each_second(values, of):
    return [value for value in values for _ in range(of)]


def pieces(seconds, first=0, between=1):
    """The rate of each whole piece of a course, with the time that the load tool takes between."""
    step = warming.PIECE + between
    return [statistics.mean(seconds[at:at + warming.PIECE])
            for at in range(first, len(seconds) - warming.PIECE + 1, step)]


def warmed(rates, waited=()):
    """How the warm-up goes with these pieces; it must not ask for more."""
    left = iter(enumerate(rates))

    def piece():
        i, rate = next(left)
        return rate, i in waited
    return warming.until_steady(piece)


class WarmingTest(unittest.TestCase):
    def test_it_never_ends_while_net_still_compiles(self):
        for course in (SECONDS, each_second(FLATTEST, 2)):
            for first in range(warming.PIECE):
                for between in (0, 1, 2):
                    rates = pieces(course, first, between)
                    self.assertGreater(len(rates), warming.QUIET + 1)
                    for count in range(len(rates) + 1):
                        self.assertFalse(warming.steady(rates[:count]), (first, between, count))

    def test_it_ends_when_the_last_code_was_compiled(self):
        course = each_second(FOURS, 4)
        end = statistics.mean(course[120:])
        for first in range(warming.PIECE):
            its = warmed(pieces(course, first))
            self.assertTrue(its['steady'])
            self.assertLess(abs(its['rate'] / end - 1), 0.02)
            self.assertTrue(80 <= its['seconds'] <= 104, its)

    def test_a_server_that_is_fast_at_once_takes_the_shortest_time(self):
        its = warmed([41_800, 42_900, 42_100, 42_000])
        self.assertEqual((its['seconds'], its['steady'], its['disturbed']), (32, True, False))
        self.assertEqual(warming.SHORTEST, 32)
        self.assertEqual(its['rate'], statistics.mean([42_900, 42_100, 42_000]))
        # One that becomes slower has not to be waited for either.
        self.assertEqual(warmed([100, 90, 80, 70])['seconds'], 32)

    def test_a_server_that_only_varies_ends_too(self):
        for spread, most in ((0.01, 6), (0.03, 12), (0.06, 16)):
            dice = random.Random(7)
            counts = sorted(len(warmed([dice.gauss(1000, 1000 * spread) for _ in range(
                warming.MOST)])['rates']) for _ in range(500))
            self.assertLessEqual(counts[-1], most, spread)
            self.assertLessEqual(counts[250], 6, spread)

    def test_the_gain_that_counts_is_more_than_three_in_a_hundred(self):
        self.assertTrue(warming.steady([1000, 900, 900, 1030]))
        self.assertFalse(warming.steady([1000, 900, 900, 1031]))
        self.assertFalse(warming.steady([1000, 1031, 900, 900]))
        self.assertTrue(warming.steady([1000, 1031, 900, 900, 900]))
        self.assertFalse(warming.steady([1000, 1000, 1000]))
        # The measure is the fastest piece of all before, not the last one.
        self.assertTrue(warming.steady([1000, 900, 950, 950, 950]))

    def test_one_that_climbs_for_ever_is_let_go_and_told(self):
        its = warmed([1000 * 1.02 ** i for i in range(warming.MOST)])
        self.assertEqual((its['seconds'], its['steady']), (240, False))

    def test_only_the_pieces_that_count_say_whether_the_tool_had_to_wait(self):
        for waited, disturbed in (((0,), False), ((1,), True), ((3,), True)):
            self.assertEqual(warmed([10, 10, 10, 10], waited)['disturbed'], disturbed)


if __name__ == '__main__':
    unittest.main()
