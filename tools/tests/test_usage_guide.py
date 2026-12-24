"""tools/usage/usage_guide.py: a guide's shape, its code blocks against the examples, the
examples against the tests, and the grade. Mutations: tools/tests/usage_mutations.json."""
from pathlib import Path
import sys
import tempfile
import types
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'usage'))
import usage_guide as ug  # noqa: E402

FIRST = '// Counts.\nint main() {\n  count();\n}\n'
TASK = ('#include <x>\n\nint main() {\n  // guide: limit\n  options o;\n\n'
        '  if (o)\n    count(o);\n  // guide: end\n}\n')
GUIDE = '''# x: counts things

You have things and want a number.

## A first program

It counts.

<!-- example: examples/first.cpp -->
```cpp
// Counts.
int main() {
  count();
}
```

<!-- output: examples/first.out -->
```text
3 things
```

## Set a limit

<!-- example: examples/task.cpp#limit -->
```cpp
options o;

if (o)
  count(o);
```

## When it goes wrong

It cannot.

## Testing your program

As any function.

## Where it stands

Grade: **informed demo**.

- `count(o);` breaks 1: an option must be made first. Wanted:
  `count(limit)`.
- `options o;` breaks 3: and named.
'''


class Tree(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.d = Path(d.name).resolve()
        self.write('examples/first.cpp', FIRST)
        self.write('examples/first.out', '3 things\n')
        self.write('examples/task.cpp', TASK)
        self.write('examples/task.out', '2 things\n')

    def write(self, rel, text):
        f = self.d / rel
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_text(text)

    def compared(self, *names):
        """tested_examples' list for the examples named."""
        return [{'test': n + '_runs', 'expected': str(self.d / ('examples/%s.out' % n)),
                 'files': [str(self.d / 'examples' / (n + '.cpp'))]} for n in names]


class Shape(Tree):
    def problems(self, old='', new=''):
        self.assertIn(old, GUIDE)
        return ug.shape_problems('x', GUIDE.replace(old, new, 1) if old else GUIDE)

    def one(self, words, old, new=''):
        got = self.problems(old, new)
        self.assertEqual(len(got), 1, got)
        self.assertIn(words, got[0])

    def test_the_template_passes(self):
        self.assertEqual(self.problems(), [])

    def test_the_title_names_the_component_and_what_it_is_for(self):
        self.one('first line', '# x: counts things', '# x')
        self.one('first line', '# x: counts things', '# y: counts things')
        self.one('first line', '# x: counts things', 'Hello.\n# x: counts things')

    def test_the_problem_comes_before_the_first_section(self):
        self.one('opening paragraph', 'You have things and want a number.\n', '')

    def test_each_fixed_section_is_there_once_and_in_order(self):
        for title in ug.FIXED:
            with self.subTest(title):
                self.one('no section "%s"' % title, '## %s\n' % title, '### x\n')
        self.one('more than one section', '## Set a limit', '## Testing your program')
        self.one('order', '## A first program', '## Before\n\n## A first program')
        self.one('order', 'Grade:', '## After\n\nGrade:')
        swapped = GUIDE.replace(ug.WRONG, '@').replace(ug.TESTING, ug.WRONG).replace(
            '@', ug.TESTING)
        self.assertIn('order', ug.shape_problems('x', swapped)[0])

    def test_a_heading_in_code_is_no_section(self):
        got = self.problems('int main() {\n  count', '## When it goes wrong\n  count')
        self.assertEqual(got, [])

    def test_the_first_program_is_whole_and_shows_its_output(self):
        whole = '"A first program" does not start with a whole example'
        self.one(whole, 'examples/first.cpp -->', 'examples/first.cpp#a -->')
        self.one(whole, 'examples/first.cpp -->', 'examples/first.py -->')
        self.one('does not show what', '<!-- output: examples/first.out -->\n')

    def test_there_is_a_task_and_each_shows_code(self):
        self.one('no task section', '## Set a limit', '### Set a limit')
        self.one('"More" shows no code', '## When', '## More\n\nWords.\n\n## When')
        self.one('"Set a limit" shows no code', '<!-- example: examples/task.cpp#limit -->\n',
                 '')


class Blocks(Tree):
    def problems(self, guide=GUIDE):
        return ug.block_problems(self.d, guide)

    def one(self, words, guide):
        got = self.problems(guide)
        self.assertEqual(len(got), 1, got)
        self.assertIn(words, got[0])

    def test_blocks_equal_to_their_examples_pass(self):
        self.assertEqual(self.problems(), [])

    def test_a_changed_example_or_output_fails_the_guide(self):
        self.write('examples/first.cpp', FIRST.replace('count()', 'count(1)'))
        self.one('line 11: not the text of examples/first.cpp', GUIDE)
        self.write('examples/first.cpp', FIRST)
        self.write('examples/first.out', '4 things\n')
        self.one('examples/first.out', GUIDE)
        self.write('examples/first.out', '3 things\n')
        self.write('examples/task.cpp', TASK.replace('count(o)', 'count(1)'))
        self.one('examples/task.cpp#limit', GUIDE)

    def test_a_change_outside_the_region_does_not(self):
        self.write('examples/task.cpp', TASK.replace('#include <x>', '#include <y>'))
        self.assertEqual(self.problems(), [])

    def test_every_block_has_a_marker_directly_above(self):
        self.one('no marker', GUIDE.replace('<!-- output: examples/first.out -->\n', ''))
        self.one('no marker', GUIDE.replace('first.out -->\n', 'first.out -->\n\n'))
        self.one('no marker', GUIDE + '\n~~~\ncode\n~~~\n')

    def test_a_marker_names_a_file_under_examples(self):
        for path, why in (('src/a.cpp', 'not under'), ('examples/../a.cpp', 'not under'),
                          ('examples/no.cpp', 'does not exist'),
                          ('examples/first.out', 'names a .out file'),
                          ('examples/task.cpp#no', 'has no `guide: no`')):
            with self.subTest(path):
                self.one(why, GUIDE.replace('example: examples/first.cpp',
                                            'example: ' + path))
        self.one('shown whole', GUIDE.replace('first.out -->', 'first.out#a -->'))
        self.one('names a .out file', GUIDE.replace('output: examples/first.out',
                                                    'output: examples/first.cpp'))

    def test_code_no_marker_can_name_is_refused(self):
        self.one('indented code', GUIDE.replace('It counts.\n', 'It counts.\n\n    count();\n'))
        self.one('<pre>', GUIDE.replace('It counts.\n', '<pre>count();</pre>\n'))
        self.one('indent no code block', GUIDE + '\n- x\n\n  ```cpp\n  count();\n  ```\n')

    def test_a_list_items_second_paragraph_is_not_code(self):
        self.assertEqual(self.problems(GUIDE + '\n- x\n\n    more of x\n'), [])

    def test_a_longer_fence_holds_a_shorter_one(self):
        found = ug.blocks('````markdown\n```cpp\nx\n```\n````\n')
        self.assertEqual([b.body for b in found], ['```cpp\nx\n```'])

    def test_the_region_lines_are_never_shown(self):
        self.write('examples/first.cpp', '// guide: all\n%s// guide: end\n' % FIRST)
        self.assertEqual(self.problems(), [])

    def test_a_script_marks_its_regions_with_a_hash(self):
        self.assertEqual(ug.regions('# guide: a\nx\n# guide: end\n'), {'a': ['x']})

    def test_a_bad_region_is_said_with_its_file(self):
        for text, why in (('// guide: a\n', 'has no `guide: end`'),
                          ('// guide: end\n', 'ends no'),
                          ('// guide: a\n// guide: b\n// guide: end\n', 'inside'),
                          ('// guide: a\n// guide: end\n' * 2, 'two regions')):
            with self.subTest(text):
                self.write('examples/first.cpp', text)
                self.one('examples/first.cpp: ', GUIDE)
                self.one(why, GUIDE)

    def test_sync_writes_every_block_and_nothing_else(self):
        self.write('examples/first.cpp', FIRST.replace('count()', 'one();\n  two()'))
        self.write('examples/task.cpp', TASK.replace('  options o;\n\n', ''))
        new = ug.synced(self.d, GUIDE)
        self.assertEqual(self.problems(new), [])
        self.assertEqual(new, GUIDE.replace('count();', 'one();\n  two();').replace(
            'options o;\n\nif', 'if'))
        self.assertEqual(ug.synced(self.d, new), new)

    def test_sync_fills_an_empty_block(self):
        empty = GUIDE.replace('```text\n3 things\n```', '```text\n```')
        self.assertEqual(ug.synced(self.d, empty), GUIDE)

    def test_sync_refuses_a_block_it_cannot_fill(self):
        with self.assertRaisesRegex(ValueError, 'line 11: .*no.cpp does not exist'):
            ug.synced(self.d, GUIDE.replace('examples/first.cpp', 'examples/no.cpp'))


class Examples(Tree):
    def problems(self, tested, text=GUIDE):
        return ug.example_problems(self.d, tested, text)

    def test_examples_whose_output_is_compared_pass(self):
        self.assertEqual(self.problems(self.compared('first', 'task')), [])

    def test_no_comparison_at_all_is_one_finding(self):
        elsewhere = [{'test': 't', 'expected': '/else/examples/a.out', 'files': []}]
        for tested in ([], elsewhere):
            got = self.problems(tested)
            self.assertEqual(len(got), 1)
            self.assertTrue(got[0].startswith('no example has its output checked'))

    def test_a_program_an_output_and_a_script_no_test_uses(self):
        self.write('examples/client.py', '')
        self.write('examples/README.md', '')
        got = self.problems(self.compared('first'))
        self.assertEqual([g.split(':')[0] for g in got],
                         ['examples/client.py', 'examples/task.cpp', 'examples/task.out'])

    def test_a_file_the_guide_shows_is_tested_whatever_it_is(self):
        self.write('examples/run.sh', 'x\n')
        tested = self.compared('first', 'task')
        self.assertEqual(self.problems(tested), [])
        shown = GUIDE + '\n<!-- example: examples/run.sh -->\n```sh\nx\n```\n'
        self.assertIn('examples/run.sh: no test', self.problems(tested, shown)[0])

    def test_an_expected_output_that_is_missing_or_says_nothing(self):
        (self.d / 'examples/task.out').unlink()
        self.write('examples/first.out', '...\n')
        got = self.problems(self.compared('first', 'task'))
        self.assertEqual(got, ['examples/task.out does not exist',
                               'examples/first.out: it holds no word the output must have'])

    def test_the_tests_that_compare_are_read_from_their_commands(self):
        runner = '/r/tools/usage/run_example.py'
        it = types.SimpleNamespace(
            tests=['a_runs', 'b_runs', 'c', 'd'],
            words={'a_runs': ['python3', runner, '/r/a.out', '--', 'python3', '/r/drive.py',
                              '$<TARGET_FILE:a>'], 'b_runs': ['b'],
                   'c': ['python3', '/r/other.py', '/r/a.out', '--', '$<TARGET_FILE:a>'],
                   'd': ['python3', runner]},
            wrapped={'a_runs': ['a'], 'b_runs': [], 'c': ['a'], 'd': []},
            sources={'a': ['/r/a.cpp', '/r/a.hpp']})
        self.assertEqual(ug.tested_examples(it), [
            {'test': 'a_runs', 'expected': '/r/a.out',
             'files': ['/r/a.cpp', '/r/a.hpp', '/r/drive.py']}])


class Grades(Tree):
    def problems(self, old='', new=''):
        return ug.grade_problems(self.d, GUIDE.replace(old, new, 1) if old else GUIDE)

    def one(self, words, old, new=''):
        got = self.problems(old, new)
        self.assertEqual(len(got), 1, got)
        self.assertIn(words, got[0])

    def test_a_demo_with_its_frictions_passes(self):
        self.assertEqual(self.problems(), [])
        self.assertEqual(ug.frictions(GUIDE), [('count(o);', 1), ('options o;', 3)])

    def test_one_line_in_the_last_section_states_the_grade(self):
        for old, new in (('Grade: **informed demo**.', ''), ('informed demo', 'fine'),
                         ('Grade:', 'Grade: **shippable**.\nGrade:')):
            with self.subTest(new):
                self.one('has no line `Grade: **shippable** or **informed demo**.`', old, new)
        moved = GUIDE.replace('Grade: **informed demo**.', '').replace(
            'It counts.', 'Grade: **informed demo**.')
        self.assertIsNone(ug.grade_of(moved))

    def test_a_shippable_component_has_no_friction(self):
        self.assertEqual(len(self.problems('informed demo', 'shippable')), 2)
        clean = GUIDE.split('- `count')[0].replace('informed demo', 'shippable')
        self.assertEqual(ug.grade_problems(self.d, clean), [])

    def test_a_demo_names_a_friction(self):
        got = ug.grade_problems(self.d, GUIDE.split('- `count')[0])
        self.assertIn('names no friction', got[0])

    def test_a_friction_is_code_of_an_example_however_it_is_wrapped(self):
        self.one('no example has this line', '- `count(o);`', '- `count(9);`')
        self.assertEqual(self.problems('- `count(o);`', '- `if (o) count(o);`'), [])

    def test_a_friction_names_a_point_of_the_rubric(self):
        for point in ('0', '6'):
            self.one('points 1 to 5', 'breaks 1', 'breaks ' + point)
        self.assertEqual(self.problems('breaks 1', 'breaks 5'), [])

    def test_the_title_says_what_it_is_for(self):
        self.assertEqual(ug.tagline(GUIDE), 'counts things')


if __name__ == '__main__':
    unittest.main()
