"""tools/decisions.py: citations, Governs lines and item numbering (review AW-41, C14)."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import decisions


RECORD = """# 0007: A record

- Status: accepted
- Date: 2026-12-13
- Phase: 1

## Context
- **Not numbered**: outside the Decision section.

## Decision
**Group.**
- **First rule**: text
  continued.
- plain rule
  - nested, not numbered

**Lone paragraph.** It stands alone.

```
- not an item: fenced
```

## Consequences
- not numbered either
"""


class Citations(unittest.TestCase):
    def test_forms(self):
        text = ('see decision 0022, decisions 0053 and 0054, Decisions 0005, 0006 and 0007, '
                '[decision 0011](x.md) and decision [0012](../0012-a.md), '
                'design/decisions/0040-allocators.md, 0045 item 3')
        self.assertEqual(decisions.cited_numbers(text),
                         {'0022', '0053', '0054', '0005', '0006', '0007', '0011', '0012',
                          '0040', '0045'})

    def test_no_bare_numbers(self):
        self.assertEqual(decisions.cited_numbers('port 0022, year 2026, phase 0040'), set())


class Units(unittest.TestCase):
    def test_component_file_and_directory(self):
        dirs = {'libraries/net/tcp', 'tools/fuzz', 'cmake', 'tools'}  # top level: not units
        files = ['libraries/net/tcp/src/tcp.cpp', 'libraries/net/tcp/README.md',
                 'tools/fuzz/run.py', 'cmake/vtr.cmake', 'tools/check.py',
                 'cmake/toolchains/a.cmake', 'cmake/toolchains/b.cmake',
                 'cmake/toolchains/c.cmake']
        self.assertEqual(decisions.units(files, dirs),
                         {'libraries/net/tcp/', 'tools/fuzz/', 'cmake/vtr.cmake',
                          'tools/check.py', 'cmake/toolchains/'})

    def test_collapse_past_the_limit(self):
        with tempfile.TemporaryDirectory() as root:
            cited = {'libraries/x%02d/' % i for i in range(12)}  # 13 paths with hal/y/
            cited.add('hal/y/')
            self.assertEqual(decisions.wanted(None, cited, root), ['hal/', 'libraries/'])

    def test_written_paths_stay_and_cover(self):
        with tempfile.TemporaryDirectory() as root:
            os.makedirs(os.path.join(root, 'libraries/net'))
            got = decisions.wanted(['libraries/net/', 'gone/'], {'libraries/net/tcp/'}, root)
            self.assertEqual(got, ['libraries/net/'])  # covered; the dead path goes


class GovernsLine(unittest.TestCase):
    def test_inserted_after_header_and_replaced(self):
        line = decisions.governs_line(['a/', 'b.py'])
        self.assertEqual(line, '- Governs: `a/`, `b.py`')
        once = decisions.set_governs(RECORD, line)
        self.assertIn('- Phase: 1\n- Governs: `a/`, `b.py`\n\n## Context', once)
        twice = decisions.set_governs(once, decisions.governs_line(['c/']))
        self.assertEqual(decisions.parse_governs(twice), ['c/'])
        self.assertEqual(twice.count('Governs'), 1)

    def test_wrapped_line_round_trips(self):
        entries = ['libraries/net/component-%d/' % i for i in range(6)]
        line = decisions.governs_line(entries)
        self.assertTrue(all(len(ln) <= decisions.WIDTH for ln in line.split('\n')))
        text = decisions.set_governs(RECORD, line)
        self.assertEqual(decisions.parse_governs(text), entries)
        self.assertEqual(decisions.set_governs(text, line), text)

    def test_none_cited(self):
        self.assertEqual(decisions.parse_governs(
            decisions.set_governs(RECORD, decisions.governs_line([]))), [])


class Numbering(unittest.TestCase):
    def test_numbers_decision_items_only(self):
        text, done = decisions.number(RECORD)
        self.assertEqual(done, 3)
        self.assertIn('**Group.**\n- **1. First rule**: text\n  continued.\n'
                      '- **2.** plain rule\n  - nested, not numbered', text)
        self.assertIn('**3. Lone paragraph.** It stands alone.', text)
        self.assertIn('- **Not numbered**: outside', text)
        self.assertIn('```\n- not an item: fenced\n```', text)
        self.assertIn('- not numbered either', text)
        self.assertEqual([k for k, _ in decisions.items(text)], [1, 2, 3])

    def test_numbers_are_stable(self):
        text, _ = decisions.number(RECORD)
        again, done = decisions.number(text)
        self.assertEqual((again, done), (text, 0))
        grown = text.replace('```\n\n## Cons', '```\n\n- **New rule**: added later\n\n## Cons')
        grown, done = decisions.number(grown)
        self.assertEqual(done, 1)
        self.assertIn('- **4. New rule**', grown)
        self.assertIn('- **1. First rule**', grown)

    def test_an_ordered_list_is_already_numbered(self):
        text = '# 0009: X\n\n## Decision\n1. **First**: a\n   more\n2. second\n'
        self.assertEqual(decisions.number(text), (text, 0))
        self.assertEqual([k for k, _ in decisions.items(text)], [1, 2])


class CheckCommand(unittest.TestCase):
    """End to end on a scratch repository: the problems `check` must report."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = self.tmp.name
        os.makedirs(os.path.join(self.root, 'design/decisions'))
        os.makedirs(os.path.join(self.root, 'libraries/a/src'))
        os.makedirs(os.path.join(self.root, 'plan'))
        self.write('libraries/a/CMakeLists.txt', '')
        self.write('libraries/a/src/a.cpp', '// decision 0007 item 1; decision 0007 item 9\n')
        self.write('libraries/README.md', '| a | see decision 0007 |\n')  # an index
        self.write('plan/phase-1.md', 'decision 0007\n')  # not governed
        self.write('design/decisions/0007-a-record.md', decisions.number(RECORD)[0])
        subprocess.run(['git', 'init', '-q'], cwd=self.root, check=True)
        subprocess.run(['git', 'add', '-A'], cwd=self.root, check=True)

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, rel, text):
        with open(os.path.join(self.root, rel), 'w', encoding='utf-8') as f:
            f.write(text)

    def run_tool(self, *args):
        return subprocess.run([sys.executable, decisions.__file__, *args], cwd=self.root,
                              capture_output=True, text=True,
                              env=dict(os.environ, VTR_DECISIONS_ROOT=self.root))

    def test_reports_missing_line_then_bad_item(self):
        p = self.run_tool('check')
        self.assertEqual(p.returncode, 1)
        self.assertIn('0007: no Governs line', p.stdout)
        self.assertIn('cites 0007 item 9, which the record does not number', p.stdout)
        self.assertNotIn('item 1,', p.stdout)
        other = decisions.number(RECORD)[0]
        self.write('design/decisions/0008-another.md', other)
        w = self.run_tool('governs', '--write', '0007', '0009')
        self.assertEqual((w.returncode, w.stdout), (1, 'governs: no record 0009\n'))
        w = self.run_tool('governs', '--write', '0007')
        self.assertIn('1 records, 1 rewritten: 0007', w.stdout)
        path = Path(self.root, 'design/decisions/0008-another.md')
        self.assertEqual(path.read_text(), other)
        path.unlink()
        record = Path(self.root, 'design/decisions/0007-a-record.md').read_text()
        self.assertEqual(decisions.parse_governs(record), ['libraries/a/'])
        p = self.run_tool('check')
        self.assertNotIn('Governs line', p.stdout)
        self.assertIn('1 problem(s)', p.stdout)

    def test_reports_uncovered_and_dead_paths(self):
        self.write('design/decisions/0007-a-record.md', decisions.set_governs(
            decisions.number(RECORD)[0], decisions.governs_line(['gone/'])))
        self.write('libraries/a/src/a.cpp', '// decision 0007\n')
        p = self.run_tool('check')
        self.assertIn('0007: Governs names gone/, which does not exist', p.stdout)
        self.assertIn('0007: cited in libraries/a/, not in its Governs line', p.stdout)


if __name__ == '__main__':
    unittest.main()
