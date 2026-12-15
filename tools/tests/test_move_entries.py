"""tools/lint/move_entries.py: after a body moves from a header to its detail file, the
ratchet items, size entries and mutation entries that name it move too, and nothing
else changes. Each test builds a small tree in a temporary directory."""
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

TOOL = Path(__file__).resolve().parents[1] / 'lint' / 'move_entries.py'
spec = importlib.util.spec_from_file_location('move_entries', TOOL)
me = importlib.util.module_from_spec(spec)
spec.loader.exec_module(me)

OLD = 'libraries/net/x/include/vtr/x/x.hpp'
NEW = 'libraries/net/x/include/vtr/x/detail/x_impl.hpp'
BODY = '\n'.join('  total += %d;' % k for k in range(160))
# What stays in the header has twins in the detail file (an overload `kept`, a long
# `big`): an entry the old file still yields stays, even though the new one yields it too.
OLD_AFTER = ('// x.\n#pragma once\nnamespace vtr::x {\nint work(int n);\nint kept(int n) {\n'
             '  int l = n;\n  return n + 7;\n}\nint big(int n) {\n  int total = n;\n%s\n'
             '  return total;\n}\n}\n' % BODY)
NEW_AFTER = ('// x bodies.\n#pragma once\nnamespace vtr::x {\nint work(int n) {\n'
             '  int l = n;\n  int total = l;\n%s\n  return total * 3;\n}\n'
             'int kept(long n) {\n  long l = n;\n  return n + 7;\n}\n'
             'int big(long n) {\n  long total = n;\n%s\n  return total;\n}\n}\n' % (BODY, BODY))
SPEC = '''[
  {"file": "%(old)s", "why": "moved as is",
   "from": "  return total * 3;", "to": "  return total;",
   "cmd": "true"},
  {"file": "%(old)s", "why": "left its class body",
   "from": "    int l = n;\\n    int total = l;", "to": "    int l = n;\\n    int total = 0;",
   "cmd": "true"},
  {"file": "%(old)s", "why": "still in the header", "from": "  return n + 7;", "to": "  return n;", "cmd": "true"},
  {"file": "libraries/net/y/y.cpp", "why": "another file", "from": "  return total * 3;", "to": "x", "cmd": "true"}
]
''' % {'old': OLD}


