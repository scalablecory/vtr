#!/usr/bin/env python3
"""The file that load --result leaves: it has what the page said, compare.py reads it, and nothing
of anybody's is lost or told.

Usage: load_result_test.py LOAD PLAIN_SERVER
"""
import json
import os
import re
import shutil
import sys
import tempfile
import unittest

from running import PROGRAMS, load, main, number, server

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '../..'))
import built  # noqa: E402
import compare  # noqa: E402


class Result(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = folder.name
        self.name = os.path.join(folder.name, 'one.json')

    def read(self):
        with open(self.name, encoding='utf-8') as f:
            return json.load(f)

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
        side = compare.Side([one])
        self.assertEqual(len(side.runs), 2)
        for name, per_mille in (('P50', 500), ('P90', 900), ('P99', 990)):
            values, _ = side.times(per_mille)
            told_here = [compare.time_text(value) for value in (min(values), max(values))]
            row = re.search(r'^latency %s +.*$' % name, done.stdout, re.M).group(0)
            self.assertEqual(re.split(r'  +', row)[2:], told_here)
        self.assertAlmostEqual(compare.median(side.rate()),
                               number_of_first(done.stdout, 'requests a second'), delta=1)
        for each in one['runs']:
            self.assertEqual(sum(each['latency']['counts']), each['right'])
        self.assertGreater(result['on']['processors'], 0)
        self.assertGreaterEqual(result['on']['load_before'], 0)
        self.assertEqual(result['tool']['threads'], 1)
        self.assertTrue(result['server']['name'].startswith('load_plain'))
        self.assertEqual(result['server']['threads'], 1)
        self.assertEqual(result['server']['made_from']['commit'], '')
        self.assertTrue(result['tool']['made_from']['compilers'])
        self.assertEqual(os.listdir(self.folder), ['one.json'])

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


def number_of_first(text, name):
    """The first value of a row of several."""
    return number(re.sub(r'(?m)^(%s +[0-9,]+) .*$' % name, r'\1', text), name)


if __name__ == '__main__':
    main()
