#!/usr/bin/env python3
"""../../compare.py on results that are made up here: when it names a difference, how often it does
so about two equal servers, and when it gives no verdict.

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
import readable  # noqa: E402

ORIGIN = {'sources': '', 'commit': 'a' * 40, 'changed': False, 'compilers': ['GNU 14.2.0 -O2']}
ASKED = {'address': 'http://127.0.0.1:8080/', 'protocol': 'HTTP/1.1', 'tls': False,
         'scenario': 'browse', 'count': 0, 'connections': 64, 'addresses': 1,
         'at_once': 1, 'rate': 0.0, 'server_cpu': None, 'seconds': 10, 'warm_up_seconds': 15,
         'warmed_up_in': 15, 'headers': []}
CLOSE = (100, 101, 102, 103, 104)


def times(ns, count):
    return {'up_to_ns': [ns], 'counts': [count], 'most_ns': ns, 'unfinished_from_ns': None}


def run(rate, ns):
    calls = [{'name': name, 'done_in_time': rate * 5, 'not_right': 0, 'latency': times(ns, 1000)}
             for name in ('GET /me', 'POST /orders')]
    return {'asked': rate * 10, 'right': rate * 10, 'done_in_time': rate * 10, 'due_in_time': 0,
            'ended_in_time': rate * 10, 'went_wrong': 0, 'unanswered': 0, 'new_connections': 0,
            'server_share': 0.5, 'server_busiest_thread': 0.6, 'databases_share': 0.3,
            'server_memory': 50_000_000, 'server_files': 40, 'course': [],
            'latency': times(ns, rate * 10), 'tool_late': times(1000, 1), 'calls': calls}


PIECE = {'done': 500, 'wrong': 0, 'p50_ns': 1, 'p99_ns': 2, 'server_memory': 50_000_000}


def result(rates, ns=1_000_000, **asked):
    """The file of one start, whose runs have these rates."""
    rates = [rates] if isinstance(rates, int) else rates
    program = {'name': 'load', 'made_from': ORIGIN, 'processors': 8, 'threads': 2,
               'runs_on': '0-7', 'start': '', 'arguments': []}
    return {'format': readable.FORMAT, 'began': '',
            'on': {'processor': 'one', 'processors': 32, 'system': 'Linux 6', 'load_before': 0.3,
                   'for_the_tool': 8},
            'tool': program,
            'server': {**program, 'name': 'shop (process 7)', 'runs_on': '8-15',
                       'arguments': ['./shop', '--listen', '127.0.0.1:20000']},
            'shop': {'runs_on': '16-17', 'postgres': '16.4', 'memcached': '1.6.24',
                     'contract': '1', 'data': 'd', 'bytes': 146_000_000, 'new_orders': 0,
                     'cold_used': 0, 'cold': 200_000},
            'loads': [{'asked': {**ASKED, **asked}, 'missing': '', 'failed': False,
                       'full': 'server', 'doubts': [], 'report': '',
                       'runs': [run(rate, ns) for rate in rates]}]}


def in_turns(first, second, order='ABBA'):
    """These files as they are when their servers took turns: times, starts, databases."""
    left, turn = [list(first), list(second)], 0
    for turn in range(len(first) + len(second)):
        side = left['AB'.index(order[turn % len(order)])] or left[0] or left[1]
        each = side.pop(0)
        each['began'] = '2027-01-05T%02d:%02d:30Z' % (10 + turn // 30, turn % 30 * 2)
        each['server'] = {**each['server'], 'start': str(turn)}
        each['shop'] = {**each['shop'], 'began': str(turn)}
    return first, second


def starts(rates, **more):
    return [result(rate, **more) for rate in rates]


def changed(files, how):
    for each in files:
        how(each)
    return files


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

    def names(self, first, second):
        return [*(self.file('a%d.json' % i, each) for i, each in enumerate(first)), 'vs',
                *(self.file('b%d.json' % i, each) for i, each in enumerate(second))]

    def said(self, first, second, order='ABBA', verdict=True):
        """The page of two servers that took turns, and that it has a verdict or none."""
        lines, whole = compare.page(self.names(*in_turns(first, second, order)))
        self.assertEqual(whole, verdict, '\n'.join(lines))
        self.assertEqual(whole, 'NO VERDICT' not in '\n'.join(lines))
        if not whole:
            self.assertNotIn(' comparisons', '\n'.join(lines))
        return lines

    def line(self, lines, begin):
        found = [each for each in lines if each.startswith(begin)]
        self.assertEqual(len(found), 1, '%s in\n%s' % (begin, '\n'.join(lines)))
        return found[0]

    def refused(self, *words):
        with self.assertRaises(compare.Unreadable) as caught:
            compare.page(words)
        return str(caught.exception)

    # What is a difference.

    def test_five_starts_of_each_that_lie_apart_are_a_difference(self):
        lines = self.said(starts(CLOSE), starts([200, 201, 202, 203, 204]))
        self.assertRegex(self.line(lines, 'requests a second'),
                         r' 102  100 to 104 +202  200 to 204 +98 % more; two equal servers do '
                         r'this in 1 of 126 comparisons$')
        lines = self.said(starts([200, 201, 202, 203, 204]), starts(CLOSE))
        self.assertRegex(self.line(lines, 'requests a second'),
                         r'  50 % fewer; two equal servers do this in 1 of 126 comparisons$')

    def test_starts_that_mix_show_none_and_say_what_would_have(self):
        lines = self.said(starts([98, 102, 99, 101, 100]), starts([101, 99, 103, 100, 102]))
        self.assertRegex(self.line(lines, 'requests a second'),
                         r' no difference shown; one of [4-9]\.\d % would probably have shown$')
        # Nobody knows how much its starts differ.
        self.assertTrue(self.line(lines, 'P50').endswith('  no difference shown'))

    def test_the_main_line_is_judged_by_itself(self):
        def chances(**asked):
            lines = self.said(starts([98, 102, 99, 101, 100], **asked),
                              starts([112, 108, 107, 111, 104], **asked))
            return self.line(lines, 'requests a second'), lines[-1]
        # The other lines are the same in all starts, so only being the main line can matter.
        for asked, main in (({}, ' browse.'), ({'scenario': 'db'}, ' db.'),
                            ({'scenario': 'buy'}, ''), ({'rate': 50.0}, ''),
                            ({'server_cpu': 50, 'rate': 40.0}, '')):
            line, last = chances(**asked)
            self.assertIn('% more; ', line)
            self.assertEqual('one at most in its main line' in last, bool(main), asked)
            self.assertIn(main, last)

        draw = random.Random(6)
        files = in_turns(*([result(rate, ns=draw.randrange(900_000, 1_100_000)) for rate in rates]
                           for rates in ([98, 102, 99, 101, 100], [104, 101, 105, 102, 103])))
        (load,) = compare.compared(*(
            [readable.read(self.file('%s%d.json' % (name, i), each))
             for i, each in enumerate(side)] for name, side in zip('ab', files, strict=True)))
        rate = load.lines[0]
        together = rate.chance
        compare.judge([rate], [0, 3, 4, 7, 8, 1, 2, 5, 6, 9])
        self.assertEqual(rate.chance, together)
        compare.judge(load.lines, [0, 3, 4, 7, 8, 1, 2, 5, 6, 9])
        self.assertGreater(rate.chance, together)

    def test_a_page_of_several_comparisons_asks_for_more(self):
        sides = in_turns(starts([100, 101, 102, 103, 104, 110]),
                         starts([102, 107, 108, 109, 111, 112]))
        files = [[readable.read(self.file('%s%d.json' % (name, i), each))
                  for i, each in enumerate(side)] for name, side in zip('ab', sides, strict=True)]
        for rare, named in ((compare.RARE, True), (1 / 300, False)):
            line = compare.compared(*files, rare)[0].lines[0]
            self.assertEqual(round(line.chance * 924), 4)  # between the two
            self.assertEqual(line.named(), named)

    def test_the_number_of_starts_was_chosen_before(self):
        names = self.names(*in_turns(starts(CLOSE), starts(CLOSE)))
        self.assertIn('That holds for a number of starts that was chosen before the first one',
                      compare.page(names)[0][-1])
        self.assertIn(' As many starts were planned.', compare.page(['--planned', '5', *names])[0][
            -1])
        for planned in ('4', '6'):
            self.assertIn('BUT %s starts of each were planned, and these are 5 and 5: ' % planned,
                          compare.page(['--planned', planned, *names])[0][-1])
        for words in (['--planned'], ['--planned', 'x', *names]):
            self.assertIn('--planned takes the number of starts', self.refused(*words))

    def test_a_drift_of_the_computer_is_no_difference_and_hides_none(self):
        def drifting(gain):
            files = in_turns(starts([100] * 6), starts([100] * 6), 'AB')
            for number, side in enumerate(files):
                for i, each in enumerate(side):
                    place = 2 * i + number
                    rate = round(100_000 * (1 - 0.02 * place + 0.001 * (place * 7 % 5 - 2))
                                 * (gain if number else 1))
                    each['loads'] = result(rate)['loads']
            lines, whole = compare.page(self.names(*files))
            self.assertTrue(whole)
            return self.line(lines, 'requests a second')
        self.assertIn('no difference shown; one of ', drifting(1))
        self.assertRegex(drifting(1.05), r' (4\.\d|5\.\d|5) % more; ')

    def test_starts_of_one_server_that_differ_much_more_are_told(self):
        told = 'The starts of one server differ more than twice as much as the other\'s in: ' \
               'requests a second. '
        steady, wide = [1000, 1002, 999, 1001, 1000], [2000, 2400, 1900, 2300, 2100]
        for sides in ((steady, wide), (wide, steady)):
            self.line(self.said(*map(starts, sides)), told)
        lines = self.said(starts(steady), starts([2000, 2004, 1998, 2002, 2001]))
        self.assertNotIn('twice as much', '\n'.join(lines))
        # Where no difference is named, none can be a wrong one.
        lines = self.said(starts(steady), starts([900, 1200, 850, 1100, 950]))
        self.assertNotIn('twice as much', '\n'.join(lines))

    def test_four_starts_of_each_are_too_few(self):
        lines = self.said(starts([100] * 4), starts([200] * 4), verdict=False)
        self.assertIn('NO VERDICT: 4 and 4 starts: take 5 of each, in turns.', lines)
        self.assertRegex(self.line(lines, 'requests a second'), r' 100  100 to 100 +200 ')

    def test_two_files_have_no_verdict_however_many_runs(self):
        lines = self.said([result([100] * 9)], [result([200] * 9)], verdict=False)
        self.assertIn('NO VERDICT: one start each, and ', '\n'.join(lines))

    def test_a_page_names_a_difference_of_equal_servers_in_one_of_100(self):
        """Four lines that go up and down on their own, or together."""
        draw, wrong, pages = random.Random(5), 0, 2000
        for number in range(pages):
            together = [draw.gauss(0, 0.02) for _ in range(10)]
            lines = []
            for _ in range(4):
                values = [1000 * (1 + (each if number % 2 else draw.gauss(0, 0.02))
                                  + draw.gauss(0, 0.005)) for each in together]
                lines.append(compare.Line('', values[:5], values[5:], str, ('', '')))
            compare.judge(lines, [0, 3, 4, 7, 8, 1, 2, 5, 6, 9])
            wrong += any('comparisons' in line.verdict() for line in lines)
        self.assertGreater(wrong, 4)  # 16 on average (1 in 126), and 4 times the spread is 16
        self.assertLess(wrong, 32)

    def test_the_clearest_line_does_not_hide_the_next(self):
        draw = random.Random(3)

        def line(gain, noise):
            values = [100 * (1 + draw.gauss(0, noise)) for _ in range(14)]
            return compare.Line('', values[:7], [each * gain for each in values[7:]], str, ('', ''))
        for _ in range(20):
            lines = [line(3, 0.001), line(1.2, 0.02), line(1, 0.02)]
            compare.judge(lines, [*range(0, 14, 2), *range(1, 14, 2)])
            self.assertLessEqual(lines[0].chance, lines[1].chance)
            self.assertIn('comparisons', lines[1].verdict())

    def test_many_starts_are_dealt_out_by_lot(self):
        self.assertEqual(len(compare.ways_to_deal(5, 5)), 252)
        ways = compare.ways_to_deal(12, 12)
        self.assertEqual((len(ways), ways[0]), (compare.MOST_WAYS, tuple(range(12))))

    def test_a_step_of_the_histogram_is_no_difference(self):
        one, next_step, second_next = 528_383, 532_479, 536_575  # 4,096 ns each
        lines = self.said(starts(CLOSE, ns=one), starts(CLOSE, ns=next_step))
        self.assertTrue(self.line(lines, 'P50').endswith('  no difference shown'))
        lines = self.said(starts(CLOSE, ns=one), starts(CLOSE, ns=second_next))
        self.assertIn('1.6 % longer; ', self.line(lines, 'P50'))

    def test_a_start_is_the_median_of_its_runs(self):
        lines = self.said(starts([[100, 100, 900]] * 5), starts([[100, 100, 100]] * 5))
        self.assertRegex(self.line(lines, 'requests a second'), r' 100  100 to 100 +100 ')
        self.assertIn('5 and 5 starts of 3 runs', '\n'.join(lines))

    # Times.

    def with_times(self, latency, rate=100):
        """Five starts whose one run each has these times."""
        def how(each):
            for its in each['loads'][0]['runs']:
                its.update(latency=latency, right=sum(latency['counts']), done_in_time=50)
        return changed(starts([rate] * 5), how)

    def test_an_unfinished_time_is_at_least_so_long(self):
        short, long = times(500_000, 1000), times(1_000_000, 1000)
        open_end = {**short, 'unfinished_from_ns': 500_000}
        # 1 ms against "over 500 us" can be either.
        line = self.line(self.said(self.with_times(long), self.with_times(open_end)), 'P50')
        self.assertRegex(line, r' > 500 us .* no difference shown \(> : some had no answer yet\)$')
        line = self.line(self.said(self.with_times(open_end), self.with_times(long)), 'P50')
        self.assertIn('no difference shown (>', line)
        # Over 1 ms is longer than 500 us.
        open_end = {**long, 'unfinished_from_ns': 1_000_000}
        line = self.line(self.said(self.with_times(short), self.with_times(open_end)), 'P50')
        self.assertIn(' at least 100 % longer; ', line)
        line = self.line(self.said(self.with_times(open_end), self.with_times(short)), 'P50')
        self.assertIn(' at least 50 % shorter; ', line)
        both = {**short, 'unfinished_from_ns': 500_000}
        line = self.line(self.said(self.with_times(open_end), self.with_times(both)), 'P50')
        self.assertIn('no difference shown (>', line)

    def test_an_unfinished_run_above_the_median_moves_nothing(self):
        def open_run(number):
            files = starts([[100, 100, 100]] * 5)
            for each in files:
                for i, its in enumerate(each['loads'][0]['runs']):
                    its['latency'] = times((i + 1) * 1_000_000, 1000)
                each['loads'][0]['runs'][number]['latency']['unfinished_from_ns'] = 1
            return self.line(self.said(files, starts([[100, 100, 100]] * 5)), 'P50')
        self.assertNotIn('>', open_run(2))
        self.assertIn('> 2.00 ms', open_run(1))
        self.assertIn('> 2.00 ms', open_run(0))

    def with_the_tools(self, late, latency=None, doubts=()):
        """Five starts whose load tool was so late, as times()."""
        def how(each):
            for load in each['loads']:
                load['doubts'] = list(doubts)
                for its in load['runs']:
                    its['tool_late'] = late
        return changed(self.with_times(latency or times(1_000_000, 1000)), how)

    def test_a_time_that_is_mostly_the_tools_own_is_an_upper_limit_and_no_difference(self):
        others = self.with_times(times(5_000_000, 1000))
        reason = "  no difference shown (< : mostly the load tool's own delay)"
        for late, limit in ((500_001, True), (500_000, False)):  # over half of 1 ms
            its = self.with_the_tools(times(late, 1))
            for lines in (self.said(its, others), self.said(others, its)):
                for name in ('P50', 'P90', 'P99'):
                    line = self.line(lines, name)
                    self.assertEqual(('< 1.00 ms' in line, line.endswith(reason),
                                      ' comparisons' in line), (limit, limit, not limit), line)
                self.assertEqual('< 1.00 ms' in self.line(lines, 'GET /me P99'), limit)
                self.assertEqual(lines.count(compare.LIMIT), limit)
                self.assertIn('requests a second', self.line(lines, 'requests a second'))

    def test_each_time_is_held_against_the_tools_delay_at_its_own_place(self):
        late = {'up_to_ns': [1000, 900_000], 'counts': [97, 3], 'most_ns': 900_000}
        lines = self.said(self.with_the_tools(late), self.with_times(times(5_000_000, 1000)))
        for name, limit in (('P50', False), ('P90', False), ('P99', True)):
            self.assertEqual('< 1.00 ms' in self.line(lines, name), limit)
        # One that had no answer yet can be longer, and is no upper limit.
        both = {**times(1_000_000, 1000), 'unfinished_from_ns': 1_000_000}
        lines = self.said(self.with_the_tools(late, both), starts(CLOSE))
        self.assertIn('> 1.00 ms', self.line(lines, 'P99'))
        self.assertNotIn('<', self.line(lines, 'P99'))

    def test_a_tool_that_stood_still_makes_the_p99_an_upper_limit_and_no_other_time(self):
        its = self.with_the_tools(times(1000, 1), doubts=[compare.STOOD])
        lines = self.said(its, self.with_times(times(5_000_000, 1000)))
        self.assertIn('< 1.00 ms', self.line(lines, 'P99'))
        self.assertNotIn('<', self.line(lines, 'P90'))

    def test_a_limit_of_a_run_below_the_median_moves_nothing(self):
        def limited(number):
            files = starts([[100, 100, 100]] * 5)
            for each in files:
                for i, its in enumerate(each['loads'][0]['runs']):
                    its['latency'] = times((i + 1) * 1_000_000, 1000)
                each['loads'][0]['runs'][number]['tool_late'] = times(2_900_000, 1)
            return self.line(self.said(files, starts([[100, 100, 100]] * 5)), 'P50')
        self.assertNotIn('<', limited(0))
        self.assertIn('< 2.00 ms', limited(1))
        self.assertIn('< 2.00 ms', limited(2))

    def test_a_file_of_before_is_read_by_the_rule_of_today(self):
        """Its load tool doubted nearly every run for a tenth, or did not tell its delay at all."""
        old = self.with_the_tools(times(200_000, 1), doubts=['the tool was late', 'rate not held'])
        (path, _) = self.names(*in_turns(old[:1], starts(CLOSE)[:1]))[:2]
        self.assertEqual(compare.readable.read(path)['loads'][0]['doubts'], ['rate not held'])
        for each in old:
            del each['loads'][0]['runs'][0]['tool_late']
        self.assertNotIn('<', '\n'.join(self.said(old, starts(CLOSE))))
        for each in old:
            each['loads'][0]['runs'][0]['tool_late'] = {**times(1, 1), 'counts': [1, 2]}
        self.assertIn('tool_late', self.refused(*self.names(*in_turns(old, starts(CLOSE)))))

    def test_a_percentile_needs_ten_requests_beyond_it(self):
        for count, there in ((19, ''), (20, 'P50'), (99, 'P50'), (100, 'P50 P90'),
                             (999, 'P50 P90'), (1000, 'P50 P90 P99')):
            lines = self.said(self.with_times(times(1_000_000, count)), starts(CLOSE))
            for name in ('P50', 'P90', 'P99'):
                self.assertEqual('too few requests in a run' in self.line(lines, name),
                                 name not in there.split(), (count, name))

    def test_percentiles_are_counted_up_to_their_place(self):
        steps = {'up_to_ns': [10, 20, 30], 'counts': [500, 499, 1], 'most_ns': 25}
        self.assertEqual([compare.within(steps, each) for each in (1, 500, 501, 999, 1000)],
                         [(10, False), (10, False), (20, False), (20, False), (25, False)])
        self.assertIsNone(compare.within({'up_to_ns': [], 'counts': [], 'most_ns': 0}, 500))
        both = compare.joined([steps, {**times(20, 3), 'unfinished_from_ns': 20}])
        self.assertEqual(both, {'up_to_ns': [10, 20, 30], 'counts': [500, 502, 1], 'most_ns': 25,
                                'unfinished_from_ns': 20})

    # When there is no verdict.

    def no_verdict(self, first, second, order='ABBA'):
        lines = self.said(first, second, order, verdict=False)
        return self.line(lines, 'NO VERDICT: ')

    def test_servers_that_did_not_take_turns(self):
        for order in ('AB', 'ABBA', 'BA', 'BAAB'):
            self.said(starts(CLOSE), starts(CLOSE), order)
        for order in ('AAAAABBBBB', 'AABB', 'ABBBAA'):
            self.assertIn('did not take turns: at 2027-01-05T10:', self.no_verdict(
                starts(CLOSE), starts(CLOSE), order))

    def test_a_start_that_failed_goes_with_its_partner(self):
        advice = 'When a start failed, leave out its partner too, or repeat it at once'
        first, second = in_turns(starts([100, 101, 102, 103, 104, 105]), starts([200] * 6))
        lines, whole = compare.page(self.names(first, second[:2] + second[3:]))
        self.assertFalse(whole)
        self.line(lines, 'NO VERDICT: 6 and 5 starts: take as many of each. ' + advice)
        self.assertTrue(compare.page(self.names(first[:2] + first[3:], second[:2] + second[3:]))[1])
        second[1]['began'] = '2027-01-05T20:00:30Z'  # repeated, but as the last one
        self.assertIn('did not take turns: at 2027-01-05T10:08:30Z it was the first side\'s again. '
                      'Of each two starts one is to be of each server. ' + advice + '.',
                      self.line(compare.page(self.names(first, second))[0], 'NO VERDICT'))

    def test_a_clock_that_went_back_is_named(self):
        def files(clock):
            sides = in_turns(starts(CLOSE), starts([200] * 5))
            for each in [*sides[0], *sides[1]]:
                place = int(each['server']['start'])
                each['server']['start'] = "%d, %d.50 s after the computer's" % (place, 90 * place)
                each['began'] = clock(place, each['began'])
            return compare.page(self.names(*sides))
        named = 'the clock, which went back, or the computer, which was started again: '
        lines, whole = files(lambda place, began: began)
        self.assertTrue(whole)
        self.assertNotIn(named, '\n'.join(lines))
        # An hour back for one start, for a pair, and by seconds, so that two seem to overlap.
        lines, _ = files(lambda place, began: began.replace('T10', 'T09') if place == 4 else began)
        self.assertRegex(self.line(lines, 'NO VERDICT: the servers did not'), r'\. Look at ' + named
                         + r'\S*a0.json is later than \S*a2.json, and its server was started ')
        lines, whole = files(lambda place, began: began.replace('T10', 'T09') if place in (4, 5)
                             else began)
        self.assertTrue(whole)
        self.assertIn(named, self.line(lines, '* These are not alike either'))
        lines, _ = files(lambda place, began: '2027-01-05T10:06:25Z' if place == 4 else began)
        self.assertIn('was measured. Look at ' + named, self.line(lines, 'NO VERDICT: '))

    def test_a_start_or_a_database_that_is_there_twice(self):
        for what, part, name in (('server', 'start', 'start of a server'),
                                 ('shop', 'began', 'copy of the database')):
            first, second = in_turns(starts(CLOSE), starts(CLOSE))
            second[1][what][part] = first[0][what][part]
            lines, whole = compare.page(self.names(first, second))
            self.assertFalse(whole)
            self.assertRegex(self.line(lines, 'NO VERDICT'), r'a0.json and \S*b1.json are of one '
                             + name)

    def test_starts_that_were_measured_at_the_same_time(self):
        first, second = in_turns(starts(CLOSE), starts(CLOSE))
        second[0]['began'] = '2027-01-05T10:00:39Z'  # the first run is over at :40
        lines, whole = compare.page(self.names(first, second))
        self.assertFalse(whole)
        self.assertIn('b0.json began while', self.line(lines, 'NO VERDICT'))

    def test_another_load(self):
        for name, setting, first, second in (
                ('protocol', {'protocol': 'HTTP/3'}, 'HTTP/1.1', 'HTTP/3'),
                ('TLS', {'tls': True}, 'no', 'yes'), ('rate', {'rate': 50.0}, '0', '50'),
                ('connections', {'connections': 128}, '64', '128'),
                ('requests at once', {'at_once': 4}, '1', '4'),
                ('addresses', {'addresses': 8}, '1', '8'),
                ('seconds of a run', {'seconds': 60}, '10', '60'),
                ('seconds of warm-up', {'warm_up_seconds': 0}, '15', '0'),
                ('scenario', {'scenario': 'buy'}, 'browse', 'buy'),
                ('rows', {'count': 5}, '0', '5'),
                ('headers', {'headers': ['Cookie']}, 'none', 'Cookie')):
            said = self.no_verdict(starts(CLOSE), starts([200] * 5, **setting))
            self.assertIn('these are not the same load. %s: %s, and %s.' % (name, first, second),
                          said)
        self.assertIn('runs of a start: [1], and [2]', self.no_verdict(
            starts(CLOSE), starts([[100, 100]] * 5)))
        # Without a scenario the page is the load, wherever its server is.
        page = {'scenario': '', 'address': 'http://127.0.0.1:1/a'}
        self.said(starts(CLOSE, **page), starts(CLOSE, **{**page, 'address': 'https://x:2/a'}))
        self.assertIn('page: /a, and /b', self.no_verdict(
            starts(CLOSE, **page), starts(CLOSE, **{**page, 'address': 'http://127.0.0.1:1/b'})))
        # A rate that was found for a share is another one for each server.
        self.said(starts(CLOSE, server_cpu=50, rate=40.0), starts(CLOSE, server_cpu=50, rate=50.0))

    def test_another_way_to_measure(self):
        for part, name, value, told in (
                ('on', 'processor', 'two', 'processor'),
                ('on', 'processors', 16, 'processors of the computer'),
                ('server', 'processors', 16, 'processors of the server'),
                ('tool', 'processors', 16, 'processors of the tool'),
                ('tool', 'threads', 16, 'threads of the tool'),
                ('shop', 'contract', '2', 'version of the contract'),
                ('shop', 'data', 'e', 'data of the shop'),
                ('shop', 'cold', 5, 'cold sessions of the shop')):
            other = changed(starts([200] * 5), lambda each, part=part, name=name, value=value:
                            each.update({part: {**each[part], name: value}}))
            self.assertIn('it was not measured alike: %s.' % told, self.no_verdict(
                starts(CLOSE), other))

    def test_a_run_that_failed(self):
        bad = starts([200] * 5)
        bad[3]['loads'][0]['runs'][0]['went_wrong'] = 7
        self.assertIn('7 requests went wrong after, of 10,000', self.no_verdict(starts(CLOSE), bad))
        bad = starts([200] * 5)
        bad[3]['loads'][0].update(failed=True, doubts=['the database does not have the work'])
        self.assertIn('the runs before failed: the database does not have the work',
                      self.no_verdict(bad, starts(CLOSE)))
        bad = starts([200] * 5)
        bad[0]['loads'][0].update(runs=[], missing='full at 27 % of 4 processors')
        self.assertIn('nothing was measured after: full at 27 % of 4 processors',
                      self.no_verdict(starts(CLOSE), bad))

    def test_a_run_without_an_answer_in_time_is_no_rate_of_0_and_in_no_mean(self):
        ways = {('HTTP/1.1', False): 'HTTP/1.1', ('HTTP/1.1', True): 'HTTPS',
                ('HTTP/2', False): 'h2c', ('HTTP/2', True): 'HTTP/2', ('HTTP/3', True): 'HTTP/3'}
        for (protocol, tls), name in ways.items():
            bad = starts([200] * 5)
            for each in bad:
                each['loads'][0]['asked'].update(protocol=protocol, tls=tls)
            good = changed(copy.deepcopy(bad), lambda each: None)
            bad[3]['loads'][0]['runs'][0].update(done_in_time=0, rest_seconds=2.02)
            lines = self.said(good, bad, verdict=False)
            said = ' '.join(' '.join(lines).split())
            self.assertIn('a start after has no rate: it answered nothing by %s in 10 s; its last '
                          'answers came 2.0 s after the end' % name, said)
            self.assertRegex(self.line(lines, 'requests a second'), r' 200 to 200 +- ')
        # One run of several is enough: a median would hide it.
        load = result([100, 100, 100])['loads'][0]
        self.assertEqual(compare.Side([load]).rates(), [100])
        load['runs'][1]['done_in_time'] = 0
        self.assertEqual(compare.Side([load]).rates(), [])

    def test_a_load_without_a_verdict_leaves_the_others_theirs(self):
        def two(rates):
            return changed(starts(rates), lambda each: each.update(
                loads=[each['loads'][0], copy.deepcopy(each['loads'][0])]))
        second = two([200] * 5)
        second[0]['loads'][1]['failed'] = True
        lines, whole = compare.page(self.names(*in_turns(two(CLOSE), second)))
        self.assertFalse(whole)
        self.assertEqual(sum('% more; ' in each for each in lines), 1)

    def test_numbers_that_the_databases_or_the_tool_set_are_not_the_servers(self):
        def full(who, share, number):
            files = starts([200] * 5)
            for each in files[:number]:
                (load,) = each['loads']
                load['full'] = who
                for its in load['runs']:
                    its['server_share'] = share
            return files
        for who, told in (('databases', 'the databases were full'),
                          ('tool', 'the load tool was full')):
            why = self.no_verdict(starts(CLOSE), full(who, 0.4, 3))
            self.assertIn('these numbers are not the servers\' own: after %s, and the server had '
                          '60 %% idle' % told, why)
            both = self.no_verdict(full(who, 0.7, 5), full(who, 0.4, 5))
            self.assertIn('before %s, and the server had 30 %% idle; after %s, and the server had '
                          '60 %% idle' % (told, told), both)
        # Neither in most of the starts, but one or the other.
        mixed = full('databases', 0.4, 3)
        mixed[2]['loads'][0]['full'] = 'tool'
        self.assertIn('after the databases were full in 2 of 5 starts and the load tool was full '
                      'in 1 of 5 starts, and the server had 60 % idle',
                      self.no_verdict(starts(CLOSE), mixed))
        # In two of five starts it does not set the page's middle; and nobody or something else
        # that was full is no word against the servers' numbers.
        for files in (full('databases', 0.4, 2), full('', 0.4, 5), full('elsewhere', 0.4, 5)):
            self.assertIn('% more; ', self.line(self.said(starts(CLOSE), files),
                                                'requests a second'))

    def test_what_a_server_and_its_databases_took_has_rows(self):
        other = changed(starts(CLOSE), lambda each: each['loads'][0]['runs'][0].update(
            server_memory=1_234_000_000, databases_share=0.9))
        lines = self.said(starts(CLOSE), other)
        self.assertRegex(self.line(lines, "server's memory"), r' 50\.0 MB +1\.23 GB ')
        self.assertRegex(self.line(lines, "databases' CPU"), r' 30\.0 % +90\.0 % ')
        self.assertIn('  databases: 146 MB, of version 1 of the contract, PostgreSQL 16.4 and '
                      'memcached 1.6.24 on processors 16-17', lines)
        # A tool that could not see them has no row.
        unseen = [changed(starts(CLOSE), lambda each: each['loads'][0]['runs'][0].update(
            server_memory=None, databases_share=None)) for _ in range(2)]
        text = '\n'.join(self.said(*unseen))
        self.assertNotIn("databases' CPU", text)
        self.assertNotIn("server's memory", text)

    # What may be why.

    def test_what_else_changed_stands_beside_the_verdict(self):
        def origin(**its):
            return {**ORIGIN, **its}
        for part, its, told in (
                ('on', {'system': 'Linux 7'}, 'system'),
                ('on', {'load_before': 31.0}, 'load of the computer before the runs (0.3 and 31.0 '
                                              'on average)'),
                ('server', {'made_from': origin(compilers=['GNU 14.2.0 -O0'])},
                 'compiler of the server or its flags'),
                ('server', {'made_from': origin(changed=True)}, 'files that were changed since'),
                ('server', {'arguments': ['./shop', '--threads', '2']}, 'arguments of the server'),
                ('server', {'runs_on': '16-23'}, 'which processors the server has'),
                ('tool', {'runs_on': '16-23'}, 'which processors the tool has'),
                ('tool', {'made_from': origin(commit='b' * 40)}, 'sources of the tool'),
                ('tool', {'made_from': origin(compilers=[])}, 'compiler of the tool'),
                ('shop', {'runs_on': '18-19'}, 'which processors the databases have'),
                ('shop', {'postgres': '17.1'}, 'version of PostgreSQL'),
                ('shop', {'memcached': '1.6.31'}, 'version of memcached'),
                ('shop', {'bytes': 300_000_000}, 'size of the database'),
                ('shop', {'new_orders': 1}, 'databases that had been used before')):
            other = changed(starts([200] * 5), lambda each, part=part, its=its: each.update(
                {part: {**each[part], **its}}))
            lines = self.said(starts(CLOSE), other)
            self.assertTrue(self.line(lines, 'requests a second').endswith(' comparisons *'))
            self.assertTrue(self.line(lines, '* These are not alike either, and may be why: '
                                      + told))
        lines = self.said(starts(CLOSE), starts([200] * 5))
        self.assertNotIn('not alike', '\n'.join(lines))
        # Other ports, other sources of the server, and another server with its own compiler.
        for its in ({'arguments': ['./shop', '--listen', '127.0.0.1:30000']},
                    {'made_from': origin(commit='b' * 40)},
                    {'name': 'other (process 8)', 'made_from': origin(compilers=['rustc'])}):
            other = changed(starts(CLOSE), lambda each, its=its: each['server'].update(its))
            self.assertNotIn('not alike', '\n'.join(self.said(starts(CLOSE), other)))
        other = starts(CLOSE)
        other[2]['server']['made_from'] = origin(commit='b' * 40)
        self.assertIn('sources of the server within one side', '\n'.join(self.said(starts(CLOSE),
                                                                                  other)))

    def test_the_load_before_a_start_matters_when_a_side_had_more_and_something_differs(self):
        def with_load(files, loads):
            for each, its in zip(files, loads, strict=True):
                each['on'] = {**each['on'], 'load_before': its}
            return files
        busy = [1.0, 1.0, 1.0, 1.0, 10.0]  # 2.8 on average, of 32 processors
        for loads, told in ((busy, True), ([4.0] * 5, True), ([1.7] * 5, False)):
            lines = self.said(with_load(starts(CLOSE), [0.2] * 5), with_load(starts([200] * 5),
                                                                             loads))
            self.assertEqual('load of the computer' in '\n'.join(lines), told, loads)
        # One start's has in it what the one before it did, and that is of either server.
        lines = self.said(with_load(starts(CLOSE), busy), with_load(starts([200] * 5), busy))
        self.assertNotIn('load of the computer', '\n'.join(lines))
        lines = self.said(starts(CLOSE), with_load(starts(CLOSE), [31.0] * 5))
        self.assertNotIn('load of the computer', '\n'.join(lines))

    def test_the_number_of_connections_to_the_database_is_an_argument(self):
        def pool(number):
            return changed(starts([200] * 5), lambda each: each['server'].update(
                arguments=['./shop', '--listen', '127.0.0.1:8080', '--connections', number]))
        self.assertIn('arguments of the server', '\n'.join(self.said(pool('1000'), pool('2000'))))

    def test_the_tools_doubts_stand_beside_the_verdict(self):
        bad = starts([200] * 5)
        bad[1]['loads'][0]['doubts'] = ['the tool was busy', 'rate not held']
        lines = self.said(starts(CLOSE), bad)
        self.line(lines, '* These are not alike either, and may be why: what the tool doubts after '
                  '(the tool was busy, rate not held).')

    def test_what_nobody_saw_is_told(self):
        first, second = in_turns(starts(CLOSE), starts(CLOSE, address='http://127.0.0.1:1/?...'))
        for each in second:
            each['server'].update(name='', start='')
            each['shop'] = None
        for each in first:
            each['shop'] = None
        lines, whole = compare.page(self.names(first, second))
        self.assertTrue(whole)
        self.assertIn('starts of the server, which nobody saw', '\n'.join(lines))
        self.assertIn('query of the address, which the files do not have', '\n'.join(lines))
        self.assertIn('  server: not seen', lines)

    # What cannot be read.

    def damaged(self, how):
        first, second = in_turns(starts(CLOSE), starts([[100, 100]] * 5))
        how(second[1])
        said = self.refused(*self.names(first, second))
        self.assertIn('b1.json is damaged: ', said)
        return said.split('is damaged: ')[1]

    def test_a_damaged_file_is_refused_by_what_is_wrong(self):
        def runs(each):
            return each['loads'][0]['runs']
        self.assertEqual(self.damaged(lambda each: each.pop('loads')), 'the file.loads is missing')
        self.assertEqual(self.damaged(lambda each: runs(each)[1].pop('latency')),
                         'the file.loads[0].runs[1].latency is missing')
        self.assertEqual(self.damaged(lambda each: runs(each)[1].pop('went_wrong')),
                         'the file.loads[0].runs[1].went_wrong is missing')
        self.assertEqual(self.damaged(lambda each: runs(each)[0].update(right=True)),
                         'the file.loads[0].runs[0].right is not a whole number that is not '
                         'negative')
        self.assertEqual(self.damaged(lambda each: runs(each)[0].update(asked=-1)),
                         'the file.loads[0].runs[0].asked is not a whole number that is not '
                         'negative')
        self.assertEqual(self.damaged(lambda each: runs(each)[0]['latency'].update(
            up_to_ns=[1, 2])), 'loads[0].runs[0].latency has 2 steps and 1 counts')
        self.assertEqual(self.damaged(lambda each: runs(each)[0]['latency'].update(
            up_to_ns=[9, 1], counts=[10, 990])), 'the steps of loads[0].runs[0].latency do not '
            'rise')
        self.assertEqual(self.damaged(lambda each: runs(each)[0].update(right=999)),
                         'loads[0].runs[0] has 999 right answers and 1000 times')
        self.assertEqual(self.damaged(lambda each: runs(each)[0].update(right=1001)),
                         'loads[0].runs[0] has 1001 right answers and 1000 times')
        for count in (1075, 10_000):  # 1 in 100 more, and one on each of 64 connections
            self.assertEqual(self.damaged(lambda each, count=count: runs(each)[0].update(
                done_in_time=count)), 'loads[0].runs[0] has %d answers in time, and 1000 right ones'
                % count)
        for most, steps in ((1, [5, 9]), (5, [5, 9]), (10, [5, 9]), (10, [9])):
            self.assertEqual(self.damaged(lambda each, most=most, steps=steps: runs(each)[0][
                'latency'].update(most_ns=most, up_to_ns=steps, counts=[1000 // len(steps)]
                                  * len(steps))),
                'the longest time of loads[0].runs[0].latency, %d, is not in its last step' % most)
        self.assertEqual(self.damaged(lambda each: runs(each)[1]['calls'].pop()),
                         'loads[0].runs[1] has the calls GET /me, and the first run GET /me, '
                         'POST /orders')
        self.assertEqual(self.damaged(lambda each: [its.update(calls=its['calls'][:1] * 2)
                                                    for its in runs(each)]),
                         'loads[0].runs[0] has the calls GET /me, GET /me, and the first run '
                         'GET /me, GET /me')
        self.assertEqual(self.damaged(lambda each: each.update(loads=[])), 'it has no load')
        self.assertEqual(self.damaged(lambda each: runs(each)[0].pop('course')),
                         'the file.loads[0].runs[0].course is missing')
        self.assertEqual(self.damaged(lambda each: runs(each)[0].update(
            course=[{**PIECE, 'done': 1000}, {**PIECE, 'p99_ns': '5'}])),
            'the file.loads[0].runs[0].course[1].p99_ns is not a whole number that is not negative')
        self.assertEqual(self.damaged(lambda each: runs(each)[0].update(
            course=[{**PIECE, 'done': 400}] * 2)),
            'the pieces of loads[0].runs[0] have 800 answers, and the run 1000')
        self.assertEqual(self.damaged(lambda each: each['loads'][0].update(until_then=[{}])),
                         'the file.loads[0].until_then[0].done is missing')
        for share in (float('inf'), float('nan')):
            self.assertEqual(self.damaged(lambda each, share=share: runs(each)[0].update(
                server_share=share)), 'the file.loads[0].runs[0].server_share is not a number')
        self.assertEqual(self.damaged(lambda each: runs(each)[0]['calls'][1]['latency'].update(
            counts=[])), 'loads[0].runs[0], POST /orders has 1 steps and 0 counts')
        self.assertEqual(self.damaged(lambda each: each.update(began='today')),
                         'the file.began is no time')
        self.assertEqual(self.damaged(lambda each: each['loads'][0]['asked'].update(seconds=0)),
                         'loads[0].asked.seconds is 0')

    def test_answers_that_never_came_are_times_too(self):
        def how(each):
            each['loads'][0]['runs'][0].update(right=990, unanswered=10)
        self.said(changed(starts(CLOSE[:1] * 5), how), starts(CLOSE))

    def test_what_is_no_result_is_refused_by_name(self):
        good = self.file('good', in_turns([result(100)], [])[0][0])
        for text in ('{}', '[]', '"format"'):
            self.assertIn('is no result of the load tool', self.refused(good, self.file('b', text)))
        for text in ('no', '', json.dumps(result(100))[:700]):
            self.assertIn('is no result of the load tool, or not a whole one', self.refused(
                good, self.file('b', text)))
        self.assertIn('cannot be read: No such file', self.refused(good, self.folder + '/none'))
        self.assertIn('is of another load tool ("2") than this program reads ("%s"): measure again '
                      'with the present one' % readable.FORMAT,
                      self.refused(good, self.file('b', '{"format": "2"}')))
        self.assertIn('which two?', self.refused(good))
        self.assertIn('which two?', self.refused(good, good, good))
        self.assertIn('one file is named twice', self.refused(good, 'vs', good))
        two = in_turns([result(100)], [])[0][0]
        two['loads'] *= 2
        self.assertIn('1 loads before, and 2 after', self.refused(good, self.file('b', two)))
        self.assertIn('do not have the same loads', self.refused(
            good, self.file('b', two), 'vs', self.file('c', two)))
        other = self.file('other', in_turns([result(100, connections=65)], [])[0][0])
        self.assertIn('the files of one side do not have the same load. connections: 64, and 65',
                      self.refused(good, other, 'vs', self.file('c', two)))

    def test_how_the_program_ends(self):
        def ends(*words):
            sys.argv, out = ['compare.py', *words], io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
                return compare.main(), out.getvalue()
        code, text = ends(self.folder + '/none', 'x')
        self.assertEqual(code, 2)
        self.assertTrue(text.startswith('compare: '), text)
        self.assertEqual(ends(*self.names(*in_turns(starts(CLOSE), starts(CLOSE))))[0], 0)
        self.assertEqual(ends(*self.names(*in_turns(starts(CLOSE[:2]), starts(CLOSE[:2]))))[0], 1)


if __name__ == '__main__':
    unittest.main()
