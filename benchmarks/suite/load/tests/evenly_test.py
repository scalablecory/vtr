#!/usr/bin/env python3
"""../../evenly.py: how unevenly chance alone puts connections on cores, held against draws, and
what the page says of the cores of a machine.

Usage: evenly_test.py
"""
import collections
import itertools
import math
import os
import random
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '../..'))
import evenly  # noqa: E402


def load(share, cores, connections=128, done=10_000, seconds=1):
    return {'asked': {'server_cpu': share, 'connections': connections, 'seconds': seconds},
            'runs': [{'server_cores': cores, 'done_in_time': done}]}


class Test(unittest.TestCase):
    def test_the_range_by_chance_is_that_of_all_ways_to_put_a_few_on_cores(self):
        """Counted one by one: each connection on each core."""
        for connections, cores in ((1, 2), (5, 2), (7, 3), (5, 5), (3, 7), (9, 3)):
            fullest = sorted(max(collections.Counter(each).values())
                             for each in itertools.product(range(cores), repeat=connections))
            wanted = [fullest[math.ceil(part * len(fullest)) - 1] * cores / connections
                      for part in (0.05, 0.95)]
            for told, right in zip(evenly.by_chance(connections, cores), wanted, strict=True):
                self.assertAlmostEqual(told, right, msg=(connections, cores))

    def test_the_range_by_chance_holds_for_as_many_as_a_machine_gets(self):
        luck = random.Random(7)
        for connections, cores in ((128, 4), (128, 8), (512, 8)):
            low, high = evenly.by_chance(connections, cores)
            drawn = [max(collections.Counter(luck.choices(range(cores), k=connections)).values()) *
                     cores / connections for _ in range(2000)]
            # 5 % of 2,000 are 100, and 4 standard deviations 39. A count has steps, so that fewer
            # can be outside, but never so few with the next number inside.
            step = cores / connections
            for outside, one_less in (
                    (sum(each < low for each in drawn), sum(each <= low for each in drawn)),
                    (sum(each > high for each in drawn), sum(each > high - 1.5 * step
                                                             for each in drawn))):
                self.assertLess(outside, 140, (connections, cores))
                self.assertGreater(one_less, 60, (connections, cores))

    def test_more_connections_make_it_narrower(self):
        self.assertEqual(['%.2f to %.2f' % evenly.by_chance(many, 8) for many in (128, 1024)],
                         ['1.19 to 1.62', '1.06 to 1.21'])

    def test_a_share_has_the_busiest_core_and_the_time_for_a_request(self):
        # 0.2 + 0.3 + 0.2 + 0.1 s for 10,000 requests, and 1.2 times that over four times as long.
        self.assertEqual(evenly.share_line(load(25, [0.2, 0.3, 0.2, 0.1])),
                         '25 %: 1.50 (core 1), 80.0 us')
        self.assertEqual(evenly.share_line(load(50, [0.1, 0.5], done=20_000, seconds=4)),
                         '50 %: 1.67 (core 1), 120.0 us')

    def test_a_share_has_how_many_connections_the_busiest_core_had(self):
        its = load(25, [0.2, 0.3, 0.2, 0.1])
        its['runs'][0]['server_did'] = {
            'cores': [{'connections': each} for each in (30, 41, 32, 25)]}
        self.assertEqual(evenly.share_line(its),
                         '25 %: 1.50 (core 1, with 41 connections), 80.0 us')

    def test_who_says_nothing_of_several_cores_has_no_line(self):
        for cores in (None, [], [0.5], [0.0, 0.0]):
            self.assertEqual(evenly.lines_of([load(25, cores)], 'h3'), [])
        self.assertEqual(evenly.lines_of([load(25, [0.1, 0.2], done=0)], 'h3'), [])
        self.assertEqual(evenly.lines_of([{'asked': {}, 'runs': []}], 'h3'), [])

    def test_chance_is_told_of_the_way_with_drawn_ports_and_for_its_connections(self):
        loads = [load(25, [0.3, 0.1]), load(50, [0.5, 0.5]), load(75, [0.7, 0.8], 512)]
        lines = ['with 128 connections: 25 %: 1.50 (core 0), 40.0 us; 50 %: 1.00 (core 0), '
                 '100.0 us', 'with 512 connections: 75 %: 1.07 (core 1), 150.0 us']
        self.assertEqual(evenly.lines_of(loads, 'https'), lines)
        self.assertEqual(evenly.lines_of(loads, 'h3'), [
            line + '. By chance %.2f to %.2f' % evenly.by_chance(connections, 2)
            for line, connections in zip(lines, (128, 512), strict=True)])


if __name__ == '__main__':
    unittest.main()
