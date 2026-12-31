#!/usr/bin/env python3
"""../../connections.py with rates that are made up here: in which order it tries the settings, and
which it takes. No server, no database and no load tool runs.

Usage: connections_test.py
"""
import contextlib
import io
import json
import os
import re
import sys
import tempfile
import types
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, '../..')]
import compare_test  # noqa: E402
import connections  # noqa: E402
import suite  # noqa: E402

MS = 1_000_000
COLLECTOR = 'DOTNET_GCDynamicAdaptationMode'
DELAY = 'DOTNET_TC_CallCountingDelayMs'


class MadeUp(connections.Sweep):
    """`rate_of` is a function of (words, start), which gives the rate, and None when the load
    fails; `full` and `late` give the P99 at full load and at a set rate. All three may take the
    name of the row as well: `by_row`. `climbs` has the starts whose server gets faster for ever.
    Only the shops are looked at, or with `shops=False` only TechEmpower's programs."""

    def __init__(self, folder, rate_of, late=lambda words, start: MS, full=lambda words, start: MS,
                 division='1/2/4', servers=('tokio',), short=False, busy_at=(), climbs=(),
                 shops=True, by_row=False):
        base = suite.Suite(folder, suite.Division(division, list(range(0, 16, 2))), list(servers),
                           ['http1'], 1, {name: __file__ for name in (
                               *suite.SERVERS, *suite.programs_of.LOOKED_FOR)}, [])
        base.load, base.look, base.ask = __file__, lambda: None, self.ask
        base.running = self.made_up_server
        super().__init__(base, short)
        self.looks = [look for look in self.looks if (look.name == look.server) == shops]
        self.rate_of, self.late, self.full, self.by_row = rate_of, late, full, by_row
        self.busy_at, self.climbs = busy_at, climbs
        self.started, self.asked, self.pieces, self.quick = [], [], 0, []

    @contextlib.contextmanager
    def made_up_server(self, name):
        its = self.base.given[name]
        words = (*its['arguments'], *(each for each in its['environment'] if each != DELAY))
        self.started.append(words)
        self.quick.append(its['environment'].get(DELAY))
        self.pieces = 0
        yield types.SimpleNamespace(words=words)

    def ask(self, name, shop, way, said, *options):
        said.write('load: something\n')
        options = dict(zip(options[::2], options[1::2], strict=True))
        start = self.started.count(shop.words) - 1
        about = (shop.words, start, *([self.base.row.scenario] if self.by_row else []))
        rate, ns = self.rate_of(*about), (self.late if '--rate' in options else self.full)(*about)
        if rate is None:
            return 1
        if os.path.basename(options['--result']).startswith('warming-'):
            self.pieces += 1
            # The results here are of 10 s, and a piece has 8.
            rate = round(rate * 0.8 * (1.05 ** self.pieces if (shop.words, start) in self.climbs
                                       else 1))
        else:
            self.asked.append((shop.words, self.base.row.scenario, options))
        its = compare_test.result(int(options.get('--rate', rate)), ns, seconds=10)
        its['loads'][0]['doubts'] = ['the server stood in line']  # its threads for each other
        if (shop.words, start) in self.busy_at and '--rate' not in options:
            its['loads'][0]['doubts'] += ['the tool stood in line']
        suite.keep_json(options['--result'], its)
        return 0


def by_table(table, otherwise=1000):
    return lambda words, start: table.get(words, otherwise)


def of_counts(rates, otherwise=1000):
    """By the number of connections alone."""
    return lambda words, start: rates.get(int(words[1]), otherwise)


def counts(started):
    return [int(words[1]) for words in started]


