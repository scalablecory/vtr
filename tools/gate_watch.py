"""What `check.py gate` says while a step runs that says nothing itself: that a test takes far
longer than it usually does, and that the gate has passed the time for the end of a batch. It ends
nothing: a test has a limit of its own, and what to do about a long gate its reader decides."""
import contextlib
import os
import re
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gate_price  # noqa: E402  the time for the end of a batch
import gate_progress  # noqa: E402  how seconds are printed
import test_jobs  # noqa: E402  ctest's record of times

EVERY = 5.0  # seconds between two looks
# A test is far past its usual time from FAR times that, but never before AT_LEAST seconds: one of
# 0.1 s that takes 2 beside a build is no news. One that has no recorded time is, after UNKNOWN: a
# test may take a minute.
FAR, AT_LEAST, UNKNOWN = 5, 30, 120
# ctest's own lines; a test's output has its number before it with -V.
STARTS = re.compile(r'^\s*Start\s+\d+: (\S+)\s*$')
ENDS = re.compile(r'^\s*\d+/\d+ Test\s+#\d+: (\S+) ')


class Watch:
    """`progress`: the gate's gate_progress.Progress. `look` is one look; `start` has a thread
    do it every EVERY seconds until `stop`."""

    def __init__(self, progress, now=time.monotonic):
        self.progress = progress
        self._now = now
        self._begun = now()
        self._over = False
        self._tests = None  # (the log, {test: usual seconds}, what to call the step)
        self._lock = threading.Lock()
        self._ended = threading.Event()

    def start(self):
        threading.Thread(target=self._run, daemon=True).start()

    def stop(self):
        self._ended.set()

    def _run(self):
        while not self._ended.wait(EVERY):
            self.look()

    @contextlib.contextmanager
    def tests(self, log, build_dir, what):
        """While the block runs, ctest writes `log` about tests of `build_dir`."""
        with self._lock:
            usual = {t: mean for t, (_, mean) in test_jobs.read_costs(build_dir).items()}
            self._tests = log, usual, what
            self._read, self._running = 0, {}  # {test: [when it was first seen, next said at]}
        try:
            yield
        finally:
            with self._lock:
                self._tests = None

    def look(self):
        with self._lock:
            now = self._now()
            if not self._over and now - self._begun > gate_price.LIMIT:
                self._over = True
                left = len(self.progress.left)
                self._say('this gate has passed the %d minutes for the end of a batch, with %s' % (
                    gate_price.LIMIT // 60, '%d of its %d steps still to start' % (
                        left, self.progress.total) if left else 'its last step running'))
            if self._tests:
                self._look_at_tests(now)

    def _look_at_tests(self, now):
        log, usual, what = self._tests
        try:
            with open(log, 'rb') as f:
                f.seek(self._read)
                new = f.read()
        except OSError:
            return  # not written yet
        whole = new[:new.rfind(b'\n') + 1]  # a line that is still being written waits
        self._read += len(whole)
        for line in whole.decode(errors='replace').splitlines():
            if m := STARTS.match(line):
                self._running[m[1]] = [now, max(AT_LEAST, FAR * usual[m[1]]) if m[1] in usual
                                       else UNKNOWN]
            elif m := ENDS.match(line):
                self._running.pop(m[1], None)
        for test, state in self._running.items():
            took = now - state[0]
            if took >= state[1]:
                state[1] = 2 * took
                self._say('%s: %s is still running after %s, %s' % (
                    what, test, gate_progress.seconds(took),
                    'usually %s' % gate_progress.seconds(usual[test]) if test in usual else
                    'and it has no recorded time here'))

    @staticmethod
    def _say(text):
        print('[note] ' + text, flush=True)
