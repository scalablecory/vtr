#!/usr/bin/env python3
"""How often ../../compare.py names a difference: on pages about two equal servers, and when there
is one. The starts are made up, with fixed seeds. This is the judge of a change to its arithmetic;
what one page says is in compare_test.py.

Usage: compare_odds_test.py [PAGES]    # of each case; more of them for the README's table
"""
import math
import os
import random
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '../..'))
import compare  # noqa: E402

PAGES = 200
LINES = 17  # as many as a page of the shop's mix has beside its main line


def starts(count, order):
    """Which side each start in time is of."""
    turns = ('AB' if number % 2 == 0 or order == 'ABAB' else 'BA' for number in range(count))
    return ''.join(turns)


def page(draw, count, noise=0.02, *, gain=0.0, drift=0.0, jump=0.0, wild=0.0, together=0.0,
         wider=1, lines=LINES, order='ABBA'):
    """The judged lines of two servers with so many starts each. `noise` is what the starts of one
    server differ by. The second server has `gain` more in the first line. From the first start to
    the last the computer changes by `drift`, at one moment by `jump`, and one start by `wild`. The
    lines go up and down `together` in part, and the second server's starts differ `wider`."""
    turns = starts(count, order)
    moment, odd = draw.randrange(len(turns)), draw.randrange(len(turns))
    common = [draw.gauss(0, 1) for _ in turns]
    made = []
    for number in range(lines):
        sides = {'A': [], 'B': []}
        for i, side in enumerate(turns):
            own = together * common[i] + math.sqrt(1 - together ** 2) * draw.gauss(0, 1)
            sides[side].append(1e6 * math.exp(
                own * noise * (wider if side == 'B' else 1) + drift * i / (len(turns) - 1)
                + jump * (i > moment) + wild * (i == odd)
                + (math.log1p(gain) if side == 'B' and number == 0 else 0)))
        made.append(compare.Line(str(number), sides['A'], sides['B'], str, ('more', 'less'),
                                 compare.STEP))
    compare.judge(made, [i for side in 'AB' for i, each in enumerate(turns) if each == side])
    return made


def false(pages, count, **how):
    """On how many of 100 pages about equal servers a line is named."""
    draw = random.Random(1)
    return 100 / pages * sum(any(line.named() for line in page(draw, count, **how))
                             for _ in range(pages))


def seen(pages, count, **how):
    """In how many of 100 comparisons the first line's difference is named, and the middle one of
    the limits that the pages told."""
    draw = random.Random(2)
    first = [page(draw, count, **how)[0] for _ in range(pages)]
    limits = sorted(line.limit for line in first if line.limit is not None)
    return 100 / pages * sum(line.named() for line in first), limits[len(limits) // 2]


def seen_at_its_limit(pages, count, **how):
    """In how many of 100 comparisons a difference is named that is as large as another page about
    these servers said."""
    draw, named = random.Random(3), 0
    for _ in range(pages):
        told = page(draw, count, **how)[0].limit
        named += page(draw, count, gain=told, **how)[0].named()
    return 100 / pages * named


class Odds(unittest.TestCase):
    def setUp(self):
        # Enough for 1 in 100, and all 252 of 5 starts and 5; with 600 the odds here are the same
        # but for 6 points, and it takes nearly twice as long.
        ways, compare.MOST_WAYS = compare.MOST_WAYS, 300
        self.addCleanup(setattr, compare, 'MOST_WAYS', ways)

    def test_equal_servers_differ_on_one_page_of_100(self):
        # 200 pages: 2 are wrong on average, and more than 7 in 1 of 1,000 such tests.
        for count, how in ((5, {}), (8, {'together': 0.9}), (5, {'drift': 0.1, 'noise': 0.01}),
                           (8, {'drift': 0.1, 'noise': 0.002, 'order': 'ABAB', 'together': 0.9}),
                           (5, {'jump': 0.2, 'noise': 0.01}), (8, {'wild': -0.3, 'noise': 0.01})):
            self.assertLessEqual(false(PAGES, count, **how), 3.5, (count, how))

    def test_a_main_line_alone_is_wrong_as_rarely(self):
        often = false(2000, 5, lines=1)
        self.assertLessEqual(often, 1.8)
        self.assertGreater(often, 0.2)  # as often as it may be, not never

    def test_a_drift_and_a_difference_are_told_apart_exactly(self):
        # The more the first side's starts are the early ones, the more alike the two look.
        for places in ([0, 3, 4, 7, 8, 1, 2, 5, 6, 9], [0, 1, 2, 3, 5, 4, 6, 7, 8, 9]):
            values = [math.exp(0.1 * place + (0.3 if i >= 5 else 0))
                      for i, place in enumerate(places)]
            line = compare.Line('', values[:5], values[5:], str, ('', ''))
            compare.judge([line], places)
            self.assertAlmostEqual(math.log1p(line.change), 0.3)

    def test_a_drift_hides_no_difference(self):
        for drift in (0, 0.1):
            often, _ = seen(PAGES, 10, gain=0.05, drift=drift)
            self.assertGreater(often, 75, drift)

    def test_the_main_line_needs_fewer_starts(self):
        alone, _ = seen(PAGES, 7, gain=0.05, lines=1)
        among, _ = seen(PAGES, 7, gain=0.05)
        self.assertGreater(alone, 78)
        self.assertLess(among, 65)

    def test_a_difference_of_the_limit_would_probably_have_shown(self):
        for count, lines in ((6, LINES), (7, 1), (12, 1)):
            often = seen_at_its_limit(PAGES, count, lines=lines)
            self.assertTrue(68 <= often <= 92, (count, lines, often))

    def test_a_server_that_differs_three_times_as_much_is_told(self):
        draw = random.Random(4)
        lines = [line for _ in range(20) for line in page(draw, 10, wider=3)]
        self.assertGreater(sum(line.uneven for line in lines) / len(lines), 0.75)
        lines = [line for _ in range(20) for line in page(draw, 10)]
        self.assertLess(sum(line.uneven for line in lines) / len(lines), 0.12)


def table(pages):
    """The README's: how often a true 5 % shows, by the noise and the number of starts."""
    for lines in (LINES, 1):
        for noise in (0.01, 0.015, 0.02, 0.025, 0.03):
            for count in range(5, 24):
                often, limit = seen(pages, count, noise=noise, gain=0.05, drift=0.05, lines=lines)
                print('%d lines, noise %.1f %%, %d starts: %.0f of 100, limit %.1f %%' % (
                    lines, 100 * noise, count, often, 100 * limit), flush=True)
                if often >= 80:
                    break


if __name__ == '__main__':
    if len(sys.argv) == 2 and sys.argv[1].isdecimal():
        compare.MOST_WAYS = 1000
        table(int(sys.argv[1]))
    else:
        unittest.main()
