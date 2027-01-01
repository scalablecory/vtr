"""tools/mutate/unproven.py: the mutation entries of a branch that no run has judged, which
`check.py gate` names at its end. The runs are mutate.py's, with shell oracles, in a repository of
the test's own (mutate_tree.py). Mutations: tools/tests/mutate_mutations.json."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import gate  # noqa: E402
import mutate_tree  # noqa: E402
from mutate import unproven  # noqa: E402

KILL = 'grep -q alpha target.txt'


def entry(why, cmd=KILL, **more):
    return dict({'file': 'target.txt', 'from': 'alpha', 'to': 'omega', 'cmd': cmd, 'why': why},
                **more)


class Branch(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(d.name).resolve() / 'repo'
        self.root.mkdir()
        self.tool = mutate_tree.make(self.root)
        (self.root / '.gitignore').write_text('build/\n')
        (self.root / 'target.txt').write_text('keep alpha here\n')
        self.specs(a=[entry('old')])
        self.commit()
        self.base = mutate_tree.git(self.root, 'rev-parse', 'HEAD')

    def specs(self, **specs):
        for name, entries in specs.items():
            (self.root / (name + '_mutations.json')).write_text(json.dumps(entries))

    def commit(self):
        mutate_tree.git(self.root, 'add', '-A')
        mutate_tree.git(self.root, 'commit', '-q', '-m', 'x')

    def run_tool(self, *args, root=None):
        env = {k: v for k, v in os.environ.items()
               if k not in ('VTR_MUTATE_SAVE', 'PYTHONDONTWRITEBYTECODE')}
        root = root or self.root
        return subprocess.run([sys.executable, str(Path(root) / 'tools/mutate.py'), *args],
                              cwd=root, env=env, capture_output=True, text=True, timeout=60)

    def lines(self, **how):
        return unproven.lines(str(self.root), self.base, **how)

    def test_what_the_branch_added_and_never_ran_is_named(self):
        self.assertEqual(self.lines(), [])  # an entry of main's is not the branch's
        self.specs(a=[entry('old'), entry('one'), entry('two')])
        self.commit()
        self.specs(b=[entry('three')])  # not committed, nor known to git
        self.assertEqual(self.lines(), [
            "[note] 3 of the branch's 3 mutation entries have no verdict that proves them:",
            '    a_mutations.json: 1-2: never ran', '    b_mutations.json: 0: never ran',
            '    tools/mutate.py --spec a_mutations.json --only 1-2; '
            'tools/mutate.py --spec b_mutations.json --only 0'])

    def test_check_spec_asks_for_a_run_of_a_text_newer_than_its_verdict(self):
        mutate_tree.git(self.root, 'update-ref', 'refs/remotes/origin/main', self.base)

        def notes(*args):
            p = self.run_tool('--check-spec', *args)
            self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
            return [l for l in p.stdout.splitlines() if l.startswith('[note]')]
        self.assertEqual(notes(), [])  # main's never ran either, and is not this branch's
        self.specs(a=[entry('old'), entry('one')])
        asks = ['[note] no run has passed an entry with this text; run it: tools/mutate.py '
                '--spec a_mutations.json --only 1']
        self.assertEqual(notes(), asks)
        self.run_tool('--spec', 'a_mutations.json', '--only', '1')
        self.assertEqual(notes(), [])
        self.specs(a=[entry('old'), dict(entry('one'), **{'from': 'alpha here'})])
        self.assertEqual(notes(), asks)
        self.assertEqual(notes('--changed', self.base), asks)

    def test_one_whose_oracle_skips_here_is_a_note_whatever_the_mark(self):
        skip = 'python3 -c "import unittest; T = type(\'T\', (unittest.TestCase,), dict(' \
               'test_x=unittest.skip(\'no\')(lambda s: 0))); unittest.main()"'
        self.specs(a=[entry('old'), entry('one', skip)])
        self.run_tool('--spec', 'a_mutations.json', '--only', '1')
        note = ["[note] 1 of the branch's 1 mutation entries ran nowhere: its oracle skips on this "
                'machine']
        self.assertEqual(self.lines(mark='[FAIL]'), note)
        self.specs(a=[entry('old'), entry('one', skip), entry('two')])
        self.assertEqual([l.split(' ')[0] for l in self.lines(mark='[FAIL]')[:2]],
                         ['[note]', '[FAIL]'])

    def test_one_that_was_killed_is_not_named_also_after_the_code_moved_on(self):
        self.specs(a=[entry('old'), entry('one', to='beta'), entry('two', to='gamma')])
        self.run_tool('--spec', 'a_mutations.json', '--only', '1')
        self.assertIn('    a_mutations.json: 2: never ran', self.lines())
        self.run_tool('--spec', 'a_mutations.json', '--only', '2')
        (self.root / 'target.txt').write_text('keep alpha here, and more\n')
        self.assertEqual(self.lines(), [])

    def test_those_that_passed_at_older_code_alone_are_counted_with_their_command(self):
        def older():
            return unproven.older(str(self.root), self.base)
        self.specs(a=[entry('old'), entry('one', to='beta'), entry('two', to='gamma')],
                   b=[entry('three', test='x_test')])
        self.assertEqual(older(), [])  # one that never ran is `lines`' to name
        self.run_tool('--spec', 'a_mutations.json', '--only', '1')
        self.assertEqual(older(), [])
        (self.root / 'target.txt').write_text('keep alpha here, and more\n')
        self.assertEqual(older(), [
            '[note] 1 of the branch\'s 3 mutation entries passed, but at older code (all by a '
            'command, for which any changed file of the tree is newer code):',
            '    tools/mutate.py --spec a_mutations.json --only 1'])
        self.run_tool('--spec', 'a_mutations.json', '--only', '1')
        self.assertEqual(older(), [])

    def test_a_survivor_is_named_as_one_until_a_run_kills_it(self):
        flag = 'test -e fixed || exit 0; ' + KILL
        self.specs(a=[entry('old'), entry('one', flag)])
        self.run_tool('--spec', 'a_mutations.json', '--only', '1')
        self.assertIn('    a_mutations.json: 1: survived', self.lines())
        (self.root / 'fixed').write_text('')
        self.run_tool('--spec', 'a_mutations.json', '--only', '1')
        self.assertEqual(self.lines(), [])

    def test_a_survivor_that_is_expected_is_a_pass(self):
        self.specs(a=[entry('old'), entry('one', 'true', expect='survives')])
        self.run_tool('--spec', 'a_mutations.json', '--only', '1')
        self.assertEqual(self.lines(), [])

    def test_the_record_tells_it_when_the_run_s_file_is_gone(self):
        self.specs(a=[entry('old'), entry('one')])
        self.run_tool('--spec', 'a_mutations.json', '--only', '1')
        shutil.rmtree(self.root / 'build/mutate/verdicts')
        self.assertEqual(self.lines(), [])

    def test_the_run_s_file_tells_it_when_the_record_is_of_other_options(self):
        self.specs(a=[entry('old'), entry('one')])
        self.run_tool('--spec', 'a_mutations.json', '--only', '1', '--timeout', '30')
        self.assertEqual(self.lines(), [])

    def test_a_run_in_another_worktree_counts(self):
        self.specs(a=[entry('old'), entry('one')])
        self.commit()
        other = self.root.parent / 'other'
        mutate_tree.git(self.root, 'worktree', 'add', '-q', '--detach', str(other))
        self.run_tool('--spec', 'a_mutations.json', '--only', '1', root=other)
        self.assertEqual(self.lines(), [])

    def test_an_edited_entry_is_a_new_one(self):
        self.specs(a=[entry('old'), entry('one')])
        self.run_tool('--spec', 'a_mutations.json')
        self.specs(a=[entry('old'), entry('one', to='beta')])
        self.assertIn('    a_mutations.json: 1: never ran', self.lines())

    def test_an_entry_that_only_moved_with_its_code_needs_no_run(self):
        (self.root / 'new.txt').write_text('keep alpha here\n')
        self.specs(a=[entry('old', file='new.txt')])
        self.assertEqual(self.lines(), [])
        # Its own last run has the word all the same.
        self.specs(a=[entry('old', file='new.txt', cmd='true')])
        self.commit()
        self.base = mutate_tree.git(self.root, 'rev-parse', 'HEAD')
        self.specs(a=[entry('old', cmd='true')])
        self.assertEqual(self.lines(), [])
        self.run_tool('--spec', 'a_mutations.json')
        self.assertIn('    a_mutations.json: 0: survived', self.lines())

    def test_a_second_entry_with_the_text_of_one_that_stayed_or_moved_is_new(self):
        self.specs(a=[entry('old'), entry('old', file='new.txt')])
        self.assertIn('    a_mutations.json: 1: never ran', self.lines())
        self.specs(a=[entry('old', file='new.txt'), entry('old', file='other.txt')])
        self.assertIn('    a_mutations.json: 1: never ran', self.lines())
        self.specs(a=[entry('old', file='new.txt', to='beta')])
        self.assertIn('    a_mutations.json: 0: never ran', self.lines())


class Gate(unittest.TestCase):
    def test_a_repository_without_main_or_with_a_broken_spec_stops_no_gate(self):
        ask = gate.unjudged_entries
        with patch.object(gate.merge_base, 'with_main', return_value=(None, None)):
            self.assertEqual(ask('[FAIL]'), [])
        with patch.object(gate.merge_base, 'with_main', return_value=('x', 'main')), \
                patch.object(gate.unproven, 'lines', side_effect=ValueError('line 3')):
            self.assertRegex(ask('[FAIL]')[0], r'^\[note\] .* is not known: line 3')
        with patch.object(gate.merge_base, 'with_main', return_value=('x', 'main')), \
                patch.object(gate.unproven, 'lines', return_value=[]) as lines:
            ask('[FAIL]')
        self.assertEqual(lines.call_args.kwargs, {'mark': '[FAIL]'})

    def test_nor_does_the_count_of_those_at_older_code(self):
        with patch.object(gate.merge_base, 'with_main', return_value=(None, None)):
            self.assertEqual(gate.older_entries(), [])
        with patch.object(gate.merge_base, 'with_main', return_value=('x', 'main')), \
                patch.object(gate.unproven, 'older', side_effect=ValueError('line 3')):
            self.assertRegex(gate.older_entries()[0], r'^\[note\] .* is not known: line 3')


if __name__ == '__main__':
    unittest.main()
