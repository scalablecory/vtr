#!/usr/bin/env python3
"""../../suite.py with servers that are made up here: which starts it makes and in which order, what
it does again after a stop or a failure, and what its page says. No server, no database and no load
tool runs; suite.py FOLDER --starts 1 tries those.

Usage: suite_test.py
"""
import collections
import contextlib
import io
import json
import os
import random
import re
import shutil
import sys
import tempfile
import types
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, '../..')]
import compare_test  # noqa: E402
import connections  # noqa: E402
import database  # noqa: E402
import suite  # noqa: E402
import suite_long  # noqa: E402
import suite_page  # noqa: E402
import suite_rows  # noqa: E402

PROGRAMS = (*suite.SERVERS, 'tokio-techempower', 'aspnet-techempower')
RATES = {'vtr': 27_000, 'tokio': 38_000, 'aspnet': 17_000}
FOUND = {'vtr': (6000, 12_000, 18_000), 'tokio': (9000, 18_000, 27_000),
         'aspnet': (4000, 8000, 12_000)}


class Warming:
    """The warm-ups of servers that are made up. `course` gives the requests a second of a piece by
    (server, which start of it, way, number of the piece), or None for one without a result."""
    course = staticmethod(lambda *_: 5000)

    def begin_warming(self):
        self.pieces = []  # (server, start, way, options), in the order in which they were asked

    def warm_one(self, name, start, way, said, options):
        said.write('load: the sessions were used up\n')
        number = sum(each[:3] == (name, start, way) for each in self.pieces)
        self.pieces.append((name, start, way, options))
        rate = self.course(name, start, way, number)
        if rate is None:
            return 1
        its = compare_test.result(rate * 8 // 10, seconds=8, tls=way == 'https')
        its['loads'][0]['doubts'] = ['the tool stood in line'] if rate % 10 == 1 else []
        its['began'], its['shop']['began'] = '2027-01-05T00:00:00Z', '1'
        its['loads'][0]['failed'] = True  # its work cannot be found beside another load's
        suite.keep_json(options[options.index('--result') + 1], its)
        return 0


class MadeUp(Warming, suite.Suite):
    """`does` changes what one row of a start has: a function of (server, turn, row, its file)."""

    def __init__(self, folder, starts=10, servers=('vtr', 'tokio', 'aspnet'),
                 ways=('http1', 'https'), division='1/2/4', does=None, rates=None, **more):
        super().__init__(folder, suite.Division(division, list(range(0, 16, 2))), list(servers),
                         list(ways), starts, dict.fromkeys(PROGRAMS, __file__), [],
                         **more)
        self.load = __file__
        self.does, self.rates = does or (lambda *_: None), rates or RATES
        self.made, self.asked, self.by, self.dice = [], [], [], random.Random(5)
        self.had = {}  # by row, the connections of a load at a rate
        self.now = 0
        self.begin_warming()

    def look(self):
        pass

    def conforms(self, name):
        return ''

    @contextlib.contextmanager
    def running(self, name):
        self.made.append(name)
        self.now += 1
        self.factor = 1 + 0.006 * self.dice.uniform(-1, 1)
        yield types.SimpleNamespace(server=types.SimpleNamespace(pid=os.getpid()))

    def rates_of(self, name):
        # h2c is made a tenth slower, so that a rate shows by which way it was found.
        kept = {way: {share: rate * (9 if way == 'h2c' else 10) // 10 for share, rate in zip(
            ('25', '50', '75'), FOUND[name], strict=True)} for way in self.spoken(name)}
        suite.keep_json(self.path('rates-%s.json' % name), kept)
        return kept

    def ask(self, name, shop, way, said, *options):
        said.write('load: something\n')
        if '--result' not in options:
            return 0
        file = options[options.index('--result') + 1]
        if os.path.exists(file):  # the load tool writes over nothing
            return 2
        if os.path.basename(file).startswith('warming-'):
            return self.warm_one(name, self.made.count(name), way, said, options)
        rate = float(options[options.index('--rate') + 1]) if '--rate' in options else 0
        seconds = int(options[options.index('--seconds') + 1])
        self.asked.append((name, os.path.basename(file)[:-5], rate, seconds))
        self.by.append((os.path.basename(file)[:-5], way))
        if rate:
            self.had[os.path.basename(file)[:-5]] = options[options.index('--connections') + 1]
        self.now += 1
        its = compare_test.result(
            10, round(self.factor * (1_000_000 if name == 'tokio' else 2_000_000)),
            rate=rate, seconds=seconds, tls=way == 'https')
        run = its['loads'][0]['runs'][0]
        count = round(self.factor * self.rates[name] * seconds) if not rate else rate * seconds
        row = os.path.basename(file)[:-5].split('-')[2]
        run.update(asked=round(count), right=round(count), done_in_time=round(count),
                   server_share=1.0 if not rate else 0.4 if row == 'common' else int(row[5:]) / 100,
                   server_memory=round(self.factor * 50_000_000))
        run['latency']['counts'] = [round(count)]
        its['began'] = '2027-01-05T%02d:%02d:00Z' % divmod(self.now, 60)
        its['server'].update(start='%d' % len(self.made), name=name)
        its['shop'].update(began='%d' % len(self.made))
        turn = int(os.path.basename(file).split('-')[1]) - 1
        if self.does(name, turn, os.path.basename(file)[:-5].split('-')[2], its) != 'no file':
            with open(file, 'w', encoding='utf-8') as f:
                json.dump(its, f)
        return 0


class Looks(MadeUp):
    """Its rates are looked for: none is found for 75 %, nor for the server `slow`, and `gone` is a
    way without an answer."""
    rates_of, gone, slow, why = suite.Suite.rates_of, '', '', 'too slow'

    def begin_warming(self):
        super().begin_warming()
        self.looked = []

    def ask(self, name, shop, way, said, *options):
        if '--server-cpu' not in options:
            return super().ask(name, shop, way, said, *options)
        self.looked.append((way, *(options[options.index(each) + 1] for each in (
            '--server-cpu', '--seconds', '--seconds-at-most'))))
        if way == self.gone:
            said.write('load: it gave no answer\n')
            return 1
        its = compare_test.result(10, 1_000_000, rate=1000)
        its['shop'].update(began='1')
        its['began'] = '2027-01-05T00:00:00Z'
        shares = [int(each) for each in self.looked[-1][1].split(',')]
        its['loads'] = [json.loads(json.dumps(its['loads'][0])) for _ in shares]
        for load, share in zip(its['loads'], shares, strict=True):
            load['asked'].update(server_cpu=share, rate=share * (10 + len(way)))
            if share == 75 or name == self.slow:
                load.update(runs=[], missing=self.why)
        suite.keep_json(options[options.index('--result') + 1], its)
        return 0


class MadeUpTrial(MadeUp, suite.Trial):
    rates_of = suite.Trial.rates_of


class TrialThatLooks(Looks, suite.Trial):
    rates_of, searches = suite.Trial.rates_of, True


def quiet(*_):
    return ''


class InAFolder(unittest.TestCase):
    """A quiet computer, and a folder for what is measured."""

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.folder = os.path.join(self.temporary.name, 'baseline')
        self.addCleanup(setattr, suite, 'wait_for_quiet', suite.wait_for_quiet)
        self.addCleanup(setattr, suite.lock, 'measuring', suite.lock.measuring)
        self.addCleanup(setattr, suite.processors, 'strays', suite.processors.strays)
        self.addCleanup(setattr, suite, 'digest', suite.digest)
        real = suite.digest  # a row's own program need not be built here: none is started
        suite.digest = lambda name: real(name) if os.path.exists(name) else 'of ' + name
        suite.wait_for_quiet = quiet
        suite.lock.measuring = lambda *_, **__: contextlib.nullcontext()
        suite.processors.strays = lambda *_: []

    def run_it(self, made):
        """Its page, and whether each row had a number."""
        with contextlib.redirect_stdout(io.StringIO()) as said:
            whole = made.run()
        with open(made.path('page.txt'), encoding='utf-8') as f:
            page = f.read()
        self.assertIn(page, said.getvalue())
        self.said = said.getvalue()
        return page, whole


