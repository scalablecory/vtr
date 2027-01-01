#!/usr/bin/env python3
"""../../suite_check.py with a server and a load tool that are made up: when a cell works, what is
tried again after a server ended, and what the table says. No server and no database runs.

Usage: suite_check_test.py
"""
import contextlib
import io
import os
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
import types
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, '../..')]
import check_rows  # noqa: E402
import compare_test  # noqa: E402
import database  # noqa: E402
import on_hyperv  # noqa: E402
import on_windows  # noqa: E402
import programs  # noqa: E402
import share_cell  # noqa: E402
import suite  # noqa: E402
import suite_check  # noqa: E402
import suite_rows  # noqa: E402

LANE = [0, 2], [12, 14]


def right():
    """A file of the load tool with all that a cell needs."""
    out = compare_test.result([500])
    out['began'] = out['shop']['began'] = '2027-01-05T10:00:30Z'
    for each in out['loads'][0]['runs']:
        each.update(server_share=0.5, databases_share=0.1, server_memory=1000)
    for load in out['loads']:  # the load tool leaves out what was not asked for (result.cpp)
        load['asked'] = {name: its for name, its in load['asked'].items() if its is not None}
        load['asked']['connections'] = check_rows.CONNECTIONS
    return out


class MadeUp(suite_check.Part):
    """`dies` has the calls, by their number, after which the server is gone; `refuses` the starts
    that fail. `does` makes the call, or leaves the result out. `warms` is the result of each piece
    of a warm-up."""
    warms = right()

    def __init__(self, folder, name='tokio', dies=(), refuses=(), does=None):
        super().__init__(folder, name, {}, *LANE)
        self.dies, self.refuses, self.does = dies, refuses, does
        self.starts, self.calls, self.programs = [], [], []
        self.made.running, self.made.call_load = self.running, self.call_load
        self.warmed, self.rates = [], []  # of each piece of a warm-up: the call, and what it gave
        self.made.until_warm = lambda piece: self.rates.extend(piece() for _ in range(2))

    @contextlib.contextmanager
    def running(self, _):
        self.starts.append((self.made.division.server, len(self.calls)))
        self.programs.append((os.path.basename(self.made.programs[self.name]),
                              self.made.of[self.name].postgres))
        if len(self.starts) in self.refuses:
            raise database.Missing('the port is taken\nby whom')
        yield types.SimpleNamespace(server=types.SimpleNamespace(
            pid=os.getpid(), poll=lambda: 1 if len(self.calls) in self.dies else None))

    def call_load(self, _, way, said, options, patience):
        if options[options.index('--seconds') + 1] == '8':  # a piece of a warm-up
            self.warmed.append((way, options))
            suite.keep_json(options[-1], self.warms)
            return
        self.calls.append((way, options[1]))
        said.write('Warming up.\nload: 127.0.0.1:2000%d has no such page\nIt needs a server.\n' %
                   len(self.calls))
        if self.does:
            self.does(options[-1])
        else:
            suite.keep_json(options[-1], right())


