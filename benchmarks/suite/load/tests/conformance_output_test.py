#!/usr/bin/env python3
"""What conformance.py leaves behind of a run that ends without a verdict. No database and no server
runs.

Usage: conformance_output_test.py
"""
import contextlib
import io
import os
import signal
import subprocess
import sys
import tempfile
import time
import types
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
SUITE = os.path.join(HERE, '../..')
sys.path[:0] = [HERE, SUITE]
import conformance  # noqa: E402
import database  # noqa: E402
import kept_output  # noqa: E402


class Test(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix='conformance-output-')
        self.addCleanup(folder.cleanup)
        self.folder = folder.name
        self.kept = os.path.join(self.folder, kept_output.FOLDER)

    def ends(self, start, cases='', stop=lambda: None):
        """A run whose server starts so, and whose cases do that: its status, or what it raised,
        and what it printed as an error."""
        data = object.__new__(database.Databases)
        data.sockets = self.folder
        shop = types.SimpleNamespace(start=start, stop=stop, data=data)
        for name in ('server', 'postgres'):
            with open(os.path.join(self.folder, name + '.log'), 'w', encoding='utf-8') as f:
                f.write('said by the ' + name)
        said = io.StringIO()
        with (mock.patch.dict(os.environ, VTR_BENCH=self.folder),
              mock.patch.object(conformance, 'Shop', lambda *_: shop),
              mock.patch.object(conformance.asking, 'can', lambda way: True),
              mock.patch.object(conformance.Afterwards, 'test_nothing_was_written_into_the_home_of'
                                '_its_user', cases or (lambda self: None)),
              mock.patch.object(sys, 'argv', ['conformance.py', '--over', 'https', '--only', 'home',
                                              '--built-elsewhere', 'a-server']),
              mock.patch.object(signal, 'signal', lambda *_: None),
              contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(said)):
            try:
                return conformance.main(), said.getvalue()
            except BaseException as why:  # noqa: BLE001 - a test's end is looked at too
                return why, said.getvalue()

    def files(self):
        """Of the one run that was kept, {name: text}."""
        run, = os.listdir(self.kept)
        out = {}
        for name in os.listdir(os.path.join(self.kept, run)):
            with open(os.path.join(self.kept, run, name), encoding='utf-8') as f:
                out[name] = f.read()
        return out

    def test_a_server_that_does_not_start_leaves_its_output_and_the_logs(self):
        def start():
            raise database.Missing('it did not start')

        def stop():  # as the next run would
            with open(os.path.join(self.folder, 'server.log'), 'w', encoding='utf-8'):
                pass
        status, said = self.ends(start, stop=stop)
        files = self.files()
        self.assertEqual(status, 1)
        self.assertEqual(files['server.log'], 'said by the server')
        self.assertEqual(files['postgres.log'], 'said by the postgres')
        self.assertIn('== over https\n', files['output.txt'])
        self.assertIn('--only home --built-elsewhere a-server\n', files['output.txt'])
        self.assertIn('conformance: it did not start\n', files['output.txt'])
        # The last line is the reason, which suite.py shows.
        self.assertEqual(said.splitlines()[-1], 'conformance: it did not start')
        self.assertEqual(said.count(self.kept), 1)

    def test_what_nobody_expected_is_kept_with_its_trace(self):
        def case(_):
            raise KeyboardInterrupt('in a case')
        why, said = self.ends(lambda: None, case)
        self.assertIsInstance(why, KeyboardInterrupt)
        self.assertIn('KeyboardInterrupt: in a case\n', self.files()['output.txt'])
        self.assertIn(self.kept, said)

    def test_a_run_with_a_verdict_leaves_nothing(self):
        def fails(self):
            self.fail('no')
        for case, status in ((None, 0), (fails, 1)):
            self.assertEqual(self.ends(lambda: None, case), (status, ''))
            self.assertEqual(os.listdir(self.kept), [])

    def test_a_run_that_is_killed_leaves_what_it_said(self):
        program = ('import sys, time; sys.path.insert(0, %r); import kept_output\n'
                   'with kept_output.Output(%r):\n'
                   '    print("so far")\n'
                   '    print("there", file=sys.__stderr__, flush=True); time.sleep(20)'
                   % (SUITE, self.folder))
        with subprocess.Popen([sys.executable, '-c', program], stderr=subprocess.PIPE,
                              stdout=subprocess.DEVNULL) as run:
            self.assertEqual(run.stderr.readline(), b'there\n')
            run.kill()
        self.assertIn('so far\n', self.files()['output.txt'])

    def test_the_newest_runs_are_kept(self):
        for n in range(kept_output.MOST + 5):
            os.makedirs(os.path.join(self.kept, '2020%04d' % n))
        with contextlib.redirect_stderr(io.StringIO()), kept_output.Output(self.folder) as output:
            pass
        there = sorted(os.listdir(self.kept))
        self.assertEqual(len(there), kept_output.MOST)
        self.assertEqual(there[0], '20200006')
        self.assertEqual(there[-1], os.path.basename(output.place))
        self.assertLess(there[-1], time.strftime('%Y%m%dT~', time.gmtime()))


if __name__ == '__main__':
    unittest.main()
