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
from ci.history import record  # noqa: E402  run.py found the directory of tools/
LABELLED = run.labelled  # the real one, which QemuTimeouts patches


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

    def test_named_targets_are_built_and_nothing_else(self):
        """The fuzz stage's: a function of the configured tree, read after the configure."""
        bdir = os.path.join(self.root, 'build', 'linux-fuzz')
        os.makedirs(bdir)
        Path(bdir, 'build.ninja').write_text('')
        names = []
        named = lambda: list(names)  # noqa: E731
        ninja = []
        real_run = self.fake_run
        def fake_run(cmd, **kwargs):
            if cmd[0] == 'ninja':
                ninja.append(cmd)
            if cmd[0] == 'cmake' and cmd[1] == '--preset':
                names[:] = ['p_fuzz', 'q_fuzz']  # the configure writes the sidecars
            return real_run(cmd, **kwargs)
        def run_cmd(cmd, log, timeout, cwd=None, env=None):
            fake_run(cmd)
            return self.run_cmd(cmd, log, timeout)
        with patch.object(run.subprocess, 'run', fake_run), patch.object(run, 'run_cmd', run_cmd):
            self.assertEqual(run.stage_build('linux-fuzz', run.Deadline(600), True,
                                             named=named), None)  # nothing named yet
            self.assertIsNone(run.stage_build('linux-fuzz', run.Deadline(600), False,
                                              named=named))
            self.assertEqual(self.cmds, [['cmake', '--preset', 'linux-fuzz'],
                                         ['cmake', '--build', '--preset', 'linux-fuzz',
                                          '--target', 'p_fuzz', 'q_fuzz']])
            self.assertEqual(run.stage_build('linux-fuzz', run.Deadline(600), True,
                                             named=named), 'build out of date')
        self.assertEqual(ninja, [['ninja', '-C', bdir, '-n', 'p_fuzz', 'q_fuzz']])
        names[:] = []
        self.cmds.clear()
        self.assertIsNone(run.stage_build('linux-fuzz', run.Deadline(600), False, named=named))
        self.assertEqual(self.cmds, [['cmake', '--preset', 'linux-fuzz']])

    def test_a_build_forgets_cached_stats_so_later_fingerprints_see_new_programs(self):
        binary = Path(self.bdir, 'vtr', 'a', 'a_test')
        binary.parent.mkdir(parents=True)
        binary.write_text('old')
        real = self.run_cmd
        def run_cmd(cmd, log, timeout, cwd=None, env=None):
            if '--build' in cmd:
                binary.write_text('rebuilt')  # the build relinked it
            return real(cmd, log, timeout)
        with patch.dict(run._stat_cache, clear=True), \
                patch.object(run, 'run_cmd', run_cmd):
            before = run.stat_of(str(binary))
            self.assertIsNone(run.stage_build('kvm-x86_64', run.Deadline(600), False,
                                              select=['-LE', '^long$']))
            self.assertNotEqual(before, run.stat_of(str(binary)))


