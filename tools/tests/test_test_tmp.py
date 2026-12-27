"""tools/test_tmp.py: each test's own temporary directory, what is said of a file left there, and
what `check.py test` does with it. Mutations: tools/tests/test_jobs_mutations.json."""
import argparse
import contextlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402
import test_tmp  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
# A process that runs one failed test, which leaves a log.
FAILS = '''
import sys
sys.path[:0] = [%r]
import test_tmp
folder = test_tmp.given('p')[1]
open(folder + '/log', 'w').close()
print(test_tmp.left(folder, %s))
'''


class TestTmp(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.dir = Path(d.name)
        self.addCleanup(test_tmp.base.cache_clear)
        test_tmp.base.cache_clear()
        for one in (patch.object(test_tmp.run_dir.tempfile, 'gettempdir', return_value=d.name),
                    patch.object(test_tmp.run_dir, 'kept', set())):
            one.start()
            self.addCleanup(one.stop)

    def test_each_test_has_a_directory_of_its_own(self):
        (env, one), (other, two) = test_tmp.given('p', {'A': '1'}), test_tmp.given('p')
        self.assertEqual(env, {'A': '1', 'TMPDIR': one})
        self.assertEqual((other['TMPDIR'], other['PATH']), (two, os.environ['PATH']))
        self.assertNotEqual(one, two)
        for folder in (one, os.path.dirname(one)):
            self.assertEqual(os.stat(folder).st_mode & 0o7777, 0o1777)
        self.assertEqual([Path(one).parents[1], os.listdir(one)], [self.dir, []])

    def test_what_is_left_is_named_and_deleted(self):
        folder = test_tmp.given('p')[1]
        self.assertIsNone(test_tmp.left(folder, False))
        self.assertFalse(os.path.exists(folder))
        folder = test_tmp.given('p')[1]
        for name in 'gfedcba':
            Path(folder, name).mkdir()
        self.assertEqual(test_tmp.left(folder, False), 'a, b, c, d, e and 2 more')
        self.assertFalse(os.path.exists(folder))

    def test_a_failed_test_s_stays_until_the_next_run(self):
        def run(failed):
            return subprocess.run([sys.executable, '-c', FAILS % (str(ROOT / 'tools'), failed)],
                                  env=dict(os.environ, TMPDIR=str(self.dir)), check=True,
                                  capture_output=True, text=True).stdout.strip()
        said = run(True)
        self.assertRegex(said, r'^log, in %s/vtr-t-\w+/1$' % self.dir)
        self.assertTrue(os.path.exists(said.split(' in ')[1] + '/log'))
        self.assertEqual(run(False), 'log')
        self.assertEqual(os.listdir(self.dir), [])
        # One that failed and left nothing leaves nothing.
        folder = test_tmp.given('p')[1]
        self.assertIsNone(test_tmp.left(folder, True))
        self.assertFalse(os.path.exists(folder) or test_tmp.run_dir.kept)

    def test_a_windows_program_finds_it_too(self):
        def said(argv, **_):
            return subprocess.CompletedProcess(argv, 0, {
                'cmd.exe': 'C:\\Temp\n', 'wslpath': '%s\n' % self.dir}[argv[0]])
        with patch.object(test_tmp.subprocess, 'run', side_effect=said) as run:
            env, folder = test_tmp.given('windows-clang', {'WSLENV': 'A/p'})
            self.assertEqual(run.call_args.args[0][-1], 'C:\\Temp')
        self.assertEqual(env, {'TMP': folder, 'TEMP': folder, 'WSLENV': 'A/p:TMP/p:TEMP/p'})
        self.assertEqual(Path(folder).parents[1], self.dir)

    def test_without_a_windows_there_is_none(self):
        with patch.object(test_tmp.subprocess, 'run', side_effect=FileNotFoundError):
            self.assertEqual(test_tmp.given('windows-clang', {'A': '1'}), ({'A': '1'}, None))
        self.assertIsNone(test_tmp.left(None, False))

    def test_check_test_names_the_test_that_left_something(self):
        def run(_, log, env=None, **__):
            Path(env['TMPDIR'], 'vtr_wav_7').touch()
            return self.status, 'x: 1 test(s), 0 failed\n', 0.1
        args = argparse.Namespace(filter=None, timeout=None, show=None)
        for self.status, more in ((0, ''), (8, ', in %s' % self.dir)):
            with contextlib.redirect_stdout(io.StringIO()) as out, \
                    patch.object(check, 'run', side_effect=run), \
                    patch.object(check, 'keep_failed', side_effect=lambda log: log):
                self.assertEqual(check.run_one_test(args, 'p', '/b', 'x', ['/b/x'], {}),
                                 int(self.status != 0))
            self.assertIn('\n[note] test p x left in the temporary directory: vtr_wav_7' + more,
                          out.getvalue())


if __name__ == '__main__':
    unittest.main()
