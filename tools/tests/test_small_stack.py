"""tools/small_stack.py: `check.py test --stack SIZE`, with a real program that needs a known stack.
Mutations: small_stack_mutations.json."""
import argparse
import contextlib
import io
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402
import small_stack  # noqa: E402


class Size(unittest.TestCase):
    def test_sizes(self):
        for text, want in (('256K', 262144), ('1m', 1 << 20), ('65536', 65536), ('64k', 65536)):
            self.assertEqual(small_stack.size(text), want)
        for text in ('', 'K', '63K', '65535', '1G', '-1M', '1.5M', '256 K'):
            with self.assertRaises(argparse.ArgumentTypeError, msg=text):
                small_stack.size(text)
        self.assertEqual([small_stack.said(n) for n in (262144, 65537)], ['256K', '65537'])

    def test_the_program_alone_is_limited(self):
        def of(*words):
            return small_stack.command(list(words), '/b', 65536)
        self.assertEqual(of('/b/a', '--case'), ['prlimit', '--stack=65536:', '/b/a', '--case'])
        self.assertEqual(of('py', 'run_example.py', 'a.out', '--', '/b/a', 'x'),
                         ['py', 'run_example.py', 'a.out', '--', 'prlimit', '--stack=65536:',
                          '/b/a', 'x'])
        for words in (('py', 'run.py', '/b/a'), ('py', 'run_example.py', 'o', '--', 'py', '/b/a'),
                      ('/b/a.py',), ('/bin/a',), ('/bb/a',), ()):
            self.assertIsNone(of(*words), words)


class Run(unittest.TestCase):
    """check.py's part. The program is bash, whose own answer to `ulimit -s` is its stack."""

    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = d.name
        tree = Path(d.name, 'build/linux-gcc')
        tree.mkdir(parents=True)
        self.program = str(tree / 'sh')
        shutil.copy(shutil.which('bash'), self.program)

    def ask(self, *argv, tests=None):
        """`tests`: {name: the words after the program, or a whole command}."""
        tests = {n: [self.program, '-c', c] if isinstance(c, str) else c
                 for n, c in (tests or {}).items()}
        out, recorded = io.StringIO(), []
        with contextlib.ExitStack() as stack:
            for one in (patch.object(sys, 'argv', ['check.py', 'test', *argv]),
                        patch.object(check, 'ROOT', self.root),
                        patch.object(check, 'log_path', side_effect=lambda n: os.path.join(
                            self.root, n + '.log')),
                        patch.object(check, 'configured_here', return_value=True),
                        patch.object(check, 'ensure_configured', return_value=True),
                        patch.object(check, 'refreshed', return_value=True),
                        patch.object(check, 'planned_steps', return_value=0),
                        patch.object(check, 'test_names', return_value=list(tests)),
                        patch.object(check, 'find_tests', side_effect=lambda p, names: {
                            n: (tests[n], {'LABELS': ['build-target:x'], 'ENVIRONMENT': ['A=b']})
                            for n in names}),
                        patch.object(check, 'build', return_value=True),
                        patch.object(check, 'record_result',
                                     side_effect=lambda p, name, *_: recorded.append(name)),
                        patch.object(check, 'tell_late', side_effect=AssertionError),
                        patch.object(check.test_jobs, 'keep_costs'),
                        contextlib.redirect_stdout(out), contextlib.redirect_stderr(out)):
                stack.enter_context(one)
            try:
                status = check.main()
            except SystemExit as e:
                status = e.code
        self.assertEqual([n for n in recorded if n], [])  # not the test's own history
        return status, out.getvalue()

    def test_the_program_has_that_stack_and_the_tests_environment(self):
        for jobs in ('1', '2'):
            status, out = self.ask('--stack', '256K', '--show', '=', '-j', jobs, 'a,b', tests={
                'a': 'echo stack=$(ulimit -s) $A', 'b': 'echo b=$(ulimit -s)'})
            self.assertEqual(status, 0, out)
            self.assertIn('[ok] test linux-gcc a with a stack of 256K', out)
            self.assertIn('    | stack=256 b\n', out)
            self.assertIn('    | b=256\n', out)

    def test_a_recursion_that_the_usual_stack_hides_is_a_crash(self):
        deep = 'f() { [ $1 = 0 ] || f $(($1 - 1)); }; f 400'
        status, out = self.ask('--stack', '64M', 'a', tests={'a': deep})
        self.assertEqual(status, 0, out)
        status, out = self.ask('--stack', '128K', 'a', tests={'a': deep})
        self.assertEqual(status, 1)
        self.assertIn('[FAIL] test linux-gcc a with a stack of 128K', out)
        self.assertIn('check.py: the test crashed: SIGSEGV\n', out)
        self.assertRegex(out, r'\ntest: FAILED: linux-gcc a with a stack of 128K: .*SIGSEGV\n$')

    def test_a_script_is_left_out_and_named(self):
        script = ['/usr/bin/python3', 'x.py', self.program]
        status, out = self.ask('--stack', '256K', 'a,s', tests={'a': 'true', 's': script})
        self.assertEqual(status, 0, out)
        self.assertIn('[skip] 1 of 2 not run with --stack, ', out)
        self.assertIn(' a script starts these: s\n', out)
        status, out = self.ask('--stack', '256K', 's', tests={'s': script})
        self.assertEqual(status, 1)
        self.assertIn('[FAIL] 1 of 1 not run with --stack, ', out)

    def test_what_it_does_not_go_with(self):
        for words in (('--repeat', '2'), ('-p', 'windows-clang'), ('-p', 'kvm-x86_64'),
                      ('-p', 'linux-gcc,linux-aarch64')):
            status, out = self.ask('--stack', '256K', *words, 'a', tests={'a': 'true'})
            self.assertEqual(status, check.DID_NOT_RUN)
            self.assertIn('[FAIL] --stack runs a program of this machine', out)
        status, out = self.ask('--stack', '256K', '--plan', 'a', tests={'a': 'true'})
        self.assertIn('it does not go with --stack', out)


if __name__ == '__main__':
    unittest.main()
