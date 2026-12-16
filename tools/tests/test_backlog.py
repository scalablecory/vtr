"""tools/lint/backlog.py: the count of each ratcheted backlog, read from the four ratchet
files of a tree of the test's own (or a git revision of it)."""
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

TOOL = Path(__file__).resolve().parents[1] / 'lint' / 'backlog.py'
spec = importlib.util.spec_from_file_location('backlog', TOOL)
bl = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bl)

LINT = {'_doc': ['x'], 'short-name': {'a.hpp': ['l', 'l', 'k'], 'b.cpp': ['m']},
        'header-bodies': {'a.hpp': 600, 'c.hpp': 450}, 'stranded-comment': {}}
SIZE = {'files': {'big.cpp': 1200}, 'functions': {'big.cpp:f': 170, 'x.hpp:g': 160,
                                                  'x.hpp:h': 155}}
README = {'_doc': ['y'], 'known': {'tcp': ['name']},
          'headings': {'held': {'tcp': ['a', 'b'], 'udp': ['c']}}}
LABELS = {'_doc': 'z', 'linux-gcc': ['a_test', 'b_test'], 'linux-clang': ['c_test']}


class Backlog(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        for path, data in ((bl.LINT, LINT), (bl.SIZE, SIZE), (bl.README, README),
                           (bl.LABELS, LABELS)):
            (self.root / path).parent.mkdir(parents=True, exist_ok=True)
            (self.root / path).write_text(json.dumps(data))

    def tearDown(self):
        self.tmp.cleanup()

    def run_tool(self, *argv):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            code = bl.main(list(argv), root=str(self.root))
        return code, out.getvalue().splitlines()

    def test_counts_findings_and_holders(self):
        self.assertEqual(bl.counts(LINT, SIZE, README), [
            ('short-name', 4, 2, 'files'), ('header-bodies', 2, 2, 'headers'),
            ('stranded-comment', 0, 0, 'files'),
            ('size', 4, 2, 'files (1 over the file limit, 3 functions)'),
            ('headings', 3, 2, 'components')])

    def test_unlabelled_tests_count_per_preset(self):
        code, lines = self.run_tool('unlabelled-tests')
        self.assertEqual(code, 0)
        self.assertEqual(lines[0].split(), ['unlabelled-tests', '3', 'in', '2', 'presets'])

    def test_checks_narrow_the_lines(self):
        code, lines = self.run_tool('header-bodies', 'size')
        self.assertEqual(code, 0)
        self.assertEqual([l.split()[0] for l in lines], ['header-bodies', 'size'])
        self.assertEqual(lines[0].split()[1:], ['2', 'in', '2', 'headers'])
        code, lines = self.run_tool('nosuch')
        self.assertEqual(code, 2)
        self.assertIn('unknown check nosuch', lines[0])

    def test_a_revision(self):
        git = ['git', '-c', 'user.name=t', '-c', 'user.email=t@t', '-C', self.tmp.name]
        subprocess.run(git + ['init', '-q', '-b', 'main'], check=True)
        subprocess.run(git + ['add', '.'], check=True)
        subprocess.run(git + ['commit', '-qm', 'x'], check=True)
        (self.root / bl.LINT).write_text(json.dumps({'header-bodies': {}}))
        code, lines = self.run_tool('header-bodies', '--rev', 'main')
        self.assertEqual(lines[0].split()[1], '2')
        code, lines = self.run_tool('header-bodies')
        self.assertEqual(lines[0].split()[1], '0')
        code, lines = self.run_tool('--rev', 'nosuch')
        self.assertEqual(code, 2)
        self.assertIn('nosuch', lines[0])  # git's message, not a JSON error


if __name__ == '__main__':
    unittest.main()
