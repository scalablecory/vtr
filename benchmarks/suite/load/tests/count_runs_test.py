#!/usr/bin/env python3
"""../../count_runs.py over played files: what it makes of the machine's counts and of typeperf's
lines, and that a run without a result is never told as one. No machine and no Windows; the
numbers and the computer's name are invented.

Usage: count_runs_test.py
"""
import contextlib
import csv
import datetime
import io
import json
import os
import pathlib
import sys
import tempfile
import unittest
from unittest import mock

SUITE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, SUITE)
import count_runs  # noqa: E402

BEGAN = datetime.datetime(2030, 1, 2, 12, 0, 0)  # as Windows' clock says it here
WINDOWS = '\\\\PLAYED'
OWN, OTHER = 'vtr-test_Network Adapter_1', 'vtr-databases_Network Adapter_2'


def load(share, cores=4, requests=10_000, us=20, passes=2, interrupts=0.5, missing=''):
    """One of suite_check.py's loads, of 2 seconds, whose two looks were 1 second apart."""
    each = requests / 2 / cores  # of a core between the looks
    did = [{'connections': 32, 'passes': passes * each, 'sleeps': each / 4,
            'interrupts': interrupts * each, 'frames_received': each, 'frames_sent': each}
           for _ in range(cores)]
    did[0]['connections'] += 8
    return {'asked': {'server_cpu': share, 'seconds': 2}, 'missing': missing,
            'runs': [] if missing else [{
                'done_in_time': requests, 'server_cores': [us * requests / 2 / 1e6 / cores] * cores,
                'server_did': {'seconds': 1, 'frames_between_cores': 0, 'cores': did}}]}


class Played(unittest.TestCase):
    adapters = OWN, OTHER, 'Default Switch_3', 'WSL [Hyper-V firewall]_4'

    def setUp(self):
        place = self.enterContext(tempfile.TemporaryDirectory(prefix='count-runs-test-'))
        self.folder = os.path.join(place, 'it')

    def result(self, name, way, *loads):
        """As suite_check.py leaves one, of a run of a minute."""
        folder = pathlib.Path(self.folder, name, 'suite')
        folder.mkdir(parents=True, exist_ok=True)
        path = folder / ('windows-hyperv-shares-%s-%s.json' % (name, way))
        path.write_text(json.dumps({'began': BEGAN.astimezone(datetime.timezone.utc).strftime(
            '%Y-%m-%dT%H:%M:%SZ'), 'loads': loads}), encoding='utf-8')
        ended = BEGAN.timestamp() + 60
        os.utime(path, (ended, ended))

    def host(self, name, *seconds, tail=()):
        """A file of typeperf: each of `seconds` is (its time after BEGAN, {counter: a value for
        each of two processors}, {adapter: frames sent})."""
        adapters = self.adapters
        processor = WINDOWS + '\\Hyper-V Hypervisor Virtual Processor(vtr-test:Hv VP %d)\\%s'
        head = ['(PDH-CSV 4.0)'] + [
            processor % (core, each) for each in count_runs.ASKED for core in range(2)] + [
            '%s\\Hyper-V Virtual Network Adapter(%s)\\%s' % (WINDOWS, adapter, each)
            for each in count_runs.FRAMES for adapter in adapters]
        rows = [[(BEGAN + datetime.timedelta(seconds=at)).strftime('%m/%d/%Y %H:%M:%S.%f')] +
                ['%f' % value for each in count_runs.ASKED for value in counts.get(each, (0, 0))] +
                ['%f' % frames.get(adapter, 0) for _ in count_runs.FRAMES for adapter in adapters]
                for at, counts, frames in seconds]
        folder = pathlib.Path(self.folder, name)
        folder.mkdir(parents=True, exist_ok=True)
        with open(folder / 'host-000.csv', 'w', encoding='utf-8', newline='') as f:
            csv.writer(f, quoting=csv.QUOTE_ALL).writerows([[], head, *rows, *tail])
            f.write('The command completed successfully.\n')

    def whole(self):
        """Both machines by both ways, with a second of the hypervisor's for each."""
        for name in count_runs.PROCESSORS:
            for way in count_runs.WAYS:
                self.result(name, way, load(25), load(50))
            self.host(name, (5, {count_runs.BUSY: (20, 20)}, {OWN: 5000}))

    def main(self, *words):
        """Its exit status and what it printed."""
        said, why = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(said), contextlib.redirect_stderr(why):
            status = count_runs.main([self.folder, *words])
        return status, said.getvalue(), why.getvalue()

    def running(self, *statuses):
        """The machines that are asked for; each makes its part of whole() and ends so."""
        asked, left = [], list(statuses)

        def run(folder, name, more):
            asked.append((name, more))
            self.assertEqual(folder, self.folder)
            if self.makes:
                self.whole()
            return left.pop(0)
        self.makes = True
        self.enterContext(mock.patch.object(count_runs, 'run', run))
        return asked


