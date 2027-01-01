"""tools/commit_checks.py: which checks a change needs, one status for all, and a failed
check's output, in a repository of the test's own with small scripts for the checks."""
import contextlib
import importlib.util
import io
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
_spec = importlib.util.spec_from_file_location('commit_checks', TOOLS / 'commit_checks.py')
commit_checks = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(commit_checks)

EVERY = ['plan', 'docs', 'indexes', 'decisions', 'py_lint', 'check-spec', 'mutants', 'usage',
         'lines', 'deps', 'release', 'boards', 'tool-tests']
# Stands for each check: prints its arguments and `note`, and fails when the file `fail` names it.
SCRIPT = '''import os, sys
print('ran', *sys.argv)
print(open(ROOT + 'note').read(), end='')
print('the reason', file=sys.stderr)
sys.exit(sys.argv[0] in open(ROOT + 'fail').read().split())
'''
# Stands for mutate.py: refuses when the file it reads in its directory says so.
READS = '''import subprocess, sys
print('ran', *sys.argv)
print('git says', *subprocess.run(['git', 'diff', '--name-only', '--no-renames', 'HEAD'],
                                  capture_output=True, text=True, check=True).stdout.split())
sys.exit('stale' in open('libraries/a_mutations.json').read())
'''


class CommitChecks(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(d.name)
        self.git('init', '-q')
        self.write('.gitignore', 'fail\nnote\nmessage\n')
        self.write('fail', '')
        self.write('note', '')
        for _, cmd, _ in commit_checks.CHECKS:
            self.write(cmd[0], SCRIPT.replace('ROOT', repr(d.name + '/')))
        for f in ('PLAN.md', 'plan/a.md', 'design/decisions/0001-a.md', 'research/a.md',
                  'README.md', 'tools/README.md', 'tools/a.py', 'tools/a_mutations.json',
                  'cmake/registry.json', 'libraries/a.hpp', 'libraries/a_mutations.json',
                  'libraries/a/USAGE.md', 'libraries/a/examples/a.out', 'libraries/a/README.md',
                  'libraries/a/include/vtr/a/a.hpp', 'libraries/a/tests/a.hpp',
                  'platforms/support/a.json', 'tools/check-deps/rules.json'):
            self.write(f, 'one\n')
        self.commit()

    def git(self, *args):
        return subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                              cwd=self.root, capture_output=True, text=True,
                              check=True).stdout.strip()

    def write(self, path, text):
        path = self.root / path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def commit(self):
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'c')
        return self.git('rev-parse', 'HEAD')

    def run_it(self, *args):
        """(exit status, output)"""
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = commit_checks.main(list(args), str(self.root))
        return status, out.getvalue()

    def ran(self, *args):
        """The checks that ran, all of which passed."""
        status, out = self.run_it(*args)
        self.assertEqual(status, 0, out)
        got = sorted(re.findall(r'^\[ok\] (\S+)', out, re.M), key=EVERY.index)
        skipped = re.findall(r'^\[skip\] no file that they read changed: (.*)', out, re.M)
        self.assertEqual(sorted(got + ', '.join(skipped).split(', ') * bool(skipped)),
                         sorted(EVERY), out)
        return got

    def test_a_change_runs_the_checks_that_read_it(self):
        for path, needed in (
                ('README.md', ['usage']),
                ('PLAN.md', ['plan']),
                ('plan/a.md', ['plan', 'indexes']),
                ('design/decisions/0001-a.md', ['indexes']),
                ('research/a.md', ['indexes']),
                ('tools/a.py', ['py_lint', 'check-spec', 'mutants', 'tool-tests']),
                ('tools/README.md', []),
                ('tools/a_mutations.json', ['check-spec', 'mutants']),
                ('tools/check-deps/rules.json', ['check-spec', 'deps', 'tool-tests']),
                ('cmake/registry.json',
                 ['check-spec', 'usage', 'deps', 'boards', 'tool-tests']),
                ('tools/plan.py', [c for c in EVERY if c not in ('deps', 'release', 'boards')]),
                ('libraries/a.hpp', ['check-spec', 'mutants', 'deps', 'boards']),
                ('libraries/a/include/vtr/a/a.hpp',
                 ['check-spec', 'mutants', 'deps', 'release', 'boards']),
                ('libraries/a/tests/a.hpp', ['check-spec', 'mutants', 'deps', 'boards']),
                ('libraries/a/README.md', []),
                ('platforms/support/a.json', ['check-spec', 'boards']),
                ('libraries/a_mutations.json', ['check-spec', 'mutants', 'boards']),
                ('libraries/a/USAGE.md', ['usage']),
                ('libraries/a/examples/a.out', ['check-spec', 'usage', 'boards'])):
            needed = [c for c in EVERY if c in {'docs', 'decisions', 'lines', *needed}]
            with self.subTest(path):
                text = (self.root / path).read_text()
                self.write(path, text + 'two\n')
                self.assertEqual(self.ran(), needed)
                self.git('add', '-A')
                self.assertEqual(self.ran(), needed)  # staged
                self.git('reset', '-q', '--hard')

    def test_a_new_and_a_removed_file_are_changes(self):
        self.write('tools/new.py', '')
        self.assertIn('py_lint', self.ran())
        (self.root / 'tools/new.py').unlink()
        self.git('mv', 'tools/a.py', 'tools/a.md')
        self.assertIn('py_lint', self.ran())  # under its old name

    def test_everything_runs_when_nothing_changed_or_all_is_asked(self):
        self.assertEqual(self.ran(), EVERY)
        self.write('README.md', 'two\n')
        self.assertEqual(self.ran('--all'), EVERY)

    def test_since_counts_what_the_branch_committed(self):
        base = self.git('rev-parse', 'HEAD')
        self.write('tools/a.py', 'two\n')
        self.commit()
        self.write('README.md', 'two\n')
        self.assertNotIn('py_lint', self.ran())
        self.assertIn('py_lint', self.ran('--since', base))

    def test_since_counts_from_where_the_branch_left(self):
        self.git('branch', 'other')
        self.write('README.md', 'two\n')
        self.commit()
        here = self.git('branch', '--show-current')
        self.git('checkout', '-q', 'other')
        self.write('tools/a.py', 'theirs\n')
        self.commit()
        self.git('checkout', '-q', here)
        self.assertEqual(self.ran('--since', 'other'), ['docs', 'decisions', 'usage', 'lines'])

    def test_an_unknown_revision_is_a_usage_error(self):
        with contextlib.redirect_stderr(io.StringIO()) as err, \
                self.assertRaises(SystemExit) as e:
            self.run_it('--since', 'no-such')
        self.assertEqual(e.exception.code, 2)
        self.assertIn('no-such', err.getvalue())

    def test_one_failure_fails_and_shows_its_output_whole(self):
        for name, cmd, _ in commit_checks.CHECKS:
            with self.subTest(name):
                self.write('fail', cmd[0])
                status, out = self.run_it()
                self.assertEqual(status, 1)
                self.assertEqual(re.findall(r'^\[FAIL\] (\S+)', out, re.M), [name])
                self.assertEqual(len(re.findall(r'^\[ok\]', out, re.M)), len(EVERY) - 1)
                self.assertTrue(re.search(r'^==> %s: .*\n(.*\n)*the reason\n(.*\n)*'
                                          r'==> end of %s$' % (name, name), out, re.M), out)
                self.assertEqual(out.count('ran '), 1)  # a check that passed prints a line

    def slow(self, ready='', trap=''):
        """py_lint, the plan's and the tool tests' checks: the first fails when the file `started`
        is there, the second passes after it, and the last, which makes that file, has a child
        and does not end."""
        self.write('.gitignore', 'fail\nnote\nstarted*\ncleaned\n')
        started = str(self.root / 'started')
        # Not for good: each is in a session of its own, so it would outlive a test that is killed.
        until = ('import os, sys, time\nend = time.monotonic() + 60\n'
                 'while not os.path.exists(%r) and time.monotonic() < end: time.sleep(.01)\n'
                 % started)
        self.write('tools/lint/py_lint.py', until + 'sys.exit("too long")\n')
        self.write('tools/plan.py', until + ready)
        self.write('tools/tool_tests.py', '''import signal, subprocess, sys, time
%s
child = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(30)'])
open(%r + '.new', 'w').write(str(child.pid))
import os
os.rename(%r + '.new', %r)
try:
    time.sleep(30)
finally:
    open(%r, 'w').close()
''' % (trap, started, started, started, str(self.root / 'cleaned')))
        self.commit()

    def gone(self):
        """Whether the child of the check that did not end has ended."""
        pid = (self.root / 'started').read_text()
        for _ in range(200):
            stat = Path('/proc', pid, 'stat')
            if not stat.exists() or stat.read_text().rsplit(')', 1)[1].split()[0] == 'Z':
                return True
            time.sleep(0.05)
        return False

    def test_the_first_failure_ends_the_long_checks_after_a_while(self):
        self.slow()
        start = time.monotonic()
        with mock.patch.object(commit_checks, 'GRACE', 5):
            status, out = self.run_it()
        self.assertEqual(status, 1)
        self.assertLess(time.monotonic() - start, 28)  # its child would hold the output for 30
        self.assertRegex(out, r'(?m)^\[note\] ended 5 s after the first failure, so not known: '
                              r'tool-tests \(-k waits for all\)\nfailed: py_lint$')
        self.assertIn('\ntoo long\n==> end of py_lint\n', out)
        # What was not long is told all the same.
        self.assertEqual(len(re.findall(r'^\[ok\]', out, re.M)), len(EVERY) - 2)
        self.assertTrue((self.root / 'cleaned').exists())  # ended as ^C does
        self.assertTrue(self.gone())

    def test_the_time_counts_from_the_first_failure(self):
        self.write('late.py', 'import sys, time\ntime.sleep(float(sys.argv[1]))\nsys.exit(1)\n')
        todo = {'at %g' % (n / 2): ['late.py', str(n / 2)] for n in range(13)}
        with mock.patch.object(commit_checks, 'GRACE', 1.5), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            failed = commit_checks.run_all(todo, str(self.root), False)
        self.assertEqual(failed[0], 'at 0')
        self.assertNotIn('at 6', failed)
        self.assertRegex(out.getvalue(), r'so not known: .*at 6 \(')

    def test_a_check_that_does_not_end_so_is_killed(self):
        self.slow(trap='signal.signal(signal.SIGINT, signal.SIG_IGN)')
        with mock.patch.object(commit_checks, 'GRACE', 0), \
                mock.patch.object(commit_checks.end, '__defaults__', (0.3,)):
            self.assertEqual(self.run_it()[0], 1)
        self.assertTrue(self.gone())
        self.assertFalse((self.root / 'cleaned').exists())

    def test_keep_going_waits_for_all(self):
        self.write('tools/lint/py_lint.py', 'import sys\nsys.exit("too long")\n')
        self.write('tools/tool_tests.py', 'import time\ntime.sleep(1)\nprint("[note] late")\n')
        self.commit()
        with mock.patch.object(commit_checks, 'GRACE', 0):
            status, out = self.run_it('-k')
        self.assertEqual(status, 1)
        self.assertIn('    [note] late\n', out)
        self.assertNotIn('not known', out)

    def test_a_failure_is_told_when_it_is_known(self):
        self.slow(ready='print("[note] after")\n')
        lines = []

        class Out(io.StringIO):
            def flush(out):
                lines.append(out.getvalue())
        with mock.patch.object(commit_checks, 'GRACE', 1.5), \
                contextlib.redirect_stdout(Out()):
            commit_checks.main([], str(self.root))
        first = next(n for n in lines if 'py_lint' in n)
        self.assertIn('==> end of py_lint', first)
        self.assertNotIn('tool-tests', first)

    def test_a_bad_message_file_stops_it_before_any_check(self):
        good = 'subject\n\nbody\n\nCo-Authored-By: A Name <a@b>\n'
        path = self.root / 'message'
        for text, why in ((None, 'cannot be read'), ('\n', 'is empty'),
                          ('subject\n\nbody\n', 'does not end with a Co-Authored-By line'),
                          (good + 'more\n', 'does not end with'),
                          (good + '\nA-Session: 1\n', 'does not end with'),
                          ('subject\n\nA-Session: 1\n', 'does not end with')):
            with self.subTest(why):
                if text is not None:
                    path.write_text(text)
                status, out = self.run_it('--message', str(path))
                self.assertEqual((status, out.count('\n')), (2, 1), out)
                self.assertIn(why, out)
        self.assertIn('cannot be read', self.run_it('--message', str(self.root))[1])  # a directory
        for text in (good, good + 'A-Session: https://a.b/1\n'):
            path.write_text(text)
            self.ran('--message', str(path))

    def test_the_text_of_the_last_commit_is_refused_also_behind_a_merge(self):
        message = self.to_commit()
        end = '\n\nmore\n\nCo-Authored-By: A Name <a@b>\n'
        self.write('message', 'a subject of\ntwo lines' + end)  # as git has it: on one
        self.assertEqual(self.run_it('--commit', message)[0], 0)
        self.git('checkout', '-q', '-b', 'side', 'HEAD^', '-f')
        self.write('research/a.md', 'side\n')
        with mock.patch.dict('os.environ', GIT_COMMITTER_DATE='2099-01-01T00:00:00'):
            self.commit()  # the newest, and not the branch's
        self.git('checkout', '-q', '-', '-f')
        self.git('merge', '-q', '-m', 'Merge side', 'side')
        self.write('README.md', 'more\n')
        for option in ('--commit', '--message'):
            status, out = self.run_it(option, message)
            self.assertEqual((status, out.count('\n')), (2, 1), out)
            self.assertRegex(out, 'has the subject of the commit before, [0-9a-f]{7,} a subject '
                                  'of two lines: write the new')
        self.write('message', 'a subject of two' + end)
        self.ran('--message', message)

    def test_the_notes_of_a_check_that_passed_are_shown(self):
        self.write('note', '[note] 3 not known\nwords\n')
        self.write('README.md', 'two\n')
        out = self.run_it()[1]
        self.assertIn('s\n    [note] 3 not known\n', out)
        self.assertNotIn('words', out)

    def test_py_lint_is_given_the_commit_the_change_counts_from(self):
        base = self.git('rev-parse', 'HEAD')
        self.write('tools/a.py', 'two\n')
        self.commit()
        self.write('fail', 'tools/lint/py_lint.py')
        self.assertIn('ran tools/lint/py_lint.py --changed %s\n' % base,
                      self.run_it('--since', base)[1])

    def test_check_deps_is_given_the_sources_and_cmake_files(self):
        self.write('fail', 'tools/check-deps/check_deps.py')
        for path in ('libraries/a/src/b.cpp', 'libraries/a/CMakeLists.txt', 'README.md'):
            self.write(path, 'two\n')
        ran = 'ran tools/check-deps/check_deps.py --commit'
        self.assertIn(ran + ' libraries/a/CMakeLists.txt libraries/a/src/b.cpp\n',
                      self.run_it()[1])
        self.assertIn(ran + '\n', self.run_it('--all')[1])

    def test_the_tool_tests_are_given_the_files_they_may_read(self):
        self.write('fail', 'tools/tool_tests.py')
        for path in ('tools/b.py', 'examples/x/tests/y.py', 'libraries/a.hpp', 'README.md'):
            self.write(path, 'two\n')
        ran = 'ran tools/tool_tests.py'
        self.assertIn(ran + ' --of examples/x/tests/y.py tools/b.py\n', self.run_it()[1])
        self.assertIn(ran + '\n', self.run_it('--all')[1])

    def test_every_spec_is_checked_only_when_any_of_them_may_be_stale(self):
        base = self.git('rev-parse', 'HEAD')
        self.write('fail', 'tools/mutate.py')
        whole = 'ran tools/mutate.py --check-spec\n'
        some = whole[:-1] + ' --changed %s\n' % base
        for path, expected in (
                ('libraries/a/include/a.hpp', some), ('libraries/a_mutations.json', some),
                ('libraries/a/tests/a_test.cpp', some), ('libraries/a/CMakeLists.txt', some),
                ('tools/tests/test_a.py', some), ('cmake/vtr.cmake', whole),
                ('platforms/a/cmake/b.cmake', whole), ('CMakePresets.json', whole),
                ('CMakeLists.txt', whole), ('tools/cmake_tests.py', whole),
                ('tools/cmake_kept.py', whole), ('tools/mutate/spec.py', whole)):
            with self.subTest(path):
                self.write(path, 'two\n')
                self.write('README.md', 'two\n')  # a document changes nothing about it
                self.assertIn(expected, self.run_it()[1])
                self.assertIn(whole, self.run_it('--all')[1])
                self.write('libraries/a/src/b.cpp', 'two\n')
                self.assertIn(expected, self.run_it()[1])  # one such file is enough
                self.git('add', '-A')
                self.git('reset', '-q', '--hard')
        self.assertIn(whole, self.run_it()[1])  # nothing changed

    def test_what_is_not_staged_is_told(self):
        self.write('README.md', 'two\n')
        self.write('new.md', '')
        self.assertIn('[note] 2 changed file(s) not staged, and checked all the same: '
                      'README.md, new.md\n', self.run_it()[1])
        self.git('add', '-A')
        self.assertNotIn('[note]', self.run_it()[1])

    def to_commit(self):
        """A tree with changes of five kinds, one of them staged; the message file."""
        for name, value in (('user.name', 't'), ('user.email', 't@t')):
            self.git('config', name, value)
        self.subject('the subject')
        self.write('README.md', 'staged\n')
        self.git('add', 'README.md')
        self.write('tools/a.py', 'two\n')
        self.write('tools/new.py', 'x\n')
        (self.root / 'tools/README.md').unlink()
        self.write('plan/a.md', 'two\n')
        return str(self.root / 'message')

    def subject(self, text):
        self.write('message', text + '\n\nCo-Authored-By: A Name <a@b>\n')

    def last(self):
        """(the last commit's subject, its files)."""
        return self.git('log', '-1', '--format=%s'), self.git(
            'show', '--format=', '--name-only', '--no-renames', 'HEAD').split()

    def test_commit_takes_the_paths_and_nothing_else(self):
        message = self.to_commit()
        status, out = self.run_it('--commit', message, 'tools', 'plan/a.md')
        self.assertEqual(status, 0, out)
        self.assertEqual(self.last(), ('the subject', [
            'plan/a.md', 'tools/README.md', 'tools/a.py', 'tools/new.py']))
        self.assertRegex(out, r'\n\[ok\] committed [0-9a-f]+ the subject: 4 file\(s\); '
                              r'1 changed file\(s\) are left\n$')
        self.assertIn('[ok] usage', out)  # README.md, which is not in the commit, was checked
        self.assertEqual(self.git('diff', '--cached', '--name-only'), 'README.md')

    def test_amend_puts_the_paths_into_the_last_commit_and_checks_all_that_it_holds(self):
        message = self.to_commit()
        self.assertEqual(self.run_it('--commit', message, 'tools')[0], 0)
        count = self.git('rev-list', '--count', 'HEAD')
        out = self.ran_with(message, 'plan/a.md')
        self.assertEqual(self.last(), ('the subject', [
            'plan/a.md', 'tools/README.md', 'tools/a.py', 'tools/new.py']))
        self.assertEqual(self.git('rev-list', '--count', 'HEAD'), count)
        self.assertRegex(out, r'\n\[ok\] amended to [0-9a-f]+ the subject: 4 file\(s\); '
                              r'1 changed file\(s\) are left\n$')
        # The tools of the commit are checked again, though only the plan changed since.
        self.assertRegex(out, r'\[ok\] py_lint(?s:.*)\[ok\] tool-tests|'
                              r'\[ok\] tool-tests(?s:.*)\[ok\] py_lint')
        self.assertEqual(self.git('diff', '--cached', '--name-only'), 'README.md')
        self.subject('other words')
        self.assertIn('amended to', self.ran_with(message, 'README.md'))
        self.assertEqual(self.last()[0], 'other words')

    def ran_with(self, message, *paths):
        """What --amend prints, which passed."""
        status, out = self.run_it('--amend', '--commit', message, *paths)
        self.assertEqual(status, 0, out)
        return out

    def test_amend_without_a_path_takes_what_is_staged_or_the_message_alone(self):
        message = self.to_commit()
        self.assertEqual(self.run_it('--commit', message, 'tools')[0], 0)
        self.ran_with(message)
        self.assertIn('README.md', self.last()[1])
        self.assertNotIn('plan/a.md', self.last()[1])
        files = self.last()[1]
        self.subject('better words')
        self.ran_with(message)
        self.assertEqual(self.last(), ('better words', files))
        self.assertEqual(self.run_it('--message', message)[0], 2)  # no amend: the last one's text
        self.ran('--amend', '--message', message)

    def test_amend_checks_the_specs_as_the_whole_commit_holds_them(self):
        message = self.to_commit()
        self.write('libraries/a_mutations.json', 'two\n')
        self.write('tools/mutate.py', READS)
        self.assertEqual(self.run_it('--commit', message, 'libraries', 'tools')[0], 0)
        self.write('platforms/other_mutations.json', 'an unfinished one')
        status, out = self.run_it('--amend', '--commit', message, 'plan/a.md', '-k')
        self.assertEqual(status, 0, out)
        self.assertIn('[ok] check-spec', out)  # of a_mutations.json, which the commit has already
        self.assertIn('the mutation specs are checked as the commit holds them', out)

    def test_amend_is_refused_for_a_subject_before_or_a_commit_that_others_have(self):
        message = self.to_commit()
        self.assertEqual(self.run_it('--commit', message)[0], 0)
        self.subject('c')  # the subject of the commit before the last one
        status, out = self.run_it('--amend', '--commit', message, 'tools')
        self.assertEqual((status, 'has the subject of the commit before' in out), (2, True), out)
        self.subject('the subject')
        self.assertEqual(self.run_it('--amend', '--commit', message, 'platforms')[0], 2)
        self.git('update-ref', 'refs/remotes/origin/main', 'HEAD')
        status, out = self.run_it('--amend', '--commit', message, 'tools')
        self.assertEqual((status, out.count('\n')), (2, 1), out)
        self.assertIn('is in origin/main already', out)
        self.git('update-ref', 'refs/remotes/origin/main', 'HEAD~')
        self.ran_with(message, 'tools')
        self.git('checkout', '-q', '-f', 'HEAD~')
        self.git('update-ref', '-d', 'refs/remotes/origin/main')
        self.assertIn('no commit before', self.run_it('--amend', '--commit', message)[1])

    def test_a_path_that_git_rm_took_away_is_committed_as_a_deletion(self):
        message = self.to_commit()
        self.git('rm', '-q', 'research/a.md')
        status, out = self.run_it('--commit', message, 'research/a.md')
        self.assertEqual((status, self.last()), (0, ('the subject', ['research/a.md'])), out)

    def test_commit_without_a_path_takes_what_is_staged(self):
        message = self.to_commit()
        status, out = self.run_it('--commit', message)
        self.assertEqual((status, self.last()), (0, ('the subject', ['README.md'])), out)
        self.subject('another')
        status, out = self.run_it('--commit', message)
        self.assertEqual(status, 2)
        self.assertIn('nothing is staged, and no PATH is given; nothing was checked', out)

    def test_commit_refuses_a_message_that_is_older_than_the_last_commit(self):
        message = self.to_commit()
        made = int(self.git('log', '-1', '--format=%ct'))
        os.utime(message, (made - 1, made - 1))
        status, out = self.run_it('--commit', message, 'tools')
        self.assertEqual((status, out.count('\n')), (2, 1), out)
        self.assertRegex(out, r'is older than the commit before, [0-9a-f]{7,} c: write this')
        self.ran('--message', message)  # `git commit -F` may take an old file: a template
        os.utime(message, (made, made))
        self.assertEqual(self.run_it('--commit', message, 'tools')[0], 0)
        os.utime(message, (made, made))  # the text of the commit itself, put into it again
        with mock.patch.dict('os.environ', GIT_COMMITTER_DATE='2099-01-01T00:00:00'):
            self.assertEqual(self.run_it('--commit', message, '--amend', 'plan')[0], 0)
            self.assertEqual(self.run_it('--commit', message, '--amend', 'README.md')[0], 0)

    def test_commit_does_nothing_when_a_check_fails_or_the_message_or_a_path_is_wrong(self):
        message = self.to_commit()
        before = self.git('rev-parse', 'HEAD'), self.git('status', '--porcelain')
        status, out = self.run_it('--commit', message, 'tools', 'platforms')
        self.assertEqual((status, out), (2, '[FAIL] platforms has no change; nothing was '
                                            'checked\n'))
        self.assertEqual(self.run_it('--commit', message + '.none', 'tools')[0], 2)
        self.write('fail', 'tools/plan.py')
        status, out = self.run_it('--commit', message, 'tools')
        self.assertEqual(status, 1)
        self.assertIn('[note] nothing was committed', out)
        self.assertEqual((self.git('rev-parse', 'HEAD'), self.git('status', '--porcelain')),
                         before)

    def test_the_specs_are_checked_as_the_commit_holds_them(self):
        message = self.to_commit()
        self.write('tools/mutate.py', READS)
        self.git('add', 'tools/mutate.py')
        self.git('commit', '-q', '-m', 'c', 'tools/mutate.py')
        self.subject('the subject')  # again: a second may have passed since, and it be too old
        self.write('libraries/a_mutations.json', 'stale\n')  # of an item that is not finished
        note = '[note] the mutation specs are checked as the commit holds them, without '
        # Staged: README.md, and a file of which the tree has a later text.
        self.write('libraries/a.hpp', 'staged\n')
        self.git('add', 'libraries/a.hpp')
        self.write('libraries/a.hpp', 'later\n')
        status, out = self.run_it('--commit', message)
        self.assertEqual(status, 0, out)
        self.assertIn(note + '6 changed file(s) that are not in it\n', out)
        self.assertEqual(self.last()[1], ['README.md', 'libraries/a.hpp'])
        self.assertEqual(self.git('show', 'HEAD:libraries/a.hpp'), 'staged')
        # The paths, new and deleted files among them, and no staged file beside them.
        self.git('add', 'plan/a.md')
        self.subject('the second')
        with mock.patch.object(commit_checks, 'tell') as told:
            status, out = self.run_it('--commit', message, 'tools')
        self.assertEqual(status, 0, out)
        ran = {c.args[0]: c.args[3] for c in told.call_args_list}
        self.assertIn('git says tools/README.md tools/a.py tools/new.py\n', ran['check-spec'])
        given = {c.args[0]: c.args[1] for c in told.call_args_list}['mutants']
        self.assertEqual(given[-3:], ['--of', 'tools/a.py', 'tools/new.py'])  # not the spec left
        # With the spec in it the commit is refused; with nothing left out, nothing is copied.
        self.subject('the third')
        status, out = self.run_it('--commit', message, 'libraries')
        self.assertEqual(status, 1)
        self.assertIn('[FAIL] check-spec', out)
        self.write('libraries/a_mutations.json', 'good\n')
        self.git('checkout', '-q', 'HEAD', '--', 'plan')
        self.write('README.md', 'a document that is left makes no spec stale\n')
        status, out = self.run_it('--commit', message, 'libraries')
        self.assertEqual(status, 0, out)
        self.assertNotIn(note, out)

    def test_the_mutants_of_the_specs_in_the_commit_are_compiled(self):
        message = self.to_commit()
        for name in 'ab':
            self.write('tools/%s_mutations.json' % name, 'two\n')
        self.write('fail', 'tools/mutants_build.py')
        self.assertRegex(self.run_it('--commit', message, 'tools/a_mutations.json')[1],
                         r'ran tools/mutants_build.py [0-9a-f]+ --of tools/a_mutations.json\n')
        self.assertRegex(self.run_it('--all')[1], r'ran tools/mutants_build.py [0-9a-f]+\n')

    def test_commit_says_what_git_refused(self):
        message = self.to_commit()
        self.write('.git/hooks/pre-commit', '#!/bin/sh\necho not today\nexit 1\n')
        (self.root / '.git/hooks/pre-commit').chmod(0o755)
        status, out = self.run_it('--commit', message, 'tools')
        self.assertEqual(status, 1)
        self.assertIn('[FAIL] git commit: not today', out)

    def test_commit_looks_again_for_a_mutation_run_after_the_checks(self):
        message, before = self.to_commit(), self.git('rev-parse', 'HEAD')
        with mock.patch.object(commit_checks.held, 'refusal', side_effect=[None, 'a run began']):
            status, out = self.run_it('--commit', message, 'tools')
        self.assertEqual((status, self.git('rev-parse', 'HEAD')), (2, before))
        self.assertTrue(out.endswith('a run began\n'), out)

    def test_a_path_without_commit_and_a_commit_of_a_branch_are_usage_errors(self):
        for args in (('README.md',), ('--commit', 'm', '--since', 'HEAD~1'),
                     ('--commit', 'm', '--message', 'm'), ('--amend',),
                     ('--amend', '--message', 'm', '--since', 'HEAD~1')):
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as e:
                self.run_it(*args)
            self.assertEqual(e.exception.code, 2)

    def test_a_mutation_run_in_the_checkout_refuses_before_any_check(self):
        lock = self.root / 'build' / 'mutate' / 'lock'
        self.write(lock, '')
        code = ('import fcntl, os, sys\n'
                'f = open(sys.argv[1], "a+")\n'
                'fcntl.flock(f, fcntl.LOCK_EX)\n'
                'f.write("%d\\n" % os.getpid()); f.flush()\n'
                'print("held", flush=True)\n'
                'sys.stdin.read()\n')
        with subprocess.Popen([sys.executable, '-c', code, str(lock)], stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, text=True) as p:
            self.assertEqual(p.stdout.readline(), 'held\n')
            for args in ((), ('--all',)):
                status, out = self.run_it(*args)
                self.assertEqual(status, 2)
                self.assertTrue(out.startswith('[REFUSED] tools/mutate.py (PID %d) ' % p.pid), out)
                self.assertIn('tools/wait.py --pid %d --cap 0' % p.pid, out)
                self.assertIn('git diff --cached', out)
                self.assertNotIn('[ok]', out)
            p.stdin.close()
        self.assertEqual(self.run_it()[0], 0)  # it has ended
        self.write('build/mutate/a.hpp.orig', 'one\n')
        status, out = self.run_it()
        self.assertEqual(status, 2)
        self.assertIn('tools/mutate.py --restore', out)

    def test_the_commands_exist(self):
        for _, cmd, _ in commit_checks.CHECKS:
            self.assertTrue((TOOLS.parent / cmd[0]).is_file(), cmd)


if __name__ == '__main__':
    unittest.main()
