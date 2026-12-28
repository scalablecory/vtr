"""`tools/merge.py builds` (tools/worktree_builds.py): the build folders of a worktree go only when
its self-review is merged, all is committed and nobody uses it, and nothing else goes with them.
tools/disk.py: the warning of a full disk. In a repository of the test's own."""
import contextlib
import io
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import types
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import disk  # noqa: E402
import merge  # noqa: E402
import worktree_builds  # noqa: E402

REVIEW = 'plan/self-reviews/2026-12-27-%s.md'


class Builds(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.dir = Path(os.path.realpath(d.name))
        self.main = self.dir / 'lead'
        self.main.mkdir()
        self.git('init', '-q', '-b', 'main')
        for name, value in (('user.name', 't'), ('user.email', 't@t')):
            self.git('config', name, value)
        self.write(self.main, '.gitignore', 'build\n')
        self.commit(self.main, 'base')
        self.build(self.main)

    def git(self, *args, cwd=None, check=True):
        return subprocess.run(['git', *args], cwd=cwd or self.main, capture_output=True, text=True,
                              check=check).stdout.strip()

    def write(self, tree, path, text='x'):
        path = tree / path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def commit(self, tree, message):
        self.git('add', '-A', cwd=tree)
        self.git('commit', '-q', '-m', message, cwd=tree)

    def build(self, tree):
        """What ninja made, and what a worker keeps beside it."""
        for path in ('linux-gcc/build.ninja', 'linux-gcc/vtr/a.o', 'standalone/x/build.ninja',
                     'standalone/notes.md', 'for-owner/picture.png', 'songs/a/one.wav',
                     'brief.md'):
            self.write(tree, 'build/' + path)

    def worker(self, name, review=True, merged=True, commits=1):
        """A worktree with a build and COMMITS, the last with its self-review; `merged` into what
        origin/main is."""
        tree = self.dir / name
        self.git('worktree', 'add', '-q', '-b', name, str(tree), 'main')
        for i in range(commits):
            self.write(tree, '%s-%d' % (name, i))
            if review and i == commits - 1:
                self.write(tree, REVIEW % name)
            self.commit(tree, 'work')
        if merged and commits:
            self.git('merge', '-q', '--no-ff', '-m', 'Merge ' + name, name)
        self.publish()
        self.build(tree)
        return tree

    def publish(self):
        self.git('update-ref', 'refs/remotes/origin/main', 'main')

    def files(self):
        return {str(p.relative_to(self.dir)) for p in self.dir.rglob('*')
                if p.is_file() and '.git' not in p.parts and p.name != '.git'}

    def run_it(self, *args, root=None):
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            status = merge.main(['builds', *args], str(root or self.main))
        return status, said.getvalue()

    def stays(self, name, why):
        """It is listed as one that stays, with the reason, and not deleted when named."""
        status, out = self.run_it()
        self.assertEqual(status, 0)
        self.assertRegex(out, r'(?m)^stays +\d+\.\d GB  %s  .*%s' % (name, why))
        before = self.files()
        status, out = self.run_it('--delete', name)
        self.assertEqual(status, 2)
        self.assertRegex(out, r'^\[REFUSED\] %s stays: .*%s' % (name, why))
        self.assertEqual(self.files(), before)

    def test_what_can_go_is_named_and_deleted_by_name_alone(self):
        self.worker('done')
        self.worker('other')
        before = self.files()
        status, out = self.run_it()
        self.assertEqual((status, self.files() == before), (0, True))
        self.assertRegex(out, r'(?m)^can go +0\.0 GB  done  2026-12-27-done\.md$')
        self.assertRegex(out, r'\n0\.0 GB of 0\.0 GB can go: tools/merge\.py builds --delete '
                              r'NAME\.\.\.; .* has [\d.]+ GB free\n$')
        self.assertNotIn('lead', re.sub('--delete.*', '', out))
        status, out = self.run_it('--delete', 'done')
        self.assertEqual((status, out), (0, 'deleted 2 build folders of done, 0.0 GB\n'))
        self.assertEqual(before - self.files(), {
            'done/build/' + f for f in ('linux-gcc/build.ninja', 'linux-gcc/vtr/a.o',
                                        'standalone/x/build.ninja')})

    def test_a_worktree_with_work_that_is_not_in_main_stays(self):
        self.worker('unmerged', merged=False)
        self.stays('unmerged', 'origin/main has not all of its commits')
        tree = self.worker('went-on')
        self.write(tree, 'more')
        self.stays('went-on', 'not committed: more')
        self.commit(tree, 'more')
        self.stays('went-on', 'origin/main has not all of its commits')

    def test_a_worktree_whose_work_is_not_where_head_stands_stays(self):
        tree = self.worker('detached')
        self.write(tree, 'more')
        self.commit(tree, 'more')
        self.git('checkout', '-q', '--detach', 'origin/main', cwd=tree)
        self.stays('detached', 'origin/main has not all of its commits: detached')
        # A commit that no branch has any more, as before an amend, does not count.
        self.git('branch', '-q', '-f', 'detached', 'main')
        self.assertIn('can go', self.run_it()[1])

    def test_a_worktree_in_which_git_is_not_done_stays(self):
        tree = self.worker('begun')
        self.git('checkout', '-q', '-b', 'other', 'HEAD~1', cwd=tree)
        self.write(tree, 'other')
        self.commit(tree, 'other')
        self.git('checkout', '-q', 'begun', cwd=tree)
        self.git('merge', '-q', '--no-commit', '-s', 'ours', 'other', cwd=tree)
        self.git('branch', '-q', '-D', 'other')
        self.stays('begun', 'git is not done there: MERGE_HEAD')
        self.git('merge', '--abort', cwd=tree)
        self.git('rebase', '-q', '--exec', 'false', 'HEAD~1', cwd=tree, check=False)
        self.stays('begun', 'git is not done there: rebase-merge')
        self.git('rebase', '--abort', cwd=tree)
        self.assertEqual(self.run_it('--delete', 'begun')[0], 0)

    def test_a_broken_worktree_stays_and_does_not_stop_the_others(self):
        tree = self.worker('broken')
        self.worker('done')
        (tree / '.git').write_text('gitdir: /nowhere\n')
        self.stays('broken', 'git .*not a git repository')
        self.assertIn('can go', self.run_it()[1])
        self.assertEqual(self.run_it('--delete', 'broken', 'done')[0], 2)
        self.assertFalse((self.dir / 'done/build/linux-gcc').exists())

    def test_what_begins_to_use_it_while_its_size_is_taken_keeps_it(self):
        tree, begun = self.worker('done'), []
        self.addCleanup(lambda: [(p.kill(), p.wait()) for p in begun])

        def size(folders):
            begun.append(subprocess.Popen(['sleep', '60'], cwd=tree))
            return 1
        with mock.patch.object(worktree_builds, 'size', size):
            self.assertEqual(self.run_it('--delete', 'done')[0], 2)
        self.assertTrue((tree / 'build/linux-gcc/vtr/a.o').exists())

    def test_who_comes_right_after_the_question_gets_the_build_back(self):
        tree, begun, before = self.worker('done'), [], self.files()
        self.addCleanup(lambda: [(p.kill(), p.wait()) for p in begun])
        ask = worktree_builds.why_stays

        def asked(*args):
            why = ask(*args)
            begun.append(subprocess.Popen(['sleep', '60'], cwd=tree / 'build/linux-gcc'))
            return why
        with mock.patch.object(worktree_builds, 'why_stays', asked):
            status, out = self.run_it('--delete', 'done')
        self.assertEqual(status, 2)
        self.assertIn('done stays: in use: sleep (%d)' % begun[0].pid, out)
        self.assertEqual(self.files(), before)
        self.assertEqual(sorted(p.name for p in (tree / 'build').iterdir()),
                         ['brief.md', 'for-owner', 'linux-gcc', 'songs', 'standalone'])

    @unittest.skipIf(os.getuid() == 0, 'root reads everything')
    def test_a_build_that_cannot_be_read_does_not_stop_the_others(self):
        tree = self.worker('shut')
        self.worker('done')
        (tree / 'build').chmod(0)
        self.addCleanup((tree / 'build').chmod, 0o755)
        status, out = self.run_it()
        self.assertEqual(status, 0)
        self.assertRegex(out, r'(?m)^stays +0\.0 GB  shut  .*Permission denied')
        self.assertIn('can go', out)
        self.assertNotEqual(self.run_it('--delete', 'shut', 'done')[0], 0)
        self.assertFalse((self.dir / 'done/build/linux-gcc').exists())

    def test_a_worktree_inside_the_checkout_that_lost_its_git_file_stays(self):
        self.dir = self.main / '.claude/worktrees'
        self.write(self.main, '.gitignore', 'build\n.claude\n')
        self.commit(self.main, 'ignores them')
        tree = self.worker('inside')
        self.assertIn('can go', self.run_it()[1])
        (tree / '.git').unlink()
        self.stays('inside', 'git takes it for a part of %s' % self.main)

    def test_what_a_stopped_deletion_left_is_found_again(self):
        tree = self.worker('done')

        def stopped(folder):
            for name in ('build.ninja', 'CMakeCache.txt', '.ninja_log'):
                for path in Path(folder).rglob(name):
                    path.unlink()
            raise KeyboardInterrupt
        with mock.patch.object(worktree_builds.shutil, 'rmtree', stopped):
            self.assertNotEqual(self.run_it('--delete', 'done')[0], 0)
        self.assertFalse((tree / 'build/linux-gcc').exists())
        self.assertTrue(list((tree / 'build').rglob('a.o')))
        self.assertIn('can go', self.run_it()[1])
        self.assertEqual(self.run_it('--delete', 'done')[0], 0)
        self.assertEqual(sorted(p.name for p in (tree / 'build').iterdir()),
                         ['brief.md', 'for-owner', 'songs', 'standalone'])

    def test_a_worktree_without_a_merged_self_review_of_its_own_stays(self):
        self.worker('no-review', review=False)
        self.stays('no-review', 'origin/main has no self-review of it')
        self.worker('done')
        self.worker('new', commits=0)  # nothing of its own yet: all it has is in main
        self.stays('new', 'origin/main has no self-review of it')
        # Others' self-reviews come with main: by a merge, as they are, and with the start.
        tree = self.worker('merges', review=False)
        self.git('merge', '-q', 'main', cwd=tree)
        self.stays('merges', 'origin/main has no self-review of it')
        self.write(self.main, REVIEW % 'the-lead')
        self.commit(self.main, 'a self-review')
        self.publish()
        self.git('merge', '-q', '--ff-only', 'main', cwd=tree)
        self.stays('merges', 'origin/main has no self-review of it')
        self.worker('newest', commits=0)
        self.stays('newest', 'origin/main has no self-review of it')

    def test_a_worktree_that_is_locked_or_in_use_stays(self):
        tree = self.worker('locked')
        self.git('worktree', 'lock', '--reason', 'claude agent', str(tree))
        self.stays('locked', 'locked claude agent')
        self.git('worktree', 'unlock', str(tree))
        with subprocess.Popen(['sleep', '60'], cwd=tree) as p:
            try:
                self.stays('locked', r'in use: sleep \(%d\): works in it' % p.pid)
            finally:
                p.kill()
        self.assertEqual(self.run_it('--delete', 'locked')[0], 0)

    def test_the_main_checkout_and_the_one_it_runs_in_stay(self):
        tree = self.worker('done')
        before = self.files()
        for name, root in (('lead', self.main), ('lead', tree), ('done', tree), ('none', tree),
                           ('done', tree / 'build/songs')):
            status, out = self.run_it('--delete', name, root=root)
            self.assertEqual((status, out), (2, '[REFUSED] %s stays: there is no other worktree '
                                                'of this name\n' % name))
        self.assertEqual(self.files(), before)

    def test_a_refused_name_does_not_stop_the_others(self):
        self.worker('no-review', review=False)
        self.worker('done')
        status, out = self.run_it('--delete', 'no-review', 'done')
        self.assertEqual((status, len(out.splitlines())), (2, 2))
        self.assertFalse((self.dir / 'done/build/linux-gcc').exists())
        self.assertTrue((self.dir / 'no-review/build/linux-gcc').exists())

    def test_no_link_is_followed(self):
        tree = self.worker('done')
        elsewhere = self.dir / 'elsewhere'
        self.write(elsewhere, 'preset/build.ninja')
        (tree / 'build/link').symlink_to(elsewhere / 'preset')
        (tree / 'build/linux-gcc/link').symlink_to(elsewhere)
        self.assertEqual(self.run_it('--delete', 'done')[0], 0)
        self.assertFalse((tree / 'build/linux-gcc').exists())
        self.assertTrue((elsewhere / 'preset/build.ninja').exists())
        other = self.worker('other')
        (other / 'build').rename(self.dir / 'moved')
        (other / 'build').symlink_to(self.dir / 'moved')
        self.assertEqual(self.run_it('--delete', 'other'), (
            0, 'deleted 0 build folders of other, 0.0 GB\n'))
        self.assertTrue((self.dir / 'moved/linux-gcc/build.ninja').exists())


class Disk(unittest.TestCase):
    def test_the_warning_names_the_fuller_disk(self):
        def warning(own, host=None):
            return disk.warning('/r', host='/h', mounted=lambda path: host is not None,
                                usage=lambda path: types.SimpleNamespace(
                                    free=1e9 * {'/r': own, '/h': host}[path]))
        self.assertIsNone(warning(40))
        self.assertIsNone(warning(900, 40))
        self.assertIn('the disk has only 39.9 GB free: tools/merge.py builds', warning(39.9))
        self.assertIn("Windows' disk has only 12.0 GB free", warning(900, 12))
        self.assertIn('the disk has only 3.0 GB free', warning(3, 12))


if __name__ == '__main__':
    unittest.main()
