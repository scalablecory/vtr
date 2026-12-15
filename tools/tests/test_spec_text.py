"""tools/mutate/spec_text.py: a spec's entries rewritten where they stand, the rest of its
text kept (shared by `mutate.py --rename-prefix` and tools/lint/move_entries.py).
Mutations: tools/tests/mutate_mutations.json."""
import importlib.util
import json
from pathlib import Path
import unittest

TOOLS = Path(__file__).resolve().parents[1]
_spec = importlib.util.spec_from_file_location('spec_text', TOOLS / 'mutate' / 'spec_text.py')
spec_text = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(spec_text)

TEXT = '[\n {"file": "a", "why": "é",\n  "from": "x"},\n\n {"file": "b",   "from": "y"}\n]\n'


class SpecText(unittest.TestCase):
    def test_entry_spans(self):
        spans = spec_text.entry_spans(TEXT)
        self.assertEqual([json.loads(TEXT[a:b])['file'] for a, b in spans], ['a', 'b'])
        self.assertEqual(spec_text.entry_spans('[]'), [])

    def test_only_the_changed_field_is_replaced(self):
        before = {'file': 'b', 'from': 'y'}
        got = spec_text.rewrite_spec(TEXT, [(1, before, dict(before, file='c'))], ('file',))
        self.assertEqual(got, TEXT.replace('"file": "b"', '"file": "c"'))

    def test_a_field_not_in_fields_is_left(self):
        before = {'file': 'b', 'from': 'y'}
        got = spec_text.rewrite_spec(TEXT, [(1, before, dict(before, file='c', **{
            'from': 'w'}))], ('file',))
        self.assertIn('"from": "y"', got)

    def test_escaped_text_is_kept_escaped_and_raw_text_raw(self):
        chunk = '{"file": "a", "from": "\\u00e9t\\u00e9"}'
        got = spec_text.rewrite_entry(chunk, {'file': 'a', 'from': 'été'},
                                      {'file': 'a', 'from': 'étés'}, ('from',))
        self.assertEqual(got, '{"file": "a", "from": "\\u00e9t\\u00e9s"}')
        chunk = '{"file": "a", "from": "été"}'
        got = spec_text.rewrite_entry(chunk, {'file': 'a', 'from': 'été'},
                                      {'file': 'a', 'from': 'étés'}, ('from',))
        self.assertEqual(got, '{"file": "a", "from": "étés"}')

    def test_text_written_otherwise_puts_the_entry_on_one_line(self):
        chunk = '{"file":"a", "from": "x"}'
        after = {'file': 'b', 'from': 'x', 'why': 'é'}
        self.assertEqual(spec_text.rewrite_entry(chunk, {'file': 'a', 'from': 'x'}, after,
                                                 ('file',)),
                         json.dumps(after, ensure_ascii=False))

    def test_several_changes_apply_back_to_front(self):
        a, b = {'file': 'a', 'from': 'x'}, {'file': 'b', 'from': 'y'}
        long = 'a' * 60  # entry 0 grows past entry 1's start
        got = spec_text.rewrite_spec(TEXT, [(0, a, dict(a, file=long)),
                                            (1, b, dict(b, file='bbbb'))], ('file',))
        self.assertEqual(got, TEXT.replace('"file": "a"', '"file": "%s"' % long)
                         .replace('"file": "b"', '"file": "bbbb"'))


if __name__ == '__main__':
    unittest.main()
