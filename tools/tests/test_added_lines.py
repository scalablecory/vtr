"""tools/lint/added_lines.py, in a repository of the test's own. Mutations:
tools/tests/commit_checks_mutations.json."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

TOOL = Path(__file__).resolve().parents[1] / 'lint/added_lines.py'
sys.path.insert(0, str(TOOL.parent))
import added_lines  # noqa: E402


class AddedLines(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(d.name)
        self.git('init', '-q', '-b', 'main')
        self.write('a.txt', 'old \n')  # not this change's
        self.write('fuzz/corpus/x', 'x\n')
        self.commit()
        self.base = self.git('rev-parse', 'HEAD')

    def git(self, *args, check=True):
        return subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                              cwd=self.root, capture_output=True, text=True,
                              check=check).stdout.strip()

    def write(self, path, text):
        path = self.root / path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def commit(self):
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'c')

    def look(self):
        return added_lines.look(str(self.root), self.base)

    def test_white_space_is_named_but_not_in_a_corpus(self):
        self.write('fuzz/corpus/x', 'trailing \n')
        self.assertEqual(self.look(), [])
        self.write('a.txt', 'old \nnew \n')
        self.assertEqual(self.look(), ['a.txt:2: trailing whitespace.'])
        self.commit()
        self.assertEqual(self.look(), ['a.txt:2: trailing whitespace.'])  # committed since
        self.write('a.txt', 'new\n\n')
        self.git('add', '-A')
        self.assertEqual(self.look(), ['a.txt:2: new blank line at EOF.'])  # staged

    def test_white_space_in_a_patch_is_its_own_but_a_conflict_marker_is_named(self):
        for path in ('top.patch', 'plan/reviews/x.patch'):
            self.write(path, '--- a/x\n+++ b/x\n@@ -1,2 +1,3 @@\n \n+new\n \n')
        self.write('patch.txt', ' \n')
        self.git('add', '-A')
        self.assertEqual(self.look(), ['patch.txt:1: trailing whitespace.'])
        self.write('patch.txt', 'x\n')
        self.write('top.patch', '<<<<<<< HEAD\n')
        self.assertEqual(self.look(), ['top.patch:1: leftover conflict marker'])

    def test_a_conflict_marker_is_named_in_a_corpus_too(self):
        self.write('a.txt', '<<<<<<< HEAD\n')
        self.write('fuzz/corpus/x', '>>>>>>> work\n')
        self.assertEqual(self.look(), ['a.txt:1: leftover conflict marker',
                                       'fuzz/corpus/x:1: leftover conflict marker'])

    def test_a_path_of_the_home_directory_is_named(self):
        with mock.patch.dict(os.environ, HOME='/home/someone'):
            self.write('a.txt', 'see /home/someone/x\n')
            self.assertEqual(self.look(), [
                'a.txt: a path of your home directory: see /home/someone/x'])
            self.write('a.txt', 'see /home/other/x\n')
            self.assertEqual(self.look(), [])

    def test_a_file_in_conflict_is_named_though_its_text_is_whole(self):
        self.git('checkout', '-q', '-b', 'work')
        self.write('a.txt', 'theirs\n')
        self.commit()
        self.git('checkout', '-q', 'main')
        self.write('a.txt', 'ours\n')
        self.commit()
        self.git('merge', 'work', check=False)
        self.write('a.txt', 'both\n')
        self.assertEqual(self.look(), ['a.txt: still in conflict'])

    def test_what_a_merge_brings_is_not_the_mergers(self):
        self.git('checkout', '-q', '-b', 'work')
        self.write('theirs.txt', 'theirs \n')
        self.commit()
        self.git('checkout', '-q', 'main')
        self.write('b.txt', 'b\n')
        self.commit()
        self.git('merge', '--no-commit', '--no-ff', 'work')
        self.write('b.txt', 'b\nours \n')

        def named():
            return added_lines.own(str(self.root), 'HEAD')
        self.assertEqual(named(), ['b.txt:2: trailing whitespace.'])
        self.write('theirs.txt', 'theirs \nmore \n')
        self.assertEqual(named(), ['b.txt:2: trailing whitespace.',
                                   'theirs.txt:2: trailing whitespace.'])

    def test_the_command_fails_when_it_names_one(self):
        def status(*args):
            return subprocess.run([sys.executable, str(TOOL), *args], cwd=self.root,
                                  capture_output=True, text=True)
        self.assertEqual(status(self.base).returncode, 0)
        self.write('a.txt', 'new \n')
        p = status(self.base)
        self.assertEqual((p.returncode, p.stdout), (1, 'a.txt:1: trailing whitespace.\n'))
        self.assertEqual(status('no-such').returncode, 1)
        self.assertEqual(status().returncode, 2)


if __name__ == '__main__':
    unittest.main()
