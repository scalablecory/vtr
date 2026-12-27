"""tools/merge_base.py: which commit a branch left main at, in git repositories of the test's
own."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import merge_base  # noqa: E402


class MergeBase(unittest.TestCase):
    """HEAD is on `work`, off commit `one`, with a commit of its own and a merge of `two`."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.git('init', '-q', '-b', 'main')
        self.one = self.commit('one')
        self.git('checkout', '-q', '-b', 'upstream')
        self.two = self.commit('two')
        self.git('checkout', '-q', '-b', 'work', self.one)
        self.commit('own')
        self.git('merge', '-q', '-m', 'merge', 'upstream')

    def git(self, *args):
        return subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                              cwd=self.dir.name, capture_output=True, text=True,
                              check=True).stdout.strip()

    def commit(self, name):
        Path(self.dir.name, name).write_text(name + '\n')
        self.git('add', '-A')
        self.git('commit', '-q', '-m', name)
        return self.git('rev-parse', 'HEAD')

    def with_main(self):
        return merge_base.with_main(self.dir.name)

    def test_the_later_of_main_and_origin_main_is_taken(self):
        self.assertEqual(self.with_main(), (self.one, 'main'))
        self.git('update-ref', 'refs/remotes/origin/main', self.two)
        self.assertEqual(self.with_main(), (self.two, 'origin/main'))
        self.git('update-ref', 'refs/remotes/origin/main', self.one)
        self.git('update-ref', 'refs/heads/main', self.two)
        self.assertEqual(self.with_main(), (self.two, 'main'))

    def test_how_far_origin_main_is_ahead(self):
        self.assertIsNone(merge_base.behind(self.dir.name))
        self.git('update-ref', 'refs/remotes/origin/main', self.two)
        self.assertIn(' is 0 commit(s) ahead', merge_base.behind(self.dir.name))
        self.git('checkout', '-q', 'upstream')
        self.commit('three')
        self.git('update-ref', 'refs/remotes/origin/main', self.commit('four'))
        self.git('checkout', '-q', 'work')
        self.assertIn(' is 2 commit(s) ahead', merge_base.behind(self.dir.name))

    def test_the_files_in_conflict_until_they_are_added(self):
        self.assertEqual(merge_base.unmerged(self.dir.name), [])
        self.git('checkout', '-q', '-b', 'other', self.one)
        Path(self.dir.name, 'own').write_text('another\n')
        Path(self.dir.name, 'below').mkdir()
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'other')
        with self.assertRaises(subprocess.CalledProcessError):
            self.git('merge', 'work')
        self.assertEqual(merge_base.unmerged(self.dir.name), ['own'])
        self.assertEqual(merge_base.unmerged(self.dir.name + '/below'), ['own'])
        self.git('add', 'own')
        self.assertEqual(merge_base.unmerged(self.dir.name), [])

    def test_without_a_main_there_is_none(self):
        self.git('branch', '-m', 'main', 'trunk')
        self.assertEqual(self.with_main(), (None, None))

    def test_an_ancestor_is_told_from_another_branch(self):
        self.git('checkout', '-q', '-b', 'other', self.one)
        other = self.commit('other')
        self.git('checkout', '-q', 'work')
        self.assertTrue(merge_base.is_ancestor(self.dir.name, self.two))
        self.assertFalse(merge_base.is_ancestor(self.dir.name, other))

    def base(self, rev=None):
        return merge_base.base_revision(self.dir.name, rev)

    def test_the_default_base_is_the_merge_base(self):
        self.git('update-ref', 'refs/remotes/origin/main', self.two)
        self.assertEqual(self.base(), (self.two, None))
        self.assertEqual(self.base('origin/main'), (self.two, None))
        self.assertEqual(self.base('HEAD^'), (self.git('rev-parse', 'HEAD^'), None))

    def test_a_base_whose_changes_the_branch_lacks_is_said(self):
        self.git('checkout', '-q', 'main')
        moved = self.commit('moved')
        self.git('checkout', '-q', 'work')
        sha, note = self.base('main')
        self.assertEqual(sha, moved)
        self.assertIn('main has 1 commit(s) that this branch lacks', note)
        self.assertTrue(note.endswith('the merge base with main, %s' % self.one[:12]), note)

    def test_a_base_older_than_the_merge_base_is_said(self):
        self.git('update-ref', 'refs/remotes/origin/main', self.two)
        sha, note = self.base('main')
        self.assertEqual(sha, self.one)
        self.assertIn('main is older than where this branch left main', note)
        self.assertTrue(note.endswith('the merge base with origin/main, %s' % self.two[:12]),
                        note)

    def test_no_such_commit_and_no_main_are_errors(self):
        with self.assertRaisesRegex(LookupError, 'no commit nosuch'):
            self.base('nosuch')
        self.git('branch', '-m', 'main', 'trunk')
        with self.assertRaisesRegex(LookupError, 'no main or origin/main'):
            self.base()
        self.assertEqual(self.base('trunk'), (self.one, None))


if __name__ == '__main__':
    unittest.main()
