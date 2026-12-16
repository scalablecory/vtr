"""tools/tests/build_target_labels.py --check: every ctest test names what `check.py test`
builds for it, or is held in the ratchet; the ratchet only shrinks. Run on a fixture
build tree and ratchet, with ctest's test list given."""
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import tempfile
import unittest

TOOL = Path(__file__).resolve().parent / 'build_target_labels.py'
spec = importlib.util.spec_from_file_location('build_target_labels', TOOL)
btl = importlib.util.module_from_spec(spec)
spec.loader.exec_module(btl)


def test(name, command=None, labels=None):
    props = [{'name': 'LABELS', 'value': labels}] if labels is not None else []
    return {'name': name, 'command': command or [], 'properties': props}


class Check(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.build = self.root / 'build' / 'linux-gcc'
        sub = self.build / 'vtr' / 'web-app'
        sub.mkdir(parents=True)
        # ctest's JSON omits the command of a binary not built yet; the file names it.
        (sub / 'CTestTestfile.cmake').write_text(
            'add_test([=[m1_sim_week]=] "%s/m1_sim" "seven virtual days")\n' % sub)
        self.ratchet = self.root / 'unlabelled.json'
        self.tests = [
            test('core_test', labels=['build-target:core_test']),
            test('regs_refused_1', ['/usr/bin/g++-14', '-fsyntax-only'], ['build-nothing']),
            test('tcp_test', [str(self.build / 'vtr' / 'tcp' / 'tcp_test')]),
            test('m1_sim_week', labels=['m1', 'sim']),
            test('m1_linux_tap', ['/usr/bin/python3', 'm1_test.py'], ['m1', 'netns']),
            test('odd', ['/usr/bin/python3', 'x.py'], ['build-target:a b']),
        ]

    def tearDown(self):
        self.tmp.cleanup()

    def run_check(self, held, prune=False):
        self.ratchet.write_text(json.dumps({'_doc': 'x', 'linux-gcc': held}))
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = btl.cmd_check('linux-gcc', str(self.ratchet), prune, root=str(self.root),
                                 tests=self.tests)
        return code, out.getvalue().splitlines()

    def test_only_tests_naming_no_target_are_found(self):
        code, lines = self.run_check([])
        self.assertEqual(code, 1)
        failed = sorted(l.split()[1].rstrip(':') for l in lines if l.startswith('[FAIL]'))
        self.assertEqual(failed, ['m1_linux_tap', 'odd'])
        self.assertIn('invalid build-target label', next(l for l in lines if ' odd:' in l))
        self.assertEqual(lines[-1], 'build_target_labels: 2 of 6 linux-gcc tests name no '
                         'targets, 0 held in the ratchet')

    def test_held_tests_pass(self):
        code, lines = self.run_check(['m1_linux_tap', 'odd'])
        self.assertEqual(code, 0, lines)
        self.assertEqual(len(lines), 1)

    def test_a_held_test_that_names_its_targets_now_fails(self):
        code, lines = self.run_check(['m1_linux_tap', 'odd', 'core_test', 'gone_test'])
        self.assertEqual(code, 1)
        stale = sorted(l.split()[1].rstrip(':') for l in lines
                       if l.startswith('[FAIL]') and 'held in the ratchet' in l)
        self.assertEqual(stale, ['core_test', 'gone_test'])

    def test_prune_drops_the_stale_entries(self):
        code, lines = self.run_check(['core_test', 'm1_linux_tap', 'odd'], prune=True)
        self.assertEqual(code, 0, lines)
        self.assertIn('dropped 1 tests', lines[0])
        self.assertEqual(json.loads(self.ratchet.read_text()),
                         {'_doc': 'x', 'linux-gcc': ['m1_linux_tap', 'odd']})

    def test_prune_still_fails_on_a_new_unlabelled_test(self):
        code, lines = self.run_check(['core_test', 'm1_linux_tap'], prune=True)
        self.assertEqual(code, 1)
        self.assertTrue(any(l.startswith('[FAIL] odd:') for l in lines), lines)


if __name__ == '__main__':
    unittest.main()
