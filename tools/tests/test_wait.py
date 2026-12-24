"""tools/wait.py: the per-call cap, the resume command, --match and the exit statuses."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[2]
WAIT = ROOT / 'tools' / 'wait.py'


MARGIN_SECONDS = 5  # interpreter start-up and a loaded machine
DEFAULT_LIMIT_SECONDS = 10


def limit_for(args):
    """The harness's bound on one call: its --timeout plus a margin, else 10 s.

    Every waiting test passes a small --timeout, so a mutant that stops capping ends in
    seconds with status 124 (a failed check), not at this bound."""
    args = list(args)
    if '--timeout' in args:
        return float(args[args.index('--timeout') + 1]) + MARGIN_SECONDS
    return DEFAULT_LIMIT_SECONDS


def run(*args):
    """wait.py with ARGS from the repository root: (status, stdout)."""
    proc = subprocess.run([sys.executable, str(WAIT), *args], cwd=ROOT, text=True,
                          capture_output=True, timeout=limit_for(args))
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
        status, out = run('--file', str(self.log), '--until', 'ready', '--from-start',
                          '--timeout', '3')
        self.assertEqual(status, 0, out)
        self.assertIn('[ok] old line ready', out)

    def test_fail_line(self):
        self.log.write_text('boom: error\n')
        status, out = run('--file', str(self.log), '--until', 'ready', '--fail', 'error',
                          '--from-start', '--timeout', '3')
        self.assertEqual(status, 1, out)
        self.assertIn('[FAIL] failure line', out)

    def test_cap_ends_the_call_with_still_waiting(self):
        status, out = run('--file', str(self.log), '--until', 'never', '--cap', '0.5',
                          '--timeout', '3')
        self.assertEqual(status, 3, out)
        self.assertIn('[waiting] still waiting', out)
        args = resume_args(out)
        self.assertEqual(args[args.index('--offset') + 1], str(len('old line ready\n')))
        self.assertLess(float(args[args.index('--timeout') + 1]), 3)

    def test_resume_sees_a_line_written_between_calls(self):
        status, out = run('--file', str(self.log), '--until', 'ready', '--cap', '0.3',
                          '--timeout', '3')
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
                          '--cap', '0.3', '--timeout', '3')
        self.assertEqual(status, 3, out)
        with self.log.open('a') as f:
            f.write('dy\n')
        status, out = run(*resume_args(out))
        self.assertEqual(status, 0, out)
        self.assertIn('[ok] almost ready', out)

    def test_resume_drops_from_start(self):
        status, out = run('--file', str(self.log), '--until', 'never', '--from-start',
                          '--cap', '0.3', '--timeout', '3')
        self.assertEqual(status, 3, out)
        self.assertNotIn('--from-start', resume_args(out))

    def test_abbreviated_options_are_refused(self):
        # An abbreviation (--time for --timeout) would escape the resume command's
        # rewrite and appear twice in it.
        status, out = run('--exists', str(self.log), '--time', '3')
        self.assertEqual(status, 2, out)

    def test_cap_zero_waits_the_whole_timeout(self):
        status, out = run('--file', str(self.log), '--until', 'never', '--cap', '0',
                          '--timeout', '0.5')
        self.assertEqual(status, 124, out)

    def test_timeout_under_the_cap_is_a_timeout(self):
        status, out = run('--exists', str(self.log) + '.missing', '--timeout', '0.3')
        self.assertEqual(status, 124, out)
        self.assertIn('timed out', out)


class Started:
    """wait.py running in the background, unbuffered, for a test that acts once it has
    printed its `[wait]` line: the line, not a timer, says the processes were found, so
    a loaded machine that starts the interpreter late cannot reorder the two (a kill on a
    0.3 s timer once landed before wait.py looked, and the test failed under load)."""

    def __init__(self, *args):
        self.args = args
        self.proc = subprocess.Popen([sys.executable, '-u', str(WAIT), *args], cwd=ROOT,
                                     text=True, stdout=subprocess.PIPE,
                                     stderr=subprocess.STDOUT)
        self.first = self.proc.stdout.readline()  # '' when wait.py ended without a line

    def finish(self):
        """(status, every line printed), wait.py having been given its bound to end."""
        try:
            rest, _ = self.proc.communicate(timeout=limit_for(self.args))
        finally:
            self.proc.kill()
            self.proc.wait()
        return self.proc.returncode, self.first + rest


def sleeper_of(seconds):
    """(a `sleep` command, the pattern of it alone): --match searches the machine's every
    process, the sleeps of another run of these tests included, so its time ends in this
    process's PID."""
    time_of = '%d.%07d' % (seconds, os.getpid())
    return ['sleep', time_of], '^sleep %s$' % time_of.replace('.', r'\.')


class Match(unittest.TestCase):
    def test_waits_for_the_matching_process(self):
        sleep, pattern = sleeper_of(7)
        sleeper = subprocess.Popen(sleep)
        try:
            waiting = Started('--match', pattern, '--cap', '20', '--timeout', '4')
            self.assertIn('1 process(es) match', waiting.first)
            time.sleep(0.3)  # long enough for a wait.py that does not wait to have ended
            self.assertIsNone(waiting.proc.poll(), 'wait.py ended with the process alive')
            sleeper.kill()
            status, out = waiting.finish()
            self.assertEqual(status, 0, out)
            self.assertIn('process %d ended' % sleeper.pid, out)
        finally:
            sleeper.kill()
            sleeper.wait()

    def test_waits_for_every_matching_process(self):
        sleep, pattern = sleeper_of(8)
        first = subprocess.Popen(sleep)
        second = subprocess.Popen(sleep)
        try:
            waiting = Started('--match', pattern, '--cap', '1.5', '--timeout', '4')
            self.assertIn('2 process(es) match', waiting.first)
            first.kill()
            status, out = waiting.finish()
            self.assertEqual(status, 3, out)
        finally:
            for proc in (first, second):
                proc.kill()
                proc.wait()

    def test_still_running_is_still_waiting(self):
        sleep, pattern = sleeper_of(9)
        sleeper = subprocess.Popen(sleep)
        try:
            status, out = run('--match', pattern, '--cap', '0.3', '--timeout', '3')
            self.assertEqual(status, 3, out)
            self.assertIn('--match', resume_args(out))
        finally:
            sleeper.kill()
            sleeper.wait()

    def test_no_match_fails(self):
        status, out = run('--match', r'^no such process 0xdead$', '--timeout', '3')
        self.assertEqual(status, 1, out)
        self.assertIn('no running process matches', out)

    def test_does_not_match_itself_or_its_shell(self):
        # The pattern finds its own text in this script's command line and the shell's.
        proc = subprocess.run(['sh', '-c',
                               '"$0" "$1" --match "zz.*qq-self" --cap 2 --timeout 3',
                               sys.executable, str(WAIT)], cwd=ROOT, text=True,
                              capture_output=True, timeout=3 + MARGIN_SECONDS)
        self.assertEqual(proc.returncode, 1, proc.stdout)
        self.assertIn('no running process matches', proc.stdout)


if __name__ == '__main__':
    unittest.main()
