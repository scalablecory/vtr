"""tools/usage/usage_current.py: a branch that changes public headers looks at the usage
guide, in git repositories of the test's own. Mutations: tools/tests/usage_mutations.json."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'usage'))
import usage_current as uc  # noqa: E402

X = 'libraries/core/x'
HEADER = X + '/include/vtr/x/x.hpp'
WHY = '- Usage guide unchanged: the new overload is for drivers.\n'


class Current(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(d.name)
        self.git('init', '-q', '-b', 'main')
        self.write(HEADER, '// Counts.\nint count(int a, int b);\n')
        self.write(X + '/include/vtr/x/detail/y.hpp', 'int y;\n')
        self.write(X + '/src/x.cpp', 'int z;\n')
        self.write(X + '/USAGE.md', '# x: counts\n')
        self.write(X + '/examples/a.cpp', 'int main() {}\n')
        self.write(X + '/CHANGELOG.md', '# Changelog\n\n- Usage guide unchanged: long ago.\n')
        self.commit()
        self.git('checkout', '-q', '-b', 'work')

    def git(self, *args):
        return subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                              cwd=self.root, capture_output=True, text=True,
                              check=True).stdout.strip()

    def write(self, path, text):
        path = self.root / path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def add(self, path, text):
        self.write(path, (self.root / path).read_text() + text)

    def commit(self):
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'c')

    def problems(self, component=X):
        return uc.Branch(self.root).problems(component)

    def assert_asks(self):
        got = self.problems()
        self.assertEqual(len(got), 1, got)
        self.assertIn('changes include/vtr/x/x.hpp and leaves', got[0])

    def test_nothing_changed(self):
        self.assertEqual(self.problems(), [])

    def test_a_changed_header_asks_for_the_guide_committed_or_not(self):
        self.add(HEADER, 'int more();\n')
        self.assert_asks()
        self.commit()
        self.assert_asks()

    def test_the_guide_or_an_example_answers(self):
        self.add(HEADER, 'int more();\n')
        for path in (X + '/USAGE.md', X + '/examples/a.cpp', X + '/examples/new.cpp'):
            with self.subTest(path):
                self.write(path, 'changed\n')
                self.assertEqual(self.problems(), [])
                self.git('checkout', '-q', X + '/USAGE.md', X + '/examples')
                self.git('clean', '-qfd', X)
        self.assert_asks()

    def test_a_line_this_branch_adds_to_the_changelog_answers(self):
        self.add(HEADER, 'int more();\n')
        self.add(X + '/CHANGELOG.md', '- Usage guide unchanged:\n')
        self.assert_asks()  # no reason; and the line of long ago is not this branch's
        self.add(X + '/CHANGELOG.md', WHY)
        self.assertEqual(self.problems(), [])
        self.commit()
        self.assertEqual(self.problems(), [])

    def test_comments_white_space_and_private_files_do_not_count(self):
        self.write(HEADER, '// Counts well.\n\nint count(int a,\n          int b);\n')
        self.add(X + '/include/vtr/x/detail/y.hpp', 'int w;\n')
        self.add(X + '/src/x.cpp', 'int w;\n')
        self.assertEqual(self.problems(), [])

    def test_a_new_and_a_removed_header_count(self):
        self.write(X + '/include/vtr/x/new.hpp', 'int n;\n')
        self.assertIn('new.hpp', self.problems()[0])
        (self.root / X / 'include/vtr/x/new.hpp').unlink()
        (self.root / HEADER).unlink()
        self.assert_asks()

    def test_several_headers_are_counted(self):
        self.add(HEADER, 'int more();\n')
        self.write(X + '/include/vtr/x/z.hpp', 'int n;\n')
        self.assertIn('x.hpp and 1 more and leaves', self.problems()[0])

    def test_a_component_without_a_guide_owes_nothing(self):
        self.write('libraries/core/xy/include/vtr/xy/a.hpp', 'int a;\n')
        self.assertEqual(self.problems('libraries/core/xy'), [])
        self.assertEqual(self.problems(), [])

    def test_a_branch_that_writes_the_guide_has_looked_at_it(self):
        self.write('libraries/core/xy/include/vtr/xy/a.hpp', 'int a;\n')
        self.write('libraries/core/xy/USAGE.md', '# xy: a\n')
        self.assertEqual(self.problems('libraries/core/xy'), [])

    def test_a_guide_does_not_disappear(self):
        (self.root / X / 'USAGE.md').unlink()
        self.assertEqual(self.problems(), ['this branch removes USAGE.md'])

    def test_what_main_changed_is_not_the_branchs_after_a_merge_or_a_rebase(self):
        self.write('other', 'mine\n')
        self.commit()
        self.git('checkout', '-q', 'main')
        self.add(HEADER, 'int from_main();\n')
        self.commit()
        self.assertEqual(self.problems(), [])  # on main itself nothing is a branch's
        self.git('checkout', '-q', 'work')
        self.git('branch', 'again')
        self.git('merge', '-q', '-m', 'm', 'main')
        self.assertEqual(self.problems(), [])
        self.git('checkout', '-q', 'again')
        self.git('rebase', '-q', 'main')
        self.assertEqual(self.problems(), [])

    def test_a_guide_that_came_with_main_is_owed_a_look(self):
        # The branch changed the header before main had a guide.
        self.git('checkout', '-q', 'main')
        self.git('rm', '-q', X + '/USAGE.md')
        self.git('commit', '-q', '-m', 'none')
        self.git('checkout', '-q', '-B', 'work')
        self.add(HEADER, 'int more();\n')
        self.commit()
        self.assertEqual(self.problems(), [])
        self.git('checkout', '-q', 'main')
        self.write(X + '/USAGE.md', '# x: counts\n')
        self.commit()
        self.git('checkout', '-q', 'work')
        self.git('merge', '-q', '-m', 'm', 'main')
        self.assert_asks()

    def test_without_a_main_there_is_no_base(self):
        self.git('branch', '-D', 'main')
        self.assertIsNone(uc.Branch(self.root).base)


if __name__ == '__main__':
    unittest.main()