class Test(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix='connections-test-')
        self.addCleanup(folder.cleanup)
        self.folder = os.path.join(folder.name, 'sweep')
        self.addCleanup(setattr, connections.readable, 'read', connections.readable.read)
        connections.readable.read = suite.read_json  # what is made up lacks the pieces of a run
        self.addCleanup(setattr, suite, 'wait_for_quiet', suite.wait_for_quiet)
        suite.wait_for_quiet = lambda patience: ''
        self.addCleanup(setattr, connections.lock, 'measuring', connections.lock.measuring)
        connections.lock.measuring = lambda *_, **__: contextlib.nullcontext()

    def run_it(self, *args, **options):
        """Whether it went well, the servers of settings.json, and the page."""
        self.sweep = MadeUp(self.folder, *args, **options)
        with contextlib.redirect_stdout(io.StringIO()) as said:
            well = self.sweep.run()
        with open(os.path.join(self.folder, 'settings.json'), encoding='utf-8') as f:
            kept = json.load(f)
        with open(os.path.join(self.folder, 'page.txt'), encoding='utf-8') as f:
            page = f.read()
        self.assertEqual([line for line in page.split('\n') if line not in said.getvalue()], [])
        division = self.sweep.base.division
        self.assertEqual(kept['division'], [division.server, division.tool, division.databases])
        return well, kept['servers'], page

    def tried(self, rates, **options):
        """How many connections it tried in step 1, in which order."""
        self.folder += '-more'
        self.run_it(of_counts(rates), servers=('vtr',), **options)
        return counts(self.sweep.started[:-4])

    def test_each_number_gets_a_start_and_the_best_two_take_turns_at_the_end(self):
        rates = {4: 1700, 8: 1800, 16: 1960, 32: 2000, 64: 1950, 100: 1940}
        well, chosen, _ = self.run_it(of_counts(rates), servers=('vtr',))
        self.assertTrue(well)
        self.assertEqual(chosen, {'vtr': {'arguments': ['--connections', '32'],
                                          'environment': {}, 'note': ''}})
        self.assertEqual(counts(self.sweep.started), [4, 8, 16, 32, 64, 100, 32, 16, 16, 32])
        self.assertEqual([options.get('--rate') for *_, options in self.sweep.asked[-4:]],
                         [None, '1000'] * 2)

    def test_more_are_not_tried_after_two_in_a_row_far_behind(self):
        self.assertEqual(self.tried({4: 1800, 8: 2000, 16: 1699, 32: 1699, 64: 3000}),
                         [4, 8, 16, 32])
        self.assertEqual(self.tried({4: 1800, 8: 2000, 16: 1699, 32: 1700, 64: 1699, 100: 3000}),
                         [4, 8, 16, 32, 64, 100])

    def test_still_fewer_are_tried_when_the_fewest_are_the_best(self):
        best = dict.fromkeys((8, 16, 32, 64, 100), 1900) | {4: 2000}
        few = [4, 8, 16, 32, 64, 100]
        self.assertEqual(self.tried(best), [*few, 2, 3])
        self.assertEqual(self.tried({**best, 2: 1900, 3: 2100}), [*few, 2, 3])
        self.assertEqual(self.tried({**best, 2: 2100, 3: 2050}), [*few, 2, 3, 1])
        self.assertEqual(self.tried({**best, 8: 2001}), few)
        # Its server has one for each of its processors.
        self.assertEqual(self.tried({**best, 2: 2100}, division='2/2/4'), [*few, 2, 3])

    def test_among_those_that_are_as_fast_the_lowest_p99_wins(self):
        rates = {4: 1900, 8: 1939, 16: 1941, 32: 2000, 64: 1950, 100: 1960}
        late = {4: MS, 8: MS, 16: 4 * MS, 32: 9 * MS, 64: 6 * MS, 100: 5 * MS}
        _, chosen, page = self.run_it(of_counts(rates), full=of_counts(late), servers=('vtr',))
        self.assertEqual(counts(self.sweep.started[6:]), [16, 100, 100, 16])
        self.assertEqual(chosen['vtr']['arguments'], ['--connections', '16'])
        self.assertIn('Taken: the fastest, and among those within 3 % of it the one with the '
                      'lowest P99 at full load.', page)
        # What a lower one costs is told, of the fastest that has it.
        self.assertEqual(chosen['vtr']['note'], (
            'At full load its P99 was 4.00 ms with --connections 16, and 1.00 ms with '
            '--connections 8, which answered 0 % fewer requests a second (one start of each).'))
        # None of the others is as fast: then it is the fastest of them that is tried again, also
        # when one that is as fast as that has a lower P99.
        self.folder += '-more'
        self.run_it(of_counts({**dict.fromkeys(late, 1000), 32: 2000, 8: 1200, 16: 1190}),
                    full=of_counts({8: 3 * MS}, 2 * MS), servers=('vtr',))
        self.assertEqual(counts(self.sweep.started[-4:]), [32, 8, 8, 32])

    def test_the_price_of_a_lower_p99_is_told_only_when_it_is_clearly_lower(self):
        rates = of_counts({4: 1740, 8: 2000}, 1500)
        for ns, noted in ((7.9, True), (8.1, False)):
            with self.subTest(ns=ns):
                self.folder += '-more'
                _, chosen, page = self.run_it(rates, servers=('vtr',),
                                              full=of_counts({4: int(ns * MS)}, 10 * MS))
                self.assertEqual(chosen['vtr']['arguments'], ['--connections', '8'])
                note = ('At full load its P99 was 10.0 ms with --connections 8, and 7.90 ms with '
                        '--connections 4, which answered 13 % fewer requests a second (one start '
                        'of each).')
                self.assertEqual(chosen['vtr']['note'], note if noted else '')
                self.assertEqual(note in page, noted)
        # One that was the faster one in step 1 too, and lost at the end, had no price there.
        self.folder += '-more'
        _, chosen, _ = self.run_it(
            lambda words, start: {4: (2100, 1500, 1500)}.get(int(words[1]), [2000] * 3)[start],
            servers=('vtr',), full=of_counts({4: MS}, 2 * MS))
        self.assertNotEqual(chosen['vtr']['arguments'], ['--connections', '4'])
        self.assertEqual(chosen['vtr']['note'], '')

    def test_the_page_has_the_rate_and_the_times_of_each_start(self):
        _, _, page = self.run_it(of_counts({4: 2000}), full=of_counts({4: 9 * MS}, 7 * MS),
                                 late=of_counts({4: 3 * MS}, 2 * MS), servers=('vtr',))
        lines = [' '.join(line.split()) for line in page.split('\n')]
        self.assertIn('a second P50 P99', lines)
        self.assertIn('vtr --connections 4 start 1 browse 2,000 9.00 ms 9.00 ms', lines)
        self.assertIn('vtr --connections 8 start 1 browse 1,000 7.00 ms 7.00 ms', lines)
        self.assertIn('vtr --connections 4 end 2 at 1000/s 1,000 3.00 ms 3.00 ms', lines)
        (load,) = compare_test.result(50, seconds=10)['loads']
        load['runs'][0]['latency'] |= {'up_to_ns': [MS, 2 * MS, 5 * MS], 'counts': [60, 38, 2],
                                       'most_ns': 5 * MS}
        self.assertEqual(connections.seen_in(load), connections.Seen(50, MS, 5 * MS))
        load['runs'][0]['tool_late'] = compare_test.times(MS, 1)
        self.assertEqual(connections.seen_in(load), connections.Seen(50, MS, 5 * MS, True, False))

    def test_a_p99_that_is_the_load_tools_own_chooses_no_setting(self):
        def seen(rate, p99, tools=False):
            return [{'browse': connections.Seen(rate, 1, p99, False, tools)}]
        fast, near, far = 'fast', 'near', 'far'
        self.assertEqual(connections.taken({fast: seen(100, 9, True), near: seen(99, 5)}), fast)
        self.assertEqual(connections.taken({fast: seen(100, 9), near: seen(99, 5, True)}), fast)
        self.assertEqual(connections.taken(
            {fast: seen(100, 9), near: seen(99, 5), far: seen(98, 1, True)}), near)
        self.assertEqual(connections.taken(
            {fast: seen(100, 9), near: seen(99, 5, True), far: seen(98, 1)}), near)
        self.assertEqual(connections.taken({fast: seen(100, 9), near: seen(99, 5)}), near)
        # One start with such a time is enough, and one row.
        one, two = (connections.Seen(100, 1, 9, False, limit) for limit in (True, False))
        self.assertTrue(connections.together([{'a': two}, {'a': one}]).p99_tools)
        self.assertTrue(connections.together([{'a': two, 'b': one}]).p99_tools)
        self.assertFalse(connections.together([{'a': two, 'b': two}]).p99_tools)
        # Nor has it a price, on either side.
        slow, quick = (connections.setting_of('vtr', count) for count in (4, 8))
        for a, b, noted in ((False, False, True), (True, False, False), (False, True, False)):
            said = connections.price_of(quick, {quick: seen(100, 9, a), slow: seen(50, 2, b)})
            self.assertEqual(bool(said), noted, (a, b))
        # At a set rate one start is enough to say nothing of that setting.
        self.assertIn('its P99 is', connections.note_of(quick, {quick: [9, 9], slow: [2, 2]}, 1))
        for its, other in (([9, None], [2, 2]), ([9, 9], [2, None])):
            self.assertEqual(connections.note_of(quick, {quick: its, slow: other}, 1), '')

    def test_the_page_marks_times_that_are_the_load_tools_own(self):
        _, _, page = self.run_it(of_counts({4: 2000}), servers=('vtr',))
        self.assertNotIn('<', page)
        self.folder += '-more'
        _, chosen, page = self.run_it(
            of_counts({4: 2000}), servers=('vtr',), full=of_counts({4: 1900}, MS),
            late=of_counts({4: MS}, 1900))  # the tool's own is 1,000 ns
        lines = [' '.join(line.split()) for line in page.split('\n')]
        self.assertIn('vtr --connections 4 start 1 browse 2,000 < 1.90 us < 1.90 us', lines)
        self.assertIn('vtr --connections 8 start 1 browse 1,000 1.00 ms 1.00 ms', lines)
        self.assertIn(connections.compare.LIMIT, lines)
        self.assertEqual(chosen['vtr']['note'], '')  # 1.90 us of the other is no lower P99

    def test_the_page_says_how_much_starts_of_the_same_setting_differed(self):
        for last, says in ((2040, 'up to 2.0 %.'), (2200, 'up to 10.0 %, more than the 3 % within '
                                                    'which the P99 decides. Another run may take '
                                                    'another setting.')):
            self.folder += '-more'
            _, _, page = self.run_it(
                lambda words, start, last=last: (3000, 2000, last)[start]
                if int(words[1]) == 8 else 1000, servers=('vtr',))
            self.assertIn('\nvtr: starts of the same setting differed by ' + says + '\n', page)

    def test_the_runs_at_the_end_decide_and_not_the_luck_before(self):
        lucky, steady = connections.most(4), connections.most(8)
        _, chosen, _ = self.run_it(
            lambda words, start: {lucky: (9000, 900, 3000),
                                  steady: [2100] * 3}.get(words, [1000] * 3)[start],
            servers=('vtr',))
        self.assertEqual(chosen['vtr']['arguments'], list(steady))

    def test_tokio_tries_the_other_share_of_lent_ones_with_its_best_two_numbers(self):
        most = connections.most
        rates = by_table({most(16, 4): 2000, most(8, 2): 1900, most(16, 8): 2100}, 1800)
        _, chosen, _ = self.run_it(rates)
        self.assertEqual(self.sweep.started[:6], [most(4, 1), most(8, 2), most(16, 4),
                                                  most(32, 8), most(64, 16), most(100, 25)])
        self.assertEqual(self.sweep.started[6:8], [most(16, 8), most(8, 4)])
        self.assertEqual(chosen['tokio']['arguments'], list(most(16, 8)))
        # With 2 or 3 connections either share is one.
        self.folder += '-more'
        _, _, page = self.run_it(by_table({most(4, 1): 2000, most(3, 1): 2200, most(2, 1): 2100}))
        self.assertEqual(self.sweep.started[3:-6], [most(2, 1), most(3, 1)])
        # Each start is told once: one line a start, five in step 1.
        self.assertEqual(len(re.findall('start 1 +browse', page)), 5, page)

    def test_one_thread_takes_turns_with_the_best_on_one_processor(self):
        fast, second = connections.most(8, 2), connections.most(16, 4)
        one = (*fast, '--current-thread')
        # First slower in one start than the others are, and faster in the mean; then the opposite.
        for rates, taken in (((1900, 2300), one), ((2400, 1400), fast)):
            with self.subTest(rates=rates):
                self.folder += '-more'
                _, chosen, _ = self.run_it(
                    lambda words, start, rates=rates: rates[start] if words == one else
                    {fast: 2000, second: 1900}.get(words, 1000))
                self.assertEqual(self.sweep.started[-6:], [fast, second, one, one, second, fast])
                self.assertEqual(chosen['tokio']['arguments'], list(taken))

    def test_the_collector_with_all_its_heaps_is_tried_on_more_processors(self):
        fast = connections.most(64)
        rates = by_table({fast: 2000, (*fast, COLLECTOR): 2500})
        _, chosen, _ = self.run_it(rates, division='2/2/4', servers=('aspnet',))
        self.assertEqual(chosen, {'aspnet': {'arguments': list(fast), 'note': '',
                                             'environment': {COLLECTOR: '0'}}})
        self.folder += '-more'
        self.run_it(rates, servers=('aspnet',))
        self.assertNotIn((*fast, COLLECTOR), self.sweep.started)

    def test_net_compiles_without_a_delay_only_while_the_best_two_are_looked_for(self):
        _, chosen, _ = self.run_it(by_table({}), servers=('aspnet', 'vtr'))
        first = len(connections.COUNTS['aspnet']) + 2
        self.assertEqual(self.sweep.quick[:first + 4], ['0'] * first + [None] * 4)
        self.assertEqual(set(self.sweep.quick[first + 4:]), {None})
        self.assertEqual(chosen['aspnet']['environment'], {})

    def test_techempowers_programs_get_a_number_by_the_four_calls_that_ask_postgresql(self):
        """100 is the best at two of them, 18 in the geometric mean, and 4 at `updates` alone."""
        rates = {4: (1000, 1000, 5000, 1000), 18: (4000, 2000, 1500, 2000),
                 100: (9000, 2100, 500, 1000)}
        times = {18: (8, 2, 1, 1), 40: (9, 9, 9, 9)}
        calls = ('db', 'queries', 'updates', 'fortunes')

        def of(table, otherwise):
            return lambda words, start, row: table.get(int(words[1]), otherwise)[calls.index(row)]
        well, chosen, page = self.run_it(
            of(rates, (1000,) * 4),
            full=lambda *about: MS * of(times, (3,) * 4)(*about), by_row=True, shops=False,
            servers=('vtr', 'tokio', 'aspnet'))
        self.assertTrue(well)
        self.assertEqual({name: its['arguments'] for name, its in chosen.items()}, dict.fromkeys(
            ('vtr-techempower', 'aspnet-techempower'), ['--connections', '18']))
        self.assertEqual(counts(self.sweep.started[:9]), [4, 8, 18, 40, 100, 18, 100, 100, 18])
        self.assertEqual([row for _, row, _ in self.sweep.asked[:4]], list(calls))
        self.assertNotIn('--rate', [word for *_, options in self.sweep.asked for word in options])
        # .NET's delay as for its shop, and none of what the shops alone try last.
        self.assertEqual(self.sweep.quick, [None] * 9 + ['0'] * 5 + [None] * 4)
        lines = [' '.join(line.split()) for line in page.split('\n')]
        for line in ('updates 1,500 1.00 ms 1.00 ms', 'db 4,000 8.00 ms 8.00 ms',
                     'all of them 2,213 2.00 ms 2.00 ms'):
            self.assertIn('vtr-techempower --connections 18 start 1 ' + line, lines)

    def test_a_clearly_lower_p99_of_the_other_setting_is_noted(self):
        fast, other = connections.most(16), connections.most(32)
        rates = by_table({fast: 2000, other: 1900})
        for others, noted in (((1.0, 1.4), True), ((0.9, 2.1), False), ((1.7, 1.7), False)):
            with self.subTest(others=others):
                self.folder += '-more'
                late = {fast: [2 * MS] * 2, other: [int(one * MS) for one in others]}
                _, chosen, said = self.run_it(
                    rates, lambda words, start, late=late: late[words][start - 1],
                    servers=('vtr',))
                self.assertEqual(chosen['vtr']['arguments'], list(fast))
                self.assertEqual(chosen['vtr']['note'], noted * (
                    'At 1,000 requests a second, about half of what it can do, its P99 is 2.00 ms '
                    'with these settings and 1.20 ms with --connections 32.'))
                self.assertEqual('about half of what' in said, noted)

    def test_a_server_that_failed_has_no_settings_and_the_next_one_has(self):
        fails = connections.most(100, 25)
        well, chosen, said = self.run_it(
            lambda words, _: None if words == fails else 1000, servers=('tokio', 'vtr'))
        self.assertFalse(well)
        self.assertEqual(list(chosen), ['vtr'])
        self.assertIn('tokio has no settings: tokio with --connections 100 --lent 25: while it '
                      'warmed up by HTTP/1.1, there was no result: load: something', said)

    def test_a_setting_with_which_nothing_was_answered_in_time_is_in_no_mean(self):
        for _ in range(2):  # the second time in the same folder
            well, chosen, said = self.run_it(
                lambda words, _: 0 if words == connections.most(100, 25) else 1000,
                servers=('tokio', 'vtr'))
            self.assertFalse(well)
            self.assertEqual(list(chosen), ['vtr'])
            self.assertIn('tokio has no settings: tokio with --connections 100 --lent 25: it '
                          'answered nothing by HTTP/1.1 in 10 s\n', said)

    def test_a_server_that_still_became_faster_is_told(self):
        climbs = connections.most(100)
        for _ in range(2):  # the second time from what is kept
            _, _, said = self.run_it(by_table({}), servers=('vtr',), climbs=[(climbs, 0)])
            self.assertEqual(said.count('still getting faster'), 1)
            self.assertIn('vtr with --connections 100 was still getting faster after 240 s\n', said)

    def test_what_is_there_is_not_measured_again(self):
        first = self.run_it(by_table({connections.most(8, 4): 2000}))
        again = self.run_it(by_table({}, otherwise=None))
        self.assertEqual(self.sweep.started, [])
        self.assertEqual(first, again)

    def test_a_start_that_was_broken_off_is_made_again(self):
        self.run_it(by_table({}), servers=('vtr',))
        whole = os.path.join(self.folder, 'vtr --connections 8, start 1')
        # The note comes last, so without it the loads that are there are of a part of a start.
        os.remove(whole + '.json')
        self.assertTrue(os.path.exists(whole + ', browse.json'))
        self.run_it(by_table({}), servers=('vtr',))
        self.assertEqual(self.sweep.started, [connections.most(8)])
        # The same when it was a load that failed.
        self.folder += '-more'
        well, chosen, _ = self.run_it(
            lambda words, start, row: None if (int(words[1]), row) == (8, 'updates') else 1000,
            full=lambda *_: MS, by_row=True, shops=False, servers=('vtr',))
        self.assertEqual((well, chosen), (False, {}))
        well, _, _ = self.run_it(by_table({}), shops=False, servers=('vtr',))
        self.assertTrue(well)
        self.assertEqual(counts(self.sweep.started[:2]), [8, 18])

    def test_starts_on_a_busy_computer_are_told_and_made_again(self):
        fast, other = connections.most(16), connections.most(32)
        rates = by_table({fast: 2000, other: 1900})
        well, first, said = self.run_it(rates, servers=('vtr',), busy_at=[(other, 0), (fast, 2)])
        self.assertFalse(well)
        self.assertIn('THE COMPUTER WAS BUSY in 2 of 10 starts', said)
        well, again, said = self.run_it(rates, servers=('vtr',))
        self.assertTrue(well)
        self.assertNotIn('BUSY', said)
        self.assertEqual(self.sweep.started, [other, fast])
        self.assertEqual(first, again)

    def test_a_folder_of_another_division_is_refused(self):
        self.run_it(by_table({}))
        with self.assertRaisesRegex(suite.Cannot, 'take a new folder'):
            self.run_it(by_table({}), division='2/2/4')
        with self.assertRaisesRegex(suite.Cannot, 'take a new folder'):
            MadeUp(self.folder, by_table({}), division='2/2/4').check_folder()
        other = os.path.join(self.folder, 'none')
        MadeUp(other, by_table({})).check_folder()
        self.assertFalse(os.path.exists(other))  # it only asks

    def test_a_try_has_the_fewest_and_the_most_and_one_start_at_the_end(self):
        for shops in (True, False):
            self.folder += '-more'
            self.run_it(of_counts({4: 2000}), servers=('vtr',), short=True, shops=shops)
            self.assertEqual(counts(self.sweep.started), [4, 100, 4, 100])
        self.assertEqual([self.sweep.possible(self.sweep.looks[0], those)
                          for those in ((), (7,), (7, 9))], [[], [7], [7, 9]])

    def test_a_try_has_short_loads_and_a_busy_computer_is_no_fault_of_it(self):
        whole = self.folder
        for short, times in ((False, {('3', '6')}), (True, {('0', '1')})):
            self.folder = os.path.join(whole, str(short))
            well, _, said = self.run_it(by_table({}), short=short,
                                        busy_at=[(connections.most(4, 1), 0)])
            self.assertEqual({(options['--warm-up'], options['--seconds'])
                              for *_, options in self.sweep.asked}, times)
            self.assertEqual((well, 'A TRIAL' in said), (short, short))
        self.assertIsInstance(connections.asked_for([self.folder, '--try']).base, suite.Trial)
        self.assertNotIsInstance(connections.asked_for([self.folder]).base, suite.Trial)

    def test_the_shops_take_less_than_45_minutes_and_the_other_two_programs_less_than_35(self):
        for division in ('1/2/4', '2/2/4'):
            for shops, most in ((True, 45), (False, 35)):
                sweep = MadeUp(self.folder, None, division=division,
                               servers=tuple(suite.SERVERS), shops=shops)
                self.assertLess(sum(map(sweep.minutes, sweep.looks)), most)


if __name__ == '__main__':
    unittest.main()
