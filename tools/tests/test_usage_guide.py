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

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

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

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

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
        got = self.problems('## A first program', '## Before\n\n## A first program')
        self.assertEqual(len(got), 2, got)  # and "Before" shows no code
        self.assertIn('order', got[0])
        self.one('order', 'Grade:', '## After\n\nGrade:')
        swapped = GUIDE.replace(ug.WRONG, '@').replace(ug.TESTING, ug.WRONG).replace(
            '@', ug.TESTING)
        self.assertIn('order', ug.shape_problems('x', swapped)[0])

    def test_a_missing_section_hides_nothing_that_the_others_lack(self):
        text = GUIDE.replace('## %s\n' % ug.TESTING, '### x\n').replace(
            '<!-- output: examples/first.out -->\n', '').replace(
            '<!-- example: examples/task.cpp#limit -->\n', '')
        self.assertEqual([p.split('"')[1] for p in ug.shape_problems('x', text)],
                         [ug.TESTING, ug.FIRST, 'Set a limit'])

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
        marker, block = self.problems(GUIDE.replace('first.out -->\n', 'first.out -->\n\n'))
        self.assertIn('line 17: a marker with no code block', marker)
        self.assertIn('line 20: no marker', block)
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

    def test_an_images_program_on_a_platform_may_be_shown(self):
        self.write('platforms/p/demo/first.cpp', FIRST)
        self.write('platforms/p/src/first.cpp', FIRST)
        self.write('lib/examples/first.out', '3 things\n')
        shown = GUIDE.replace('example: examples/first.cpp', 'example: ../platforms/p/%s')
        lib = self.d / 'lib'
        self.assertEqual([p for p in ug.block_problems(lib, shown % 'demo/first.cpp')
                          if 'first.cpp' in p], [])
        self.write('platforms/p/demo/first.cpp', FIRST + '// more\n')
        self.assertEqual(len([p for p in ug.block_problems(lib, shown % 'demo/first.cpp')
                              if 'first.cpp' in p]), 1)
        self.assertTrue(any('not under examples/' in p for p in
                            ug.block_problems(lib, shown % 'src/first.cpp')))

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
                          ('// guide: a\n// guide: end\n' * 2, 'two regions'),
                          ('// guide: a What it is.\n// guide: end\n', 'more than a name'),
                          ('  # guide: end of it\n', 'line 1: `# guide: end of it` has more')):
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

    def test_a_marker_without_a_block_below_it_is_refused(self):
        fence = '```text\n3 things\n```'
        for below in ('', 'It says 3 things.'):
            with self.subTest(below):
                guide = GUIDE.replace(fence, below)
                self.one('line 17: a marker with no code block', guide)
                with self.assertRaisesRegex(ValueError, 'line 17: a marker with no code block'):
                    ug.synced(self.d, guide)
        last = GUIDE + '\n<!-- example: examples/first.cpp x -->'
        self.one('a marker with no code block', last)
        # One that a code block shows is text.
        self.assertEqual(ug.lone_markers('```md\n<!-- example: examples/a.cpp -->\nx\n```\n'), [])

    def test_sync_refuses_a_block_it_cannot_fill(self):
        with self.assertRaisesRegex(ValueError, 'line 11: .*no.cpp does not exist'):
            ug.synced(self.d, GUIDE.replace('examples/first.cpp', 'examples/no.cpp'))


    def test_a_picture_is_an_examples_output_and_says_what_it_shows(self):
        self.write('examples/a.svg', '<svg/>')
        self.assertEqual(self.problems(GUIDE + '\n![Two bars](examples/a.svg)\n'), [])
        self.one('say in the brackets', GUIDE + '\n![ ](examples/a.svg)\n')
        self.one('examples/b.svg does not exist', GUIDE + '\n![b](examples/b.svg)\n')
        for path in ('a.svg', 'examples/../a.svg', 'examples/first.out',
                     'https://x.org/examples/a.svg'):
            with self.subTest(path):
                self.one('is an example\'s output', GUIDE + '\n![b](%s "t")\n' % path)


