"""tools/release/package_test.py refuses to pass with nothing to install: no released
library, a name that is not one, or a library with no public header to consume. Fixture
trees only; cmake is faked. Mutations: tools/tests/ci_run_mutations.json."""
import contextlib
import importlib.util
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
_spec = importlib.util.spec_from_file_location('package_test_subject',
                                               ROOT / 'tools/release/package_test.py')
pt = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(pt)


class Packages(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.ran = []
        self.fails = ''  # the end of the path of a program that fails
        (self.root / 'tests/consumer').mkdir(parents=True)
        (self.root / 'tests/consumer/not_in_one_program.txt').write_text(
            '# a comment\nvtr/alpha/alone.hpp  # goes alone\n')
        for name, value in (('ROOT', str(self.root)), ('OUT', str(self.root / 'out')),
                            ('PREFIX', str(self.root / 'out/prefix')), ('run', self.run_cmd)):
            p = patch.object(pt, name, value)
            p.start()
            self.addCleanup(p.stop)

    def run_cmd(self, cmd, log, cwd=None):
        self.ran.append(cmd)
        if self.fails and cmd[0].endswith(self.fails):
            return False
        # The next minor's consumer does not find the package; everything else works.
        return not (cmd[1:2] == ['-S'] and cmd[2].endswith('/consumer-0.2'))

    def library(self, name, status='preview (0.1.0)', header=True):
        d = self.root / 'libraries/x' / name
        (d / 'include/vtr' / name).mkdir(parents=True)
        (d / 'CMakeLists.txt').write_text('')
        (d / 'README.md').write_text('# %s\n\nStatus: %s\n' % (name, status))
        if header:
            (d / 'include/vtr' / name / 'a.hpp').write_text('#pragma once\n')

    def main(self, *argv):
        out = io.StringIO()
        with patch.object(sys, 'argv', ['package_test.py'] + list(argv)), \
                contextlib.redirect_stdout(out):
            return pt.main(), out.getvalue().splitlines()

    def test_a_released_library_is_installed_and_consumed(self):
        self.library('alpha')
        self.library('beta', status='experimental (0.1.0)')
        status, out = self.main()
        self.assertEqual(status, 0, out)
        self.assertEqual(out[-1], 'packages: all 1 installed and consumed')
        self.assertTrue(out[0].startswith('[ok] package alpha 0.1.0 '), out)

    def test_the_consumer_takes_a_page_where_the_package_brings_the_source(self):
        self.library('alpha')
        detail = self.root / 'libraries/x/alpha/include/vtr/alpha/detail'
        detail.mkdir()
        (detail / 'part.hpp').write_text('#error "not public"\n')
        (detail.parent / 'alone.hpp').write_text('#error "not in one program"\n')
        self.main()
        consumer = self.root / 'out/alpha/consumer-0.1.0'
        self.assertIn('if(TARGET vtr::system-pages)\n'
                      '  target_compile_definitions(consumer PRIVATE TAKES_A_PAGE)\n',
                      (consumer / 'CMakeLists.txt').read_text())
        self.assertIn('#include <vtr/alpha/a.hpp>\n', (consumer / 'main.cpp').read_text())
        self.assertNotIn('detail', (consumer / 'main.cpp').read_text())
        self.assertNotIn('alone', (consumer / 'main.cpp').read_text())
        self.assertIn('vtr::alloc::pages::allocate(1)', (consumer / 'main.cpp').read_text())

    def test_a_consumer_that_fails_when_run_fails(self):
        self.library('alpha')
        self.fails = 'out/alpha/consumer-0.1.0/build/consumer'
        status, out = self.main()
        self.assertEqual(status, 1)
        self.assertIn(': consumer fails: a memory page could not be taken', out[0])

    def test_no_released_library_fails(self):
        self.library('beta', status='experimental (0.1.0)')
        status, out = self.main()
        self.assertEqual(status, 1)
        self.assertEqual(out, ['packages: no released library (Status: preview or stable) '
                               'under libraries/ or hal/'])
        self.assertEqual(self.ran, [])

    def test_a_name_that_is_not_a_released_library_is_refused(self):
        self.library('alpha')
        status, out = self.main('alpah')
        self.assertEqual((status, out), (2, ['packages: not a released library: alpah']))
        self.assertEqual(self.ran, [])

    def test_help_prints_the_usage_and_installs_nothing(self):
        self.library('alpha')
        (self.root / 'out/prefix').mkdir(parents=True)
        for argv in (['--help'], ['alpha', '-h']):
            status, out = self.main(*argv)
            self.assertEqual(status, 0, argv)
            self.assertIn('Usage: package_test.py [NAME...]   (default: every released library)',
                          out)
            self.assertEqual(self.ran, [])
            self.assertTrue((self.root / 'out/prefix').is_dir())  # not deleted

    def test_a_library_with_no_public_header_fails(self):
        self.library('alpha', header=False)
        status, out = self.main('alpha')
        self.assertEqual(status, 1)
        self.assertIn(': no public header under include/ (build/packages/alpha/log.txt)', out[0])
        self.assertEqual(out[-1], 'packages: 1 of 1 failed')
        self.assertEqual(self.ran, [])


if __name__ == '__main__':
    unittest.main()
