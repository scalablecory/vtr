"""tools/wait.py: the per-call cap, the resume command, --match and the exit statuses."""
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[2]
WAIT = ROOT / 'tools' / 'wait.py'


def run(*args, timeout=30):
    """wait.py with ARGS from the repository root: (status, stdout)."""
    proc = subprocess.run([sys.executable, str(WAIT), *args], cwd=ROOT, text=True,
                          capture_output=True, timeout=timeout)
    return proc.returncode, proc.stdout


def resume_args(stdout):
    """The arguments of the resume command a [waiting] line prints."""
    line = next(l for l in stdout.splitlines() if l.startswith('[waiting]'))
    words = shlex.split(line.split('resume: ', 1)[1])
    assert words[0] == 'tools/wait.py', words
    return words[1:]


class Log(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.log = Path(self.dir.name) / 'job.log'
        self.log.write_text('old line ready\n')

    def tearDown(self):
        self.dir.cleanup()

    def test_until_ignores_lines_before_the_call(self):
        status, out = run('--file', str(self.log), '--until', 'ready', '--timeout', '0.5')
        self.assertEqual(status, 124, out)

    def test_until_from_start(self):
        status, out = run('--file', str(self.log), '--until', 'ready', '--from-start')
        self.assertEqual(status, 0, out)
        self.assertIn('[ok] old line ready', out)

    def test_fail_line(self):
        self.log.write_text('boom: error\n')
        status, out = run('--file', str(self.log), '--until', 'ready', '--fail', 'error',
                          '--from-start')
        self.assertEqual(status, 1, out)
        self.assertIn('[FAIL] failure line', out)

    def test_cap_ends_the_call_with_still_waiting(self):
        began = time.monotonic()
        status, out = run('--file', str(self.log), '--until', 'never', '--cap', '0.5',
                          '--timeout', '60')
        self.assertLess(time.monotonic() - began, 10)
        self.assertEqual(status, 3, out)
        self.assertIn('[waiting] still waiting', out)
        args = resume_args(out)
        self.assertEqual(args[args.index('--offset') + 1], str(len('old line ready\n')))
        self.assertLess(float(args[args.index('--timeout') + 1]), 60)

    def test_resume_sees_a_line_written_between_calls(self):
        status, out = run('--file', str(self.log), '--until', 'ready', '--cap', '0.3')
        self.assertEqual(status, 3, out)
        with self.log.open('a') as f:
            f.write('now ready\n')
        status, out = run(*resume_args(out))
        self.assertEqual(status, 0, out)
        self.assertIn('[ok] now ready', out)

    def test_resume_searches_a_partial_line_again(self):
        with self.log.open('a') as f:
            f.write('almost rea')
        status, out = run('--file', str(self.log), '--until', 'almost ready', '--from-start',
                          '--cap', '0.3')
        self.assertEqual(status, 3, out)
        with self.log.open('a') as f:
            f.write('dy\n')
        status, out = run(*resume_args(out))
        self.assertEqual(status, 0, out)
        self.assertIn('[ok] almost ready', out)

    def test_resume_drops_from_start(self):
        status, out = run('--file', str(self.log), '--until', 'never', '--from-start',
                          '--cap', '0.3')
        self.assertEqual(status, 3, out)
        self.assertNotIn('--from-start', resume_args(out))

    def test_cap_zero_waits_the_whole_timeout(self):
        status, out = run('--file', str(self.log), '--until', 'never', '--cap', '0',
                          '--timeout', '0.5')
        self.assertEqual(status, 124, out)

    def test_timeout_under_the_cap_is_a_timeout(self):
        status, out = run('--exists', str(self.log) + '.missing', '--timeout', '0.3')
        self.assertEqual(status, 124, out)
        self.assertIn('timed out', out)


class Match(unittest.TestCase):
    def test_waits_for_the_matching_process(self):
        sleeper = subprocess.Popen(['sleep', '7.31415'])
        try:
            began = time.monotonic()
            killer = subprocess.Popen(['sh', '-c', 'sleep 0.5; kill %d' % sleeper.pid])
            status, out = run('--match', r'^sleep 7\.31415$', '--cap', '20')
            killer.wait()
            self.assertEqual(status, 0, out)
            self.assertIn('process %d ended' % sleeper.pid, out)
            self.assertGreater(time.monotonic() - began, 0.4)
        finally:
            sleeper.kill()
            sleeper.wait()

    def test_waits_for_every_matching_process(self):
        first = subprocess.Popen(['sleep', '7.16180'])
        second = subprocess.Popen(['sleep', '7.16180'])
        try:
            killer = subprocess.Popen(['sh', '-c', 'sleep 0.3; kill %d' % first.pid])
            status, out = run('--match', r'^sleep 7\.16180$', '--cap', '1.5')
            killer.wait()
            self.assertIn('2 process(es) match', out)
            self.assertEqual(status, 3, out)
        finally:
            for proc in (first, second):
                proc.kill()
                proc.wait()

    def test_still_running_is_still_waiting(self):
        sleeper = subprocess.Popen(['sleep', '7.27182'])
        try:
            status, out = run('--match', r'^sleep 7\.27182$', '--cap', '0.3')
            self.assertEqual(status, 3, out)
            self.assertIn('--match', resume_args(out))
        finally:
            sleeper.kill()
            sleeper.wait()

    def test_no_match_fails(self):
        status, out = run('--match', r'^no such process 0xdead$')
        self.assertEqual(status, 1, out)
        self.assertIn('no running process matches', out)

    def test_does_not_match_itself_or_its_shell(self):
        # The pattern finds its own text in this script's command line and the shell's.
        proc = subprocess.run(['sh', '-c', '"$0" "$1" --match "zz.*qq-self" --cap 2',
                               sys.executable, str(WAIT)], cwd=ROOT, text=True,
                              capture_output=True, timeout=30)
        self.assertEqual(proc.returncode, 1, proc.stdout)
        self.assertIn('no running process matches', proc.stdout)


if __name__ == '__main__':
    unittest.main()