class Junit(Fixture):
    """stage_preset over a fixture junit report."""

    def setUp(self):
        super().setUp()
        self.units = [('case_1', 'f1'), ('case_2', 'f2')]
        self.statuses = {}  # test: junit status ('run', 'notrun')
        self.said, self.order = {}, []  # {test: its output}, what ran
        for name, value in (('stage_build', lambda *a, **k: None),
                            ('test_units', lambda preset, select, only=None: self.units),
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
        cases = ''.join('<testcase name="%s" status="%s"><system-out>%s</system-out></testcase>' % (
            n, self.statuses[n], self.said.get(n, '')) for n in names)
        Path(junit).write_text('<testsuite>%s</testsuite>' % cases)
        self.order.append('ctest')
        return 0, False


class Interop(Junit):
    """stage_preset(must_run=True): the interop runner's refusal of an all-skipped run."""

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

    def test_one_that_skipped_a_case_and_ended_with_0_is_skipped(self):
        self.statuses = {'case_1': 'run', 'case_2': 'run'}
        self.said = {'case_1': '3 test(s), 0 failed', 'case_2': '3 test(s), 0 failed, 1 skipped'}
        self.assertEqual(self.stage().note, '2 of 2 tests run, 1 passed, 1 skipped (case_2)')
        self.assertEqual(self.stage().note, '2 tests unchanged; skipped: case_2')

    def test_what_the_tests_run_on_is_read_before_them(self):
        self.statuses = {'case_1': 'run', 'case_2': 'run'}
        with patch.object(record, 'begin', lambda root, preset: self.order.append(preset)), \
                patch.object(record, 'from_junit', lambda *a: self.order.append('recorded')):
            self.stage()
        self.assertEqual(self.order, ['linux-gcc', 'ctest', 'recorded'])

    def test_a_changed_components_selection_keeps_the_whole_tree_s_evidence(self):
        self.statuses = {'case_1': 'run', 'case_2': 'run'}
        seen = []
        with patch.object(run.scope, 'evidence', lambda base, preset, names: seen.append(preset)):
            run.stage_preset('linux-gcc', [], run.Deadline(600), False, only={'case_1'})
            run.stage_preset('linux-gcc', [], run.Deadline(600), False)
            # A last-line scope is the preset's own selection, not outer's changed one.
            run.stage_preset('linux-clang', [], run.Deadline(600), False, only={'case_1'},
                             tag='linux-clang')
        self.assertEqual(seen, ['linux-gcc-changed', 'linux-gcc', 'linux-clang'])

    def test_an_ordinary_preset_stage_still_passes_all_skipped(self):
        self.statuses = {'case_1': 'notrun', 'case_2': 'notrun'}
        r = run.as_result(run.stage_preset('linux-gcc', [], run.Deadline(600), False))
        self.assertEqual(r.state, 'ok')


class QemuTimeouts(Junit):
    """stage_preset runs a QEMU test that timed out beside the others again alone."""

    def setUp(self):
        super().setUp()
        self.units = [('boot_a', 'f1'), ('boot_b', 'f2'), ('unit', 'f3')]
        self.qemu = {'boot_a', 'boot_b'}
        self.failures = {}  # test: junit failure message in the run of them all
        self.alone = {}  # test: (exit status, timed out) when it runs alone
        self.ran_alone = []
        p = patch.object(run, 'labelled', lambda preset, select, label:
                         set(self.qemu) if label == 'qemu' else set())
        p.start()
        self.addCleanup(p.stop)

    def ctest_run(self, cmd, log, timeout, cwd=None, env=None):
        if '-R' in cmd:
            name = cmd[cmd.index('-R') + 1].strip('^$')
            self.ran_alone.append((name, 0 < timeout <= 600))  # inside the stage's deadline
            return self.alone[name]
        junit = cmd[cmd.index('--output-junit') + 1]
        names = Path(cmd[cmd.index('--tests-from-file') + 1]).read_text().split()
        cases = ''.join('<testcase name="%s" status="run">%s</testcase>' % (
            n, '<failure message="%s"/>' % self.failures[n] if n in self.failures else '')
            for n in names)
        Path(junit).write_text('<testsuite>%s</testsuite>' % cases)
        return 0, False

    def stage(self, left=600):
        return run.as_result(run.stage_preset('linux-gcc', [], run.Deadline(left), False))

    def test_one_that_passes_alone_passes_and_is_named(self):
        self.failures = {'boot_a': 'Timeout'}
        self.alone = {'boot_a': (0, False)}
        r = self.stage()
        self.assertEqual((r.state, r.note[:39]), ('ok', '3 of 3 tests run, 3 passed; load timeou'))
        self.assertRegex(r.note, r'; load timeout, passed alone: boot_a \(\d+ s\)$')
        self.assertEqual(self.ran_alone, [('boot_a', True)])
        self.assertEqual(self.stage().state, 'clean')  # recorded as passed

    def test_one_that_fails_alone_fails(self):
        self.failures = {'boot_a': 'Timeout', 'boot_b': 'Timeout'}
        self.alone = {'boot_a': (0, False), 'boot_b': (8, False)}
        r = self.stage()
        self.assertEqual(r.state, 'FAIL')
        self.assertTrue(r.note.endswith('; failed: boot_b'), r.note)
        self.assertEqual(self.stage().note[:16], '1 of 3 tests run')  # boot_a stays passed

    def test_one_that_the_deadline_stops_alone_is_left(self):
        self.failures = {'boot_a': 'Timeout'}
        self.alone = {'boot_a': (None, True)}
        self.assertEqual(self.stage().state, 'left')

    def test_a_qemu_test_is_one_ctest_labels_qemu(self):
        tests = {'tests': [
            {'name': 'boot', 'properties': [{'name': 'WORKING_DIRECTORY', 'value': '/b'},
                                            {'name': 'LABELS', 'value': ['qemu', 'x']}]},
            {'name': 'env', 'properties': [{'name': 'ENVIRONMENT', 'value': ['qemu']}]},
            {'name': 'unit', 'properties': [{'name': 'LABELS', 'value': ['unit']},
                                            {'name': 'TIMEOUT', 'value': 60}]},
            {'name': 'bare'}]}
        with patch.object(run, 'listing', lambda bdir, select: tests):
            self.assertEqual(LABELLED('linux-gcc', [], 'qemu'), {'boot'})
        with patch.object(run, 'listing', lambda bdir, select: None):
            self.assertEqual(LABELLED('linux-gcc', [], 'qemu'), set())

    def test_nothing_runs_alone_unless_every_failure_is_a_qemu_timeout(self):
        for failures in ({'boot_a': 'Timeout', 'unit': 'Failed'},
                         {'boot_a': 'Timeout', 'unit': 'Timeout'},
                         {'boot_a': 'Failed'}):
            self.failures = failures
            self.alone = {'boot_a': (0, False)}
            r = self.stage()
            self.assertEqual(r.state, 'FAIL', failures)
            self.assertEqual(self.ran_alone, [], failures)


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


class ChangeDirs(unittest.TestCase):
    """change_dirs: which components' tests a change selects."""

    COMPONENTS = ['libraries/core/core', 'libraries/net/http', 'libraries/net/http2',
                  'hal/linux/uring']

    def dirs(self, *changed, cmake=('examples/web-app', 'tests/integration')):
        return run.change_dirs(list(changed), self.COMPONENTS, lambda d: d in cmake)

    def test_a_header_in_core_selects_core_alone(self):
        self.assertEqual(self.dirs('libraries/core/core/include/vtr/core/failure.hpp'),
                         ['libraries/core/core'])

    def test_the_deepest_component_owns_a_file(self):
        self.assertEqual(self.dirs('libraries/net/http2/src/a.cpp',
                                   'libraries/net/http/src/b.cpp'),
                         ['libraries/net/http', 'libraries/net/http2'])
        self.assertEqual(run.change_dirs(['tools/testing/x/a.cpp'],
                                         ['tools', 'tools/testing', 'tools/testing/y'],
                                         lambda d: False), ['tools/testing'])

    def test_a_file_outside_the_components_goes_to_its_cmake_directory(self):
        self.assertEqual(self.dirs('examples/web-app/sim/twin.cpp',
                                   'tests/integration/x/y.cpp'),
                         ['examples/web-app', 'tests/integration'])

    def test_a_tree_wide_file_selects_everything(self):
        for f in ('cmake/vtr.cmake', 'cmake/registry.json', 'CMakePresets.json',
                  'CMakeLists.txt', 'tools/ci/run.py'):
            self.assertIsNone(self.dirs('libraries/core/core/src/a.cpp', f), f)
        # Only the root's CMakeLists.txt: a component's is its own.
        self.assertEqual(self.dirs('libraries/net/http/CMakeLists.txt'), ['libraries/net/http'])

    def test_documents_alone_select_nothing(self):
        self.assertEqual(self.dirs('libraries/net/http2/README.md', 'plan/tools.md',
                                   'design/decisions/0001-x.md', 'research/a.txt',
                                   'tools/check.py', '.clang-format'), [])


class Changed(Fixture):
    """stage_changed: linux-gcc's tests of the changed components, and their targets."""

    def setUp(self):
        super().setUp()
        self.gcc = os.path.join(self.root, 'build', 'linux-gcc')
        os.makedirs(self.gcc)
        Path(self.gcc, 'build.ninja').write_text('')
        Path(self.gcc, 'vtr-manifest.json').write_text(json.dumps(
            [{'dir': os.path.join(self.root, d)} for d in ('libraries/core/core',
                                                           'libraries/net/http2')]))
        files = [os.path.join(self.root, f) for f in (
            'libraries/core/core/tests/CMakeLists.txt', 'cmake/vtr.cmake',
            'libraries/net/http2/tests/CMakeLists.txt')]
        # core_test is defined in core; h2_test in http2; both through cmake/vtr.cmake.
        self.ctest = json.dumps({
            'backtraceGraph': {'files': files, 'nodes': [
                {'file': 0}, {'file': 1, 'parent': 0}, {'file': 2}, {'file': 1, 'parent': 2}]},
            'tests': [
                {'name': 'core_test', 'backtrace': 1, 'command': [self.gcc + '/core_test'],
                 'properties': [{'name': 'LABELS', 'value': ['build-target:core_test']}]},
                {'name': 'h2_test', 'backtrace': 3, 'command': [self.gcc + '/h2_test'],
                 'properties': [{'name': 'LABELS', 'value': ['build-target:h2_test']}]}]})
        self.changed = []
        self.presets = []  # what stage_preset was given: only
        self.bases = 0
        for name, value in (
                ('changed_since', lambda base: self.changed),
                ('tidy_base', lambda ledger, key, what: ('abc', 'the fixture')),
                ('record_tidy_base', self.recorded)):
            p = patch.object(run, name, value)
            p.start()
            self.addCleanup(p.stop)

    def recorded(self, ledger, key, tested_from=None):
        self.assertEqual(key, run.CHANGED_BASES)
        # The base it took its change from: linux-gcc-dependents reads it.
        self.assertEqual(tested_from, 'abc')
        self.bases += 1

    def stage(self, state='ok'):
        def preset(p, select, dl, dry, only=None):
            self.presets.append((p, only))
            return run.Result(state, 'ran')
        with patch.object(run, 'stage_preset', preset):
            return run.as_result(run.stage_changed(run.Deadline(600), False))

    def test_a_header_in_core_runs_core_s_tests_alone(self):
        self.changed = ['libraries/core/core/include/vtr/core/failure.hpp']
        r = self.stage()
        self.assertEqual(self.presets, [('linux-gcc', {'core_test'})])
        self.assertIn('1 tests of libraries/core/core', r.note)
        self.assertEqual(self.bases, 1)

    def test_only_the_selected_tests_targets_are_built(self):
        self.changed = ['libraries/core/core/src/a.cpp']
        r = run.stage_build('linux-gcc', run.Deadline(600), False, select=[],
                            only={'core_test'})
        self.assertIsNone(r)
        self.assertEqual(self.cmds[-1], ['cmake', '--build', '--preset', 'linux-gcc',
                                         '--target', 'core_test'])
        # And the tests: only those selected are listed (and fingerprinted).
        self.assertEqual([n for n, _ in run.test_units('linux-gcc', [], {'h2_test'})],
                         ['h2_test'])

    def test_a_selection_whose_tests_build_nothing_is_built(self):
        # Without targets, `ninja -n` would ask about the whole tree.
        self.assertIsNone(run.stage_build('linux-gcc', run.Deadline(0), True, select=[],
                                          only={'no_such_test'}))

    def test_a_cmake_change_leaves_every_component_to_the_dependents_stage(self):
        self.changed = ['libraries/core/core/src/a.cpp', 'cmake/vtr.cmake']
        r = self.stage()
        self.assertEqual((r.state, self.presets), ('clean', []))
        self.assertIn('a tree-wide file: every component is a dependent', r.note)
        self.assertEqual(self.bases, 1)

    def test_documents_alone_build_nothing(self):
        self.changed = ['libraries/net/http2/README.md', 'plan/tools.md']
        r = self.stage()
        self.assertEqual((r.state, self.presets, self.cmds), ('clean', [], []))
        self.assertIn('no component changed', r.note)
        self.assertEqual(self.bases, 1)
        self.assertEqual(run.stage_changed(run.Deadline(0), True), 0)

    def test_a_failed_run_leaves_the_base_where_it_was(self):
        self.changed = ['libraries/net/http2/src/a.cpp']
        r = self.stage('FAIL')
        self.assertEqual((r.state, self.presets), ('FAIL', [('linux-gcc', {'h2_test'})]))
        self.assertEqual(self.bases, 0)


class LastScope(unittest.TestCase):
    """The last line: linux-gcc's whole tree; on each other preset what differs there."""

    def listing(self):
        """A ctest listing whose tests' backtraces name the CMakeLists.txt defining each."""
        dirs = ['libraries/net/tcp', 'hal/virtio', 'examples/web', 'platforms/pc',
                'libraries/core/fmath', 'libraries/core/core', 'libraries/net/tcpx', '']
        files = [os.path.join(run.ROOT, 'cmake/vtr.cmake')] + [
            os.path.join(run.ROOT, d, 'CMakeLists.txt') for d in dirs]
        # Node 0 is cmake/'s helper, called from each directory's node.
        nodes = [{'file': 0, 'parent': None}] + [{'file': i + 1} for i in range(len(dirs))]
        nodes += [{'file': 0, 'parent': i + 1} for i in range(len(dirs))]
        at = {d: len(dirs) + 1 + i for i, d in enumerate(dirs)}

        def test(name, d, *labels):
            return {'name': name, 'backtrace': at[d],
                    'properties': [{'name': 'LABELS', 'value': list(labels) +
                                    ['build-target:' + name]}]}
        return {'backtraceGraph': {'nodes': nodes, 'files': files}, 'tests': [
            test('tcp_test', 'libraries/net/tcp'),
            test('virtio_test', 'hal/virtio'),
            test('tcp_example', 'libraries/net/tcp', 'example'),
            test('tcp_bench_smoke', 'libraries/net/tcp', 'bench-smoke'),
            test('tcp_footprint', 'libraries/net/tcp', 'footprint'),
            test('tcp_sim', 'libraries/net/tcp', 'sim'),
            test('web_test', 'examples/web'),
            test('pc_boot', 'platforms/pc', 'qemu'),
            test('fmath_test', 'libraries/core/fmath'),
            test('core_test', 'libraries/core/core'),
            test('tcpx_test', 'libraries/net/tcpx'),
            test('color_test', 'libraries/net/tcp'),  # a numeric test's name
            test('root_test', '')]}

    def test_own_is_the_libraries_and_hal_s_own_tests(self):
        self.assertEqual(run.scoped(self.listing(), 'own'), {
            'tcp_test', 'virtio_test', 'fmath_test', 'core_test', 'tcpx_test',
            'color_test'})

    def test_arch_is_of_those_the_architecture_s_and_the_numeric_ones(self):
        with patch.object(run, 'ARCH_DIRS', ('hal/virtio/', 'libraries/net/tcp/')):
            self.assertEqual(run.scoped(self.listing(), 'arch'),
                             {'virtio_test', 'tcp_test', 'fmath_test', 'color_test'})

    def test_qemu_is_an_image_s_boot_tests(self):
        self.assertEqual(run.scoped(self.listing(), 'qemu'), {'pc_boot'})

    def test_every_preset_but_linux_gcc_has_a_scope(self):
        self.assertEqual(set(run.LAST_SCOPE), {p for p, _ in run.PRESETS} - {'linux-gcc'})
        self.assertEqual(run.WHOLE_TREE, ('linux-gcc',))
        for d in run.ARCH_DIRS:  # each names a component's directory
            self.assertTrue(os.path.isfile(os.path.join(run.ROOT, d, 'CMakeLists.txt')), d)

    def test_a_scoped_stage_configures_lists_and_takes_its_scope(self):
        calls, cmds = [], []
        listed = self.listing()
        with patch.object(run, 'run_cmd', lambda cmd, *a, **k: cmds.append(cmd) or (0, False)), \
                patch.object(run, 'fresh_log', lambda name: name), \
                patch.object(run, 'configured', lambda p: True), \
                patch.object(run, 'listing', lambda bdir, select: listed), \
                patch.object(run, 'stage_preset',
                             lambda *a, **k: calls.append((a[0], k)) or 'staged'), \
                patch.object(run, 'stage_shared',
                             lambda p, lst, names, dl: calls.append((p, {'only': names,
                                                                         'tag': p})) or 'shared'):
            self.assertEqual(run.STAGES['linux-clang'](run.Deadline(60), False), 'shared')
            self.assertEqual(run.STAGES['kvm-x86_64'](run.Deadline(60), True), 'staged')
            run.STAGES['linux-gcc'](run.Deadline(60), True)
        self.assertEqual(cmds, [['cmake', '--preset', 'linux-clang']])  # not when dry
        self.assertEqual(calls[0], ('linux-clang', {'only': run.scoped(listed, 'own'),
                                                    'tag': 'linux-clang'}))
        self.assertEqual(calls[1], ('kvm-x86_64', {'only': {'pc_boot'}, 'tag': 'kvm-x86_64'}))
        self.assertEqual(calls[2], ('linux-gcc', {}))  # the whole tree

    def test_a_scoped_stage_that_cannot_configure_or_list_says_so(self):
        with patch.object(run, 'configured', lambda p: False):
            self.assertEqual(run.STAGES['linux-asan'](run.Deadline(60), True), 'not configured')
        with patch.object(run, 'run_cmd', lambda *a, **k: (1, False)), \
                patch.object(run, 'fresh_log', lambda name: '/nonexistent/log'):
            r = run.STAGES['linux-asan'](run.Deadline(60), False)
        self.assertEqual((r.state, r.note), ('FAIL', 'configure'))
        with patch.object(run, 'run_cmd', lambda *a, **k: (0, False)), \
                patch.object(run, 'fresh_log', lambda name: '/nonexistent/log'), \
                patch.object(run, 'listing', lambda bdir, select: None):
            r = run.STAGES['linux-asan'](run.Deadline(60), False)
            self.assertEqual((r.state, r.note), ('FAIL', 'ctest -N'))
            with patch.object(run, 'configured', lambda p: True):
                self.assertEqual(run.STAGES['linux-asan'](run.Deadline(60), True),
                                 'ctest failed to list')


class Tiers(unittest.TestCase):
    """Outer runs one compiler; the last line runs every stage (the owner, 2026-12-23)."""

    def test_outer_tests_the_changed_components_on_linux_gcc_alone(self):
        presets = [s for s in run.OUTER if s in dict(run.PRESETS)]
        self.assertEqual(presets, [])
        self.assertIn('linux-gcc-changed', run.OUTER)
        self.assertIn('tidy-changed', run.OUTER)
        self.assertNotIn('tidy', run.OUTER)

    def test_the_last_line_holds_every_other_stage_and_the_full_tidy(self):
        self.assertEqual(set(run.LAST_LINE), set(run.STAGES) - {
            'tidy-changed', 'linux-gcc-changed', 'linux-gcc-dependents', 'deps'})
        # Its deps runs every tool test, not only those the change reaches.
        seen = []
        with patch.object(run, 'run_cmd', lambda cmd, *a, **k: seen.append(cmd) or (0, False)), \
                patch.object(run, 'fresh_log', lambda name: name):
            run.STAGES['deps-full'](run.Deadline(60), False)
            run.STAGES['deps'](run.Deadline(60), False)
        self.assertEqual([c[1:] for c in seen], [['deps', '--full'], ['deps']])
        self.assertIn('deps', run.OUTER)
        # The dependents fill what outer's budget leaves: after every other stage.
        self.assertEqual(run.OUTER[-1], 'linux-gcc-dependents')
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