class MoveEntries(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        for path, text in ((OLD, OLD_AFTER), (NEW, NEW_AFTER),
                           ('libraries/net/x/tests/mutations.json', SPEC)):
            (self.root / path).parent.mkdir(parents=True, exist_ok=True)
            (self.root / path).write_text(text)
        (self.root / 'tools/lint').mkdir(parents=True)
        (self.root / 'tools/size').mkdir(parents=True)
        self.ratchet = {'short-name': {OLD: ['name `l` in `work`', 'name `l` in `kept`',
                                             'name `l` in `other`'],
                                       'libraries/net/y/y.cpp': ['name `l` in `work`']}}
        (self.root / 'tools/lint/ratchet.json').write_text(json.dumps(self.ratchet))
        self.sizes = {'files': {}, 'functions': {OLD + ':work': 170, OLD + ':gone': 160,
                                                 OLD + ':big': 170,
                                                 'libraries/net/y/y.cpp:work': 170}}
        (self.root / 'tools/size/exceptions.json').write_text(json.dumps(self.sizes))

    def tearDown(self):
        self.tmp.cleanup()

    def run_tool(self, *extra):
        with patch.object(me.subprocess, 'run') as run, \
                contextlib.redirect_stdout(io.StringIO()) as out:
            run.return_value.returncode = 0
            code = me.main(['--from', OLD, '--to', NEW] + list(extra), root=str(self.root),
                           specs=['libraries/net/x/tests/mutations.json'])
        self.calls = run.call_args_list
        return code, out.getvalue()

    def load(self, path):
        return json.loads((self.root / path).read_text())

    def test_ratchet_items_found_in_the_new_file_move(self):
        code, out = self.run_tool()
        self.assertEqual(code, 0, out)
        got = self.load('tools/lint/ratchet.json')['short-name']
        self.assertEqual(got[NEW], ['name `l` in `work`'])
        self.assertEqual(got[OLD], ['name `l` in `kept`', 'name `l` in `other`'])
        self.assertEqual(got['libraries/net/y/y.cpp'], ['name `l` in `work`'])
        self.assertIn('ratchet short-name: "name `l` in `work`" to ' + NEW, out)

    def test_size_entries_found_in_the_new_file_are_renamed(self):
        self.run_tool()
        got = self.load('tools/size/exceptions.json')['functions']
        self.assertEqual(got, {NEW + ':work': 165, OLD + ':gone': 160, OLD + ':big': 170,
                               'libraries/net/y/y.cpp:work': 170})

    def test_spec_entries_move_and_dedent_and_keep_the_layout(self):
        self.run_tool()
        text = (self.root / 'libraries/net/x/tests/mutations.json').read_text()
        got = json.loads(text)
        self.assertEqual([e['file'] for e in got], [NEW, NEW, OLD, 'libraries/net/y/y.cpp'])
        self.assertEqual(got[1]['from'], '  int l = n;\n  int total = l;')
        self.assertEqual(got[1]['to'], '  int l = n;\n  int total = 0;')
        self.assertEqual(got[0]['from'], '  return total * 3;')
        # The layout is kept: the first entry still spans three lines.
        self.assertEqual(len(text.splitlines()), len(SPEC.splitlines()))
        self.assertEqual(self.calls[-1].args[0][1:], [
            str(Path(me.ROOT) / 'tools/mutate.py'), '--check-spec',
            'libraries/net/x/tests/mutations.json'])

    def test_dry_run_writes_nothing(self):
        before = {p: (self.root / p).read_text() for p in (
            'tools/lint/ratchet.json', 'tools/size/exceptions.json',
            'libraries/net/x/tests/mutations.json')}
        code, out = self.run_tool('--dry-run')
        self.assertEqual(code, 0)
        self.assertIn('spec libraries/net/x/tests/mutations.json: "left its class body" '
                      'moved, dedented by 2', out)
        for p, text in before.items():
            self.assertEqual((self.root / p).read_text(), text, p)

    def test_a_failing_check_spec_fails_the_tool(self):
        with patch.object(me.subprocess, 'run') as run, \
                contextlib.redirect_stdout(io.StringIO()):
            run.return_value.returncode = 1
            code = me.main(['--from', OLD, '--to', NEW], root=str(self.root),
                           specs=['libraries/net/x/tests/mutations.json'])
        self.assertEqual(code, 1)

    def test_nothing_to_move(self):
        (self.root / NEW).write_text('// empty.\n#pragma once\n')
        (self.root / 'tools/size/exceptions.json').write_text(json.dumps(
            {'files': {}, 'functions': {}}))
        (self.root / 'tools/lint/ratchet.json').write_text('{}')
        (self.root / 'libraries/net/x/tests/mutations.json').write_text('[]\n')
        code, out = self.run_tool()
        self.assertEqual(code, 0)
        self.assertIn('nothing names code that moved', out)

    def test_several_destinations_each_take_what_they_yield(self):
        other = 'libraries/net/x/src/other.cpp'
        (self.root / other).parent.mkdir(parents=True)
        (self.root / other).write_text(
            '// other.\nint other(int n) {\n  int l = n;\n  return l;\n}\nint gone(int n) {\n'
            '  int total = n;\n%s\n  return total - 1;\n}\n' % BODY)
        spec = 'libraries/net/x/tests/mutations.json'
        with open(self.root / spec) as f:
            entries = json.load(f)
        entries.append({'file': OLD, 'why': 'to the second', 'from': '  return total - 1;',
                        'to': '  return total;', 'cmd': 'true'})
        (self.root / spec).write_text(json.dumps(entries))
        with patch.object(me.subprocess, 'run') as run, \
                contextlib.redirect_stdout(io.StringIO()) as out:
            run.return_value.returncode = 0
            code = me.main(['--from', OLD, '--to', NEW, other], root=str(self.root),
                           specs=[spec])
        self.assertEqual(code, 0, out.getvalue())
        ratchet = self.load('tools/lint/ratchet.json')['short-name']
        self.assertEqual(ratchet[NEW], ['name `l` in `work`'])
        self.assertEqual(ratchet[other], ['name `l` in `other`'])
        self.assertEqual(ratchet[OLD], ['name `l` in `kept`'])
        sizes = self.load('tools/size/exceptions.json')['functions']
        self.assertIn(NEW + ':work', sizes)
        self.assertIn(other + ':gone', sizes)
        got = self.load(spec)
        self.assertEqual([e['file'] for e in got], [NEW, NEW, OLD, 'libraries/net/y/y.cpp',
                                                    other])
        self.assertIn('"to the second" moved to ' + other, out.getvalue())

    def test_dedent_by(self):
        self.assertEqual(me.dedent_by('    a\n\n    b', 2), '  a\n\n  b')
        self.assertIsNone(me.dedent_by('    a\n b', 2))

    def test_an_entry_rewritten_on_one_line_when_its_text_is_not_json_dumps(self):
        chunk = '{"file": "a", "from": "\\u0041"}'
        self.assertEqual(me.spec_text.rewrite_entry(chunk, {'file': 'a', 'from': 'A'},
                                                    {'file': 'b', 'from': 'B'}, me.FIELDS),
                         json.dumps({'file': 'b', 'from': 'B'}))

    def test_rewrite_spec_keeps_the_layout_of_what_did_not_change(self):
        text = '[\n {"file": "a", "from": "x",\n  "to": "y"},\n {"file": "c", "from": "z"}\n]\n'
        entries = [{'file': 'b', 'from': 'x', 'to': 'y'}, {'file': 'c', 'from': 'z'}]
        self.assertEqual(me.rewrite_spec(text, entries, {0: {'file': 'a', 'from': 'x',
                                                             'to': 'y'}}),
                         text.replace('"file": "a"', '"file": "b"'))


if __name__ == '__main__':
    unittest.main()
