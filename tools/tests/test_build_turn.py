"""tools/build_turn.py: one ninja at a time in a build directory, over real ninjas and processes
that end in each way, and that check.py's and run.py's builds ask for their turn. Nothing is
compiled. Mutations: tools/tests/build_turn_mutations.json."""
import contextlib
import importlib.util
import io
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
import build_turn  # noqa: E402
import check  # noqa: E402
_spec = importlib.util.spec_from_file_location('ci_run_turn_subject', TOOLS / 'ci/run.py')
ci_run = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(ci_run)

# `slow` ends when the file `go` is there, or after 20 s.
NINJA = """\
rule wait
  command = i=0; while [ ! -e go ] && [ $$i -lt 200 ]; do sleep 0.1; i=$$((i+1)); done; touch $out
  description = Linking CXX executable $out
rule turn
  command = %s -c "import sys; sys.path.insert(0, '%s'); import build_turn; $
      c = build_turn.turn('.', 1); print('late:', c.__enter__())" > $out
build slow: wait
build asks: turn
""" % (sys.executable, TOOLS)
HOLDS = """import sys, time
sys.path.insert(0, %r)
import build_turn
with build_turn.turn(sys.argv[1]):
    print('has it', flush=True)
    time.sleep(20)
""" % str(TOOLS)


