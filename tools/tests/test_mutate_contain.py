"""tools/mutate/contain.py: nothing an oracle started outlives it, whether it ends, runs out
of time, or its mutate.py run is stopped or killed. The oracles are `sleep`s that write
their PIDs to a file; one is in a session of its own, as a browser's processes are.
Mutations: tools/tests/mutate_mutations.json."""
import importlib
import importlib.util
import json
import os
from pathlib import Path
import runpy
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import mutate_tree  # noqa: E402

TOOLS = Path(__file__).resolve().parents[1]


def load(name):
    """tools/mutate/NAME, imported by path under the package name vtr_mutate (a plain
    `mutate` could be another tool's module in one discover run)."""
    if 'vtr_mutate' not in sys.modules:
        s = importlib.util.spec_from_file_location(
            'vtr_mutate', TOOLS / 'mutate' / '__init__.py',
            submodule_search_locations=[str(TOOLS / 'mutate')])
        pkg = importlib.util.module_from_spec(s)
        sys.modules['vtr_mutate'] = pkg
        s.loader.exec_module(pkg)
    return importlib.import_module('vtr_mutate.' + name)


contain = load('contain')


# A command with this time limit runs out of time once it has started what it starts, however
# long a loaded machine takes for that: `limit_ends_when` stands for the clock.
LIMIT = 7777
communicate = subprocess.Popen.communicate


def limit_ends_when(pids):
    """A Popen.communicate whose LIMIT is over when the file `pids` names two processes."""
    def wait(self, input=None, timeout=None):
        if timeout != LIMIT:
            return communicate(self, input, timeout)
        end = time.monotonic() + 60
        while not pids.exists() or len(pids.read_text().split()) < 2:
            if time.monotonic() > end:
                raise AssertionError('the command started nothing in 60 s')
            time.sleep(0.01)
        return communicate(self, input, 0)
    return mock.patch.object(subprocess.Popen, 'communicate', wait)


def tool_with_limit(pids, tool, *args):
    """The mutate.py `tool` with `args` under limit_ends_when, in a process of its own."""
    sys.argv = [tool, *args]
    with limit_ends_when(Path(pids)):
        runpy.run_path(tool, run_name='__main__')


def alive(pid):
    try:
        return Path('/proc/%d/stat' % pid).read_text().rpartition(')')[2].split()[0] not in 'ZX'
    except OSError:
        return False


