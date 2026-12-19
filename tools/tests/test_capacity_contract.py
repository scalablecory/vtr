"""The ABI capacity fixture registers with its actual component manifest owner."""
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]


class CapacityRegistration(unittest.TestCase):
    def test_component_registration_and_test_guard(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            component = root / 'libraries/core/cxxabi'
            component.mkdir(parents=True)
            shutil.copyfile(ROOT / 'libraries/core/cxxabi/CMakeLists.txt',
                            component / 'CMakeLists.txt')
            (root / 'cmake').mkdir()
            (root / 'cmake/vtr.cmake').write_text(
                'function(vtr_library)\nendfunction()\n'
                'function(vtr_test)\nendfunction()\n'
                'function(vtr_fuzz)\nendfunction()\n'
                'function(vtr_benchmark)\nendfunction()\n'
                'function(vtr_example)\nendfunction()\n')
            for source in (ROOT / 'libraries/core/cxxabi/src').glob('*.cpp'):
                (component / 'src').mkdir(exist_ok=True)
                (component / 'src' / source.name).write_text('int fixture;')
            (root / 'CMakeLists.txt').write_text(
                'cmake_minimum_required(VERSION 3.28)\nproject(fixture CXX)\n'
                'set(VTR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")\n'
                'enable_testing()\nset(VTR_FREESTANDING ON)\n'
                'add_library(vtr_core INTERFACE)\nadd_library(vtr_unwind INTERFACE)\n'
                'add_library(vtr_warnings INTERFACE)\nadd_library(vtr_profile INTERFACE)\n'
                'add_subdirectory(libraries/core/cxxabi)\n')
            build = root / 'build'
            for enabled in ('ON', 'OFF'):
                configured = subprocess.run([
                    'cmake', '-S', str(root), '-B', str(build), '-G', 'Ninja',
                    '-DCMAKE_CXX_COMPILER=/usr/bin/g++-14', '-DVTR_BUILD_TESTS=' + enabled],
                    capture_output=True, text=True, timeout=20)
                self.assertEqual(configured.returncode, 0, configured.stderr)
                result = subprocess.run(['ctest', '--show-only=json-v1'], cwd=build,
                                        capture_output=True, text=True, timeout=20)
                self.assertEqual(result.returncode, 0, result.stderr)
                metadata = json.loads(result.stdout)
                tests = metadata['tests']
                if enabled == 'OFF':
                    self.assertEqual(tests, [])
                    continue
                self.assertEqual([t['name'] for t in tests], ['throw_lifetime_capacity_refused'])
                test = tests[0]
                graph = metadata['backtraceGraph']
                definer = Path(graph['files'][graph['nodes'][test['backtrace']]['file']]).parent
                self.assertEqual(definer, component)
                props = {p['name']: p['value'] for p in test['properties']}
                self.assertIn('build-target:vtr_cxxabi_stress', props['LABELS'])
                source = str(root / 'tests/freestanding/exception_capacity_refused.cpp')
                self.assertIn('compiler-contract:' + source, props['LABELS'])
                self.assertIn(source, test['command'])