@unittest.skipUnless(shutil.which('ninja') and os.path.isdir('/proc/self'), 'needs ninja, /proc')
class Turn(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = os.path.realpath(tmp.name)
        self.bdir = Path(self.root, 'build', 'p')
        self.bdir.mkdir(parents=True)
        (self.bdir / 'build.ninja').write_text(NINJA)

    def start(self, *cmd, **kwargs):
        p = subprocess.Popen(cmd, stdout=subprocess.PIPE, text=True, start_new_session=True,
                             **kwargs)

        def end():
            with contextlib.suppress(ProcessLookupError):
                os.killpg(p.pid, signal.SIGKILL)
            p.wait()
            p.stdout.close()
        self.addCleanup(end)
        return p

    def ninja(self, *args):
        """A ninja by hand that has begun to build."""
        p = self.start('ninja', *(args or ('slow',)), cwd=self.bdir)
        until = time.monotonic() + 10
        while build_turn.builder(str(self.bdir)) != p.pid and time.monotonic() < until:
            time.sleep(0.01)
        return p

    def holder(self):
        p = self.start(sys.executable, '-c', HOLDS, str(self.bdir))
        self.assertEqual(p.stdout.readline(), 'has it\n')
        return p

    def turn(self, bound=0.3, **kwargs):
        """(why there was no turn, what was printed)"""
        began = time.monotonic()
        with contextlib.redirect_stdout(io.StringIO()) as said, \
                build_turn.turn(str(self.bdir), bound, **kwargs) as late:
            pass
        self.assertLess(time.monotonic() - began, bound + 5)
        return late, said.getvalue()

    def test_nobody_there(self):
        self.assertEqual(self.turn(), ('', ''))

    def test_a_ninja_by_hand_is_waited_for_until_it_ends(self):
        p = self.ninja()
        late, said = self.turn()
        self.assertIn('a ninja (PID %d) still runs in ' % p.pid, late)
        self.assertEqual(said.count('\n'), 1)
        self.assertTrue(said.startswith('[note] waiting for a ninja (PID %d) in ' % p.pid), said)
        threading.Timer(0.3, (self.bdir / 'go').touch).start()
        self.assertEqual(self.turn(15)[0], '')
        self.assertTrue((self.bdir / 'slow').exists())

    def test_one_of_another_directory_or_a_dry_run_is_none(self):
        other = self.bdir.parent / 'q'
        other.mkdir()
        (other / 'build.ninja').write_text(NINJA)
        p = self.start('ninja', 'slow', cwd=other)
        until = time.monotonic() + 10
        while build_turn.builder(str(other)) != p.pid and time.monotonic() < until:
            time.sleep(0.01)
        self.assertEqual(build_turn.builder(str(other)), p.pid)
        self.assertEqual(self.turn(), ('', ''))
        proc = Path(self.root, 'proc')
        for pid, args in (('7', 'ninja\0-n\0'), ('8', 'ninja\0-t\0deps\0'), ('9', 'ninja\0all\0')):
            (proc / pid).mkdir(parents=True)
            (proc / pid / 'comm').write_text('ninja\n')
            (proc / pid / 'cmdline').write_text(args)
            (proc / pid / 'cwd').symlink_to(self.bdir)
        self.assertEqual([build_turn.runs_in(pid, str(self.bdir), str(proc))
                          for pid in ('7', '8', '9', '10')], [False, False, True, False])

    def test_a_build_of_ours_is_waited_for_and_named(self):
        p = self.holder()
        late, said = self.turn()
        self.assertIn('another build (PID %d) still runs in ' % p.pid, late)
        self.assertIn('0 s at most', said)

    def test_who_was_killed_holds_nothing(self):
        p = self.holder()
        p.kill()
        p.wait()
        self.assertEqual(self.turn(), ('', ''))

    def test_the_ninja_of_a_killed_tool_is_still_waited_for(self):
        orphan = self.start('sh', '-c', 'ninja slow & echo $!; wait', cwd=self.bdir)
        pid = int(orphan.stdout.readline())
        orphan.kill()
        orphan.wait()
        until = time.monotonic() + 10
        while build_turn.builder(str(self.bdir)) is None and time.monotonic() < until:
            time.sleep(0.01)
        self.assertIn('a ninja (PID %d)' % pid, self.turn()[0])

    def test_a_step_of_the_build_does_not_wait_for_its_own_ninja(self):
        subprocess.run(['ninja', 'asks'], cwd=self.bdir, check=True, capture_output=True,
                       timeout=20)
        self.assertEqual((self.bdir / 'asks').read_text(), 'late: \n')

    def test_a_thread_has_it_once_and_another_waits(self):
        late = []
        with build_turn.turn(str(self.bdir)):
            self.assertEqual(self.turn(), ('', ''))
            self.assertEqual(self.turn(), ('', ''))  # the first one inside gave nothing back
            t = threading.Thread(target=lambda: late.append(self.turn()[0]))
            t.start()
            t.join(10)
        self.assertIn('still runs in', late[0])
        self.assertEqual(self.turn(), ('', ''))

    def test_dry_runs_go_side_by_side_and_not_beside_a_build(self):
        late = []
        self.turn()  # a build that has ended, which nobody names any more
        with build_turn.turn(str(self.bdir), reads=True):
            for reads in (True, False):
                t = threading.Thread(target=lambda r=reads: late.append(self.turn(reads=r)[0]))
                t.start()
                t.join(10)
        self.assertEqual(late[0], '')
        self.assertIn('another build (PID ?) still runs in', late[1])

    # The callers: a build of each begins only when the other ninja has ended.

    def check_build(self, call):
        ran = []

        def run(cmd, log, **_):
            ran.append((cmd[:3], (self.bdir / 'slow').exists()))
            return 0, 'ninja: no work to do.\n', 0.0
        with contextlib.ExitStack() as stack:
            for name, value in (('ROOT', self.root), ('LOGS', self.root + '/logs'), ('run', run),
                                ('ensure_configured', lambda preset: True)):
                stack.enter_context(patch.object(check, name, value))
            said = stack.enter_context(contextlib.redirect_stdout(io.StringIO()))
            return call(), ran, said.getvalue()

    def test_check_py_builds_after_the_other_one(self):
        for call in (lambda: check.build('p', ['slow']), lambda: check.refreshed('p')):
            (self.bdir / 'go').unlink(missing_ok=True)
            (self.bdir / 'slow').unlink(missing_ok=True)
            self.ninja()
            threading.Timer(0.3, (self.bdir / 'go').touch).start()
            ok, ran, said = self.check_build(call)
            self.assertTrue(ok, said)
            self.assertEqual(ran, [(['cmake', '--build', '--preset'], True)])
            self.assertIn('[note] waiting for a ninja (PID ', said)

    def test_check_py_builds_nothing_without_a_turn(self):
        self.ninja()
        with patch.object(build_turn, 'turn', lambda d, **kwargs: real(d, 0.3, **kwargs)):
            for call in (lambda: check.build('p', ['slow']), lambda: check.refreshed('p')):
                ok, ran, said = self.check_build(call)
                self.assertEqual((ok, ran), (False, []))
                self.assertIn('still runs in', said.splitlines()[-1])
                self.assertIn('[FAIL] build p', said)
            stale = check.stale_steps(None, ['slow'], str(self.bdir))
        self.assertEqual(len(stale), 1)
        self.assertIn('still runs in', stale[0])

    def test_a_stage_of_run_py_waits_in_its_own_time(self):
        self.ninja()
        log = os.path.join(self.root, 'log')
        cmd = ['cmake', '--build', '--preset', 'p']
        began = time.monotonic()
        with patch.object(ci_run, 'ROOT', self.root), \
                patch.object(ci_run, 'run_now', lambda *a: (a[2], False)), \
                contextlib.redirect_stdout(io.StringIO()) as said:
            self.assertEqual(ci_run.run_cmd(cmd, log, 0.3), (None, True))
            self.assertIn('[FAIL] build p: a ninja', said.getvalue())
            self.assertEqual(ci_run.run_cmd(['ctest'], log, 9), (9, False))
            (self.bdir / 'go').touch()
            left, _ = ci_run.run_cmd(cmd, log, 15)
        self.assertLess(left, 15)
        self.assertGreater(left, 15 - (time.monotonic() - began))


real = build_turn.turn

if __name__ == '__main__':
    unittest.main()
