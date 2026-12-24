"""tools/ci/run.py: what a preset stage builds for its selection, the interop runner's
refusal of an all-skipped run, and the outer tier's tidy of what changed. Every program
the stages run is faked; the fixture tree is a temporary directory.
Mutations: tools/tests/ci_run_mutations.json."""
import contextlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import types
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
_spec = importlib.util.spec_from_file_location('ci_run_select_subject', ROOT / 'tools/ci/run.py')
run = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(run)


def test_json(*tests):
    """ctest --show-only=json-v1 of TESTS: (name, labels, command)."""
    return json.dumps({'tests': [
        {'name': n, 'command': cmd, 'properties': [{'name': 'LABELS', 'value': labels}]}
        for n, labels, cmd in tests]})


class Fixture(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = os.path.realpath(tmp.name)
        self.bdir = os.path.join(self.root, 'build', 'kvm-x86_64')
        os.makedirs(self.bdir)
        Path(self.bdir, 'build.ninja').write_text('')
        self.ctest = test_json()
        self.cmds = []  # what run_cmd was given
        self.captured = []  # what run_capture was given
        stack = contextlib.ExitStack()
        self.addCleanup(stack.close)
        for name, value in (('ROOT', self.root), ('STATE', self.root + '/state'),
                            ('LOGS', self.root + '/logs'), ('RUN', 'fixture-run'),
                            ('run_cmd', self.run_cmd), ('run_capture', self.capture)):
            stack.enter_context(patch.object(run, name, value))
        stack.enter_context(patch.object(run.subprocess, 'run', self.fake_run))

    def run_cmd(self, cmd, log, timeout, cwd=None, env=None):
        self.cmds.append(cmd)
        return 0, False

    def capture(self, cmd, dl, cwd=None):
        self.captured.append(cmd)
        return True, ''

    def fake_run(self, cmd, **kwargs):
        if cmd[0] == 'ctest':
            return subprocess.CompletedProcess(cmd, 0, self.ctest, '')
        return subprocess.CompletedProcess(cmd, 0, '', '')


class Targets(Fixture):
    """A preset outside WHOLE_TREE builds what its selected tests name."""

    def test_the_selected_tests_targets_are_built_and_nothing_else(self):
        self.ctest = test_json(
            ('a_test', ['build-target:a_test'], [self.bdir + '/vtr/a/a_test']),
            ('img_qemu', ['qemu', 'build-target:img', 'build-target:helper'],
             ['/usr/bin/python3', self.root + '/tools/run.py']),
            ('unbuilt_test', [], [self.bdir + '/vtr/b/b_test']),  # the program it runs
            ('refused', ['build-nothing'], ['/usr/bin/true']))
        r = run.stage_build('kvm-x86_64', run.Deadline(600), False, select=['-LE', '^long$'])
        self.assertIsNone(r)
        self.assertEqual(self.cmds[-1], ['cmake', '--build', '--preset', 'kvm-x86_64',
                                         '--target', 'a_test', 'b_test', 'helper', 'img'])
        # Configured from the preset, and up to date, before the list is read.
        self.assertEqual(self.cmds[0], ['cmake', '--preset', 'kvm-x86_64'])
        self.assertEqual(self.cmds[1][-2:], ['--target', 'build.ninja'])

    def test_a_test_that_names_nothing_to_build_fails_the_stage(self):
        self.ctest = test_json(('a_test', ['build-target:a_test'], []),
                               ('script_netns', ['netns'], ['/usr/bin/python3', 'x.py']))
        r = run.stage_build('kvm-x86_64', run.Deadline(600), False, select=[])
        self.assertEqual(r.state, 'FAIL')
        self.assertIn('1 selected tests name no target to build', r.note)
        self.assertIn('script_netns', r.note)
        self.assertFalse(any('a_test' in c for c in self.cmds))  # nothing built
        self.assertEqual(run.stage_build('kvm-x86_64', run.Deadline(0), True, select=[]),
                         '1 tests name no target to build')

    def test_linux_gcc_and_a_stage_with_no_selection_build_the_whole_tree(self):
        os.makedirs(os.path.join(self.root, 'build', 'linux-gcc'))
        Path(self.root, 'build', 'linux-gcc', 'build.ninja').write_text('')
        self.ctest = test_json(('a_test', ['build-target:a_test'], []))
        run.stage_build('linux-gcc', run.Deadline(600), False, select=['-LE', '^long$'])
        run.stage_build('kvm-x86_64', run.Deadline(600), False)
        self.assertEqual(self.cmds, [['cmake', '--preset', 'linux-gcc'],
                                     ['cmake', '--build', '--preset', 'linux-gcc'],
                                     ['cmake', '--preset', 'kvm-x86_64'],
                                     ['cmake', '--build', '--preset', 'kvm-x86_64']])


class Interop(Fixture):
    """stage_preset(must_run=True) over a fixture junit report."""

    def setUp(self):
        super().setUp()
        self.units = [('case_1', 'f1'), ('case_2', 'f2')]
        self.statuses = {}  # test: junit status ('run', 'notrun')
        for name, value in (('stage_build', lambda *a, **k: None),
                            ('test_units', lambda preset, select: self.units),
                            ('run_cmd', self.ctest_run)):
            p = patch.object(run, name, value)
            p.start()
            self.addCleanup(p.stop)
        p = patch.object(run.scope, 'evidence', lambda *a: None)
        p.start()
        self.addCleanup(p.stop)

    def ctest_run(self, cmd, log, timeout, cwd=None, env=None):
        junit = cmd[cmd.index('--output-junit') + 1]
        names = Path(cmd[cmd.index('--tests-from-file') + 1]).read_text().split()
        cases = ''.join('<testcase name="%s" status="%s"/>' % (n, self.statuses[n])
                        for n in names)
        Path(junit).write_text('<testsuite>%s</testsuite>' % cases)
        return 0, False

    def stage(self, dry=False):
        r = run.stage_preset('linux-gcc', [], run.Deadline(600), dry, must_run=True)
        return r if dry else run.as_result(r)

    def test_a_run_in_which_every_case_skipped_fails(self):
        self.statuses = {'case_1': 'notrun', 'case_2': 'notrun'}
        r = self.stage()
        self.assertEqual(r.state, 'FAIL')
        self.assertIn('no case ran: all 2 tests skipped (case_1, case_2)', r.note)
        # Recorded as skipped, unchanged, it fails again rather than pass as clean.
        r = self.stage()
        self.assertEqual((r.state, r.note[:12]), ('FAIL', 'no case ran:'))
        self.assertEqual(self.stage(dry=True), 'no case ran: all 2 tests skipped')

    def test_some_skipped_and_the_rest_passed_passes_naming_the_skips(self):
        self.statuses = {'case_1': 'run', 'case_2': 'notrun'}
        r = self.stage()
        self.assertEqual((r.state, r.note), ('ok', '2 of 2 tests run, 1 passed, 1 skipped '
                                                   '(case_2)'))
        r = self.stage()
        self.assertEqual((r.state, r.note), ('clean', '2 tests unchanged; skipped: case_2'))

    def test_an_ordinary_preset_stage_still_passes_all_skipped(self):
        self.statuses = {'case_1': 'notrun', 'case_2': 'notrun'}
        r = run.as_result(run.stage_preset('linux-gcc', [], run.Deadline(600), False))
        self.assertEqual(r.state, 'ok')


class TidyChanged(Fixture):
    """stage_tidy_changed: the changed sources, and one includer per changed header."""

    def setUp(self):
        super().setUp()
        self.changed = []
        self.includes = {}  # source (repository-relative): headers (repository-relative)
        for rel in ('libraries/a/src/a.cpp', 'libraries/a/src/b.cpp', 'libraries/a/src/c.cpp',
                    'libraries/a/include/a.hpp', 'libraries/a/include/b.hpp',
                    'libraries/a/include/lone.hpp'):
            Path(self.root, rel).parent.mkdir(parents=True, exist_ok=True)
            Path(self.root, rel).write_text('')
        clang = os.path.join(self.root, 'build', 'linux-clang')
        os.makedirs(clang)
        Path(clang, 'build.ninja').write_text('')
        Path(clang, 'compile_commands.json').write_text(json.dumps(
            [{'directory': clang, 'file': os.path.join(self.root, s)}
             for s in ('libraries/a/src/a.cpp', 'libraries/a/src/b.cpp',
                       'libraries/a/src/c.cpp')]))
        check = types.SimpleNamespace(TIDY_CROSS={}, TIDY_MACHINE={},
                                      absent_here=lambda p: False)
        for p in (patch.object(run, 'tidy_sources', lambda: ['libraries/a/src/a.cpp',
                                                            'libraries/a/src/b.cpp',
                                                            'libraries/a/src/c.cpp']),
                  patch.object(run, 'changed_since', lambda base: self.changed),
                  patch.object(run, 'tidy_base', lambda ledger: ('abc', 'the fixture')),
                  patch.object(run, 'object_headers', self.object_headers),
                  patch.object(run, 'cross_tidy_args', lambda preset: []),
                  patch.object(run, 'record_tidy_base', self.recorded),
                  patch.dict(sys.modules, {'check': check})):
            p.start()
            self.addCleanup(p.stop)
        self.bases = 0

    def recorded(self, ledger):
        self.bases += 1

    def object_headers(self, bdir):
        return {os.path.join(self.root, s): {os.path.join(self.root, h) for h in hs}
                for s, hs in self.includes.items()}

    def tidied(self):
        return sorted(c[4] for c in self.captured if c[0] == 'clang-tidy-20')

    def test_a_changed_source_and_one_includer_of_each_changed_header_are_tidied(self):
        self.changed = ['libraries/a/src/c.cpp', 'libraries/a/include/a.hpp',
                        'libraries/a/include/b.hpp', 'README.md']
        self.includes = {'libraries/a/src/a.cpp': ['libraries/a/include/a.hpp'],
                         'libraries/a/src/b.cpp': ['libraries/a/include/a.hpp',
                                                   'libraries/a/include/b.hpp']}
        r = run.as_result(run.stage_tidy_changed(run.Deadline(600), False))
        self.assertEqual(r.state, 'ok', r.note)
        # b.cpp includes both headers; a.cpp, which includes one of them, is not tidied.
        self.assertEqual(self.tidied(), ['libraries/a/src/b.cpp', 'libraries/a/src/c.cpp'])
        self.assertIn('4 changed since abc (the fixture): 1 sources, 1 for 2 changed headers',
                      r.note)
        self.assertEqual(self.bases, 1)

    def test_a_header_no_source_includes_is_said(self):
        self.changed = ['libraries/a/include/lone.hpp']
        r = run.as_result(run.stage_tidy_changed(run.Deadline(600), False))
        self.assertEqual((r.state, self.tidied()), ('clean', []))
        self.assertIn('1 headers no tidied source includes', r.note)

    def test_a_failed_tidy_leaves_the_base_where_it_was(self):
        self.changed = ['libraries/a/src/a.cpp']
        with patch.object(run, 'run_capture', lambda cmd, dl, cwd=None: (False, 'warning: x')):
            r = run.as_result(run.stage_tidy_changed(run.Deadline(600), False))
        self.assertEqual(r.state, 'FAIL')
        self.assertEqual(self.bases, 0)

    def test_nothing_changed_is_clean(self):
        self.assertEqual(run.stage_tidy_changed(run.Deadline(0), True), 0)


class Tiers(unittest.TestCase):
    """Outer runs one compiler; the last line runs every stage (the owner, 2026-12-23)."""

    def test_outer_builds_and_tests_linux_gcc_alone(self):
        presets = [s for s in run.OUTER if s in dict(run.PRESETS)]
        self.assertEqual(presets, ['linux-gcc'])
        self.assertIn('tidy-changed', run.OUTER)
        self.assertNotIn('tidy', run.OUTER)

    def test_the_last_line_holds_every_other_stage_and_the_full_tidy(self):
        self.assertEqual(set(run.LAST_LINE), set(run.STAGES) - {'tidy-changed'})
        # The full tidy reads the image presets' trees: it comes after them.
        for p in ('linux-clang', 'kvm-x86_64', 'qemu-riscv32'):
            self.assertLess(run.LAST_LINE.index(p), run.LAST_LINE.index('tidy'))

    def test_the_interop_runner_stage_requires_a_case_to_run(self):
        seen = []
        with patch.object(run, 'stage_preset', lambda *a, **k: seen.append(k) or 0):
            run.STAGES['interop-runner'](run.Deadline(0), True)
        self.assertEqual(seen, [{'must_run': True}])


class Bases(unittest.TestCase):
    def test_cover_headers_takes_the_fewest_includers(self):
        chosen, left = run.cover_headers({'h1', 'h2', 'h3', 'h4'},
                                         {'a': {'h1'}, 'b': {'h1', 'h2', 'h3'}, 'c': {'h3'}})
        self.assertEqual((chosen, left), (['b'], ['h4']))

    def test_the_base_is_the_newest_completed_tidy_else_the_merge_base(self):
        ledger = types.SimpleNamespace(
            data={run.TIDY_BASES: [{'commit': 'old', 'run': 'r1'}, {'commit': 'new', 'run': 'r2'}]},
            counts=lambda b: b['run'] == 'r1')
        answers = {('cat-file', '-e', 'old^{commit}'): '', ('cat-file', '-e', 'new^{commit}'): '',
                   ('rev-parse', 'HEAD'): 'head',
                   ('merge-base', 'HEAD', 'main'): 'mb', ('rev-parse', 'HEAD^1'): 'parent'}
        with patch.object(run, 'git_out', lambda *a: answers.get(a)):
            self.assertEqual(run.tidy_base(ledger), ('old', 'the last completed tidy'))
            ledger.data = {}
            self.assertEqual(run.tidy_base(ledger), ('mb', "the branch's merge base with main"))
            answers[('merge-base', 'HEAD', 'main')] = 'head'
            self.assertEqual(run.tidy_base(ledger), ('parent', "HEAD's first parent"))


if __name__ == '__main__':
    unittest.main()
