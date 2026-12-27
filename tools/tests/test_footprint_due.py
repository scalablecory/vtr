"""tools/footprint_due.py: `check.py precheck` notes what images have and no footprint diff showed.
The sources are a repository of the test's own, and what the CMake files say is given as the
interpreter would (test_preset_reach.py's `preset`). That `footprint.py diff` records what it
showed is in test_footprint.py. Mutations: footprint_mutations.json."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import footprint_due  # noqa: E402
from test_preset_reach import preset  # noqa: E402

LOW, OTHER = 'libraries/core/low', 'libraries/core/other'
HEADER, ALONE = LOW + '/include/vtr/low.hpp', OTHER + '/include/vtr/other.hpp'
TREE = {
    LOW + '/CMakeLists.txt': '', HEADER: '// It is low.\nint low();\n',
    LOW + '/tests/low.cpp': '#include <vtr/low.hpp>\n',
    OTHER + '/CMakeLists.txt': '', ALONE: 'int other();\n',
    OTHER + '/tests/other.cpp': '#include <vtr/other.hpp>\n',
    'platforms/board/CMakeLists.txt': '',
    'platforms/board/a.cpp': '#include <vtr/low.hpp>\n',
    'platforms/board/plain.cpp': '',
    'platforms/board/tests/t.cpp': '#include <vtr/other.hpp>\n',
}
IMAGES = {'web_app_uefi': ['platforms/board/a.cpp'], 'a_demo': ['platforms/board/a.cpp'],
          'plain': ['platforms/board/plain.cpp'], 'board_test': ['platforms/board/tests/t.cpp'],
          'other_test': [OTHER + '/tests/other.cpp']}


class Due(unittest.TestCase):
    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.root = os.path.realpath(there.name)
        for path, text in TREE.items():
            self.write(path, text)
        self.git('init', '-q')
        self.git('add', '-A')
        self.git('-c', 'user.name=x', '-c', 'user.email=x@x', 'commit', '-q', '-m', 'one')
        self.base = self.git('rev-parse', 'HEAD').strip()
        self.images, self.interpret = IMAGES, patch.object(
            footprint_due.cmake_tests, 'interpret', side_effect=self.read)
        self.interpret.start()
        self.addCleanup(self.interpret.stop)

    def read(self, name, root):
        if self.images is None:
            raise footprint_due.cmake_tests.Unsupported('x() is not known')
        return preset(root, self.images, {}, {})

    def write(self, path, text):
        Path(self.root, path).parent.mkdir(parents=True, exist_ok=True)
        Path(self.root, path).write_text(text)

    def git(self, *args):
        return subprocess.run(['git', *args], cwd=self.root, check=True, capture_output=True,
                              text=True).stdout

    def due(self, *changed):
        return footprint_due.due(self.root, self.base, changed)

    def shown(self, *changed, targets=('a_demo',), preset='kvm-x86_64'):
        footprint_due.record(self.root, footprint_due.digests(self.root, self.base, changed),
                             targets, preset)

    def test_a_changed_header_of_an_image_is_named_with_the_diff_to_make(self):
        self.write(HEADER, 'long low();\n')
        self.assertEqual(self.due(HEADER), (
            '[note] footprint: images have 1 changed file(s) that no footprint diff showed as they '
            'are now (%s): tools/footprint/footprint.py diff --symbols web_app_uefi -p '
            'kvm-x86_64,qemu-aarch64' % HEADER))

    def test_a_diff_ends_it_until_the_next_change(self):
        self.write(HEADER, 'long low();\n')
        self.shown(HEADER)
        self.assertIsNone(self.due(HEADER))
        self.write(HEADER, '// More of it.\nlong low();\n')
        self.assertIsNone(self.due(HEADER))
        self.write(HEADER, 'char low();\n')
        self.assertIn(HEADER, self.due(HEADER))

    def test_a_diff_of_what_does_not_have_the_file_shows_nothing(self):
        self.write(HEADER, 'long low();\n')
        self.shown(HEADER, targets=['plain'])
        self.assertIn(HEADER, self.due(HEADER))
        self.shown(HEADER, preset='linux-clang')  # a program of this machine
        self.assertIn(HEADER, self.due(HEADER))
        self.assertEqual(len(footprint_due.recorded(self.root)), 1)

    def test_what_no_image_has_is_not_named(self):
        self.write(ALONE, 'long other();\n')
        self.write(LOW + '/tests/low.cpp', 'int main() {}\n')
        self.assertIsNone(self.due(ALONE, LOW + '/tests/low.cpp', LOW + '/include/vtr/gone.hpp'))

    def test_a_changed_comment_is_no_change(self):
        self.write(HEADER, '// It is lower.\nint low();\n')
        self.assertIsNone(self.due(HEADER))

    def test_only_the_last_diffs_are_kept(self):
        self.write(HEADER, 'long low();\n')
        for _ in range(footprint_due.KEPT + 2):
            self.shown(HEADER)
        self.assertEqual(len(footprint_due.recorded(self.root)), footprint_due.KEPT)

    def test_cmake_files_that_cannot_be_read_are_said(self):
        self.write(HEADER, 'long low();\n')
        self.images = None
        self.assertIn('is not known: x() is not known', self.due(HEADER))


if __name__ == '__main__':
    unittest.main()
