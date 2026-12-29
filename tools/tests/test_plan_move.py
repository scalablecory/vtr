"""tools/plan.py find and move (tools/plan/move.py): an item found by its first line, and
moved word for word under a "From phase N" bullet. Mutations:
tools/tests/plan_move_mutations.json."""
import contextlib
import io
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from plan import cli, move  # noqa: E402
from test_docs_check import tree  # noqa: E402

PLAN = '''# Plan

| Phase | Deliverable | Needs | Status |
|---|---|---|---|
| [2](plan/phase-02-net.md) | Net | Host | Started |
| [3](plan/phase-03-late.md) | Late | Host | Not started |
'''

NET = '''# Phase 2

## Routing

- [ ] Routing: the table and its
      lookup, wrapped.
  - [x] done part
  - [ ] Gap one cites X-2.
    - [ ] its `deep` part
- [x] Ticked parent for X-1:
  - [x] Done gap.
- [ ] Twin item.

## Later

- [ ] Another parent:
  - [ ] Twin item.
'''

LATE = '''# Phase 3

Intro text.

## Items

- [ ] Late work.

## Notes

Prose.
'''

REPORT = '''# Review

Index: ids `X-`. Subject: The thing.

## X-1. one
## X-2. two
## X-3. three
'''


def fixture(extra=None):
    files = {'PLAN.md': PLAN, 'plan/phase-02-net.md': NET, 'plan/phase-03-late.md': LATE,
             'plan/tools.md': '# Tools\n\n- [ ] Tool item.\n',
             'plan/done/phase-01-old.md': '- [x] Old work.\n',
             'plan/reviews/2026-12-11-a.md': REPORT}
    files.update(extra or {})
    return tree(files)


def run(root, *argv):
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        code = cli.main('help\n\nmore', list(argv), root)
    return code, out.getvalue()


def read(root, rel):
    return Path(root, rel).read_text()


class Find(unittest.TestCase):
    def test_file_line_phase_section_and_parents(self):
        with fixture() as root:
            code, out = run(root, 'find', 'its `deep` part')
        self.assertEqual(code, 0, out)
        lines = out.splitlines()
        self.assertEqual(lines[0], 'plan/phase-02-net.md:9: [ ] its deep part '
                         '(phase 2, "Routing"; 0 open sub-items)')
        self.assertEqual(lines[1], '  under plan/phase-02-net.md:5 [ ] Routing: the table '
                         'and its lookup, wrapped.')
        self.assertEqual(lines[2], '    under plan/phase-02-net.md:8 [ ] Gap one cites X-2.')
        self.assertEqual(lines[3], 'plan: find: 1 item(s) match')

    def test_open_sub_items_and_tick(self):
        with fixture() as root:
            out = run(root, 'find', 'Routing:')[1]
            self.assertIn(':5: [ ] Routing: the table and its lookup, wrapped. (phase 2, '
                          '"Routing"; 2 open sub-items)', out)
            self.assertIn(':10: [x] Ticked parent for X-1:', run(root, 'find', 'Ticked')[1])

    def test_a_repeated_first_line_lists_each_with_its_parent(self):
        with fixture() as root:
            out = run(root, 'find', 'Twin item')[1]
        self.assertIn('plan/phase-02-net.md:12: [ ] Twin item. (phase 2, "Routing"', out)
        self.assertIn('plan/phase-02-net.md:17: [ ] Twin item. (phase 2, "Later"', out)
        self.assertIn('  under plan/phase-02-net.md:16 [ ] Another parent:', out)
        self.assertIn('2 item(s) match', out)

    def test_a_wrapped_first_paragraph_matches_as_plain_text(self):
        with fixture() as root:
            self.assertIn('\nplan: find: 1 item(s)', run(root, 'find', 'its lookup, wrapped')[1])
            self.assertIn('\nplan: find: 1 item(s)', run(root, 'find', 'its deep part')[1])

    def test_markup_in_the_needle_matches_the_raw_first_line(self):
        late = LATE.replace('Late work.', 'Late work, see [the doc](plan/x.md).')
        with fixture({'plan/phase-03-late.md': late}) as root:
            self.assertIn('\nplan: find: 1 item(s)', run(root, 'find', '](plan/x.md)')[1])
            # A needle of markup alone is no empty plain-text needle matching everything.
            self.assertIn('\nplan: find: 1 item(s)', run(root, 'find', '`')[1])

    def test_tools_file_and_done_files(self):
        with fixture() as root:
            self.assertIn('plan/tools.md:3: [ ] Tool item. (tools, "Tools"',
                          run(root, 'find', 'Tool item')[1])
            code, out = run(root, 'find', 'Old work')
            self.assertEqual(code, 1)
            self.assertIn('0 item(s)', out)
            code, out = run(root, 'find', 'Old work', '--done')
            self.assertEqual(code, 0, out)
            self.assertIn('plan/done/phase-01-old.md:1: [x] Old work. (phase 1', out)


