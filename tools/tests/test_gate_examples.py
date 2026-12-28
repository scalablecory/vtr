"""tools/gate_examples.py, the short gate of a component of which only examples and guides changed:
which components it is for, which tests it runs on which preset, and what `check.py gate` does with
it. The sources are a repository of the test's own, what the CMake files say is given as the
interpreter would, and nothing builds. Mutations: gate_examples_mutations.json."""
import argparse
import contextlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import check  # noqa: E402
import gate  # noqa: E402
import gate_examples  # noqa: E402
import gate_fakes  # noqa: E402
from test_preset_reach import preset  # noqa: E402

A, B = 'libraries/core/a', 'libraries/core/b'
LISTS = '''vtr_library(NAME a KIND portable)
# its examples
vtr_example(NAME one SOURCES examples/one.cpp
  DEPS a OUTPUT examples/one.out)
vtr_test(NAME a_test SOURCES tests/a_test.cpp DEPS a)
'''
TREE = {
    A + '/CMakeLists.txt': LISTS,
    A + '/src/a.cpp': 'int a;\n',
    A + '/examples/one.cpp': '#include "shared.hpp"\nint main() {}\n',
    A + '/examples/shared.hpp': 'int s;\n',
    A + '/examples/one.out': 'one\n',
    A + '/examples/cost.cpp': 'int main() {}\n',
    A + '/examples/net.py': 'x = 1\n',
    B + '/examples/win.cpp': 'int main() {}\n',
}


class Tree(unittest.TestCase):
    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.root = os.path.realpath(there.name)
        for path, text in TREE.items():
            self.write(path, text)
        self.git('init', '-q')
        self.git('add', '-A')
        self.git('-c', 'user.name=x', '-c', 'user.email=x@x', 'commit', '-q', '-m', 'one')
        programs = {'one': [A + '/examples/one.cpp'], 'cost': [A + '/examples/cost.cpp'],
                    'win': [B + '/examples/win.cpp']}

        def of(**tests):
            return preset(self.root, programs, {}, {t: ([p, *more], []) for t, (p, *more)
                                                    in tests.items()})
        one = ('one', os.path.join(self.root, A, 'examples/one.out'))
        self.presets = {'linux-asan': of(one_runs=one),
                        'linux-gcc': of(one_runs=one, cost_runs=('cost',)),
                        'linux-clang': of(one_runs=one, cost_runs=('cost',)),
                        'windows-clang': of(one_runs=one, win_runs=('win',))}
        what = patch.object(gate_examples.cmake_tests, 'interpret', side_effect=self.read)
        what.start()
        self.addCleanup(what.stop)

    def write(self, path, text):
        p = Path(self.root, path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)

    def git(self, *args):
        subprocess.run(['git', *args], cwd=self.root, check=True, capture_output=True)

    def read(self, name, root):
        if name not in self.presets:
            raise gate_examples.cmake_tests.Unsupported('x() is not known')
        return self.presets[name]


class WhichComponents(Tree):
    def beyond(self, *files):
        return gate_examples.beyond(self.root, A, set(files), 'HEAD')

    def short(self, *files):
        return gate_examples.short(self.root, {'a': A, 'b': B}, set(files), 'HEAD')

    def test_examples_and_documents_and_nothing_else(self):
        self.assertEqual(self.beyond(A + '/examples/one.cpp', A + '/USAGE.md', A + '/README.md',
                                     A + '/tests/mutations.json', B + '/src/b.cpp'), [])
        for more in ('/src/a.cpp', '/include/vtr/a/a.hpp', '/tests/a_test.cpp',
                     '/benchmarks/a.cpp'):
            self.assertEqual(self.beyond(A + '/examples/one.cpp', A + more), [A + more])

    def test_a_cmake_file_whose_examples_alone_changed(self):
        lists = A + '/CMakeLists.txt'
        two = 'vtr_example(NAME two SOURCES examples/two.cpp DEPS a)\n'
        for text, enough in ((LISTS + '\n# and another\n' + two, True),
                             (LISTS.replace('one.cpp\n  DEPS a', 'one.cpp\n  DEPS a b'), True),
                             (LISTS.replace('tests/a_test.cpp', 'tests/b_test.cpp'), False),
                             (LISTS + 'if(X)\n' + two + 'endif()\n', False),
                             (LISTS.replace('KIND portable', 'KIND driver'), False)):
            self.write(lists, text)
            self.assertEqual(self.beyond(lists), [] if enough else [lists], text)

    def test_a_gate_names_those_that_it_is_enough_for(self):
        self.assertEqual(self.short(A + '/examples/one.cpp', B + '/src/b.cpp'), ['a'])
        self.assertEqual(self.short(A + '/USAGE.md'), ['a'])
        self.assertEqual(self.short(A + '/examples/one.cpp', A + '/src/a.cpp'), [])
        self.assertEqual(self.short('tools/x.py'), [])  # nothing of it changed
        self.assertEqual(gate_examples.short(self.root, {'a': A}, None, None), [])


