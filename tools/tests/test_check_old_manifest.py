"""tools/check.py: `test` and `list` in a tree whose CMake files changed since it was
configured (a merge, an edit). The project, its configure, its builds and its tests are real
and the test's own. Mutations: tools/tests/check_mutations.json."""
import contextlib
import io
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402

PRESET = {'name': 'p', 'generator': 'Ninja', 'binaryDir': '${sourceDir}/build/p'}
PRESETS = {'version': 6, 'configurePresets': [PRESET],
           'buildPresets': [{'name': 'p', 'configurePreset': 'p'}],
           'testPresets': [{'name': 'p', 'configurePreset': 'p'}]}
TOP = '''cmake_minimum_required(VERSION 3.28)
project(fixture LANGUAGES NONE)
enable_testing()
add_subdirectory(libraries/core/x)
'''
# A test that needs the file FILE, which the target of that name makes.
TEST = '''add_custom_target(%(file)s COMMAND ${CMAKE_COMMAND} -E touch %(file)s)
add_test(NAME %(name)s COMMAND ${CMAKE_COMMAND} -E cat %(file)s)
set_tests_properties(%(name)s PROPERTIES LABELS "build-target:%(file)s")
'''


@unittest.skipUnless(shutil.which('cmake') and shutil.which('ninja'), 'needs cmake and ninja')
class OldManifest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(os.path.realpath(tmp.name))
        self.x = self.root / 'libraries/core/x/CMakeLists.txt'
        self.x.parent.mkdir(parents=True)
        (self.root / 'CMakeLists.txt').write_text(TOP)
        (self.root / 'CMakePresets.json').write_text(json.dumps(PRESETS))
        self.x.write_text(TEST % {'name': 'x_old', 'file': 'before'})
        for name, value in (('ROOT', str(self.root)), ('LOGS', str(self.root / 'logs'))):
            p = patch.object(check, name, value)
            p.start()
            self.addCleanup(p.stop)
        status, out = self.check('test', '-p', 'p', '--component-set', 'x')
        self.assertEqual(status, 0, out)
        self.assertIn('1 test(s) selected: x_old\n', out)

    def check(self, *argv):
        out = io.StringIO()
        with patch.object(sys, 'argv', ['check.py', *argv]), \
                patch('mutate.held.refusal', return_value=None), \
                patch.object(check, 'component_dir',
                             side_effect={'x': 'libraries/core/x'}.get), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            status = check.main()
        return status, out.getvalue()

    def change(self):
        """What a merge brings: a new test, and a new target that the old test needs."""
        self.x.write_text(TEST % {'name': 'x_old', 'file': 'after'} +
                          TEST % {'name': 'x_new', 'file': 'new'})

    def first_run(self, *select):
        self.change()
        status, out = self.check('test', '-p', 'p', *select)
        self.assertEqual(status, 0, out)
        self.assertIn('2 test(s) selected: x_old, x_new\n', out)
        self.assertIn('build p after new', out)
        self.assertIn('[ok] test p x_new', out)

    def test_the_first_run_has_the_new_test_and_builds_what_the_old_one_needs_now(self):
        self.first_run('--component-set', 'x')

    def test_like_finds_the_new_test_too(self):
        self.first_run('--like', 'x_')

    def test_a_test_given_by_name_gets_its_new_targets_built(self):
        self.change()
        status, out = self.check('test', '-p', 'p', 'x_old')
        self.assertEqual(status, 0, out)
        self.assertIn('build p after', out)

    def test_a_new_target_can_be_built(self):
        self.change()
        status, out = self.check('build', '-p', 'p', 'new')
        self.assertEqual(status, 0, out)
        self.assertTrue((self.root / 'build/p/libraries/core/x/new').is_file())

    def test_plan_counts_the_new_targets(self):
        self.change()
        status, out = self.check('test', '-p', 'p', '--plan', '--component-set', 'x')
        self.assertIn('plan x_new: 1 step (new)\n', out)

    def test_cmake_files_that_fail_run_no_test(self):
        self.x.write_text('message(FATAL_ERROR "broken here")\n')
        status, out = self.check('test', '-p', 'p', '--like', 'x_')
        self.assertEqual(status, 1)
        self.assertIn('[FAIL] configure p', out)
        self.assertNotIn('test(s) selected', out)

    def test_a_variable_that_the_preset_gained_reaches_the_tree(self):
        self.x.write_text('if(NOT GAINED)\n  message(FATAL_ERROR "no GAINED")\nendif()\n' +
                          TEST % {'name': 'x_new', 'file': 'new'})
        gained = dict(PRESETS, configurePresets=[dict(PRESET, cacheVariables={'GAINED': 'ON'})])
        (self.root / 'CMakePresets.json').write_text(json.dumps(gained))
        status, out = self.check('test', '-p', 'p', '--component-set', 'x')
        self.assertEqual(status, 0, out)
        self.assertIn('1 test(s) selected: x_new\n', out)

    def test_list_names_the_new_test_and_configures_nothing(self):
        before = (self.root / 'build/p/build.ninja').stat().st_mtime_ns
        self.assertEqual(self.check('list', '-p', 'p', '--tests', 'x'), (0, 'x_old\n'))
        self.change()
        status, out = self.check('list', '-p', 'p', '--tests', 'x')
        self.assertEqual(status, 0, out)
        self.assertIn('one changed since build/p was configured', out)
        self.assertIn('x_old,x_new\n', out)
        self.assertEqual((self.root / 'build/p/build.ninja').stat().st_mtime_ns, before)


if __name__ == '__main__':
    unittest.main()