class Processes(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        self.pids = self.dir / 'pids'
        self.addCleanup(self.end_leftovers)

    def end_leftovers(self):
        for pid in self.started():
            if alive(pid):
                os.kill(pid, signal.SIGKILL)

    def started(self):
        return [int(p) for p in self.pids.read_text().split()] if self.pids.exists() else []

    def script(self, end='wait'):
        """A shell command that starts a `sleep` and one in a session of its own, and then
        does `end`."""
        path = self.dir / 'oracle.sh'
        # Their output is not the oracle's, so one left alive fails a check and not the wait
        # for the end of the output.
        path.write_text('sleep 60 > /dev/null 2>&1 & echo $! >> %s\n'
                        "setsid sh -c 'echo $$ >> %s; exec sleep 60' > /dev/null 2>&1 &\n"
                        'while [ $(wc -l < %s) -lt 2 ]; do sleep 0.01; done\n%s\n'
                        % (self.pids, self.pids, self.pids, end))
        return 'sh %s; true' % path  # two commands, so the shell stays above the script

    def wait_until(self, what, condition):
        end = time.monotonic() + 30
        while not condition():
            self.assertLess(time.monotonic(), end, 'waited 30 s for ' + what)
            time.sleep(0.01)

    def assert_ended(self):
        self.assertEqual(len(self.started()), 2)
        self.assertEqual([pid for pid in self.started() if alive(pid)], [])


class Run(Processes):
    def test_output_and_status_are_the_command_s(self):
        p = contain.run('echo out; echo err >&2; exit 7')
        self.assertEqual((p.returncode, p.stdout, p.stderr), (7, 'out\n', 'err\n'))
        p = contain.run([sys.executable, '-c', 'import os; print(os.getcwd(), os.environ["A"])'],
                        cwd='/', env={'A': 'b'})
        self.assertEqual((p.returncode, p.stdout), (0, '/ b\n'))
        self.assertEqual(contain.run(['sh', '-c', 'kill -KILL $$']).returncode, 137)

    def test_a_time_limit_ends_everything_the_command_started(self):
        with limit_ends_when(self.pids), self.assertRaises(subprocess.TimeoutExpired):
            contain.run(self.script(), timeout=LIMIT)
        self.assert_ended()

    def test_what_a_finished_command_left_behind_is_ended(self):
        p = contain.run(self.script(end='echo done'))
        self.assertEqual((p.returncode, p.stdout), (0, 'done\n'))
        self.assert_ended()

    def test_a_zombie_below_is_still_a_descendant(self):
        # end_descendants waits until every process below is reaped, not only dead: a run
        # that ends leaves nothing of its command in /proc (test_build_at's stop test).
        child = subprocess.Popen(['true'])
        self.addCleanup(child.wait)
        self.wait_until('the child to end', lambda: Path('/proc/%d/stat' % child.pid)
                        .read_text().rpartition(')')[2].split()[0] == 'Z')
        self.assertIn(child.pid, contain.descendants())
        child.wait()
        self.assertNotIn(child.pid, contain.descendants())

    def test_a_process_that_ignores_sigterm_is_killed(self):
        start = time.monotonic()
        contain.run("trap '' TERM; " + self.script(end=''))
        self.assert_ended()
        self.assertGreaterEqual(time.monotonic() - start, contain.GRACE)

    def test_the_caller_s_death_ends_it_too(self):
        caller = subprocess.Popen([sys.executable, '-c', (
            'import sys; sys.path.insert(0, sys.argv[1]); from mutate import contain; '
            'contain.run(sys.argv[2])'), str(TOOLS), self.script()])
        self.wait_until('the command', lambda: len(self.started()) == 2)
        caller.kill()  # SIGKILL: it can clean nothing up itself
        caller.wait()
        self.wait_until('its processes to end',
                        lambda: not any(alive(pid) for pid in self.started()))


class StoppedRun(Processes):
    """mutate.py itself, in a repository and on a file of the test's own."""

    def setUp(self):
        super().setUp()
        self.repo = self.dir / 'repo'
        self.repo.mkdir()
        self.tool = mutate_tree.make(self.repo)

    def start(self, before='', limit=None):
        """A run of three entries; the second's oracle is `before` and the script, with the
        time limit LIMIT when `limit`."""
        self.file = self.dir / 'target.txt'
        self.file.write_text('keep alpha here\n')
        spec = self.dir / 'spec.json'
        entry = {'file': str(self.file), 'from': 'alpha', 'to': 'omega'}
        spec.write_text(json.dumps([
            dict(entry, cmd='grep -q alpha %s' % self.file, why='first'),
            dict(entry, cmd=before + self.script(), why='second',
                 **({'timeout': LIMIT} if limit else {})),
            dict(entry, cmd='true', why='third')]))
        tool = [str(self.tool)] if not limit else [
            '-c', 'import sys; sys.path.insert(0, sys.argv[1]); import test_mutate_contain; '
            'test_mutate_contain.tool_with_limit(*sys.argv[2:])',
            str(Path(__file__).resolve().parent), str(self.pids), str(self.tool)]
        p = subprocess.Popen(
            [sys.executable, *tool, '--spec', str(spec), '--no-baseline'], cwd=self.repo,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
            env=dict(os.environ, VTR_MUTATE_SAVE=str(self.dir / 'save')))
        self.addCleanup(p.wait)
        self.addCleanup(p.kill)
        self.addCleanup(p.stdout.close)
        return p

    def test_a_signal_ends_the_oracle_and_restores_the_file(self):
        for name in ('SIGINT', 'SIGTERM', 'SIGHUP'):
            with self.subTest(name):
                self.pids.unlink(missing_ok=True)
                p = self.start()
                self.wait_until('the oracle', lambda: len(self.started()) == 2)
                self.assertIn('omega', self.file.read_text())
                p.send_signal(getattr(signal, name))
                out = p.communicate(timeout=30)[0]
                self.assertEqual(p.returncode, 130, out)
                self.assertEqual(out.splitlines()[-1], (
                    'mutate: stopped by %s: 1 of 3 entries have a verdict (1 killed); the '
                    'others did not run' % name))
                self.assert_ended()
                self.assertEqual(self.file.read_text(), 'keep alpha here\n')

    def test_a_second_signal_does_not_cut_the_clean_up_short(self):
        p = self.start(before="trap '' TERM; ")  # the clean-up takes GRACE seconds
        self.wait_until('the oracle', lambda: len(self.started()) == 2)
        p.send_signal(signal.SIGINT)
        time.sleep(contain.GRACE / 3)
        p.send_signal(signal.SIGTERM)
        out = p.communicate(timeout=30)[0]
        self.assertIn('stopped by SIGINT', out)
        self.assert_ended()
        self.assertEqual(self.file.read_text(), 'keep alpha here\n')

    def test_a_timed_out_oracle_is_ended_before_the_next_entry(self):
        out = self.start(limit=True).communicate()[0]
        self.assertIn('[INVALID] #1 ', out)
        self.assertIn('[SURVIVED] #2 ', out)
        self.assert_ended()


if __name__ == '__main__':
    unittest.main()
