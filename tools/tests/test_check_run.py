"""check.py's `run`: the log, the status, and no process left behind by a run with a time
limit. Mutations: tools/tests/check_mutations.json."""
import contextlib
import io
import os
from pathlib import Path
import signal
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check


def alive(pid):
    try:
        return Path('/proc/%d/stat' % pid).read_text().rpartition(')')[2].split()[0] not in 'ZX'
    except OSError:
        return False


class OneSeed(unittest.TestCase):
    def test_a_run_that_names_a_case_keeps_the_seed_on_windows_too(self):
        env = {'VTR_SEED': '7'}
        check.seed_for_one_case('a case', env)
        self.assertEqual(env, {'VTR_SEED': '7', 'WSLENV': 'VTR_SEED'})
        env = {'VTR_SEED': '7', 'WSLENV': 'A/p'}
        check.seed_for_one_case('a case', env)
        self.assertEqual(env['WSLENV'], 'A/p:VTR_SEED')
        env = {'VTR_SEEDS': '7-9'}
        check.seed_for_one_case('a case', env)
        self.assertEqual(env, {'VTR_SEEDS': '7-9', 'WSLENV': 'VTR_SEEDS'})

    def said(self, case, env):
        with contextlib.redirect_stderr(io.StringIO()) as said:
            check.seed_for_one_case(case, env)
        return said.getvalue()

    def test_any_other_run_goes_without_it_and_says_so(self):
        env = {'VTR_SEED': '7', 'A': 'b'}
        self.assertEqual(self.said(None, env),
                         'check.py: VTR_SEED=7 is not used here, it is for one named case: '
                         'VTR_SEED=7 tools/check.py test NAME "CASE"\n')
        self.assertEqual(env, {'A': 'b'})
        self.assertEqual(self.said(None, env), '')
        self.assertEqual(self.said('a case', env), '')
        self.assertEqual(env, {'A': 'b'})
        self.assertEqual(self.said('a case', {'VTR_SEED': '7'}), '')
        env = {'VTR_SEEDS': '7-9'}
        self.assertIn('VTR_SEEDS=7-9 is not used here, ', self.said(None, env))
        self.assertEqual(env, {})


class Run(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.log, self.pid = Path(tmp.name, 'run.log'), Path(tmp.name, 'pid')

    def sh(self, script, **kwargs):
        return check.run(['sh', '-c', script], str(self.log), **kwargs)[:2]

    def test_output_and_status_are_the_command_s_with_a_limit_and_without(self):
        script = 'echo "$A"; echo err >&2; pwd; exit 7'
        env = dict(os.environ, A='out')
        want = '$ sh -c %s\nout\nerr\n%s\n' % (script, check.ROOT)
        self.assertEqual(self.sh(script, env=env), (7, want))
        self.assertEqual(self.sh(script, env=env, timeout=60), (7, want))
        self.assertEqual(self.log.read_text(), want)

    @unittest.skipUnless(sys.platform == 'linux', 'only Linux ends what a run left')
    def test_a_run_past_its_limit_ends_what_the_command_started(self):
        # `sh` waits for the sleep as ctest waits for a test: ending only `sh` leaves it.
        status, out = self.sh('sleep 60 & echo $! > %s; echo begun; wait' % self.pid, timeout=1)
        pid = int(self.pid.read_text())
        left = alive(pid)
        if left:
            os.kill(pid, signal.SIGKILL)
        self.assertFalse(left)
        self.assertEqual(status, 124)
        self.assertTrue(out.endswith('\nbegun\n\ncheck.py: timed out after 1 s\n'), out)


if __name__ == '__main__':
    unittest.main()
