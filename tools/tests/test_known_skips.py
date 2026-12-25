"""tools/known_skips.py: the tests that skipped in ctest's output, their reasons, and which of
them a machine is known for. Mutations: tools/tests/merge_mutations.json."""
import json
from pathlib import Path
import re
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import known_skips  # noqa: E402

OUT = '''test 3
    Start 3: disk_test
3: disk case one
3: skipped: mkfs is not installed
3: SKIPPED: case one
3: skipped: mkfs is not installed
3: SKIPPED: case two
1/4 Test #3: disk_test ...................   Passed    0.10 sec
    Start 14: web_qemu
14: SKIP: every other check passed; not run: no curl
2/4 Test #14: web_qemu ...................***Skipped   0.10 sec
    Start 15: quiet
3/4 Test #15: quiet ......................***Skipped   0.10 sec
    Start 16: fine
16: skipped: 0 of 4 lines
4/4 Test #16: fine .......................   Passed    0.10 sec
'''
KNOWN = [{'test': '^disk_', 'reason': 'mkfs', 'why': 'no mkfs'},
         {'test': '^web_', 'preset': '^kvm', 'reason': 'no curl', 'why': 'no curl'}]


class KnownSkips(unittest.TestCase):
    def test_the_tests_that_skipped_and_why(self):
        self.assertEqual(known_skips.skipped(OUT), {
            'disk_test': ['mkfs is not installed'] * 2,
            'web_qemu': ['every other check passed; not run: no curl'], 'quiet': []})

    def test_known_ones_apart_from_the_others(self):
        self.assertEqual(known_skips.split('kvm-x', OUT, KNOWN), (
            {'disk_test': 'no mkfs', 'web_qemu': 'no curl'}, {'quiet': []}))
        self.assertEqual(known_skips.split('linux', OUT, KNOWN)[0], {'disk_test': 'no mkfs'})

    def test_one_test_of_a_run_with_or_without_ctest(self):
        self.assertEqual(known_skips.why('kvm-x', 'web_qemu', OUT, KNOWN), 'no curl')
        self.assertIsNone(known_skips.why('linux', 'web_qemu', OUT, KNOWN))
        alone = 'skipped: mkfs is not installed\nSKIPPED: case one\n'
        self.assertEqual(known_skips.why('p', 'disk_test', alone, KNOWN), 'no mkfs')
        self.assertIsNone(known_skips.why('p', 'disk_test', alone + 'skipped: other\n', KNOWN))

    def test_one_reason_that_is_not_known_makes_it_unknown(self):
        self.assertIsNone(known_skips.why_known('p', 'disk_test', ['mkfs', 'no space'], KNOWN))
        self.assertIsNone(known_skips.why_known('p', 'other', ['mkfs'], KNOWN))
        self.assertIsNone(known_skips.why_known('p', 'disk_test', [], KNOWN))

    def test_a_machine_is_told_by_its_kernel(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d, 'k.json')
            path.write_text(json.dumps({'one': {'kernel': 'Special', 'skips': KNOWN},
                                        'two': {'kernel': 'plain', 'skips': []}}))
            self.assertEqual(known_skips.here(path, '6.1-special-WSL'), KNOWN)
            self.assertEqual(known_skips.here(path, '6.1-plain'), [])

    def test_the_data_holds_what_the_module_reads(self):
        for machine in json.loads(Path(known_skips.DATA).read_text()).values():
            re.compile(machine['kernel'])
            for skip in machine['skips']:
                self.assertLessEqual({'test', 'reason', 'why'}, set(skip))
                self.assertLessEqual(set(skip), {'test', 'reason', 'why', 'preset'})
                for field in set(skip) - {'why'}:
                    re.compile(skip[field])


if __name__ == '__main__':
    unittest.main()
