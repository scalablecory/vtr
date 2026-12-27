"""Tests in which the compiler only reads a source (VTR_COMPILE_TESTS in cmake/vtr.cmake) run once
with GCC and once with Clang, and on no preset that would repeat that Clang."""
import importlib.util
import os
import subprocess
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import cmake_tests  # noqa: E402

# Their commands give the compiler the target of the preset, so they stay on it.
FOR_ONE_TARGET = ('hal/windows/',)


class CompileTests(unittest.TestCase):
    def test_a_test_that_repeats_linux_clang_is_on_no_other_preset(self):
        gcc, clang, asan, fma = (frozenset(cmake_tests.test_names(p, ROOT)) for p in (
            'linux-gcc', 'linux-clang', 'linux-asan', 'linux-fma'))
        for name in ('theme_refused_1', 'theme_wide_refused_1', 'sync_dropped_1',
                     'json_fields_refused_1', 'studio_refused_1', 'm1_tls_credentials_refused_1'):
            with self.subTest(name):
                self.assertIn(name, gcc)
                self.assertIn(name, clang)
                self.assertNotIn(name, asan)
                self.assertNotIn(name, fma)
        # Beside them, what needs the preset's own flags stays.
        for name in ('log_call_site_footprint', 'gpio_asm_check', 'regs_asm_check'):
            self.assertIn(name, asan)

    def test_a_file_that_registers_one_asks_the_variable(self):
        files = subprocess.run(['git', 'grep', '-l', '-e', '-fsyntax-only', '--',
                                '*CMakeLists.txt', '*.cmake'], cwd=ROOT, capture_output=True,
                               text=True, check=True).stdout.split()
        self.assertGreater(len(files), 20)
        without = []
        for path in files:
            with open(os.path.join(ROOT, path), encoding='utf-8') as f:
                if 'VTR_COMPILE_TESTS' not in f.read() and not path.startswith(FOR_ONE_TARGET):
                    without.append(path)
        self.assertEqual(without, [], 'register them under if(VTR_COMPILE_TESTS): cmake/README.md')


class ConsumerErrors(unittest.TestCase):
    """What tests/consumer/run.py prints of a build that fails: the first errors decide."""

    def test_the_first_errors_with_their_notes_and_not_what_follows_from_them(self):
        spec = importlib.util.spec_from_file_location(
            'consumer_run', os.path.join(ROOT, 'tests', 'consumer', 'run.py'))
        run = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(run)
        out = '[1/2] g++ x\na.hpp:1:2: error: twice\n  1 | code\nb.hpp:3:4: note: here first\n' \
              'a.hpp:9:9: error: next\n'
        self.assertEqual(run.first_errors(out), (
            'a.hpp:1:2: error: twice\nb.hpp:3:4: note: here first\na.hpp:9:9: error: next'))
        self.assertEqual(run.first_errors(out, 1), (
            'a.hpp:1:2: error: twice\nb.hpp:3:4: note: here first\n(and more errors)'))
        self.assertEqual(run.first_errors('CMake Error at x\n'), 'CMake Error at x\n')


class FuzzReplays(unittest.TestCase):
    def test_each_has_a_limit_near_its_time(self):
        # One of them, without its own, held a gate for the hour after which that ends a preset.
        for preset, seconds in (('linux-gcc', '60'), ('linux-asan', '180')):
            it = cmake_tests.interpret(preset, ROOT)
            replays = [t for t in it.tests if t.endswith('_fuzz_replay')]
            self.assertGreater(len(replays), 100)
            self.assertEqual({it.limits.get(t) for t in replays}, {seconds})


if __name__ == '__main__':
    unittest.main()
