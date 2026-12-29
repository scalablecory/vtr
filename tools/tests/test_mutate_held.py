"""tools/mutate/held.py and what asks it: nothing builds in a checkout while a mutation run
changes its sources, but the run's own oracles do. And apply.py's checks after a run: every
mutated file is as it was. The checkout is a temporary directory, and a lock's holder a
process of the test's own. Mutations: tools/tests/mutate_mutations.json."""
import contextlib
import fcntl
import importlib.util
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mutate_tree  # noqa: E402

TOOLS = Path(__file__).resolve().parents[1]
HOLD = ('import fcntl, os, subprocess, sys\n'
        'f = open(sys.argv[1], "a+")\n'
        'fcntl.flock(f, fcntl.LOCK_EX)\n'
        'f.write("%d\\n" % os.getpid()); f.flush()\n'
        'print("held", flush=True)\n'
        'if sys.argv[2:]:\n'
        '    sys.exit(subprocess.call(sys.argv[2:]))\n'
        'sys.stdin.read()\n')


def load(name, path):
    """A tool's module by its path: `mutate` and `run` could be another tool's."""
    s = importlib.util.spec_from_file_location(name, TOOLS / path)
    m = sys.modules[name] = importlib.util.module_from_spec(s)  # check.py looks itself up
    s.loader.exec_module(m)
    return m


held = load('vtr_held', 'mutate/held.py')