class Test(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix='suite-check-test-')
        self.addCleanup(folder.cleanup)
        self.folder = folder.name
        self.addCleanup(setattr, suite.processors, 'strays', suite.processors.strays)
        self.away = []
        suite.processors.strays = lambda pid, given: self.away

    def fault(self, change, shares=False):
        file = right()
        change(file['loads'][0])
        return suite_check.fault_of(file, shares)

    def test_a_cell_needs_right_answers_times_processors_and_memory(self):
        self.assertEqual(self.fault(lambda load: None), '')

        def run(**what):
            return self.fault(lambda load: load['runs'][0].update(what))
        self.assertEqual(run(went_wrong=3), '3 requests went wrong')
        self.assertEqual(run(went_wrong=3, not_open=0), '3 requests went wrong')
        self.assertEqual(run(went_wrong=3, not_open=1),
                         'before the load it took %d of %d connections by HTTP/1.1'
                         % (check_rows.CONNECTIONS - 1, check_rows.CONNECTIONS))
        self.assertRegex(run(right=0, done_in_time=0),
                         r'^it answered nothing by HTTP/1\.1 in \d+ s$')
        self.assertRegex(run(done_in_time=0, rest_seconds=0.96),
                         r'^it answered nothing .*; its last answers came 1\.0 s after the end$')
        self.assertEqual({name: row.seconds for name, row in suite_check.ROWS.items()
                          if row.seconds != 1}, {'connections': 3, 'many': 12})
        self.assertEqual(run(latency={'up_to_ns': [], 'counts': [], 'most_ns': 0}),
                         'no P50, P90 and P99')
        for what, said in (('server_share', 'server share'), ('server_memory', 'server memory'),
                           ('databases_share', 'databases share')):
            self.assertEqual(run(**{what: None}), 'the load tool does not say: ' + said)
        file = right()
        file['loads'][0]['runs'][0]['databases_share'] = None
        self.assertEqual(suite_check.fault_of(file, False, stores=False), '')
        self.assertEqual(self.fault(lambda load: load.update(runs=[])), 'no run ended')
        self.assertEqual(self.fault(lambda load: load.update(missing='no such rate')),
                         'no such rate')
        self.assertEqual(self.fault(lambda load: load.update(ended='the server is gone')),
                         'it ended: the server is gone')

    def test_a_busy_computer_is_no_fault_and_a_broken_rule_is_one(self):
        self.assertEqual(self.fault(lambda load: load.update(doubts=[
            'the tool stood in line', 'not warmed up', 'the tool stood still'])), '')
        for doubt in ('the server broke a rule', 'at most 1 at once on a connection',
                      'connections ended with an error'):
            self.assertEqual(self.fault(lambda load, doubt=doubt: load.update(
                doubts=['the tool stood still', doubt])), doubt)
        self.assertEqual(self.fault(lambda load: load.update(
            failed=True, doubts=['the database does not have the work'])),
                         'the database does not have the work')

    def test_the_shares_are_tried_by_each_way(self):
        self.assertEqual(tuple(suite_check.ROWS['shares'].ways), tuple(suite_check.WAYS))

    def test_the_shares_are_all_three(self):
        file = right()
        file['loads'] = [{**file['loads'][0], 'asked': {'server_cpu': share}}
                         for share in (25, 50, 75)]
        self.assertEqual(suite_check.fault_of(file, True), '')
        file['loads'].pop()
        self.assertEqual(suite_check.fault_of(file, True), 'not each share was measured')

    def test_after_the_server_ended_a_new_one_gets_the_cells_that_are_left(self):
        part = MadeUp(self.folder, dies=(2,))
        part.run(['me', 'two'], ['http1', 'h2', 'h3'])
        self.assertEqual([way for way, _ in part.calls], ['http1', 'h2', 'h3'] * 2)
        self.assertEqual(part.starts, [([0], 0), ([0], 2), ([0, 2], 3)])
        self.assertEqual(part.cells, {
            'me http1': '', 'me h2': 'the server ended: after its last answer', 'me h3': '',
            'two http1': '', 'two h2': '', 'two h3': ''})
        self.assertEqual(suite.read_json(part.file), part.cells)

    def test_the_most_connections_come_last_whatever_was_typed(self):
        part = MadeUp(self.folder)
        part.run(['many', 'me'], ['http1'])
        self.assertEqual([scenario for _, scenario in part.calls], ['me', 'browse'])

    def test_a_server_that_does_not_start_is_the_reason_of_each_cell(self):
        part = MadeUp(self.folder, refuses=(1,))
        part.run(['me', 'two'], ['h2'])
        self.assertEqual(part.cells, {'me h2': 'it did not start: the port is taken',
                                      'two h2': ''})
        part = MadeUp(self.folder, dies=(1,), refuses=(2,))
        part.run(['me', 'buy'], ['h2'])
        self.assertEqual(part.cells['buy h2'], 'it did not start: the port is taken')

    def test_a_machine_that_another_run_has_is_asked_for_once(self):
        part = MadeUp(self.folder)
        with mock.patch.object(part, 'start', side_effect=suite.on_hyperv.InUse(
                'vtr-test is in use since 12:41 (process 7)')) as start:
            part.run(['me', 'two', 'buy'], ['h2'])
        self.assertEqual(start.call_count, 1)
        self.assertEqual(part.cells, dict.fromkeys(
            ('me h2', 'two h2', 'buy h2'),
            'it did not start: vtr-test is in use since 12:41 (process 7)'))

    def test_a_load_without_a_result_or_an_end_gives_its_reason(self):
        part = MadeUp(self.folder, does=lambda file: None)
        part.run(['me'], ['h2'])
        self.assertEqual(part.cells['me h2'], 'it has no such page')

        part = MadeUp(self.folder, does=lambda file: suite.keep_json(file, {'format': '?'}))
        part.run(['me'], ['h2'])
        self.assertIn('tokio-me-h2.json', part.cells['me h2'])

        def hang(file):
            raise subprocess.TimeoutExpired('load', 1)
        part = MadeUp(self.folder, does=hang)
        part.run(['me'], ['h2'])
        self.assertEqual(part.cells['me h2'], 'the load tool did not end within 90 s')

    def test_a_result_of_an_earlier_run_is_not_taken_for_this_one(self):
        MadeUp(self.folder).run(['me'], ['h2'])
        part = MadeUp(self.folder, does=lambda file: None)
        self.assertEqual(part.cells, {'me h2': ''})
        part.run(['me'], ['h2'])
        self.assertEqual(part.cells, {'me h2': 'it has no such page'})

    def test_a_thread_outside_its_processors_is_told(self):
        self.away = [7]
        part = MadeUp(self.folder)
        part.run(['me'], ['h2'])
        self.assertEqual(part.cells['me h2'], 'a thread of the server left its processors')

    def test_the_table_has_a_place_for_each_cell_and_a_reason_once(self):
        why = "vtr's shop does not speak h2c yet"
        cells = {'vtr': {'me http1': '', 'me h2c': why, 'buy h2c': why},
                 'tokio': {'me http1': '', 'me h2c': '', 'buy http1': '', 'buy h2c': 'no answer'}}
        lines, good = suite_check.table_of(cells, ['vtr', 'tokio'], ['me', 'buy'],
                                           ['http1', 'h2c'])
        self.assertFalse(good)
        self.assertEqual(lines[0], 'WHAT WORKS: 4 of 8 cells are ok, 0 in part, 0 open, 3 faults, '
                                   '1 never tried.')
        first = next(i for i, line in enumerate(lines) if line.startswith('me '))
        self.assertEqual([line.replace('|', '').split() for line in lines[first:]], [
            ['me', 'ok', '1)', 'ok', 'ok'], ['buy', '?', '1)', 'ok', '2)'], [],
            ['1)', 'vtr:', *why.split()], ['2)', 'Tokio:', 'no', 'answer']])
        cells = {'tokio': {'me http1': ''}}
        self.assertTrue(suite_check.table_of(cells, ['tokio'], ['me'], ['http1'])[1])
        cells = {'tokio': {}}
        self.assertFalse(suite_check.table_of(cells, ['tokio'], ['me'], ['http1'])[1])

    def test_what_a_server_is_known_not_to_have_is_told_and_is_no_fault(self):
        why = suite_check.YET + "vtr's shop does not speak h2c yet"
        cells = {'vtr': {'me http1': '', 'me h2c': why}}
        lines, good = suite_check.table_of(cells, ['vtr'], ['me'], ['http1', 'h2c'])
        self.assertTrue(good)
        self.assertEqual(lines[0],
                         'WHAT WORKS: 1 of 1 cells are ok, 0 in part, 0 open, 0 faults.')
        self.assertEqual((lines[-3].split()[-2:], lines[-1]), (['ok', '-1)'], '1) vtr: ' + why))

    def test_a_share_that_a_server_cannot_use_is_a_result_and_is_not_tried_again(self):
        def full(file):
            its = right()
            load = its['loads'][0]
            load['doubts'] = []
            its['loads'] = [{**load, 'asked': {**load['asked'], 'server_cpu': share},
                             **({'runs': [], 'missing': 'not reached: at most 33.2 %'}
                                if share > 25 else {})} for share in (25, 50, 75)]
            suite.keep_json(file, its)
        part = MadeUp(self.folder, does=full)
        part.run(['shares'], ['h2'])
        why = '1 of 3: not reached: 50 and 75 %, at most 33.2 %'
        self.assertEqual((part.cells, len(part.calls)), ({'shares h2': why}, 1))
        lines, good = suite_check.table_of({'tokio': part.cells}, ['tokio'], ['shares'], ['h2'])
        self.assertTrue(good)
        self.assertEqual(lines[0],
                         'WHAT WORKS: 0 of 1 cells are ok, 1 in part, 0 open, 0 faults.')
        at = lines.index('1) Tokio: ' + why)
        self.assertTrue(lines[at - 2].endswith(' | 1 of 3 1)'), lines[at - 2])
        self.assertTrue(lines[at - 3].endswith(' |        h2'), lines[at - 3])  # as wide as that
        # Of the way to a machine the page says whose limit that is, and of no other.
        of_the_way = "The way to the machine was full: that is a limit of Hyper-V's network"
        self.assertNotIn(of_the_way, '\n'.join(lines))
        lines, good = suite_check.table_of(
            {'tokio': {'shares h2': '2 of 3: not reached: 75 %, the way to the machine was full '
                                    "(Windows' processor 5 spent 98 % on the network)"}},
            ['tokio'], ['shares'], ['h2'])
        self.assertTrue(good)
        self.assertIn(', 1 in part, 0 open, 0 faults', lines[0])
        self.assertIn('\n\n' + of_the_way, '\n'.join(lines))
        of_nobody = 'Nobody was full: no core of the machine was full, and nobody knows yet where'
        self.assertNotIn(of_nobody, '\n'.join(lines))
        lines, good = suite_check.table_of(
            {'tokio': {'shares h2': '1 of 3: not reached: 50 and 75 %, nobody was full: at most '
                                    '42.9 % of 4 processors'}}, ['tokio'], ['shares'], ['h2'])
        self.assertTrue(good)
        self.assertIn(', 1 in part, 0 open, 0 faults', lines[0])
        self.assertIn('\n\n' + of_nobody, '\n'.join(lines))
        self.assertNotIn(of_the_way, '\n'.join(lines))
        # Nor when another share is looked for once more.
        def at_first(file):
            full(file)
            its = suite.read_json(file)
            if len(part.calls) == 1:
                its['loads'][0].update(missing='it was held up')
            else:
                its['loads'] = its['loads'][:1]
            suite.keep_json(file, its)
        part = MadeUp(tempfile.mkdtemp(dir=self.folder), does=at_first)
        part.run(['shares'], ['h2'])
        self.assertEqual((part.cells['shares h2'], len(part.calls)), (why, 2))
        # Its other faults are not hidden by it.
        part = MadeUp(self.folder, does=full)
        part.made.strayed = lambda _: True
        part.run(['shares'], ['h2'])
        self.assertEqual(part.cells, {'shares h2': 'a thread of the server left its processors'})

    def test_a_row_of_some_ways_has_no_cell_for_the_others(self):
        part = MadeUp(self.folder)
        part.run(['many'], ['http1', 'h2c', 'h2'])
        self.assertEqual(part.cells, {'many http1': '', 'many h2': ''})
        lines, good = suite_check.table_of({'tokio': part.cells}, ['tokio'], ['many'],
                                           ['http1', 'h2c', 'h2'])
        self.assertTrue(good)
        self.assertTrue(lines[0].startswith('WHAT WORKS: 2 of 2 cells are ok, 0 '), lines[0])
        self.assertTrue(lines[-1].endswith('ok     -    ok'), lines[-1])

    def test_a_share_that_other_programs_were_in_the_way_of_is_tried_once_more(self):
        def busy(file):
            its = right()
            load = its['loads'][0]
            if len(part.calls) in waits:
                load['missing'] = 'it was held up'
            if row == 'shares':
                its['loads'] = [{**load, 'asked': {**load['asked'], 'server_cpu': share}}
                                for share in (25, 50, 75)]
            suite.keep_json(file, its)
        for row, waits, why, calls in (('shares', (1,), '', 2), ('shares', (), '', 1),
                                       ('shares', (1, 2, 3), 'it was held up', 2),
                                       ('me', (1,), 'it was held up', 1)):
            part = MadeUp(tempfile.mkdtemp(dir=self.folder), does=busy)
            part.run([row], ['h2'])
            self.assertEqual((part.cells[row + ' h2'], len(part.calls)), (why, calls))

    def missing_its_mark(self, row, *looks):
        """A cell whose load tool, call after call, gives for each share (or 0) what it measured, or
        None: as it was asked. The cell's text, and the shares that each call looked for."""
        asked = []

        def measure(file):
            its = right()
            load = its['loads'][0]
            its['loads'] = []
            for share in asked[-1] or [0]:
                used, *doubts = looks[len(asked) - 1].get(share) or [share / 100 or 0.5]
                its['loads'].append({**load, 'doubts': ['a thread of the server was full', *doubts],
                                     'asked': {**load['asked'], 'rate': 1000,
                                               **({'server_cpu': share, 'seconds': 4}
                                                  if share else {})},
                                     'runs': [{**load['runs'][0], 'server_share': used}]})
            suite.keep_json(file, its)
        part = MadeUp(tempfile.mkdtemp(dir=self.folder), does=measure)
        call = part.made.call_load

        def noted(shop, way, said, options, patience):
            if options[options.index('--seconds') + 1] != '8':
                asked.append([int(share) for share in options[options.index(
                    '--server-cpu') + 1].split(',')] if '--server-cpu' in options else [])
            call(shop, way, said, options, patience)
        part.made.call_load = noted
        part.run([row], ['h2'])
        return part.cells[row + ' h2'], asked

    def test_a_share_that_missed_its_mark_is_looked_for_once_more_and_else_a_fault(self):
        off = [0.924, 'not the share asked for']
        # The two that were right are not looked for again.
        self.assertEqual(self.missing_its_mark('shares', {75: off}, {}), ('', [[25, 50, 75], [75]]))
        self.assertEqual(self.missing_its_mark('shares', {25: off, 75: off}, {25: off}),
                         ('25 % was asked for and 92.4 % measured', [[25, 50, 75], [25, 75]]))
        stood = [*off, 'the tool stood still']
        self.assertEqual(self.missing_its_mark('shares', {25: stood}, {25: stood})[0],
                         '25 % was asked for and 92.4 % measured, the load tool itself stood still')
        both = self.missing_its_mark('shares', {25: off, 75: off}, {
            25: [0.3, 'not the share asked for'],
            75: [1.0, 'rate not held', 'not the share asked for', 'the tool stood in line']})[0]
        self.assertEqual(both, '25 % was asked for and 30.0 % measured; 75 % was asked for and '
                               '100.0 % measured, 1,000 requests a second were asked for and 1,250 '
                               "answered, other programs ran on the load tool's processors")

    def test_before_a_share_is_looked_for_again_the_server_is_warmed_up_and_it_lasts_longer(self):
        seen, longer = [], []

        def misses(file):
            its = right()
            its['loads'] = [{**its['loads'][0], 'doubts': ['not the share asked for'],
                             'asked': {**its['loads'][0]['asked'], 'server_cpu': share}}
                            for share in (25, 50, 75)]
            suite.keep_json(file, its)

        def tried(row):
            part = MadeUp(tempfile.mkdtemp(dir=self.folder), does=misses)
            call = part.made.call_load

            def noted(shop, way, said, options, patience):
                longer.append('--seconds-at-most' in options and
                              options[options.index('--seconds-at-most') + 1])
                seen.append((options[options.index('--seconds') + 1], '--server-cpu' in options,
                             len(part.warmed), patience))
                call(shop, way, said, options, patience)
            part.made.call_load = noted
            part.run([row], ['h2'])
            return part
        part = tried('shares')
        # The search for one share again: 2 of two seconds at full load, 14 looks as long and 2 of
        # eight, 8 and 5 more of these for an uneven server, the run of up to 20, and two seconds
        # from one to the next.
        again = 2 * 2 + 3 * (22 * 2 + 7 * 8 + 20) + 2 * (2 + 3 * (22 + 7 + 1))
        # And twice the search for one share anew, with 128 and with 512 connections.
        again += 2 * (1 + 2 * 2 + 14 * 2 + 2 * 8 + 2 * (2 + 14 + 2))
        self.assertEqual(longer, [False, False, False, '20'])
        self.assertEqual(seen, [('1', True, 0, 299), ('8', False, 0, 90), ('8', False, 1, 90),
                                ('4', True, 2, again)])
        way, options = part.warmed[0]
        self.assertEqual((way, options[:2]), ('h2', ['--scenario', 'me']))
        done = right()['loads'][0]['runs'][0]['done_in_time']
        self.assertEqual(part.rates, [(done / 8, False)] * 2)
        self.assertEqual([name for name in os.listdir(part.folder) if 'warm-up' in name],
                         ['tokio-shares-h2-warm-up.txt'])
        seen.clear()
        self.assertEqual((tried('me').warmed, len(seen)), ([], 1))

    def test_a_warm_up_without_a_run_leaves_the_first_reason(self):
        self.addCleanup(setattr, MadeUp, 'warms', MadeUp.warms)
        MadeUp.warms = {**right(), 'loads': [{**right()['loads'][0], 'runs': []}]}
        self.assertEqual(self.missing_its_mark('shares', {75: [0.924, 'not the share asked for']}),
                         ('75 % was asked for and 92.4 % measured', [[25, 50, 75]]))

    def test_a_rate_that_was_not_held_is_asked_once_more_and_else_a_fault(self):
        slow = [0.5, 'rate not held']
        self.assertEqual(self.missing_its_mark('me-rate', {0: slow}, {}), ('', [[], []]))
        self.assertEqual(self.missing_its_mark('me-rate', {0: slow}, {0: slow}), (
            '1,000 requests a second were asked for and 500 answered', [[], []]))
        self.assertEqual(self.missing_its_mark('shares', {50: slow}, {50: slow}), (
            'at 50 % 1,000 requests a second were asked for and 1,250 answered',
            [[25, 50, 75], [50]]))

    def test_the_page_says_how_long_the_second_run_at_a_share_was(self):
        def measure(file):  # 50 % misses at first, and then takes 17 s
            its = right()
            load, again = its['loads'][0], len(part.calls) == 2
            its['loads'] = [
                {**load, 'doubts': [] if again or share != 50 else ['not the share asked for'],
                 'asked': {**load['asked'], 'server_cpu': share, 'seconds': 17 if again else 1}}
                for share in ((50,) if again else (25, 50, 75))]
            suite.keep_json(file, its)
        part = MadeUp(self.folder, does=measure)
        part.run(['shares'], ['h2'])
        self.assertEqual(part.cells['shares h2'], '')
        lines, good = suite_check.table_of({'tokio': part.cells}, ['tokio'], ['shares'], ['h2'])
        self.assertTrue(good)
        self.assertIn('Tokio, shares, h2: 50 %: 50.0 (1 s), 50.0 (17 s)', lines)
        self.assertIn('Tokio: nobody knows how far; 0 of its 3 shares open', lines)
        part = MadeUp(self.folder, does=lambda file: None)  # tried again, without a second run
        part.run(['shares'], ['h2'])
        self.assertEqual(list(suite.read_json(part.file)), ['shares h2'])

    def moving(self, name, first, second, moves, row='shares', way='h2'):
        """The cell of a server that used `first` percent at 75 in the first try and `second` in one
        of 20 s, and whose share moves by so many points."""
        def measure(file):
            its = right()
            load, again = its['loads'][0], len(part.calls) == 2
            its['loads'] = [{**load, 'asked': {**load['asked'], 'server_cpu': share,
                                               'seconds': 20 if again else 1},
                             'doubts': ['not the share asked for'] if abs(used - share) > 5 else [],
                             'runs': [{**load['runs'][0], 'server_share': used / 100}],
                             **({'share_moves': moves / 100} if again else {})}
                            for share, used in ({75: second} if again else
                                                {25: 25, 50: 50, 75: first}).items()]
            suite.keep_json(file, its)
        part = MadeUp(self.folder, name, does=measure)
        part.run([row], [way])
        return part.cells['%s %s' % (row, way)]

    def test_a_share_that_moves_by_itself_is_open_whether_it_missed_or_hit(self):
        for second, measured in ((82.4, '82.4 %'), (74.8, '74.8 %')):
            why = self.moving('tokio', 88.1, second, 9.5)
            self.assertTrue(why.startswith('open: 75 % was asked for and ' + measured), why)
            cells = {'tokio': suite.read_json(suite_check.cells_file(self.folder, 'tokio', False))}
            lines, good = suite_check.table_of(cells, ['tokio'], ['shares'], ['h2'])
            self.assertTrue(good)
            self.assertEqual(lines[0],
                             'WHAT WORKS: 0 of 1 cells are ok, 0 in part, 1 open, 0 faults.')
            self.assertIn('Tokio, shares, h2: 75 %%: 88.1 (1 s), %.1f (20 s), moves by 9.5' %
                          second, lines)
            self.assertIn('Tokio: up to 9.5 at 75 % (shares, h2); 1 of its 3 shares open', lines)
        self.assertEqual(self.moving('tokio', 88.1, 77, 2), '')

    def test_a_miss_that_the_movement_does_not_explain_is_a_fault_and_is_told_with_it(self):
        why = self.moving('tokio', 88.1, 92.4, 9.5)
        self.assertEqual(why, '75 % was asked for and 92.4 % measured (in 20 s; the share moves by '
                              'up to 9.5 points from one second to the next)')
        cells = {'tokio': suite.read_json(suite_check.cells_file(self.folder, 'tokio', False))}
        lines, good = suite_check.table_of(cells, ['tokio'], ['shares'], ['h2'])
        self.assertFalse(good)
        self.assertEqual(lines[0], 'WHAT WORKS: 0 of 1 cells are ok, 0 in part, 0 open, 1 faults.')

    def test_too_many_open_shares_of_programs_are_no_pass_and_those_of_a_machine_are(self):
        self.addCleanup(suite.SERVERS.pop, suite.take_machine())

        def good(name, *many):
            cells = {name: {}}
            for way, count in zip(suite_check.WAYS, many, strict=False):
                cells[name].update({'shares ' + way: 'open: it moves', 'shares %s, moved' % way: {
                    'open': count, 'by': 0.1, 'at': 75}})
            ways = list(suite_check.WAYS)[:len(many)]
            return suite_check.table_of(cells, [name], ['shares'], ways)
        self.assertTrue(good('tokio', 3, 2)[1])
        lines, passed = good('tokio', 3, 3)
        self.assertFalse(passed)
        self.assertIn('Of the programs, 6 of 6 shares are open. With more than 5 this check is no '
                      'pass:', lines)
        lines, passed = good('hyperv', 3, 3)
        self.assertTrue(passed)
        self.assertTrue(any(line.startswith('vtr on Hyper-V: up to 10.0 at 75 % (shares, ') and
                            line.endswith('; 6 of its 6 shares open') for line in lines), lines)

    def test_an_open_cell_is_asked_again_in_another_folder_by_the_command_on_the_page(self):
        for what, instead in (('stale_of', lambda *_: []), ('run_parts', lambda *_: True),
                              ('lanes', lambda *_, **__: ([[0, 2]], [4]))):
            self.addCleanup(setattr, suite_check, what, getattr(suite_check, what))
            setattr(suite_check, what, instead)
        self.addCleanup(setattr, sys, 'argv', sys.argv)
        self.addCleanup(signal.signal, signal.SIGTERM, signal.getsignal(signal.SIGTERM))
        self.moving('tokio', 88.1, 82.4, 9.5, way='h3')
        self.moving('tokio', 88.1, 82.4, 9.5)
        self.moving('vtr', 88.1, 77, 2)

        def page(*argv):
            sys.argv = list(argv)
            with contextlib.redirect_stdout(io.StringIO()) as said:
                status = suite_check.main()
            return status, [line for line in said.getvalue().splitlines()
                            if line.startswith('python3 ')]
        program = os.path.join(self.folder, 'a shop')
        with open(program, 'w', encoding='ascii'):
            pass
        again = self.folder + '-again'
        self.addCleanup(shutil.rmtree, again, ignore_errors=True)
        status, commands = page('suite_check.py', self.folder, '--servers', 'vtr,tokio', '--rows',
                                'shares', '--ways', 'h2', '--program', 'tokio=' + program)
        self.assertEqual((status, len(commands)), (0, 1))
        words = shlex.split(commands[0])
        self.assertEqual(os.path.realpath(words[1]), os.path.realpath(suite_check.__file__))
        self.assertEqual(os.path.abspath(words[2]), again)
        self.assertEqual(words[3:], ['--servers', 'tokio', '--rows', 'shares', '--ways', 'h2',
                                     '--program', 'tokio=' + program])
        # It is a command that this program takes; nothing was tried there yet.
        self.assertEqual(page(*words[1:]), (1, []))
        self.assertTrue(os.path.exists(os.path.join(again, 'page.txt')))

    def test_nobody_is_told_to_ask_an_open_cell_of_a_machine_again(self):
        self.addCleanup(suite.SERVERS.pop, suite.take_machine())
        said = types.SimpleNamespace(folder=self.folder, windows=True, databases='vtr-databases',
                                     program=[])
        for name in ('hyperv', 'tokio'):
            suite.keep_json(suite_check.cells_file(self.folder, name, True),
                            {'shares h2': 'open: it moves', 'shares h3': ''})
        self.assertEqual(suite_check.ask_again(said, ['hyperv'], ['shares'], ['h2', 'h3']), [])
        lines = suite_check.ask_again(said, ['tokio'], ['shares'], ['h2', 'h3'])
        self.assertTrue(lines[-1].endswith(' --servers tokio --rows shares --ways h2 --windows '
                                           '--databases vtr-databases'), lines[-1])

    def test_a_fault_of_the_check_itself_ends_no_other_cell(self):
        def strange(file):
            its = right()
            if len(part.calls) == 2:
                del its['loads'][0]['doubts'], its['loads'][0]['report']
            suite.keep_json(file, its)
        part = MadeUp(self.folder, does=strange)
        self.addCleanup(setattr, suite_check.readable, 'read', suite_check.readable.read)
        suite_check.readable.read = suite.read_json  # which takes a file with a hole
        with contextlib.redirect_stderr(io.StringIO()) as said:
            part.run(['me', 'two'], ['http1', 'h2', 'h3'])
        self.assertIn('Traceback', said.getvalue())
        self.assertEqual(part.cells, {
            'me http1': '', 'me h2': "the check itself failed: KeyError('doubts')", 'me h3': '',
            'two http1': '', 'two h2': '', 'two h3': ''})
        self.assertEqual(len(part.starts), 2)  # the server went on

    def test_a_start_that_breaks_leaves_the_others_their_turn_and_is_told_at_the_end(self):
        part = MadeUp(self.folder)
        running = part.made.running

        @contextlib.contextmanager
        def ends_badly(name):
            with running(name) as shop:
                yield shop
            if len(part.starts) == 1:
                raise suite.Cannot('the databases did not end')
        part.made.running = ends_badly
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertRaisesRegex(suite.Cannot, 'did not end', part.run, ['me', 'two'], ['h2'])
        self.assertEqual(part.cells, {'me h2': '', 'two h2': ''})
        part = MadeUp(self.folder)

        @contextlib.contextmanager
        def silent(_):
            raise OSError
            yield  # what makes it a generator
        part.made.running = silent
        with contextlib.redirect_stderr(io.StringIO()):
            part.run(['me'], ['h2'])
        self.assertEqual(part.cells['me h2'], 'it did not start: OSError()')

    def test_a_cell_that_was_never_tried_is_no_pass_for_the_status_either(self):
        for what, instead in (('stale_of', lambda *_: []), ('run_parts', lambda *_: whole),
                              ('lanes', lambda *_, **__: ([[0, 2]], [4]))):
            self.addCleanup(setattr, suite_check, what, getattr(suite_check, what))
            setattr(suite_check, what, instead)
        self.addCleanup(setattr, sys, 'argv', sys.argv)
        self.addCleanup(signal.signal, signal.SIGTERM, signal.getsignal(signal.SIGTERM))
        suite.keep_json(suite_check.cells_file(self.folder, 'tokio', False),
                        {'me h2': '', 'buy h2': ''})
        never = '%d cells that were asked for were NEVER TRIED (?), so this check is no pass.'
        for rows, ways, whole, status in (('me,buy', 'h2', True, 0), ('me,buy', 'h2', False, 1),
                                          ('me,buy', 'h2,h3', True, 1), ('me,db', 'h2', True, 1)):
            sys.argv = ['suite_check.py', self.folder, '--servers', 'tokio', '--rows', rows,
                        '--ways', ways]
            with contextlib.redirect_stdout(io.StringIO()) as said:
                self.assertEqual(suite_check.main(), status, (rows, ways, whole))
            many = {'me,buy h2,h3': 2, 'me,db h2': 1}.get(rows + ' ' + ways)
            self.assertEqual('NEVER TRIED' in said.getvalue(), bool(many))
            if many:
                self.assertIn(never % many, said.getvalue())

    def test_a_rate_that_was_not_held_is_told_where_no_share_was_asked_for(self):
        load = right()['loads'][0]
        self.assertNotIn('server_cpu', load['asked'])  # as the load tool writes it
        load.update(doubts=['rate not held'], asked={**load['asked'], 'rate': 1000})
        self.assertEqual(suite_check.missed_by(load),
                         '1,000 requests a second were asked for and 500 answered')

    def test_techempowers_rows_have_a_start_of_their_own_program(self):
        part = MadeUp(self.folder)
        part.run(['me', 'db', 'buy', 'json'], ['h2'])
        self.assertEqual([scenario for _, scenario in part.calls], ['me', 'buy', 'json', 'db'])
        self.assertEqual(part.programs, [('shop', {}), ('techempower', database.TECHEMPOWER)])
        self.assertEqual(part.made.given, {'tokio': {'arguments': [], 'environment': {}}})

    def test_a_call_that_a_server_lacks_is_said_and_not_tried(self):
        part = MadeUp(self.folder, 'vtr')
        lacks = suite.SERVERS['vtr'].lacks
        self.addCleanup(setattr, suite.SERVERS['vtr'], 'lacks', lacks)
        suite.SERVERS['vtr'].lacks = ('json',)
        part.run(['json', 'json-rate', 'db'], ['http1'])
        self.assertEqual(part.cells, dict.fromkeys(
            ('json http1', 'json-rate http1'),
            suite_check.YET + "vtr's shop has no /json yet") | {'db http1': ''})
        self.assertEqual(len(part.calls), 1)

    def test_a_row_past_a_ways_limit_is_said_and_not_tried(self):
        part = MadeUp(self.folder, 'vtr')
        self.addCleanup(setattr, suite.SERVERS['vtr'], 'most', suite.SERVERS['vtr'].most)
        suite.SERVERS['vtr'].most = {'h3': 1}
        part.run(['browse', 'connections', 'two'], ['h3'])
        self.assertEqual({cell: why.removeprefix(suite_check.YET)
                          for cell, why in part.cells.items()}, {
            'browse h3': '',
            'connections h3': '',
            'two h3': "vtr's shop speaks HTTP/3 on 1 processor at most so far, and has 2 here"})
        self.assertEqual(len(part.calls), 2)

    def test_a_request_that_never_had_its_answer_is_a_fault_and_a_late_one_is_not(self):
        def ends(**how):
            def does(file):
                its = right()
                its['loads'][0]['runs'][0].update(**how)
                suite.keep_json(file, its)
            part = MadeUp(self.folder, does=does)
            part.run(['many'], ['http1'])
            return suite_check.table_of({'tokio': part.cells}, ['tokio'], ['many'], ['http1'])
        lines, good = ends(unanswered=21, asked=20_000)
        self.assertFalse(good)
        self.assertTrue(lines[0].startswith('WHAT WORKS: 0 of 1 cells are ok, '), lines[0])
        self.assertEqual((lines[-3].split()[-1], lines[-1]),
                         ('1)', '1) Tokio: 21 of 20,000 requests never had an answer'))
        self.assertTrue(ends(rest_seconds=12.5)[1])
        # As report.cpp says it (add_silent): one that takes only so many looks like a slow one.
        self.assertEqual(self.fault(lambda load: load.update(
            runs=[{**load['runs'][0], 'unanswered': 8620}],
            report='P50\n6,027 of the 10,000 connections never had an answer: the')),
                         '6,027 of the 10,000 connections never had an answer')
        self.away = [7]
        self.assertTrue(ends()[0][-1].endswith('a thread of the server left its processors'))

    def test_each_row_of_the_suite_is_tried(self):
        asked = {**suite_rows.ROWS, 'more': suite_rows.Row('more', 'buy', connections=30_000)}
        rows = check_rows.rows_of(asked)
        self.assertLessEqual(set(asked), set(rows))
        for name, its in asked.items():
            self.assertEqual((rows[name].options, rows[name].ways), (its.options(32), its.ways))
        self.assertEqual([name for name, row in rows.items() if row.on == 1][-3:],
                         ['connections', 'many', 'more'])

    def test_what_is_not_of_the_sources_that_are_there_is_named(self):
        for name in ('not_built', 'stale'):
            self.addCleanup(setattr, suite, name, getattr(suite, name))
        suite.not_built = lambda program: ''
        suite.stale = lambda name, its: '' if its.name == 'aspnet' else its.name
        self.assertEqual(suite_check.stale_of(['tokio', 'aspnet'], ['me', 'db', 'json']),
                         ['tokio', 'tokio-techempower', 'aspnet-techempower'])
        self.assertEqual(suite_check.stale_of(['tokio', 'aspnet'], ['me'], {'tokio': 'x'}), [])
        self.assertEqual(suite_check.stale_of(['tokio'], ['me', 'db'], {'tokio': 'x'}),
                         ['tokio-techempower'])
        suite.not_built = lambda program: 'build the load tool'
        self.assertEqual(suite_check.stale_of(['aspnet'], ['me']), ['build the load tool'])

    def test_windows_has_a_table_of_its_own_and_linux_keeps_its_cells(self):
        linux = MadeUp(self.folder, does=lambda file: None)
        linux.run(['me'], ['h2'])
        self.assertEqual(linux.cells['me h2'], 'it has no such page')

        self.addCleanup(setattr, suite, 'LOAD', suite.LOAD)
        for row in suite_check.ROWS.values():
            self.addCleanup(setattr, row, 'asked', row.asked)
        self.addCleanup(setattr, programs, 'folder_on_windows', programs.folder_on_windows)
        programs.folder_on_windows = lambda: '/there'
        suite_check.take_windows()
        self.assertIn('10000', suite_check.ROWS['many'].options)
        self.assertIn('2000', suite_check.ROWS['connections'].options)
        part = MadeUp(self.folder)
        part.made.take(suite_rows.ROWS['many'])
        self.assertEqual(part.made.row.connections, 10_000)
        self.assertTrue(part.made.programs['tokio'].endswith('shop.exe'))
        self.assertEqual(part.cells, {})
        part.made.strayed = lambda shop: False
        part.run(['me'], ['h2'])
        self.assertEqual(part.cells, {'me h2': ''})
        self.assertEqual(suite.read_json(linux.file), linux.cells)
        lines, _ = suite_check.tables_of(self.folder, windows=True)
        self.assertEqual(sum(line.startswith('WHAT WORKS') for line in lines), 2)
        self.assertLess(lines.index('ON LINUX'), lines.index('ON WINDOWS'))

    def test_a_machine_has_a_column_beside_those_of_windows(self):
        self.addCleanup(setattr, suite, 'LOAD', suite.LOAD)
        suite.LOAD = on_windows.LOAD
        self.assertEqual(suite.take_machine(), 'hyperv')
        self.addCleanup(suite.SERVERS.pop, 'hyperv')

        def unseen(file):
            its = right()
            for run in its['loads'][0]['runs']:
                run.update(server_memory=None)
            suite.keep_json(file, its)
        part = MadeUp(self.folder, 'hyperv', does=unseen)
        part.made.strayed = lambda shop: False
        part.run(['me', 'two', 'two-rate'], ['http1', 'h3'])
        self.assertEqual(part.cells, {
            'me http1': '', 'me h3': '', 'two http1': '', 'two h3': '', 'two-rate http1': '',
            'two-rate h3': ''})
        shop = suite.AsMachine(on_hyperv.Here(['x']), types.SimpleNamespace(
            databases=[0], server=[0]), None, [])
        shop.server = types.SimpleNamespace(address=lambda name: 'at' + name)
        self.assertEqual(shop.address('h2c'), ['http://at--listen-h2c', '--http2', '--elsewhere'])
        # The load tool's guard lets no datagram to a machine without this word.
        self.assertIn('--h3-to-machine', shop.address('h3'))
        self.assertNotIn('--h3-to-machine', shop.address('h2') + shop.address('http1'))
        self.assertEqual(suite.take_machine(['a', 'command']), 'machine')
        self.addCleanup(suite.SERVERS.pop, 'machine')
        part = MadeUp(self.folder, 'machine', does=unseen)
        part.made.strayed = lambda shop: False
        part.run(['me'], ['h2', 'h3'])
        self.assertEqual(part.cells, {
            'me h2': '',
            'me h3': suite_check.YET + 'Windows reaches a machine in WSL by TCP alone'})
        os.remove(suite_check.cells_file(self.folder, 'machine', True))
        self.assertEqual(len(part.starts), 1)

        def titles():
            lines, good = suite_check.tables_of(self.folder, True, 'hyperv')
            self.assertFalse(good)  # most cells were not tried
            self.assertNotIn('ON LINUX', lines)
            self.assertIn('Hyper-V chooses the processors of its machine: no number of it is to be '
                          'compared. The machine is an image', '\n'.join(lines))
            self.assertIn(suite_check.COUNTED[1], lines)
            return next(line for line in lines if 'vtr on Hyper-V' in line).replace('|', '').split()
        self.assertEqual(titles(), 'vtr on Hyper-V'.split())
        lines, _ = suite_check.tables_of(self.folder, True, 'hyperv')  # its row, by its own name
        self.assertEqual([line.split('|')[0].strip() for line in lines if '25,50,75' in line],
                         ['cached-queries of 35 rows at 25,50,75 %',
                          'cached-queries of 35 rows at 25,50,75 %, 4 processors'])
        self.assertIn('without a database, and not of `me`', suite_check.COUNTED[2])
        # Beside the others once one of these was tried, and in their own table too.
        suite.keep_json(suite_check.cells_file(self.folder, 'tokio', True), {'me h2': ''})
        self.assertEqual(titles(), 'vtr Tokio ASP.NET Core vtr on Hyper-V'.split())
        lines, _ = suite_check.tables_of(self.folder, True)
        two = next(line for line in lines if line.startswith('browse, 2 processors'))
        self.assertEqual(two.replace('|', '').split()[3:],
                         ['?'] * 15 + ['ok', '?', '?', '?', 'ok'])
        shares = next(line for line in lines if line.startswith('me at '))
        self.assertEqual(shares.split()[-5:], ['?'] * 5)
        # Of a program the load tool sees the memory too.
        part = MadeUp(self.folder, 'tokio', does=unseen)
        part.made.strayed = lambda shop: False
        part.run(['me'], ['h2'])
        self.assertEqual(part.cells['me h2'], 'the load tool does not say: server memory')
        os.remove(suite_check.cells_file(self.folder, 'hyperv', True))
        lines, _ = suite_check.tables_of(self.folder, True)
        self.assertNotIn('Hyper-V', '\n'.join(lines))
        self.assertNotIn(suite_check.COUNTED[1], lines)

    def test_a_machine_has_the_shares_of_its_processor_and_must_say_them(self):
        self.addCleanup(setattr, suite, 'LOAD', suite.LOAD)
        suite.LOAD = on_windows.LOAD
        suite.take_machine()
        self.addCleanup(suite.SERVERS.pop, 'hyperv')

        def cell(share):
            def three(file):
                its = right()
                its['loads'] = [right()['loads'][0] for _ in range(3)]
                for one, wanted in zip(its['loads'], (25, 50, 75), strict=True):
                    one['asked']['server_cpu'] = wanted
                    one['runs'][0].update(server_memory=None)
                its['loads'][2]['runs'][0].update(server_share=share)
                suite.keep_json(file, its)
            part = MadeUp(self.folder, 'hyperv', does=three)
            part.made.strayed = lambda shop: False
            part.run(['shares'], ['h2'])
            return part.cells['shares h2']
        self.assertEqual(cell(None), 'the load tool does not say: server share')
        self.assertEqual(cell(0.75), '')

    def test_only_the_shares_of_a_machine_get_all_the_tools_processors_and_more_connections(self):
        def words(server, row):
            its = suite_check.row_of(server, row)
            said = its.options
            return [*(said[said.index(what) + 1] for what in ('--scenario', '--connections')),
                    its.fills, '25,50,75' in said]
        self.assertEqual(words('hyperv', 'shares'), ['cached-queries', '128', True, True])
        self.assertEqual(words('vtr', 'shares'), ['me', '32', False, True])
        self.assertEqual(words('hyperv', 'me'), ['me', '32', False, False])
        said = suite_check.row_of('hyperv', 'shares').options  # an answer in one segment
        self.assertEqual(said[said.index('--count') + 1], '35')
        self.assertNotIn('--count', suite_check.row_of('vtr', 'shares').options)

    def test_the_load_tool_is_given_as_many_threads_as_it_has_processors_for_a_machine(self):
        self.addCleanup(setattr, suite, 'LOAD', suite.LOAD)
        suite.LOAD = on_windows.LOAD
        suite.take_machine()
        self.addCleanup(suite.SERVERS.pop, 'hyperv')
        for name, threads, scenario in (('hyperv', '3', 'cached-queries'), ('tokio', '1', 'me')):
            seen = []  # and no share is ever right
            part = MadeUp(self.folder, name,
                          does=lambda file: suite.keep_json(file, {**right(), 'loads': []}))
            part.own = [0, 2, 4, 6]
            part.made.strayed = lambda shop: False
            call = part.call_load

            def noted(shop, way, said, options, patience, call=call, seen=seen):
                seen.append((options[options.index('--threads') + 1], options[1]))
                call(shop, way, said, options, patience)
            part.made.call_load = noted
            part.run(['shares'], ['h2'])
            self.assertEqual(set(seen), {(threads, scenario)})
            self.assertEqual(len(part.calls), 2)  # and one of them after a warm-up
            # And the databases that this scenario has.
            self.assertEqual([part.made.row.scenario, len(part.starts)], [scenario, 1])

    def test_a_machine_alone_has_the_shares_of_four_processors_where_there_are_four_for_it(self):
        self.addCleanup(setattr, suite, 'LOAD', suite.LOAD)
        suite.LOAD = on_windows.LOAD
        suite.take_machine(['a', 'command'])
        self.addCleanup(suite.SERVERS.pop, 'machine')
        few = suite_check.YET + 'the server is to have 4 processors, and there are 2 for it here'

        def three(file):
            loads = [right()['loads'][0] for _ in range(3)]
            for load, share in zip(loads, (25, 50, 75), strict=True):
                load['asked']['server_cpu'] = share
            suite.keep_json(file, {**right(), 'loads': loads})
        for name, own, cells, starts in (
                ('machine', [0, 2, 4, 6, 8, 10], {'shares-four h2': ''}, [[0, 2, 4, 6]]),
                ('machine', [0, 2], {'shares-four h2': few}, []),
                ('tokio', [0, 2, 4, 6, 8, 10], {}, [])):
            suite.remove(suite_check.cells_file(self.folder, name, True))
            part = MadeUp(self.folder, name, does=three)
            part.own, part.made.strayed = own, lambda shop: False
            part.run(['shares-four'], ['h2'])
            self.assertEqual([part.cells, [server for server, _ in part.starts]], [cells, starts])
            # What nobody can ask of a program is no cell that was never tried.
            page = '\n'.join(suite_check.tables_of(self.folder, True, None, [name],
                                                   ['shares-four'], ['h2'])[0])
            self.assertNotIn('NEVER TRIED', page)
        suite.remove(suite_check.cells_file(self.folder, 'machine', True))
        page = '\n'.join(suite_check.tables_of(self.folder, True, 'machine', ['machine'],
                                               ['shares-four'], ['h2'])[0])
        self.assertIn('1 cells that were asked for were NEVER TRIED', page)
        self.assertIn(suite_check.IN_WSL[0], page)
        self.addCleanup(suite.SERVERS.pop, suite.take_machine())
        page = '\n'.join(suite_check.tables_of(self.folder, True, 'hyperv')[0])
        self.assertIn(suite_check.COUNTED[0], page)
        self.assertNotIn(suite_check.IN_WSL[0], page)
        self.assertIn(suite.on_hyperv.PLACED, page)

    def as_a_machine(self, own, threads=None, does=None):
        """Its part, whose load tool says of 75 % that it was busy, or does what `does` does."""
        self.addCleanup(setattr, suite, 'LOAD', suite.LOAD)
        suite.LOAD = on_windows.LOAD
        self.addCleanup(suite.SERVERS.pop, suite.take_machine(), None)

        def busy(file):
            loads = [right()['loads'][0] for _ in range(3)]
            for load, share in zip(loads, (25, 50, 75), strict=True):
                load['asked']['server_cpu'] = share
            loads[2].update(missing=share_cell.TOOL_BUSY, runs=[], tool_was_busy={
                'threads': 0.91, 'busiest_thread': 0.97, 'rate': 812_345, 'server_share': 0.668})
            suite.keep_json(file, {**right(), 'loads': loads,
                                   'server': {**right()['server'], 'processors': 8}})
        part = MadeUp(self.folder, 'hyperv', does=does or busy)
        part.own, part.threads, part.made.strayed = own, threads, lambda shop: False
        call, part.given = part.call_load, []

        def noted(shop, way, said, options, patience):
            part.given.append((part.made.division.server, part.made.division.tool,
                               options[options.index('--threads') + 1]))
            call(shop, way, said, options, patience)
        part.made.call_load = noted
        return part

    def test_a_full_tool_is_a_result_when_somebody_chose_its_threads(self):
        there = list(range(0, 32, 2))
        for threads, tool, right_way in ((6, there[8:14], True), (None, there[8:11], False)):
            part = self.as_a_machine(there, threads)
            part.run(['shares-eight'], ['h2'])
            self.assertEqual(part.given[0], (there[:8], tool, str(len(tool))))
            lines, good = suite_check.tables_of(self.folder, True, 'hyperv', ['hyperv'],
                                                ['shares-eight'], ['h2'])
            page = '\n'.join(lines)
            self.assertEqual(good, right_way)
            self.assertIn('cached-queries of 35 rows at 25,50,75 %, 8 processors', page)
            if right_way:
                self.assertIn('2 of 3: not reached: 75 %, the load tool was the limit with 6 '
                              'threads', page)
                self.assertIn('at 66.8 % of 8 processors at most', part.cells['shares-eight h2'])
                self.assertIn('The load tool was the limit: its threads were busy', page)
                self.assertEqual(len(part.calls), 1)  # it is not looked for again
            else:
                self.assertEqual(part.cells['shares-eight h2'], share_cell.TOOL_BUSY)
                self.assertNotIn('The load tool was the limit', page)

    def test_threads_for_which_there_are_no_cores_are_refused_before_anything_starts(self):
        def refused(many, machine, rows, cores):
            try:
                suite_check.look_at_threads(many, machine, rows, list(range(cores)))
            except suite.Cannot as why:
                return str(why)
            return ''
        self.assertEqual(refused(None, None, ['me'], 2), '')
        self.assertIn('is for a machine alone', refused(3, None, ['shares'], 16))
        self.assertIn('takes 1 or more', refused(0, 'hyperv', ['shares'], 16))
        self.assertEqual(refused(8, 'hyperv', ['shares-eight', 'shares'], 16), '')
        self.assertEqual(
            refused(9, 'hyperv', ['shares', 'shares-eight', 'shares-four'], 16),
            'shares-eight has 8 of the processors, and with 9 threads of the load tool, each on a '
            'core of its own, that is 17: this shell has 16 for them (taskset says which it may '
            'use)')
        self.assertEqual(refused(12, 'hyperv', ['shares-four'], 16), '')
        # The parent asks it of all cores when the databases have a machine, as its part will.
        self.addCleanup(suite.SERVERS.pop, 'hyperv', None)
        self.addCleanup(signal.signal, signal.SIGTERM, signal.getsignal(signal.SIGTERM))
        for many, says in (('8', 'mended first'), ('9', '9 threads of the load tool')):
            with mock.patch.object(suite_check, 'take_windows'), \
                    mock.patch.object(suite_check, 'stale_of', lambda *_: ['it']), \
                    mock.patch.object(suite, 'one_of_each_core', lambda _: list(range(16))), \
                    mock.patch.object(sys, 'argv', [
                        'suite_check.py', self.folder, '--hyperv', '--databases', 'vtr-databases',
                        '--rows', 'shares-eight', '--tool-threads', many]), \
                    self.assertRaisesRegex(suite.Cannot, says):
                suite_check.main()

    def main(self, *more):
        """What suite_check.main() refuses, up to the start of the first part."""
        self.addCleanup(suite.SERVERS.pop, 'hyperv', None)
        self.addCleanup(signal.signal, signal.SIGTERM, signal.getsignal(signal.SIGTERM))
        parts = []
        with mock.patch.dict(suite_check.ON_A_MACHINE), \
                mock.patch.object(suite_check, 'take_windows'), \
                mock.patch.object(suite_check, 'stale_of', lambda *_: []), \
                mock.patch.object(suite_check.place, 'take', lambda *_, **__: None), \
                mock.patch.object(suite_check, 'run_parts', lambda said, servers, _: parts.extend(
                    suite_check.words_of(said, name, 0) for name in servers) or True), \
                mock.patch.object(suite, 'one_of_each_core', lambda _: list(range(16))), \
                mock.patch.object(sys, 'argv', ['suite_check.py', self.folder, *more]), \
                contextlib.redirect_stdout(io.StringIO()) as page:
            suite_check.main()
            options = suite_check.row_of('hyperv', 'shares-eight').options
        return parts, options, page.getvalue()

    def test_a_trial_asks_a_machine_for_something_else_and_the_page_says_so(self):
        eight = ('--hyperv', '--rows', 'shares-eight')
        parts, options, page = self.main(*eight, '--connections', '1024', '--count', '1')
        part, = parts
        for name, its in (('--connections', '1024'), ('--count', '1')):
            for words in (part, options):
                self.assertEqual(words[words.index(name) + 1], its)
        self.assertNotIn('--scenario', part)
        self.assertIn('cached-queries of 1 rows at 25,50,75 %, 8 processors, 1,024 connections',
                      page)
        # These cells have the names of the usual ones, so no other run gets into the folder.
        for more in ((), ('--connections', '1024'), ('--scenario', 'json')):
            with self.assertRaisesRegex(suite.Cannot, 'name another folder'):
                self.main(*eight, *more)
        self.assertEqual(self.main(*eight, '--count', '1', '--connections', '1024')[1], options)

    def test_a_trial_may_be_of_a_call_that_has_no_rows(self):
        parts, options, page = self.main('--hyperv', '--rows', 'shares-eight', '--scenario', 'json')
        self.assertEqual(parts[0][parts[0].index('--scenario') + 1], 'json')
        self.assertEqual(options[:4], ['--scenario', 'json', '--connections', '128'])
        self.assertNotIn('--count', options)
        self.assertIn('json at 25,50,75 %, 8 processors ', page)

    def test_without_a_trial_the_parts_get_none_of_its_words(self):
        parts, options, _ = self.main('--hyperv', '--rows', 'shares-eight')
        self.assertFalse({'--scenario', '--connections', '--count'} & set(parts[0]))
        self.assertEqual(options, suite_check.row_of('hyperv', 'shares-eight').options)

    def test_a_trial_that_is_not_possible_is_refused_before_anything_starts(self):
        for words, why in ((('--connections', '64'), 'a machine alone'),
                           (('--hyperv', '--scenario', 'browse'), 'without a database'),
                           (('--hyperv', '--connections', '0'), '1 to 2,000'),
                           (('--hyperv', '--connections', '2001'), '1 to 2,000'),
                           (('--hyperv', '--count', '0'), '1 to 500'),
                           (('--hyperv', '--count', '501'), '1 to 500'),
                           (('--hyperv', '--count', '1', '--scenario', 'json'), 'alone')):
            with self.assertRaisesRegex(suite.Cannot, why):
                self.main(*words)

    def test_the_page_says_how_evenly_the_cores_of_a_machine_computed(self):
        def measure(cores):
            def does(file):
                loads = [right()['loads'][0] for _ in range(3)]
                for load, share in zip(loads, (25, 50, 75), strict=True):
                    load['asked'].update(server_cpu=share, connections=128, seconds=1)
                    load['runs'][0].update(server_cores=cores)  # and 5,000 answers
                suite.keep_json(file, {**right(), 'loads': loads})
            return does

        def page(cores, ways):
            part = self.as_a_machine(list(range(0, 32, 2)), 6, measure(cores))
            part.run(['shares-four'], ways)
            return '\n'.join(suite_check.tables_of(self.folder, True, 'hyperv', ['hyperv'],
                                                   ['shares-four'], ways)[0])
        said = page([0.1, 0.1, 0.1, 0.3], ['h2', 'h3'])
        self.assertIn(suite_check.evenly.HEAD[0], said)
        line = '\n  with 128 connections: 25 %: 2.00 (core 3), 120.0 us; 50 %: 2.00 (core 3),'
        self.assertIn('vtr on Hyper-V, shares-four, h2:' + line, said)
        self.assertIn('vtr on Hyper-V, shares-four, h3:' + line, said)
        self.assertEqual(' '.join(said.split()).count('By chance 1.06 to 1.34'), 1)
        self.assertIn(suite_check.evenly.DRAWN[0], said)
        # The next check of the same cells takes the old lines away.
        said = page([], ['h2', 'h3'])
        self.assertNotIn(suite_check.evenly.HEAD[0], said)
        said = page([0.1, 0.1, 0.1, 0.3], ['h2'])
        self.assertIn(suite_check.evenly.HEAD[0], said)
        self.assertNotIn(suite_check.evenly.DRAWN[0], said)

    def test_the_shares_of_eight_are_tried_by_their_name_alone(self):
        self.assertEqual([row for row in suite_check.ROWS if row not in suite_check.USUAL],
                         ['shares-eight'])
        self.assertEqual(suite_check.row_of('vtr', 'shares-eight').ways, ())
        self.addCleanup(suite.SERVERS.pop, suite.take_machine())
        page = '\n'.join(suite_check.tables_of(self.folder, True, 'hyperv')[0])
        self.assertNotIn(', 8 processors', page)
        self.assertNotIn('more rows, which nobody asked for', page)

    def test_the_page_has_what_a_machine_said_of_each_cores_network(self):
        its = ['network adapter: 2 channels for 4 cores; core:channel 0:0 1:1 2:0 3:1',
               'network adapter: frames of each core: 0:52 1:48 2:9 3:11; the fullest has 173% of '
               'the mean']
        head = 'What each machine said of its network'

        def page(said):
            part = self.as_a_machine(list(range(0, 32, 2)), 3,
                                     lambda file: suite.keep_json(file, right()))
            running = part.made.running

            @contextlib.contextmanager
            def ends(name):
                with running(name) as shop:
                    yield shop
                shop.server.of_each_core = said  # at its end, as on_hyperv.Machine does
            part.made.running = ends
            part.run(['me', 'browse'], ['h2', 'h3'])
            lines = suite_check.tables_of(self.folder, True, 'hyperv')[0]
            self.assertEqual(sum(line.startswith(head) for line in lines), bool(said))
            return ' '.join(' '.join(lines).split())
        self.assertIn('vtr on Hyper-V, browse by h2, h3; me by h2, h3: ' + ' '.join(its), page(its))
        page([])  # an image that has none, and the older lines are gone

    def test_only_a_machine_behind_the_network_of_qemu_gets_time_for_its_connections(self):
        self.addCleanup(setattr, suite, 'LOAD', suite.LOAD)
        suite.LOAD = on_windows.LOAD
        for command in (None, ['a', 'command']):
            self.addCleanup(suite.SERVERS.pop, suite.take_machine(command))
        for name, settles in (('machine', '2'), ('hyperv', '0'), ('tokio', '0')):
            part, seen = MadeUp(self.folder, name), []
            part.made.strayed = lambda shop: False
            call = part.call_load

            def noted(shop, way, said, options, patience, call=call, seen=seen):
                seen.append(options[options.index('--warm-up') + 1])
                call(shop, way, said, options, patience)
            part.made.call_load = noted
            part.run(['me'], ['h2'])
            self.assertEqual(seen, [settles])

    def test_the_search_of_a_machine_has_time_for_its_longer_looks(self):
        self.addCleanup(suite.SERVERS.pop, suite.take_machine(['a', 'command']))
        for name, machine in (('machine', True), ('tokio', False)):
            part, seen = MadeUp(self.folder, name), []
            part.made.strayed = lambda shop: False
            call = part.call_load

            def noted(shop, way, said, options, patience, call=call, seen=seen):
                seen.append((options[options.index('--seconds') + 1], patience))
                call(shop, way, said, options, patience)
            part.made.call_load = noted
            part.run(['shares'], ['h2c'])
            row = suite_check.row_of(name, 'shares')
            self.assertIn(('1', row.patience('h2c', machine=machine)), seen)
            self.assertNotEqual(row.patience('h2c', machine=True), row.patience('h2c'))

    def test_the_search_of_the_shares_has_the_time_for_all_its_looks_and_is_not_hung_twice(self):
        # Of the search: 2 at full load, and for each of 3 shares 14, 2 of four seconds and 1.
        looks, seconds = 2 + 3 * (14 + 2 + 1), 2 + 3 * (14 + 2 * 4 + 1)
        # With 128 and with 512 connections, for a server that waits, the search can begin anew,
        # and the first look with them is measured after a second.
        looks, seconds = looks + 2 * (2 + 14 + 2), seconds + 2 * (1 + 2 + 14 + 2 * 4)
        self.assertEqual([check_rows.steps_from(each) for each in (1, 32, 128, 511, 512, 20_000)],
                         [5, 2, 1, 1, 0, 0])  # as load_share_test.cpp has them
        shares = suite_check.ROWS['shares']
        self.assertEqual(shares.patience('http1'), seconds + looks * 2)
        self.assertEqual(shares.patience('h3'), seconds + looks * 6)
        self.assertEqual(suite_check.ROWS['me'].patience('h3'), 90)
        # A machine is looked at for four seconds, after one, with 32, 128 and 512, and each time
        # the search begins anew.
        looks, seconds = looks + 3 * (1 + 14 + 2), seconds + 3 * (1 + 4 + 14 + 2 * 4)
        self.assertEqual(shares.patience('http1', machine=True), seconds + looks * 2)

        def hang(file):
            raise subprocess.TimeoutExpired('load', 1)
        part = MadeUp(self.folder, does=hang)
        part.run(['shares'], ['h2'])
        self.assertEqual((part.cells, len(part.calls)),
                         ({'shares h2': 'the load tool did not end within 299 s'}, 1))

    def test_a_share_that_took_more_connections_is_told_with_their_number(self):
        def measure(file):  # 75 % misses at first
            its = right()
            load, again = its['loads'][0], len(part.calls) == 2
            its['loads'] = [
                {**load, 'doubts': [] if again or share != 75 else ['not the share asked for'],
                 'asked': {**load['asked'], 'server_cpu': share, 'connections': many}}
                for share, many in ({75: 512} if again else {25: 32, 50: 128, 75: 128}).items()]
            suite.keep_json(file, its)
        part = MadeUp(self.folder, does=measure)
        part.run(['shares'], ['h2'])
        lines, good = suite_check.table_of({'tokio': part.cells}, ['tokio'], ['shares'], ['h2'])
        self.assertTrue(good)
        self.assertIn('Tokio, shares, h2: 50 % with 128, 75 % with 512', lines)
        # Another run of the same folder forgets it.
        part = MadeUp(self.folder, does=lambda file: None)
        part.run(['shares'], ['h2'])
        self.assertNotIn('with 512', str(suite.read_json(part.file)))

    def test_only_the_shares_of_a_server_that_is_alone_run_at_normal_priority(self):
        beside = on_windows.beside
        self.addCleanup(setattr, beside, 'at_normal_priority', beside.at_normal_priority)
        for alone, asked, starts in (
                (True, False, [['me', False], ['shares', True], ['two', False]]),
                (False, False, [['me', False], ['two', False]]),
                (False, True, [['me', True], ['two', True]])):  # --normal-priority
            seen = []
            part = MadeUp(tempfile.mkdtemp(dir=self.folder),
                          does=lambda file: suite.keep_json(file, {**right(), 'loads': []}))
            part.alone, part.normal, start = alone, asked, part.start

            def noted(on, normal, cells, start=start, seen=seen):
                row = cells[0][0]
                start(on, normal, cells)
                seen.append([row, beside.at_normal_priority])
            part.start = noted
            part.run(['me', 'shares', 'two'], ['h2'])
            self.assertEqual(seen, starts)

    def test_a_server_is_alone_on_windows_when_no_other_is_tried_beside_it(self):
        words = []

        def parts(said, servers, many):
            words.append(suite_check.words_of(said, servers[0], 0))
            return True
        for what, instead in (('stale_of', lambda *_: []), ('run_parts', parts),
                              ('take_windows', lambda: None),
                              ('lanes', lambda *_, **__: ([[0, 2], [4, 6]], [8]))):
            self.addCleanup(setattr, suite_check, what, getattr(suite_check, what))
            setattr(suite_check, what, instead)
        self.addCleanup(setattr, sys, 'argv', sys.argv)
        self.addCleanup(signal.signal, signal.SIGTERM, signal.getsignal(signal.SIGTERM))
        self.enterContext(mock.patch.object(suite_check.place, 'take'))  # starts no machine
        for more, alone, told in (
                (['--servers', 'vtr', '--windows'], True, False),
                (['--servers', 'vtr,tokio', '--windows'], False, True),
                (['--servers', 'vtr,tokio', '--windows', '--rows', 'me'], False, False),
                (['--servers', 'vtr'], False, False)):
            sys.argv = ['suite_check.py', self.folder, *more]
            with contextlib.redirect_stdout(io.StringIO()) as said:
                suite_check.main()
            self.assertEqual('--alone' in words.pop(), alone, more)
            self.assertEqual(suite_check.SIDE_BY_SIDE[0] in said.getvalue(), told, more)

    def test_what_was_not_asked_for_is_no_fault(self):
        suite.keep_json(suite_check.cells_file(self.folder, 'tokio', False),
                        {'me h2': '', 'buy h2': 'broken'})

        def good(names, rows, ways):
            return suite_check.tables_of(self.folder, False, None, names, rows, ways)[1]
        self.assertTrue(good(['tokio'], ['me'], ['h2']))
        self.assertFalse(good(['tokio'], ['me', 'buy'], ['h2']))
        self.assertFalse(good(['tokio'], ['me'], ['h2', 'h3']))
        self.assertFalse(good(['tokio', 'vtr'], ['me'], ['h2']))

    def test_the_table_has_the_rows_that_were_asked_for_or_tried_before(self):
        suite.keep_json(suite_check.cells_file(self.folder, 'tokio', False),
                        {'me h2': '', 'buy h2': 'broken'})

        def table(rows):
            lines, _ = suite_check.tables_of(self.folder, False, None, ['tokio'], rows, ['h2'])
            return ([line.split(' |')[0].rstrip() for line in lines if ' |' in line][2:],
                    [line for line in lines if 'nobody asked for' in line])
        self.assertEqual(table(['me', 'db']), (['me', 'buy', 'db'], [
            'There are %d more rows, which nobody asked for: --list names all.' % (
                len(suite_check.USUAL) - 3)]))
        titles = [suite_check.row_of('vtr', row).title for row in suite_check.ROWS]
        self.assertEqual(table([]), (titles[:-1], []))  # without the one that is asked by name
        self.assertEqual(table(list(suite_check.ROWS)), (titles, []))

    def test_only_the_asked_column_has_to_work_for_a_machine(self):
        cells = {'%s %s' % (row, way): '' for row in suite_check.ROWS for way in suite_check.WAYS}
        suite.keep_json(suite_check.cells_file(self.folder, 'hyperv', True), cells)
        self.assertTrue(suite_check.tables_of(self.folder, True, 'hyperv')[1])
        self.assertFalse(suite_check.tables_of(self.folder, True)[1])

    def test_the_load_tool_on_windows_gets_its_names_and_takes_many_ports_alone(self):
        beside = on_windows.beside
        for what, name in ((beside, 'path'), (beside, 'run'), (on_windows, 'waiting_ports'),
                           (on_windows, 'free_ports')):
            self.addCleanup(setattr, what, name, getattr(what, name))
        on_windows.free_ports = lambda: 16384
        beside.path = lambda folder: 'W:' + folder.replace('/', '\\')
        waiting, given = [3001, 3000], []
        on_windows.PATIENCE, patience = 0, on_windows.PATIENCE
        self.addCleanup(setattr, on_windows, 'PATIENCE', patience)
        on_windows.waiting_ports = lambda: waiting.pop(0)
        beside.run = lambda program, args, processors, **_: given.append(
            (args, processors)) or types.SimpleNamespace(returncode=3)
        for connections, left in (('999', 2), ('1000', 1)):
            with open(os.path.join(self.folder, 'said'), 'w', encoding='ascii') as said:
                self.assertEqual(on_windows.call_load(
                    'load', [4], ['--connections', connections, '--trust', '/a/b.pem', '--result',
                                  '/c/not there.json'], said, 5), 3)
            self.assertEqual(given.pop(), (['--connections', connections, '--trust', 'W:\\a\\b.pem',
                                            '--result', 'W:\\c\\not there.json'], [4]))
            self.assertEqual(given, [])  # a load that failed is not made again
            self.assertEqual(len(waiting), left)

    def netstat_says(self, *ports):
        """One that prints a connection at each of them, and both ends of what a server has."""
        name = os.path.join(self.folder, 'netstat')
        with open(name, 'w', encoding='ascii') as f:
            f.write('#!/bin/sh\necho "Active Connections"\nprintf "\\n"\n' + ''.join(
                'echo "  TCP    %s:%d     127.0.0.1:80     ESTABLISHED"\n' % (at, port)
                for port, at in ports))
            f.write('echo "  UDP    0.0.0.0:60000          *:*"\n')
        os.chmod(name, 0o755)
        return name

    def test_a_port_is_taken_by_whatever_has_it(self):
        here = '127.0.0.1'
        run = subprocess.run
        for taken, ports in (
                (0, []), (0, [(49151, here)]), (2, [(49152, here), (65535, here)]),
                (2, [(50000, here), (50000, here), (50000, '[::1]'), (50001, '[::]')])):
            with (mock.patch.object(on_windows, 'NETSTAT', self.netstat_says(*ports)),
                  mock.patch.object(on_windows.subprocess, 'run', lambda *args, **more: run(
                      *args, **{**more, 'cwd': '/'}))):  # not every computer has /mnt/c
                self.assertEqual(on_windows.free_ports(), 16384 - taken)

    def test_a_load_waits_for_the_ports_that_it_will_be_refused_without(self):
        """10,000 connections were refused with 9,797 ports free for them, while fewer than 3,000
        waited (Windows, 2026-12-30)."""
        for connections, left, sleeps in ((10000, 0, [5]), (9999, 1, []), (0, 2, [])):
            free, slept = [10000 + 4096 + 199, 10000 + 4096 + 200], []
            with (mock.patch.object(on_windows, 'waiting_ports', lambda: 1599),
                  mock.patch.object(on_windows, 'free_ports', lambda free=free: free.pop(0)),
                  mock.patch.object(on_windows.time, 'sleep', slept.append)):
                with on_windows.ports(connections):
                    pass
            self.assertEqual((len(free), slept), (left, sleeps))

    def test_a_load_tool_that_windows_did_not_start_is_started_once_more(self):
        for what, name in ((on_windows.beside, 'run'), (on_windows, 'PAUSE')):
            self.addCleanup(setattr, what, name, getattr(what, name))
        on_windows.PAUSE = 0
        wsl = '<3>WSL (12 - ) ERROR: UtilAcceptVsock:281: accept4 failed 110\n'
        path = "load: the file ..., cannot be used (Windows' error 109): start it again\n"
        for turns, status, calls in (
                ([(1, wsl), (0, 'fine\n')], 0, 2), ([(2, path), (0, 'fine\n')], 0, 2),
                ([(1, wsl), (1, wsl), (0, '')], 1, 2),  # no third time
                ([(1, wsl), (3, 'load: no\n'), (0, '')], 3, 2),
                ([(0, wsl), (1, '')], 0, 1)):  # it had its result
            left = list(turns)

            def run(*_, stdout, left=left, **__):
                status, text = left.pop(0)
                stdout.write(text)
                stdout.flush()  # as a program's own words are there at its end
                return types.SimpleNamespace(returncode=status)
            on_windows.beside.run = run
            # What an earlier call said there does not count.
            with open(os.path.join(self.folder, 'said'), 'w', encoding='ascii') as said:
                said.write(wsl)
                said.flush()
                self.assertEqual(on_windows.call_load('load', [4], [], said, 5), status)
            self.assertEqual(len(turns) - len(left), calls)
        left = [(1, 'load: no\n'), (0, '')]
        with open(os.path.join(self.folder, 'said'), 'w', encoding='ascii') as said:
            said.write(wsl)
            said.flush()
            on_windows.beside.run = lambda *_, **__: types.SimpleNamespace(
                returncode=left.pop(0)[0])
            self.assertEqual(on_windows.call_load('load', [4], [], said, 5), 1)

    def test_a_program_or_an_image_of_older_sources_is_told(self):
        self.addCleanup(setattr, suite, 'ROOT', suite.ROOT)
        suite.ROOT = self.folder
        tree = os.path.join(self.folder, 'build/some-preset')
        os.makedirs(tree)
        # As vtr_uefi_image() makes one: the .img comes with the .elf, unknown to ninja.
        with open(os.path.join(tree, 'build.ninja'), 'w', encoding='ascii') as f:
            f.write('rule link\n command = cp $in $out && cp $in shop.img\n'
                    'build shop.elf: link source\n')
        source = os.path.join(tree, 'source')
        with open(source, 'w', encoding='ascii') as f:
            f.write('it')
        self.assertEqual(
            suite.not_built('build/some-preset/shop.img'), 'build/some-preset/shop.img is not '
            'there: tools/check.py build -p some-preset shop')
        subprocess.run(['ninja', '-C', tree], check=True, capture_output=True)
        for name in ('shop.img', 'shop.elf'):
            self.assertEqual(suite.not_built('build/some-preset/' + name), '')
        later = os.stat(source).st_mtime + 60
        os.utime(source, (later, later))
        for name in ('shop.img', 'shop.elf'):
            self.assertIn('not of the sources', suite.not_built('build/some-preset/' + name))

    def test_a_part_that_waits_for_another_program_says_so_while_it_waits(self):
        go, page = (os.path.join(self.folder, name) for name in ('go', 'part.txt'))

        class Person(io.StringIO):
            def write(self, text):
                with open(go, 'w', encoding='ascii'):  # the part ends only once this was read
                    return super().write(text)
        # Ends by itself with another status when nobody hears it.
        part = ('import os, sys, time\nprint(sys.argv[2] + ": it", file=sys.stderr, flush=True)\n'
                'print("a", os.environ["OF"], flush=True)\nend = time.monotonic() + 10\n'
                'while not os.path.exists(sys.argv[1]):\n'
                '    time.sleep(0.05)\n    assert time.monotonic() < end\nsys.exit(7)')
        with contextlib.redirect_stderr(Person()) as heard:
            self.assertEqual(suite_check.run_part(
                [sys.executable, '-c', part, go, database.WAITS], page, {'OF': 'b'}), 7)
        self.assertEqual(heard.getvalue(), database.WAITS + ': it\n')
        with open(page, encoding='utf-8') as f:
            self.assertEqual(f.read(), database.WAITS + ': it\na b\n')

    def test_the_list_says_how_many_cells_a_run_asks_and_needs_no_folder(self):
        def last(*words):
            self.addCleanup(suite.SERVERS.pop, 'machine', None)
            with mock.patch.dict(suite_check.ON_A_MACHINE), \
                    mock.patch.object(suite_check, 'take_windows'), \
                    mock.patch.object(suite, 'one_of_each_core', lambda _: list(range(8))), \
                    mock.patch.object(sys, 'argv', ['suite_check.py', '--list', *words]), \
                    contextlib.redirect_stdout(io.StringIO()) as page:
                self.assertEqual(suite_check.main(), 0)
            rows, _, sentence = page.getvalue().strip().rpartition('\n\n')
            self.assertEqual(len(rows.splitlines()), len(suite_check.ROWS))
            return sentence
        self.addCleanup(signal.signal, signal.SIGTERM, signal.getsignal(signal.SIGTERM))
        every = len(suite_check.ROWS)
        self.assertEqual(
            last('--servers', 'tokio,aspnet', '--rows', 'me,buy,shares-four', '--ways', 'h2,http1'),
            'Cells that these options ask: 8; that cannot be asked: 0 (tokio, aspnet; 3 of %d '
            'rows; h2, http1).' % every)
        # Four processors can be had by a machine, and eight can't.
        self.assertEqual(
            last('--machine', 'a command', '--rows', 'shares-four,shares-eight', '--ways', 'h2'),
            'Cells that these options ask: 1; that cannot be asked: 1 (machine; 2 of %d rows; h2).'
            % every)
        # As many as a run tries then.
        part = MadeUp(self.folder, 'vtr')
        part.run(suite_check.USUAL, ['h3'])
        tried = [why for cell, why in part.cells.items() if cell.endswith(' h3') and
                 cell.split()[0] in suite_check.ROWS]
        cannot = sum(why.startswith(suite_check.YET) for why in tried)
        self.assertIn('ask: %d; that cannot be asked: %d ' % (len(tried) - cannot, cannot),
                      last('--servers', 'vtr', '--ways', 'h3'))

    def test_without_a_folder_nothing_is_tried(self):
        with mock.patch.object(sys, 'argv', ['suite_check.py', '--rows', 'me']), \
                contextlib.redirect_stderr(io.StringIO()) as said, \
                self.assertRaises(SystemExit):
            suite_check.main()
        self.assertIn('required: FOLDER', said.getvalue())

    def test_a_part_gives_the_tool_the_processors_of_databases_that_are_elsewhere(self):
        self.addCleanup(signal.signal, signal.SIGTERM, signal.getsignal(signal.SIGTERM))
        for its, processors, words, name in (
                (None, 6, ['--machine', 'a command'], 'machine'),
                (types.SimpleNamespace(), 8, ['--hyperv'], 'hyperv')):
            self.addCleanup(suite.SERVERS.pop, name, None)
            with mock.patch.object(suite_check, 'take_windows'), \
                    mock.patch.object(suite_check, 'Part') as part, \
                    mock.patch.object(suite_check.place, 'of', lambda its=its: its), \
                    mock.patch.object(suite, 'one_of_each_core', lambda _: list(range(8))), \
                    mock.patch.object(sys, 'argv', [
                        'suite_check.py', self.folder, *words, '--part', name, '--lane', '0',
                        '--rows', 'shares-four', '--ways', 'h3']):
                self.assertEqual(suite_check.main(), 0)
            self.assertEqual(part.call_args.args[3], list(range(processors)))

    def test_each_lane_has_its_own_processors(self):
        own, stores = suite_check.lanes([0, 2, 4, 6, 8, 10, 12, 14])
        self.assertEqual((own, stores), ([[0, 2], [4, 6], [8, 10]], [12, 14]))
        self.assertEqual(suite_check.lanes([0, 1, 2, 3]), ([[0, 1]], [2, 3]))
        # Alone: the server's, up to three behind them for the load tool, the databases' last two.
        for there, tools, stores in (
                (16, {1: [1, 2, 3], 2: [2, 3, 4], 4: [4, 5, 6]}, [14, 15]),
                (8, {1: [1, 2, 3], 2: [2, 3, 4], 4: [4, 5]}, [6, 7]),
                (4, {1: [1], 2: [1]}, [2, 3])):  # the server's second one is the load tool's too
            [own], its = suite_check.lanes(list(range(there)), alone=True)
            self.assertEqual(its, stores)
            for on, tool in tools.items():
                lane = suite_check.Lane(own, its, on)
                self.assertEqual((lane.server, lane.tool, lane.databases),
                                 (list(range(on)), tool, stores))
        # With the databases in a machine of their own, four processors for the server leave three.
        [own], stores = suite_check.lanes(list(range(8)), alone=True, elsewhere=True)
        self.assertEqual(suite_check.Lane(own, stores, 4).tool, [4, 5, 6])
        # Servers beside each other share out the processors as before.
        self.assertEqual(suite_check.lanes(list(range(8)), elsewhere=True),
                         suite_check.lanes(list(range(8))))
        with self.assertRaises(suite.Cannot):
            suite_check.lanes([0, 1, 2])


if __name__ == '__main__':
    unittest.main()
