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


class Usage(unittest.TestCase):
    """tools/ci.sh with no arguments prints its usage and fails; it starts no tier. A fake
    `python3` first on PATH records any call, so a tier that started would show."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        bin_dir = Path(self.dir.name, 'bin')
        bin_dir.mkdir()
        self.calls = Path(self.dir.name, 'calls')
        fake = bin_dir / 'python3'
        fake.write_text('#!/bin/sh\necho "$*" >>"%s"\n' % self.calls)
        fake.chmod(0o755)
        self.env = dict(os.environ, PATH='%s:%s' % (bin_dir, os.environ['PATH']),
                        VTR_CI_LOGS=os.path.join(self.dir.name, 'logs'))

    def tearDown(self):
        self.dir.cleanup()

    def run_ci(self, *args):
        return subprocess.run(['sh', str(CI)] + list(args), env=self.env,
                              capture_output=True, text=True, timeout=60)

    def test_no_arguments_print_the_usage_and_start_nothing(self):
        p = self.run_ci()
        self.assertEqual(p.returncode, 2, p.stdout + p.stderr)
        self.assertIn('build-test [--keep-going] <preset>...', p.stderr)
        self.assertIn('ci: give a tier or a stage', p.stderr)
        self.assertFalse(self.calls.exists(), 'a run started')

    def test_help_prints_the_usage_and_passes(self):
        p = self.run_ci('--help')
        self.assertEqual(p.returncode, 0, p.stderr)
        lines = p.stdout.splitlines()
        self.assertEqual(lines[0], 'CI entry point. Three tiers, each under its time limit '
                                   '(tools/ci/run.py, CLAUDE.md):')
        # The comment block alone: the file's later comments are not usage.
        self.assertEqual(lines[-1], 'under GitHub Actions) to stream the output instead.')
        self.assertFalse(self.calls.exists(), 'a run started')

    def test_help_after_a_stage_prints_the_usage_and_starts_nothing(self):
        for args in (['deps', '--help'], ['compliance', '-h'],
                     ['build-test', 'fake', '--help']):
            p = self.run_ci(*args)
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn('CI entry point.', p.stdout)
            self.assertFalse(self.calls.exists(), 'a run started: %s' % args)

    def test_a_stage_refuses_an_argument_it_would_ignore(self):
        for args in (['deps', '--bogus'], ['compliance', 'tcp']):
            p = self.run_ci(*args)
            self.assertEqual(p.returncode, 2, p.stdout)
            self.assertIn('ci: %s takes no argument: %s' % tuple(args), p.stderr)
            self.assertFalse(self.calls.exists(), 'a run started: %s' % args)

    def test_a_tier_and_its_arguments_go_to_the_runner(self):
        p = self.run_ci('outer', '--help')
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(self.calls.read_text(), 'tools/ci/run.py outer --help\n')


class LoadTimeout(unittest.TestCase):
    """A preset whose ctest run passed after a QEMU test passed alone shows the load
    timeout under its [ok] line. Fake `cmake` and `python3` succeed; the python3 prints
    what `run.py ctest` prints."""

    def test_the_load_timeout_line_shows_under_ok(self):
        with tempfile.TemporaryDirectory() as tmp:
            bin_dir = Path(tmp, 'bin')
            bin_dir.mkdir()
            (bin_dir / 'cmake').write_text('#!/bin/sh\nexit 0\n')
            (bin_dir / 'python3').write_text(
                '#!/bin/sh\necho "run.py ctest: fake: 3 tests"\n'
                'echo "run.py ctest: load timeout (passed alone in 41 s): rpi_3b_sd_qemu"\n')
            for f in bin_dir.iterdir():
                f.chmod(0o755)
            env = dict(os.environ, PATH='%s:%s' % (bin_dir, os.environ['PATH']),
                       VTR_CI_LOGS=os.path.join(tmp, 'logs'))
            for k in ('VTR_CI_VERBOSE', 'GITHUB_ACTIONS'):
                env.pop(k, None)
            p = subprocess.run(['sh', str(CI), 'build-test', 'fake'], env=env,
                               capture_output=True, text=True, timeout=60)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        lines = p.stdout.splitlines()
        self.assertRegex(lines[0], r'^ci: \[ok\] build-test fake \(\d+ s\)$')
        self.assertEqual(lines[1:], ['    load timeout (passed alone in 41 s): rpi_3b_sd_qemu'])


class Deps(unittest.TestCase):
    """tools/ci.sh deps runs the compliance citation scan and the decisions check, and fails
    when either fails. A fake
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

    def test_deps_runs_the_decisions_check_and_fails_with_it(self):
        p, calls = self.run_deps()
        self.assertIn('tools/decisions.py check', calls)
        self.env['VTR_FAKE_FAIL'] = 'decisions.py check'
        self.calls.unlink()
        p, calls = self.run_deps()
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertEqual(calls[-1], 'tools/decisions.py check')

    def test_compliance_no_longer_repeats_the_decisions_check(self):
        p = subprocess.run(['sh', str(CI), 'compliance'], env=self.env, capture_output=True,
                           text=True, timeout=60)
        self.assertEqual(p.returncode, 0, p.stdout)
        calls = self.calls.read_text().splitlines()
        self.assertIn('tools/compliance/compliance.py check', calls)
        self.assertNotIn('tools/decisions.py check', calls)


if __name__ == '__main__':
    unittest.main()
