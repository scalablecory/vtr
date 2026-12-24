"""tools/ci.sh build-test: the first failure stops the run, and --keep-going reports every
preset. A fake `cmake` first on PATH fails each configure at once, so nothing builds; the
logs go to a temporary directory (VTR_CI_LOGS)."""
import os
from pathlib import Path
import re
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
        for args in (['deps', '--bogus'], ['compliance', 'tcp'], ['tidy', '--full']):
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
                '#!/bin/sh\ncase "$1" in *run.py) ;; *) exit 0 ;; esac\n'
                'echo "run.py ctest: fake: 3 tests"\n'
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
        self.assertRegex(lines[0], r'^ci: \[ok\] build-test fake \(\d+ s\); log: '
                                   + re.escape(os.path.join(tmp, 'logs', 'build-test_fake.log'))
                                   + '$')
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

    # What needs the configured linux-gcc, and the unit tests that read no document.
    # The tool tests are those the change reaches, or with --full every one.
    LEFT_OUT = ['tools/ci/unit_tests.py --affected',
                'tools/check-deps/check_deps.py build/linux-gcc',
                'tools/tests/build_target_labels.py --configured --check',
                'tools/check-deps/typeinfo_names.py', 'tools/cmake_tests.py --self-test']
    FULL = ['tools/ci/unit_tests.py'] + LEFT_OUT[1:]

    def run_reach(self, status, *args):
        """(process, calls) of a deps for which deps_reach.py exits with `status`."""
        fake = Path(self.dir.name, 'bin', 'python3')
        fake.write_text('#!/bin/sh\necho "$*" >>"%s"\ncase "$*" in *deps_reach.py) '
                        'echo "[skip] deps: a thing: a reason"; exit %d ;; esac\n'
                        % (self.calls, status))
        p = subprocess.run(['sh', str(CI), 'deps', *args], env=self.env, capture_output=True,
                           text=True, timeout=60)
        return p, self.calls.read_text().splitlines()

    def test_documents_alone_leave_out_what_reads_none_and_say_so(self):
        p, calls = self.run_reach(10)
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertEqual([c for c in calls if c in self.LEFT_OUT or 'preset' in c], [])
        self.assertEqual(calls[-1], 'tools/ci/unit_tests.py --documents')
        for kept in ('tools/check-deps/docs_check.py', 'tools/plan.py check',
                     'tools/mutate.py --check-spec', 'tools/lint/source_lint.py --all'):
            self.assertIn(kept, calls)
        self.assertEqual(p.stdout.splitlines()[1:], ['    [skip] deps: a thing: a reason'])

    def test_any_other_status_of_the_question_runs_everything(self):
        for status in (0, 1, 2, 9, 11, 126):
            _, calls = self.run_reach(status)
            self.assertEqual([c for c in calls if c in self.LEFT_OUT], self.LEFT_OUT, status)
            self.assertNotIn('tools/ci/unit_tests.py --documents', calls)
            self.calls.unlink()

    def test_full_runs_everything_and_asks_nothing(self):
        p, calls = self.run_reach(10, '--full')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual([c for c in calls if c in self.FULL], self.FULL)
        self.assertNotIn('tools/ci/deps_reach.py', calls)
        self.assertNotIn('tools/ci/unit_tests.py --affected', calls)

    def test_each_part_s_time_is_on_a_line_of_the_log(self):
        p, _ = self.run_reach(0)
        log = Path(re.search(r'log: (/\S+)$', p.stdout, re.M)[1]).read_text().splitlines()
        times = [line for line in log if line.startswith('[time] deps: ')]
        self.assertEqual([re.sub(r' \d+ s$', ' N s', t) for t in times], [
            '[time] deps: the documents and sources done at N s',
            '[time] deps: the linux-gcc configure done at N s',
            '[time] deps: the tool tests done at N s'])

    def test_a_failure_among_the_kept_checks_or_the_document_tests_fails(self):
        for failing in ('mutate.py --self-test', 'unit_tests.py --documents'):
            fake = Path(self.dir.name, 'bin', 'python3')
            fake.write_text('#!/bin/sh\ncase "$*" in *deps_reach.py) exit 10 ;; *"%s") '
                            'exit 1 ;; esac\n' % failing)
            p = subprocess.run(['sh', str(CI), 'deps'], env=self.env, capture_output=True,
                               text=True, timeout=60)
            self.assertEqual(p.returncode, 1, failing)

    def test_compliance_no_longer_repeats_the_decisions_check(self):
        p = subprocess.run(['sh', str(CI), 'compliance'], env=self.env, capture_output=True,
                           text=True, timeout=60)
        self.assertEqual(p.returncode, 0, p.stdout)
        calls = self.calls.read_text().splitlines()
        self.assertIn('tools/compliance/compliance.py check', calls)
        self.assertNotIn('tools/decisions.py check', calls)


