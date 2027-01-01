"""tools/check.py: a whole tree is built only when asked for (`build --all`, `test --full`),
a large build is said first, and `test -p A,B` prints a line per preset. ctest, ninja's dry
run and the builds are mocked. Mutations: tools/tests/check_mutations.json."""
import argparse
import contextlib
import io
import json
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402
import listing  # noqa: E402

LABELLED = (['/usr/bin/python3', 'a.py'], {'LABELS': ['build-target:app']})
UNLABELLED = (['/usr/bin/python3', 'b.py'], {})
FAILS = (['/usr/bin/python3', 'c.py'], {'LABELS': ['build-target:fails']})


class Fixture(unittest.TestCase):
    TESTS = {'p': {'app': LABELLED, 'old': UNLABELLED, 'old2': UNLABELLED},
             'q': {'app': LABELLED, 'q_only': LABELLED, 'fails': FAILS}, 'r': {'r_only': LABELLED}}

    def check(self, argv, steps=0, configured=True):
        """(status, output, the builds, the (preset, test) runs) of check.py ARGV; `steps` is
        what ninja's dry run finds: a number, an error, or a list, one for each dry run."""
        builds, runs = [], []
        self.build_words = []  # what each build was given beside its preset and targets
        steps = steps if isinstance(steps, list) else [steps] * 9

        def run_one(args, preset, build_dir, name, command, props):
            runs.append((preset, name))
            failed = name == 'fails'
            print('[%s] test %s %s' % ('FAIL' if failed else 'ok', preset, name))
            return int(failed)
        out = io.StringIO()
        with patch.object(sys, 'argv', ['check.py'] + argv), \
                patch.object(check, 'configured_here', return_value=configured), \
                patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(check, 'refreshed') as self.refreshed, \
                patch.object(check, 'planned_steps', side_effect=lambda *_: steps.pop(0)), \
                patch.object(check, 'test_names', side_effect=lambda p: list(self.TESTS[p])), \
                patch.object(check, 'every_listed_test', return_value=self.TESTS), \
                patch.object(check, 'find_tests', side_effect=lambda p, names: {
                    n: self.TESTS[p][n] for n in names}), \
                patch.object(check, 'build', side_effect=lambda p, t, *more: (
                    builds.append((p, t)), self.build_words.append(more)) != ()), \
                patch.object(check.test_jobs, 'jobs', return_value=1), \
                patch.object(check.preset_runs, 'side_by_side', return_value=False), \
                patch.object(check, 'run_one_test', side_effect=run_one), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            try:
                status = check.main()
            except SystemExit as e:
                status = e.code
        return status, out.getvalue(), builds, runs


class Build(Fixture):
    def test_no_target_is_refused_with_the_command_that_builds_all(self):
        status, out, builds, _ = self.check(['build', '-p', 'p', '-k'], steps=812)
        self.assertEqual((status, builds), (2, []))
        self.assertTrue(out.startswith('[REFUSED] '), out)
        self.assertIn('(812 steps)', out)
        self.assertEqual(out.splitlines()[-1], '    tools/check.py build --all -p p -k')
        status, _, builds, _ = self.check(['build', '--all', '-p', 'p', '-k'])
        self.assertEqual((status, builds), (0, [('p', [])]))

    def test_an_unconfigured_preset_is_refused_too_and_not_configured(self):
        status, out, builds, _ = self.check(['build', '-p', 'p'], configured=False)
        self.assertEqual((status, builds), (2, []))
        self.assertIn('not configured here yet', out)

    def test_a_target_is_built(self):
        status, out, builds, _ = self.check(['build', '-p', 'p', 'a,b'])
        self.assertEqual((status, builds), (0, [('p', ['a', 'b'])]), out)

    def test_at_needs_out_and_a_target(self):
        for argv in (['--at', 'HEAD'], ['--at', 'HEAD', 'app'], ['--out', 'd', 'app'],
                     ['--at', 'HEAD', '--out', 'd'], ['--at', 'HEAD', '--out', 'd', '--all', 'a']):
            status, out, builds, _ = self.check(['build', '-p', 'p'] + argv)
            self.assertEqual((status, builds), (2, []), argv)
            self.assertIn('--at REV goes with --out DIR and at least one TARGET', out)