CMAKE = '''vtr_qemu_test(NAME boot_other IMAGE a EXPECT "other (line)")
if(X)
  vtr_qemu_test(NAME boot IMAGE a
    EXPECT "hello \\\\(from\\\\) x" "bye" ARGS --m "a)b" TIMEOUT 60)
endif()
vtr_qemu_test(NAME boot_last IMAGE a EXPECT "last")
'''
SHORT = '''# x: catches what is thrown

Reach for it when your program throws and has no operating system.

## What you get

A line in the link.

## What then works

<!-- expected: ../plat/CMakeLists.txt#boot -->
```text
hello (from) x
bye
```

## Where it stands

Grade: **shippable**.
'''


class Short(Tree):
    def setUp(self):
        super().setUp()
        plat = self.d.parent / (self.d.name + '_plat')
        plat.mkdir()
        self.addCleanup(plat.rmdir)
        self.cmake = plat / 'CMakeLists.txt'
        self.cmake.write_text(CMAKE)
        self.addCleanup(self.cmake.unlink)
        self.guide = SHORT.replace('../plat', '../' + plat.name)

    def test_the_short_form_has_its_three_sections_and_evidence(self):
        self.assertTrue(ug.is_short(self.guide))
        self.assertFalse(ug.is_short(GUIDE))
        self.assertEqual(ug.shape_problems('x', self.guide), [])
        for old, new, why in (('## What you get', '### x', 'the short form has'),
                              ('## Where', '## More\n\n## Where', 'the short form has'),
                              ('Reach for it when your program throws and has no operating '
                               'system.', '', 'opening paragraph')):
            with self.subTest(new):
                got = ug.shape_problems('x', self.guide.replace(old, new))
                self.assertEqual(len(got), 1, got)
                self.assertIn(why, got[0])
        bare = self.guide.split('<!--')[0] + '## Where it stands\n\nGrade: **shippable**.\n'
        self.assertIn('nothing that a test holds', ug.shape_problems('x', bare)[0])

    def test_its_evidence_is_what_the_named_test_expects(self):
        self.assertEqual(ug.block_problems(self.d, self.guide), [])
        for old, new, why in (
                ('bye', 'good bye', 'the test boot does not expect "good bye"'),
                ('bye', 'last', 'does not expect "last"'),
                ('bye', 'other (line)', 'does not expect "other'),
                ('bye\n', 'IMAGE a\n', 'does not expect "IMAGE'),
                ('hello (from) x\nbye\n', '', 'does not expect ""'),
                ('#boot', '#boo', 'has no test named boo'),
                ('#boot', '', 'names a CMake file and a test'),
                ('CMakeLists.txt', 'README.md', 'names a CMake file and a test'),
                ('CMakeLists.txt', 'x.cmake', 'does not exist')):
            with self.subTest(new or old):
                got = ug.block_problems(self.d, self.guide.replace(old, new))
                self.assertEqual(len(got), 1, got)
                self.assertIn(why, got[0])

    def test_sync_leaves_it_alone(self):
        self.assertEqual(ug.synced(self.d, self.guide), self.guide)

    def test_it_needs_no_example_but_tests_those_it_has(self):
        self.assertTrue(ug.example_problems(self.d, [], self.guide))
        for f in (self.d / 'examples').iterdir():
            f.unlink()
        boot = {'test': 'boot', 'expected': None, 'files': []}
        self.assertEqual(ug.example_problems(self.d, [boot], self.guide), [])
        self.assertTrue(ug.example_problems(self.d, [], GUIDE))


