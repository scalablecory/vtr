"""tools/ci/deps_passed.py: a pass of `ci.sh deps` is taken for the tree it ran on and for no
other, in a repository of the test's own. Mutations: tools/tests/deps_passed_mutations.json."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from ci import deps_passed  # noqa: E402


class DepsPassed(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.git('init', '-q', '-b', 'main')
        self.write('.gitignore', 'build/\n')
        self.write('a.py', 'one\n')
        self.git('add', '-A')
        self.commit()
        self.write('build/linux-gcc/build.ninja', 'x')

    def git(self, *args):
        return subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@localhost',
                               *args], cwd=self.root, check=True, capture_output=True,
                              text=True).stdout.strip()

    def commit(self):
        self.git('commit', '-q', '--allow-empty', '-m', 'c')

    def write(self, path, text):
        (self.root / path).parent.mkdir(parents=True, exist_ok=True)
        (self.root / path).write_text(text)

    def passes(self):
        self.assertTrue(deps_passed.record(str(self.root), deps_passed.tree(str(self.root))))
        self.assertTrue(self.passed())

    def passed(self, **env):
        return deps_passed.passed(str(self.root), env)

    def test_none_before_a_pass(self):
        self.assertIsNone(self.passed())

    def test_a_commit_of_the_same_files_keeps_it(self):
        self.git('checkout', '-q', '-b', 'work')
        self.write('a.py', 'two\n')
        self.passes()
        self.git('add', '-A')
        self.assertRegex(self.passed(), r'^\d\d:\d\d$')
        self.commit()
        self.assertTrue(self.passed())

    def test_each_change_of_what_deps_reads_ends_it(self):
        def main_moves():
            self.git('checkout', '-q', '-b', 'work')
            self.git('update-ref', 'refs/heads/main', self.git(
                'commit-tree', '-p', 'HEAD', '-m', 'c', 'HEAD^{tree}'))

        for change in (lambda: self.write('a.py', 'two\n'),  # as long as before
                       lambda: self.write('new.py', ''),
                       lambda: self.git('add', 'new.py'),  # now git knows it
                       lambda: (self.root / 'a.py').chmod(0o755),
                       lambda: (self.root / 'a.py').unlink(),
                       lambda: self.write('build/linux-gcc/build.ninja', 'xy'),
                       lambda: self.write('build/kvm-x86_64/build.ninja', 'x'),
                       main_moves,
                       lambda: self.git('update-ref', 'refs/remotes/origin/main', 'HEAD')):
            self.passes()
            change()
            self.assertIsNone(self.passed())

    def test_an_edit_in_the_instant_of_the_index_is_seen(self):
        # As long as before and with the file times git noted: only the index's own time,
        # which is no later, makes git read the file.
        path, index = self.root / 'a.py', self.root / '.git/index'
        at = path.stat().st_mtime_ns - 60 * 10 ** 9
        os.utime(path, ns=(at, at))
        self.git('config', 'core.trustctime', 'false')
        self.git('add', '-A')
        self.passes()
        path.write_text('two\n')
        os.utime(path, ns=(at, at))
        os.utime(index, ns=(at, at))
        self.assertIsNone(self.passed())

    def test_the_index_is_left_as_it_was(self):
        self.write('new.py', '')
        self.passes()
        self.assertEqual(self.git('status', '--porcelain'), '?? new.py')

    def test_files_edited_during_the_run_leave_no_pass(self):
        before = deps_passed.tree(str(self.root))
        self.write('a.py', 'two\n')
        self.assertFalse(deps_passed.record(str(self.root), before))
        self.assertIsNone(self.passed())

    def test_a_day_later_and_under_ci_it_does_not_count(self):
        self.passes()
        self.assertIsNone(self.passed(CI='true'))
        self.assertIsNone(self.passed(GITHUB_ACTIONS='true'))
        path = self.root / 'build/ci-state/deps-passed.json'
        was = json.loads(path.read_text())
        path.write_text(json.dumps(dict(was, at=was['at'] - 24 * 3600 - 1)))
        self.assertIsNone(self.passed())
        path.write_text('{')
        self.assertIsNone(self.passed())


class Stage(unittest.TestCase):
    """What `ci.sh deps` does with it: the checks are a fake python3, the script the real."""

    def run_stage(self, failing='nothing'):
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp, 'tree')
            (tree / 'tools').mkdir(parents=True)
            ci = Path(__file__).resolve().parents[1] / 'ci.sh'
            (tree / 'tools/ci.sh').write_text(ci.read_text())
            subprocess.run(['git', 'init', '-q', str(tree)], check=True)
            fakes = Path(tmp, 'bin')
            fakes.mkdir()
            (fakes / 'cmake').write_text('#!/bin/sh\n')
            (fakes / 'python3').write_text(
                '#!/bin/sh\necho "$*" >>"%s/calls"\ncase "$*" in *"%s"*) exit 1 ;; '
                '*"deps_passed.py tree") echo STATE ;; esac\n' % (tmp, failing))
            for f in fakes.iterdir():
                f.chmod(0o755)
            p = subprocess.run(['sh', str(tree / 'tools/ci.sh'), 'deps'], text=True, timeout=60,
                               capture_output=True, env=dict(
                                   os.environ, VTR_CI_LOGS=os.path.join(tmp, 'logs'),
                                   PATH='%s:%s' % (fakes, os.environ['PATH'])))
            return p.returncode, Path(tmp, 'calls').read_text().splitlines()

    RECORD = 'tools/ci/deps_passed.py record STATE'

    def test_a_pass_is_noted_with_the_state_from_before_the_checks(self):
        status, calls = self.run_stage()
        self.assertEqual(status, 0)
        self.assertEqual((calls[0], calls[-1]), ('tools/ci/deps_passed.py tree', self.RECORD))

    def test_a_failure_at_any_place_is_not_noted_and_fails(self):
        for failing in ('docs_check.py', 'mutate.py --self-test', 'unit_tests.py',
                        'cmake_tests.py --self-test'):
            status, calls = self.run_stage(failing)
            self.assertEqual(status, 1, failing)
            self.assertNotIn(self.RECORD, calls)

    def test_a_state_that_cannot_be_read_or_noted_fails_nothing(self):
        status, calls = self.run_stage('deps_passed.py tree')
        self.assertEqual(status, 0)
        self.assertFalse([c for c in calls if 'record' in c])
        self.assertEqual(self.run_stage('deps_passed.py record')[0], 0)


if __name__ == '__main__':
    unittest.main()