class WholeTree(Fixture):
    def test_up_to_300_steps_are_built_without_a_word(self):
        status, out, builds, runs = self.check(['test', '-p', 'p', 'old'], steps=300)
        self.assertEqual((status, builds, runs), (0, [('p', [])], [('p', 'old')]))
        self.assertEqual(out, '[ok] test p old\n')

    def test_301_to_600_steps_are_built_and_said_with_the_tests_that_ask_for_them(self):
        for steps in (301, 600):
            status, out, builds, _ = self.check(['test', '-p', 'p', 'app,old,old2'], steps=steps)
            self.assertEqual((status, builds), (0, [('p', [])]))
            self.assertEqual(out.splitlines()[0], '[note] p: %d build steps first, the whole '
                             'tree, for old, old2' % steps)

    def test_over_600_steps_are_refused_with_the_command_that_builds_them(self):
        argv = ['-p', 'p', 'old', 'zero window']
        status, out, builds, runs = self.check(['test'] + argv, steps=601)
        self.assertEqual((status, builds, runs), (2, [], []))
        self.assertTrue(out.startswith('[REFUSED] 1 test(s) name no build target'), out)
        self.assertIn('601 steps: old. ', out)
        self.assertEqual(out.splitlines()[-1],
                         "    tools/check.py test --full -p p old 'zero window'")
        status, out, builds, _ = self.check(['test', '--full'] + argv, steps=601)
        self.assertEqual((status, builds), (0, [('p', [])]))
        self.assertIn('[note] p: 601 build steps first', out)

    def test_a_test_with_targets_is_never_refused(self):
        status, out, builds, _ = self.check(['test', '-p', 'p', 'app'], steps=5000)
        self.assertEqual((status, builds), (0, [('p', ['app'])]))
        self.assertEqual(out.splitlines()[0], '[note] p: 5000 build steps first')

    def test_a_tree_just_configured_says_its_steps(self):
        _, out, _, _ = self.check(['test', '-p', 'p', 'app'], steps=40, configured=False)
        self.assertEqual(out.splitlines()[0], '[note] p: 40 build steps first')

    def test_cmake_runs_once_and_before_the_steps_are_counted(self):
        self.check(['test', '-p', 'p', 'old'], steps=[601])
        self.refreshed.assert_called_once_with('p')
        self.check(['test', '-p', 'p', 'old'], steps=[2], configured=False)
        self.refreshed.assert_not_called()

    def test_a_dry_run_that_fails_is_left_to_the_build(self):
        status, _, builds, _ = self.check(['test', '-p', 'p', 'old'], steps='ninja -n failed')
        self.assertEqual((status, builds), (0, [('p', [])]))


