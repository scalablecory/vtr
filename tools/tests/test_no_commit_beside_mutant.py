"""tools/hooks/no_commit_beside_mutant.py, started as Claude Code starts it: with a command as
JSON on its standard input. The checkout is a temporary repository, and the holder of its
lock a process of the test's own. Mutations: tools/tests/mutate_mutations.json."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

HOOK = Path(__file__).resolve().parents[1] / 'hooks' / 'no_commit_beside_mutant.py'
HOLD = ('import fcntl, os, sys\n'
        'f = open(sys.argv[1], "a+")\n'
        'fcntl.flock(f, fcntl.LOCK_EX)\n'
        'f.write("%d\\n" % os.getpid()); f.flush()\n'
        'print("held", flush=True)\n'
        'sys.stdin.read()\n')


class Hook(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.top = Path(d.name).resolve()
        self.root, self.other = self.top / 'held', self.top / 'free'
        env = {k: v for k, v in os.environ.items() if not k.startswith('GIT_')}
        for root in (self.root, self.other):
            (root / 'src').mkdir(parents=True)
            subprocess.run(['git', 'init', '-q', str(root)], check=True, env=env)
        self.save = self.root / 'build' / 'mutate'
        self.save.mkdir(parents=True)

    def hold(self):
        p = subprocess.Popen([sys.executable, '-c', HOLD, str(self.save / 'lock')],
                             stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.addCleanup(p.wait)
        for f in (p.stdin, p.stdout):
            self.addCleanup(f.close)
        self.addCleanup(p.kill)
        self.assertEqual(p.stdout.readline(), 'held\n')

    def run_hook(self, command, cwd=None, tool='Bash'):
        env = {k: v for k, v in os.environ.items() if not k.startswith('GIT_')}
        data = {'tool_name': tool, 'tool_input': {'command': command},
                'cwd': str(cwd or self.root)}
        return subprocess.run([str(HOOK)], input=json.dumps(data), capture_output=True,
                              text=True, env=env)

    def refused(self, command, cwd=None):
        p = self.run_hook(command, cwd)
        self.assertIn(p.returncode, (0, 2), p.stderr)
        self.assertEqual(p.returncode == 2, bool(p.stderr), p.stderr)
        return p.returncode == 2

    def test_refuses_what_stages_commits_or_stashes(self):
        self.hold()
        for command in ('git add a.cpp', 'git commit -m x', 'git stash', 'git stash push -m x',
                        'git rm a', 'git mv a b', 'git rebase --continue',
                        'git merge --continue', 'make && git add -A', 'true; git commit -a',
                        'GIT_EDITOR=true git commit', 'nice git add a', '(git add a)',
                        'git -c core.x=1 commit -m x', 'cd src && git add a',
                        'if true; then git add a; fi', 'echo a\ngit add a'):
            self.assertTrue(self.refused(command), command)

    def test_lets_everything_else_through(self):
        self.hold()
        for command in ('git status', 'git diff --cached', 'git log --oneline', 'git push',
                        'git stash list', 'git stash show', 'git commit-tree abc',
                        "grep -rn 'git add' docs", 'git log --grep "git commit"',
                        'git merge --abort', 'ls', 'git-add'):
            self.assertFalse(self.refused(command), command)
        self.assertEqual(self.run_hook('git add a', tool='Read').returncode, 0)

    def test_goes_by_the_checkout_that_git_runs_in(self):
        self.hold()
        for command, cwd in (('git add a', self.root / 'src'),
                             ('git -C %s add a' % self.root, self.other),
                             ('cd %s && git add a' % self.root, self.other),
                             ('cd .. && cd held && git add a', self.other),
                             ('git -C ../held commit -m x', self.other),
                             ('git add a && cd %s && git add b' % self.root, self.other)):
            self.assertTrue(self.refused(command, cwd), command)
        for command, cwd in (('git add a', self.other),
                             ('git -C %s add a' % self.other, self.root),
                             ('cd %s && git add a' % self.other, self.root),
                             ('git add a', self.top)):
            self.assertFalse(self.refused(command, cwd), command)

    def test_names_the_run_and_the_mutant_a_killed_run_left(self):
        self.assertFalse(self.refused('git add a'))
        (self.save / 'x.orig').write_text('int x;')
        p = self.run_hook('git add a')
        self.assertEqual(p.returncode, 2)
        self.assertIn('--restore', p.stderr)
        self.hold()
        p = self.run_hook('git add a')
        self.assertEqual(p.returncode, 2)
        self.assertIn('stage or commit', p.stderr)

    def test_what_it_cannot_read_goes_through(self):
        self.hold()
        p = subprocess.run([str(HOOK)], input='not json', capture_output=True, text=True)
        self.assertEqual((p.returncode, p.stderr), (0, ''))


if __name__ == '__main__':
    unittest.main()
