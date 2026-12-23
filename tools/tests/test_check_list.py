"""check.py list --exact NAME: only NAME's own component, tests, headers and cases, not
every name that contains NAME (`sd` matched gpsdo and mdns_sd)."""
import argparse
import contextlib
import io
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check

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
        m = check.exact_match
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
                patch.object(check, 'list_test_names', return_value=(TESTS, None)), \
                patch.object(check, 'test_marks',
                             return_value={'sd_test': '  (builds an image)'}), \
                patch.object(check.subprocess, 'run', return_value=git), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            check.cmd_list(args)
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


if __name__ == '__main__':
    unittest.main()
