"""tools/review_patch.py: a review's uncommitted repro edits go into a `.patch` beside the
report and the files are restored, in a repository of the test's own.
Mutations: tools/tests/review_patch_mutations.json."""
import contextlib
import importlib.util
import io
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1]
s = importlib.util.spec_from_file_location('vtr_review_patch', TOOLS / 'review_patch.py')
rp = importlib.util.module_from_spec(s)
s.loader.exec_module(rp)


class ReviewPatch(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = self.dir.name
        self.write('lib/a/tests/a_test.cpp', 'TEST_CASE("a") {}\n')
        self.write('lib/a/src/a.cpp', 'int a;\n')
        self.write('plan/reviews/README.md', '# Reviews\n')
        self.git('init', '-q')
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'base')
        self.report = 'plan/reviews/2026-12-15-a.md'

    def tearDown(self):
        self.dir.cleanup()

    def git(self, *args):
        return subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                              cwd=self.root, capture_output=True, text=True, check=True).stdout

    def write(self, path, text):
        p = Path(self.root, path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)

    def read(self, path):
        return Path(self.root, path).read_text()

    def run_tool(self, *args):
        out = io.StringIO()
        absolute = [a if a.startswith('-') else os.path.join(self.root, a) for a in args]
        with contextlib.redirect_stdout(out):
            code = rp.main(absolute, root=self.root)
        return code, out.getvalue()

    def edit_repro(self):
        self.write(self.report, '# Review\n')  # the report itself, uncommitted
        self.write('lib/a/tests/a_test.cpp', 'TEST_CASE("a") {}\nTEST_CASE("repro") {}\n')
        self.write('lib/a/tests/repro_test.cpp', 'TEST_CASE("new repro") {}\n')
        self.write('lib/a/src/a.cpp', 'int a = 2;\n')  # outside the PATH given

    def test_the_patch_holds_the_edits_and_the_files_are_restored(self):
        self.edit_repro()
        code, out = self.run_tool(self.report, 'lib/a/tests')
        self.assertEqual(code, 0, out)
        self.assertIn('wrote plan/reviews/2026-12-15-a.patch: 1 changed file(s), 1 new', out)
        patch = self.read('plan/reviews/2026-12-15-a.patch')
        self.assertIn('+TEST_CASE("repro") {}', patch)
        self.assertIn('+TEST_CASE("new repro") {}', patch)
        self.assertNotIn('int a = 2', patch)
        self.assertNotIn('# Review', patch)
        self.assertEqual(self.read('lib/a/tests/a_test.cpp'), 'TEST_CASE("a") {}\n')
        self.assertFalse(Path(self.root, 'lib/a/tests/repro_test.cpp').exists())
        self.assertEqual(self.read('lib/a/src/a.cpp'), 'int a = 2;\n', 'outside PATH: kept')
        self.assertEqual(self.read(self.report), '# Review\n')
        # The patch brings them back.
        self.git('apply', 'plan/reviews/2026-12-15-a.patch')
        self.assertIn('repro', self.read('lib/a/tests/a_test.cpp'))
        self.assertTrue(Path(self.root, 'lib/a/tests/repro_test.cpp').exists())

    def test_keep_leaves_the_edits(self):
        self.edit_repro()
        code, out = self.run_tool(self.report, 'lib/a/tests', '--keep')
        self.assertEqual(code, 0, out)
        self.assertIn('repro', self.read('lib/a/tests/a_test.cpp'))
        self.assertTrue(Path(self.root, 'lib/a/tests/repro_test.cpp').exists())

    def test_an_existing_patch_is_refused_without_force(self):
        self.edit_repro()
        self.write('plan/reviews/2026-12-15-a.patch', 'old\n')
        code, out = self.run_tool(self.report, 'lib/a/tests')
        self.assertEqual(code, 1)
        self.assertIn('refused', out)
        self.assertEqual(self.read('plan/reviews/2026-12-15-a.patch'), 'old\n')
        self.assertIn('repro', self.read('lib/a/tests/a_test.cpp'))
        code, out = self.run_tool(self.report, 'lib/a/tests', '--force')
        self.assertEqual(code, 0, out)
        self.assertIn('+TEST_CASE("repro")', self.read('plan/reviews/2026-12-15-a.patch'))

    def test_the_report_and_the_patch_are_never_taken(self):
        self.edit_repro()
        code, out = self.run_tool(self.report, 'plan/reviews', 'lib/a/tests')
        self.assertEqual(code, 0, out)
        self.assertEqual(self.read(self.report), '# Review\n')
        self.assertNotIn('2026-12-15-a.md', self.read('plan/reviews/2026-12-15-a.patch'))

    def test_nothing_changed_writes_nothing(self):
        code, out = self.run_tool(self.report, 'lib/a/tests')
        self.assertEqual(code, 1)
        self.assertIn('no uncommitted change', out)
        self.assertFalse(Path(self.root, 'plan/reviews/2026-12-15-a.patch').exists())

    def test_a_patch_that_does_not_match_the_tree_restores_nothing(self):
        self.edit_repro()
        real = rp.diff_text
        try:
            rp.diff_text = lambda t, n, root: real(t, n, root).replace('repro', 'other')
            code, out = self.run_tool(self.report, 'lib/a/tests')
        finally:
            rp.diff_text = real
        self.assertEqual(code, 1)
        self.assertIn('does not apply in reverse', out)
        self.assertIn('repro', self.read('lib/a/tests/a_test.cpp'))
        self.assertTrue(Path(self.root, 'lib/a/tests/repro_test.cpp').exists())
        self.assertFalse(Path(self.root, 'plan/reviews/2026-12-15-a.patch').exists())

    def test_patch_path(self):
        self.assertEqual(rp.patch_path('plan/reviews/x.md'), 'plan/reviews/x.patch')
        self.assertEqual(rp.patch_path('plan/reviews/x.txt'), 'plan/reviews/x.txt.patch')


if __name__ == '__main__':
    unittest.main()
