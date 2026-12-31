#!/usr/bin/env python3
"""The file that load --result leaves: it has what the page said, compare.py reads it, and nothing
of anybody's is lost or told.

Usage: load_result_test.py LOAD PLAIN_SERVER
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

from running import PROGRAMS, found, greedy_on, load, main, number, on_processors, server

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '../..'))
import built  # noqa: E402
import compare  # noqa: E402
import readable  # noqa: E402


class Result(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = folder.name
        self.name = os.path.join(folder.name, 'one.json')

    def read(self):
        with open(self.name, encoding='utf-8') as f:
            return json.load(f)

    def times_are_those_of(self, one, page):
        """The lowest and highest percentiles of the page are those that compare.py reads from the
        file, with "< " where its rule says so, and nowhere else. Returns which have it."""
        signs = []
        for name, per_mille in (('P50', 500), ('P90', 900), ('P99', 990)):
            runs = sorted(((compare.within(run['latency'], per_mille)[0],
                            compare.Side([{**one, 'runs': [run]}]).is_the_tools(per_mille))
                           for run in one['runs']), key=lambda its: its[0])
            # The lowest is an upper limit too when one above it may belong below it.
            lowest, highest = (runs[0][0], any(limit for _, limit in runs)), runs[-1]
            told_here = [('< ' if limit else '') + compare.time_text(value)
                         for value, limit in (lowest, highest)]
            row = found(r'^latency %s +.*$' % name, page)[0]
            self.assertEqual(re.split(r'  +', row)[2:], told_here, page)
            signs += [name] * (lowest[1] and highest[1])
        return signs

    def test_a_time_that_is_mostly_the_tools_own_has_its_sign_in_both(self):
        with server(0) as told, on_processors(1), greedy_on(min(os.sched_getaffinity(0))):
            done = load(told[0], '--connections=128', '--rate=10000', '--runs=2', '--result',
                        self.name)
        self.assertEqual(done.returncode, 0, done.stderr)
        (one,) = self.read()['loads']
        # P90 by the tool's delay, which half of the requests do not have. P99 has another reason
        # too: the tool stood still.
        self.assertEqual(self.times_are_those_of(one, done.stdout), ['P90', 'P99'], done.stdout)

    def test_it_has_what_the_page_said(self):
        with server(1000) as told:
            done = load(told[0], '--connections=4', '--runs=2', '--result', self.name,
                        '--header=X-Key: open sesame')
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertTrue(done.stdout.endswith('The result is in %s.\n' % self.name))
        result = self.read()
        (one,) = result['loads']
        self.assertIn(one['report'], done.stdout)
        self.assertIn('requests a second', one['report'])
        self.assertEqual(one['asked']['connections'], 4)
        self.assertEqual(one['asked']['headers'], ['X-Key'])
        with open(self.name, encoding='utf-8') as f:
            self.assertNotIn('sesame', f.read())
        # The same percentiles by compare.py's own reading, and the same rate.
        self.assertEqual(readable.read(self.name)['loads'], [one])
        self.assertEqual(len(one['runs']), 2)
        self.times_are_those_of(one, done.stdout)
        self.assertAlmostEqual(compare.Side([one]).rates()[0],
                               number_of_first(done.stdout, 'requests a second'), delta=1)
        for each in one['runs']:
            self.assertEqual(sum(each['latency']['counts']), each['right'])
            self.assertGreater(each['server_memory'], 10_000)
            self.assertGreater(each['server_files'], 4)  # its connections among them
            self.assertEqual(each['course'], [])  # it was short
        self.assertEqual(one['full'], 'elsewhere')  # a server that waits for each answer
        self.assertGreater(result['on']['processors'], 0)
        self.assertGreaterEqual(result['on']['load_before'], 0)
        self.assertEqual(result['tool']['threads'], 1)
        self.assertTrue(result['server']['name'].startswith('load_plain'))
        self.assertEqual(result['server']['threads'], 1)
        self.assertEqual(result['server']['made_from']['commit'], '')
        self.assertTrue(result['tool']['made_from']['compilers'])
        self.assertFalse(one['failed'])
        self.assertIsNone(result.get('shop'))
        self.assertEqual((one['asked']['warm_up_seconds'], one['asked']['warmed_up_in']), (0, 0))
        for each in ('tool', 'server'):  # this process gave them its own
            self.assertEqual(numbers(result[each]['runs_on']), os.sched_getaffinity(0))
        self.assertEqual(os.listdir(self.folder), ['one.json'])

    def test_it_tells_one_start_of_a_server_from_another(self):
        begun = []
        for _ in range(2):
            before = time.clock_gettime(time.CLOCK_BOOTTIME)
            with server(1000, 4711) as told:
                after = time.clock_gettime(time.CLOCK_BOOTTIME)
                for _ in range(2):
                    self.assertEqual(load(told[0], '--result', self.name).returncode, 0)
                    its = self.read()['server']
                    begun.append(its['start'])
                    # A process number comes again some day; with its time it does not.
                    at = float(its['start'].split(', ')[1].split()[0])
                    self.assertTrue(before - 0.02 <= at <= after + 0.02, (before, at, after))
                    self.assertEqual(its['arguments'][1:], ['(not kept)'] * 2)
                    self.assertNotIn(os.path.expanduser('~'), its['arguments'][0])
                    os.unlink(self.name)
        self.assertRegex(begun[0], r"^\d+, \d+\.\d\d s after the computer's$")
        self.assertEqual(begun[0], begun[1])
        self.assertEqual(begun[2], begun[3])
        self.assertNotEqual(begun[0], begun[2])

    def test_a_query_is_in_no_part_of_it(self):
        with server(1000) as told:
            done = subprocess.run(
                [PROGRAMS['load'], 'http://127.0.0.1:%d/?key=sesame' % told[0], '--threads=1',
                 '--seconds=1', '--runs=1', '--warm-up=0', '--result', self.name],
                capture_output=True, text=True, timeout=30, check=False)
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn('/?key=sesame\n', done.stdout)
        (one,) = self.read()['loads']
        address = 'http://127.0.0.1:%d/?...' % told[0]
        self.assertEqual(one['asked']['address'], address)
        self.assertTrue(one['report'].startswith('\n' + address + '\n'), one['report'])
        with open(self.name, encoding='utf-8') as f:
            self.assertNotIn('sesame', f.read())

    def test_a_server_of_the_suite_brings_its_note(self):
        shop = os.path.join(self.folder, 'shop')
        shutil.copy(PROGRAMS['server'], shop)
        plain, PROGRAMS['server'] = PROGRAMS['server'], shop
        self.addCleanup(PROGRAMS.__setitem__, 'server', plain)
        built.note(shop, 'tokio', built.sources('tokio'))
        with server(1000) as told:
            done = load(told[0], '--connections=2', '--result', self.name)
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertEqual(self.read()['server']['made_from'],
                         {'sources': built.sources('tokio'), 'compilers': [],
                          **built.checked_out()})

    def test_a_file_that_is_there_stays_and_nothing_is_run(self):
        with open(self.name, 'w', encoding='utf-8') as f:
            f.write('mine')
        with server(1000) as told:
            done = load(told[0], '--result', self.name)
        self.assertEqual((done.returncode, done.stdout), (1, ''))
        self.assertIn('already, and it stays as it is: name another file', done.stderr)
        with open(self.name, encoding='utf-8') as f:
            self.assertEqual(f.read(), 'mine')
        self.assertEqual(os.listdir(self.folder), ['one.json'])

    def test_a_folder_that_is_not_there_is_told_before_the_runs(self):
        with server(1000) as told:
            done = load(told[0], '--result', os.path.join(self.folder, 'no/one.json'))
        self.assertEqual((done.returncode, done.stdout), (1, ''))
        self.assertIn('is there such a folder, and may you write there?', done.stderr)

    def test_a_run_that_fails_leaves_nothing(self):
        with server(1000) as told:
            port = told[0]
        done = load(port, '--result', self.name)  # nobody listens there any more
        self.assertEqual(done.returncode, 1)
        self.assertEqual(os.listdir(self.folder), [])

    def test_each_share_is_a_load_of_its_own_also_without_runs(self):
        with server(0, -1, 0, 400) as told:  # its one thread is a quarter of four processors
            done = load(told[0], '--connections=16', '--server-cpu=10,80',
                        '--server-processors=4', '--result', self.name)
        first, second = self.read()['loads']
        self.assertEqual([first['asked']['server_cpu'], second['asked']['server_cpu']], [10, 80])
        self.assertEqual(second['runs'], [])
        self.assertTrue(second['missing'])
        self.assertIn('80 %         -    ' + second['missing'], done.stdout)
        if first['missing']:  # other programs have the processors, as the tool says
            self.assertIn('10 %         -    ' + first['missing'], done.stdout)
            self.assertEqual(first['runs'], [])
        else:
            self.assertGreater(first['asked']['rate'], 0)
            self.assertEqual(len(first['runs']), 1)


def numbers(text):
    """Those of "0-3,8"."""
    out = set()
    for part in text.split(','):
        first, _, last = part.partition('-')
        out |= set(range(int(first), int(last or first) + 1))
    return out


def number_of_first(text, name):
    """The first value of a row of several."""
    return number(re.sub(r'(?m)^(%s +[0-9,]+) .*$' % name, r'\1', text), name)


if __name__ == '__main__':
    main()
