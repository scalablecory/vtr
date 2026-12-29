"""tools/mutate/replay.py, when `--since`'s rules changed since main: they still select the
entries whose recorded verdict really changed in this repository's history. 25 s, so it is
not run for other changes, nor by the oracles of mutate_mutations.json (test_mutate_*.py)."""
from pathlib import Path
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
RULES = ['tools/mutate/' + f for f in ('reasons.py', 'units.py', 'includes.py', 'since.py',
                                       'replay.py', 'history.json')] + [
    'tools/cmake_tests.py', 'tools/cmake_kept.py', 'tools/size/size_check.py']


def git(*args):
    return subprocess.run(['git', *args], cwd=ROOT, capture_output=True, text=True)


class History(unittest.TestCase):
    def test_every_verdict_that_changed_would_have_been_run_again(self):
        base = git('merge-base', 'main', 'HEAD')
        if base.returncode or not git('diff', '--name-only', base.stdout.strip(), '--',
                                      *RULES).stdout:
            self.skipTest("the selection rules are main's (tools/mutate/replay.py runs it)")
        p = subprocess.run([sys.executable, str(ROOT / 'tools/mutate/replay.py')], cwd=ROOT,
                           capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('replay: 20 entries in 14 ranges, 0 problem(s)', p.stdout)


if __name__ == '__main__':
    unittest.main()