class Judged(Played):
    def test_both_machines_ran_and_were_counted(self):
        asked = self.running(0, 0)
        status, said, why = self.main('--json')
        self.assertEqual((status, why), (0, ''))
        self.assertEqual(asked, [(name, ['--scenario', 'json']) for name in ('four', 'eight')])
        self.assertIn('FOR ONE REQUEST', said)
        self.assertNotIn('fault', said)

    def test_a_check_that_did_not_run_has_no_table(self):
        for statuses in ((2,), (0, 2), (1, 130)):
            with self.subTest(statuses):
                self.folder += '-again'
                asked = self.running(*statuses)
                status, said, why = self.main()
                self.assertEqual((status, said), (2, ''))
                name = list(count_runs.PROCESSORS)[len(statuses) - 1]
                self.assertEqual(why, 'count_runs: suite_check.py did not run shares-%s (exit '
                                      'status %d)\n' % (name, statuses[-1]))
                self.assertEqual(len(asked), len(statuses))  # the next is not begun

    def test_a_check_that_passed_without_a_result_has_no_table(self):
        self.running(0, 0)
        self.makes = False
        status, said, why = self.main()
        self.assertEqual((status, said), (2, ''))
        self.assertIn('no share in %s has a result' % self.folder, why)
        for name in count_runs.PROCESSORS:  # files that say nothing are none either
            self.result(name, 'https', load(25, missing='it waited'))
        self.assertEqual(self.main('--read')[:2], (2, ''))

    def test_a_fault_of_a_cell_is_in_the_exit_status_beside_the_table(self):
        self.running(1, 0)
        status, said, _ = self.main()
        self.assertEqual(status, 1)
        self.assertIn('FOR ONE REQUEST', said)
        self.assertIn('suite_check.py found a fault', said)

    def test_a_folder_that_is_there_is_read_and_not_run_into(self):
        asked = self.running()
        self.whole()
        status, said, why = self.main()
        self.assertEqual((status, said, asked), (2, '', []))
        self.assertIn('--read tells it again', why)
        self.assertEqual(self.main('--read')[0], 0)
        self.assertEqual(asked, [])

    def test_without_the_hypervisors_counts_it_did_not_pass(self):
        self.whole()
        os.remove(os.path.join(self.folder, 'eight/host-000.csv'))
        status, said, _ = self.main('--read')
        self.assertEqual(status, 1)
        self.assertIn('8 processors, counted by the hypervisor in 0 seconds:\nno such second lies '
                      'in a run', said)


class Requests(Played):
    def lines(self):
        out = []
        count_runs.tell_requests(self.folder, out.append)
        return [line.split() for line in out[2:]]

    def test_the_counts_are_for_one_request(self):
        its = count_runs.of_a_request(load(25, requests=10_000, us=20)['runs'][0], 2)
        self.assertEqual({name: round(value, 9) for name, value in its.items()}, {
            'passes': 2, 'sleeps': 0.25, 'interrupts': 0.5, 'frames_received': 1,
            'frames_sent': 1, 'between cores': 0, 'us': 20, 'fullest': round(40 * 4 / 136, 9),
            'by time': 1})

    def test_eight_processors_are_held_against_four(self):
        self.result('four', 'https', load(25, us=20, interrupts=0.5))
        self.result('eight', 'https', load(25, cores=8, us=25, interrupts=0.4))
        four, eight, both = self.lines()[:3]
        self.assertEqual((four[:3], eight[:3]), (['https', '25', '4'], ['https', '25', '8']))
        self.assertEqual((four[5], eight[5], four[9], eight[9]),
                         ('0.500', '0.400', '20.000', '25.000'))
        self.assertEqual((both[2:5], both[7], both[11]), (['8', 'over', '4'], 'x0.80', 'x1.25'))

    def test_what_has_no_number_says_which_kind_of_nothing_it_is(self):
        self.result('four', 'https', load(25), load(50, missing='the tool was busy'))
        said = [' '.join(line) for line in self.lines()]
        for line in ('https 25 8 was not run', 'https 50 4 has no result: the tool was busy',
                     'https 75 4 has no result', 'h2c 25 4 was not run'):
            self.assertIn(line, said)
        self.assertFalse([line for line in said if 'over' in line])