class Checkout(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(d.name).resolve()
        self.save = self.root / 'build' / 'mutate'
        self.save.mkdir(parents=True)

    def hold(self):
        """The PID of a process that holds the checkout's lock as a run does."""
        p = subprocess.Popen([sys.executable, '-c', HOLD, str(self.save / 'lock')],
                             stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.addCleanup(p.wait)
        for f in (p.stdin, p.stdout):
            self.addCleanup(f.close)
        self.addCleanup(p.kill)
        self.assertEqual(p.stdout.readline(), 'held\n')
        return p.pid


class Refusal(Checkout):
    def test_only_a_held_lock_refuses_and_names_its_run(self):
        self.assertIsNone(held.refusal(self.root / 'none'))
        self.assertIsNone(held.refusal(self.root))
        (self.save / 'lock').write_text('%d\n' % os.getpid())  # an ended run's
        self.assertIsNone(held.refusal(self.root))
        (self.save / 'lock').write_text('')
        pid = self.hold()
        self.assertTrue(held.refusal(self.root).startswith(
            '[REFUSED] tools/mutate.py (PID %d) is changing' % pid))

    def test_a_killed_run_s_leftover_refuses(self):
        (self.save / 'a.txt.orig').write_text('x')
        why = held.refusal(self.root)
        self.assertIn('left 1 mutated file(s)', why)
        self.assertIn('tools/mutate.py --restore', why)

    def test_a_leftover_of_a_run_that_starts_meanwhile_names_that_run(self):
        (self.save / 'a.txt.orig').write_text('x')
        with patch.object(held, 'holder', side_effect=[None, '1x', '1x']):
            self.assertIn('(PID 1x)', held.refusal(self.root))

    def test_what_the_run_itself_starts_builds(self):
        code = ('import importlib.util, sys\n'
                's = importlib.util.spec_from_file_location("h", sys.argv[1])\n'
                'h = importlib.util.module_from_spec(s); s.loader.exec_module(h)\n'
                'h.stop_if_held(sys.argv[2]); print("built")\n')
        me = [sys.executable, '-c', code, str(TOOLS / 'mutate/held.py'), str(self.root)]
        # A shell between them, and one that has gone: the orphan is its supervisor's.
        for cmd in (['sh', '-c', '"$@"; exit $?', 'sh', *me],
                    [sys.executable, '-I', str(TOOLS / 'mutate/contain.py'), 'PARENT', '2',
                     'sh', '-c', '(sleep 0.3; "$@") & sleep 0; exec sleep 1.5', 'sh', *me]):
            run = [sys.executable, '-c', HOLD.replace(
                'sys.argv[2:])', '[str(os.getpid()) if a == "PARENT" else a '
                'for a in sys.argv[2:]])'), str(self.save / 'lock'), *cmd]
            (self.save / 'lock').write_text('')
            p = subprocess.run(run, capture_output=True, text=True, timeout=30)
            self.assertEqual((p.stdout, p.returncode), ('held\nbuilt\n', 0), p.stderr)

    def test_asking_does_not_make_a_run_fail(self):
        tree = mutate_tree.make(self.root)
        (self.root / 'f.txt').write_text('alpha\n')
        with open(self.save / 'lock', 'a+') as f:
            fcntl.flock(f, fcntl.LOCK_SH)
            p = subprocess.Popen([sys.executable, str(tree), 'f.txt', '--from', 'alpha', '--to',
                                  'b', '--cmd', 'grep -q alpha f.txt'], cwd=self.root,
                                 stdout=subprocess.PIPE, text=True)
            self.addCleanup(p.kill)
            # It has opened the file once it waits; the time it waits is LOCK_TRIES.
            while str(self.save / 'lock') not in open_files(p.pid) and p.poll() is None:
                pass
        out = p.communicate(timeout=30)[0]
        self.assertEqual(p.returncode, 0, out)


def open_files(pid):
    with contextlib.suppress(OSError):
        d = '/proc/%d/fd' % pid
        return [os.readlink(os.path.join(d, n)) for n in os.listdir(d)]
    return []


class Callers(Checkout):
    """Each command that builds asks before its first step."""

    def setUp(self):
        super().setUp()
        self.pid = self.hold()

    def refused(self, call):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            try:
                status = call()
            except SystemExit as e:
                status = e.code
        self.assertEqual(status, 2, out.getvalue())
        self.assertIn('(PID %d)' % self.pid, out.getvalue())

    def test_check_py(self):
        check = load('vtr_check', 'check.py')
        for args in (['build', 'x'], ['test', 'x'], ['gate', 'x'], ['precheck', 'x'],
                     ['warm', 'x'], ['done']):
            with patch.object(check, 'ROOT', str(self.root)), \
                    patch.dict(sys.modules, done=Mock(**{'cmd_done.return_value': 7})), \
                    patch.object(sys, 'argv', ['check.py', *args]):
                self.refused(check.main)
        for args, module, runs in (
                (['test', '--plan', 'x'], check, 'cmd_test'),
                (['list', 'x'], check.listing, 'cmd_list'),
                (['build', '--at', 'HEAD', '--out', 'o', 'x'], check, 'cmd_build')):
            with patch.object(check, 'ROOT', str(self.root)), \
                    patch.object(module, runs, return_value=7), \
                    contextlib.redirect_stdout(io.StringIO()), \
                    patch.object(sys, 'argv', ['check.py', *args]):
                self.assertEqual(check.main(), 7, args)

    def test_the_tiers(self):
        run = load('vtr_ci_run', 'ci/run.py')
        for args in (['inner', 'core'], ['outer'], ['ctest', 'linux-gcc']):
            with patch.object(run, 'ROOT', str(self.root)), \
                    patch.object(run.scope, 'announce'), \
                    patch.object(sys, 'argv', ['run.py', *args]):
                self.refused(run.main)
        with patch.object(run, 'ROOT', str(self.root)), \
                patch.object(run.scope, 'announce'), \
                patch.object(run, 'last_run_lines', side_effect=KeyError('status went on')), \
                contextlib.redirect_stdout(io.StringIO()), \
                patch.object(sys, 'argv', ['run.py', 'status', 'outer']):
            self.assertRaises(KeyError, run.main)

    def test_the_stages_of_ci_sh(self):
        (self.root / 'tools' / 'mutate').mkdir(parents=True)
        for name in ('ci.sh', 'mutate/held.py'):
            (self.root / 'tools' / name).write_text((TOOLS / name).read_text())
        bin_dir = self.root / 'bin'
        bin_dir.mkdir()
        (bin_dir / 'cmake').write_text('#!/bin/sh\necho called >> %s/called\n' % self.root)
        (bin_dir / 'cmake').chmod(0o755)
        env = dict(os.environ, PATH='%s:%s' % (bin_dir, os.environ['PATH']))
        for args in (['build-test', 'linux-gcc'], ['standalone'], ['packages'], ['tidy'],
                     ['fuzz']):
            p = subprocess.run(['sh', str(self.root / 'tools/ci.sh'), *args], env=env,
                               capture_output=True, text=True, timeout=30)
            self.assertEqual(p.returncode, 2, p.stdout + p.stderr)
            self.assertIn('(PID %d)' % self.pid, p.stdout)
        self.assertFalse((self.root / 'called').exists())

    def test_the_fuzz_campaign_and_the_coverage(self):
        for name, path, call in (('vtr_campaign', 'fuzz/campaign.py', ('configure_and_build', [])),
                                 ('vtr_coverage', 'coverage/coverage.py', ('build_and_test', 1))):
            tool = load(name, path)
            with patch.object(tool, 'ROOT', self.root), \
                    patch.object(subprocess, 'run', side_effect=AssertionError('it ran')):
                self.refused(lambda: getattr(tool, call[0])(call[1]))


class Restored(Checkout):
    """What a run says of the files after its last oracle."""

    def setUp(self):
        super().setUp()
        self.tool = mutate_tree.make(self.root)
        self.file = self.root / 'f.txt'
        self.file.write_text('alpha\n')
        (self.root / 'other.txt').write_text('1\n')
        (self.root / '.gitignore').write_text('__pycache__/\n')  # not build/: no line names it
        mutate_tree.git(self.root, 'add', 'f.txt', 'other.txt', '.gitignore')

    def run_tool(self, cmd, *args):
        p = subprocess.run([sys.executable, str(self.tool), 'f.txt', '--from', 'alpha', '--to',
                            'omega', '--cmd', cmd, *args], cwd=self.root, capture_output=True,
                           text=True, timeout=60)
        self.assertEqual(p.stderr, '')
        return p.stdout, p.returncode

    def test_a_run_that_leaves_all_as_it_was_says_nothing(self):
        out, status = self.run_tool('grep -q alpha f.txt')
        self.assertEqual(status, 0, out)
        self.assertNotIn('[WARNING]', out)
        self.assertNotIn('are still those of', out)

    def test_a_text_written_over_the_mutant_is_kept_and_the_original_restored(self):
        out, status = self.run_tool('grep -q alpha f.txt || { echo mine > f.txt; false; }')
        self.assertEqual(status, 0, out)
        self.assertIn('[WARNING] f.txt was changed while it held a mutant', out)
        self.assertEqual(self.file.read_text(), 'alpha\n')
        self.assertEqual((self.save / 'f.txt.other').read_text(), 'mine\n')

    def tree(self):
        apply = load_apply()
        t = apply.Tree(str(self.root))
        apply.with_mutant({'file': 'f.txt', 'from': 'alpha', 'to': 'omega'}, t, len)
        return apply, t

    def check(self, apply, t):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            whole = apply.check_restored(t)
        return whole, out.getvalue()

    def test_a_mutant_left_in_the_file_is_restored(self):
        apply, t = self.tree()
        self.assertEqual(self.check(apply, t), (True, ''))
        self.file.write_text('omega\n')
        (self.save / 'f.txt.orig').write_text('alpha\n')
        whole, out = self.check(apply, t)
        self.assertTrue(whole)
        self.assertIn('[WARNING] f.txt still held a mutant', out)
        self.assertEqual(self.file.read_text(), 'alpha\n')
        self.assertFalse((self.save / 'f.txt.orig').exists())

    def test_another_program_s_text_stays_and_is_a_failure(self):
        apply, t = self.tree()
        self.file.write_text('theirs\n')
        whole, out = self.check(apply, t)
        self.assertFalse(whole)
        self.assertIn('[FAIL] f.txt is not what it was', out)
        self.assertEqual(self.file.read_text(), 'theirs\n')

    def test_an_edit_between_two_mutants_is_a_failure(self):
        apply, t = self.tree()
        self.file.write_text('alpha, edited\n')
        apply.with_mutant({'file': 'f.txt', 'from': 'alpha', 'to': 'omega'}, t, len)
        self.assertFalse(self.check(apply, t)[0])
        self.assertEqual(self.file.read_text(), 'alpha, edited\n')

    def test_a_run_fails_on_it_though_every_mutant_was_killed(self):
        # The second entry's oracle finds the first one's file restored, and changes it.
        (self.root / 'g.txt').write_text('beta\n')
        spec = self.root / 's.json'
        spec.write_text('[{"file": "f.txt", "from": "alpha", "to": "b", "why": "1", '
                        '"cmd": "grep -q alpha f.txt"}, {"file": "g.txt", "from": "beta", '
                        '"to": "b", "why": "2", "cmd": "grep -q beta g.txt || '
                        '{ echo x >> f.txt; false; }"}]')
        p = subprocess.run([sys.executable, str(self.tool), '--spec', 's.json'], cwd=self.root,
                           capture_output=True, text=True, timeout=60)
        self.assertIn('2 of 2 killed', p.stdout)
        self.assertIn('[FAIL] f.txt is not what it was', p.stdout)
        self.assertEqual(p.returncode, 1, p.stdout)

    def test_a_killed_run_blocks_builds_until_its_file_is_restored(self):
        p = subprocess.Popen([sys.executable, str(self.tool), 'f.txt', '--from', 'alpha', '--to',
                              'omega', '--cmd', 'grep -q alpha f.txt || { echo > build/started; '
                              'sleep 60; }'], cwd=self.root, stdout=subprocess.DEVNULL)
        self.addCleanup(p.kill)
        end = time.monotonic() + 10
        # Not for the mutant in the file: the compile pass writes it too, and restores it
        # before the oracle's turn.
        while not (self.root / 'build' / 'started').exists():
            self.assertLess(time.monotonic(), end, 'no oracle met the mutant')
            time.sleep(0.01)
        self.assertEqual(self.file.read_text(), 'omega\n')
        self.assertIn('(PID %d)' % p.pid, held.refusal(self.root))
        p.kill()
        p.wait()
        # A child that it had just forked holds the lock too, until it runs its program.
        with open(self.save / 'lock') as f:
            fcntl.flock(f, fcntl.LOCK_SH)
        self.assertIn('put them back with tools/mutate.py --restore', held.refusal(self.root))
        subprocess.run([sys.executable, str(self.tool), '--restore'], cwd=self.root, check=True,
                       stdout=subprocess.DEVNULL)
        self.assertEqual(self.file.read_text(), 'alpha\n')
        self.assertIsNone(held.refusal(self.root))

    def test_other_files_that_changed_are_named(self):
        change = 'grep -q alpha f.txt || { echo 2 > other.txt; echo 3 > new.txt; ' \
                 'echo 4 > notes.md; false; }'
        out, status = self.run_tool(change)
        self.assertEqual(status, 0, out)
        self.assertIn('[WARNING] 2 other file(s) changed during the run, so a verdict may be of '
                      'other code: new.txt, other.txt\n', out)

    def test_a_changed_file_that_no_oracle_reads_is_only_counted(self):
        shutil.copytree(TOOLS / 'ci' / 'history', self.root / 'tools' / 'ci' / 'history',
                        ignore=shutil.ignore_patterns('__pycache__'))  # tells what is read
        (self.root / 'break.sh').write_text('echo 2 > other.txt; echo 3 > new.txt; false\n')
        out, status = self.run_tool('grep -q alpha f.txt other.txt || sh break.sh')
        self.assertEqual(status, 0, out)
        self.assertIn('[WARNING] 1 other file(s) changed during the run, so a verdict may be of '
                      'other code: other.txt\n'
                      'mutate: 1 other file(s) changed during the run that no oracle of it is '
                      'known to read\n', out)

    def test_a_stopped_run_is_checked_too(self):
        p = subprocess.Popen([sys.executable, str(self.tool), 'f.txt', '--from', 'alpha', '--to',
                              'omega', '--cmd', 'grep -q alpha f.txt || { echo 2 > other.txt; '
                              'echo mine > f.txt; sleep 60; }'], cwd=self.root,
                             stdout=subprocess.PIPE, text=True)
        self.addCleanup(p.kill)
        end = time.monotonic() + 10
        while self.file.read_text() != 'mine\n':
            self.assertLess(time.monotonic(), end, 'the oracle did not write')
            time.sleep(0.01)
        p.terminate()
        out = p.communicate(timeout=30)[0]
        self.assertEqual(p.returncode, 130, out)
        self.assertIn('[WARNING] f.txt was changed while it held a mutant', out)
        self.assertIn('1 other file(s) changed during the run', out)
        self.assertEqual(self.file.read_text(), 'alpha\n')

    def test_a_mutant_that_was_staged_fails_the_run_and_is_named(self):
        # Each oracle passes on the original; the mutant's run is where somebody stages.
        out, status = self.run_tool('grep -q alpha f.txt || { git add -A; false; }')
        self.assertIn('1 of 1 killed', out)
        self.assertIn('[FAIL] the index holds a mutant of f.txt, ', out)
        self.assertIn('`git add f.txt`', out)
        self.assertNotIn('other.txt', out)
        self.assertEqual(status, 1, out)

    def test_what_was_staged_before_the_run_or_is_no_mutant_is_not_named(self):
        # The index already has the text of the mutant, and the run stages its own file.
        self.file.write_text('omega\n')
        mutate_tree.git(self.root, 'add', 'f.txt')
        self.file.write_text('alpha\n')
        out, status = self.run_tool('grep -q alpha f.txt')
        self.assertEqual(status, 0, out)
        self.file.write_text('alpha, edited\n')
        out, status = self.run_tool('grep -q alpha f.txt && git add f.txt')
        self.assertNotIn('the index holds', out)
        self.assertEqual(status, 0, out)
        self.assertEqual(mutate_tree.git(self.root, 'show', ':f.txt'), 'alpha, edited')

    def test_a_mutant_that_was_committed_is_named_though_the_index_is_right_again(self):
        mutate_tree.git(self.root, 'commit', '-q', '-m', 'the file')
        out, status = self.run_tool(
            'grep -q alpha f.txt || { git -c user.name=t -c user.email=t@t commit -q -a -m m; '
            'git read-tree HEAD^; false; }')
        self.assertNotIn('the index holds', out)
        commit = mutate_tree.git(self.root, 'rev-parse', '--short=12', 'HEAD')
        self.assertIn('[FAIL] the commit %s holds a mutant of f.txt, ' % commit, out)
        self.assertEqual(status, 1, out)
        # The commit before the run is no part of what the next one is asked about.
        out, status = self.run_tool('grep -q alpha f.txt')
        self.assertNotIn('holds a mutant', out)
        self.assertEqual(status, 0, out)

    def test_a_file_outside_the_repository_is_none_that_git_takes(self):
        with tempfile.TemporaryDirectory() as d:
            Path(d, 'f').write_text('alpha\n')
            (self.root / 's.json').write_text(json.dumps([
                {'file': 'f.txt', 'from': 'alpha', 'to': 'b', 'why': '1',
                 'cmd': 'grep -q alpha f.txt || { git add f.txt; false; }'},
                {'file': os.path.join(d, 'f'), 'from': 'alpha', 'to': 'b', 'why': '2',
                 'cmd': 'grep -q alpha %s/f' % d}]))
            p = subprocess.run([sys.executable, str(self.tool), '--spec', 's.json'],
                               cwd=self.root, capture_output=True, text=True, timeout=60)
        self.assertIn('2 of 2 killed', p.stdout)
        self.assertIn('[FAIL] the index holds a mutant of f.txt, ', p.stdout)

    def test_the_mutant_that_a_killed_run_left_staged_is_named_when_it_is_restored(self):
        apply = load_apply()
        self.file.write_text('omega\n')
        mutate_tree.git(self.root, 'add', 'f.txt')
        (self.save / 'f.txt.orig').write_text('alpha\n')
        with contextlib.redirect_stdout(io.StringIO()) as out:
            apply.restore_all(apply.Tree(str(self.root)))
        self.assertIn('restored f.txt\n[FAIL] the index holds a mutant of f.txt, ',
                      out.getvalue())
        mutate_tree.git(self.root, 'add', 'f.txt')  # the original, now
        (self.save / 'f.txt.orig').write_text('alpha\n')
        with contextlib.redirect_stdout(io.StringIO()) as out:
            apply.restore_all(apply.Tree(str(self.root)))
        self.assertEqual(out.getvalue(), 'restored f.txt\n')

    def test_a_run_whose_oracle_builds_says_what_is_left_built(self):
        self.assertIn('are still those of the last mutant',
                      self.run_tool('grep -q alpha f.txt # make')[0])


def load_apply():
    import test_mutate_oracle
    return test_mutate_oracle.load('apply')


if __name__ == '__main__':
    unittest.main()
