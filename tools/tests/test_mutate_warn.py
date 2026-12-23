"""tools/mutate/warn.py: what `--check-spec` warns of, on texts, and in a repository of the
test's own whose branch moved a mutated line."""
import contextlib
import importlib
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1]


def load(name):
    """tools/mutate/NAME under the package name vtr_mutate (test_mutate_cli.py says why)."""
    if 'vtr_mutate' not in sys.modules:
        s = importlib.util.spec_from_file_location(
            'vtr_mutate', TOOLS / 'mutate' / '__init__.py',
            submodule_search_locations=[str(TOOLS / 'mutate')])
        pkg = importlib.util.module_from_spec(s)
        sys.modules['vtr_mutate'] = pkg
        s.loader.exec_module(pkg)
    return importlib.import_module('vtr_mutate.' + name)


warn = load('warn')
spec = load('spec')


def cpp(*body, head='int f(int a)'):
    return 'int other(int limit) { return limit; }\n%s {\n%s\n}\n' % (
        head, '\n'.join('  ' + l for l in body))


class Unused(unittest.TestCase):
    def names(self, text, old, new, path='a.hpp'):
        self.assertEqual(text.count(old), 1)
        return warn.unused_names(path, text, old, new)

    def test_a_local_or_a_parameter_without_its_last_use(self):
        self.assertEqual(self.names(cpp('const unsigned limit = a + 1;', 'return a < limit;'),
                                    'a < limit', 'true'), ['limit'])
        self.assertEqual(self.names(cpp('return a;'), 'return a;', 'return 0;'), ['a'])
        self.assertEqual(self.names(cpp('return b[0];', head='int f(span<const T*> b, int)'),
                                    'b[0]', '0'), ['b'])
        self.assertEqual(self.names(cpp('const T& x = g();', 'char* y = h();', 'return x + *y;'),
                                    'x + *y', '0'), ['x', 'y'])

    def test_a_name_still_used_somewhere_is_none(self):
        for body, old, new in (
                (['int b = 1;', 'if (b) g();', 'return b;'], 'return b;', 'return 0;'),
                (['int b = 1;', 'return b;'], 'return b;', 'return (void)b, 0;'),
                (['int b = 1;', 'return b;'], 'int b = 1;\n  return b;', 'return 0;'),
                (['return a & flag;'], 'a & flag', 'a'),  # not of this function
                (['if (a > limit)', '  g();', 'return a > limit;'], 'return a > limit;',
                 'return 0;')):  # both sides of `>` are used
            self.assertEqual(self.names(cpp(*body), old, new), [], (body, new))

    def test_a_mention_in_a_comment_or_a_literal_is_no_use(self):
        self.assertEqual(self.names(cpp('int b = 1;  // b is one', 'g("b");', 'return b;'),
                                    'return b;', 'return 0;'), ['b'])

    def test_what_no_compiler_reports_is_not_named(self):
        for body in (['auto b = g();', 'return b;'], ['guard b{a};', 'return b;'],
                     ['guard b;', 'return b;'], ['if (int* b = g(a))', '  return b;'],
                     ['try { g(a);', '} catch (const E& b) {', '  return b;', '}'],
                     ['[[maybe_unused]] int b = a;', 'return b;']):
            old = body[-1] if 'return b' in body[-1] else '  return b;'
            self.assertEqual(self.names(cpp(*body), old, 'g(a);'), [], body)

    def test_a_member_of_that_name_is_another_name(self):
        self.assertEqual(self.names(cpp('const int id = a;', 'return h.id + p->id + n::id;'),
                                    'h.id + p->id + n::id', '0'), [])

    def test_no_function_or_no_c_file_gives_none(self):
        self.assertEqual(self.names('int b = 1;\nint c = b;\n', 'b;', '1;'), [])
        self.assertEqual(self.names('def f(a):\n    return a\n', 'return a', 'return 0', 'a.py'),
                         [])


GATE = 'def gate(a):\n    if missing or not names:\n        stop()\n'
REWORDED = GATE.replace('not names', 'not (names or reach)')
PRECHECK = GATE.replace('gate', 'precheck')
LINE = '    if missing or not names:'


