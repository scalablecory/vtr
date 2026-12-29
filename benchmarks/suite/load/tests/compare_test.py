#!/usr/bin/env python3
"""../../compare.py on results that are made up here: what counts as a difference, and what it says
when the two are not to be compared.

Usage: compare_test.py
"""
import contextlib
import copy
import io
import json
import os
import random
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '../..'))
import compare  # noqa: E402

ORIGIN = {'sources': '', 'commit': 'a' * 40, 'changed': False, 'compilers': ['GNU 14.2.0 -O2']}
ASKED = {'address': 'http://127.0.0.1:8080/', 'protocol': 'HTTP/1.1', 'tls': False,
         'scenario': 'browse', 'count': 0, 'cold_from': 1, 'connections': 64, 'addresses': 1,
         'at_once': 1, 'rate': 0.0, 'server_cpu': None, 'seconds': 10, 'warm_up_seconds': 15,
         'headers': []}


def times(ns, count=1000):
    return {'up_to_ns': [ns], 'counts': [count], 'most_ns': ns, 'unfinished_from_ns': None}


def run(rate, ns):
    calls = [{'name': name, 'done_in_time': rate * 5, 'not_right': 0, 'latency': times(ns)}
             for name in ('GET /me', 'POST /orders')]
    return {'asked': rate * 10, 'right': rate * 10, 'done_in_time': rate * 10, 'due_in_time': 0,
            'ended_in_time': rate * 10, 'went_wrong': 0, 'unanswered': 0, 'new_connections': 0,
            'server_share': 0.5, 'server_busiest_thread': 0.6, 'latency': times(ns),
            'tool_late': times(1000), 'calls': calls}


def result(rates, ns=1_000_000, **asked):
    return {'format': compare.FORMAT, 'began': '2027-01-05T10:20:30Z',
            'on': {'processor': 'one', 'processors': 32, 'system': 'Linux 6', 'load_before': 0.3,
                   'for_the_tool': 8},
            'tool': {'name': 'load', 'made_from': ORIGIN, 'processors': 8, 'threads': 2},
            'server': {'name': 'shop', 'made_from': ORIGIN, 'processors': 8, 'threads': 9},
            'loads': [{'asked': {**ASKED, **asked}, 'missing': '', 'doubts': [], 'report': '',
                       'runs': [run(rate, ns) for rate in rates]}]}


