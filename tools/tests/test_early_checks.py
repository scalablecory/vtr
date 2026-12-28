"""tools/early_checks.py: what `check.py precheck` looks at beside the checks that a gate makes with
the same function, and what it says that it left."""
import contextlib
import io
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402
import early_checks  # noqa: E402
import gate  # noqa: E402

TCP = 'libraries/net/tcp'
DIRS = {'tcp': TCP, 'app': 'examples/app', 'uring': 'hal/linux/uring'}


def quiet(function, *args):
    """(what the function returned, what it printed)"""
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        return function(*args), out.getvalue()


class SideBySide(unittest.TestCase):
    def test_each_runs_and_the_failed_ones_are_named_in_their_order(self):
        with tempfile.TemporaryDirectory() as logs, patch.object(check, 'LOGS', logs):
            told, out = quiet(early_checks.side_by_side, [
                ('slow', ['-c', 'import time; time.sleep(0.2); print("late"); exit(3)']),
                ('good', ['-c', 'print("fine")']),
                ('bad', ['-c', 'print("early"); exit(1)'])])
            self.assertEqual(out, '')  # what runs meanwhile prints lines of its own
            failed, out = quiet(told)
        self.assertEqual(failed, ['slow', 'bad'])
        for line in ('[FAIL] precheck slow', '    late\n', '[ok] precheck good',
                     '[FAIL] precheck bad', '    early\n'):
            self.assertIn(line, out)


class Deps(unittest.TestCase):
    def labels(self, *changed):
        looked = early_checks.Looked()
        ran = [label for label, _ in early_checks.of_deps(set(changed), looked)]
        nothing = [label for label, _ in looked.nothing]
        self.assertEqual(sorted(ran + nothing), sorted(d[0] for d in early_checks.DEPS))
        return ran

    def test_those_that_read_a_changed_file_run_and_the_others_are_named(self):
        self.assertEqual(self.labels(), [])
        self.assertEqual(self.labels('plan/tools.md'), [])
        self.assertEqual(self.labels(TCP + '/USAGE.md'), ['usage guides'])
        self.assertEqual(self.labels(TCP + '/CMakeLists.txt'), [
            'usage guides', 'boards', 'exception flags', 'dependencies', 'test labels',
            'test names'])
        self.assertEqual(self.labels(TCP + '/src/a.cpp'), [
            'boards', 'test cases that matrices quote', 'whole-tree source checks',
            'dependencies'])

    def test_all_run_when_git_cannot_tell_what_changed(self):
        self.assertEqual(len(early_checks.of_deps(None, early_checks.Looked())),
                         len(early_checks.DEPS))

    def test_what_is_left_to_another_call_are_checks_of_these(self):
        named = [d[0] for d in early_checks.FIRST + early_checks.DEPS]
        self.assertLessEqual({*early_checks.TREE, early_checks.GUIDES}, set(named))

    def test_each_is_a_check_of_the_deps_stage(self):
        stage = (Path(check.ROOT) / 'tools/ci.sh').read_text(encoding='utf-8')
        for _, cmd, *_ in early_checks.FIRST + early_checks.DEPS:
            self.assertIn('python3 ' + ' '.join(cmd), stage)


class Tidy(unittest.TestCase):
    def tidy(self, units, others=0, jobs=1, ok=True):
        looked, read = early_checks.Looked(), []
        ages = {u: i for i, u in enumerate(units)}  # the last was written last
        with patch.object(check, 'lint_tidy', side_effect=lambda files: read.append(files) or ok), \
                patch.object(early_checks.processors, 'tidy_jobs', return_value=jobs), \
                patch.object(early_checks, 'written', side_effect=ages.get):
            passed = early_checks.tidy(units, others, looked)
        return passed, read, looked

    def test_the_changed_sources_are_read_and_a_finding_fails(self):
        passed, read, looked = self.tidy(['a.cpp', 'b.cpp'])
        self.assertEqual((passed, read, looked.left, looked.nothing),
                         (True, [['a.cpp', 'b.cpp']], [], []))
        self.assertFalse(self.tidy(['a.cpp'], ok=False)[0])

    def test_no_more_than_fit_in_the_time_the_newest_and_the_rest_is_named(self):
        units = ['%02d.cpp' % i for i in range(45)]
        _, read, looked = self.tidy(units, others=3, jobs=2)
        self.assertEqual(read, [units[5:]])
        self.assertEqual(looked.left, ['clang-tidy of 8 more .cpp files (5 of them changed): '
                                       'tools/check.py lint --changed'])

    def test_without_a_changed_source_it_does_not_say_ok(self):
        passed, read, looked = self.tidy([], others=3)
        self.assertEqual((passed, read, looked.nothing), (
            True, [], [('clang-tidy', 'no changed .cpp of a library or driver')]))
        self.assertEqual(looked.left, ['clang-tidy of 3 more .cpp files (of components with a '
                                       'changed header): tools/check.py lint --changed'])

    def test_without_the_tool_it_fails_and_says_so(self):
        with patch.object(check, 'absent_here', return_value=False), \
                patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(check, 'build', return_value=True), \
                patch.object(check, 'embedded', return_value=[]), \
                patch.object(check.shutil, 'which', return_value=None):
            ok, out = quiet(check.lint_tidy, [TCP + '/src/a.cpp'])
        self.assertEqual((ok, out), (False, '[FAIL] tidy: clang-tidy-20 is not installed\n'))