class TakenOver(unittest.TestCase):
    def of(self, before, now):
        return warn.taken_over('a.py', before, now, LINE)

    def test_a_new_function_with_the_line_the_old_one_reworded(self):
        self.assertEqual(self.of(GATE, REWORDED + PRECHECK), ('gate', 'precheck'))
        self.assertEqual(self.of(GATE, REWORDED + 'class C:\n%s\n        pass\n' % LINE),
                         ('gate', 'file scope'))

    def test_a_line_that_stayed_or_went_with_its_function_is_none(self):
        self.assertIsNone(self.of(GATE, GATE))
        self.assertIsNone(self.of(GATE, PRECHECK))  # renamed
        # Taken out of the function: nothing like it is left there.
        self.assertIsNone(self.of(GATE, 'def gate(a):\n    names or missing\n' + PRECHECK))
        self.assertIsNone(self.of(None, PRECHECK))  # a new file
        self.assertIsNone(self.of(REWORDED, REWORDED + PRECHECK))  # not once before
        self.assertIsNone(self.of('def (:\n' + LINE, PRECHECK))  # does not parse

    def test_a_line_of_several_is_looked_for_over_as_many(self):
        old = 'if a:\n    go(b)'
        self.assertTrue(warn.alike('def f():\nif a and c:\ngo(d, b)\nend', old))
        self.assertFalse(warn.alike('def f():\nif a and c:\nstop()\ngo(d, b)', old))


class CheckSpec(unittest.TestCase):
    """The warnings in --check-spec's output, for a branch of a repository."""

    def git(self, *args):
        subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                       cwd=self.root, check=True, capture_output=True)

    def check(self, entries):
        Path(self.root, 'm_mutations.json').write_text(json.dumps(entries))
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = spec.check_specs(['m_mutations.json'], self.root)
        return status, out.getvalue().splitlines()

    def setUp(self):
        self.root = self.enterContext(tempfile.TemporaryDirectory())
        self.old = {'file': 'a.py', 'from': LINE, 'to': '    if missing:', 'cmd': 'true',
                    'why': 'no name passes'}

    def test_an_entry_of_main_that_another_function_took_over(self):
        Path(self.root, 'a.py').write_text(GATE)
        self.git('init', '-q', '-b', 'main')
        self.assertEqual(self.check([self.old])[1][-1],
                         'mutate: check-spec: 1 spec(s), 1 entries, 0 problem(s)')
        self.git('add', '.')
        self.git('commit', '-qm', 'main')
        self.git('checkout', '-qb', 'branch')
        Path(self.root, 'a.py').write_text(REWORDED + PRECHECK)
        self.git('commit', '-qam', 'branch')
        new = dict(self.old, why='the branch wrote it for precheck')
        status, out = self.check([self.old, new])
        self.assertEqual((status, len(out)), (0, 3), out)
        self.assertEqual(out[0], '[WARNING] m_mutations.json#0 (a.py): its "from" was in gate '
                                 'and is now in precheck, and gate has a line like it: does its '
                                 'test still reach it?; its why: no name passes')
        self.assertEqual(out[1], spec.NUMBERING)
        self.assertEqual(out[2], 'mutate: check-spec: 1 spec(s), 2 entries, 0 problem(s), 1 '
                                 'warning(s)')

    def test_a_mutant_that_leaves_a_name_unused_warns_outside_a_repository_too(self):
        Path(self.root, 'a.hpp').write_text(cpp('return a;'))
        status, out = self.check([{'file': 'a.hpp', 'from': 'return a;', 'to': 'return 0;',
                                   'cmd': 'true', 'why': 'w'}])
        self.assertEqual(status, 0)
        self.assertEqual(out[0], '[WARNING] m_mutations.json#0 (a.hpp): its mutant does not '
                                 'build: nothing uses a any more, so "to" keeps a use, as '
                                 '(void)a; its why: w')

    def test_a_stale_entry_shows_its_why(self):
        Path(self.root, 'a.py').write_text('')
        status, out = self.check([self.old])
        self.assertEqual(status, 1)
        self.assertTrue(out[0].endswith('; its why: no name passes'), out)


if __name__ == '__main__':
    unittest.main()
