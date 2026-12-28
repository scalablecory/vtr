"""tools/usage/usage.py and usage_plan.py: each step of a component, the batches and 12m
items of the plan, the index and the commands, on trees of the test's own.
Mutations: tools/tests/usage_mutations.json."""
import importlib.util
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS / 'usage'))
sys.path.insert(0, str(Path(__file__).resolve().parent))
_spec = importlib.util.spec_from_file_location('vtr_usage', TOOLS / 'usage' / 'usage.py')
usage = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(usage)
import usage_guide as guide  # noqa: E402
import usage_plan as plan  # noqa: E402
from test_usage_guide import FIRST, GUIDE, TASK  # noqa: E402

X, HAL = 'libraries/core/x', 'hal/linux/z'
DIRS = {'x': X, 'y-lib': 'libraries/net/y-lib', 'z': HAL, 'w': 'hal/linux/w', 'v': 'hal/v'}
PHASE = '''# Phase 12l

- [x] Batch 0, the machinery: `status` and `index`.
- [ ] Batch 1, core: the first (step 1), then `x`,
      `y-lib`.
  - [ ] A gap that names `nothing`.
- [ ] Batch 2a, hosted: `hal/linux`.
- [ ] Batch 2b, devices: `hal/v`.

## Notes
- [ ] Another item: `none of these`.
'''
API = '''# Phase 12m

- [ ] `x` ([guide](../libraries/core/x/USAGE.md)): one call.
      Target example: examples/x_target.cpp (new): the same in a line.
      - `count(o);` breaks 1: wanted `count(1)`.
      - `options
        o;` breaks 3.
      - Holds 2: its names say it.
      - Holds 4: all of it. Holds 5: nothing is worked around.
      - Held by the release check: `vtr/x/a.hpp x_config`.
- [ ] `core-x` ([guide](../more/libraries/core/xx/USAGE.md)).
'''
HELD = 'vtr/x/a.hpp x_config'
STANDS_HELD = '- Held by the release check: `%s`.\n' % HELD


class Batches(unittest.TestCase):
    def test_a_batch_holds_what_it_lists_and_every_component_of_a_hal_directory(self):
        self.assertEqual(plan.batches(PHASE, DIRS),
                         ({'x': '1', 'y-lib': '1', 'z': '2a', 'w': '2a', 'v': '2b'}, []))

    def test_a_name_that_is_no_component_is_an_error(self):
        of, problems = plan.batches(PHASE.replace('`x`', '`xx`'), DIRS)
        self.assertNotIn('x', of)
        self.assertEqual(problems, ['batch 1 lists `xx`, which is no component'])

    def test_a_directory_is_not_a_name_that_starts_alike(self):
        of, problems = plan.batches(PHASE.replace('`hal/v`', '`hal/lin`'), DIRS)
        self.assertEqual((of['z'], len(problems)), ('2a', 1))
        self.assertEqual(len(plan.batches(PHASE.replace('`x`', '`libraries/core`'), DIRS)[1]),
                         1)

    def test_a_component_in_two_batches_is_an_error(self):
        problems = plan.batches(PHASE.replace('`hal/v`', '`hal/v`, `w`'), DIRS)[1]
        self.assertEqual(problems, ['`w` is listed twice, in batch 2a and batch 2b'])

    def test_a_batch_without_its_letter_is_all_its_parts(self):
        self.assertTrue(plan.in_batch('2a', '2') and plan.in_batch('2a', '2a'))
        self.assertFalse(plan.in_batch('2a', '2b') or plan.in_batch('12', '2') or
                         plan.in_batch(None, '2'))

    def test_batches_sort_by_number(self):
        got = sorted([None, '10', '2b', '2a', '1'], key=plan.batch_key)
        self.assertEqual(got, ['1', '2a', '2b', '10', None])


