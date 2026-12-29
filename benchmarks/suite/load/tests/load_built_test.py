#!/usr/bin/env python3
"""The load tool measures no server of the suite that was built from other sources than those that
are there: the plain server stands in for one, with the note that build.py leaves beside each.

Usage: load_built_test.py LOAD PLAIN_SERVER
"""
import os
import shutil
import sys
import tempfile
import unittest

from running import PROGRAMS, load, main, server

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '../..'))
import built  # noqa: E402

NOW = 'was not built from the sources that are there now'
WELL = '\nrequests a second'


class Built(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        plain = PROGRAMS['server']
        self.shop = os.path.join(folder.name, 'shop')
        shutil.copy(plain, self.shop)
        PROGRAMS['server'] = self.shop
        self.addCleanup(PROGRAMS.__setitem__, 'server', plain)

    def measured(self, *more, before=lambda: None):
        with server(1000) as told:
            before()
            return load(told[0], '--connections=2', *more)

    def test_a_server_of_these_sources_is_measured(self):
        built.note(self.shop, 'tokio', built.sources('tokio'))
        done = self.measured()
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn(WELL, done.stdout)

    def test_one_of_other_sources_is_refused_unless_a_person_says_so(self):
        built.note(self.shop, 'tokio', 'the hash of a planted fault')
        done = self.measured()
        self.assertEqual(done.returncode, 2)
        self.assertEqual(done.stderr, 'load: %s %s: build it again. With --built-elsewhere it is '
                                      'measured all the same\n' % (self.shop, NOW))
        self.assertNotIn(WELL, done.stdout)
        done = self.measured('--built-elsewhere')
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn(WELL, done.stdout)

    def test_one_that_was_built_again_since_it_started_is_refused(self):
        built.note(self.shop, 'tokio', built.sources('tokio'))
        done = self.measured(before=lambda: os.remove(self.shop))
        self.assertEqual(done.returncode, 2)
        self.assertIn('shop was built again since this server started: start it again', done.stderr)

    def test_a_note_that_cannot_be_read_is_no_yes(self):
        with open(self.shop + '.sources', 'w', encoding='utf-8') as note:
            note.write('{')
        done = self.measured()
        self.assertEqual(done.returncode, 2)
        self.assertIn('shop was built could not be looked up', done.stderr)


if __name__ == '__main__':
    main()