class DepsLogs(unittest.TestCase):
    """What a failed `ci.sh deps` leaves: the names of the unit tests that failed, near its
    last line, and a log no other run overwrites. The fake `python3` runs the script named
    by VTR_FAKE_TESTS in place of the tools' unit tests. ci.sh runs in a repository of the
    test's own: it says so in the log when the checkout's build tree is out of date."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.ci = Path(self.dir.name, 'tree', 'tools', 'ci.sh')
        self.ci.parent.mkdir(parents=True)
        self.ci.write_text(CI.read_text())
        subprocess.run(['git', 'init', '-q', str(self.ci.parents[1])], check=True)
        bin_dir = Path(self.dir.name, 'bin')
        bin_dir.mkdir()
        for tool, body in (('cmake', ''), ('python3', 'case "$*" in tools/ci/unit_tests.py*) '
                                           'exec sh "$VTR_FAKE_TESTS" ;; esac\n')):
            (bin_dir / tool).write_text('#!/bin/sh\n' + body)
            (bin_dir / tool).chmod(0o755)
        self.logs = Path(self.dir.name, 'logs')
        self.env = dict(os.environ, PATH='%s:%s' % (bin_dir, os.environ['PATH']),
                        VTR_CI_LOGS=str(self.logs))
        for k in ('VTR_CI_VERBOSE', 'GITHUB_ACTIONS'):
            self.env.pop(k, None)

    def deps(self, tests):
        """(exit status, output lines) of a deps whose unit tests are the shell text TESTS."""
        script = Path(self.dir.name, 'tests-%d.sh' % len(tests))
        script.write_text(tests)
        p = subprocess.run(['sh', str(self.ci), 'deps'], capture_output=True, text=True,
                           timeout=60, env=dict(self.env, VTR_FAKE_TESTS=str(script)))
        return p.returncode, p.stdout.splitlines()

    def log_of(self, lines):
        """The log a run's output names."""
        return Path(re.search(r'log: (/\S+)$', '\n'.join(lines), re.M)[1])

    @staticmethod
    def text(log):
        """A log's text without the lines that time the stage's parts."""
        return ''.join(l for l in log.read_text().splitlines(True) if not l.startswith('[time]'))

    def test_the_failed_tests_are_named_in_the_last_lines(self):
        status, lines = self.deps(
            'echo "FAIL: test_x (test_a.A.test_x) (argv=(1, 2))"\n'
            'echo "FAIL: test_x (test_a.A.test_x) (argv=(3, 4))"\n'
            'echo "ERROR: test_y (test_b.B.test_y)"\necho "Some doc (of.a test)"\n'
            'for i in 1 2 3 4 5 6 7 8 9; do echo "filler $i"; done\nexit 1\n')
        self.assertEqual(status, 1)
        # A gate shows only the last 12 lines, and a tier the last 6.
        self.assertEqual(lines[-2], '    failed tests: test_a.A.test_x; test_b.B.test_y')
        self.assertIn('    FAIL: test_x (test_a.A.test_x) (argv=(1, 2))', lines)

    def test_many_failed_tests_are_counted_past_five(self):
        _, lines = self.deps('for i in 1 2 3 4 5 6 7; do echo "FAIL: t$i (m.C.t$i)"; done\n'
                             'exit 1\n')
        self.assertEqual(lines[-2], '    failed tests: m.C.t1; m.C.t2; m.C.t3; m.C.t4; '
                                    'm.C.t5; and 2 more')

    def test_a_failure_with_no_unit_test_names_none(self):
        _, lines = self.deps('echo "ERROR: no build"\nexit 1\n')
        self.assertNotIn('failed tests', '\n'.join(lines))

    def test_a_failed_log_survives_the_runs_after_it(self):
        _, lines = self.deps('echo "the only record"\nexit 1\n')
        failed = self.log_of(lines)
        self.assertEqual(self.text(self.logs / 'deps.log'), 'the only record\n')
        status, lines = self.deps('echo passed\n')
        self.assertEqual((status, len(lines)), (0, 1))
        self.assertEqual(self.log_of(lines), self.logs / 'deps.log')
        self.assertEqual(self.text(self.logs / 'deps.log'), 'passed\n')
        self.deps('echo "failed again"\nexit 1\n')
        self.assertEqual(self.text(failed), 'the only record\n')

    def test_a_run_beside_a_failing_one_leaves_its_log_whole(self):
        """The second run starts and ends while the first's unit tests run."""
        inner = Path(self.dir.name, 'inner.sh')
        inner.write_text('echo "the run beside it"\n')
        _, lines = self.deps('echo before\nVTR_FAKE_TESTS=%s sh %s deps >/dev/null\n'
                             'echo after\nexit 1\n' % (inner, self.ci))
        self.assertEqual(self.text(self.log_of(lines)), 'before\nafter\n')
        self.assertEqual(self.text(self.logs / 'deps.log'), 'before\nafter\n')

    def test_old_failed_logs_are_dropped_and_other_stages_kept(self):
        runs = self.logs / 'runs'
        runs.mkdir(parents=True)
        for i in range(25):
            for name in ('deps', 'deps-extra'):
                log = runs / ('%s-20200101-0000%02d-1.log' % (name, i))
                log.write_text('old\n')
                os.utime(log, (i, i))
        self.deps('exit 1\n')
        left = sorted(p.name for p in runs.glob('deps-2*'))
        self.assertEqual(len(left), 20)
        self.assertEqual(left[0], 'deps-20200101-000006-1.log')
        self.assertEqual(len(list(runs.glob('deps-extra-*'))), 25)


if __name__ == '__main__':
    unittest.main()