class ApiItems(unittest.TestCase):
    def problems(self, api=API, guide=GUIDE, held=()):
        return plan.api_problems(plan.api_items(api, X), guide, list(held))

    def test_an_item_with_the_frictions_and_the_target_passes(self):
        self.assertEqual(self.problems(), [])
        self.assertEqual(self.problems(held=[HELD]), [])

    def test_the_item_is_the_one_that_links_the_guide(self):
        self.assertEqual(plan.api_items(API, 'libraries/core/xx').count('core-x'), 1)
        self.assertNotIn('core-x', plan.api_items(API, X))

    def test_a_demo_without_an_item(self):
        got = self.problems(api='')
        self.assertEqual(got[0], 'no item of phase 12m links its guide, and it is an informed '
                                 'demo')
        # What the item must have, in the same run: both frictions, three points, the target.
        self.assertEqual([p.split('its 12m item ')[1].split(' ')[0] for p in got[1:]],
                         ['lacks'] * 2 + ['does'] * 3 + ['has'])
        for grade in ('', 'Grade: **fine**.'):  # nor does it wait for the grade
            guide = GUIDE.replace('Grade: **informed demo**.', grade)
            self.assertEqual(self.problems('', guide), got)

    def test_what_the_item_lacks(self):
        self.assertIn('friction `count(o);`', self.problems(API.replace('(o)', '(9)'))[0])
        self.assertIn('Target example', self.problems(API.replace('Target example', 'X'))[0])
        self.assertIn('does not list "other"', self.problems(held=['other'])[0])

    def test_the_item_says_why_each_other_point_holds(self):
        self.assertEqual(self.problems(API.replace('Holds 4: all', 'Holds all')),
                         ['its 12m item does not say why point 4 holds: "- Holds 4: why"'])
        self.assertEqual(len(self.problems(API.replace('Holds 2: its names say it.',
                                                       'Holds 2:'))), 1)
        got = self.problems(API.replace('Holds 4', 'Holds 3: so. Holds 4'))
        self.assertEqual(len(got), 1)
        self.assertIn('says "Holds 3", which', got[0])

    def test_a_gap_is_in_the_item_and_breaks_its_point(self):
        guide = GUIDE + '- "no lookup tables" breaks 4: slow.\n'
        got = self.problems(guide=guide)
        self.assertEqual(len(got), 2)
        self.assertIn('lacks the gap "no lookup tables"', got[0])
        self.assertIn('Holds 4', got[1])
        self.assertEqual(self.problems(API.replace(
            'Holds 4: all of it.', '"no lookup\n        tables" breaks 4.'), guide), [])

    def test_a_shippable_component_needs_one_only_for_what_code_must_fix(self):
        guide = GUIDE.split('- `count')[0].replace('informed demo', 'shippable')
        self.assertEqual(self.problems('', guide), [])
        got = self.problems('', guide, [HELD])
        self.assertIn('ratchet.json holds "%s"' % HELD, got[0])
        self.assertNotIn('informed demo', got[0])


class Tree(unittest.TestCase):
    """A tree with five components; `x` can be made complete."""

    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(d.name).resolve()
        self.write('plan/' + plan.BATCHES, PHASE)
        self.write('plan/' + plan.APIS, API)
        self.write(usage.INDEX, 'Before.\n\n<!-- generated by %s index -->\n'
                   '<!-- end generated -->\nAfter.\n' % usage.TOOL)
        self.write(usage.README, '# vtr\n')
        self.write(X + '/README.md', '# x\n\nSee [USAGE.md](USAGE.md).\n\n## Files\n')
        self.presets = usage.check_release.Presets()
        self.presets.components = {n: {'name': n, 'dir': str(self.root / d)}
                                   for n, d in DIRS.items()}
        self.ratchet = {'_doc': [], 'known': {'x': {'a': 'b'}}}
        self.release = {}

    def write(self, rel, text):
        f = self.root / rel
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_text(text)

    def complete(self, d=X, name='x'):
        text = GUIDE.replace('# x:', '# %s:' % name)
        self.write(d + '/USAGE.md', guide.with_how(text, '../../../' + usage.INDEX)
                   if d.startswith('hal/') else text)
        for n, code in (('first', FIRST), ('task', TASK)):
            self.write('%s/examples/%s.cpp' % (d, n), code)
            self.write('%s/examples/%s.out' % (d, n), '3 things\n')
            self.presets.examples.append(
                {'test': n, 'expected': str(self.root / d / ('examples/%s.out' % n)),
                 'files': [str(self.root / d / ('examples/%s.cpp' % n))]})

    def run_status(self, *names, batch=None):
        """(exit status, lines)"""
        lines = []
        text, _ = plan.read(self.root, plan.BATCHES)
        of, problems = plan.batches(text, DIRS)
        comps = {n: usage.Component(n, d, of.get(n)) for n, d in DIRS.items()}
        status = usage.cmd_status(self.root, batch, names, (self.presets, comps, problems),
                                  lambda name: self.release.get(name, []), self.ratchet,
                                  lines.append)
        return status, lines

    def states(self, name='x'):
        """{step: state} of one component, from its line."""
        line = next(x for x in self.run_status()[1] if x.split()[1:2] == [name])
        return dict(zip(usage.STEPS, line.split()[2:]))


