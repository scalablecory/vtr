"""tools/plan.py section, close, census and start (tools/plan/reorganize.py), each on a git
tree of the test's own. Mutations: tools/tests/plan_reorganize_mutations.json."""
import contextlib
import io
import os
from pathlib import Path
import subprocess
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from plan import cli, reorganize  # noqa: E402
from test_docs_check import tree  # noqa: E402

PLAN = '''# Plan

| Phase | Deliverable | Needs | Status |
|---|---|---|---|
| [2](plan/phase-02-net.md) | Net | Host | Started |
| [3](plan/phase-03-late.md) | Late | Host | Not started |

| Milestone | Reached when | Phase |
|---|---|---|
| M6: The loop | it runs | 2 |
| M7: Later | it is late | 3 |
'''

NET = '''# Phase 2

The goal of the net.

## Routing

- [ ] The table, see [late](phase-03-late.md#items) and
      [the plan](../PLAN.md).
  - [ ] Its gap.

### Deeper

- [ ] Deep item.

## Closed

- [x] Old work.
'''

LATE = '''# Phase 3

What holds for all.

## Items

- [ ] Late work.

## The owner's part

- [ ] A wish.
'''

CLAIMS = '''# Claims

- **Net worker (phase 2)** has the table.
- **Other** has phase 22.
'''


def git(root, *args):
    subprocess.run(['git', '-C', root, '-c', 'user.name=t', '-c', 'user.email=t@example.com',
                    *args], check=True, capture_output=True)


def run(root, *argv):
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        code = cli.main('What is left.\n\nMore.', list(argv), root)
    return code, out.getvalue()


