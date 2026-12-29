"""tools/cmake_kept.py: what was read of a preset's CMake files is used again, and never after
something that it depends on has changed. On a tree of the test's own. Mutations:
cmake_tests_mutations.json."""
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import cmake_kept  # noqa: E402
import cmake_tests  # noqa: E402

PRESETS = '{"configurePresets": [{"name": "p", "cacheVariables": {"CHOSEN": "%s"}}]}'
# Each `if` has a test that is there only with it, so the names say what was known.
TOP = '''enable_testing()
add_test(NAME ${CHOSEN} COMMAND x)
include(${CMAKE_CURRENT_SOURCE_DIR}/more.cmake)
add_subdirectory(sub)
if(EXISTS ${CMAKE_SOURCE_DIR}/a.txt)
  add_test(NAME has_file COMMAND x)
endif()
if(IS_DIRECTORY ${CMAKE_SOURCE_DIR}/dir)
  add_test(NAME has_directory COMMAND x)
endif()
if(DEFINED ENV{KEPT_DEFINED})
  add_test(NAME has_defined COMMAND x)
endif()
if("$ENV{KEPT_VALUE}" STREQUAL "yes")
  add_test(NAME has_value COMMAND x)
endif()
find_program(TOOL kept-tool)
if(TOOL)
  add_test(NAME has_program COMMAND x)
endif()
file(STRINGS ${CMAKE_SOURCE_DIR}/cases.txt cases REGEX "^case")
foreach(one IN LISTS cases)
  add_test(NAME ${one} COMMAND x)
endforeach()
file(READ ${CMAKE_SOURCE_DIR}/name.txt whole)
add_test(NAME ${whole} COMMAND x)
'''
FIRST = ['first', 'case_1', 'named', 'in_sub']  # a directory's, then those below it