class ReleaseOfThisTree(unittest.TestCase):
    def test_it_is_made_from_the_presets_and_what_they_read(self):
        presets = usage.check_release.Presets()
        presets.sources = {'a_test': ['a_test.cpp']}
        with mock.patch.object(usage.readme_checks, 'matrix_scopes'):  # it reads documents
            self.assertEqual(usage.Release(presets, {}).tree.sources, presets.sources)


class Status(Tree):
    def test_a_component_not_begun_is_missing_and_not_failing(self):
        self.assertEqual(self.states('y-lib'), dict.fromkeys(usage.STEPS, '-') |
                         {'release': 'ok'})

    def test_a_complete_component_is_done(self):
        self.complete()
        self.assertEqual(self.states(), dict.fromkeys(usage.STEPS, 'ok'))
        status, lines = self.run_status('x')
        self.assertEqual(status, 0)
        self.assertEqual(len(lines), 3)
        self.assertIn('1 of 1 components done', lines[-1])
        status, lines = self.run_status()
        self.assertEqual(status, 1)
        self.assertIn('1 of 5 components done; steps done: guide 1, blocks 1, examples 1, '
                      'grade 1, 12m 1, release 5, readme 1', lines[-1])

    def test_each_step_fails_alone_and_says_why(self):
        self.complete()
        good = {f: (self.root / f).read_text() for f in (
            X + '/USAGE.md', X + '/README.md', 'plan/' + plan.APIS, X + '/examples/task.out')}
        for step, f, old, new, why in (
                ('guide', X + '/USAGE.md', 'You have things and want a number.', '', 'opening'),
                ('blocks', X + '/USAGE.md', '  count();\n', '  count(1);\n', 'not the text'),
                ('examples', X + '/examples/task.out', '3 things', '...', 'no word'),
                ('grade', X + '/USAGE.md', 'and named.', 'and named.\n- `options o;` breaks 9:',
                 'points 1 to 5'),
                ('12m', 'plan/' + plan.APIS, 'Target', 'No', 'Target example'),
                ('readme', X + '/README.md', '\n\n## Files', '', '')):
            with self.subTest(step):
                text = good[f].replace(old, new)
                if step == 'readme':
                    text = '# x\n\n## Files\n\nSee [USAGE.md](USAGE.md).\n'
                self.write(f, text)
                want = dict.fromkeys(usage.STEPS, 'ok') | {step: 'FAIL'}
                self.assertEqual(self.states(), want)
                status, lines = self.run_status('x')
                self.assertEqual(status, 1)
                self.assertTrue([x for x in lines if x.startswith('        %s: ' % step) and
                                 why in x], lines)
                self.write(f, good[f])

    def test_the_release_step_is_the_check_and_what_a_readme_edit_fixes(self):
        self.complete()
        self.release['x'] = ['tests']
        self.assertEqual(self.states()['release'], 'FAIL')
        self.release.clear()
        self.ratchet['headings'] = {'held': {'x': ['Old'], 'y-lib': ['Old']}}
        self.assertEqual(self.states()['release'], 'FAIL')
        self.assertIn('        release: ratchet.json holds headings: Old',
                      self.run_status('x')[1])
        self.ratchet['headings'] = {'held': {'y-lib': ['Old']}}
        self.assertEqual(self.states()['release'], 'ok')

    def test_the_release_step_does_not_wait_for_the_guide(self):
        self.release['y-lib'] = ['files: no Files section']
        self.assertEqual(self.states('y-lib'), dict.fromkeys(usage.STEPS, '-') |
                         {'release': 'FAIL'})
        self.assertIn('        release: files: no Files section', self.run_status('y-lib')[1])

    def test_a_failure_without_its_reasons_says_how_to_get_them(self):
        self.complete()
        hint = 'usage: why a step is FAIL: tools/usage/usage.py status NAME'
        self.assertNotIn(hint, self.run_status()[1])
        self.release['x'] = ['tests']
        self.assertIn(hint, self.run_status()[1])
        self.assertNotIn(hint, self.run_status('x')[1])

    def test_a_check_nobody_has_named_is_one_a_readme_fixes(self):
        self.assertEqual(usage.held({'new': {'held': {'x': ['a']}}}, 'x'), (['new: a'], []))

    def test_what_only_code_can_fix_is_listed_in_the_guide_and_in_12m(self):
        self.complete()
        self.ratchet['config-valid'] = {'held': {'x': [HELD]}}
        self.assertEqual(self.states(), dict.fromkeys(usage.STEPS, 'ok') | {'12m': 'FAIL'})
        self.assertIn('"Where it stands" does not list', '\n'.join(self.run_status('x')[1]))
        self.write(X + '/USAGE.md', GUIDE + STANDS_HELD)
        self.assertEqual(self.states(), dict.fromkeys(usage.STEPS, 'ok'))
        self.write('plan/' + plan.APIS, API.replace(HELD, 'x'))
        self.assertEqual(self.states()['12m'], 'FAIL')

    def test_the_short_form_is_for_the_components_the_phase_names(self):
        self.complete()
        self.write(X + '/USAGE.md', guide.with_how(
            '# x: y\n\nFor you.\n\n## What you get\n\n## What then works\n\n'
            '<!-- output: examples/first.out -->\n```text\n3 things\n```\n\n'
            '## Where it stands\n\nGrade: **shippable**.\n', '../../USAGE.md'))
        self.assertEqual(self.states()['guide'], 'FAIL')
        self.assertIn('short form, which plan/', '\n'.join(self.run_status('x')[1]))
        self.write('plan/' + plan.BATCHES,
                   PHASE + '\nShort form (a choice): `y-lib`,\n`x`.\n\nNot `gone`.\n')
        self.assertEqual(self.states(), dict.fromkeys(usage.STEPS, 'ok'))
        self.assertEqual(plan.short_forms('Short form: `x`, `gone`.\n', DIRS), (
            {'x'}, ['the short form is given to `gone`, which is no component']))

    def test_half_the_examples_tested_is_a_failure(self):
        self.complete()
        self.presets.examples.pop()
        self.assertEqual(self.states()['examples'], 'FAIL')

    def test_a_batch_shows_its_components_with_reasons(self):
        status, lines = self.run_status(batch='2')
        self.assertEqual(status, 1)
        self.assertEqual([x.split()[:2] for x in lines if x.startswith('2')],
                         [['2a', 'w'], ['2a', 'z'], ['2b', 'v']])
        self.assertIn('        guide: no USAGE.md', lines)
        self.assertNotIn('        guide: no USAGE.md', self.run_status()[1])

    def test_an_unassigned_component_is_named_and_fails(self):
        self.complete()
        self.write('plan/' + plan.BATCHES, PHASE.replace('`x`,', ''))
        status, lines = self.run_status('x')
        self.assertEqual(status, 1)
        self.assertIn('usage: 1 in no batch of plan/%s: x' % plan.BATCHES, lines)
        self.assertTrue(lines[1].startswith('none  x '))

    def test_a_bad_batch_list_fails_a_complete_component_too(self):
        self.complete()
        self.write('plan/' + plan.BATCHES, PHASE.replace('`y-lib`', '`y-lib`, `gone`'))
        status, lines = self.run_status('x')
        self.assertEqual(status, 1)
        self.assertIn('`gone`, which is no component', lines[-1])

    def test_an_unknown_name_or_batch_is_a_usage_error(self):
        self.assertEqual(self.run_status('x', 'gone'),
                         (2, ['usage: no component under libraries/ or hal/: gone']))
        self.assertEqual(self.run_status(batch='7')[0], 2)

    def test_the_plan_is_read_in_done_too(self):
        (self.root / 'plan/done').mkdir()
        (self.root / 'plan' / plan.BATCHES).rename(self.root / 'plan/done' / plan.BATCHES)
        self.assertEqual(plan.read(self.root, plan.BATCHES), (PHASE, False))
        self.assertEqual(plan.read(self.root, 'phase-none.md'), ('', False))

    def test_only_libraries_and_hal_are_in_scope(self):
        entries = [{'name': n, 'dir': d} for n, d in (
            ('a', '/r/libraries/core/a'), ('b', '/r/hal/b'), ('c', '/r/platforms/c'),
            ('d', '/r/tools/d'))]
        self.assertEqual(usage.in_scope(entries, Path('/r')),
                         {'a': 'libraries/core/a', 'b': 'hal/b'})