class Reorganize(unittest.TestCase):
    def setUp(self):
        d = tree({'PLAN.md': PLAN, 'plan/phase-02-net.md': NET, 'plan/phase-03-late.md': LATE,
                  'plan/tools.md': '# Tools\n\n- [ ] Tool item.\n', 'plan/claims.md': CLAIMS,
                  'plan/reviews/README.md': '# Reviews\n',
                  'plan/done/old.md': 'plan/phase-02-net.md, [2](../phase-02-net.md).\n',
                  'lib/a.hpp': '// plan/phase-02-net.md says why\n',
                  'lib/README.md': '[x](../plan/phase-02-net.md#routing) [y](a.hpp)\n'})
        self.addCleanup(d.cleanup)
        self.root = d.name
        git(self.root, 'init', '-q')
        self.commit()

    def commit(self):
        git(self.root, 'add', '-A')
        git(self.root, 'commit', '-qm', 'x')

    def read(self, rel):
        return Path(self.root, rel).read_text()

    def write(self, rel, text):
        os.makedirs(os.path.dirname(os.path.join(self.root, rel)), exist_ok=True)
        Path(self.root, rel).write_text(text)

    def test_section_moves_its_own_text_alone(self):
        code, _ = run(self.root, 'section', '2', 'Routing', '--to', '3')
        self.assertEqual((code, self.read('plan/phase-02-net.md')), (0, NET))  # a dry run
        code, _ = run(self.root, 'section', '2', 'Routing', '--to', '3', '--write')
        self.assertEqual(code, 0)
        src, dest = self.read('plan/phase-02-net.md'), self.read('plan/phase-03-late.md')
        self.assertNotIn('Its gap', src)
        self.assertIn('### Deeper\n\n- [ ] Deep item.', src)
        self.assertIn('- [ ] Late work.\n\n### Routing (from phase 2)\n\n- [ ] The table', dest)
        self.assertIn("  - [ ] Its gap.\n\n## The owner's part", dest)

    def test_section_refuses(self):
        for argv, text in [(('2', 'Nowhere', '--to', '3'), '0 headings hold "Nowhere"'),
                           (('2', 'Routing', '--to', '2'), 'the source and the target'),
                           (('3', 'Items', '--to', '2'), 'no heading `## Items`')]:
            code, out = run(self.root, 'section', *argv, '--write')
            self.assertEqual(code, 1)
            self.assertIn(text, out)

    def test_close_refuses_open_items_and_a_taken_place(self):
        code, out = run(self.root, 'close', '2', '--write')
        self.assertEqual(code, 1)
        self.assertIn('has 3 open items', out)
        self.write('plan/phase-02-net.md', NET.replace('[ ]', '[x]'))
        self.write('plan/done/phase-02-net.md', 'taken\n')
        code, out = run(self.root, 'close', '2', '--write')
        self.assertEqual((code, self.read('plan/done/phase-02-net.md')), (1, 'taken\n'))

    def test_close_mends_links_and_leaves_records_their_words(self):
        self.write('plan/phase-02-net.md', NET.replace('[ ]', '[x]'))
        self.commit()
        code, _ = run(self.root, 'close', '2')
        self.assertTrue(code == 0 and Path(self.root, 'plan/phase-02-net.md').exists())
        code, _ = run(self.root, 'close', '2', '--write')
        self.assertEqual(code, 0)
        self.assertFalse(Path(self.root, 'plan/phase-02-net.md').exists())
        new = self.read('plan/done/phase-02-net.md')
        self.assertIn('[late](../phase-03-late.md#items)', new)
        self.assertIn('[the plan](../../PLAN.md)', new)
        self.assertEqual(self.read('lib/README.md'),
                         '[x](../plan/done/phase-02-net.md#routing) [y](a.hpp)\n')
        self.assertEqual(self.read('lib/a.hpp'), '// plan/done/phase-02-net.md says why\n')
        self.assertEqual(self.read('plan/done/old.md'),
                         'plan/phase-02-net.md, [2](phase-02-net.md).\n')
        self.assertIn('[2](plan/done/phase-02-net.md)', self.read('PLAN.md'))

    def test_census_counts_moves_ticks_and_losses(self):
        code, out = run(self.root, 'census', 'HEAD')
        self.assertEqual(code, 0)
        self.assertIn('6 open at HEAD: 6 open now, 0 done since, 0 dropped with a reason, 0 lost',
                      out)
        run(self.root, 'section', '2', 'Deeper', '--to', '3', '--write')
        self.write('plan/tools.md', '# Tools\n\n- [x] Tool item.\n')
        code, out = run(self.root, 'census', 'HEAD')
        self.assertEqual(code, 0)
        self.assertIn('2: 2 2, 3 1', out)
        self.assertIn('5 open now, 1 done since', out)
        self.write('plan/tools.md', '# Tools\n')
        code, out = run(self.root, 'census', 'HEAD')
        self.assertEqual(code, 1)
        self.assertIn('LOST plan/tools.md: Tool item.', out)

    def test_census_takes_a_drop_with_a_reason_once(self):
        self.write('plan/tools.md', '# Tools\n')
        self.write('plan/done/dropped.md', '# Dropped\n\n- tools: "Tool item": doubled.\n')
        code, out = run(self.root, 'census', 'HEAD')
        self.assertEqual(code, 0)
        self.assertIn('1 dropped with a reason, 0 lost', out)
        self.write('plan/done/dropped.md', '- tools: "Tool item": a.\n- tools: "Other": b.\n')
        code, out = run(self.root, 'census', 'HEAD')
        self.assertEqual(code, 1)
        self.assertIn('a drop that names no open item of HEAD: tools: Other', out)
        self.write('plan/done/dropped.md', '- tools: "Tool item"\n')
        code, out = run(self.root, 'census', 'HEAD')
        self.assertEqual(code, 1)
        self.assertIn('want `- 12h:', out)

    def test_census_says_what_became_shorter_and_counts_twins(self):
        self.write('plan/tools.md', '- [ ] Twin.\n\n  Detail here.\n- [ ] Twin.\n')
        self.commit()
        self.write('plan/tools.md', '- [ ] Twin.\n- [ ] Twin.\n')
        code, out = run(self.root, 'census', 'HEAD')
        self.assertEqual(code, 0)
        self.assertIn('shorter by 14: plan/tools.md -> plan/tools.md: Twin.', out)
        self.write('plan/tools.md', '- [ ] Twin.\n')
        self.assertEqual(run(self.root, 'census', 'HEAD')[0], 1)

    def test_census_of_no_commit(self):
        code, out = run(self.root, 'census', 'nowhere')
        self.assertEqual(code, 1)
        self.assertIn('no commit nowhere', out)

    def test_start_is_one_page(self):
        code, out = run(self.root, 'start', 'Late work')
        self.assertEqual(code, 0)
        self.assertIn('M7: Later it is late', out)
        self.assertIn('What holds for all.', out)
        self.assertNotIn('A wish', out)
        self.assertTrue(out.endswith('## Claims that name phase 3\n\nnone\n'))
        code, out = run(self.root, 'start', 'Its gap')
        self.assertIn('Under: The table', out)
        self.assertIn('Net worker', out)
        self.assertNotIn('phase 22', out)
        self.assertNotIn('Deep item', out)
        self.assertEqual(run(self.root, 'start', 'zzz')[0], 1)

    def test_relink_leaves_other_links(self):
        text = '[a](https://x.example/phase-02-net.md) [b](#here) [c](z.md)'
        self.assertEqual(reorganize.relink(text, 'plan/a.md', 'plan/a.md',
                                           {'plan/phase-02-net.md': 'plan/done/n.md'}), text)


if __name__ == '__main__':
    unittest.main()