class Move(unittest.TestCase):
    def test_dry_run_writes_nothing(self):
        with fixture() as root:
            code, out = run(root, 'move', 'its `deep`', '--to', '3', '--section', 'Items')
            self.assertEqual(code, 0, out)
            self.assertIn('dry run', out)
            self.assertEqual(read(root, 'plan/phase-02-net.md'), NET)
            self.assertEqual(read(root, 'plan/phase-03-late.md'), LATE)

    def test_a_sub_item_moves_with_its_subtree_under_the_bullet(self):
        with fixture() as root:
            code, out = run(root, 'move', 'Gap one', '--to', '3', '--section', 'Items',
                            '--write')
            self.assertEqual(code, 0, out)
            self.assertIn('X-2: phase 2 -> phase 3', out)
            self.assertEqual(read(root, 'plan/phase-03-late.md'), LATE.replace(
                '- [ ] Late work.\n',
                '- [ ] Late work.\n'
                '- From phase 2, Routing: the table and its lookup, wrapped:\n'
                '  - [ ] Gap one cites X-2.\n'
                '    - [ ] its `deep` part\n'))
            self.assertEqual(read(root, 'plan/phase-02-net.md'), NET.replace(
                '  - [ ] Gap one cites X-2.\n    - [ ] its `deep` part\n', ''))

    def test_a_second_move_joins_the_same_bullet(self):
        with fixture() as root:
            run(root, 'move', 'Gap one', '--to', '3', '--section', 'Items', '--write')
            code, out = run(root, 'move', 'done part', '--to', '3', '--section', 'Items',
                            '--write')
            self.assertEqual(code, 0, out)
            text = read(root, 'plan/phase-03-late.md')
        self.assertEqual(text.count('- From phase 2, Routing'), 1)
        self.assertIn('    - [ ] its `deep` part\n  - [x] done part\n\n## Notes', text)

    def test_a_top_level_item_is_labelled_by_its_section_after_prose(self):
        with fixture() as root:
            code, out = run(root, 'move', 'Ticked parent', '--to', '3', '--section',
                            'Notes', '--write')
            self.assertEqual(code, 0, out)
            late = read(root, 'plan/phase-03-late.md')
            net = read(root, 'plan/phase-02-net.md')
        self.assertTrue(late.endswith('Prose.\n\n- From phase 2, Routing:\n'
                                      '  - [x] Ticked parent for X-1:\n'
                                      '    - [x] Done gap.\n'), late)
        self.assertIn('wrapped.\n  - [x] done part\n  - [ ] Gap one cites X-2.\n'
                      '    - [ ] its `deep` part\n- [ ] Twin item.\n', net)

    def test_a_move_keeps_one_blank_line_and_a_blank_before_the_next_heading(self):
        late = '# Phase 3\n\n## Items\n\n- [ ] Only.\n\n## Notes\n'
        with fixture({'plan/phase-03-late.md': late}) as root:
            code, out = run(root, 'move', 'Only.', '--to', '2', '--section', 'Later',
                            '--write')
            self.assertEqual(code, 0, out)
            self.assertEqual(read(root, 'plan/phase-03-late.md'),
                             '# Phase 3\n\n## Items\n\n## Notes\n')
            self.assertTrue(read(root, 'plan/phase-02-net.md').endswith(
                '  - [ ] Twin item.\n- From phase 3, Items:\n  - [ ] Only.\n'))
        mid = LATE.replace('## Notes', '## Next')
        with fixture({'plan/phase-03-late.md': mid + '\n## Notes\n'}) as root:
            run(root, 'move', 'Twin item', '--under', 'Another', '--to', '3', '--section',
                'Next', '--write')
            self.assertIn('Prose.\n\n- From phase 2, Another parent:\n  - [ ] Twin item.\n'
                          '\n## Notes', read(root, 'plan/phase-03-late.md'))
        # A heading right after the section's last line gets a blank line before it.
        tight = '# Phase 3\n\n## Items\n- [ ] Late work.\n## Notes\n'
        with fixture({'plan/phase-03-late.md': tight}) as root:
            run(root, 'move', 'done part', '--to', '3', '--section', 'Items', '--write')
            self.assertIn('  - [x] done part\n\n## Notes', read(root, 'plan/phase-03-late.md'))

    def test_a_move_within_one_file(self):
        with fixture() as root:
            code, out = run(root, 'move', 'done part', '--to', 'plan/phase-02-net.md',
                            '--section', 'Later', '--write')
            self.assertEqual(code, 0, out)
            net = read(root, 'plan/phase-02-net.md')
        self.assertNotIn('wrapped.\n  - [x] done part', net)
        self.assertTrue(net.endswith('- From phase 2, Routing: the table and its lookup, '
                                     'wrapped:\n  - [x] done part\n'), net)

    def test_several_matches_are_listed_and_under_picks_one(self):
        with fixture() as root:
            code, out = run(root, 'move', 'Twin item', '--to', '3', '--section', 'Items')
            self.assertEqual(code, 1)
            self.assertIn('2 items match', out)
            self.assertIn(':17: [ ] Twin item.', out)
            code, out = run(root, 'move', 'Twin item', '--under', 'Another', '--to', '3',
                            '--section', 'Items')
            self.assertEqual(code, 0, out)
            self.assertIn('plan/phase-02-net.md:17 (1 lines)', out)

    def test_a_label_that_fixes_an_id_is_refused(self):
        # X-3 is not cited: the bullet would cite it over a ticked item, fixing it.
        with fixture() as root:
            code, out = run(root, 'move', 'done part', '--to', '3', '--section', 'Items',
                            '--label', 'From phase 2, X-3:', '--write')
            self.assertEqual(code, 1, out)
            self.assertIn('X-3: not cited -> fixed', out)
            self.assertIn('refused', out)
            self.assertEqual(read(root, 'plan/phase-03-late.md'), LATE)
            code, out = run(root, 'move', 'done part', '--to', '3', '--section', 'Items',
                            '--label', 'From phase 2, the routing:')
            self.assertEqual(code, 0, out)

    def test_a_label_that_reopens_a_fixed_id_is_refused(self):
        with fixture() as root:
            code, out = run(root, 'move', 'Late work', '--to', '2', '--section', 'Later',
                            '--label', 'From phase 3, X-1:')
            self.assertEqual(code, 1, out)
            self.assertIn('X-1: fixed -> phase 2', out)

    def test_a_section_must_be_one_heading(self):
        with fixture() as root:
            code, out = run(root, 'move', 'Gap one', '--to', '3', '--section', 'Nowhere')
            self.assertEqual(code, 1)
            self.assertIn('0 headings hold "Nowhere"; the headings are: Phase 3; Items; Notes',
                          out)
            self.assertIn('3 headings', run(root, 'move', 'Gap one', '--to', '3',
                                            '--section', 'e')[1])

    def test_targets(self):
        with fixture() as root:
            self.assertEqual(move.target_file(root, '3'), 'plan/phase-03-late.md')
            self.assertEqual(move.target_file(root, 'plan/phase-03-late.md'),
                             'plan/phase-03-late.md')
            self.assertEqual(move.target_file(root, 'tools'), 'plan/tools.md')
            code, out = run(root, 'move', 'Gap one', '--to', '9', '--section', 'Items')
            self.assertEqual(code, 1)
            self.assertIn('no open phase or plan file 9', out)