class Commands(Tree):
    def call(self, command, *args):
        lines = []
        return command(self.root, DIRS, *args, out=lines.append), lines

    def index(self):
        self.assertEqual(self.call(usage.cmd_index)[0], 0)
        return (self.root / usage.INDEX).read_text()

    def test_an_index_with_no_guide_does_not_look_finished(self):
        text = self.index()
        self.assertTrue(text.startswith('Before.') and text.endswith('After.\n'))
        self.assertIn('None of 5 components has a guide so far.', text)
        self.assertIn('### core\n\nNo guide yet: x.', text)
        self.assertIn('### hal\n\nNo guide yet: v, w, z.', text)

    def test_the_index_has_a_line_for_each_guide(self):
        self.complete()
        self.complete(HAL, 'z')
        self.write('hal/v/USAGE.md', '# v: x\n')
        text = self.index()
        self.assertIn('3 of 5 components have a guide so far. 0 shippable, 2 informed demo, '
                      '1 not graded.', text)
        self.assertIn('- [x](core/x/USAGE.md): counts things. **informed demo**\n', text)
        self.assertIn('- [z](../hal/linux/z/USAGE.md): counts things. **informed demo**\n',
                      text)
        self.assertIn('- [v](../hal/v/USAGE.md): x. **not graded**\n', text)

    def test_check_fails_on_a_stale_index(self):
        self.assertEqual(self.call(usage.cmd_check)[0], 1)
        self.index()
        # It does not say ok of guides that are not there.
        self.assertEqual(self.call(usage.cmd_check), (
            0, ['usage: check: no component has a guide, so it read none']))
        self.complete()
        status, lines = self.call(usage.cmd_check)
        self.assertEqual((status, len(lines)), (1, 2))
        self.assertIn('usage.py index', lines[0])

    def test_check_fails_on_a_stale_block_and_sync_repairs_it(self):
        self.complete()
        self.index()
        self.write(X + '/examples/first.cpp', FIRST + '// more\n')
        status, lines = self.call(usage.cmd_check)
        self.assertEqual(status, 1)
        self.assertIn('x: USAGE.md: line 11: not the text of', lines[0])
        self.assertEqual(self.call(usage.cmd_sync, ('x',))[0], 0)
        self.assertEqual(self.call(usage.cmd_check)[0], 0)

    def test_check_tells_what_the_release_check_would_of_a_guide_s_shape_and_grade(self):
        self.complete()
        self.index()
        self.assertEqual(self.call(usage.cmd_check), (0, ['usage: check: ok, 1 guides']))
        f = self.root / X / 'USAGE.md'
        right = f.read_text()
        # A first section that opens with a part of an example, a line that no example has, a gap
        # that the README does not state.
        for old, new, said in (
                ('<!-- example: examples/first.cpp -->', '<!-- example: examples/first.cpp#a -->',
                 'does not start with a whole example'),
                ('- `count', '- `gone', 'no example has this line'),
                ('- `count', '- "no lookup tables at all" breaks 4: slow.\n- `count',
                 'README.md does not say this')):
            text = right.replace(old, new, 1)
            self.assertNotEqual(text, right)
            f.write_text(text)
            status, lines = self.call(usage.cmd_check)
            self.assertEqual(status, 1)
            self.assertTrue([x for x in lines if x.startswith('usage: x: USAGE.md: ') and
                             said in x], (said, lines))

    def test_a_guide_of_no_component_is_named(self):
        self.index()
        for d in ('libraries/net/new', 'hal/new', 'hal/linux/new'):
            self.write(d + '/USAGE.md', '# new: x\n')
            self.assertEqual(self.call(usage.cmd_check), (1, [
                'usage: %s/USAGE.md: no preset builds a component there, so nothing reads it' % d,
                'usage: check: 1 problems']))
            (self.root / d / 'USAGE.md').unlink()

    def test_every_guide_links_how_cmake_gets_the_library(self):
        self.complete()
        self.complete(HAL, 'z')
        self.index()
        self.assertEqual(self.call(usage.cmd_check)[0], 0)
        for d in (X, HAL):
            f = self.root / d / 'USAGE.md'
            right = f.read_text()
            f.write_text(right.replace('[In your own program]', '[Elsewhere]'))
            status, lines = self.call(usage.cmd_check)
            self.assertEqual((status, len(lines)), (1, 2))
            self.assertIn('"In your own program"', lines[0])
            f.write_text(guide.with_how(right, 'x'))
            self.assertEqual(self.call(usage.cmd_check)[0], 1)
            self.assertEqual(self.call(usage.cmd_sync, ())[0], 0)
            self.assertEqual(f.read_text(), right)

    def test_the_index_shows_a_project_as_it_is_tested(self):
        self.write('tests/a/CMakeLists.txt', 'project(a)\n')
        f = self.root / usage.INDEX
        f.write_text('<!-- example: ../tests/a/CMakeLists.txt -->\n```cmake\n```\n' +
                     f.read_text())
        self.assertIn('-->\n```cmake\nproject(a)\n```\nBefore.', self.index())
        self.assertEqual(self.call(usage.cmd_check)[0], 0)
        self.write('tests/a/CMakeLists.txt', 'project(b)\n')
        self.assertIn('usage.py index', self.call(usage.cmd_check)[1][0])
        (self.root / 'tests/a/CMakeLists.txt').unlink()
        status, lines = self.call(usage.cmd_check)
        self.assertEqual(status, 1)
        self.assertIn('libraries/USAGE.md: line 3: a code block', lines[0])

    def test_the_root_readme_shows_a_project_as_it_is_tested(self):
        self.complete()
        self.index()
        self.write('tests/a/hello.cpp', 'int main() {}\n')
        self.write('tests/a/hello.out', 'hello\n')
        f = self.root / usage.README
        shown = ('# vtr\n\n<!-- example: tests/a/hello.cpp -->\n```cpp\n%s\n```\n\n'
                 '<!-- output: tests/a/hello.out -->\n```text\nhello\n```\n\n'
                 '```sh\nmake\n```\n')
        f.write_text(shown % 'int main();')
        status, lines = self.call(usage.cmd_check)
        self.assertEqual((status, len(lines)), (1, 2))
        self.assertIn('usage: README.md: a code block is not its file', lines[0])
        self.assertEqual(self.call(usage.cmd_sync, ('x',))[0], 0)
        self.assertEqual(f.read_text(), shown % 'int main();')
        self.assertEqual(self.call(usage.cmd_sync, ())[0], 0)
        self.assertEqual(f.read_text(), shown % 'int main() {}')
        self.assertEqual(self.call(usage.cmd_check)[0], 0)
        # A command that names a script that is not there.
        f.write_text(shown.replace('make\n', 'tools/gone.sh\n') % 'int main() {}')
        status, lines = self.call(usage.cmd_check)
        self.assertEqual((status, lines[0]), (
            1, 'usage: README.md: line 14: there is no tools/gone.sh'))
        # Code that no file holds is refused; only commands may stand without one.
        f.write_text(shown % 'int main() {}' + '```cpp\nint x;\n```\n')
        for command, args in ((usage.cmd_check, ()), (usage.cmd_sync, ((),))):
            status, lines = self.call(command, *args)
            self.assertEqual(status, 1)
            self.assertIn('usage: README.md: line 17: a code block', lines[0])

    def test_sync_takes_the_names_given_and_says_what_it_cannot_do(self):
        self.complete()
        self.complete(HAL, 'z')
        self.write(X + '/examples/first.cpp', 'one\n')
        self.write(HAL + '/examples/first.cpp', 'one\n')
        self.call(usage.cmd_sync, ('z',))
        self.assertEqual((self.root / X / 'USAGE.md').read_text(), GUIDE)
        self.assertNotIn('Counts.', (self.root / HAL / 'USAGE.md').read_text())
        self.assertEqual(self.call(usage.cmd_sync, ('v',)), (2, ['usage: no guide of v']))
        (self.root / X / 'examples/first.cpp').unlink()
        status, lines = self.call(usage.cmd_sync, ())
        self.assertEqual(status, 1)
        self.assertIn('x: USAGE.md: line 11: examples/first.cpp does not exist', lines[0])
        self.assertEqual((self.root / X / 'USAGE.md').read_text(), GUIDE)

    def test_check_fails_on_a_bad_batch_list_while_the_phase_is_open(self):
        self.index()
        self.write('plan/' + plan.BATCHES, PHASE.replace('`x`', '`gone`'))
        self.assertEqual(self.call(usage.cmd_check)[0], 1)
        self.write('plan/' + plan.BATCHES, PHASE + '\nShort form: `gone`.\n')
        self.assertEqual(self.call(usage.cmd_check)[0], 1)
        (self.root / 'plan/done').mkdir()
        (self.root / 'plan' / plan.BATCHES).rename(self.root / 'plan/done' / plan.BATCHES)
        self.assertEqual(self.call(usage.cmd_check)[0], 0)


if __name__ == '__main__':
    unittest.main()
