"""libraries/net/dns/examples/small_network.py: what `run` makes of an example that fails.
Mutations: tools/tests/usage_mutations.json."""
import contextlib
import importlib.util
import io
from pathlib import Path
import subprocess
import sys
import unittest
from unittest import mock

PATH = Path(__file__).resolve().parents[2] / 'libraries/net/dns/examples/small_network.py'
spec = importlib.util.spec_from_file_location('small_network', PATH)
small_network = importlib.util.module_from_spec(spec)
spec.loader.exec_module(small_network)

NO_RING = 'this system does not allow io_uring'


class Loses(unittest.TestCase):
    """`loses` over an example that prints its words, and asks at its end whether that went well
    or does not."""

    def ends(self, code):
        with mock.patch.object(sys, 'argv', ['x.py', sys.executable, '-c', code]):
            small_network.loses('a word')

    def test_an_example_that_says_that_its_output_is_lost(self):
        self.ends('import os, sys\ntry: os.write(1, sys.argv[1].encode())\n'
                  'except OSError: sys.exit("lost")')

    def test_one_that_does_not_know(self):
        with self.assertRaises(SystemExit) as ended:
            self.ends('import os, sys\ntry: os.write(1, sys.argv[1].encode())\n'
                      'except OSError: pass')
        self.assertIn('output to a full disk', str(ended.exception))


class Run(unittest.TestCase):
    def run_it(self, printed, status):
        """What `run` prints of a program that prints that and ends so, and how it ends."""
        code = 'import sys; print(sys.argv[1]); sys.exit(int(sys.argv[2]))'
        out, ended = io.StringIO(), None
        with contextlib.redirect_stdout(out), \
                mock.patch.object(sys, 'argv', ['x.py', sys.executable, '-c', code]):
            try:
                small_network.run(printed, str(status))
            except (SystemExit, subprocess.CalledProcessError) as e:
                ended = e
        return out.getvalue().split(f' {status}\n', 1)[1], ended  # after the command line

    def test_a_system_without_io_uring_is_a_skip_that_says_why(self):
        out, ended = self.run_it(NO_RING, 1)
        self.assertIsInstance(ended, SystemExit)
        self.assertEqual(ended.code, 77)
        self.assertEqual(out, NO_RING + '\nSKIP: ' + NO_RING + '\n')

    def test_any_other_failure_stays_one(self):
        for printed, status in ((NO_RING, 2), ('no sockets', 1), (NO_RING + ' twice', 1),
                                ('printer has address\n' + NO_RING, 1)):
            with self.subTest(printed=printed, status=status):
                out, ended = self.run_it(printed, status)
                self.assertIsInstance(ended, subprocess.CalledProcessError)
                self.assertEqual(out, printed + '\n')

    def test_a_program_that_works_goes_on(self):
        self.assertEqual(self.run_it('found', 0), ('found\n', None))


if __name__ == '__main__':
    unittest.main()
