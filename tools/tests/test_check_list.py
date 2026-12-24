"""check.py list --exact NAME: only NAME's own component, tests, headers and cases, not
every name that contains NAME (`sd` matched gpsdo and mdns_sd)."""
import argparse
import contextlib
import io
import os
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check
import listing

COMPONENTS = [('sd', 'libraries/storage/sd', ['sd'], 'vtr::sd'),
              ('gpsdo', 'libraries/time/gpsdo', ['gpsdo'], 'vtr::gpsdo'),
              ('mdns', 'libraries/net/mdns', ['mdns'], 'vtr::mdns')]
TESTS = ['sd_test', 'sd_fuzz_replay', 'sdhci_test', 'gpsdo_test', 'mdns_sd_test']
FILES = ['libraries/storage/sd/include/vtr/sd/card.hpp',
         'libraries/storage/sd/include/vtr/sd/detail/card_impl.hpp',
         'libraries/time/gpsdo/include/vtr/gpsdo/gpsdo.hpp',
         'libraries/net/mdns/include/vtr/mdns/sd.hpp',
         'hal/sdhci/include/vtr/sdhci/sdhci.hpp']


class Exact(unittest.TestCase):
    def test_exact_match(self):
        m = listing.exact_match
        self.assertTrue(m('comp', 'sd', 'sd'))
        self.assertFalse(m('comp', 'sd', 'sdhci'))
        self.assertTrue(m('test', 'sd', 'sd_test'))
        self.assertTrue(m('test', 'sd', 'sd'))
        self.assertFalse(m('test', 'sd', 'mdns_sd_test'))
        self.assertFalse(m('test', 'sd', 'sdhci_test'))
        self.assertTrue(m('header', 'sd', 'libraries/storage/sd/include/vtr/sd/card.hpp'))
        self.assertTrue(m('header', 'sd', 'libraries/net/mdns/include/vtr/mdns/sd.hpp'))
        self.assertFalse(m('header', 'sd', 'hal/sdhci/include/vtr/sdhci/sdhci.hpp'))
        self.assertTrue(m('case', 'sd', 'sd: a card answers'))
        self.assertFalse(m('case', 'sd', 'mdns: sd answers'))

    def listing(self, exact):
        args = argparse.Namespace(substr='sd', preset='linux-gcc', limit=100, exact=exact)
        git = subprocess.CompletedProcess([], 0, '\n'.join(FILES), '')
        with patch.object(check, 'components', return_value=COMPONENTS), \
                patch.object(listing, 'list_test_names', return_value=(TESTS, None)), \
                patch.object(listing, 'test_marks',
                             return_value={'sd_test': '  (builds an image)'}), \
                patch.object(listing.subprocess, 'run', return_value=git), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            listing.cmd_list(args)
        self.assertIn('test   sd_test  (builds an image)\n', out.getvalue())
        return [line.split()[1] for line in out.getvalue().splitlines()]

    def test_list_exact_keeps_only_the_names_own(self):
        self.assertEqual(self.listing(True), [
            'sd', 'sd_test', 'sd_fuzz_replay', 'libraries/storage/sd/include/vtr/sd/card.hpp',
            'libraries/storage/sd/include/vtr/sd/detail/card_impl.hpp',
            'libraries/net/mdns/include/vtr/mdns/sd.hpp'])

    def test_list_without_exact_matches_substrings(self):
        got = self.listing(False)
        self.assertIn('gpsdo', got)
        self.assertIn('mdns_sd_test', got)
        self.assertIn('hal/sdhci/include/vtr/sdhci/sdhci.hpp', got)


# The tests a preset has, and the directories whose CMake files add them.
DIRS = {'linux-gcc': {'async_io_test': 'libraries/io/async-io',
                      'async-io_footprint': 'libraries/io/async-io',
                      'address_text_fuzz_replay': 'libraries/io/async-io/fuzz',
                      'async_io2_test': 'libraries/io/async-io2'},
        'kvm-x86_64': {'m1_uefi': 'platforms/x86_64-uefi', 'm1_a': 'platforms/x86_64-uefi',
                       'm1_b': 'platforms/x86_64-uefi', 'm1_c': 'platforms/x86_64-uefi'}}
