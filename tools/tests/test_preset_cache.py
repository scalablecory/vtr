"""tools/preset_cache.py and check.py's ensure_configured: a build folder follows its preset.

The fixture is a project without a language and presets of every form, configured by the real
CMake: what `asked` reads must be what CMake put into the cache."""
import contextlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402
import preset_cache  # noqa: E402

CMAKE = """\
cmake_minimum_required(VERSION 3.28)
project(p LANGUAGES NONE)
file(APPEND "${CMAKE_SOURCE_DIR}/runs" "x")
if(EXISTS "${CMAKE_SOURCE_DIR}/busy")
  message(FATAL_ERROR "two at once")
endif()
file(TOUCH "${CMAKE_SOURCE_DIR}/busy")
if(EXISTS "${CMAKE_SOURCE_DIR}/slow")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 0.5)
endif()
file(REMOVE "${CMAKE_SOURCE_DIR}/busy")
if(BROKEN)
  message(FATAL_ERROR "broken")
endif()
if(FORCED)
  set(FORCED "the project's" CACHE STRING "" FORCE)
endif()
option(BY_HAND "a variable that no preset names" OFF)
"""
BASE = {'name': 'base', 'hidden': True, 'generator': 'Ninja',
        'binaryDir': '${sourceDir}/build/${presetName}',
        'cacheVariables': {'A': 'base', 'B': 'base', 'GONE': 'base'}}


class Fixture(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = os.path.join(os.path.realpath(tmp.name), 'tree')
        os.makedirs(self.root)
        self.write('CMakeLists.txt', CMAKE)

    def write(self, name, content):
        path = Path(self.root, name)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content if isinstance(content, str) else json.dumps(content))

    def presets(self, *presets, name='CMakePresets.json', **more):
        self.write(name, {'version': 6, 'configurePresets': list(presets), **more})

    def one(self, **variables):
        """A tree with one preset, `p`, that gives these variables."""
        self.presets(BASE, {'name': 'p', 'inherits': 'base', 'cacheVariables': variables})

    def cmake(self, *words):
        subprocess.run(['cmake', '--preset', *words], cwd=self.root, check=True,
                       capture_output=True)

    def value(self, variable, preset='p'):
        return preset_cache.cache(os.path.join(self.root, 'build', preset)).get(variable)

    def ensure(self, preset='p'):
        """(what ensure_configured answers, what it prints)"""
        out = io.StringIO()
        with patch.object(check, 'ROOT', self.root), \
                patch.object(check, 'LOGS', os.path.join(self.root, 'logs')), \
                contextlib.redirect_stdout(out):
            ok = check.ensure_configured(preset)
        return ok, out.getvalue()

    def runs(self):
        return len(Path(self.root, 'runs').read_text())


