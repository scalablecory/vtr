"""tools/merge_ratchet.py: two shrunken ratchets merged, as values and as lines. The merge
that calls it: tools/tests/test_merge.py. Mutations: tools/tests/merge_mutations.json."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import merge_ratchet as mr  # noqa: E402


class Kept(unittest.TestCase):
    BASE = {'x': {'a': ['1', '2', '2'], 'b': ['3']}, 'y': 1}

    def merged(self, ours, theirs):
        """The value of `x`, or None for a hand's."""
        try:
            return mr.kept(self.BASE, {'x': ours, 'y': 1}, {'x': theirs, 'y': 1})['x']
        except mr.Unsettled:
            return None

    def test_what_either_side_took_out_is_gone(self):
        self.assertEqual(self.merged({'a': ['1', '2', '2']}, {'a': ['2', '2'], 'b': ['3']}),
                         {'a': ['2', '2']})
        self.assertEqual(self.merged({'a': ['2', '2'], 'b': ['3']}, {'a': ['1', '2']}),
                         {'a': ['2']})

    def test_a_list_that_the_two_emptied_goes_whole(self):
        self.assertEqual(self.merged({'a': ['1'], 'b': ['3']}, {'a': ['2', '2'], 'b': ['3']}),
                         {'b': ['3']})

    def test_what_one_side_alone_wrote_is_kept(self):
        self.assertEqual(self.merged({'b': ['3']}, {**self.BASE['x'], 'n': ['new']}),
                         {'b': ['3'], 'n': ['new']})
        self.assertEqual(self.merged(self.BASE['x'], {'a': ['other'], 'b': ['3']}),
                         {'a': ['other'], 'b': ['3']})

    def test_anything_but_a_removal_where_both_changed_is_a_hand_s(self):
        for ours, theirs in (
                ({'a': ['1', 'new'], 'b': ['3']}, {'a': ['1'], 'b': ['3']}),  # an item added
                ({'a': ['2', '1'], 'b': ['3']}, {'a': ['1'], 'b': ['3']}),  # another order
                ({'a': ['new'], 'b': ['3']}, {'b': ['3']}),  # rewritten here, gone there
                ({**self.BASE['x'], 'n': ['p']}, {**self.BASE['x'], 'n': ['q']}),
                ({'a': 'text', 'b': ['3']}, {'a': ['1'], 'b': ['3']})):
            with self.subTest(ours=ours, theirs=theirs):
                self.assertIsNone(self.merged(ours, theirs))
                self.assertIsNone(self.merged(theirs, ours))


class Lines(unittest.TestCase):
    def merged(self, base, ours, theirs):
        """settled() of git's own merge of the three texts; None when git needed no help."""
        with tempfile.TemporaryDirectory() as d:
            for name, text in (('o', ours), ('b', base), ('t', theirs)):
                Path(d, name).write_text(text)
            p = subprocess.run(['git', 'merge-file', '-p', 'o', 'b', 't'], cwd=d,
                               capture_output=True, text=True)
        self.assertGreater(p.returncode, 0, 'no conflict')
        return mr.settled(p.stdout, base, ours, theirs)

    def text(self, **entries):
        """As tools/lint/source_lint.py writes one."""
        lines = ['  %s: %s' % (json.dumps(k), json.dumps(v)) for k, v in entries.items()]
        return '{\n "one": {\n%s\n },\n "two": {\n  "z": ["9"]\n }\n}\n' % ',\n'.join(lines)

    def test_the_last_entry_of_a_block_has_no_comma(self):
        base = self.text(a=['1'], b=['2'], c=['3'])
        self.assertEqual(self.merged(base, self.text(a=['1'], b=['2']), self.text(a=['1'],
                                                                                  c=['3'])),
                         self.text(a=['1']))
        self.assertEqual(self.merged(base, self.text(a=['1'], c=['3']), self.text(b=['2'],
                                                                                  c=['3'])),
                         self.text(c=['3']))

    def test_a_conflict_that_is_not_only_whole_entries_is_a_hand_s(self):
        base = self.text(a=['1'], b=['2'])
        self.assertIsNone(self.merged(base, self.text(a=['1'], b=['new']), self.text(a=['1'])))
        self.assertIsNone(self.merged(base, 'not json\n', self.text(a=['1'])))

    def test_lines_that_do_not_make_the_merged_value_are_a_hand_s(self):
        # One entry added on each side in the same place: git's lines, but nothing removed.
        base = self.text(a=['1'])
        self.assertIsNone(self.merged(base, self.text(a=['1'], b=['2']),
                                      self.text(a=['1'], c=['3'])))


if __name__ == '__main__':
    unittest.main()