class Kept(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = os.path.realpath(folder.name)
        for path, text in (
                ('CMakePresets.json', PRESETS % 'first'), ('CMakeLists.txt', TOP),
                ('sub/CMakeLists.txt', 'add_test(NAME in_sub COMMAND x)\n'),
                ('cases.txt', 'load 3\ncase_1\n'), ('name.txt', 'named'),
                ('build/.keep', ''), ('bin/other', '')):
            self.write(path, text)
        env = patch.dict(os.environ, PATH=self.root + '/bin')
        env.start()
        self.addCleanup(env.stop)
        for name in ('KEPT_DEFINED', 'KEPT_VALUE'):
            os.environ.pop(name, None)

    def write(self, path, text):
        path = Path(self.root, path)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def names(self):
        return cmake_tests.interpret('p', self.root).tests

    def reads(self):
        """(the names, whether the files were read for them)."""
        with patch.object(cmake_tests, 'interpret_with',
                          side_effect=cmake_tests.interpret_with) as read:
            return self.names(), bool(read.call_count)

    def changed(self, expected):
        """What was known before a change is not used after it, and is known from then on."""
        self.assertEqual(self.reads(), (expected, True))
        self.assertEqual(self.reads(), (expected, False))

    def test_a_second_reading_reads_no_file(self):
        self.changed(FIRST)

    def test_a_changed_file_counts_though_its_size_and_time_are_the_same(self):
        for path, old, new, expected in (
                ('CMakeLists.txt', 'has_file', 'had_file', FIRST),
                ('sub/CMakeLists.txt', 'in_sub', 'at_sub', [*FIRST[:3], 'at_sub']),
                ('name.txt', 'named', 'other', ['first', 'case_1', 'other', 'at_sub']),
                ('CMakePresets.json', 'first', 'third', ['third', 'case_1', 'other', 'at_sub'])):
            with self.subTest(path):
                self.names()
                at = Path(self.root, path)
                was = at.stat()
                at.write_text(at.read_text().replace(old, new))
                os.utime(at, ns=(was.st_atime_ns, was.st_mtime_ns))
                self.assertEqual(at.stat().st_size, was.st_size)
                self.changed(expected)

    def test_a_file_that_comes_or_goes_counts(self):
        self.names()
        self.write('a.txt', '')
        self.changed(self.names_with('has_file'))
        os.remove(Path(self.root, 'a.txt'))
        self.changed(FIRST)

    def names_with(self, one):
        """The names as a reader without a memory gives them, which must hold `one`."""
        names = cmake_tests.interpret_with(cmake_kept.Asked(), 'p', self.root).tests
        self.assertIn(one, names)
        return names

    def test_an_included_file_that_was_not_there_counts(self):
        self.names()
        self.write('more.cmake', 'add_test(NAME more COMMAND x)\n')
        self.changed(self.names_with('more'))

    def test_a_directory_that_comes_counts(self):
        self.names()
        os.mkdir(Path(self.root, 'dir'))
        self.changed(self.names_with('has_directory'))

    def test_the_environment_counts(self):
        self.names()
        os.environ['KEPT_DEFINED'] = ''
        self.changed(self.names_with('has_defined'))
        os.environ['KEPT_VALUE'] = 'yes'
        self.changed(self.names_with('has_value'))
        del os.environ['KEPT_DEFINED'], os.environ['KEPT_VALUE']
        self.changed(FIRST)

    def test_a_program_that_is_installed_counts(self):
        self.names()
        self.write('bin/kept-tool', '#!/bin/sh\n')
        os.chmod(Path(self.root, 'bin/kept-tool'), 0o755)
        self.changed(self.names_with('has_program'))

    def test_of_a_file_whose_lines_are_chosen_only_these_count(self):
        self.names()
        self.write('cases.txt', 'load 9\ncase_1\n')  # as /proc/cpuinfo, new at every look
        self.assertEqual(self.reads(), (FIRST, False))
        self.write('cases.txt', 'load 9\ncase_1\ncase_2\n')
        self.changed(self.names_with('case_2'))

    def test_a_file_that_is_gone_is_an_error_as_without_a_memory(self):
        self.names()
        os.remove(Path(self.root, 'sub/CMakeLists.txt'))
        with self.assertRaises(OSError):
            self.names()

    def test_another_reader_reads_anew(self):
        self.names()
        with patch.object(cmake_kept, 'maker', return_value=('another',)):
            self.changed(FIRST)

    def test_the_reader_is_told_by_its_code_and_the_checkout_by_its_place(self):
        texts = [cmake_kept.digest(Path(cmake_kept.__file__).with_name(f).read_text())
                 for f in ('cmake_kept.py', 'cmake_tests.py')]
        self.assertEqual(cmake_kept.maker('/r')[-2:], tuple(texts))
        self.assertNotEqual(cmake_kept.maker('/r'), cmake_kept.maker('/s'))

    def test_what_cannot_be_read_back_is_read_anew(self):
        self.names()
        path = Path(cmake_kept.path_of(self.root, 'p'))
        whole = path.read_bytes()
        for cut in (b'', whole[:20], whole[:-9], b'no pickle'):
            path.write_bytes(cut)
            self.changed(FIRST)

    def test_what_changed_during_the_reading_is_not_kept(self):
        real, reads = cmake_kept.QUESTIONS['text'], []

        def text(path):
            if path.endswith('more.cmake'):
                reads.append(path)
                return 'set(N%d 1)\n' % len(reads)
            return real(path)
        self.write('more.cmake', '')
        self.write('sub/CMakeLists.txt', 'include(${CMAKE_SOURCE_DIR}/more.cmake)\n')
        with patch.dict(cmake_kept.QUESTIONS, text=text):
            self.names()
        self.assertEqual(len(reads), 2)
        self.assertFalse(os.path.exists(cmake_kept.path_of(self.root, 'p')))

    def test_who_changes_what_it_got_changes_nobody_else_s(self):
        self.names()
        cmake_tests.interpret('p', self.root).labels['first'] = ['mine']
        self.assertNotIn('first', cmake_tests.interpret('p', self.root).labels)

    def test_a_tree_without_a_build_directory_stays_as_it_is(self):
        os.remove(Path(self.root, 'build/.keep'))
        os.rmdir(Path(self.root, 'build'))
        self.assertEqual(self.reads(), (FIRST, True))
        self.assertFalse(os.path.exists(Path(self.root, 'build')))

    def test_nothing_half_written_is_left(self):
        with patch.object(cmake_kept.os, 'replace', side_effect=OSError('no space')):
            self.assertEqual(self.names(), FIRST)
        self.assertEqual(os.listdir(Path(self.root, cmake_kept.WHERE)), [])


if __name__ == '__main__':
    unittest.main()