PLACES = {'async-io': 'libraries/io/async-io', 'x86_64-uefi': 'platforms/x86_64-uefi'}


class Tests(unittest.TestCase):
    """`list --tests`, `--exact` of a hyphenated component, and what a list that shows
    nothing, or not everything, says."""

    def setUp(self):
        # A directory is named from where `check.py` runs: the checkout's root, as a
        # developer runs it (unit_tests.py starts each file elsewhere).
        self.addCleanup(os.chdir, os.getcwd())
        os.chdir(check.ROOT)

    def run_list(self, **kw):
        args = argparse.Namespace(substr=None, preset='linux-gcc', limit=100, exact=False,
                                  tests=None)
        vars(args).update(kw)
        git = subprocess.CompletedProcess([], 0, '\n'.join(FILES), '')
        with patch.object(check, 'components', return_value=COMPONENTS), \
                patch.object(check, 'component_dir', side_effect=PLACES.get), \
                patch.object(listing, 'list_test_names',
                             side_effect=lambda p: (list(DIRS.get(p, {})), 'a note')), \
                patch.object(listing.cmake_tests, 'test_dirs',
                             side_effect=lambda p, root: DIRS.get(p, {})), \
                patch.object(listing, 'test_marks', return_value={}), \
                patch.object(listing.subprocess, 'run', return_value=git), \
                contextlib.redirect_stdout(io.StringIO()) as out, \
                contextlib.redirect_stderr(io.StringIO()) as err:
            status = listing.cmd_list(args)
        return status, out.getvalue(), err.getvalue()

    def test_tests_of_a_component_or_a_directory_are_one_line_for_check_py_test(self):
        for what in ('async-io', 'libraries/io/async-io', 'libraries/io/async-io/'):
            with patch.object(listing.os.path, 'isdir', return_value=True):
                status, out, err = self.run_list(tests=what)
            self.assertEqual((status, out), (
                0, 'async_io_test,async-io_footprint,address_text_fuzz_replay\n'), what)
            self.assertIn('a note', err)

    def test_tests_that_a_regular_expression_finds(self):
        self.assertEqual(self.run_list(tests='^async_io.*_test$')[:2],
                         (0, 'async_io_test,async_io2_test\n'))
        self.assertEqual(self.run_list(tests='[')[:2], (2, ''))

    def test_no_test_names_the_presets_that_have_one(self):
        for what in ('x86_64-uefi', 'm1_'):
            status, out, err = self.run_list(tests=what)
            self.assertEqual((status, out), (1, ''))
            self.assertIn('; on kvm-x86_64: m1_uefi, m1_a, m1_b, ...\n', err)
        status, out, _ = self.run_list(substr='m1_uefi')
        self.assertEqual(status, 1)
        self.assertIn("nothing matches 'm1_uefi'; on kvm-x86_64: m1_uefi\n", out)

    def test_exact_takes_the_components_tests_whatever_their_names(self):
        status, out, _ = self.run_list(substr='async-io', exact=True)
        self.assertEqual([line.split()[1] for line in out.splitlines()[:-1]],
                         ['async_io_test', 'async-io_footprint', 'address_text_fuzz_replay'])
        with patch.dict(PLACES, clear=True):  # a name that is no component's
            _, out, _ = self.run_list(substr='async-io', exact=True)
        self.assertEqual([line.split()[1] for line in out.splitlines()[:-1]],
                         ['async_io_test', 'async-io_footprint'])

    def test_what_the_limit_hides_is_counted_by_kind(self):
        self.assertIn('(10 more: 1 comp, 4 test, 5 header; narrow', self.run_list(limit=2)[1])


if __name__ == '__main__':
    unittest.main()
