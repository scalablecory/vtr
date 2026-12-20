"""tools/perf/lock.py: `status` reads a note whose holder died as free, `status --watch N`
prints a line every N seconds until the lock is free, and `wait PID` returns when PID
exits. The lock file is the test's own, never ~/.cache/vtr/perf.lock.
Mutations: tools/tests/perf_lock_mutations.json."""
import contextlib
import importlib.util
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
_spec = importlib.util.spec_from_file_location('perf_lock', TOOLS / 'perf' / 'lock.py')
lock = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(lock)

# A child that takes the flock, writes a note naming PID (its own when NOTE_PID is 0),
# prints "held" and keeps it for SECONDS.
HOLD = r'''
import fcntl, os, sys, time
fd = os.open(sys.argv[1], os.O_RDWR | os.O_CREAT, 0o644)
fcntl.flock(fd, fcntl.LOCK_EX)
pid = int(sys.argv[3]) or os.getpid()
os.ftruncate(fd, 0)
os.pwrite(fd, ('bench (pid %d, now)' % pid).encode(), 0)
print('held', flush=True)
time.sleep(float(sys.argv[2]))
'''


def dead_pid():
    p = subprocess.run([sys.executable, '-c', 'import os; print(os.getpid())'],
                       capture_output=True, text=True, check=True)
    return int(p.stdout)


class Lock(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.path = os.path.join(self.dir.name, 'perf.lock')
        patch = mock.patch.object(lock, 'LOCK', self.path)
        patch.start()
        self.addCleanup(patch.stop)
        self.children = []

    def tearDown(self):
        for p in self.children:
            p.kill()
            p.wait()

    def hold(self, seconds, note_pid=0):
        p = subprocess.Popen([sys.executable, '-c', HOLD, self.path, str(seconds),
                              str(note_pid)], stdout=subprocess.PIPE, text=True)
        self.children.append(p)
        self.assertEqual(p.stdout.readline().strip(), 'held')
        return p

    def note(self, text):
        Path(self.path).write_text(text)

    def run_main(self, *argv):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = lock.main(list(argv))
        return code, out.getvalue()

    def test_no_lock_file_is_free(self):
        self.assertEqual(lock.state(), 'free')

    def test_a_held_lock_names_its_holder(self):
        p = self.hold(30)
        self.assertEqual(lock.state(), 'bench (pid %d, now)' % p.pid)
        code, out = self.run_main('status')
        self.assertEqual(code, 0)
        self.assertIn('lock: bench (pid %d, now)\n' % p.pid, out)

    def test_a_timed_out_waiter_preserves_the_holders_note(self):
        self.hold(30)
        note = lock.holder()
        with self.assertRaises(lock.Busy):
            with lock.measuring('queued measurement', wait=0):
                self.fail('a second measurement acquired the held lock')
        self.assertEqual(lock.holder(), note)
        self.assertEqual(lock.state(), note)

    def test_a_note_whose_holder_died_reads_as_free(self):
        pid = dead_pid()
        self.note('bench (pid %d, then)' % pid)
        self.assertEqual(lock.state(), 'free (stale note: bench (pid %d, then))' % pid)
        code, out = self.run_main('status')
        self.assertIn('lock: free (stale note: ', out)

    def test_a_note_of_a_live_process_without_the_flock_reads_as_free(self):
        self.note('bench (pid %d, then)' % os.getpid())
        self.assertTrue(lock.state().startswith('free (stale note: '))

    def test_a_held_flock_whose_note_names_a_dead_pid_reads_as_free(self):
        self.hold(30, note_pid=dead_pid())
        self.assertTrue(lock.state().startswith('free (stale note: '), lock.state())

    def test_watch_decides_on_the_state_it_printed(self):
        # The holder lets go between two readings: the old code printed "held", then read
        # "free" and exited, its last line still "held".
        readings = iter(['bench (pid 1, now)', 'free', 'free', 'free'])
        with mock.patch.object(lock, 'state', lambda: next(readings)):
            code, out = self.run_main('status', '--watch', '0.01', '--timeout', '5')
        self.assertEqual(code, 0, out)
        lines = out.splitlines()
        self.assertEqual(len(lines), 2, out)
        self.assertRegex(lines[0], r' lock: bench \(pid 1, now\);')
        self.assertRegex(lines[-1], r' lock: free;')

    def test_watch_prints_lines_until_the_lock_is_free(self):
        self.hold(0.6)
        start = time.monotonic()
        code, out = self.run_main('status', '--watch', '0.2', '--timeout', '20')
        self.assertEqual(code, 0, out)
        lines = out.splitlines()
        self.assertGreaterEqual(len(lines), 2, out)
        self.assertIn(' lock: bench (pid ', lines[0])
        self.assertRegex(lines[-1], r' lock: free[ ;]')
        self.assertRegex(lines[-1], r'; load \d+\.\d\d; builds: \d+$')
        self.assertLess(time.monotonic() - start, 15)

    def test_watch_gives_up_at_its_timeout(self):
        self.hold(30)
        code, out = self.run_main('status', '--watch', '0.2', '--timeout', '0.5')
        self.assertEqual(code, lock.EX_TEMPFAIL, out)
        self.assertIn('[lock] still held after 0.5 s', out)

    def test_wait_returns_when_the_process_exits(self):
        p = self.hold(0.6)
        code, out = self.run_main('wait', str(p.pid), '--every', '0.2', '--timeout', '20')
        self.assertEqual(code, 0, out)
        self.assertIn('[lock] pid %d exited after ' % p.pid, out)
        p.wait()

    def test_wait_gives_up_at_its_timeout(self):
        p = self.hold(30)
        code, out = self.run_main('wait', str(p.pid), '--every', '0.2', '--timeout', '0.5')
        self.assertEqual(code, lock.EX_TEMPFAIL, out)
        self.assertIn('[lock] pid %d still running after 0.5 s' % p.pid, out)


if __name__ == '__main__':
    unittest.main()