class WhichTests(Tree):
    def tests(self, *files, dirs=(A, B)):
        return gate_examples.tests(self.root, list(dirs), set(files))

    def test_on_linux_asan_and_elsewhere_what_that_does_not_have(self):
        one = ('linux-asan', ['one_runs'])
        cost = [('linux-gcc', ['cost_runs']), ('linux-clang', ['cost_runs'])]
        for name in ('one.cpp', 'one.out', 'shared.hpp'):
            self.assertEqual(self.tests(A + '/examples/' + name), ([one], {}), name)
        self.assertEqual(self.tests(A + '/examples/cost.cpp')[0], cost)
        self.assertEqual(self.tests(B + '/examples/win.cpp')[0], [('windows-clang', ['win_runs'])])
        self.assertEqual(self.tests(A + '/examples/one.cpp', A + '/examples/cost.cpp')[0],
                         [one, *cost])
        # A module of a driver, which no command names: all examples of the component, no other's.
        self.assertEqual(self.tests(A + '/examples/net.py')[0], [one, *cost])
        self.assertEqual(self.tests(A + '/USAGE.md', B + '/src/b.cpp'), ([], {}))

    def test_a_preset_that_cannot_be_read_is_named(self):
        del self.presets['windows-clang']
        self.assertEqual(self.tests(A + '/examples/one.cpp'), (
            [('linux-asan', ['one_runs'])], {'windows-clang': 'x() is not known'}))


class Gate(gate_fakes.Alone, Tree):
    """`check.py gate a --only STEPS`, whose steps are fakes."""

    def gate(self, *changed, only='release,examples', fails=()):
        args = argparse.Namespace(component='a', presets=None, base=None, no_fix=True, only=only,
                                  keep_going=False)
        self.ran = []

        def script(label, cmd, **_):
            self.ran.append(' '.join(cmd[2:]))
            return label not in fails
        out = io.StringIO()
        with patch.object(gate, 'ROOT', self.root), \
                patch.object(gate, 'changed_since_main', return_value=set(changed)), \
                patch.object(gate_examples, 'base', return_value='HEAD'), \
                patch.object(gate, 'gated_dirs', return_value={'a': A}), \
                patch.object(gate, 'gate_script', side_effect=script), \
                patch.object(gate, 'named_elsewhere', return_value=['[note] the site']), \
                patch.object(gate, 'gate_component', return_value=True), \
                patch.object(gate, 'too_long', return_value=True if not only else False), \
                patch.object(check, 'cmd_lint', return_value=0), \
                patch.object(check, 'hosted_components', return_value=set()), \
                contextlib.redirect_stdout(out):
            status = gate.cmd_gate(args)
        return status, out.getvalue()

    def test_it_runs_those_tests_and_says_that_it_is_not_the_whole_gate(self):
        status, out = self.gate(A + '/examples/one.cpp', A + '/examples/cost.cpp')
        self.assertEqual((status, self.ran), (0, [
            'test one_runs -p linux-asan', 'test cost_runs -p linux-gcc',
            'test cost_runs -p linux-clang']), out)
        self.assertIn('[note] the site\n', out)
        self.assertTrue(out.endswith('gate a: the steps release, examples passed (only these ran: '
                                     'the gate is the whole run)\n'), out)

    def test_a_failed_one_fails_it_and_the_others_run(self):
        status, out = self.gate(A + '/examples/one.cpp', A + '/examples/cost.cpp',
                                fails=('examples linux-asan',))
        self.assertEqual((status, len(self.ran)), (1, 3))
        self.assertIn('gate a: examples linux-asan failed', out)
        self.assertTrue(out.endswith('gate a: FAILED. Failed: examples linux-asan\n'), out)
        self.assertNotIn('examples linux-asan', gate.gate_record.load(self.root, 'times.json'))

    def test_it_refuses_a_component_of_which_more_changed(self):
        status, out = self.gate(A + '/examples/one.cpp', A + '/src/a.cpp')
        self.assertEqual((status, self.ran, out), (check.DID_NOT_RUN, [], (
            '[FAIL] gate a: examples are not all that changed, so it needs its tests: '
            '%s/src/a.cpp\n' % A)))
        self.presets = {}
        status, out = self.gate(A + '/examples/one.cpp')
        self.assertEqual((status, self.ran), (check.DID_NOT_RUN, []))
        self.assertIn('[FAIL] gate a: no test is known to run the changed examples\n', out)

    def test_a_guide_alone_needs_no_test(self):
        status, out = self.gate(A + '/USAGE.md')
        self.assertEqual((status, self.ran), (0, []))
        self.assertIn('[skip] examples: none changed here\n', out)

    def test_the_whole_gate_names_it(self):
        note = '[note] only examples and guides of a changed: what they need is tools/check.py ' \
               'gate a --only lint,release,careless,examples\n'
        self.assertIn(note, self.gate(A + '/examples/one.cpp', only=None)[1])
        self.assertNotIn('[note] only', self.gate(A + '/src/a.cpp', only=None)[1])

    def test_beside_the_tests_it_is_refused(self):
        with self.assertRaises(ValueError):
            gate.gate_steps('tests,examples')
        self.assertEqual(gate.gate_steps(gate_examples.SHORT), {
            'lint', 'release', 'careless', 'examples'})


if __name__ == '__main__':
    unittest.main()