class Verify(unittest.TestCase):
    before = {'a': '- [ ] x\n  - [ ] y\n', 'b': '## S\n'}
    moved = ['  - [ ] y']

    def test_the_lines_moved_and_the_label_pass(self):
        after = {'a': '- [ ] x\n', 'b': '## S\n- L\n  - [ ] y\n'}
        move.verify(self.before, after, 'a', 'b', self.moved, ['- L'])

    def test_a_lost_changed_or_extra_line_fails(self):
        for after in ({'a': '- [ ] x\n', 'b': '## S\n- L\n'},             # lost
                      {'a': '- [ ] x\n', 'b': '## S\n- L\n  - [ ] z\n'},  # changed
                      {'a': '- [ ] x\n', 'b': '## S\n- L\n- y\n  - [ ] y\n'},
                      {'a': '- [ ] x\n  - [ ] y\n', 'b': '## S\n- L\n  - [ ] y\n'},
                      {'a': '- [ ] x\n- extra\n', 'b': '## S\n- L\n  - [ ] y\n'},  # +src
                      {'a': '- [ ] x\n', 'b': '- L\n  - [ ] y\n'}):  # the target loses one
            with self.assertRaises(ValueError, msg=after):
                move.verify(self.before, after, 'a', 'b', self.moved, ['- L'])

    def test_one_file(self):
        before = {'a': '- [ ] x\n  - [ ] y\n## S\n'}
        move.verify(before, {'a': '- [ ] x\n## S\n- L\n  - [ ] y\n'}, 'a', 'a', self.moved,
                    ['- L'])
        with self.assertRaises(ValueError):
            move.verify(before, {'a': '- [ ] x\n## S\n- L\n'}, 'a', 'a', self.moved, ['- L'])


class Repository(unittest.TestCase):
    def test_this_tree_finds_an_item(self):
        root = str(Path(__file__).resolve().parents[2])
        n, lines = move.find_lines(root, 'From the 13j E8 sweep self-review', done=True)
        self.assertEqual(n, 1, lines)


if __name__ == '__main__':
    unittest.main()