class Examples(Tree):
    def problems(self, tested, text=GUIDE):
        return ug.example_problems(self.d, tested, text)

    def test_examples_whose_output_is_compared_pass(self):
        self.assertEqual(self.problems(self.compared('first', 'task')), [])

    def test_a_line_of_an_output_that_ends_in_a_space_is_found(self):
        self.write('examples/task.out', 'no space\n  one \n\nwith a tab\t\n')
        self.assertEqual([p.split(': ')[0] for p in self.problems(self.compared('first', 'task'))],
                         ['examples/task.out:2', 'examples/task.out:4'])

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
            sources={'a': ['/r/a.cpp', '/r/a.hpp']}, global_properties={})
        runs = {'test': 'a_runs', 'expected': '/r/a.out',
                'files': ['/r/a.cpp', '/r/a.hpp', '/r/drive.py']}
        self.assertEqual(ug.tested_examples(it), [runs])
        it.global_properties['VTR_BOARD_EXAMPLES'] = '/r/b.cpp;/r/c.cpp'
        self.assertEqual(ug.tested_examples(it), [
            {'test': None, 'expected': None, 'files': ['/r/b.cpp', '/r/c.cpp']}, runs])

    def test_an_example_that_refuses_its_input_has_its_output_too(self):
        words = ['python3', '/r/tools/usage/run_example.py', '--status', '1', '/r/a.out', '--',
                 '$<TARGET_FILE:a>']
        it = types.SimpleNamespace(tests=['a_runs'], words={'a_runs': words},
                                   wrapped={'a_runs': ['a']}, sources={'a': ['/r/a.cpp']},
                                   global_properties={})
        self.assertEqual(ug.tested_examples(it), [
            {'test': 'a_runs', 'expected': '/r/a.out', 'files': ['/r/a.cpp']}])

    def test_a_page_covers_its_files_and_its_modules_sources(self):
        words = ['python3', '/r/tools/browser/run_page.py', '--mount', '/', '/r/tests', '--mount',
                 '/a.html', '/r/a.html', '--mount', '/a.wasm', '$<TARGET_FILE:a>', '--expect',
                 '/r/a.out', 'test.html']
        it = types.SimpleNamespace(
            tests=['page', 'any_text', 'other'],
            words={'page': words, 'any_text': words[:-3], 'other': ['x', *words[2:]]},
            wrapped=dict.fromkeys(('page', 'any_text', 'other'), ['a']),
            sources={'a': ['/r/a.cpp']}, global_properties={})
        self.assertEqual(ug.tested_examples(it), [
            {'test': 'page', 'expected': '/r/a.out',
             'files': ['/r/a.cpp', '/r/tests', '/r/a.html', '$<TARGET_FILE:a>']}])

    def test_a_boards_code_is_held_by_its_build_alone(self):
        self.write('examples/board.cpp', '')
        tested = self.compared('first', 'task')
        self.assertIn('examples/board.cpp: no test', self.problems(tested)[0])
        board = {'test': None, 'expected': None, 'files': [str(self.d / 'examples/board.cpp')]}
        self.assertEqual(self.problems(tested + [board]), [])
        self.assertEqual(len(self.problems([board])), 1)

    def test_an_images_test_is_the_output_of_a_boards_code(self):
        for f in list((self.d / 'examples').iterdir()):
            f.unlink()
        guide = '<!-- expected: ../plat/CMakeLists.txt#boot -->\n```text\nup\n```\n'
        boot = {'test': 'boot', 'expected': None, 'files': []}
        self.assertEqual(self.problems([boot], guide), [])
        self.assertEqual(len(self.problems([boot], '')), 1)
        self.write('examples/board.cpp', '')
        got = self.problems([boot], guide)
        self.assertEqual(len(got), 1)
        self.assertIn('examples/board.cpp: no test', got[0])
        board = {'test': None, 'expected': None, 'files': [str(self.d / 'examples/board.cpp')]}
        self.assertEqual(self.problems([board, boot], guide), [])
        got = self.problems([board, dict(boot, test='boot_other')], guide)
        self.assertEqual(len(got), 1)
        self.assertIn('no tier runs the test boot,', got[0])

    def test_an_images_program_is_held_by_the_cmake_file_that_boots_it(self):
        self.write('examples/image.cpp', '')
        guide = '<!-- expected: app/CMakeLists.txt#boot -->\n```text\nup\n```\n'
        self.write('app/CMakeLists.txt', '')
        cmake = self.d / 'app/CMakeLists.txt'
        tested = self.compared('first', 'task')
        boot = {'test': 'boot', 'expected': None, 'files': []}
        cmake.write_text('SOURCES ${R}/hal/%s/examples/image.cpp' % self.d.name)
        self.assertEqual(self.problems(tested + [boot], guide), [])
        # A test that no tier runs holds nothing, nor does a name that is only alike.
        self.assertIn('examples/image.cpp: no test', self.problems(tested, guide)[-1])
        for other in ('%s/examples/image.cpp.in', 'x%s/examples/image.cpp'):
            cmake.write_text('SOURCES ${R}/hal/' + other % self.d.name)
            self.assertIn('examples/image.cpp: no test',
                          self.problems(tested + [boot], guide)[-1])

    def test_a_platforms_program_needs_what_a_test_of_that_platform_expects(self):
        shown = '\n<!-- example: ../platforms/p/demo/x.cpp -->\n```cpp\nx\n```\n'
        says = '<!-- expected: ../platforms/%s/CMakeLists.txt#boot -->\n```text\nup\n```\n'
        for f in list((self.d / 'examples').iterdir()):
            f.unlink()
        boot = {'test': 'boot', 'expected': None, 'files': []}
        self.assertEqual(self.problems([boot], says % 'p' + shown), [])
        got = self.problems([boot], says % 'other' + shown)
        self.assertEqual(len(got), 1)
        self.assertIn('nothing that a test of its platform expects', got[0])

    def test_a_tier_runs_what_its_selection_takes(self):
        it = types.SimpleNamespace(tests=['a', 'b', 'c', 'off'], disabled={'off'},
                                   labels={'a': ['qemu', 'build-target:long_x'],
                                           'b': ['qemu', 'long']})

        def names(select):
            return [t['test'] for t in ug.tier_tests(it, select)]
        self.assertEqual(ug.tier_tests(it, ['-R', '^a$']),
                         [{'test': 'a', 'expected': None, 'files': []}])
        self.assertEqual(names(['-LE', '^(long|quiet)$']), ['a', 'c'])
        self.assertEqual(names(['-L', '^long$']), ['b'])
        self.assertEqual(names(['-LE', '^long$', '-E', '^c$']), ['a'])
        self.assertEqual(names(None), [])

    def test_a_picture_is_compared_as_any_output_is(self):
        self.write('examples/task.svg', '<svg>a</svg>\n')
        tested = self.compared('first', 'task')
        self.assertEqual(self.problems(tested), ['examples/task.svg: no test compares it'])
        tested.append({'test': 'p', 'expected': str(self.d / 'examples/task.svg'), 'files': []})
        self.assertEqual(self.problems(tested), [])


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
        got = ug.grade_problems(self.d, GUIDE.replace('Grade: **informed demo**.', '').replace(
            'breaks 3', 'breaks 9'))
        self.assertEqual(len(got), 2, got)  # what the frictions lack is said in the same run
        self.assertIn('points 1 to 5', got[1])
        moved = GUIDE.replace('Grade: **informed demo**.', '').replace(
            'It counts.', 'Grade: **informed demo**.')
        self.assertIsNone(ug.grade_of(moved))

    def test_a_shippable_component_has_no_friction(self):
        self.assertEqual(len(self.problems('informed demo', 'shippable')), 2)
        clean = GUIDE.split('- `count')[0].replace('informed demo', 'shippable')
        self.assertEqual(ug.grade_problems(self.d, clean), [])

    def test_a_gap_quotes_the_readme(self):
        demo = GUIDE.split('- `count')[0]
        guide = demo + '- "does no lookup\n  tables yet" breaks 4: slow.\n'
        self.assertIn('README.md does not say this', ug.grade_problems(self.d, guide)[0])
        self.write('README.md', '# x\nIt does no\nlookup tables yet.\n')
        self.assertEqual(ug.grade_problems(self.d, guide), [])
        self.assertEqual(ug.gaps(guide), [('does no lookup tables yet', 4)])
        self.assertIn('points 1 to 5', ug.grade_problems(
            self.d, guide.replace('breaks 4', 'breaks 7'))[0])
        self.assertIn('shippable, and yet', ug.grade_problems(
            self.d, guide.replace('informed demo', 'shippable'))[0])
        self.assertIn('quote enough', ug.grade_problems(
            self.d, demo + '- "lookup tables" breaks 4: slow.\n')[0])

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

    def test_the_sentence_above_the_frictions_is_written_once_and_in_its_place(self):
        note = ug.NOTE + '\n\n'
        self.assertEqual((GUIDE.count(note), ug.note_problems(GUIDE)), (1, []))
        without = GUIDE.replace(note, '')
        glued = without.replace('demo**.\n\n- `', 'demo**.\n- `')
        for name, text in (('missing', without), ('twice', GUIDE.replace(note, note * 2)),
                           ('at the end', without + '\n' + ug.NOTE + '\n'),
                           ('no blank line above the list', glued)):
            with self.subTest(name):
                self.assertIn('lacks the sentence above its list', ug.note_problems(text)[0])
                self.assertEqual(ug.with_note(text).rstrip(), GUIDE.rstrip())
                self.assertEqual(ug.with_note(ug.with_note(text)), ug.with_note(text))
        gap = without.split('- `count')[0] + '- "does no lookup tables" breaks 4: slow.\n'
        self.assertIn(note + '- "does', ug.with_note(gap))

    def test_a_guide_without_frictions_has_no_such_sentence(self):
        clean = GUIDE.split(ug.NOTE)[0].replace('informed demo', 'shippable')
        held = clean + '- Held by the release check: `a b`.\n'
        for text in (clean, held, '# x: no such section\n'):
            self.assertEqual(ug.with_note(text), text)
        noted = clean + ug.NOTE + '\n\n- Held by the release check: `a b`.\n'
        self.assertIn('a list that it has not', ug.note_problems(noted)[0])
        self.assertEqual(ug.with_note(noted), held)

    def test_the_template_has_the_sentence_and_the_line(self):
        template = Path(__file__).resolve().parents[2] / \
            '.claude/skills/new-library/usage-template.md'
        text = template.read_text(encoding='utf-8')
        self.assertIn('\n%s\n\n- `' % ug.NOTE, text)
        self.assertEqual(text.count('\n\n%s\n\n## ' % (ug.HOW % '<../..>/USAGE.md')), 2)

    def test_the_line_about_cmake_ends_the_first_section_once(self):
        index = '../../USAGE.md'
        line = ug.HOW % index + '\n\n'
        self.assertEqual((GUIDE.count(line), ug.how_problems(GUIDE, index)), (1, []))
        without = GUIDE.replace(line, '')
        for name, text in (
                ('missing', without), ('twice', GUIDE.replace(line, line * 2)),
                ('in another section', without.replace('It cannot.\n\n', 'It cannot.\n\n' + line)),
                ('wrapped elsewhere', GUIDE.replace('how CMake', 'how\nCMake')),
                ('to another file', GUIDE.replace(index, '../USAGE.md'))):
            with self.subTest(name):
                self.assertIn('sync repairs it', ug.how_problems(text, index)[0])
                self.assertEqual(ug.with_how(text, index), GUIDE)

    def test_the_line_about_cmake_is_wrapped_and_never_put_into_code(self):
        far = ug.with_how(GUIDE, '../../../libraries/USAGE.md')
        self.assertIn('\n[In your own program](../../../libraries/USAGE.md#in-your-own-program): '
                      'how CMake gets\nthis library.\n\n## Set a limit\n', far)
        self.assertEqual(ug.how_problems(far, '../../../libraries/USAGE.md'), [])
        code = GUIDE.replace('  count();\n', '## no heading\n')
        self.assertEqual(ug.with_how(code, '../../USAGE.md'), code)
        bare = '# x: no sections\n'
        self.assertEqual(ug.with_how(bare, '../../USAGE.md'), bare)

    def test_a_document_that_is_no_guide_shows_whole_files(self):
        text = 'Do:\n\n<!-- example: examples/first.cpp -->\n```cpp\nold\n```\n\nThen.\n'
        self.assertEqual(ug.with_files(self.d, text), text.replace('old\n', FIRST))
        self.assertEqual(ug.with_files(self.d, text, but=('cpp',)), text.replace('old\n', FIRST))
        for bad in (text.replace('<!-- example: examples/first.cpp -->\n', ''),
                    text.replace('first.cpp', 'none.cpp'),
                    text.replace('first.cpp', 'task.cpp#limit'),
                    text.replace('example: examples', 'expected: examples')):
            with self.subTest(bad):
                with self.assertRaisesRegex(ValueError, 'line [45]: a code block is a whole'):
                    ug.with_files(self.d, bad)

    def test_the_title_says_what_it_is_for(self):
        self.assertEqual(ug.tagline(GUIDE), 'counts things')


if __name__ == '__main__':
    unittest.main()