class Hypervisor(Played):
    def second(self, **more):
        """Two processors: one computes for 10 %, the other for 30 %."""
        return {count_runs.BUSY: (10, 30), 'Hypercalls/sec': (1000, 2000), **more}

    def told(self, name='four'):
        out = []
        return count_runs.tell_host(self.folder, name, out.append), '\n'.join(out)

    def test_a_second_is_the_sum_of_the_processors_and_a_cost_their_mean_by_number(self):
        self.host('four', (5, self.second(**{
            'HLT Instructions/sec': (3000, 1000), 'HLT Instructions Cost': (100, 500)}),
            {OWN: 4000, OTHER: 9000, 'Default Switch_3': 10_000}))
        one, = count_runs.seconds_of(self.folder, 'four')
        self.assertEqual(one['Hypercalls/sec'], 3000)
        self.assertEqual(one['HLT Instructions Cost'], 200)
        self.assertEqual(one['busy'], 20)
        self.assertEqual(one['Packets Sent/sec'], 4000)  # not of a busier adapter
        self.assertEqual(one['at'], BEGAN.timestamp() + 5)

    def test_an_adapter_by_another_name_is_the_busiest_that_is_not_windows_own(self):
        self.adapters = 'A-GUID', OTHER, 'Default Switch_3'
        self.host('four', (5, self.second(), {OTHER: 200, 'A-GUID': 300, 'Default Switch_3': 900}))
        one, = count_runs.seconds_of(self.folder, 'four')
        self.assertEqual(one['Packets Sent/sec'], 300)

    def test_a_line_that_is_cut_off_is_left_out(self):
        self.host('four', (5, self.second(), {OWN: 4000}),
                  tail=[['01/02/2030 12:00:06.000000', '7', '8', '9'],
                        ['01/02/2030 12:00:07.000000', *[' '] * (2 * len(count_runs.ASKED) + 8)]])
        self.assertEqual(len(count_runs.seconds_of(self.folder, 'four')), 1)

    def test_only_the_seconds_of_the_run_count_and_each_in_its_class(self):
        self.result('four', 'https', load(25))
        busy = self.second(**{count_runs.BUSY: (50, 50), 'Hypercalls/sec': (400, 600)})
        self.host('four', (-1, self.second(), {OWN: 1}), (5, self.second(), {OWN: 4000}),
                  (6, busy, {OWN: 10_000}), (7, busy, {OWN: 20_000}), (8, busy, {OWN: 40_000}),
                  (61, self.second(), {OWN: 1}))
        well, said = self.told()
        self.assertTrue(well)
        lines = [line.split() for line in said.splitlines() if line.startswith('https  ')]
        self.assertEqual([(line[1], line[3], line[4], line[-1]) for line in lines],
                         [('10-25', '1', '3,000', '0.750'), ('40-55', '3', '1,000', '0.050')])
        self.assertIn('hypercalls 0.750 [0]', said)

    def test_seconds_outside_every_run_are_no_result(self):
        self.result('four', 'https', load(25))
        self.host('four', (-5, self.second(), {OWN: 4000}))
        well, said = self.told()
        self.assertFalse(well)
        self.assertIn('nothing is known', said)


class Run(Played):
    def test_the_counters_are_read_from_the_machines_start_to_the_end_of_the_check(self):
        place = pathlib.Path(self.folder + '-programs')
        place.mkdir()
        perf = place / 'typeperf'  # the machine is there from its second call on
        perf.write_text('#!/bin/sh\necho "$@" >> %s/calls\n'
                        '[ $(wc -l < %s/calls) -gt 1 ] || exit 1\necho "its lines"\n' % (
                            place, place), encoding='utf-8')
        perf.chmod(0o755)
        (place / 'suite_check.py').write_text(
            'import os, sys, time\nend = time.monotonic() + 15\n'
            'its = os.path.dirname(sys.argv[1]) + "/host-000.csv"\n'
            'while not (os.path.exists(its) and os.path.getsize(its)):\n'
            '    time.sleep(0.05)\n    assert time.monotonic() < end\n'
            'print(*sys.argv[2:], file=open(sys.argv[1], "w"))\nsys.exit(7)\n', encoding='utf-8')
        with mock.patch.multiple(count_runs, TYPEPERF=str(perf), HERE=str(place)):
            self.assertEqual(count_runs.run(self.folder, 'eight', ['--count', '500']), 7)
        words = pathlib.Path(self.folder, 'eight/suite').read_text(encoding='utf-8')
        self.assertIn('--rows shares-eight --ways https,h2c --count 500', words)
        self.assertEqual(pathlib.Path(self.folder, 'eight/host-000.csv').read_text(
            encoding='utf-8'), 'its lines\n')
        first, _, third = (place / 'calls').read_text(encoding='utf-8').splitlines()[:3]
        self.assertIn(r'\Hypercalls/sec -si 1 -sc 1', first)
        self.assertIn('HLT Instructions Cost', third)
        self.assertTrue(third.endswith('-sc 15'))


if __name__ == '__main__':
    unittest.main()
