"""check.py lint runs `mutate.py --check-spec` on the specs a change touches: a spec that
changed, and one quoting a file that changed (its `from` may have moved)."""
import argparse
import contextlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check

SPECS = {
    'libraries/a/tests/mutations.json': [{'file': 'libraries/a/src/a.cpp', 'from': 'x'}],
    'tools/tests/b_mutations.json': [{'file': 'tools/b.py', 'from': 'y'},
                                     {'file': 'tools/c.py', 'from': 'z'}],
    'tools/tests/broken_mutations.json': None,
}


class TouchedSpecs(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        for spec, entries in SPECS.items():
            path = Path(self.tmp.name, spec)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('{not json' if entries is None else json.dumps(entries))
        self.patches = [patch.object(check, 'ROOT', self.tmp.name),
                        patch.object(check, 'LOGS', os.path.join(self.tmp.name, 'logs')),
                        patch.object(check.spec_tools, 'tracked_specs',
                                     return_value=sorted(s for s in SPECS if 'broken' not in s))]
        for p in self.patches:
            p.start()

    def tearDown(self):
        for p in self.patches:
            p.stop()
        self.tmp.cleanup()

    def test_a_spec_quoting_a_changed_file(self):
        self.assertEqual(check.touched_specs(['tools/c.py']), ['tools/tests/b_mutations.json'])

    def test_a_changed_spec(self):
        self.assertEqual(check.touched_specs(['libraries/a/tests/mutations.json']),
                         ['libraries/a/tests/mutations.json'])

    def test_an_unrelated_change_touches_none(self):
        self.assertEqual(check.touched_specs(['libraries/z/src/z.cpp', 'README.md']), [])

    def test_an_unreadable_spec_is_checked(self):
        with patch.object(check.spec_tools, 'tracked_specs',
                          return_value=['tools/tests/broken_mutations.json']):
            self.assertEqual(check.touched_specs(['x.py']), ['tools/tests/broken_mutations.json'])

    def lint(self, files, spec_status):
        calls = []

        def run(cmd, log, timeout=None, env=None):
            calls.append(cmd)
            if 'tools/mutate.py' not in cmd:
                return 0, '$ clang-format\n', 0.1  # the format step passes
            return spec_status, '$ cmd\n[STALE] a spec\n', 0.1
        args = argparse.Namespace(files=files, all=False, base=None, fix=False,
                                  format_only=True)
        with patch.object(check, 'run', side_effect=run), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            code = check.cmd_lint(args)
        return code, calls, out.getvalue()

    def test_lint_runs_check_spec_on_the_touched_specs(self):
        code, calls, out = self.lint(['tools/b.py', 'libraries/a/src/a.cpp'], 0)
        self.assertEqual(calls[0][1:], ['tools/mutate.py', '--check-spec',
                                        'libraries/a/tests/mutations.json',
                                        'tools/tests/b_mutations.json'])
        self.assertIn('[ok] mutation specs (2 touched)', out)

    def test_a_stale_spec_fails_lint_with_no_cpp_change(self):
        code, calls, out = self.lint(['tools/b.py'], 1)
        self.assertEqual(code, 1)
        self.assertIn('[FAIL] mutation specs (1 touched)', out)
        self.assertIn('[STALE] a spec', out)

    def test_a_stale_spec_fails_lint_with_a_cpp_change(self):
        Path(self.tmp.name, 'libraries/a/src').mkdir(parents=True)
        Path(self.tmp.name, 'libraries/a/src/a.cpp').write_text('int a;\n')
        with patch.object(check, 'lint_source', return_value=True):
            code, calls, out = self.lint(['libraries/a/src/a.cpp'], 1)
        self.assertEqual(code, 1, out)
        self.assertIn('[FAIL] mutation specs', out)
        self.assertIn('[ok] format', out)
        code, calls, out = self.lint(['libraries/a/src/a.cpp'], 0)
        self.assertEqual(code, 0, out)

    def test_no_touched_spec_runs_nothing(self):
        code, calls, out = self.lint(['README.md'], 1)
        self.assertEqual((code, calls), (0, []))


if __name__ == '__main__':
    unittest.main()
