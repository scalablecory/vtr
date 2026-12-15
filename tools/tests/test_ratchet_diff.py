"""tools/lint/ratchet_diff.py: the change between two ratchets counts repeated items (a set
difference once hid a dropped repeat) and header-bodies counts."""
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

TOOL = Path(__file__).resolve().parents[1] / 'lint' / 'ratchet_diff.py'
spec = importlib.util.spec_from_file_location('ratchet_diff', TOOL)
rd = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rd)

OLD = {'_doc': ['x'], 'short-name': {'a.hpp': ['name `l` in `f`', 'name `l` in `f`', 'k'],
                                     'gone.hpp': ['z']},
       'header-bodies': {'a.hpp': 678, 'b.hpp': 500}}
NEW = {'_doc': ['y'], 'short-name': {'a.hpp': ['name `l` in `f`', 'k', 'k', 'k'],
                                     'new.hpp': ['n']},
       'header-bodies': {'a.hpp': 317, 'c.hpp': 450}}


class Changes(unittest.TestCase):
    def test_repeats_count(self):
        rows = rd.changes(OLD, NEW)
        self.assertIn(('-', 'short-name', 'a.hpp', 'name `l` in `f`', 1), rows)
        self.assertIn(('+', 'short-name', 'a.hpp', 'k', 2), rows)
        self.assertIn(('-', 'short-name', 'gone.hpp', 'z', 1), rows)
        self.assertIn(('+', 'short-name', 'new.hpp', 'n', 1), rows)

    def test_counts_and_files_that_come_and_go(self):
        rows = [r for r in rd.changes(OLD, NEW) if r[1] == 'header-bodies']
        self.assertEqual(rows, [('~', 'header-bodies', 'a.hpp', (678, 317), 1),
                                ('~', 'header-bodies', 'b.hpp', (500, None), 1),
                                ('~', 'header-bodies', 'c.hpp', (None, 450), 1)])

    def test_the_same_ratchet_has_no_change(self):
        self.assertEqual(rd.changes(OLD, json.loads(json.dumps(OLD))), [])

    def test_lines_and_summary(self):
        lines = []
        rd.show(rd.changes(OLD, NEW), lines.append)
        self.assertIn('+ short-name a.hpp: k (x2)', lines)
        self.assertIn('- short-name a.hpp: name `l` in `f`', lines)
        self.assertIn('~ header-bodies b.hpp: 500 -> none', lines)
        self.assertEqual(lines[-1], 'ratchet: +3 -2 items, 3 counts changed, in 5 files')


class Cli(unittest.TestCase):
    def run_tool(self, argv, root):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            code = rd.main(argv, root=str(root))
        return code, out.getvalue()

    def test_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            a, b = Path(tmp, 'a.json'), Path(tmp, 'b.json')
            a.write_text(json.dumps(OLD))
            b.write_text(json.dumps(NEW))
            code, out = self.run_tool(['--files', str(a), str(b)], tmp)
            self.assertEqual(code, 0)
            self.assertIn('+ short-name a.hpp: k (x2)', out)

    def test_a_revision_against_the_working_tree(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'tools/lint').mkdir(parents=True)
            git = ['git', '-c', 'user.name=t', '-c', 'user.email=t@t', '-C', tmp]
            subprocess.run(git + ['init', '-q', '-b', 'main'], check=True)
            (root / rd.PATH).write_text(json.dumps(OLD))
            subprocess.run(git + ['add', '.'], check=True)
            subprocess.run(git + ['commit', '-qm', 'x'], check=True)
            (root / rd.PATH).write_text(json.dumps(NEW))
            code, out = self.run_tool([], root)
            self.assertEqual(code, 0, out)
            self.assertIn('ratchet: +3 -2 items', out)
            code, out = self.run_tool(['--base', 'main', '--head', 'main'], root)
            self.assertIn('ratchet: +0 -0 items, 0 counts changed, in 0 files', out)
            code, out = self.run_tool(['--base', 'nosuch'], root)
            self.assertEqual(code, 2)
            self.assertIn('nosuch', out)  # git's own message, not a JSON error


if __name__ == '__main__':
    unittest.main()
