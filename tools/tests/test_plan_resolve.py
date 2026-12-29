"""tools/plan/resolve.py: `plan.py resolve` settles a merge conflict in PLAN.md's What's
left section (a side taken, the section regenerated, PLAN.md staged) and refuses one
anywhere else, on real merges in a repository of the test's own.
Mutations: tools/tests/plan_mutations.json."""
import contextlib
import io
from pathlib import Path
import subprocess
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from plan import cli, report, resolve  # noqa: E402
from test_plan import fixture  # noqa: E402


def run(root, *argv):
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        code = cli.main('help\n\nmore', list(argv), root)
    return code, out.getvalue()


class Resolve(unittest.TestCase):
    def setUp(self):
        patch = mock.patch.dict(report.WAITING, {}, clear=True)
        patch.start()
        self.addCleanup(patch.stop)
        self.dir = fixture()
        self.root = self.dir.name
        self.git('init', '-q', '-b', 'main')
        run(self.root, 'write')
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'base')

    def tearDown(self):
        self.dir.cleanup()

    def git(self, *args, check=True):
        return subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                              cwd=self.root, capture_output=True, text=True, check=check)

    def edit(self, path, old, new):
        p = Path(self.root, path)
        text = p.read_text()
        self.assertIn(old, text)
        p.write_text(text.replace(old, new, 1))

    def branch(self, name, path, old, new, write=True):
        self.git('checkout', '-q', '-b', name, 'main')
        self.edit(path, old, new)
        if write:
            run(self.root, 'write')
        self.git('commit', '-q', '-am', name)

    def merge_conflict(self):
        """Two branches change different items of phase 2: the phase file merges, and
        PLAN.md's lines for phase 2 conflict."""
        self.branch('a', 'plan/phase-02-net.md', '- [ ] gap one', '- [x] gap one')
        self.branch('b', 'plan/phase-02-net.md', '        - [ ] the remainder\n',
                    '        - [ ] the remainder\n        - [ ] another remainder\n')
        self.git('merge', '-q', 'a', check=False)

    def test_a_conflict_in_the_section_is_regenerated_and_staged(self):
        self.merge_conflict()
        self.assertIn('<<<<<<<', Path(self.root, 'PLAN.md').read_text())
        self.assertEqual(self.git('diff', '--name-only', '--diff-filter=U').stdout.split(),
                         ['PLAN.md'])
        code, out = run(self.root, 'resolve')
        self.assertEqual(code, 0, out)
        self.assertIn("conflict(s) in What's left settled; PLAN.md regenerated and staged",
                      out)
        text = Path(self.root, 'PLAN.md').read_text()
        self.assertNotIn('<<<<<<<', text)
        self.assertNotIn('=======', text)
        self.assertEqual(run(self.root, 'check')[0], 0)  # current, both sides' ticks in it
        self.assertEqual(self.git('diff', '--name-only', '--diff-filter=U').stdout, '')
        self.assertEqual(self.git('diff', '--name-only').stdout, '', 'PLAN.md is staged')

    def test_a_conflict_outside_the_section_is_refused(self):
        self.branch('a', 'PLAN.md', '| Old | Host | Done |', '| Older | Host | Done |',
                    write=False)
        self.branch('b', 'PLAN.md', '| Old | Host | Done |', '| Oldest | Host | Done |',
                    write=False)
        self.git('merge', '-q', 'a', check=False)
        before = Path(self.root, 'PLAN.md').read_text()
        code, out = run(self.root, 'resolve')
        self.assertEqual(code, 1)
        self.assertIn('refused: PLAN.md conflicts outside its What\'s left section, at lines',
                      out)
        self.assertEqual(Path(self.root, 'PLAN.md').read_text(), before)

    def test_an_unmerged_phase_file_is_refused(self):
        self.branch('a', 'plan/phase-03-late.md', '- [ ] Late work.', '- [x] Late work.')
        self.branch('b', 'plan/phase-03-late.md', '- [ ] Late work.',
                    '- [ ] Late work 2.\n- [ ] More.')
        self.git('merge', '-q', 'a', check=False)
        self.assertIn('plan/phase-03-late.md',
                      self.git('diff', '--name-only', '--diff-filter=U').stdout)
        code, out = run(self.root, 'resolve')
        self.assertEqual(code, 1, out)
        self.assertIn('plan files still unmerged, which the section is computed from: '
                      'plan/phase-03-late.md', out)

    def test_an_unmerged_plan_without_markers_is_regenerated_and_staged(self):
        self.merge_conflict()
        run(self.root, 'write')  # the markers go, PLAN.md stays unmerged
        self.assertNotIn('<<<<<<<', Path(self.root, 'PLAN.md').read_text())
        self.assertEqual(self.git('diff', '--name-only', '--diff-filter=U').stdout.split(),
                         ['PLAN.md'])
        code, out = run(self.root, 'resolve')
        self.assertEqual(code, 0, out)
        self.assertIn('no markers left in unmerged PLAN.md; regenerated and staged', out)
        self.assertEqual(run(self.root, 'check')[0], 0)
        self.assertEqual(self.git('diff', '--name-only', '--diff-filter=U').stdout, '')

    def test_no_conflict_changes_nothing(self):
        code, out = run(self.root, 'resolve')
        self.assertEqual(code, 0)
        self.assertIn('PLAN.md holds no conflict', out)


class Parts(unittest.TestCase):
    def test_hunks_and_first_side(self):
        lines = ['a', '<<<<<<< HEAD', 'ours', '||||||| base', 'old', '=======', 'theirs',
                 '>>>>>>> b', 'c', '<<<<<<< HEAD', 'x', '=======', 'y', '>>>>>>> b']
        spans = resolve.hunks(lines)
        self.assertEqual(spans, [(1, 7), (9, 13)])
        self.assertEqual(resolve.first_side(lines, spans), ['a', 'ours', 'c', 'x'])
        with self.assertRaises(ValueError):
            resolve.hunks(['<<<<<<< HEAD', 'x', '======='])

    def test_a_marker_line_inside_a_side_is_not_a_hunk(self):
        self.assertEqual(resolve.hunks(['=======', '>>>>>>> b']), [])


if __name__ == '__main__':
    unittest.main()
