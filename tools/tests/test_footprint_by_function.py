"""tools/footprint/by_function.py: which symbols are pieces of one coroutine, and what
`footprint.py diff --symbols --by-function` prints. Mutations:
tools/tests/footprint_mutations.json."""
import contextlib
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'footprint'))
import by_function  # noqa: E402
import footprint  # noqa: E402

CORO = """#include <coroutine>
struct task { struct promise_type {
  task get_return_object() { return {}; }
  std::suspend_always initial_suspend() { return {}; }
  std::suspend_always final_suspend() noexcept { return {}; }
  void return_void() {} void unhandled_exception() {} }; };
int table[%d] = {1};
template <class T> task twice(T& x) { x += table[0]; co_await std::suspend_always{}; %s }
int plain(int x) { return x * 3; }
void use(int& a, long& b) { twice(a); twice(b); plain(a); }
"""


class ByFunction(unittest.TestCase):
    def test_the_pieces_of_a_coroutine_have_its_name(self):
        gcc = 'a::(anonymous namespace)::f(%s::_ZN1a12_GLOBAL__N_11fEi.Frame*)%s'
        inner = 'task<int> a::(anonymous namespace)::f<b>(int (*)(char))'
        for name, expected in (
                ('ship(store&) (.resume)', ('ship(store&)', 'body')),
                ('ship(store&) (.cleanup)', ('ship(store&)', 'clean-up')),
                ('ship(store&) (.destroy)', ('ship(store&)', 'clean-up')),
                (gcc % (inner, ' (.actor)'), (inner, 'body')),
                (gcc % (inner, ' (.destroy)'), (inner, 'clean-up')),
                (gcc % (inner, ' (.actor) (.cold)'), (inner, 'body')),
                ('f(int) (.isra.0)', ('f(int)', None)), ('f(int) (.cold)', ('f(int)', None)),
                ('f(int)', ('f(int)', None)), ('vtable for f', ('vtable for f', None))):
            self.assertEqual(by_function.piece(name), expected, name)

    def test_a_start_is_one_only_beside_the_other_pieces(self):
        syms = [('f()', 5), ('f() (.resume)', 40), ('f() (.destroy)', 3), ('f() (.cleanup)', 2),
                ('g()', 7), ('g() (.cold)', 1), ('t', 100)]
        self.assertEqual(by_function.functions(syms, {n for n, _ in syms} - {'t'}), {
            'f()': {'body': 40, 'clean-up': 5, 'start': 5}, 'g()': {'code': 8},
            't': {'data': 100}})

    def test_instances_add_up_and_names_are_left_out(self):
        found = {'f<int>()': {'body': 4, 'start': 1}, 'f<long>()': {'body': 5}, 'g()': {'code': 9}}
        self.assertEqual(by_function.folded(found, footprint.fold),
                         {'f<>()': {'body': 9, 'start': 1}, 'g()': {'code': 9}})
        self.assertEqual(by_function.folded(found, footprint.fold, match='long'),
                         {'f<>()': {'body': 5}})
        self.assertEqual(list(by_function.folded(found, footprint.fold, ignore='^f')), ['g()'])

    def shown(self, before, after, **how):
        lines = []
        rows = by_function.show(by_function.folded(before, str), by_function.folded(after, str),
                                out=lines.append, **how)
        return rows, lines

    def test_what_is_printed(self):
        before = {'f()': {'body': 40, 'start': 5}, 'g()': {'code': 100}, 'same()': {'code': 1},
                  'moved()': {'body': 10, 'start': 3}, 't': {'data': 7}}
        after = {'f()': {'body': 90, 'start': 6, 'clean-up': 4}, 'g()': {'code': 70},
                 'same()': {'code': 1}, 'moved()': {'body': 9, 'start': 4}, 't': {'data': 8}}
        rows, lines = self.shown(before, after, top=2)
        self.assertEqual(rows, [(55, 45, 100, 'f()'), (-30, 100, 70, 'g()'), (1, 7, 8, 't'),
                                (0, 13, 13, 'moved()')])
        self.assertEqual(lines, [
            '     +49       50 -> 99       coroutine bodies',
            '      +2        8 -> 10       coroutine starts',
            '      +4        0 -> 4        coroutine clean-ups',
            '     -30      101 -> 71       other functions',
            '      +1        7 -> 8        data with a name',
            '     +26      166 -> 192      all',
            '4 of 5 functions and data differ:',
            '     +55       45 -> 100      f() [body +50, start +1, clean-up +4]',
            '     -30      100 -> 70       g()',
            '(1 more; --top N)',
            '(1 whose bytes only moved not listed; --all lists them)'])
        self.assertEqual(self.shown(before, after, show_all=True)[1][-1],
                         '      +0       13 -> 13       moved() [body -1, start +1]')

    def test_two_builds_of_both_compilers(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp, 'x.cpp')
            for compiler in ('/usr/bin/g++-14', '/usr/bin/clang++-20'):
                for name, about in (('a', (1, '')), ('b', (51, 'x *= 3; x ^= 9;'))):
                    source.write_text(CORO % about)
                    # At -O0 Clang has the whole coroutine in each of its pieces.
                    subprocess.run([compiler, '-std=c++23', '-O1', '-fno-inline', '-c', source,
                                    '-o', Path(tmp, name)], check=True)
                status, out = self.main('diff', tmp + '/a', tmp + '/b', '--symbols',
                                        '--by-function')
                self.assertEqual(status, 0, out)
                lines = out.splitlines()
                self.assertRegex(out, r' \+[1-9]\d* +\d+ -> \d+ +coroutine bodies\n')
                # Clang may have the body as far as its first stop in the start as well.
                self.assertRegex(out, r' \+\d+ +[1-9]\d* -> \d+ +coroutine starts\n')
                self.assertRegex(out, r'\n    \+200 +\d+ -> 2\d\d +data with a name\n')
                self.assertRegex(out, r'\n3 of \d+ functions and data differ:\n')
                self.assertEqual(lines[-3], '    +200        4 -> 204      table')
                for line, kind in zip(sorted(lines[-2:], key=lambda l: l.split('(')[1]),
                                      ('int', 'long')):
                    self.assertRegex(line, r'task twice<>\(%s&\) \[body \+[1-9]\d*, start \+\d+, '
                                     r'clean-up \+0\]$' % kind)
                status, out = self.main('diff', tmp + '/a', tmp + '/b', '--symbols',
                                        '--by-function', '--match', 'nothing')
                self.assertEqual((status, out.splitlines()[-1]), (
                    2, "functions: --match 'nothing' finds none in either build"))

    def main(self, *argv):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            return footprint.main(list(argv)), out.getvalue()

    def test_the_option_reaches_the_diff_of_a_target_and_goes_with_symbols(self):
        with mock.patch.object(footprint, 'base_diff', return_value=[]) as base:
            footprint.main(['diff', '--symbols', 'one', '--by-function'])
            footprint.main(['diff', '--symbols', 'one'])
        self.assertEqual([c.kwargs['compare'] for c in base.call_args_list],
                         [footprint.function_diff, footprint.symbol_diff])
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            footprint.main(['diff', 'a', 'b', '--by-function'])


if __name__ == '__main__':
    unittest.main()