class Compare(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = folder.name

    def file(self, name, content):
        path = os.path.join(self.folder, name)
        with open(path, 'w', encoding='utf-8') as f:
            f.write(content if isinstance(content, str) else json.dumps(content))
        return path

    def said(self, *words):
        """What it prints, with its lines apart, for files or results."""
        names = [each if isinstance(each, str) else self.file('%d.json' % i, each)
                 for i, each in enumerate(words)]
        return list(compare.page(names))

    def line(self, lines, begin):
        found = [each for each in lines if each.startswith(begin)]
        self.assertEqual(len(found), 1, '%s in\n%s' % (begin, '\n'.join(lines)))
        return found[0]

    def refused(self, *words):
        with self.assertRaises(compare.Unreadable) as caught:
            self.said(*words)
        return str(caught.exception)

    def test_ranges_that_meet_show_no_difference(self):
        lines = self.said(result([100, 110, 120, 130, 140]), result([140, 150, 160, 170, 180]))
        self.assertTrue(self.line(lines, 'requests a second').endswith('no difference shown'))

    def test_ranges_apart_show_how_much_by_their_medians(self):
        slow, fast = result([100, 101, 102, 103, 140]), result([141, 150, 153, 170, 180])
        line = self.line(self.said(slow, fast), 'requests a second')
        self.assertRegex(line, r' 102  100 to 140 +153  141 to 180 +50 % more$')
        self.assertTrue(self.line(self.said(fast, slow), 'requests a second').endswith(
            '33 % fewer'))

    def test_few_runs_say_how_often_chance_does_the_same(self):
        lines = self.said(result([100, 101, 102]), result([200, 201, 202], ns=2_000_000))
        self.assertTrue(self.line(lines, 'requests a second').endswith(
            '99 % more, or chance: 1 in 10'))
        self.assertTrue(self.line(lines, 'P50').endswith('100 % longer, or chance: 1 in 10'))
        # requests, CPU, three times, and two for each of two calls
        self.line(lines, 'Of 9 lines, 0.9 would show a difference by chance alone.')
        lines = self.said(result([100] * 5), result([200] * 5))
        self.assertEqual([each for each in lines if 'by chance' in each],
                         ['Of 9 lines, 0.1 would show a difference by chance alone.'])

    def test_the_chance_is_what_a_draw_shows(self):
        draw, apart = random.Random(5), 0
        for _ in range(20000):
            both = [draw.random() for _ in range(7)]
            apart += compare.verdict(both[:3], both[3:], 'm', 'l') != compare.SAME
        self.assertAlmostEqual(apart / 20000, compare.by_chance(3, 4), delta=0.007)

    def test_one_run_shows_nothing(self):
        self.assertTrue(self.line(self.said(result([100]), result([900])), 'requests a').endswith(
            'one run alone shows no difference'))

    def test_a_step_of_the_histogram_is_no_difference(self):
        one, next_step, second_next = 528_383, 532_479, 536_575  # 4,096 ns each
        lines = self.said(result([100] * 5, ns=one), result([100] * 5, ns=next_step))
        self.assertTrue(self.line(lines, 'P50').endswith(compare.SAME))
        lines = self.said(result([100] * 5, ns=one), result([100] * 5, ns=second_next))
        self.assertTrue(self.line(lines, 'P50').endswith('1.6 % longer'))

    def test_files_of_one_side_are_one(self):
        a, b, c, d = (result(rates) for rates in ([100, 101, 102], [90, 91, 150], [140], [160]))
        lines = self.said(a, b, 'vs', c, d)
        self.assertIn(': 6 and 2 runs', '\n'.join(lines))
        self.assertRegex(self.line(lines, 'requests a second'), r'100  90 to 150 .*140 to 160')
        self.assertIn('one file is named twice', self.refused(
            self.file('x', a), self.file('x', a), 'vs', c))
        other = result([100], connections=65)
        self.assertIn('the files of one side do not have the same load. connections: 64, and 65',
                      self.refused(a, other, 'vs', c))

    def test_another_load_is_said_in_capitals(self):
        lines = self.said(result([100] * 5), result([100] * 5, connections=128, headers=['Cookie'],
                                                    rate=50.0))
        self.assertIn('THESE ARE NOT THE SAME LOAD. connections: 64, and 128. rate: 0, and 50. '
                      'headers: none, and Cookie', lines)
        # A rate that was found for a share is another one for each server.
        lines = self.said(result([100] * 5, server_cpu=50, rate=40.0),
                          result([100] * 5, server_cpu=50, rate=50.0))
        self.assertNotIn('THESE', '\n'.join(lines))

    def test_what_else_changed_is_named(self):
        other = copy.deepcopy(result([100] * 5))
        self.assertNotIn('Beside the server', '\n'.join(self.said(result([100] * 5), other)))
        other['on']['processor'] = 'another'
        other['tool']['made_from']['commit'] = 'b' * 40
        other['tool']['threads'] = 3
        lines = self.said(result([100] * 5), other)
        self.assertIn('Beside the server these differ, and may be why: processor, threads of the '
                      'tool, sources of the tool.', lines)
        other = copy.deepcopy(result([100] * 5))
        other['server']['made_from'] = {'sources': '', 'commit': '', 'compilers': []}
        self.assertIn('  server: shop on 8 processors with 9 threads, from sources that nobody '
                      'noted', self.said(result([100] * 5), other))

    def test_doubts_and_wrong_answers_of_each_side_are_told(self):
        bad = result([100] * 5)
        bad['loads'][0]['doubts'] = ['the tool was busy', 'rate not held']
        bad['loads'][0]['runs'][1]['went_wrong'] = 7
        lines = self.said(result([100] * 5), bad)
        self.assertIn('The tool doubts the numbers after: the tool was busy, rate not held', lines)
        self.assertIn('7 requests went wrong after, of 5,000', lines)
        self.assertNotIn('The tool doubts the numbers before', '\n'.join(lines))

    def test_a_load_without_runs_says_why(self):
        none = result([])
        none['loads'][0]['missing'] = 'full at 27 % of 4 processors'
        self.assertIn('Nothing was measured after: full at 27 % of 4 processors',
                      self.said(result([100] * 5), none))

    def test_an_unfinished_time_is_at_least_so_long(self):
        open_end = result([100] * 5)
        for each in open_end['loads'][0]['runs']:
            each['latency']['unfinished_from_ns'] = 1_000_000
        line = self.line(self.said(result([100] * 5), open_end), 'P99')
        self.assertRegex(line, r' > 1\.00 ms .*\(> : some had no answer yet\)$')

    def test_percentiles_are_counted_up_to_their_place(self):
        steps = {'up_to_ns': [10, 20, 30], 'counts': [500, 499, 1], 'most_ns': 25}
        self.assertEqual([compare.within(steps, each) for each in (1, 500, 501, 999, 1000)],
                         [(10, False), (10, False), (20, False), (20, False), (25, False)])
        self.assertIsNone(compare.within({'up_to_ns': [], 'counts': [], 'most_ns': 0}, 500))
        both = compare.joined([steps, {**times(20, 3), 'unfinished_from_ns': 20}])
        self.assertEqual(both, {'up_to_ns': [10, 20, 30], 'counts': [500, 502, 1], 'most_ns': 25,
                                'unfinished_from_ns': 20})

    def test_what_is_no_result_is_refused_by_name(self):
        good = result([100])
        self.assertIn('is no result of the load tool', self.refused(good, self.file('b', '{}')))
        self.assertIn('is no result of the load tool', self.refused(good, self.file('t', 'no')))
        self.assertIn('cannot be read: No such file', self.refused(good, self.folder + '/none'))
        self.assertIn('has the form "2"', self.refused(good, {**good, 'format': '2'}))
        self.assertIn('which two?', self.refused(good))
        self.assertIn('which two?', self.refused(good, good, good))
        two = copy.deepcopy(good)
        two['loads'] *= 2
        self.assertIn('1 loads before, and 2 after', self.refused(good, two))

    def test_the_program_ends_with_2_when_it_cannot(self):
        said, sys.argv = io.StringIO(), ['compare.py', self.folder + '/none', 'x']
        with contextlib.redirect_stderr(said):
            self.assertEqual(compare.main(), 2)
        self.assertTrue(said.getvalue().startswith('compare: '), said.getvalue())


if __name__ == '__main__':
    unittest.main()
