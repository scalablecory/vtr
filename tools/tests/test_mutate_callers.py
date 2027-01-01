"""tools/mutate/callers.py: the callers of the function that a surviving mutant changed, by name, in
a repository of the test's own. Mutations: tools/tests/mutate_mutations.json."""
import contextlib
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from mutate import apply, callers, oracle  # noqa: E402

FILES = {
    'libraries/net/a/include/a.hpp': 'int level(int x);\n\nstruct box {\n  int level(int x);\n};\n',
    'libraries/net/a/src/a.cpp':
        'int level(int x) {\n  if (x == 0) return 1;\n  return level(x - 1);\n}\n\n'
        'int alone(int x) {\n  return x + 1;\n}\n\nint limit = 3;\n',
    'libraries/net/a/src/b.cpp': 'int twice(int x) {\n  return 2 * level(x);\n}\n',
    'libraries/net/a/tests/a_test.cpp': 'int main() {\n  return level(3);\n}\n',
    'libraries/net/b/src/c.cpp':
        'int other(int x) {\n  return level<int> (x);\n}\nint far() {\n  return sea_level(1);\n}\n',
    'tools/a.py': 'def level(x):\n    return x + 1\n\n\ndef use():\n    return level(2)\n\n\n'
                  'print(level(1))\n',
}
A = 'libraries/net/a/src/a.cpp'
ASKS = 'callers of level, by its name; through which did no test come?'


class Callers(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = tmp.name
        subprocess.run(['git', 'init', '-q'], cwd=self.root, check=True)
        for path, text in FILES.items():
            self.write(path, text)

    def write(self, path, text):
        Path(self.root, path).parent.mkdir(parents=True, exist_ok=True)
        Path(self.root, path).write_text(text)
        subprocess.run(['git', 'add', '-N', path], cwd=self.root, check=True)

    def told(self, path, old, new):
        return callers.told({'from': old, 'to': new}, self.root, path,
                            Path(self.root, path).read_text())

    def test_each_call_with_its_function_and_no_declaration_test_or_itself(self):
        self.assertEqual(self.told(A, 'x == 0', 'x == 1'), [
            ASKS, '  libraries/net/a/src/b.cpp:2 in twice',
            '  libraries/net/b/src/c.cpp:2 in other'])

    def test_python_has_calls_outside_of_functions(self):
        self.assertEqual(self.told('tools/a.py', 'return x + 1', 'return x'), [
            ASKS, '  tools/a.py:6 in use', '  tools/a.py:9 in the file itself'])

    def test_none_and_outside_of_a_function(self):
        self.assertEqual(self.told(A, 'x + 1', 'x'),
                         ['callers of alone: none by its name outside of the tests'])
        self.assertEqual(self.told(A, 'limit = 3', 'limit = 4'), [])

    def test_the_function_is_that_of_the_changed_line(self):
        between = '  return level(x - 1);\n}\n\nint alone(int x) {\n  return x + 1;'
        for new, name in ((between.replace('x + 1', 'x'), 'alone'),
                          (between.replace('x - 1', 'x'), 'level')):
            self.assertIn('callers of ' + name, self.told(A, between, new)[0])

    def test_of_many_those_of_the_component(self):
        for n in range(callers.MOST):
            self.write('libraries/net/c/src/%d.cpp' % n, 'int f() {\n  return level(1);\n}\n')
        self.assertEqual(self.told(A, 'x == 0', 'x == 1'), [
            ASKS + ' (and 13 calls of that name in other components)',
            '  libraries/net/a/src/b.cpp:2 in twice'])
        for n in range(callers.MOST):
            self.write('libraries/net/a/src/%d.cpp' % n, 'int f() {\n  return level(1);\n}\n')
        self.assertEqual(self.told(A, 'x == 0', 'x == 1'), [
            'callers of level: 26 calls of that name in 26 files, too many to list'])

    def test_a_survivor_has_them_below_its_line_and_no_other_verdict(self):
        tree = apply.Tree(self.root, str(Path(self.root, 'save')))
        for cmd, expect, lines in (('true', None, 4), ('false', None, 1), ('true', 'survives', 1)):
            m = {'file': A, 'from': 'x == 0', 'to': 'x == 1', 'cmd': cmd, 'why': 'w'}
            with contextlib.redirect_stdout(io.StringIO()) as said:
                oracle.mutate(dict(m, expect=expect) if expect else m, None, tree)
            said = said.getvalue().splitlines()
            self.assertEqual(len(said), lines, said)
        self.assertEqual(Path(self.root, A).read_text(), FILES[A])


if __name__ == '__main__':
    unittest.main()
