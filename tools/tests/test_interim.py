"""tools/interim.py: the interim sentences of a plan item and the spellings that miss the
marker. Mutations: tools/tests/interim_mutations.json."""
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import interim


class Tree:
    def __init__(self, files):
        self.root = tempfile.mkdtemp()
        for rel, text in files.items():
            path = os.path.join(self.root, rel)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, 'w', encoding='utf-8') as f:
                f.write(text)
        self.files = sorted(files)

    def __del__(self):
        shutil.rmtree(self.root, ignore_errors=True)

    def scan(self):
        return interim.scan(interim.MARKER, self.files, self.root)

    def variants(self):
        return interim.variants(self.files, self.root)


class Marker(unittest.TestCase):
    def test_a_wrapped_sentence_is_found_at_the_marker_line(self):
        t = Tree({'a.md': 'First. The rule holds\nuntil 13j\'s E6 lands, then\nit goes. Next.\n'})
        self.assertEqual(t.scan(), [('a.md', 2, 'E6',
                                     "The rule holds until 13j's E6 lands, then it goes.")])

    def test_a_marker_split_over_two_lines(self):
        t = Tree({'a.md': "Values until\n13j's E8.\n"})
        self.assertEqual([(f[1], f[2]) for f in t.scan()], [(1, 'E8')])

    def test_comment_prefixes_are_removed(self):
        t = Tree({'a.hpp': "// The flag stays\n// until 13j's E6.\nint x;\n",
                  'CMakeLists.txt': "# Off until\n# 13j's E6b: why.\n"})
        found = {f[0]: f for f in t.scan()}
        self.assertEqual(found['a.hpp'][3], "The flag stays until 13j's E6.")
        self.assertEqual(found['CMakeLists.txt'][2], 'E6b')

    def test_a_blank_line_ends_the_paragraph(self):
        t = Tree({'a.md': 'Unrelated text\n\nuntil 13j\'s E6 alone\n'})
        self.assertEqual(t.scan()[0][1:], (3, 'E6', "until 13j's E6 alone"))

    def test_a_table_cell_is_its_own_sentence(self):
        t = Tree({'a.md': "| Errors | values until 13j's E6 | other |\n"})
        self.assertEqual(t.scan()[0][3], "values until 13j's E6")

    def test_skipped_paths(self):
        t = Tree({'plan/phase-13j-exceptions.md': "until 13j's E6\n",
                  'plan/history.md': "until 13j's E6\n",
                  'research/x.md': "until 13j's E6\n",
                  'design/decisions/0096-exceptions-and-rtti.md': "until 13j's E6\n",
                  'plan/rules.md': "until 13j's E6\n"})
        self.assertEqual([f[0] for f in t.scan()], ['plan/rules.md'])

    def test_the_item_filter(self):
        t = Tree({'a.md': "One until 13j's E6. Two until 13j's E8.\n"})
        with self.subTest('all'):
            self.assertEqual([f[2] for f in t.scan()], ['E6', 'E8'])
        self.assertEqual([f[2] for f in t.scan() if f[2] == 'E8'], ['E8'])


class Variants(unittest.TestCase):
    def test_other_spellings_are_found(self):
        t = Tree({'a.md': "Until phase 13j's E6 lands. Then.\n\nonce 13j's E6 lands\n\n"
                          "enforced until E6; then\n\nbefore E9 converts it\n"})
        self.assertEqual([(f[1], f[2]) for f in t.variants()],
                         [(1, 'E6'), (3, 'E6'), (5, 'E6'), (7, 'E9')])

    def test_the_marker_is_not_a_variant(self):
        t = Tree({'a.md': "Until 13j's E6 lands; until 13j's E8.\n"})
        self.assertEqual(t.variants(), [])

    def test_other_items_are_not_variants(self):
        t = Tree({'a.md': 'until the E6 register is read; once Ethernet; before E-mail\n'})
        self.assertEqual(t.variants(), [])


if __name__ == '__main__':
    unittest.main()