class Asked(Fixture):
    def test_what_is_asked_is_what_cmake_gives(self):
        self.write('sub/more.json', {'version': 6, 'configurePresets': [
            {'name': 'elsewhere', 'hidden': True, 'cacheVariables': {
                'FILE_DIR': '${fileDir}/x', 'NAME': '${presetName}', 'B': 'elsewhere'}}]})
        self.presets(
            BASE, {'name': 'second', 'hidden': True, 'cacheVariables': {'A': 'second', 'C': 'c'}},
            {'name': 'p', 'inherits': ['base', 'elsewhere', 'second'], 'cacheVariables': {
                'GONE': None, 'YES': True, 'NO': False, 'EMPTY': '',
                'TYPED': {'type': 'BOOL', 'value': 'OFF'},
                'TYPED_BOOL': {'type': 'BOOL', 'value': True},
                'FLAGS': '-Og -g', 'SPACE': 'ends in a space ', 'EQUALS': 'a=b:c;d',
                'DIR': '${sourceDir}:${sourceParentDir}:${sourceDirName}',
                'REST': '${generator}${pathListSep}${hostSystemName}${dollar}{x}'}},
            include=['sub/more.json'])
        self.cmake('p')
        given, left_out = preset_cache.asked(self.root, 'p')
        has = preset_cache.cache(os.path.join(self.root, 'build', 'p'))
        self.assertEqual(given, {name: has.get(name) for name in given})
        self.assertEqual((given['A'], given['B'], given['C']), ('base', 'base', 'c'))
        self.assertEqual(given['FILE_DIR'], os.path.join(self.root, 'x'))  # not sub/x
        self.assertEqual((given['NAME'], given['REST']), ('p', 'Ninja:Linux${x}'))
        self.assertEqual((given['YES'], given['NO'], given['EMPTY']), ('TRUE', 'FALSE', ''))
        self.assertNotIn('GONE', given)
        self.assertIsNone(has.get('GONE'))
        self.assertEqual(left_out, [])
        self.assertEqual(preset_cache.differing(self.root, 'p'), [])

    def test_what_only_cmake_can_read_is_left_out_by_name(self):
        self.one(E='$env{HOME}', P='x$penv{HOME}', V='$vendor{y}', U='${unknown}', K='k')
        given, left_out = preset_cache.asked(self.root, 'p')
        self.assertEqual(sorted(given), ['A', 'B', 'GONE', 'K'])
        self.assertEqual(left_out, ['E', 'P', 'V', 'U'])

    def test_a_users_own_presets_are_read(self):
        self.presets(BASE)
        self.presets({'name': 'mine', 'inherits': 'base', 'cacheVariables': {'A': 'mine'}},
                     name='CMakeUserPresets.json')
        self.assertEqual(preset_cache.asked(self.root, 'mine')[0]['A'], 'mine')

    def test_every_preset_of_the_tree_is_compared_whole(self):
        root = str(Path(__file__).resolve().parents[2])
        names = [n for n, (p, _) in preset_cache.presets(root).items() if not p.get('hidden')]
        self.assertIn('linux-gcc', names)
        for name in names:
            given, left_out = preset_cache.asked(root, name)
            self.assertEqual(left_out, [], name)
            self.assertIn('CMAKE_BUILD_TYPE', given, name)


