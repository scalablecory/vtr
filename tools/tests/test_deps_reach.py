"""tools/ci/deps_reach.py: each reason for which `ci.sh deps` runs everything has a case of
its own, in a repository made for it; and tools/ci/unit_tests.py, which fails when a test
reads a document that the list of such tests does not know of."""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

CI = Path(__file__).resolve().parents[1] / 'ci'


def load(name):
    spec = importlib.util.spec_from_file_location('ci_' + name, CI / (name + '.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


deps_reach = load('deps_reach')


class Repository(unittest.TestCase):
    """A branch one commit past origin/main, whose tree has a document and a source."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.root = self.dir.name
        self.git('init', '-q', '-b', 'main')
        self.write('PLAN.md', 'plan\n')
        self.write('src/a.cpp', 'int a;\n')
        self.commit('base')
        self.git('update-ref', 'refs/remotes/origin/main', 'HEAD')

    def git(self, *args):
        subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@example.invalid', *args],
                       cwd=self.root, check=True, capture_output=True)

    def write(self, path, text):
        p = Path(self.root, path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)

    def commit(self, message):
        self.git('add', '-A')
        self.git('commit', '-qm', message)

    def reach(self, env=None):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = deps_reach.main(self.root, env or {})
        return status, out.getvalue()

    def runs(self, why, env=None):
        self.assertEqual(self.reach(env), (0, '[note] deps: everything runs: %s\n' % why))


class LeavesOut(Repository):
    def test_changed_added_and_deleted_documents_alone(self):
        self.write('old.md', 'an old page\n')
        self.commit('old')
        self.git('update-ref', 'refs/remotes/origin/main', 'HEAD')
        self.write('PLAN.md', 'plan, committed\n')
        self.commit('text')
        self.write('research/new.md', 'untracked\n')
        Path(self.root, 'old.md').unlink()
        status, out = self.reach()
        self.assertEqual(status, deps_reach.TEXT_ONLY)
        self.assertEqual(out.count('[skip] deps: '), 2)
        self.assertEqual(out.count('only documents changed since origin/main (3)'), 2)


class RunsEverything(Repository):
    def setUp(self):
        super().setUp()
        self.write('PLAN.md', 'plan, changed\n')

    def test_for_a_committed_source(self):
        self.write('src/a.cpp', 'int b;\n')
        self.commit('code')
        self.runs('src/a.cpp changed')

    def test_for_an_uncommitted_source(self):
        self.write('src/a.cpp', 'int b;\n')
        self.runs('src/a.cpp changed')

    def test_for_an_untracked_file(self):
        self.write('CMakeLists.txt', '\n')
        self.write('tools/tests/mutations.json', '[]\n')
        self.runs('CMakeLists.txt changed and 1 more that are no documents')

    def test_for_a_source_renamed_to_a_document(self):
        self.git('mv', 'src/a.cpp', 'src/a.md')
        self.runs('src/a.cpp changed')

    def test_for_a_deleted_source(self):
        Path(self.root, 'src/a.cpp').unlink()
        self.commit('gone')
        self.runs('src/a.cpp changed')

    def test_for_code_on_local_main_that_was_not_pushed(self):
        # What the merge base with main itself would hide: this is main before a push.
        self.write('src/a.cpp', 'int b;\n')
        self.commit('merged')
        self.write('PLAN.md', 'and a document after it\n')
        self.runs('src/a.cpp changed')

    def test_in_a_ci_run(self):
        self.runs('this is a CI run', {'CI': 'true'})
        self.runs('this is a CI run', {'GITHUB_ACTIONS': 'true'})

    def test_when_nothing_changed(self):
        self.git('checkout', '-q', 'PLAN.md')
        self.runs('nothing changed since origin/main, so this checks that commit')

    def test_without_an_origin_main(self):
        self.git('update-ref', '-d', 'refs/remotes/origin/main')
        self.runs('git cannot tell what changed since origin/main')

    def test_when_git_fails_on_the_diff_or_the_untracked_files(self):
        real = deps_reach.git
        self.addCleanup(setattr, deps_reach, 'git', real)
        for failing in ('diff', 'ls-files'):
            deps_reach.git = lambda root, *args: None if args[0] == failing else real(root, *args)
            self.runs('git cannot tell what changed since origin/main')


class TheProgram(unittest.TestCase):
    def test_a_crash_does_not_exit_with_the_status_that_skips(self):
        with tempfile.TemporaryDirectory() as empty:
            p = subprocess.run([sys.executable, str(CI / 'deps_reach.py')], text=True,
                               capture_output=True, env=dict(os.environ, PATH=empty, CI=''))
        self.assertNotIn(p.returncode, (0, deps_reach.TEXT_ONLY))


READS = '''import os, subprocess, sys, unittest
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
class T(unittest.TestCase):
    def test_it(self):
        %s
'''
PLAN = "os.path.join(ROOT, 'PLAN.md')"
CHILD = "subprocess.run([sys.executable, '-c', 'open(%r)' % " + PLAN + "], check=True)"
MARK = "open(os.path.join(os.path.dirname(ROOT), 'marks', %r), 'w').close()"


class Tree(unittest.TestCase):
    """unit_tests.py on a tree of its own, whose test files are written by the case."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.root = self.dir.name
        Path(self.root, 'tools/tests').mkdir(parents=True)
        Path(self.root, 'PLAN.md').write_text('plan\n')

    def write_test(self, name='test_a.py', body='pass'):
        Path(self.root, 'tools/tests', name).write_text(READS % body)

    def run_it(self, *argv, listed=(), at_once=None):
        code = ('import sys; sys.path.insert(0, %r); import unit_tests; '
                'sys.exit(unit_tests.main(%r, %r, %r, %r))' % (str(CI), list(argv), self.root,
                                                               tuple(listed), at_once))
        # Not what an outer run sets: a mutation run's no bytecode, a CI run's variables.
        env = {k: v for k, v in os.environ.items() if not k.startswith('VTR_OPENED') and
               k not in ('PYTHONDONTWRITEBYTECODE', 'CI', 'GITHUB_ACTIONS')}
        p = subprocess.run([sys.executable, '-B', '-c', code], capture_output=True, text=True,
                           env=dict(env, PYTHONPATH=''), cwd=self.root)  # as ci.sh does
        return p.returncode, p.stdout + p.stderr


class UnitTests(Tree):
    def test_a_test_that_opens_a_document_and_is_not_listed_fails_the_run(self):
        for body in ('open(%s).close()' % PLAN, CHILD,
                     "subprocess.run(['cat', 'PLAN.md'], cwd=ROOT, check=True)",
                     "subprocess.run(['echo', 'HEAD:PLAN.md'], cwd=ROOT, check=True)"):
            self.write_test(body=body)
            status, out = self.run_it()
            self.assertIn('[FAIL] test_a.py opens PLAN.md: name it in DOCUMENT_TESTS', out, body)
            self.assertEqual(status, 1, body)
            self.assertEqual(self.run_it(listed=['test_a.py'])[0], 0, body)

    def test_a_document_read_as_the_test_file_loads_counts(self):
        Path(self.root, 'tools/tests/test_a.py').write_text(
            READS.replace('class T', 'open(%s).close()\nclass T' % PLAN) % 'pass')
        self.assertIn('[FAIL] test_a.py opens PLAN.md', self.run_it()[1])

    def test_what_is_no_document_of_the_checkout_does_not_count(self):
        # A fixture's own document, one of a fixed commit, one that is not there.
        for body in ("import tempfile; open(os.path.join(tempfile.mkdtemp(), 'x.md'), 'w')",
                     "subprocess.run(['echo', '0123abc:PLAN.md'], cwd=ROOT, check=True)",
                     "self.assertRaises(OSError, open, os.path.join(ROOT, 'none.md'))"):
            self.write_test(body=body)
            self.assertEqual(self.run_it()[0], 0, body)

    def test_documents_runs_the_listed_files_alone(self):
        self.write_test('test_a.py')
        self.write_test('test_b.py', 'self.fail("not a document test")')
        status, out = self.run_it('--documents', listed=['test_a.py'])
        self.assertEqual(status, 0, out)
        self.assertIn('Ran 1 tests of 1 files', out)
        self.assertEqual(self.run_it(listed=['test_a.py'])[0], 1)

    def test_of_runs_the_tests_that_import_or_name_a_file(self):
        fails = 'self.fail("ran")  # '
        for text in ('import contain', 'from mutate import contain', 'from x.contain import a',
                     'tools/mutate/contain.py', "load('contain')", 'import a, contain'):
            self.write_test('test_a.py', fails + text)
            self.write_test('test_b.py')
            status, out = self.run_it('--of', 'README.md', 'tools/mutate/contain.py')
            self.assertEqual(status, 1, text)
            self.assertIn('Ran 1 tests of 1 files', out)
        for text in ('it contains one', 'import contains', 'contain', 'tools/mutate/contain.pyc'):
            self.write_test('test_a.py', fails + text)
            self.assertEqual(self.run_it('--of', 'tools/mutate/contain.py')[0], 0, text)

    def test_of_runs_a_changed_test_and_one_that_names_a_script(self):
        self.write_test('test_a.py', 'self.fail("ran")')
        self.write_test('test_b.py')
        self.assertIn('[FAIL] unit_tests: test_a.py\n',
                      self.run_it('--of', 'tools/tests/test_a.py')[1])
        self.write_test('test_a.py', 'self.fail("ran")  # tools/ci.sh')
        self.assertEqual(self.run_it('--of', 'tools/ci.sh')[0], 1)
        self.assertEqual(self.run_it('--of', 'examples/a/tests/test_a.py')[0], 0)
        self.assertEqual(self.run_it('--of')[0], 2)

    def test_a_listed_file_that_is_gone_fails(self):
        self.write_test('test_a.py')
        status, out = self.run_it('--documents', listed=['test_a.py', 'test_gone.py'])
        self.assertEqual(status, 1)
        self.assertIn('names no test file: test_gone.py', out)

    def test_a_run_of_no_test_fails(self):
        self.assertEqual(self.run_it()[0], 1)

    def test_a_file_that_runs_no_test_fails_beside_one_that_does(self):
        self.write_test('test_a.py')
        Path(self.root, 'tools/tests/test_b.py').write_text('')
        status, out = self.run_it()
        self.assertEqual(status, 1)
        self.assertIn('==> test_b.py: ran no test after ', out)
        self.assertIn('[FAIL] unit_tests: test_b.py\n', out)

    # Each test makes its own mark and waits for the other's: both pass only side by side.
    MEET = ('import time; open(os.path.join(ROOT, __name__), "w").close(); '
            'end = time.monotonic() + %d; other = os.path.join(ROOT, %r)\n'
            '        while not os.path.exists(other) and time.monotonic() < end: '
            'time.sleep(0.01)\n'
            '        self.assertTrue(os.path.exists(other))')

    def test_files_run_side_by_side(self):
        self.write_test('test_a.py', self.MEET % (9, 'test_b'))
        self.write_test('test_b.py', self.MEET % (9, 'test_a'))
        self.assertEqual(self.run_it(at_once=2)[0], 0)

    def test_no_more_run_at_once_than_asked(self):
        self.write_test('test_a.py', self.MEET % (1, 'test_b'))
        self.write_test('test_b.py', self.MEET % (1, 'test_a'))
        self.assertEqual(self.run_it(at_once=1)[0], 1)

    def test_a_document_is_named_with_the_file_that_opened_it_beside_others(self):
        both = 'open(%s).close()\n        ' % PLAN + self.MEET
        self.write_test('test_a.py', both % (9, 'test_b'))
        self.write_test('test_b.py', self.MEET % (9, 'test_a'))
        _, out = self.run_it(at_once=2)
        self.assertIn('[FAIL] test_a.py opens PLAN.md', out)
        self.assertNotIn('test_b.py opens', out)

    def test_a_failure_prints_the_files_whole_output_as_one_block(self):
        for name in ('test_a.py', 'test_b.py'):
            self.write_test(name, 'print("said by", __name__); self.fail("why")')
        status, out = self.run_it(at_once=2)
        self.assertEqual(status, 1)
        blocks = out.split('==> end of ')
        self.assertEqual(len(blocks), 3, out)
        for block in blocks[:2]:
            name = 'test_a' if '==> test_a.py: failed' in block else 'test_b'
            self.assertIn('FAIL: test_it (%s.T.test_it)' % name, block)
            self.assertIn('said by %s\n' % name, block)
            self.assertEqual(block.count('AssertionError: why'), 1)
        self.assertIn('[FAIL] unit_tests: test_a.py, test_b.py\n', blocks[2])
        self.assertIn('Ran 2 tests of 2 files', blocks[2])

    def test_the_longest_of_the_last_run_starts_first(self):
        mark = 'open(os.path.join(ROOT, "order"), "a").write(__name__ + " ")'
        for name in ('test_a.py', 'test_b.py', 'test_new.py'):
            self.write_test(name, mark)
        times = Path(self.root, 'build/ci-logs/unit-tests.json')
        times.parent.mkdir(parents=True)
        times.write_text('{"test_a.py": 1, "test_b.py": 5}')
        self.assertEqual(self.run_it(at_once=1)[0], 0)
        self.assertEqual(Path(self.root, 'order').read_text(), 'test_new test_b test_a ')
        self.assertLess(json.loads(times.read_text())['test_b.py'], 5)
        times.write_text('[broken')
        self.assertEqual(self.run_it(at_once=1)[0], 0)

    def test_as_many_run_as_there_are_cores_to_use(self):
        unit_tests = load('unit_tests')
        self.assertEqual([unit_tests.jobs(n) for n in (1, 2, 4, 8, 32)], [1, 2, 4, 8, 8])
        self.assertEqual(unit_tests.jobs(), min(8, len(os.sched_getaffinity(0))))


class Affected(Tree):
    """unit_tests.py --affected in a repository one commit past origin/main: a full run
    records what each test file read, then a change runs the files it reaches."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.root = os.path.join(self.dir.name, 'tree')  # beside it, what the tests ran
        self.marks = Path(self.dir.name, 'marks')
        self.marks.mkdir()
        Path(self.root, 'tools/tests').mkdir(parents=True)
        Path(self.root, 'PLAN.md').write_text('plan\n')
        Path(self.root, 'data').mkdir()
        Path(self.root, 'data/a.txt').write_text('a\n')
        Path(self.root, 'tools/helper.py').write_text('X = 1\n')
        Path(self.root, '.gitignore').write_text('build/\n__pycache__/\n')
        self.git('init', '-q', '-b', 'main')
        self.pushed()

    def pushed(self):
        """Commits the tree as origin/main: nothing has changed since."""
        self.git('add', '-A')
        self.git('commit', '-qm', 'base', '--allow-empty')
        self.git('update-ref', 'refs/remotes/origin/main', 'HEAD')

    def git(self, *args):
        subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@example.invalid', *args],
                       cwd=self.root, check=True, capture_output=True)

    def ran(self, *argv):
        """(status, the test files that ran, the output) of a run."""
        for mark in self.marks.iterdir():
            mark.unlink()
        status, out = self.run_it(*argv, listed=['test_doc.py'])
        return status, sorted(m.name for m in self.marks.iterdir()), out

    def write_test(self, name='test_a.py', body='pass'):
        """A test file that leaves a mark beside the tree, then does BODY."""
        super().write_test(name, MARK % name + '\n        ' + body)

    def write_tests(self, **bodies):
        for name, body in bodies.items():
            self.write_test(name + '.py', body)
        self.write_test('test_doc.py', 'open(%s).close()' % PLAN)

    def recorded(self, **bodies):
        """A full run of the test files of BODIES, which origin/main holds."""
        self.write_tests(**bodies)
        self.pushed()
        status, files, out = self.ran()
        self.assertEqual(status, 0, out)
        self.assertEqual(files, sorted(['test_doc.py'] + [n + '.py' for n in bodies]), out)

    def change(self, path, text='changed\n'):
        Path(self.root, path).parent.mkdir(parents=True, exist_ok=True)
        Path(self.root, path).write_text(text)

    def test_a_file_runs_when_a_file_it_read_changed_and_the_rest_are_said(self):
        self.recorded(test_a="open(os.path.join(ROOT, 'data/a.txt')).close()", test_b='pass')
        self.change('data/a.txt')
        status, files, out = self.ran('--affected')
        self.assertEqual((status, files), (0, ['test_a.py']), out)
        self.assertIn('[skip] deps: 2 of 3 tool test files, which read no file changed since '
                      'origin/main (1 changed); --full runs them', out)
        # A source no test reads runs nothing, and says so.
        self.git('checkout', '-q', 'data/a.txt')
        self.change('src/x.cpp')
        status, files, out = self.ran('--affected')
        self.assertEqual((status, files), (0, []), out)
        self.assertIn('Ran no test file: none is reached by the change', out)

    def test_a_module_imported_from_its_bytecode_counts_as_its_source(self):
        self.recorded(test_a="sys.path.insert(0, os.path.join(ROOT, 'tools')); import helper",
                      test_b='pass')
        self.recorded(test_a="sys.path.insert(0, os.path.join(ROOT, 'tools')); import helper",
                      test_b='pass')  # the second import is of the cached bytecode
        self.assertTrue(list(Path(self.root, 'tools/__pycache__').glob('helper.*.pyc')))
        # The import's search of tools/ is not a listing: another module there is no input.
        self.change('tools/other.py', 'Y = 1\n')
        self.assertEqual(self.ran('--affected')[1], [])
        self.change('tools/helper.py', 'X = 2\n')
        self.assertEqual(self.ran('--affected')[1], ['test_a.py'])

    def test_a_listed_directory_counts_for_a_file_added_there(self):
        self.recorded(test_a="os.listdir(os.path.join(ROOT, 'data'))", test_b='pass')
        self.change('data2/b.txt')  # a directory whose name only begins like it
        self.assertEqual(self.ran('--affected')[1], [])
        self.change('data/b.txt')
        self.assertEqual(self.ran('--affected')[1], ['test_a.py'])

    def test_discovery_listing_the_test_directory_does_not_count(self):
        self.recorded(test_a='pass', test_b='pass')
        self.write_test('test_a.py', 'pass  # changed')
        self.assertEqual(self.ran('--affected')[1], ['test_a.py'])

    def test_a_test_whose_reads_are_not_seen_always_runs(self):
        for body in ("subprocess.run(['cat', 'data/a.txt'], cwd=ROOT, check=True)",
                     "subprocess.run(['cat', os.path.join(ROOT, 'data/a.txt')], check=True, "
                     "cwd='/')",
                     "subprocess.run([sys.executable, '-c', 'pass'], cwd=ROOT, env={}, "
                     "check=True)",
                     "subprocess.run([sys.executable, '-I', '-c', 'pass'], cwd=ROOT, "
                     "check=True)"):
            self.recorded(test_a=body, test_b='pass')
            self.change('src/x.cpp')
            self.assertEqual(self.ran('--affected')[1], ['test_a.py'], body)
        # A program run elsewhere on nothing of the checkout is seen to read nothing there,
        # and a test file runs elsewhere: in its own empty directory, not the checkout.
        for body in ("subprocess.run(['true'], cwd='/', check=True)",
                     "subprocess.run(['true'], check=True)"):
            self.recorded(test_a=body, test_b='pass')
            self.assertEqual(self.ran('--affected')[1], [], body)

    def test_a_file_that_failed_or_has_no_record_runs(self):
        # test_b fails while a file beside the tree, which it does not record, is there.
        flag = Path(self.dir.name, 'fail')
        self.recorded(test_a='pass', test_b='self.assertFalse(os.path.exists(%r))' % str(flag))
        self.write_test('test_c.py')
        self.change('src/x.cpp')
        self.assertEqual(self.ran('--affected')[1], ['test_c.py'])
        self.pushed()
        flag.write_text('')
        self.assertEqual(self.ran()[0], 1)
        flag.unlink()
        self.change('src/y.cpp')
        self.assertEqual(self.ran('--affected')[1], ['test_b.py'])
        self.assertEqual(self.ran('--affected')[1], [])  # it passed

    def test_everything_runs_for_the_selector_itself_a_ci_run_or_no_origin(self):
        self.recorded(test_a='pass', test_b='pass')
        every = ['test_a.py', 'test_b.py', 'test_doc.py']
        self.change('tools/ci/x.py')
        self.assertEqual(self.ran('--affected')[1], every)
        self.git('add', '-A')
        self.git('commit', '-qm', 'x')
        self.git('update-ref', '-d', 'refs/remotes/origin/main')
        self.assertEqual(self.ran('--affected')[1], every)
        unit_tests = load('unit_tests')
        record = {n: {'passed': True, 'reads': [], 'dirs': [], 'whole': None} for n in every}
        self.assertEqual(unit_tests.select(every, record, {'src/x.cpp'}, {'CI': 'true'}),
                         (every, None))
        self.assertEqual(unit_tests.select(every, record, {'src/x.cpp'},
                                           {'GITHUB_ACTIONS': 'true'}), (every, None))
        self.assertEqual(unit_tests.select(every, record, {'src/x.cpp'}, {})[0], [])


if __name__ == '__main__':
    unittest.main()