class SuiteTest(InAFolder):
    def test_the_servers_take_turns_and_each_start_has_each_row(self):
        made = MadeUp(self.folder, starts=3)
        self.run_it(made)
        self.assertEqual(made.made, ['vtr', 'tokio', 'aspnet', 'aspnet', 'tokio', 'vtr',
                                     'vtr', 'tokio', 'aspnet'])
        rows = [row for name, row, _, _ in made.asked if row.startswith('vtr-02')]
        self.assertEqual(sorted(rows), ['vtr-02-' + row for row in (
            'common', 'http1', 'https', 'share25-http1', 'share25-https', 'share50-http1',
            'share50-https', 'share75-http1', 'share75-https')])
        self.assertEqual(rows[0], 'vtr-02-https')  # not the first row of the first start
        self.assertEqual({(rate, seconds) for _, row, rate, seconds in made.asked
                          if row.endswith('-http1') and 'share' not in row}, {(0, 12)})

    def test_the_shares_are_measured_by_each_way_at_the_rates_that_were_found_by_it(self):
        page, whole = self.run_it(made := MadeUp(
            self.folder, starts=1, servers=('vtr',), ways=tuple(suite.suite_page.WAYS)[:3]))
        self.assertTrue(whole)
        self.assertEqual({row[7:]: rate for _, row, rate, _ in made.asked if 'share' in row}, {
            **{'share%d-%s' % (share, way): rate for way in ('http1', 'https') for share, rate in (
                (25, 6000), (50, 12_000), (75, 18_000))},
            'share25-h2c': 5400, 'share50-h2c': 10_800, 'share75-h2c': 16_200})
        self.assertEqual({row.split('-')[-1] == way for row, way in made.by
                          if not row.endswith('common')}, {True})
        self.assertRegex(page, r'By HTTP/1\.1:\n.*\n  vtr, 25 % +6,000 .*\n.*\n.*\n'
                               r'By HTTPS:\n.*\n  vtr, 25 % +6,000 .*\n.*\n.*\n'
                               r'By h2c:\n.*\n  vtr, 25 % +5,400 .*\n')
        self.assertNotIn('ASP.NET', page)
        # What is missing by one way is no row of the others.
        rates = made.path('rates-vtr.json')
        found = suite.read_json(rates)
        found['h2c']['75'] = 'no rate was found: it was too slow'
        suite.keep_json(rates, found)
        os.remove(made.path('vtr-01-share25-http1.json'))
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertFalse(made.write_page())
        with open(made.path('page.txt'), encoding='utf-8') as f:
            page = f.read()
        self.assertEqual(page[page.index('Not measured:'):].split('\n\n')[0].splitlines()[1:], [
            '  vtr, 25 % of its processors by HTTP/1.1: in 1 of 1 starts it was not run',
            '  vtr, 75 % of its processors by h2c: no rate was found: it was too slow'])

    def test_a_share_that_a_server_cannot_use_is_a_result_and_no_failure(self):
        self.run_it(made := MadeUp(self.folder, starts=1, servers=('vtr',), ways=('http1',)))
        rates = made.path('rates-vtr.json')
        found = suite.read_json(rates)
        most = 'at most 30.0 % of 4 processors, one of its threads full, 8,000 requests a second'
        found['http1'].update({share: 'not reached: ' + most for share in ('50', '75')})
        suite.keep_json(rates, found)
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertTrue(made.write_page())
        with open(made.path('page.txt'), encoding='utf-8') as f:
            page = f.read()
        self.assertRegex(page, r'\n  vtr, 50 % +not reached *\n  vtr, 75 % +not reached *\n')
        self.assertIn(' at the same rate, that at which the slowest of them (vtr) uses 25 % of its '
                      'processors, the highest share that was found for it:\n', page)
        self.assertIn('\n\nMore than a server can use:\n  vtr, 50 % of its processors by HTTP/1.1, '
                      '75 % of its processors by HTTP/1.1: ' + most + '\n', page)
        self.assertNotIn('ot measured', page)
        self.assertNotIn('Hyper-V', page)
        # It is not the server that cannot, when the way to its machine was full.
        way = "the way to the machine was full (Windows' processor 5 spent 98 % on the network)"
        found['http1']['75'] = 'not reached: ' + way
        suite.keep_json(rates, found)
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertTrue(made.write_page())
        with open(made.path('page.txt'), encoding='utf-8') as f:
            page = f.read()
        self.assertIn(
            '\n\nMore than a server can use:\n  vtr, 50 % of its processors by HTTP/1.1: ' + most +
            "\n\nThe way to the machine was full: that is a limit of Hyper-V's network on this "
            'computer, and says nothing of the server.\n  vtr, 75 % of its processors by HTTP/1.1: '
            + way + '\n', page)
        # Nor when nobody was full.
        found['http1']['75'] = 'not reached: nobody was full: at most 42.9 %'
        suite.keep_json(rates, found)
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertTrue(made.write_page())
        with open(made.path('page.txt'), encoding='utf-8') as f:
            page = f.read()
        self.assertIn(
            'by HTTP/1.1: ' + most + '\n\nNobody was full: no core of the machine was '
            'full, and nobody knows yet where the requests waited; that is an open question about '
            'vtr or Hyper-V, and no limit that was found.\n  vtr, 75 % of its processors by '
            'HTTP/1.1: nobody was full: at most 42.9 %\n', page)

    def test_a_server_that_cannot_use_a_share_says_so_where_its_rates_are_kept(self):
        made = Looks(self.folder, servers=('vtr',), ways=('http1',))
        made.why = 'not reached: at most 33 %'
        os.makedirs(self.folder)
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(made.rates_of('vtr'), {'http1': {
                '25': 375, '50': 750, '75': 'not reached: at most 33 %'}})

    def test_the_rates_are_looked_for_by_each_way_on_one_warm_server(self):
        made = Looks(self.folder, servers=('vtr',), ways=('http1', 'h2c'))
        os.makedirs(self.folder)
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(made.rates_of('vtr'), {
                'http1': {'25': 375, '50': 750, '75': 'no rate was found: too slow'},
                'h2c': {'25': 325, '50': 650, '75': 'no rate was found: too slow'}})
            self.assertEqual(made.looked, [('http1', '25,50,75', '5', '20'),
                                           ('h2c', '25,50,75', '5', '20')])
            self.assertEqual(made.made, ['vtr'])
            made.rates_of('vtr')  # it is kept
            self.assertEqual(len(made.looked), 2)
            os.remove(made.path('rates-vtr.json'))
            made.gone = 'h2c'
            with self.assertRaisesRegex(suite.Cannot, 'of vtr by h2c were not found: .*no answer'):
                made.rates_of('vtr')

    def test_the_common_rate_is_one_that_each_server_holds(self):
        made = MadeUp(self.folder, starts=1)
        self.run_it(made)
        self.assertEqual({rate for _, row, rate, _ in made.asked if row.endswith('common')},
                         {12_000})
        self.assertEqual([rate for name, row, rate, _ in made.asked
                          if row.startswith('tokio-01-share') and row.endswith('https')],
                         [9000, 18_000, 27_000])
        # One that does not get to 75 % of its processors is asked for no more than it reached.
        made = MadeUp(self.folder + '-full', starts=1)
        usual = made.rates_of
        made.rates_of = lambda name: {way: {
            share: 'not reached: at most 30 %' if name == 'tokio' and share != '25' else rate
            for share, rate in its.items()} for way, its in usual(name).items()}
        self.run_it(made)
        self.assertEqual({rate for _, row, rate, _ in made.asked if row.endswith('common')},
                         {usual('tokio')['https']['25']})
        # It is of the way that people are served by, whatever a server can do by another one.
        made = MadeUp(self.folder + '-h2c', starts=1, ways=('h2c', 'https'))
        self.run_it(made)
        self.assertEqual({rate for _, row, rate, _ in made.asked if row.endswith('common')},
                         {12_000})

    def test_a_share_is_measured_with_as_many_connections_as_its_rate_was_found_with(self):
        def measured(folder, took):
            made = MadeUp(folder, starts=1, servers=('vtr', 'tokio'), ways=('https',))
            rates_of = made.rates_of

            def found(name):
                its = compare_test.result(10, 1_000_000, rate=1000)
                its['shop'].update(began='1')
                its['began'] = '2027-01-05T00:00:00Z'
                its['loads'] = [{**its['loads'][0], 'asked': {
                    **its['loads'][0]['asked'], 'server_cpu': share, 'connections': many}}
                    for share, many in zip((25, 50, 75), took[name], strict=True)]
                suite.keep_json(made.path('found-%s-https.json' % name), its)
                return rates_of(name)
            if took:
                made.rates_of = found
            return made, self.run_it(made)[0]
        # The common rate is vtr's, and Tokio needs more than vtr to hold its own.
        made, page = measured(self.folder + '-more', {'vtr': (64, 64, 64),
                                                      'tokio': (64, 128, 512)})
        self.assertEqual(made.had, {
            'vtr-01-common': '512', 'tokio-01-common': '512',
            **{'vtr-01-share%d-https' % share: '64' for share in (25, 50, 75)},
            'tokio-01-share25-https': '64', 'tokio-01-share50-https': '128',
            'tokio-01-share75-https': '512'})
        self.assertIn('so it had more there: Tokio, 50 % by HTTPS: 128; Tokio, 75 % by HTTPS: '
                      '512.\nAt the one rate for all each server had 512.\n', page)
        made, page = measured(self.folder + '-usual', {})
        self.assertEqual(set(made.had.values()), {'64'})
        self.assertNotIn('so it had more there', page)
        self.assertNotIn('At the one rate for all each server had', page)

    def test_the_page_says_first_who_answers_more(self):
        page, whole = self.run_it(MadeUp(self.folder))
        first, plain, second, third, about = page.splitlines()[:5]
        self.assertTrue(plain.startswith('NOT with their best settings: '), plain)
        self.assertRegex(first, r'^Tokio answers 4[01](\.\d)? % more requests a second than vtr\.$')
        self.assertRegex(second, r'^Tokio answers 2\.2 times as many requests a second as ASP')
        self.assertRegex(third, r'^vtr answers (58|59|60)(\.\d)? % more requests a second than ASP')
        self.assertIn('10 starts of each server in turns', about)
        self.assertRegex(page, r'HTTP/1\.1 +2[67],\d+ \(2.*the server\n')
        self.assertIn('the same rate, P50', page)
        self.assertIn('Processors: the server on 0, the load tool on 2,4, the databases on '
                      '8,10,12,14.', page)
        self.assertTrue(whole)
        self.assertNotIn('not measured', page.lower())

    def test_equal_servers_are_told_as_that_with_what_would_have_shown(self):
        page, _ = self.run_it(MadeUp(self.folder, rates=dict.fromkeys(RATES, 20_000)))
        self.assertRegex(page.splitlines()[0],
                         r'no difference shown; one of [0-9.]+ % would probably have shown\.$')
        self.assertNotIn(' answers ', page)

    def test_one_start_has_numbers_and_no_verdict(self):
        page, whole = self.run_it(MadeUp(self.folder, starts=1))
        self.assertTrue(page.startswith('No verdict on these servers: one start each'), page[:99])
        self.assertTrue(whole)
        self.assertEqual(page.lower().count('no verdict'), 1)
        self.assertRegex(page, r'HTTP/1\.1 +2\d,\d+ +3\d,\d+ +1\d,\d+ +the server\n')
        self.assertRegex(page, r'  Tokio +[\d.]+ MB\n')
        self.assertNotIn(' to ', page[page.index('Requests a second'):page.index('Times by')])

    def test_what_all_rows_of_two_servers_have_in_common_is_said_once(self):
        def full(name, _, row, its):
            if name == 'tokio':
                its['loads'][0].update(full='databases')
                if not row.startswith('share'):
                    its['loads'][0]['runs'][0]['server_share'] = 0.6
        page, _ = self.run_it(MadeUp(self.folder, does=full))
        below = page[page.index('Which differences'):]
        self.assertEqual(below.count('no verdict'), 2)  # its two pairs
        self.assertRegex(below, r'Tokio beside vtr: no verdict: .*the databases were full')
        self.assertIn('vtr beside ASP.NET Core:\n', below)

    def test_a_server_that_was_not_full_has_no_verdict_at_full_load(self):
        for count, named in ((5, False), (6, True)):
            def idle(name, turn, row, its, many=count):
                if name == 'tokio' and row == 'http1' and turn < many:
                    its['loads'][0].update(full='elsewhere', doubts=['the server stood in line'])
                    its['loads'][0]['runs'][0].update(server_share=0.7, databases_share=0.2)
            page, _ = self.run_it(MadeUp(os.path.join(self.folder, str(count)), does=idle))
            self.assertEqual(page.startswith(
                'vtr and Tokio: no verdict: Tokio could have done more.\n'), named, page[:200])
            self.assertEqual(bool(re.search(r'HTTP/1\.1 .*\), NOT FULL ', page)), named)
            self.assertEqual('NOT FULL: neither the server nor' in page, named)
            self.assertEqual(bool(re.search(
                r'\n  Tokio, HTTP/1\.1 +82\.0 % .* 6 of 10 +6 of 10\n', page)), named)
            self.assertNotRegex(page, r'\n  vtr, HTTP/1\.1 ')
            self.assertIn('the same rate, P50', page)  # which has its verdicts all the same
            self.assertRegex(page, r'  HTTPS, requests a second +\S')

    def test_a_row_far_from_its_share_is_no_row_at_that_share(self):
        def off(name, _, row, its):
            if name == 'aspnet' and row in ('share25', 'share50'):
                its['loads'][0]['runs'][0]['server_share'] = 0.23 if row == 'share25' else 0.44
            if name == 'vtr' and row in ('share25', 'share75'):  # the width is a tenth of 25 %
                its['loads'][0]['runs'][0]['server_share'] = 0.22 if row == 'share25' else 0.71
        page, whole = self.run_it(MadeUp(self.folder, does=off))
        self.assertFalse(whole)
        self.assertRegex(page, r'  ASP\.NET Core, 25 % +4,000 ')
        self.assertRegex(page, r'  ASP\.NET Core, 50 % +not measured\n')
        self.assertRegex(page, r'  vtr, 25 % +not measured\n')
        self.assertRegex(page, r'  vtr, 75 % +18,000 ')
        self.assertIn('  ASP.NET Core, 50 % of its processors by HTTP/1.1, 50 % of its processors '
                      'by HTTPS: it used 44.0 % of them in the mean of the starts, at the rate '
                      'that was found for 50 %\n', page)

    def test_a_row_whose_rate_was_not_held_is_no_row_at_that_share(self):
        def behind(name, turn, row, its):
            if name == 'tokio' and row == 'share75' and turn == 3:
                its['loads'][0]['doubts'] = ['rate not held']
        page, whole = self.run_it(MadeUp(self.folder, does=behind))
        self.assertFalse(whole)
        self.assertRegex(page, r'  Tokio, 75 % +not measured\n')
        self.assertIn('  Tokio, 75 % of its processors by HTTP/1.1, 75 % of its processors by '
                      'HTTPS: in 1 of 10 starts the rate that was found for 75 % was not held\n',
                      page)

    def test_the_time_that_is_announced_is_that_of_the_starts_and_their_warm_ups(self):
        made = MadeUp(self.folder)
        names = list(RATES)
        os.makedirs(self.folder)
        made.cold = 200_000
        self.assertAlmostEqual(made.minutes(names), 93.5, delta=2)
        suite.keep_json(made.path('warm-up-aspnet.json'), {'seconds': 120})
        self.assertAlmostEqual(made.minutes(names), 110.5, delta=2)

    def test_a_start_begins_with_a_warm_up_by_all_ways_until_it_brings_nothing(self):
        def course(name, start, way, number):
            if name == 'aspnet' and way == 'https':  # which .NET compiles later
                return min(6000, 1000 + 1000 * number)
            return 5000
        made = MadeUp(self.folder, starts=2)
        made.course = course
        page, _ = self.run_it(made)
        for name, count in (('vtr', 4), ('aspnet', 9)):
            for way in ('http1', 'https'):  # both go on while one of them brings something
                self.assertEqual(sum(its[:3] == (name, 2, way) for its in made.pieces), count)
        for _, _, _, options in made.pieces:
            self.assertEqual(options[:4], ('--warm-up', '0', '--seconds', '8'))
        self.assertIn('until the server had gained less than 3 % in 24 s. That took: vtr 32 s, '
                      'Tokio 32 s, ASP.NET Core 72 s.', page)
        self.assertNotIn('STILL GETTING FASTER', page)
        self.assertLess(page.index('Times while each server uses 25'),
                        page.index('looked for on servers that had warmed up'))
        self.assertIn("ASP.NET Core's share also moves by itself", page)
        self.assertIn('requests a second by HTTP/1.1 after 72 s of warm-up,', self.said)
        self.assertFalse([name for name in os.listdir(self.folder) if name.startswith('warming')])

    def test_a_server_that_still_became_faster_is_named_beside_its_numbers(self):
        made = MadeUp(self.folder)
        made.course = lambda name, start, way, number: 5000 if (name, start) != (
            'aspnet', 3) else round(1000 * 1.05 ** number)
        page, whole = self.run_it(made)
        self.assertTrue(whole)
        line = ('ASP.NET Core WAS STILL GETTING FASTER when its warm-up ended, after 240 s of '
                'load, in 1 of 10 starts: it can do more than its numbers say.\n')
        self.assertIn(line, page)
        self.assertLess(page.index(line), page.index('Times by'))
        self.assertIn('ASP.NET Core 53 s in the mean (32 s to 240 s).', page)

    def test_warm_ups_on_a_busy_computer_are_counted(self):
        made = MadeUp(self.folder, starts=2)
        # A rate that ends with 1 has the tool wait: in the last piece here, or in the first.
        made.course = lambda name, start, way, number: 5001 if (name, start, number) in (
            ('vtr', 1, 3), ('tokio', 1, 0)) else 5000
        page, _ = self.run_it(made)
        self.assertIn('In 1 of 6 starts other programs were on the load tool\'s processors at the '
                      'end of that, so it may have ended too soon.\n', page)
        quiet_page, _ = self.run_it(MadeUp(self.folder + '-2', starts=1))
        self.assertNotIn('ended too soon', quiet_page)

    def test_a_warm_up_without_a_result_is_a_failure_with_its_reason(self):
        made = MadeUp(self.folder, starts=1)
        made.course = lambda name, start, way, number: None if (name, way, number) == (
            'vtr', 'https', 2) else 5000
        page, _ = self.run_it(made)
        self.assertIn('vtr is not in this comparison: in 1 of 1 starts while it warmed up by '
                      'HTTPS, there was no result: load: the sessions were used up.', page)

    def test_there_are_sessions_enough_for_the_fastest_server_and_the_same_for_all(self):
        made = MadeUp(self.folder)
        # Nobody knows it yet: the longest warm-up, a minute, 60,000 a second, 5 %, a fifth over.
        self.assertEqual(made.cold, 1_080_000)
        self.assertEqual(MadeUp(self.folder, division='2/2/4').cold, 2_160_000)
        made.warmth_of = {'vtr': {'seconds': 32, 'rates': [20_000, 40_000]}, 'tokio': None,
                          'aspnet': {'seconds': 104, 'rates': [2000, 8000]}}.get
        # Two warm-ups, two rows of 17 s at full load and seven of 12 s at half of it: 140 s.
        self.assertEqual(made.cold_of(list(RATES)), 340_000)
        self.assertEqual(made.cold_of(['aspnet']), 200_000)
        used = []
        made.one_start = lambda *_: used.append(made.cold)
        made.write_page = lambda: True
        with contextlib.redirect_stdout(io.StringIO()):
            made.run()
        self.assertEqual(set(used), {340_000})

    def test_the_orders_that_a_faster_server_has_written_are_told(self):
        def writes(name, turn, row, its):
            its['shop']['new_orders'] = {'vtr': 150_200, 'tokio': 180_400, 'aspnet': 40_000}[
                name] if row == 'https' else 7
        page, _ = self.run_it(MadeUp(self.folder, starts=1, does=writes))
        self.assertIn('Each start began with 200,000 orders in the database. Before its last row '
                      'its clients had made so many more: vtr 150,000, Tokio 180,000, ASP.NET Core '
                      '40,000. A', page)
        none, _ = self.run_it(MadeUp(self.folder + '-2', starts=1))
        self.assertNotIn('orders in the database', none)

    def test_five_starts_are_too_few_for_a_page_of_three_servers_and_six_are_enough(self):
        told = 'THE PAGE WILL NOT SAY WHO IS FASTER: that takes --starts 6 or more.'
        page, _ = self.run_it(MadeUp(self.folder, starts=5))
        self.assertEqual(page.splitlines()[0],
                         'No verdict on these servers: 5 and 5 starts: take 6 of each, in turns.')
        self.assertLess(self.said.index(told), self.said.index('starts, about'))
        page, _ = self.run_it(MadeUp(self.folder + '-6', starts=6))
        self.assertRegex(page.splitlines()[0], '^Tokio answers .* more requests a second than vtr')
        self.assertNotIn(told, self.said)

    def test_what_is_there_is_not_measured_again(self):
        self.run_it(MadeUp(self.folder, starts=2))
        again = MadeUp(self.folder, starts=2)
        again.look = lambda: self.fail('it looked, though it needs only the page')
        self.run_it(again)
        self.assertEqual(again.made, [])

    def test_a_start_that_was_broken_off_is_made_again_whole(self):
        def stop(name, turn, row, _):
            if (name, turn, row) == ('tokio', 0, 'https'):
                raise KeyboardInterrupt
        with self.assertRaises(KeyboardInterrupt), contextlib.redirect_stdout(io.StringIO()):
            MadeUp(self.folder, starts=1, does=stop).run()
        self.assertTrue(os.path.exists(os.path.join(self.folder, 'tokio-01-http1.json')))
        page, _ = self.run_it(again := MadeUp(self.folder, starts=1))
        self.assertEqual(again.made, ['tokio', 'aspnet'])
        self.assertEqual(sum(row.startswith('tokio') for _, row, _, _ in again.asked), 9)
        self.assertNotIn('not measured', page)

    def test_a_folder_with_shares_by_one_way_alone_is_refused(self):
        self.run_it(made := MadeUp(self.folder, starts=1))
        kept = suite.read_json(made.path('suite.json'))
        suite.keep_json(made.path('suite.json'), {**kept, 'format': 'vtr suite 1'})
        with self.assertRaisesRegex(suite.Cannot, 'Not the same: format'):
            MadeUp(self.folder, starts=1).run()

    def test_a_folder_of_another_measure_is_refused(self):
        self.run_it(MadeUp(self.folder, starts=1))
        for other, name in ((MadeUp(self.folder, starts=2), 'starts'),
                            (MadeUp(self.folder, starts=1, division='1/1/4'),
                             'processors of the load tool')):
            with self.assertRaisesRegex(suite.Cannot, 'Not the same: ' + name):
                other.run()
        changed = MadeUp(self.folder, starts=1)
        changed.programs['tokio'] = compare_test.__file__
        os.remove(changed.base('tokio', 0) + '.json')
        for refuses in (changed.run, changed.check_folder,
                        suite.Rows(self.folder, {'me': changed}).check_folder):
            with self.assertRaisesRegex(suite.Cannot, 'the program of tokio'):
                refuses()

    def test_a_folder_is_asked_without_a_trace(self):
        MadeUp(self.folder, starts=1).check_folder()
        self.assertFalse(os.path.exists(self.folder))
        self.run_it(MadeUp(self.folder, starts=1))
        whole = MadeUp(self.folder, starts=1)
        whole.programs['tokio'] = compare_test.__file__
        whole.check_folder()  # nothing is left to measure, so run() shows its page as well

    def test_a_folder_with_other_files_is_refused(self):
        os.makedirs(self.folder)
        with open(os.path.join(self.folder, 'mine.txt'), 'w', encoding='utf-8'):
            pass
        with self.assertRaisesRegex(suite.Cannot, 'other files'):
            MadeUp(self.folder).run()

    def test_a_turn_in_which_a_server_failed_is_repeated_once(self):
        fell = []

        def wrong(name, turn, row, its):
            if (name, turn, row) == ('tokio', 1, 'http1') and not fell:
                fell.append(row)
                its['loads'][0]['runs'][0]['went_wrong'] = 7
        made = MadeUp(self.folder, does=wrong)
        page, whole = self.run_it(made)
        self.assertEqual(made.made[-3:], ['aspnet', 'tokio', 'vtr'])
        self.assertEqual(len(made.made), 33)
        self.assertTrue(whole)
        self.assertTrue(page.startswith('Tokio answers'))
        self.assertIn('FAILED, 7 requests went wrong', self.said)
        self.assertTrue(os.path.exists(os.path.join(self.folder, 'failed/tokio-02.json')))
        # Who reads the page alone hears of it, and of no other server's.
        self.assertIn('of the last try: Tokio 2: 7 requests went wrong.\n', page)
        self.assertNotIn('last try', self.run_it(MadeUp(self.folder + '-well'))[0])

    LATE = ('it answered nothing by HTTP/3 in %d s; its last answers came 2.0 s after the end')

    @staticmethod
    def all_late(its):
        """A load whose answers all came after its end, as the load tool tells it."""
        load = its['loads'][0]
        load['asked'].update(protocol='HTTP/3', tls=True)
        load['runs'][0].update(right=2000, done_in_time=0, rest_seconds=2.02)
        load['runs'][0]['latency']['counts'] = [2000]

    def test_a_trial_in_which_nothing_was_answered_in_time_goes_on_without_that_server(self):
        def late(name, turn, row, its):
            if (name, row) == ('aspnet', 'h3'):
                self.all_late(its)
        more = {'starts': 1, 'ways': ('http1', 'h3'), 'row': suite_rows.ROWS['connections']}
        page, whole = self.run_it(MadeUpTrial(self.folder, does=late, **more))
        self.assertFalse(whole)
        self.assertIn('ASP.NET Core, start 1 of 1: FAILED, ' + self.LATE % 3, self.said)
        self.assertIn('in 1 of 1 starts ' + self.LATE % 3, page)
        self.assertRegex(page, r'\n  HTTP/3 +2\d,\d+ +3\d,\d+ +not measured ')
        again = MadeUpTrial(self.folder, **more)
        page, whole = self.run_it(again)
        self.assertTrue(whole)
        self.assertEqual(again.made, ['aspnet'])
        self.assertIn('of the last try: ASP.NET Core 1: ' + self.LATE % 3 + '.\n', page)

    def test_a_start_without_an_answer_in_time_that_was_kept_as_a_good_one_is_made_again(self):
        # As an earlier commit left it: the start's note says nothing.
        for kind, starts, made_again in ((MadeUpTrial, 1, ['tokio']),
                                         (MadeUp, 2, ['aspnet', 'tokio', 'vtr'])):
            folder = os.path.join(self.folder, kind.__name__)
            self.run_it(kind(folder, starts=starts, ways=('h3',)))
            file = os.path.join(folder, 'tokio-%02d-h3.json' % starts)
            its = suite.read_json(file)
            self.all_late(its)
            suite.keep_json(file, its)
            self.assertEqual(suite.read_json(file[:-8] + '.json')['failed'], '')
            again = kind(folder, starts=starts, ways=('h3',))
            again.check_folder()
            self.assertFalse(again.whole())
            page, whole = self.run_it(again)
            self.assertTrue(whole)
            self.assertEqual(again.made, made_again)
            self.assertIn('of the last try: Tokio %d: it answered nothing by HTTP/3 in ' % starts,
                          page)
            self.assertEqual(self.run_it(last := kind(folder, starts=starts, ways=('h3',))),
                             (page, True))
            self.assertEqual(last.made, [])

    def test_a_piece_of_a_warm_up_may_have_no_answer_by_one_way(self):
        its = compare_test.result(10)
        self.all_late(its)
        self.assertEqual(suite.ended_or_wrong(its['loads'][0]), '')
        self.assertIn('answered nothing', suite.load_failed(its))

    def test_a_load_on_fewer_connections_than_the_row_has_is_a_failed_start_and_says_so(self):
        its = compare_test.result(10)
        its['loads'][0]['asked'].update(protocol='HTTP/3', tls=True, connections=2000)
        first, *_ = its['loads'][0]['runs']
        first.update(went_wrong=23, not_open=0)
        self.assertEqual(suite.load_failed(its), '23 requests went wrong')
        first['not_open'] = 136
        self.assertEqual(suite.load_failed(its),
                         'before the load it took 1,864 of 2,000 connections by HTTP/3')
        first['went_wrong'] = 0
        self.assertIn('1,864 of 2,000', suite.load_failed(its))

    def test_a_server_that_fails_again_has_the_reason_and_the_others_their_verdict(self):
        def ends(name, turn, _, its):
            if name == 'tokio' and turn in (1, 4):
                its['loads'][0].update(ended='it was gone after 3 s', runs=[], failed=True)
        made = MadeUp(self.folder, does=ends)
        page, whole = self.run_it(made)
        self.assertFalse(whole)
        self.assertEqual(len(made.made), 36)
        self.assertTrue(page.startswith('vtr answers'))
        self.assertIn('Tokio is not in this comparison: in 2 of 10 starts it ended: it was gone '
                      'after 3 s.', page)
        # The same command does not try a third time.
        self.run_it(again := MadeUp(self.folder))
        self.assertEqual(again.made, [])

    def test_a_load_without_a_result_is_a_failure_with_the_last_words_of_the_tool(self):
        page, _ = self.run_it(MadeUp(self.folder, starts=1, does=lambda name, *_: (
            'no file' if name == 'vtr' else None)))
        self.assertIn('vtr is not in this comparison: in 1 of 1 starts there was no result: load: '
                      'something.', page)

    def test_each_server_is_measured_on_more_than_one_processor_too(self):
        page, whole = self.run_it(made := MadeUp(self.folder, starts=1, division='2/2/4'))
        self.assertEqual(made.made, ['vtr', 'tokio', 'aspnet'])
        self.assertTrue(whole)
        self.assertIn('Processors: the server on 0,2, the load tool on 4,6, the databases on '
                      '8,10,12,14. A server on 2 of them says nothing of one on more.', page)

    def test_a_way_that_a_server_does_not_speak_is_a_row_with_the_reason(self):
        self.addCleanup(setattr, suite.SERVERS['vtr'], 'speaks', suite.SERVERS['vtr'].speaks)
        suite.SERVERS['vtr'].speaks = ('http1', 'https')
        page, whole = self.run_it(MadeUp(self.folder, starts=1, ways=('http1', 'https', 'h3')))
        self.assertFalse(whole)
        self.assertIn("vtr, HTTP/3: vtr's shop does not speak HTTP/3 yet", page)
        self.assertRegex(page, r'HTTP/3 +not measured +38')

    def test_a_way_with_a_limit_is_asked_up_to_it_and_has_the_reason_past_it(self):
        def of(name, division):
            return MadeUp(os.path.join(self.folder, name), starts=1, division=division,
                          ways=('http1', 'h3'), row=suite_rows.Row(name, 'browse', 10_000))
        self.addCleanup(setattr, suite.SERVERS['vtr'], 'most', suite.SERVERS['vtr'].most)
        suite.SERVERS['vtr'].most = {'h3': 1}
        for name, division, why in (
                ('one', '1/1/2', ''),
                ('two', '2/2/4', "vtr's shop speaks HTTP/3 on 1 processor at most so far, and "
                                 'has 2 here')):
            page, whole = self.run_it(made := of(name, division))
            self.assertEqual((whole, 'vtr, HTTP/3: ' in page), (not why, bool(why)), name)
            self.assertIn(why, page)
            self.assertEqual(made.spoken('tokio'), ['http1', 'h3'])
            # A server that has it is waited for on its UDP port, whatever the row asks.
            self.assertEqual('h3' in made.speaks('vtr'), name != 'two')

    def test_the_page_says_to_a_stranger_what_was_asked_of_whom_and_how(self):
        page, _ = self.run_it(MadeUp(self.folder, starts=1, ways=tuple(suite_page.WAYS)))
        about = page[page.index('\nWhat was measured\n'):page.index('Requests a second at full')]
        for text in ('Servers: vtr, Tokio, ASP.NET Core.', 'vtr is the project that made this',
                     'Requests: a small web shop', 'The server had ', 'no network is in the',
                     'HTTPS is HTTP/1.1 with TLS; h2c is HTTP/2 without encryption',
                     'Full load: 64 connections, each of which asks again'):
            self.assertIn(text, about)
        self.assertIn('P50, P90 and P99 are the times within which 50, 90 and 99 of 100', page)
        self.assertNotIn('"too few"', page)
        self.assertEqual(set(suite_rows.WHAT), {row.scenario for row in suite_rows.ROWS.values()})

    def test_the_page_never_takes_the_load_tools_compiler_for_that_of_another_project(self):
        notes = {'vtr': {'compilers': []}, 'tokio': {'compilers': []}, 'aspnet': {}}

        def does(name, _turn, _row, its):
            its['server']['made_from'] = notes[name]
        page, _ = self.run_it(MadeUp(self.folder, starts=1, does=does))
        for text in ('vtr: GNU 14.2.0 -O2, ', 'Tokio: compiler not known, ',
                     'ASP.NET Core: compiler not known, '):
            self.assertIn('\n' + text, page)

    def test_a_time_with_too_few_requests_is_a_word_that_the_page_explains(self):
        def few(_name, _turn, row, its):
            if row.startswith('share25'):
                run = its['loads'][0]['runs'][0]
                run.update(asked=200, right=200, done_in_time=200)
                run['latency']['counts'] = [200]
        page, _ = self.run_it(MadeUp(self.folder, starts=1, does=few))
        self.assertRegex(page, r'  Tokio, 25 % .* that were asked +\S+ \S+ +\S+ \S+ +too few ')
        self.assertNotIn('too few requests in a run', page)  # compare.py's reason: wide, and twice
        self.assertIn('"too few": a run had fewer requests than such a time takes: ', page)
        self.assertIn('P99 takes 1,000', page)

    def test_a_time_that_is_the_load_tools_own_is_an_upper_limit_that_the_page_explains(self):
        def slow(name, _turn, row, its):  # tokio's P99 is twice as long, and mostly the tool's
            run = its['loads'][0]['runs'][0]
            if row.startswith('share25') and name == 'tokio':
                run['latency']['up_to_ns'] = [2 * run['latency']['up_to_ns'][0]]
                run['latency']['most_ns'] *= 2
                run['tool_late'] = compare_test.times(run['latency']['most_ns'] * 6 // 10, 1)
        page, _ = self.run_it(MadeUp(self.folder, starts=1, does=slow))
        self.assertRegex(page, r'  Tokio, 25 % [^<\n]*< \S+ \S+ +< \S+ \S+ +< ')
        self.assertRegex(page, r'  vtr, 25 % [^<\n]*\n')
        self.assertEqual(page.count(suite_page.compare.LIMIT), 1)

    def test_a_number_that_stands_apart_has_its_mark_beside_it_and_no_verdict(self):
        def of(name):
            return self.run_it(MadeUp(os.path.join(self.folder, name),
                                      row=suite_rows.ROWS[name]))[0]
        page = of('cached-queries')
        self.assertTrue(page.startswith('Tokio answers '), page[:200])  # than ASP.NET Core
        self.assertRegex(page, r'\n  HTTP/1\.1 +2\d,\d+ \(.*?\), NOT TO COMPARE +3\d,\d+ \([^,]+,')
        self.assertRegex(page, r'\n  vtr, NOT TO COMPARE, 25 % +6,000 ')
        self.assertRegex(page, r'\n  vtr, NOT TO COMPARE +12,000 ')
        self.assertIn("vtr's numbers are NOT TO COMPARE with the others': this test asks for a "
                      'cache library, and vtr has none yet.', page)
        self.assertEqual(page.count("no verdict: vtr's number is not one to compare"), 2)
        self.assertNotIn('NOT TO COMPARE', of('db'))

    def test_full_databases_take_the_verdict_away(self):
        def full(name, _, row, its):
            if name == 'tokio' and row == 'http1':
                its['loads'][0].update(full='databases')
                its['loads'][0]['runs'][0]['server_share'] = 0.6
        page, _ = self.run_it(MadeUp(self.folder, does=full))
        self.assertIn('with Tokio the databases were full, and the server had 40 % idle',
                      page.splitlines()[0])
        self.assertRegex(page, r'HTTP/1\.1 .*vtr: the server; Tokio: the databases were full')

    def test_a_rate_that_was_not_held_shows_both_numbers(self):
        def slower(name, _, row, its):
            if name == 'aspnet' and row == 'share75':
                run = its['loads'][0]['runs'][0]
                run['done_in_time'] = 9000 * 7
        page, _ = self.run_it(MadeUp(self.folder, starts=1, does=slower))
        self.assertIn('9,000 of 12,000 that were asked', page)

    def test_a_division_has_cores_of_its_own(self):
        self.assertEqual(suite.one_of_each_core({0, 1, 2, 5}, lambda i: i // 2), [0, 2, 5])
        whole = suite.Division(None, list(range(8)))
        self.assertEqual((whole.server, whole.tool, whole.databases),
                         ([0, 1], [2, 3], [4, 5, 6, 7]))
        for text, there in (('4/4/1', 8), ('1/2', 8), ('0/1/1', 8), ('a/1/1', 8), (None, 3)):
            with self.assertRaises(suite.Cannot):
                suite.Division(text, list(range(there)))

    def test_other_programs_are_waited_for_and_then_named(self):
        look = iter([(3.2, ['cc1plus']), (0.1, [])])
        real, suite.time.sleep = suite.time.sleep, lambda _: None
        self.addCleanup(setattr, suite.time, 'sleep', real)
        wait = suite_wait
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(wait(60, lambda: next(look)), '')
            self.assertEqual(wait(0, lambda: (3.2, ['cc1plus'])),
                             '3.2 processors of other programs (cc1plus)')

    def test_the_page_says_who_judged_a_server_and_only_for_the_sources_that_were_judged(self):
        sources = suite.built.sources('tokio')
        os.makedirs(self.folder)
        for its, says in ((sources, 'Judged by a reader on 2027-01-04: fair, by its guide.'),
                          ('others', 'NOT JUDGED as it is here: its sources have changed since a '
                           'reader judged it on 2027-01-04')):
            made = MadeUp(os.path.join(self.folder, its[:6]), starts=1)
            made.judged = os.path.join(self.folder, 'judged.json')
            suite.keep_json(made.judged, {'tokio': {
                'sources': its, 'settings': 'four of something',
                'judged': {'by': 'a reader', 'on': '2027-01-04', 'says': 'fair, by its guide.'}},
                'vtr': {'sources': suite.built.sources('vtr'), 'settings': 'its own',
                        'judged': {'by': 'one', 'on': '2027-01-05', 'commit': 'abc',
                                   'says': 'fair.', 'warts': ['It is slow on Mondays.']}}})
            page, _ = self.run_it(made)
            self.assertIn(says, page)
            self.assertIn("own authors, who made this page too\n  Is it a fair implementation? "
                          'Judged by one on 2027-01-05, at the commit abc: fair.\n'
                          '  - It is slow on Mondays.\n', page)
            self.assertIn('four of something', page)
            self.assertEqual('noted for sources that have changed' in page, its == 'others')
            self.assertEqual(page.count('NOT JUDGED: nobody has said yet'), 1)  # ASP.NET Core
            self.assertEqual(page.count('started with --connections 20\n'), 3)
            self.assertEqual(page.count("written by vtr's own authors"), 1)

    def test_the_settings_of_a_file_are_on_the_page_and_are_another_measure(self):
        file = os.path.join(self.temporary.name, 'settings.json')
        ours = {'arguments': ['--connections', '16', '--lent', '4'], 'environment': {'A': 'b'}}
        plain = {**suite.PLAIN, 'note': ''}
        words = [self.folder, '--division', '1/1/1', '--settings', file]
        its = suite.asked_for(words[:3]).division
        division = [its.server, its.tool, its.databases]

        def keep(**servers):
            suite.keep_json(file, {'division': division, 'servers': {
                **dict.fromkeys(suite.programs_of.LOOKED_FOR, plain), **servers}})
        keep(tokio={**ours, 'note': 'With 32 it was calmer.'}, vtr=plain, aspnet=plain)
        asked = suite.asked_for(words)
        self.assertEqual((asked.given['tokio'], asked.given['vtr']), (ours, suite.PLAIN))
        made = MadeUp(self.folder, starts=1)
        made.given, made.notes, made.tuned = asked.given, asked.notes, asked.tuned
        page, _ = self.run_it(made)
        self.assertNotIn('best settings', page)
        self.assertIn('  started with A=b --connections 16 --lent 4\n  With 32 it was calmer.\n',
                      page)
        with self.assertRaisesRegex(suite.Cannot, 'settings of the servers'):
            self.run_it(MadeUp(self.folder, starts=1))

        keep(tokio=plain, vtr=plain)
        with self.assertRaisesRegex(suite.Cannot, 'has no settings for aspnet: '):
            suite.asked_for(words)
        self.assertEqual(suite.asked_for([*words, '--servers', 'vtr']).given, {'vtr': suite.PLAIN})
        # Of a file from before TechEmpower's programs had numbers of their own. Tokio's has none.
        suite.keep_json(file, {'division': division, 'servers': dict.fromkeys(
            suite.SERVERS, plain)})
        with self.assertRaisesRegex(
                suite.Cannot, 'no settings for vtr-techempower, aspnet-techempower: '):
            suite.asked_for(words)
        suite.asked_for([*words, '--servers', 'tokio'])
        for wrong in ({'other': plain}, {'tokio': suite.PLAIN}, {'tokio': []},
                      {'tokio': {**plain, 'note': 3}},
                      {'tokio': {**plain, 'arguments': '--connections 16'}},
                      {'tokio': {**plain, 'environment': {'A': 1}}}):
            keep(**{'vtr': plain, 'aspnet': plain, **wrong})
            with self.assertRaisesRegex(suite.Cannot, 'is not a file of connections.py'):
                suite.asked_for(words)
        for wrong in ([], {'servers': {}}, {'division': division, 'servers': []}):
            suite.keep_json(file, wrong)
            with self.assertRaisesRegex(suite.Cannot, 'is not a file of connections.py'):
                suite.asked_for(words)

    def test_what_measures_on_windows_runs_at_normal_priority_and_a_trial_does_not(self):
        beside = suite.on_windows.beside
        for where, name in ((beside, 'at_normal_priority'), (suite, 'LOAD'),
                            (suite.programs_of, 'folder_on_windows')):
            self.addCleanup(setattr, where, name, getattr(where, name))
        suite.programs_of.folder_on_windows = lambda: '/there'
        with self.assertRaisesRegex(database.Missing, 'do not reach databases in WSL'):
            suite.asked_for([self.folder, '--windows'])
        note = os.path.join(self.temporary.name, 'place.json')  # as place.take() leaves one
        suite.keep_json(note, {'at': '192.0.2.7', 'address': '192.0.2.7', 'ports': None})
        os.environ[database.NOTE] = note
        self.addCleanup(os.environ.pop, database.NOTE)
        for asked_for in (suite.asked_for, connections.asked_for, suite_long.asked_for):
            for words, normal in ((['--windows'], True), ([], False),
                                  (['--windows', '--try'], False)):
                beside.at_normal_priority = not normal
                asked_for([self.folder, *words])
                self.assertIs(beside.at_normal_priority, normal, (asked_for.__module__, words))
        one = [self.folder, '--try', '--normal-priority', '--servers', 'tokio']
        suite.asked_for([*one, '--windows'])
        self.assertIs(beside.at_normal_priority, True)
        for words in (one, [*one[:-1], 'tokio,vtr', '--windows']):
            with self.assertRaisesRegex(suite.Cannot, 'for one server on Windows'):
                suite.asked_for(words)

    def test_the_page_says_at_which_priority_its_own_starts_ran(self):
        beside = suite.on_windows.beside
        self.addCleanup(setattr, beside, 'at_normal_priority', beside.at_normal_priority)
        for on_windows, normal, says in ((True, True, 1), (True, False, 0), (False, False, 0)):
            folder = os.path.join(self.folder, '%s-%s' % (on_windows, normal))
            for beside.at_normal_priority in (normal, not normal):  # the page made once more
                made = MadeUp(folder, starts=1)
                made.on_windows, made.strayed = on_windows, lambda shop: False
                page, _ = self.run_it(made)
                self.assertEqual(page.count(
                    "The servers and the load tool ran at Windows' normal priority: at a low one "
                    'Windows left them without a processor for up to half a second.'), says)

    def test_settings_that_were_found_on_other_processors_are_refused(self):
        file = os.path.join(self.temporary.name, 'settings.json')
        plain = {**suite.PLAIN, 'note': ''}
        suite.keep_json(file, {'division': [[90], [91], [92, 93]],
                               'servers': dict.fromkeys(suite.SERVERS, plain)})
        with self.assertRaisesRegex(suite.Cannot, r'on processors \[\[90\], \[91\], \[92, 93\]\], '
                                    r'and here they are on \[\[\d+\], \[\d+\], \[\d+\]\]'):
            suite.asked_for([self.folder, '--division', '1/1/1', '--settings', file])

    def test_the_garbage_collector_is_the_one_that_runs(self):
        os.makedirs(self.folder)
        program = os.path.join(self.folder, 'shop')
        frame = {'name': 'Microsoft.NETCore.App', 'version': '10.0.16'}
        for servers, processors, says in (
                (True, 2, 'the garbage collector for servers'),
                (True, 1, 'takes the one for workstations on one processor'),
                (False, 2, 'the garbage collector for workstations')):
            suite.keep_json(program + '.runtimeconfig.json', {'runtimeOptions': {
                'includedFrameworks': [frame], 'configProperties': {'System.GC.Server': servers}}})
            told = suite.collector_of(program, processors)
            self.assertTrue(told.endswith(says), told)
        self.assertEqual(suite.collector_of(os.path.join(self.folder, 'other'), 2), '')

    def test_a_database_without_the_work_is_a_failure(self):
        def lacks(name, _, row, its):
            if name == 'vtr' and row == 'https':
                its['loads'][0].update(failed=True, doubts=['the database does not have the work'])
        page, _ = self.run_it(MadeUp(self.folder, starts=1, does=lacks))
        self.assertIn('vtr is not in this comparison: in 1 of 1 starts the load tool found: the '
                      'database does not have the work.', page)

    def test_a_start_that_is_not_there_yet_is_named(self):
        made = MadeUp(self.folder, starts=2)
        self.run_it(made)
        os.remove(made.path('tokio-02.json'))
        self.assertIn('Tokio is not in this comparison: 1 of 2 starts; the same command goes on.',
                      '\n'.join(suite.suite_page.page(made.kept())))

    def test_the_times_are_those_by_tls_when_it_was_measured(self):
        page, _ = self.run_it(made := MadeUp(self.folder, starts=1))
        self.assertIn('\nTimes by HTTPS, all servers at the same rate, that at which the slowest '
                      'of them (ASP.NET Core) uses 75 % of its processors:\n', page)
        self.assertEqual(suite.suite_page.rates_by(['http1', 'h2c']), 'http1')
        self.assertTrue(made.asked)

    def test_programs_that_computed_meanwhile_are_named(self):
        suite.wait_for_quiet = lambda *_: '3.2 processors of other programs (cc1plus)'
        page, _ = self.run_it(MadeUp(self.folder, starts=1))
        self.assertIn('busy with other programs just before these starts: vtr 1: 3.2 processors of '
                      'other programs (cc1plus); Tokio 1:', page)

    def test_the_first_line_of_a_disturbed_measurement_says_that_it_is_worth_nothing(self):
        for each, first in ((9, 'Tokio answers'),
                            (10, 'THESE NUMBERS SAY NOTHING ABOUT THE SERVERS: in 30 of 270 runs')):
            def waited(name, turn, row, its, many=each):
                if row == 'http1' and turn < many:
                    its['loads'][0]['doubts'] = ['the tool stood in line']
            made = MadeUp(os.path.join(self.folder, str(each)), does=waited)
            page, _ = self.run_it(made)
            self.assertTrue(page.startswith(first), page[:200])

    def test_a_server_that_ends_its_connections_after_some_requests_is_named(self):
        def ends(name, _, row, its):
            if name == 'vtr' and row in ('http1', 'https'):
                run = its['loads'][0]['runs'][0]
                run.update(ended_in_time=300_000, new_connections=250)
        page, _ = self.run_it(MadeUp(self.folder, starts=1, does=ends))
        self.assertIn('vtr: by HTTP/1.1 its clients connected anew once in 1,200 requests, and '
                      'that is in its numbers.', page)
        self.assertRegex(page, 'vtr: by HTTPS .* requests, each time with a TLS handshake, and')
        self.assertEqual(page.count('connected anew'), 2)

    def test_names_that_are_unknown_or_twice_are_refused(self):
        for words in (['--servers', 'tokio,tokio'], ['--ways', 'http9'], ['--starts', '0'],
                      ['--program', 'vtr'], ['--division', '9/9/9'], ['--rows', 'me,nothing'],
                      ['--rows', 'many', '--ways', 'h2c']):
            with self.assertRaises(suite.Cannot):
                suite.asked_for([self.folder, *words])


class RowsTest(InAFolder):
    """The rows of suite_rows.py: what each asks, of which program, and into which folder."""

    def test_a_program_from_elsewhere_answers_the_rows_that_it_is_for(self):
        shop, tests = (os.path.join(self.temporary.name, name) for name in ('shop', 'tests'))
        for file in (shop, tests):
            with open(file, 'w', encoding='utf-8'):
                pass
        words = [self.folder, '--rows', 'me,db', '--servers', 'aspnet']
        one, both = ('--program', 'aspnet=' + shop), ('--program', 'aspnet-techempower=' + tests)
        for more, me, db in ((one, shop, None), (both, None, tests), (one + both, shop, tests)):
            made = suite.asked_for([*words, *more]).made
            for name, its in (('me', me), ('db', db)):
                self.assertEqual(made[name].elsewhere, ['aspnet'] if its else [])
                self.assertEqual(made[name].programs['aspnet'], its or os.path.join(
                    suite.ROOT, made[name].of['aspnet'].program))

    def test_each_row_asks_its_own_requests_of_its_own_program_in_its_own_folder(self):
        file = os.path.join(self.temporary.name, 'settings.json')
        given = {'arguments': ['--connections', '7'], 'environment': {'A': 'b'}}
        its = suite.asked_for([self.folder, '--division', '1/1/1']).division
        fewer = {'arguments': ['--connections', '5'], 'environment': {}}
        suite.keep_json(file, {'division': [its.server, its.tool, its.databases], 'servers': {
            **dict.fromkeys(suite.SERVERS, {**given, 'note': 'of the shop'}),
            **dict.fromkeys(suite.programs_of.LOOKED_FOR, {**fewer, 'note': 'of the tests'})}})
        made = suite.asked_for([self.folder, '--rows', 'db,at-once,many', '--division', '1/1/1',
                                '--ways', 'https,h2', '--settings', file]).made
        self.assertEqual([(each.folder, each.shared, each.ways) for each in made.values()], [
            (os.path.join(self.folder, name), self.folder, ways) for name, ways in (
                ('db', ['https', 'h2']), ('at-once', ['https', 'h2']), ('many', ['h2']))])
        self.assertEqual([os.path.basename(made['db'].programs[name]) for name in suite.SERVERS],
                         ['shop', 'techempower', 'techempower'])
        nothing = {'arguments': [], 'environment': {}}
        self.assertEqual(made['db'].given, {'vtr': fewer, 'tokio': nothing, 'aspnet': fewer})
        self.assertEqual(made['db'].notes, dict.fromkeys(('vtr', 'aspnet'), 'of the tests'))
        self.assertEqual(made['many'].notes, dict.fromkeys(suite.SERVERS, 'of the shop'))
        self.assertEqual(made['many'].given, dict.fromkeys(suite.SERVERS, given))
        options = {}
        for name, each in made.items():
            each.call_load = lambda shop, way, said, words, name=name: options.update(
                {name: ' '.join(words)})
            each.ask('tokio', None, 'h2', None, '--rate', '9')
        self.assertTrue(options['db'].startswith('--scenario db --connections 64 --runs 1'))
        self.assertTrue(options['at-once'].startswith(
            '--scenario browse --connections 8 --at-once 32 --runs'))
        self.assertTrue(options['many'].startswith('--scenario browse --connections 20000 --runs'))
        self.assertTrue(options['many'].endswith('--rate 9'))

    def test_a_lone_answer_is_measured_on_one_connection(self):
        made = suite.asked_for([self.folder, '--rows', 'one,plaintext', '--division', '1/1/1',
                                '--ways', 'https,h2']).made
        words = {}
        for name, each in made.items():
            each.call_load = lambda shop, way, said, options, name=name: words.update(
                {name: ' '.join(options)})
            each.ask('vtr', None, 'h2', None)
        self.assertTrue(words['one'].startswith('--scenario plaintext --connections 1 --runs'))
        self.assertTrue(words['plaintext'].startswith('--scenario plaintext --connections 64 '))

    def test_the_databases_have_the_settings_of_the_row(self):
        seen = []

        class Told(Exception):
            pass

        def measured(*given):
            seen.append(given[-1])
            raise Told
        self.addCleanup(setattr, suite, 'Measured', suite.Measured)
        self.addCleanup(os.sched_setaffinity, 0, os.sched_getaffinity(0))
        suite.Measured = measured
        for name in ('db', 'browse'):
            made = MadeUp(self.folder, row=suite_rows.ROWS[name])
            made.division.server = sorted(os.sched_getaffinity(0))[:1]
            with self.assertRaises(Told), suite.Suite.running(made, 'tokio'):
                pass
        self.assertEqual(seen, [database.TECHEMPOWER, {}])

        def waits_for(_, way, *__):
            seen.append((way, 'h3' in suite.conformance.without))
            raise Told
        suite.Measured, seen[:] = waits_for, []
        self.addCleanup(setattr, suite.SERVERS['vtr'], 'most', suite.SERVERS['vtr'].most)
        suite.SERVERS['vtr'].most = {'h3': 1}
        for processors in (1, 2):  # with such a limit it opens no UDP port on two
            made.division.server = processors * sorted(os.sched_getaffinity(0))[:1]
            with self.assertRaises(Told), suite.Suite.running(made, 'vtr'):
                pass
        self.assertEqual(seen, [('h3', False), ('http1', True)])

    def test_what_a_server_said_is_there_when_its_start_has_ended(self):
        logs = {'server.log': 'no connection for an order\n', 'memcached.log': 'full\n',
                'postgres.log': '14:05 LOG:  a checkpoint\n14:06 FATAL:  too many clients\n'}
        stopped = []

        class Made(suite.Measured):
            def __init__(self, *_):  # noqa: super().__init__ is left out
                self.data = types.SimpleNamespace(sockets=folder, logs=lambda: [
                    os.path.join(folder, name) for name in ('postgres.log', 'memcached.log')])

            def start(self):
                for name, text in logs.items():
                    with open(os.path.join(folder, name), 'w', encoding='utf-8') as f:
                        f.write(text)

            def stop(self):
                stopped.append(os.listdir(folder))
                for name in stopped[-1]:
                    os.remove(os.path.join(folder, name))
        folder = os.path.join(self.folder, 'sockets')
        os.makedirs(folder)
        self.addCleanup(setattr, suite, 'Measured', suite.Measured)
        self.addCleanup(os.sched_setaffinity, 0, os.sched_getaffinity(0))
        suite.Measured = Made
        made = MadeUp(self.folder)
        made.division.server = made.division.tool = sorted(os.sched_getaffinity(0))[:1]
        for _ in range(2):
            with self.assertRaises(suite.Cannot), suite.Suite.running(made, 'tokio'):
                raise suite.Cannot('1 requests went wrong')
        with open(made.path('said-tokio.txt'), encoding='utf-8') as f:
            lines = f.read().splitlines()
        self.assertEqual([line for line in lines if not line.startswith('== ')], 2 * [
            'no connection for an order', '14:06 FATAL:  too many clients', 'full', ''])
        self.assertEqual(len(stopped), 2)
        logs.clear()  # one that says nothing leaves nothing
        with suite.Suite.running(made, 'aspnet'):
            pass
        self.assertFalse(os.path.exists(made.path('said-aspnet.txt')))

    def test_each_of_vtrs_programs_is_looked_for_in_the_tree_that_it_is_built_in(self):
        for row in ('me', 'db'):
            its = suite.programs_of.of_row('vtr', suite_rows.ROWS[row].scenario)
            asked = []

            def run(words, asked=asked, **_):
                asked.append(words)
                return types.SimpleNamespace(stdout='ninja: no work to do.')
            self.addCleanup(setattr, suite.built, 'subprocess', suite.built.subprocess)
            self.addCleanup(setattr, suite, 'ROOT', suite.ROOT)
            suite.built.subprocess, suite.ROOT = types.SimpleNamespace(run=run), self.folder
            why = suite.stale('vtr', its)
            self.assertEqual(why, '%s is not there: %s' % (its.program, its.target))
            os.makedirs(os.path.join(self.folder, its.program))
            self.assertEqual(suite.stale('vtr', its), '')
            tree = os.path.join(self.folder, *its.program.split('/')[:2])
            self.assertEqual(asked, [['ninja', '-C', tree, '-n', 'vtr/shop/shop']])

    def test_a_program_that_is_gone_is_built_though_its_note_is_there(self):
        self.addCleanup(setattr, suite, 'ROOT', suite.ROOT)
        suite.ROOT = self.folder
        for name in ('tokio', 'aspnet'):
            its = suite.program_of(name, 'browse', False)
            program = os.path.join(self.folder, its.program)
            os.makedirs(os.path.dirname(program))
            with open(program, 'w', encoding='utf-8'):
                pass
            suite.built.note(program, name, suite.built.sources(name))
            self.assertEqual(suite.stale(name, its), '')
            os.remove(program)
            self.assertEqual(suite.stale(name, its),
                             '%s is not there: %s' % (program, its.target))

    def test_there_is_a_session_for_each_request_that_takes_one(self):
        def cold(name):
            return MadeUp(self.folder, row=suite_rows.ROWS[name]).cold
        self.assertEqual(cold('browse'), 1_080_000)
        self.assertEqual(cold('logout'), 3_600_000)  # 300 s of 10,000 a second, a fifth over
        self.assertEqual(cold('db'), database.COLD)

    def test_a_call_that_a_server_lacks_is_a_row_with_the_reason(self):
        self.addCleanup(setattr, suite.SERVERS['vtr'], 'lacks', suite.SERVERS['vtr'].lacks)
        suite.SERVERS['vtr'].lacks = ('fortunes',)
        page, whole = self.run_it(made := MadeUp(self.folder, starts=1,
                                                 row=suite_rows.ROWS['fortunes']))
        self.assertFalse(whole)
        self.assertEqual(made.made, ['tokio', 'aspnet'])
        self.assertIn("vtr is not in this comparison: vtr's shop has no /fortunes yet.", page)
        self.assertIn('(`fortunes` by HTTP/1.1, 64 connections, one start of each server.)', page)

    def test_rows_of_one_part_share_what_the_contract_says_of_a_server(self):
        notes = {}
        for name in ('me', 'at-once', 'db'):
            made = MadeUp(os.path.join(self.folder, name), row=suite_rows.ROWS[name],
                          shared=self.folder)
            made.begin()
            notes[name] = made.conformance_note('vtr')
        self.assertEqual(notes['me'], notes['at-once'])
        self.assertNotEqual(notes['me'], notes['db'])
        self.assertEqual(os.path.dirname(notes['me']), self.folder)
        other = MadeUp(os.path.join(self.folder, 'x'), ways=('http1',), shared=self.folder,
                       row=suite_rows.ROWS['me'])
        other.begin()
        self.assertNotEqual(other.conformance_note('vtr'), notes['me'])

    def test_a_row_that_cannot_begin_leaves_the_others_and_the_page_has_all(self):
        def of(name):
            return MadeUp(os.path.join(self.folder, name), starts=1, shared=self.folder,
                          row=suite_rows.ROWS[name])
        os.makedirs(os.path.join(self.folder, 'me'))
        with open(os.path.join(self.folder, 'me', 'mine.txt'), 'w', encoding='utf-8'):
            pass
        rows = suite.Rows(self.folder, {name: of(name) for name in ('me', 'many', 'at-once')})
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertFalse(rows.run())
        with open(os.path.join(self.folder, 'page.txt'), encoding='utf-8') as f:
            page = f.read()
        self.assertIn('me was not measured: ', page)
        self.assertIn('  (`browse` by HTTP/1.1, 20,000 connections, one start of each server.)',
                      page)
        self.assertIn('8 connections with 32 at once on each, one', page)
        shutil.rmtree(os.path.join(self.folder, 'me'))
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertTrue(suite.Rows(self.folder, {name: of(name) for name in rows.made}).run())

    def test_among_several_rows_only_one_with_a_fault_is_printed_whole(self):
        def fails(name, turn, row, its):
            if name == 'tokio' and row == 'h2':
                its['loads'][0].update(doubts=['the database does not have the work'], failed=True)

        def of(name, folder, does=None):
            return MadeUpTrial(os.path.join(self.folder, folder, name), 1, does=does,
                               ways=('http1', 'h2'), row=suite_rows.ROWS[name])

        def printed(folder, made):
            with contextlib.redirect_stdout(io.StringIO()) as said:
                suite.Rows(os.path.join(self.folder, folder), made).run()
            for its in made.values():
                self.assertIn('The page is in %s.\n' % its.path('page.txt'), said.getvalue())
            return said.getvalue().count('\nWhat was measured\n')
        self.assertEqual(printed('a', {name: of(name, 'a') for name in ('me', 'db')}), 0)
        self.assertEqual(printed('b', {'me': of('me', 'b', fails), 'db': of('db', 'b')}), 1)
        self.assertEqual(printed('c', {'me': of('me', 'c')}), 1)

    def test_a_trial_counts_the_shares_by_each_way_in_its_time(self):
        made = MadeUpTrial(self.folder, 1, ways=tuple(suite_page.WAYS))
        # Three starts took 148 s on a busy PC: 10 s to begin, and 5 + 1 + 3 * 5 loads each.
        self.assertAlmostEqual(made.minutes(made.servers), 2.6, delta=0.01)

    def test_a_trial_goes_the_whole_path_with_loads_of_a_second(self):
        def busy(name, turn, row, its):
            its['loads'][0].update(doubts=['the tool stood in line', 'not warmed up'])
            its['loads'][0]['runs'][0]['server_share'] = 0.01  # nobody looked for the rates
            if name == 'vtr' and row == 'h2' and not works:
                its['loads'][0].update(doubts=['the database does not have the work'], failed=True)
        for works, name, seconds in ((True, 'me', 1), (False, 'me', 1), (True, 'connections', 3),
                                     (True, 'many', 12)):
            made = MadeUpTrial(tempfile.mkdtemp(dir=self.temporary.name), starts=1, does=busy,
                               ways=('http1', 'h2'), row=suite_rows.ROWS[name])
            page, whole = self.run_it(made)
            self.assertEqual(whole, works)
            self.assertEqual(made.made, ['vtr', 'tokio', 'aspnet'])  # not again after a failure
            self.assertEqual({each[-1] for each in made.asked}, {seconds})
            self.assertEqual({each[2] for each in made.asked}, {0, 20, 40, 60})
            self.assertEqual(len(made.pieces), 6)
            self.assertEqual({options[3] for *_, options in made.pieces}, {'2'})
            self.assertTrue(page.startswith('A TRIAL (--try), '), page[:99])
            self.assertIn('its loads were short', page)
            self.assertNotIn('SAY NOTHING', page)
            self.assertIn('Times at the placeholders for 25, 50 and 75 %', page)
            self.assertNotIn('Times while each server uses 25', page)
            self.assertNotIn('Each start began with full load', page)
            self.assertNotIn('had warmed up', page)
            self.assertEqual('the database does not have the work' in page, not works)
        self.assertTrue(suite.Trial.conforms(made, 'vtr') == '')

    def test_a_trial_looks_for_the_rates_by_one_way_on_a_server_that_warmed_up(self):
        made = TrialThatLooks(self.folder, starts=1, ways=('http1', 'h2c'))
        # The second one still gets faster after four pieces, and after five it is enough.
        made.course = lambda name, start, way, number: 5000 + 1000 * number * (name == 'tokio')
        made.slow = 'aspnet'
        page, whole = self.run_it(made)
        self.assertTrue(whole)
        self.assertEqual(made.looked, [('http1', '50', '2', '2'), ('h2c', '50', '2', '2'),
                                       ('http1', '50', '2', '2')])
        for line in ('  50 %: 750\n', '  50 %: 650\n', '  50 %: no rate was found: too slow\n'):
            self.assertEqual(self.said.count(line), 1, line)
        self.assertEqual({rate for name, _, rate, _ in made.asked if name == 'aspnet'},
                         {0, 20, 40, 60})
        # A start for the rates and one for the rows, in which one piece is enough.
        self.assertEqual(made.made, ['vtr', 'tokio', 'aspnet'] * 2)
        warmed = collections.Counter((name, start) for name, start, *_ in made.pieces)
        self.assertEqual(sorted(count // 2 for count in warmed.values()), [1, 1, 1, 4, 4, 5])
        self.assertEqual({options[3] for *_, options in made.pieces}, {'2'})
        # What was found is asked by that way, and for the rest what each server holds.
        self.assertEqual([(row, rate) for name, row, rate, _ in made.asked
                          if name == 'tokio' and rate], [
            ('tokio-01-common', 60), *(('tokio-01-share%d-%s' % (share, way), rate)
                                       for way, rates in (('http1', (20, 40, 60)),
                                                          ('h2c', (20, 650, 60)))
                                       for share, rate in zip((25, 50, 75), rates, strict=True))])
        self.assertEqual(json.dumps(suite.read_json(made.path('found-vtr.json'))),
                         '{"50": 750}')
        again = TrialThatLooks(self.folder, starts=1, ways=('http1', 'h2c'))
        again.rates_of('vtr')
        self.assertEqual(again.looked, [])
        # No answer at all is a fault, on a busy computer too.
        made = TrialThatLooks(self.folder + '-gone', starts=1, ways=('http1', 'h2c'))
        made.gone = 'h2c'
        page, whole = self.run_it(made)
        self.assertFalse(whole)
        self.assertIn('the rates of tokio by h2c were not found', page)

    def test_a_trial_looks_for_the_rates_of_each_program_once(self):
        made = suite.asked_for([self.folder, '--try', '--rows', 'me,buy,db,json,connections']).made
        self.assertEqual([name for name, its in made.items() if its.searches], ['me', 'db'])
        self.assertTrue(suite.asked_for([self.folder, '--try']).searches)

    def test_a_trial_of_two_starts_waits_for_nobody_and_has_the_page_of_several(self):
        def busy(*_, **__):
            raise suite.lock.Busy('another program')
        waited = []
        suite.lock.measuring, suite.wait_for_quiet = busy, lambda *at: waited.append(at) or ''
        fails = [('tokio', 1)]

        def does(name, turn, row, its):
            if (name, turn) in fails:
                its['loads'][0].update(doubts=['the database does not have the work'], failed=True)
        made = MadeUpTrial(self.folder, 2, does=does)
        page, whole = self.run_it(made)
        self.assertFalse(whole)
        self.assertEqual(made.made, ['vtr', 'tokio', 'aspnet', 'aspnet', 'tokio', 'vtr'])
        self.assertEqual(set(waited), {(0,)})
        fails.clear()
        again = MadeUpTrial(self.folder, 2)
        page, whole = self.run_it(again)
        self.assertTrue(whole)
        self.assertEqual(again.made, ['tokio'])
        self.assertIn('2 starts of each server in turns', page)
        # A measurement does wait.
        with self.assertRaises(suite.lock.Busy):
            self.run_it(MadeUp(self.folder + '-measured', 2))
        self.assertEqual(suite.asked_for([self.folder, '--try', '--starts', '2']).starts, 2)
        self.assertEqual([suite.asked_for([self.folder, *words]).starts for words in (
            (), ('--try',))], [10, 1])

    def test_what_a_server_is_known_not_to_have_is_no_fault_of_a_trial(self):
        self.addCleanup(setattr, suite.SERVERS['vtr'], 'speaks', suite.SERVERS['vtr'].speaks)
        suite.SERVERS['vtr'].speaks = ('http1',)
        for name, ways in (('one', ('http1', 'h2')), ('none', ('h2',))):
            page, whole = self.run_it(MadeUpTrial(os.path.join(self.folder, name), 1, ways=ways))
            self.assertTrue(whole)
            self.assertIn("vtr's shop does not speak HTTP/2 yet", page)

    def test_the_next_trial_makes_a_start_again_that_failed(self):
        def fails(name, turn, row, its):
            if name == 'tokio' and row == 'h2':
                its['loads'][0].update(doubts=['the database does not have the work'], failed=True)
        ways = ('http1', 'h2')
        self.assertFalse(self.run_it(MadeUpTrial(self.folder, 1, does=fails, ways=ways))[1])
        again = MadeUpTrial(self.folder, 1, ways=ways)
        self.assertTrue(self.run_it(again)[1])
        self.assertEqual(again.made, ['tokio'])

    def test_a_trial_and_a_measurement_are_never_in_one_folder(self):
        made = suite.asked_for([self.folder, '--try', '--rows', 'all']).made
        self.assertEqual(list(made), list(suite_rows.ROWS))
        self.assertEqual({(type(each), each.starts) for each in made.values()},
                         {(suite.Trial, 1)})
        self.run_it(MadeUpTrial(self.folder, starts=1))
        with self.assertRaisesRegex(suite.Cannot, 'Not the same: a trial'):
            self.run_it(MadeUp(self.folder, starts=1))

    def test_a_warm_up_has_no_more_connections_than_usual(self):
        for name, fewer in (('many', ('--connections', '64')), ('at-once', ())):
            made = MadeUp(os.path.join(self.folder, name), starts=1, row=suite_rows.ROWS[name])
            self.run_it(made)
            self.assertEqual({options[6:] for *_, options in made.pieces}, {fewer})

    def test_a_server_whose_rates_are_not_found_leaves_the_others(self):
        class Gone(MadeUp):
            def rates_of(self, name):
                if name == 'vtr':
                    raise suite.Cannot('it gave no answer\nand more')
                return super().rates_of(name)
        page, whole = self.run_it(made := Gone(self.folder, starts=1))
        self.assertFalse(whole)
        self.assertEqual(made.made, ['tokio', 'aspnet'])
        self.assertIn('vtr is not in this comparison: it gave no answer.\n', page)
        self.assertTrue(self.run_it(again := MadeUp(self.folder, starts=1))[1])
        self.assertEqual(again.made, ['vtr'])

    def test_what_has_to_be_mended_is_said_before_the_first_row(self):
        made = {name: MadeUp(os.path.join(self.folder, name), starts=1) for name in ('me', 'db')}

        def refuse():
            raise suite.Cannot('build it again')
        made['db'].look = refuse
        with self.assertRaisesRegex(suite.Cannot, 'build it again'):
            suite.Rows(self.folder, made).run()
        self.assertEqual(made['me'].made, [])


suite_wait = suite.wait_for_quiet

if __name__ == '__main__':
    unittest.main()
