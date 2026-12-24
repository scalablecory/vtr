"""`tools/ci/run.py ctest` (tools/ci/stale.py): a test whose program its build did not bring up
to date does not run and does not pass, on a small CMake project of the test's own."""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
_spec = importlib.util.spec_from_file_location('ci_stale_subject', ROOT / 'tools/ci/run.py')
run = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(run)

FILES = {
    'CMakeLists.txt': '''cmake_minimum_required(VERSION 3.28)
project(p C)
enable_testing()
add_executable(good good.c)
add_executable(bad bad.c)
add_custom_target(always ALL COMMAND ${CMAKE_COMMAND} -E true)
add_test(NAME good_test COMMAND good)
add_test(NAME bad_test COMMAND bad)
add_test(NAME bad_script COMMAND ${CMAKE_COMMAND} -E true)
set_tests_properties(bad_script PROPERTIES LABELS "build-target:bad")
add_test(NAME source_test COMMAND ${CMAKE_COMMAND} -E true)
set_tests_properties(source_test PROPERTIES LABELS "build-nothing")
include(extra.cmake)
''',
    'extra.cmake': '',
    'good.c': 'int main(void) { return 0; }\n',
    'bad.c': 'int main(void) { return 0; }\n',
    'CMakePresets.json': json.dumps({
        'version': 6,
        'configurePresets': [{'name': 'host', 'generator': 'Ninja',
                              'binaryDir': '${sourceDir}/build/${presetName}'}],
        'buildPresets': [{'name': 'host', 'configurePreset': 'host'}],
        'testPresets': [{'name': 'host', 'configurePreset': 'host'}]})}


class Stale(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        d = tempfile.TemporaryDirectory()
        cls.addClassCleanup(d.cleanup)
        cls.built = Path(d.name).resolve() / 'p'
        cls.built.mkdir()
        for name, text in FILES.items():
            (cls.built / name).write_text(text)
        subprocess.run(['cmake', '--preset', 'host'], cwd=cls.built, check=True,
                       capture_output=True)
        subprocess.run(['cmake', '--build', '--preset', 'host'], cwd=cls.built, check=True,
                       capture_output=True)

    def setUp(self):
        # The build tree names its own path, so each test gives the project back as it was.
        self.root = self.built
        self.addCleanup(self.restore)
        patches = contextlib.ExitStack()
        self.addCleanup(patches.close)
        patches.enter_context(mock.patch.object(run, 'ROOT', str(self.root)))
        patches.enter_context(mock.patch.object(run, 'STATE', str(self.root / 'state')))
        patches.enter_context(mock.patch.object(run, 'selection', lambda preset: []))

    def restore(self):
        shutil.rmtree(self.root / 'state', ignore_errors=True)
        for name, text in FILES.items():
            if (self.root / name).read_text() != text:
                (self.root / name).write_text(text)
        self.assertEqual(self.build(), 0)

    def build(self):
        return subprocess.run(['cmake', '--build', '--preset', 'host', '--', '-k', '0'],
                              cwd=self.root, capture_output=True).returncode

    def ctest(self):
        """(exit status, output, the tests that ctest started)"""
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = run.run_ctest('host')
        text = out.getvalue()
        return status, text, sorted(l.split()[-1] for l in text.splitlines()
                                    if l.strip().startswith('Start '))

    def test_a_tree_that_is_built_runs_every_test_with_one_dry_run(self):
        with mock.patch.object(run.stale, 'steps', wraps=run.stale.steps) as steps:
            status, out, ran = self.ctest()
        self.assertEqual(status, 0, out)
        self.assertEqual(ran, ['bad_script', 'bad_test', 'good_test', 'source_test'])
        self.assertNotIn('INCOMPLETE', out)
        steps.assert_called_once()

    def test_a_program_whose_build_failed_does_not_pass(self):
        (self.root / 'bad.c').write_text('no C\n')
        self.assertNotEqual(self.build(), 0)
        self.assertTrue((self.root / 'build/host/bad').exists())  # the earlier build's
        status, out, ran = self.ctest()
        self.assertEqual(status, 1, out)
        self.assertEqual(ran, ['good_test', 'source_test'])
        for name in ('bad_test', 'bad_script'):
            self.assertRegex(out, r'\[INCOMPLETE\] %s: not run, .*: ninja would still run: '
                                  r'Building C object \S*bad' % name)
        self.assertNotIn('[INCOMPLETE] good_test', out)
        self.assertIn('host: [INCOMPLETE] 2 of 4 tests not run', out.splitlines()[-1])

    def test_a_failed_test_beside_a_stale_one_keeps_its_status(self):
        (self.root / 'good.c').write_text('int main(void) { return 1; }\n')
        (self.root / 'bad.c').write_text('no C\n')
        self.build()
        status, out, ran = self.ctest()
        self.assertEqual(status, 8, out)
        self.assertIn('[INCOMPLETE] 2 of 4', out)

    def test_an_edited_source_that_was_not_built_counts(self):
        (self.root / 'good.c').write_text('int main(void) { return 0 * 1; }\n')
        status, out, ran = self.ctest()
        self.assertEqual((status, ran), (1, ['bad_script', 'bad_test', 'source_test']), out)

    def test_a_cmake_file_newer_than_the_build_makes_every_program_stale(self):
        (self.root / 'extra.cmake').write_text('# edited\n')
        status, out, ran = self.ctest()
        self.assertEqual((status, ran), (1, ['source_test']), out)
        self.assertIn('good_test: not run, its program is older than its build: a CMake file '
                      'is newer than build.ninja', out)

    def test_no_test_left_runs_no_ctest(self):
        (self.root / 'bad.c').write_text('no C\n')
        self.build()
        with mock.patch.object(run, 'selection', lambda preset: ['-R', '^bad']), \
                mock.patch.object(run, 'ctest_streamed') as started:
            status, out, _ = self.ctest()
        self.assertEqual(status, 1)
        started.assert_not_called()
        self.assertIn('no test ran', out)

    def test_a_test_that_names_no_target_needs_the_whole_tree(self):
        bdir = str(self.root / 'build/host')
        unlabelled = {'name': 'x', 'command': ['/bin/true'], 'properties': []}
        self.assertEqual(run.stale.stale_tests([unlabelled], bdir), {})
        (self.root / 'bad.c').write_text('no C\n')
        self.assertEqual(list(run.stale.stale_tests([unlabelled], bdir)), ['x'])

    def test_tests_that_need_no_build_ask_ninja_nothing(self):
        test = {'name': 'x', 'command': ['/bin/true'],
                'properties': [{'name': 'LABELS', 'value': ['build-nothing']}]}
        self.assertEqual(run.stale.stale_tests([test], os.path.join(self.root, 'none')), {})


if __name__ == '__main__':
    unittest.main()
