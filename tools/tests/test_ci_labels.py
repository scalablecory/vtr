"""tools/ci/run.py's ctest label selections match whole labels: every test also carries
build-target:<target> (cmake/vtr.cmake), and a target's name may contain a label's word
(core_example, uring_test), which an unanchored -LE would exclude."""
from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'ci'))
import run  # noqa: E402


class LabelSelections(unittest.TestCase):
    def selections(self):
        return [(preset, args[1]) for preset, args in run.PRESETS if args[0] in ('-L', '-LE')]

    def test_there_are_label_selections(self):
        self.assertGreater(len(self.selections()), 5)

    def test_each_matches_its_labels_whole_and_no_build_target(self):
        for preset, rx in self.selections():
            words = re.findall(r'[a-z][a-z-]*', rx)
            for word in words:
                self.assertTrue(re.search(rx, word), (preset, rx, word))
                for label in ('build-target:%s' % word, 'build-target:core_%s_test' % word,
                              '%s-x' % word):
                    self.assertFalse(re.search(rx, label), (preset, rx, label))


if __name__ == '__main__':
    unittest.main()