class Ensure(Fixture):
    def setUp(self):
        super().setUp()
        self.one(A='1')
        self.assertTrue(self.ensure()[0])
        self.assertEqual(self.runs(), 1)

    def test_a_folder_that_follows_its_preset_is_left(self):
        self.assertEqual(self.ensure(), (True, ''))
        self.assertEqual(self.runs(), 1)

    def test_a_changed_and_a_new_variable_are_taken_and_named(self):
        self.one(A='2', NEW='n')
        ok, out = self.ensure()
        self.assertTrue(ok, out)
        self.assertIn('[note] build/p has A=1 where the preset says 2; no NEW where the preset '
                      'says n: configuring it again\n[ok] configure p (', out)
        self.assertEqual((self.value('A'), self.value('NEW')), ('2', 'n'))
        self.assertEqual((self.ensure(), self.runs()), ((True, ''), 2))

    def test_an_inherited_change_is_taken(self):
        self.presets({**BASE, 'cacheVariables': {'A': 'x', 'B': 'new', 'GONE': 'base'}},
                     {'name': 'p', 'inherits': 'base', 'cacheVariables': {'A': '1'}})
        self.assertIn('B=base where the preset says new:', self.ensure()[1])
        self.assertEqual(self.value('B'), 'new')

    def test_a_variable_that_the_preset_no_longer_gives_goes(self):
        self.one(A='1', GONE=None)
        self.assertIn('has GONE=base, which the preset no longer gives: configuring',
                      self.ensure()[1])
        self.assertIsNone(self.value('GONE'))
        self.assertEqual(self.ensure(), (True, ''))

    def test_what_somebody_set_by_hand_stays(self):
        self.cmake('p', '-DBY_HAND=ON', '-DOWN=o')
        self.assertEqual(self.ensure(), (True, ''))
        self.one(A='2')
        self.assertTrue(self.ensure()[0])
        self.assertEqual((self.value('BY_HAND'), self.value('OWN'), self.value('A')),
                         ('ON', 'o', '2'))

    def test_a_value_set_by_hand_after_the_preset_gave_one_stays(self):
        self.cmake('p', '-DGONE=mine')
        self.one(A='1', GONE=None)
        self.assertEqual(self.ensure(), (True, ''))
        self.assertEqual(self.value('GONE'), 'mine')

    def test_a_value_set_by_hand_on_a_variable_of_the_preset_does_not(self):
        self.cmake('p', '-DA=mine')
        self.assertIn('has A=mine where the preset says 1:', self.ensure()[1])
        self.assertEqual(self.value('A'), '1')

    def test_a_variable_that_a_cmake_file_sets_costs_one_configure(self):
        self.one(A='1', FORCED='preset')
        ok, out = self.ensure()
        self.assertTrue(ok, out)
        self.assertIn("[note] build/p keeps FORCED=the project's where the preset says preset: a "
                      'CMake file sets it\n', out)
        self.assertEqual((self.ensure(), self.runs()), ((True, ''), 2))
        self.one(A='1', FORCED='another')  # and one more when the preset changes it
        self.assertIn('where the preset says another: configuring', self.ensure()[1])
        self.assertEqual((self.ensure(), self.runs()), ((True, ''), 3))

    def test_a_folder_that_somebody_configured_is_known_too(self):
        os.remove(os.path.join(self.root, 'build/p', preset_cache.STAMP))
        self.assertEqual(self.ensure(), (True, ''))
        self.one(A='1', GONE=None)
        self.assertIn('no longer gives', self.ensure()[1])

    def test_a_configure_that_fails_is_told(self):
        self.one(A='1', BROKEN='ON')
        ok, out = self.ensure()
        self.assertFalse(ok)
        self.assertIn('[FAIL] configure p', out)

    def test_a_new_toolchain_file_starts_without_the_cache(self):
        self.write('t.cmake', 'set(FROM_TOOLCHAIN yes CACHE STRING "")\n')
        self.cmake('p', '-DBY_HAND=ON')
        self.presets(BASE, {'name': 'p', 'inherits': 'base', 'cacheVariables': {'A': '1'},
                            'toolchainFile': '${sourceDir}/t.cmake'})
        self.assertIn('no CMAKE_TOOLCHAIN_FILE where the preset says %s/t.cmake: ' % self.root,
                      self.ensure()[1])
        self.assertEqual((self.value('A'), self.value('BY_HAND')), ('1', 'OFF'))
        self.assertEqual(self.ensure(), (True, ''))

    def test_presets_that_cannot_be_read_are_left_to_cmake(self):
        for text in ('no JSON', '{"configurePresets": []}',
                     '{"configurePresets": [{"name": "p", "inherits": "p"}]}'):
            self.write('CMakePresets.json', text)
            self.assertEqual(self.ensure(), (True, ''), text)

    def test_two_at_once_configure_once(self):
        self.write('slow', '')
        self.one(A='2')
        out = io.StringIO()
        with patch.object(check, 'ROOT', self.root), \
                patch.object(check, 'LOGS', os.path.join(self.root, 'logs')), \
                contextlib.redirect_stdout(out):
            got = []
            both = [threading.Thread(target=lambda: got.append(check.ensure_configured('p')))
                    for _ in range(3)]
            for t in both:
                t.start()
            for t in both:
                t.join()
        self.assertEqual((got, self.runs()), ([True] * 3, 2), out.getvalue())

    def test_the_other_configures_wait_too(self):
        self.write('slow', '')
        order = []

        def run(cmd, log, **_):
            order.append(cmd[1])
            Path(log).write_text('failed\n')
            return 1, "rebuilding 'build.ninja': subcommand failed", 0
        with patch.object(check, 'ROOT', self.root), \
                patch.object(check, 'LOGS', os.path.join(self.root, 'logs')), \
                patch.object(check, 'ctest_infos', return_value={}), \
                patch.object(check, 'tell_unknown'), \
                patch.object(check, 'run', side_effect=run), \
                contextlib.redirect_stdout(io.StringIO()):
            for call, wanted in (
                    (lambda: check.find_tests('p', ['t']), ['held', '--preset']),
                    (lambda: check.build('p', ['t']), ['--build', 'held', '--preset'])):
                order.clear()
                other = threading.Thread(target=call)
                with check.configuring('p'):
                    other.start()
                    time.sleep(0.3)  # too short a wait can only hide a fault
                    order.append('held')
                other.join()
                self.assertEqual(order, wanted)


if __name__ == '__main__':
    unittest.main()
