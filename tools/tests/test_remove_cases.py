"""tools/lint/remove_cases.py: a named case goes whole, whatever its strings hold, with its
comment and the mutation entries that no other case kills; anything else stays as it is."""
import contextlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'lint'))
import remove_cases  # noqa: E402

TEST, OTHER, SPEC = 'x/tests/x_test.cpp', 'x/tests/y_test.cpp', 'x/tests/mutations.json'
KEPT = '''// The file's comment.
#include <x.hpp>

// What both use.
int helper() { return 1; }

TEST_CASE("x: stays {") {
  CHECK_EQ(helper(), 1);
}
'''
GOING = '''
// Goes too: it speaks of the case below }.
// So does this line.
TEST_CASE("x: a name of \\"two\\" "
          "parts goes") {
  const char* brace = "}";
  const char* raw = R"(
TEST_CASE("x: in a string") {
}}})";
  CHECK(brace != raw && '}' != '{'); // }
}
'''
LAST = '''
TEST_CASE("x: the last") {}
'''
NAME = 'x: a name of \\"two\\" parts goes'
ENTRIES = [
    {'file': 'x/x.hpp', 'from': 'a', 'to': 'b', 'test': 'x_test', 'filter': 'parts goes',
     'why': 'only the case that goes'},
    {'file': 'x/x.hpp', 'from': 'a', 'to': 'c', 'test': 'x_test', 'filter': 'x: ',
     'why': 'other cases too'},
    {'file': 'x/x.hpp', 'from': 'a', 'to': 'd', 'test': 'y_test', 'filter': 'parts goes',
     'why': 'the case of another test'},
    {'file': 'x/x.hpp', 'from': 'a', 'to': 'e', 'test': 'x_test', 'why': 'without a filter'},
    {'file': 'x/x.hpp', 'from': 'a', 'to': 'f', 'cmd': 'run "' + NAME + '"', 'why': 'a command'},
]



class RemoveCases(unittest.TestCase):
    def setUp(self):
        kept = tempfile.TemporaryDirectory()
        self.addCleanup(kept.cleanup)
        self.root = Path(kept.name)
        (self.root / 'x/tests').mkdir(parents=True)
        self.write(TEST, KEPT + GOING + LAST)
        self.write(OTHER, 'TEST_CASE("y: parts goes") {}\n')
        self.write(SPEC, '[\n' + ',\n'.join(' ' + json.dumps(e) for e in ENTRIES) + '\n]\n')
        self.git('init', '-q')
        self.git('add', '-A')
        self.git('-c', 'user.name=t', '-c', 'user.email=t@example.com', 'commit', '-qm', 'x')

    def git(self, *args):
        subprocess.run(['git', *args], cwd=self.root, check=True)

    def write(self, path, text):
        (self.root / path).write_text(text, encoding='utf-8')

    def text(self, path):
        return (self.root / path).read_text(encoding='utf-8')

    def run_it(self, *args):
        out = io.StringIO()

        def tests(_preset):  # with absolute paths, as the CMake files' reader gives them
            return {'x_test': [str(self.root / TEST)], 'y_test': [str(self.root / OTHER)]}

        with contextlib.redirect_stdout(out):
            status = remove_cases.main([TEST, *args], root=str(self.root), tests=tests)
        return status, out.getvalue()

    def refused(self, *args):
        before = self.text(TEST), self.text(SPEC)
        status, out = self.run_it(*args)
        self.assertEqual(status, 2)
        self.assertIn('nothing was written', out)
        self.assertEqual((self.text(TEST), self.text(SPEC)), before)
        return out

    def test_a_case_goes_whole_with_its_comment_and_its_entry(self):
        status, out = self.run_it(NAME)
        self.assertEqual(status, 0)
        self.assertEqual(self.text(TEST), KEPT + LAST)
        self.assertEqual(json.loads(self.text(SPEC)), ENTRIES[1:])
        self.assertIn('#0 goes: only the case that goes', out)
        self.assertIn('#1 stays: other cases too', out)
        self.assertIn('#4 stays: a command', out)
        self.assertNotIn('another test', out)
        self.assertNotIn('without a filter', out)

    def test_one_between_others_leaves_one_empty_line(self):
        self.assertEqual(self.run_it('x: stays {')[0], 0)
        self.assertEqual(self.text(TEST), KEPT[:KEPT.index('\nTEST_CASE')] + GOING + LAST)

    def test_several_go_and_an_entry_that_named_them_all_with_them(self):
        status, _ = self.run_it('x: the last', NAME, 'x: stays {')
        self.assertEqual(status, 0)
        self.assertEqual(self.text(TEST), KEPT[:KEPT.index('\nTEST_CASE')])
        self.assertEqual(json.loads(self.text(SPEC)), ENTRIES[2:])

    def test_two_files_in_one_call(self):
        status, _ = self.run_it(NAME, OTHER, 'y: parts goes')
        self.assertEqual(status, 0)
        self.assertEqual(self.text(TEST), KEPT + LAST)
        self.assertEqual(self.text(OTHER), '\n')
        self.assertEqual(json.loads(self.text(SPEC)), [ENTRIES[1], *ENTRIES[3:]])

    def test_a_name_that_is_not_there_or_twice_is_refused(self):
        self.assertIn('no case', self.refused('x: the last', 'x: a name'))
        self.assertIn('no case', self.refused('x: in a string'))
        self.write(TEST, KEPT + LAST + LAST)
        self.git('add', '-A')
        self.assertIn('2 case', self.refused('x: the last'))

    def test_files_with_changes_are_refused(self):
        self.write(SPEC, self.text(SPEC) + '\n')
        self.assertIn(SPEC, self.refused(NAME))
        self.run_it('x: the last')  # which changes no entry
        self.assertNotIn('x: the last', self.text(TEST))
        self.assertIn(TEST, self.refused(NAME))

    def test_a_dry_run_writes_nothing(self):
        before = self.text(TEST), self.text(SPEC)
        status, out = self.run_it(NAME, '--dry-run')
        self.assertEqual(status, 0)
        self.assertIn('would change', out)
        self.assertEqual((self.text(TEST), self.text(SPEC)), before)


if __name__ == '__main__':
    unittest.main()
