"""tools/check-deps/exception_flags.py: uses of the flags that turn exceptions or RTTI off,
on lines written here, and the tree's own (clean) state."""
import importlib.util
from pathlib import Path
import unittest

_TOOL = Path(__file__).resolve().parents[1] / 'check-deps' / 'exception_flags.py'
_spec = importlib.util.spec_from_file_location('vtr_exception_flags', _TOOL)
flags = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(flags)

# Built in pieces so this file holds no use the check would report.
NO_EXC = '-fno-' + 'exceptions'
NO_RTTI = '-fno-' + 'rtti'


class Findings(unittest.TestCase):
    def test_a_flag_in_code_is_reported(self):
        got = flags.findings('t.py', ['x = 1', "cmd = ['g++', '%s']" % NO_EXC])
        self.assertEqual(len(got), 1)
        self.assertTrue(got[0].startswith('t.py:2: '))

    def test_rtti_too(self):
        self.assertEqual(len(flags.findings('t.py', ["'%s'" % NO_RTTI])), 1)

    def test_a_longer_flag_is_not_this_one(self):
        self.assertEqual(flags.findings('t.py', ["'%s-tables'" % NO_EXC.replace(
            'exceptions', 'asynchronous-unwind')]), [])
        self.assertEqual(flags.findings('t.py', ["'%sx'" % NO_EXC]), [])

    def test_a_comment_line_is_not_code(self):
        self.assertEqual(flags.findings('t.sh', ['  # under %s the helpers abort' % NO_EXC]),
                         [])

    def test_a_reason_on_the_line_allows_it(self):
        self.assertEqual(flags.findings('t.py', ["'%s'  # exceptions-off: why" % NO_EXC]), [])

    def test_a_reason_in_the_comment_block_above_allows_it(self):
        lines = ['# exceptions-off: a frame with no table is the case', '# more', '"%s"' % NO_EXC]
        self.assertEqual(flags.findings('CMakeLists.txt', lines), [])

    def test_a_reason_above_code_does_not_reach_past_it(self):
        lines = ['# exceptions-off: for the first', 'set(a "%s")' % NO_EXC,
                 'set(b "%s")' % NO_RTTI]
        got = flags.findings('CMakeLists.txt', lines)
        self.assertEqual(len(got), 1)
        self.assertTrue(got[0].startswith('CMakeLists.txt:3: '))

    def test_a_marker_with_no_reason_does_not_allow_it(self):
        self.assertEqual(len(flags.findings('t.py', ["'%s'  # exceptions-off:" % NO_EXC])), 1)


class Scope(unittest.TestCase):
    def test_build_files_and_scripts_are_read(self):
        for p in ('CMakeLists.txt', 'hal/x/CMakeLists.txt', 'a/b.cmake', 'tools/x.py',
                  'tools/ci.sh', 'CMakePresets.json'):
            self.assertTrue(flags.scanned(p), p)

    def test_cmake_documents_and_sources_are_not(self):
        for p in ('cmake/toolchains/x.cmake', 'plan/a.py', 'research/x/build.sh',
                  'design/x.py', 'README.md', 'src/a.cpp', 'include/a.hpp'):
            self.assertFalse(flags.scanned(p), p)

    def test_the_tree_is_clean(self):
        files = flags.tracked()
        self.assertIn('tools/ci.sh', files)
        problems = []
        for f in files:
            try:
                lines = (Path(flags.ROOT) / f).read_text(encoding='utf-8').splitlines()
            except (OSError, UnicodeDecodeError):
                continue
            problems += flags.findings(f, lines)
        self.assertEqual(problems, [])


if __name__ == '__main__':
    unittest.main()