class Presets(Fixture):
    def lines(self, argv, **kwargs):
        status, out, _, runs = self.check(['test'] + argv, **kwargs)
        return status, out.splitlines(), runs

    def test_one_line_each_and_the_tests_a_preset_lacks_left_out(self):
        status, lines, runs = self.lines(['-p', 'p,q,r', 'app,q_only'])
        self.assertEqual(status, 0)
        self.assertEqual(runs, [('p', 'app'), ('q', 'app'), ('q', 'q_only')])
        # A test added since the last configure is registered before the names are read.
        self.assertEqual([c.args for c in self.refreshed.call_args_list], [('p',), ('q',), ('r',)])
        self.assertEqual([l.split(' (')[0] for l in lines], [
            '[skip] not tests of p: q_only', '[ok] p: 1 test(s)', '[ok] q: 2 test(s)',
            '[skip] not tests of r: app, q_only'])

    def test_a_failing_preset_shows_its_output_and_the_others_still_run(self):
        status, lines, runs = self.lines(['--presets', 'q,p', 'app,fails'])
        self.assertEqual((status, runs), (1, [('q', 'app'), ('q', 'fails'), ('p', 'app')]))
        self.assertIn('[FAIL] test q fails', lines)
        self.assertIn('[FAIL] q: 2 test(s)', lines[2])
        self.assertNotIn('[ok] test p app', lines)

    def test_a_test_no_preset_registers_fails(self):
        # Before anything is built or run, also where no preset is configured yet.
        for configured in (True, False):
            status, out, builds, runs = self.check(['test', '-p', 'p,q', 'app,fail'],
                                                   configured=configured)
            self.assertEqual((status, builds, runs, self.refreshed.called), (2, [], [], False))
            self.assertEqual(out.splitlines(), [
                "[FAIL] no ctest test named 'fail' in p, q; similar: fails",
                '[FAIL] nothing was run, as no preset runs such a test: fail'])
        status, lines, _ = self.lines(['-p', 'p,q', '--like', 'gone'])
        self.assertEqual((status, lines[-1]), (1, '[FAIL] on none of p, q: any test asked for'))

    def test_a_list_that_was_read_finds_what_ctest_does_not_know_yet(self):
        # The CMake files name a divided test that was added since the presets were configured.
        listed = {**self.TESTS, 'q': {**self.TESTS['q'], 'new_1': LABELLED, 'new_2': LABELLED}}
        with patch.object(check, 'every_listed_test', return_value=listed), \
                patch.object(check, 'test_names', side_effect=lambda p: list(self.TESTS[p])):
            self.assertEqual(check.unknown_before(['p', 'q'], 'app,new,new_1,gone,gone'), ['gone'])
            self.assertEqual(check.unknown_before(['p', 'q'], None), [])

    def test_a_name_is_refused_only_when_each_presets_cmake_files_were_read(self):
        listed = {**self.TESTS, 'q': {}}
        with patch.object(self, 'TESTS', listed):  # a run finds what its preset registers
            status, lines, runs = self.lines(['-p', 'p,q', 'app,gone'])
        self.assertEqual((status, runs), (1, [('p', 'app')]))
        self.assertEqual(lines[-1], '[FAIL] on none of p, q: gone')
        # It is said beside the failure of another one too.
        with patch.object(self, 'TESTS', {'p': {'fails': FAILS}, 'q': {}}):
            status, lines, _ = self.lines(['-p', 'p,q', 'fails,gone'])
        self.assertEqual((status, lines[-1]), (
            1, 'test: FAILED: p: test p fails; on none of p, q: gone'))

    def test_a_test_that_only_a_preset_not_asked_for_has_is_named(self):
        status, lines, runs = self.lines(['-p', 'p,q', 'app,r_only'])
        self.assertEqual((status, lines[-1], len(runs)), (
            0, '[skip] not run, a test of none of these presets: r_only (of r)', 2))
        status, lines, runs = self.lines(['-p', 'p,q', 'r_only'])
        self.assertEqual((status, lines[-1], runs), (1, '[FAIL] on none of p, q: r_only', []))

    def test_keep_going_lists_every_compile_error(self):
        for words, more in ((['-k'], (True,)), ([], ())):
            _, _, builds, _ = self.check(['test', '-p', 'p', *words, 'app'])
            self.assertEqual(builds, [('p', ['app'])])
            self.assertEqual(self.build_words, [more])

    def test_like_may_match_on_one_preset_only(self):
        status, lines, runs = self.lines(['-p', 'p,q', '--like', 'q_o'])
        self.assertEqual((status, runs), (0, [('q', 'q_only')]), lines)

    def test_a_refusal_is_2_unless_a_test_failed(self):
        status, lines, runs = self.lines(['-p', 'p,q', 'old,app'], steps=[700, 0])
        self.assertEqual((status, runs), (2, [('q', 'app')]))
        self.assertTrue(any(l.startswith('[REFUSED] ') for l in lines))
        self.assertFalse(any('[ok] p' in l or '[FAIL]' in l for l in lines), lines)
        self.assertEqual(self.lines(['-p', 'p,q', 'old,fails'], steps=[700, 0])[0], 1)

    def test_no_os_names_the_five(self):
        with patch.object(check, 'test_presets', return_value=0) as presets:
            self.lines(['-p', 'no-os,p,kvm-x86_64', 'app'])
        self.assertEqual(presets.call_args.args[1], [
            'kvm-x86_64', 'qemu-aarch64', 'qemu-aarch64-kernel', 'qemu-cortex-m',
            'qemu-riscv32', 'p'])
        self.assertEqual(self.lines(['-p', ',', 'app'])[0], 2)

    def test_before_is_for_one_preset(self):
        status, lines, runs = self.lines(['-p', 'p,q', '--repeat', '2', '--before', 'd', 'app'])
        self.assertEqual((status, runs), (2, []), lines)


