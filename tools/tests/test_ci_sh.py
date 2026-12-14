"""tools/ci.sh build-test: the first failure stops the run, and --keep-going reports every
preset. A fake `cmake` first on PATH fails each configure at once, so nothing builds; the
logs go to a temporary directory (VTR_CI_LOGS)."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

CI = Path(__file__).resolve().parents[1] / 'ci.sh'


class BuildTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        bin_dir = Path(self.dir.name, 'bin')
        bin_dir.mkdir()
        fake = bin_dir / 'cmake'
        fake.write_text('#!/bin/sh\necho "fake cmake: error: refused $*"\nexit 1\n')
        fake.chmod(0o755)
        self.env = dict(os.environ, PATH='%s:%s' % (bin_dir, os.environ['PATH']),
                        VTR_CI_LOGS=os.path.join(self.dir.name, 'logs'))
        for k in ('VTR_CI_VERBOSE', 'GITHUB_ACTIONS'):
            self.env.pop(k, None)

    def tearDown(self):
        self.dir.cleanup()

    def run_ci(self, *args):
        return subprocess.run(['sh', str(CI), 'build-test'] + list(args), env=self.env,
                              capture_output=True, text=True, timeout=60)

    def test_the_first_failure_stops(self):
        p = self.run_ci('fake-a', 'fake-b')
        self.assertEqual(p.returncode, 1)
        self.assertIn('ci: [FAIL] build-test fake-a', p.stdout)
        self.assertNotIn('fake-b', p.stdout)

    def test_keep_going_reports_every_preset(self):
        p = self.run_ci('--keep-going', 'fake-a', 'fake-b')
        self.assertEqual(p.returncode, 1)
        self.assertIn('ci: [FAIL] build-test fake-a', p.stdout)
        self.assertIn('ci: [FAIL] build-test fake-b', p.stdout)
        self.assertIn('ci: [FAIL] build-test: 2 of 2 presets failed: fake-a fake-b', p.stdout)
        self.assertTrue(Path(self.env['VTR_CI_LOGS'], 'build-test_fake-b.log').exists())

    def test_keep_going_after_the_presets(self):
        p = self.run_ci('fake-a', '--keep-going')
        self.assertIn('1 of 1 presets failed: fake-a', p.stdout)

    def test_no_preset_and_an_unknown_option_are_usage_errors(self):
        self.assertEqual(self.run_ci('--keep-going').returncode, 2)
        self.assertEqual(self.run_ci('--keep-gong', 'fake-a').returncode, 2)


class Deps(unittest.TestCase):
    """tools/ci.sh deps runs the compliance citation scan, and fails when it fails. A fake
    `python3` and `cmake` first on PATH record their arguments and run nothing."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        bin_dir = Path(self.dir.name, 'bin')
        bin_dir.mkdir()
        self.calls = Path(self.dir.name, 'calls')
        for tool in ('python3', 'cmake'):
            fake = bin_dir / tool
            fake.write_text('#!/bin/sh\necho "$*" >>"%s"\n'
                            'case "$*" in *"$VTR_FAKE_FAIL"*) exit 1 ;; esac\n' % self.calls)
            fake.chmod(0o755)
        self.env = dict(os.environ, PATH='%s:%s' % (bin_dir, os.environ['PATH']),
                        VTR_CI_LOGS=os.path.join(self.dir.name, 'logs'),
                        VTR_FAKE_FAIL='no such call')
        for k in ('VTR_CI_VERBOSE', 'GITHUB_ACTIONS'):
            self.env.pop(k, None)

    def tearDown(self):
        self.dir.cleanup()

    def run_deps(self):
        p = subprocess.run(['sh', str(CI), 'deps'], env=self.env, capture_output=True,
                           text=True, timeout=60)
        return p, self.calls.read_text().splitlines() if self.calls.exists() else []

    def test_deps_runs_the_compliance_citation_scan(self):
        p, calls = self.run_deps()
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertIn('tools/compliance/compliance.py cases', calls)

    def test_a_failing_citation_scan_fails_deps(self):
        self.env['VTR_FAKE_FAIL'] = 'compliance.py cases'
        p, calls = self.run_deps()
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertIn('ci: [FAIL] deps', p.stdout)
        self.assertEqual(calls[-1], 'tools/compliance/compliance.py cases')


if __name__ == '__main__':
    unittest.main()
