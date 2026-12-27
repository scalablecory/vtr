"""tools/tool_tests.py: a test file that takes ten times its usual time is ended with all that it
started, and named. On a tree of the test's own, whose limits are seconds."""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time
import unittest

TOOLS = Path(__file__).resolve().parents[1]
_spec = importlib.util.spec_from_file_location('tool_tests', TOOLS / 'tool_tests.py')
tool_tests = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(tool_tests)

HEAD = 'import subprocess, sys, time, unittest\nclass T(unittest.TestCase):\n'
PASSES = HEAD + '    def test_a(self):\n        pass\n'
FAILS = HEAD + '    def test_a(self):\n        self.fail("no")\n'
# Waits for a child of its own, in a session of its own, that holds the output open.
HANGS = HEAD + '''    def test_a(self):
        child = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(30)'],
                                 start_new_session=True)
        open(%r, 'w').write(str(child.pid))
        self.waits_here(child)
    def waits_here(self, child):
        child.wait()
'''


def runs(pid):
    """Whether the process has not ended; a zombie has."""
    try:
        return Path('/proc', pid, 'stat').read_text().rsplit(')', 1)[1].split()[0] != 'Z'
    except OSError:
        return False


class ToolTests(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(d.name)
        (self.root / 'tools/tests').mkdir(parents=True)
        self.times = self.root / 'build/ci-logs/unit-tests.json'

    def write(self, **files):
        for name, text in files.items():
            (self.root / 'tools/tests' / (name + '.py')).write_text(text)

    def usual(self, **times):
        self.times.parent.mkdir(parents=True, exist_ok=True)
        self.times.write_text(json.dumps({k + '.py': v for k, v in times.items()}))

    def run_it(self, limit_of):
        env = {k: v for k, v in os.environ.items() if not k.startswith('VTR_OPENED')}
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = tool_tests.main([], str(self.root), limit_of, listed=(), env=env)
        return status, out.getvalue()

    def test_the_limit_is_ten_times_the_usual_time_within_bounds(self):
        self.assertEqual([tool_tests.limit(s) for s in (None, 0.1, 6, 6.1, 40, 60, 5044)],
                         [300, 60, 60, 61, 400, 600, 600])

    def test_a_test_that_hangs_is_ended_with_its_children_and_named(self):
        child = self.root / 'child'
        self.write(test_hangs=HANGS % str(child), test_ok=PASSES)
        self.usual(test_hangs=0.3, test_ok=0.2)
        asked, start = [], time.monotonic()
        status, out = self.run_it(lambda usual: asked.append(usual) or (3 if usual == 0.3 else 50))
        self.assertLess(time.monotonic() - start, 25)  # the child sleeps for 30
        self.assertEqual((status, sorted(asked)), (1, [0.2, 0.3]))
        self.assertRegex(out, r'\n\[FAIL\] test_hangs\.py was ended after \d+ s: it took 0\.3 s '
                              r'when it last passed\. Above is what it was doing\.\n')
        self.assertIn(' in waits_here\n', out)  # the stack
        self.assertIn('\n[FAIL] unit_tests: test_hangs.py\n', out)
        self.assertIn('Ran 1 tests of 2 files', out)  # the other one ran as ever
        self.assertFalse(runs(child.read_text()))

    def test_what_a_file_leaves_behind_ends_with_it_and_holds_nothing_up(self):
        # `sleep` has lost its parent and has the output open; one file passes, the other hangs.
        left = HEAD + ('    def test_a(self):\n        subprocess.run(["sh", "-c", '
                       '"setsid sleep 30 & echo $! > %s"])\n')
        self.write(test_leaves=left % (self.root / 'passed'), test_hangs=left % (
            self.root / 'hung') + '        time.sleep(30)\n')
        start = time.monotonic()
        status, out = self.run_it(lambda usual: 3)
        self.assertLess(time.monotonic() - start, 25)
        self.assertEqual((status, out.count('was ended after')), (1, 1), out)
        self.assertIn('\n[FAIL] test_hangs.py was ended after ', out)
        for name in ('passed', 'hung'):
            self.assertFalse(runs((self.root / name).read_text().strip()), name)

    def test_a_test_clears_up_when_the_run_is_interrupted(self):
        self.write(test_waits=HEAD + '''    def test_a(self):
        try:
            open(%r, 'w').close()
            time.sleep(30)
        finally:
            open(%r, 'w').close()
''' % (str(self.root / 'begun'), str(self.root / 'cleared')))
        run = ('import signal, sys; sys.path.insert(0, %r); import tool_tests; '
               'signal.signal(signal.SIGINT, tool_tests.interrupted); '
               'tool_tests.main([], %r, lambda usual: 50, listed=())' % (
                   str(TOOLS), str(self.root)))
        with subprocess.Popen([sys.executable, '-c', run], stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL) as p:
            try:
                for _ in range(2000):
                    if (self.root / 'begun').exists():
                        break
                    time.sleep(0.01)
                p.send_signal(signal.SIGINT)
                p.wait(20)
            finally:
                p.kill()
        self.assertTrue((self.root / 'cleared').exists())

    def test_a_test_that_never_passed_here_is_told_so(self):
        self.write(test_hangs=HANGS % str(self.root / 'child'))
        status, out = self.run_it(lambda usual: 3 if usual is None else 50)
        self.assertEqual(status, 1)
        self.assertRegex(out, r'was ended after \d+ s: it never passed here, and such a file has '
                              r'3 s\.')

    def test_only_the_time_of_a_test_that_passed_becomes_its_usual_one(self):
        self.write(test_ok=PASSES, test_fails=FAILS, test_new=FAILS, test_none='')
        self.usual(test_ok=99, test_fails=7, test_none=8, test_other=5)
        status, out = self.run_it(lambda usual: 50)
        self.assertEqual(status, 1, out)
        kept = json.loads(self.times.read_text())
        self.assertLess(kept.pop('test_ok.py'), 50)
        self.assertEqual(kept, {'test_fails.py': 7, 'test_none.py': 8, 'test_other.py': 5})


if __name__ == '__main__':
    unittest.main()