class Refresh(unittest.TestCase):
    def test_it_builds_only_the_ninja_files(self):
        with patch.object(check, 'run', return_value=(0, '', 0.0)) as run, \
                patch.object(check, 'log_path', side_effect=lambda n: n):
            self.assertTrue(check.refreshed('p'))
        run.assert_called_once_with(['cmake', '--build', '--preset', 'p', '--target',
                                     'build.ninja'], 'p-refresh')


class Marks(unittest.TestCase):
    def test_a_test_that_builds_an_image_or_the_tree_is_marked(self):
        build = check.ROOT + '/build/p/'

        def test(name, command, *labels):
            return {'name': name, 'command': command,
                    'properties': [{'name': 'LABELS', 'value': list(labels)}]}
        listed = json.dumps({'tests': [
            test('unit', [build + 'unit']), test('tree', ['python3', 'x.py']),
            test('boot', ['python3', 'q.py', '--image', build + 'a.img'], 'build-target:a'),
            test('source', ['python3', 'a.img'], 'build-nothing'), {'name': 'unbuilt'}]})
        done = subprocess.CompletedProcess([], 0, listed, '')
        with patch.object(listing.subprocess, 'run', return_value=done), \
                patch.object(check, 'configured_here', return_value=True):
            self.assertEqual(listing.test_marks('p'), {
                'tree': '  (builds the whole tree: it names no target)',
                'boot': '  (builds an image)'})
        with patch.object(check, 'configured_here', return_value=False):
            self.assertEqual(listing.test_marks('p'), {})


class SlowTest(unittest.TestCase):
    def test_a_passing_or_failing_test_of_a_minute_is_marked(self):
        def said(got, secs):
            out = io.StringIO()
            args = argparse.Namespace(filter=None)
            with contextlib.redirect_stdout(out), \
                    patch.object(check, 'keep_failed', side_effect=lambda log: log):
                check.report_test(args, 'linux-asan', 'x_test', 'test x', got, int(got == 'fail'),
                                  '', secs, '/log')
            return out.getvalue()
        for got in ('ok', 'fail'):
            self.assertIn('[note] over a minute, which is a defect to fix (shrink or split it): '
                          'linux-asan x_test 75 s\n', said(got, 75.2))
            self.assertNotIn('over a minute', said(got, 59.9))


class TidyOnly(unittest.TestCase):
    """The lint of a gate whose precheck passed: clang-tidy, and nothing that it did."""

    def test_only_clang_tidy_runs(self):
        for found, status in ((0, 0), (1, 1)):
            args = argparse.Namespace(files=['libraries/core/core/src/a.cpp', 'tools/x.py'],
                                      all=False, base=None, fix=True, tidy_only=True)
            with patch.object(check, 'run', side_effect=AssertionError), \
                    patch.object(check, 'lint_source', side_effect=AssertionError), \
                    patch.object(check, 'named_sources', side_effect=lambda f: f), \
                    patch.object(check, 'check_touched_specs', side_effect=AssertionError), \
                    patch.object(check, 'lint_python', side_effect=AssertionError), \
                    patch.object(check, 'tidy_units', side_effect=lambda f: f), \
                    patch.object(check, 'ensure_configured', return_value=True), \
                    patch.object(check, 'run_parallel', return_value=(found, '', 0.0)) as tidy, \
                    patch.object(check, 'build', return_value=True), \
                    contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(check.cmd_lint(args), status)
            self.assertEqual(tidy.call_args.args[1], ['libraries/core/core/src/a.cpp'])


if __name__ == '__main__':
    unittest.main()