class Frames(unittest.TestCase):
    """Components `a` and `b`, whose frame tests are `a_frames` and `b_frames`; `a_test` is none."""

    def frames(self, names, steps=0, configured=early_checks.FRAMES_PRESETS, fails=(),
               lists=True, command='tools/frames/frames.py'):
        looked, self.ran = early_checks.Looked(), []

        def infos(preset, tests):
            return {t: (['python3', command if t.endswith('_frames') else 'x.py',
                         '%s/lib/%s/tests/f.json' % (check.ROOT, t.split('_')[0])], {'of': t})
                    for t in tests}

        def script(label, cmd):
            self.ran.append((cmd[-1], cmd[3]))
            return cmd[-1] not in fails
        with patch.object(check, 'configured_here', side_effect=lambda p: p in configured), \
                patch.object(check, 'refreshed', return_value=lists != 'cmake'), \
                patch.object(check, 'test_names', return_value=[
                    'a_frames', 'a_test', 'aa_frames', 'b_frames'] if lists is True else []), \
                patch.object(check, 'ctest_infos', side_effect=infos), \
                patch.object(check, 'test_build_targets', side_effect=lambda c, props, d: {
                    props['of']} if steps is not None else None), \
                patch.object(check, 'planned_steps', side_effect=lambda d, targets: (
                    steps * len(targets) if isinstance(steps, int) else steps)), \
                patch.object(gate, 'gate_script', side_effect=script):
            passed, self.out = quiet(early_checks.frames, names, {n: 'lib/' + n for n in names},
                                     looked)
        return passed, looked

    def test_the_frame_tests_of_each_run_on_both_presets(self):
        passed, looked = self.frames(['a', 'b'])
        self.assertEqual((passed, self.ran, looked.left, looked.nothing), (
            True, [('linux-gcc', 'a_frames,b_frames'), ('linux-clang', 'a_frames,b_frames')],
            [], []))

    def test_one_over_its_budget_fails_and_the_other_preset_still_runs(self):
        self.assertFalse(self.frames(['a'], fails=['linux-gcc'])[0])
        self.assertEqual(len(self.ran), 2)
        self.assertFalse(self.frames(['a'], fails=['linux-clang'])[0])

    def test_a_program_that_is_far_from_built_is_named_and_not_judged(self):
        passed, looked = self.frames(['a'], steps=early_checks.FRAMES_STEPS + 1)
        self.assertEqual((passed, self.ran), (True, []))
        self.assertEqual(looked.left, [
            'coroutine frames whose program is not built: tools/check.py test -p %s a_frames' % p
            for p in early_checks.FRAMES_PRESETS])
        self.assertEqual(looked.nothing, [])

    def test_the_steps_are_counted_for_all_together(self):
        _, looked = self.frames(['a', 'b'], steps=early_checks.FRAMES_STEPS // 2)
        self.assertEqual(self.ran, [('linux-gcc', 'a_frames,b_frames')])
        self.assertEqual([x.rsplit(' ', 2)[1:] for x in looked.left],
                         [['linux-clang', 'a_frames,b_frames']])
        _, looked = self.frames(['a', 'b'], steps=early_checks.FRAMES_STEPS // 2 + 1)
        self.assertEqual(self.ran, [('linux-gcc', 'a_frames')])
        self.assertEqual([x.rsplit(' ', 2)[1:] for x in looked.left],
                         [['linux-gcc', 'b_frames'], ['linux-clang', 'a_frames,b_frames']])

    def test_what_stops_ninja_is_the_build_s_to_report(self):
        self.frames(['a'], steps='ninja -n failed: x')
        self.assertEqual(len(self.ran), 2)

    def test_a_test_that_names_no_target_is_named_and_not_judged(self):
        passed, looked = self.frames(['a'], steps=None)
        self.assertEqual((passed, self.ran, len(looked.left)), (True, [], 2))

    def test_a_preset_that_is_not_configured_is_named(self):
        passed, looked = self.frames(['a'], configured=['linux-gcc'])
        self.assertEqual((passed, self.ran), (True, [('linux-gcc', 'a_frames')]))
        self.assertIn('tools/check.py gate a --presets linux-clang --only tests', looked.left[0])

    def test_none_to_run_is_said_and_no_list_fails(self):
        for how in ({'names': ['none']}, {'names': ['a'], 'command': 'tools/other.py'}):
            passed, looked = self.frames(**how)
            self.assertEqual((passed, self.ran, [n for n, _ in looked.nothing]), (
                True, [], ['coroutine frames']))
        for why in ('cmake', 'ctest'):
            passed, looked = self.frames(['a'], lists=why)
            self.assertEqual((passed, looked.nothing), (False, []))
            self.assertIn('[FAIL] coroutine frames: which tests linux-gcc has cannot be told',
                          self.out)


class Left(unittest.TestCase):
    def left(self, names, *changed, looked=None):
        with patch.object(gate, 'standalone_inputs', return_value=set()), \
                patch.object(gate.gate_checks, 'new_headers', side_effect=lambda n, d, c: [
                    f for f in c if 'new' in f]):
            return early_checks.left_lines(names, DIRS, set(changed),
                                           looked or early_checks.Looked())

    def steps(self, *args):
        return [line.rsplit(' ', 1)[1] for line in self.left(*args)]

    def test_every_step_of_a_gate_is_made_here_or_has_its_line(self):
        self.assertEqual(sorted([*early_checks.WHOLE, *early_checks.LEFT]),
                         sorted(gate.GATE_STEPS))
        self.assertLessEqual(set(early_checks.GATED.values()), set(gate.GATE_STEPS))

    def test_only_what_the_change_needs_is_named(self):
        self.assertEqual(self.steps(['tcp'], 'a.md'), ['deps', 'tests'])
        self.assertEqual(self.steps(['tcp'], TCP + '/tests/a.cpp'), ['deps', 'tests', 'standalone'])
        self.assertEqual(self.steps(['tcp'], TCP + '/src/a.cpp'),
                         ['deps', 'tests', 'standalone', 'sizes', 'users', 'probe'])
        self.assertEqual(self.steps(['tcp'], TCP + '/include/vtr/testing/new.hpp'),
                         ['deps', 'tests', 'standalone', 'consumer', 'models', 'sizes', 'users',
                          'probe'])
        self.assertEqual(self.steps(['tcp'], TCP + '/examples/a.cpp'),
                         ['deps', 'tests', 'standalone', 'careless'])

    def test_a_component_that_no_image_links_has_no_probe(self):
        self.assertNotIn('probe', self.steps(['uring'], 'hal/linux/uring/src/a.cpp'))
        self.assertNotIn('probe', self.steps(['app'], 'examples/app/src/a.cpp'))

    def test_each_line_ends_with_its_command_and_what_was_left_comes_first(self):
        looked = early_checks.Looked()
        looked.left.append('x: y')
        lines = self.left(['tcp', 'uring'], 'a.md', looked=looked)
        self.assertEqual(lines, [
            'x: y', 'the tool tests and every mutation spec: tools/ci.sh deps',
            'the tests: tools/check.py gate tcp,uring --only tests'])

    def test_all_are_named_when_git_cannot_tell(self):
        lines = early_checks.left_lines(['tcp'], DIRS, None, early_checks.Looked())
        self.assertEqual(len(lines), len(early_checks.LEFT) - 1)  # lint's come from tidy()


class Written(unittest.TestCase):
    def test_a_file_that_is_gone_is_the_oldest(self):
        with tempfile.TemporaryDirectory() as root, patch.object(check, 'ROOT', root):
            Path(root, 'a').write_text('')
            os.utime(Path(root, 'a'), (7, 7))
            self.assertEqual((early_checks.written('a'), early_checks.written('b')), (7, 0))


if __name__ == '__main__':
    unittest.main()
