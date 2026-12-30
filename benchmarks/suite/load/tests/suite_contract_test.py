#!/usr/bin/env python3
"""../../suite_contract.py with a conformance.py that is made up here: what it asks of which
program, what it keeps, and when suite.py takes that in place of asking again.

Usage: suite_contract_test.py
"""
import contextlib
import io
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, '../..')]
import suite  # noqa: E402
import suite_contract  # noqa: E402
import suite_page  # noqa: E402
import suite_rows  # noqa: E402

# It writes its words and one setting down, and ends as the file `ends` says for its program.
CONFORMANCE = '''import json, os, sys
folder = os.path.dirname(os.path.abspath(__file__))
words = sys.argv[1:]
with open(folder + '/asked', 'a', encoding='utf-8') as f:
    f.write(json.dumps([words, os.environ.get('A_SETTING', ''),
                        sorted(os.sched_getaffinity(0))]) + '\\n')
with open(folder + '/ends', encoding='utf-8') as f:
    ends = json.load(f)
name = next(os.path.basename(word) for word in words if word.startswith(folder))
status, text = ends.get(name, [0, 'h2    passed'])
print(text)
sys.exit(status)
'''
NAMES = ('vtr', 'vtr-techempower', 'tokio', 'tokio-techempower')


class ContractTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.place, self.folder = temporary.name, os.path.join(temporary.name, 'contract')
        for name, text in (('conformance.py', CONFORMANCE), ('ends', '{}'),
                           *((name, name) for name in NAMES)):
            self.write(name, text)
        for name, new in (('HERE', self.place), ('not_built', lambda _: '')):
            self.addCleanup(setattr, suite, name, getattr(suite, name))
            setattr(suite, name, new)
        self.words = ['--servers', 'vtr,tokio', '--division', '1/1/1', *(
            word for name in NAMES for word in ('--program', '%s=%s/%s' % (
                name, self.place, name)))]

    def write(self, name, text):
        with open(os.path.join(self.place, name), 'w', encoding='utf-8') as f:
            f.write(text)

    def asked(self):
        """What the made up program was asked since the last call: (words, setting, processors)."""
        name = os.path.join(self.place, 'asked')
        if not os.path.exists(name):
            return []
        with open(name, encoding='utf-8') as f:
            out = [json.loads(line) for line in f]
        os.remove(name)
        return out

    def go(self, *more):
        """Whether all passed, and what it says."""
        with contextlib.redirect_stdout(io.StringIO()) as said:
            well = suite_contract.asked_for([self.folder, *self.words, *more]).run()
        return well, said.getvalue()

    def measured(self, name, *more):
        """A Suite that has begun, as suite.py makes it for one row."""
        rows = suite.asked_for([os.path.join(self.place, name), *self.words, '--contract',
                                self.folder, '--rows', 'me,at-once,db', *more])
        for its in rows.made.values():
            its.load = os.path.join(self.place, 'conformance.py')  # any file: no load is made
            its.begin()
        return rows.made

    def why(self, its, name):
        with contextlib.redirect_stdout(io.StringIO()):
            return its.conforms(name)

    def test_both_programs_of_each_server_are_asked_by_every_way(self):
        well, said = self.go()
        self.assertTrue(well)
        asked = self.asked()
        self.assertEqual([words[:6] for words, *_ in asked], [
            ['--part', part, '--over', 'http1,https,h2c,h2,h3', '--built-elsewhere',
             os.path.join(self.place, name)]
            for part, name in (('shop', 'vtr'), ('shop', 'tokio'),
                               ('techempower', 'vtr-techempower'),
                               ('techempower', 'tokio-techempower'))])
        server = suite.one_of_each_core(os.sched_getaffinity(0))[:1]
        self.assertEqual({tuple(where) for *_, where in asked}, {tuple(server)})
        for line in ('vtr, its shop: passed', "Tokio, TechEmpower's tests: passed",
                     'All do what the contract says.'):
            self.assertIn(line, said)
        with open(self.folder + '/page.txt', encoding='utf-8') as f:
            self.assertEqual(f.read().count(': passed\n'), 4)

    def test_what_failed_is_told_and_alone_asked_again(self):
        self.write('ends', json.dumps({
            'vtr-techempower': [1, 'FAIL: queries wait three times\nit ended'],
            'tokio': [3, 'http1 passed\nh3    not run: no curl that speaks HTTP/3']}))
        well, said = self.go()
        self.assertFalse(well)
        self.assertEqual(len(self.asked()), 4)  # the others are asked after the one that failed
        self.assertIn("vtr, TechEmpower's tests: FAILED: it does not do what the contract says: "
                      'FAIL: queries wait three times\n', said)
        self.assertIn('Tokio, its shop: passed\n  h3    not run: no curl that speaks HTTP/3', said)
        self.assertNotIn('All do what', said)
        self.assertEqual(self.why(self.measured('a')['db'], 'vtr'),
                         'it does not do what the contract says: FAIL: queries wait three times')
        self.assertEqual(self.asked(), [])
        self.write('ends', '{}')
        self.assertTrue(self.go()[0])
        self.assertEqual([words[1] for words, *_ in self.asked()], ['techempower'])

    def test_the_measurement_does_not_ask_the_same_again(self):
        self.go()
        self.asked()
        for name, more in (('all', []), ('one', ['--ways', 'h2'])):
            for its in self.measured(name, *more).values():
                for server in its.servers:
                    self.assertEqual(self.why(its, server), '')
        self.assertEqual(self.asked(), [])
        # The page is made from the folder of the measurement alone.
        its = self.measured('one', '--ways', 'h2')['db']
        self.assertTrue(os.path.exists(its.conformance_note('vtr')))
        self.assertTrue(its.conformance_note('vtr').startswith(self.place + '/one/'))

    def test_what_is_not_the_same_is_asked(self):
        self.go()
        found = os.path.join(self.place, 'settings.json')
        division = suite.Division('1/1/1', suite.one_of_each_core(os.sched_getaffinity(0)))
        suite.keep_json(found, {
            'division': [division.server, division.tool, division.databases],
            'servers': {name: {'arguments': ['--connections', '8'],
                               'environment': {'A_SETTING': 'found'}, 'note': ''}
                        for name in ('vtr', 'tokio', 'vtr-techempower')}})
        self.asked()
        made = self.measured('settings', '--settings', found)
        for _ in range(2):
            for its in made.values():
                self.why(its, 'tokio')
        # Tokio's program for TechEmpower's tests takes no settings, so it is the same.
        (words, setting, _), = self.asked()
        self.assertEqual((words[-3:], setting), (
            [os.path.join(self.place, 'tokio'), '--connections', '8'], 'found'))
        self.write('tokio', 'built anew')
        its = self.measured('program')['me']
        self.why(its, 'tokio')
        self.why(its, 'vtr')
        self.assertEqual(len(self.asked()), 1)
        os.remove(os.path.join(self.folder, 'page.txt'))
        for name in os.listdir(self.folder):  # as if it had been asked by one way alone
            if name.endswith('.json'):
                note = suite.read_json(os.path.join(self.folder, name))
                suite.keep_json(os.path.join(self.folder, name), {**note, 'ways': ['h2']})
        self.why(self.measured('h2', '--ways', 'h2')['me'], 'vtr')
        self.assertEqual(self.asked(), [])
        self.why(self.measured('more', '--ways', 'h2,h3')['me'], 'vtr')
        self.assertEqual(len(self.asked()), 1)

    def test_other_processors_are_asked(self):
        there = suite.one_of_each_core(os.sched_getaffinity(0))
        if len(there) < 4:
            self.skipTest('it takes four cores')
        self.go()
        self.asked()
        self.words[3] = '2/1/1'
        self.why(self.measured('two')['me'], 'vtr')
        self.assertEqual(len(self.asked()), 1)

    def test_a_folder_that_is_not_there_is_refused(self):
        with self.assertRaisesRegex(suite.Cannot, '--contract: there is no folder'):
            self.measured('a')

    def test_its_rows_have_all_ways_and_are_of_both_parts(self):
        rows = [suite_rows.ROWS[row] for row in suite_contract.PARTS]
        self.assertEqual([row.part for row in rows], list(suite.conformance.PARTS))
        self.assertEqual({row.ways for row in rows}, {tuple(suite_page.WAYS)})


if __name__ == '__main__':
    unittest.main()
