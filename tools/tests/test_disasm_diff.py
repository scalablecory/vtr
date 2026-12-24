"""tools/footprint/disasm_diff.py (`footprint.py diff --symbols --disasm REGEX`): what
changed inside a function, with what only moved left out. Mutations:
tools/tests/disasm_diff_mutations.json."""
import contextlib
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'footprint'))
import disasm_diff
import footprint

SYMS = {'f': (0x100, 0x20, 'T'), 'g': (0x200, 0x10, 'T'), 'table': (0x300, 0x40, 'R')}


def masked(*lines, start=0x100):
    """What is compared of the instructions `lines`, two bytes apart, of the function f."""
    listing = '%08x <f>:\n' % start + ''.join(
        '%8x:      \t%s\n' % (start + 2 * k, line) for k, line in enumerate(lines))
    f = disasm_diff.Function('f', 'f', start, 0x20)
    return [i.masked for i in disasm_diff.instructions(listing, f, SYMS, footprint.fold)]


class Masks(unittest.TestCase):
    def test_a_target_is_named_without_its_address(self):
        self.assertEqual(
            masked('callq\t0x200 <g>', 'jne\t0x110 <f+0x10>', 'leaq\t0x1f4(%rip), %rax  # 0x308 '
                   '<table+0x8>', 'leaq\t0x9(%rip), %rax  # 0x999 <table+0x699>',
                   'addq\t$0x8, %rax'),
            ['callq <g>', 'jne <here>', 'leaq (%rip), %rax # <table+0x8>',
             'leaq (%rip), %rax # <unnamed>', 'addq $0x8, %rax'])

    def test_aarch64_pages_and_their_low_bits(self):
        self.assertEqual(
            masked('adrp\tx8, 0x4000 <table+0x3d00>', 'add\tx0, x8, #0x128',
                   'ldr\tx8, [x8, #0x40]', 'ldr\tx9, [x8, #0x40]', 'adr\tx0, 0x11c56e',
                   'add\tx1, x1, #0x10'),
            ['adrp x8, <page>', 'add x0, x8, <low>', 'ldr x8, [x8, <low>]',
             'ldr x9, [x8, #0x40]', 'adr x0, <unnamed>', 'add x1, x1, #0x10'])

    def test_a_store_through_a_page_leaves_it_one(self):
        self.assertEqual(masked('auipc\ta0, 0x5', 'sw\ta0, -0x8(a0)', 'lw\ta1, 0x4(a0)',
                                'mv\ta0, a0', 'lw\ta1, 0x4(a0)'),
                         ['auipc a0, <page>', 'sw a0, <low>(a0)', 'lw a1, <low>(a0)',
                          'addi a0, a0, <low>', 'lw a1, 0x4(a0)'])

    def test_a_cortex_m_function_s_data_words(self):
        self.assertEqual(
            masked('ldr\tr3, [pc, #0x8]          @ 0x108 <f+0x8>',
                   'bl\t0x200 <g> @ imm = #-0x20'),
            ['ldr r3, [pc] @ <here>', 'bl <g>'])
        listing = ('     100: 10 02 00 00  \t.word\t0x00000210\n'
                   '     104: ff 0f 00 00  \t.word\t0x00000fff\n')
        f = disasm_diff.Function('f', 'f', 0x100, 0x20)
        self.assertEqual([i.masked for i in disasm_diff.instructions(
            listing, f, SYMS, footprint.fold)], ['.word <address>', '.word 0x00000fff'])


class Names(unittest.TestCase):
    def pairs(self, before, after):
        def side(names):
            return {n: disasm_diff.Function(n, n, 0, size) for n, size in names.items()}
        return [tuple(f and f.name for f in p) for p in
                disasm_diff.paired(side(before), side(after), footprint.fold)]

    def test_a_function_with_other_parameters_is_the_same_one(self):
        self.assertEqual(self.pairs({'a<b>::f(int)': 4, 'k()': 9},
                                    {'a<c>::f(int, x)': 8, 'k()': 9}),
                         [('a<b>::f(int)', 'a<c>::f(int, x)'), ('k()', 'k()')])

    def test_overloads_are_not_guessed_and_the_largest_change_is_first(self):
        self.assertEqual(self.pairs({'f(int)': 4}, {'f(char)': 5, 'f(long)': 6}),
                         [(None, 'f(long)'), (None, 'f(char)'), ('f(int)', None)])

    def test_parameters_are_told_from_other_brackets(self):
        for name, short in (('(anonymous namespace)::g(int) const', '(anonymous namespace)::g'),
                            ('x::operator()(int) const', 'x::operator()'),
                            ('f(int) [clone .cold]', 'f [clone .cold]'), ('main', 'main')):
            self.assertEqual(disasm_diff.without_parameters(name), short)


SOURCE = '''
extern "C" int outside(int);
template <class T> struct box { int get(int x) MORE; };
static inline __attribute__((always_inline)) int twice(int x) { return outside(x) * 3 + x; }
#if PAD
int before_it(int x) { return outside(x) + 1; }
#endif
__attribute__((noinline)) int unchanged(int x) { return x ? outside(x) + outside(2) : 7; }
template <class T> __attribute__((noinline)) int box<T>::get(int x) MORE {
  int sum = twice(x);
#if PAD
  sum += twice(x + 5);
#endif
  return sum;
}
int use(int x) { return box<long>().get(x) + unchanged(x); }
extern "C" __attribute__((alias("_Z9unchangedi"))) int other_name(int);
'''


class RealBuilds(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        d = tempfile.TemporaryDirectory()
        cls.addClassCleanup(d.cleanup)
        cls.dir = d.name
        source = Path(d.name, 's.cpp')
        source.write_text(SOURCE)
        for name, flags in (
                ('a', ['-DPAD=0', '-DMORE=']), ('b', ['-DPAD=1', '-DMORE=const'])):
            for suffix, how in (('.so', ['-shared', '-nostdlib', '-fuse-ld=lld-20']),
                                ('.o', ['-c', '-ffunction-sections'])):
                subprocess.run(['clang++-20', '-O2', '-g', '-fPIC', *flags, *how, str(source),
                                '-o', str(Path(d.name, name + suffix))], check=True)

    def diff(self, *args, suffix='.so'):
        with patch.object(footprint, 'ROOT', self.dir), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            code = footprint.main(['diff', self.dir + '/a' + suffix, self.dir + '/b' + suffix,
                                   '--symbols', *args])
        return code, out.getvalue()

    def test_a_grown_function_says_what_grew_it(self):
        code, out = self.diff('--disasm', 'box::get')
        self.assertEqual(code, 0, out)
        self.assertRegex(out, r'\ndisasm: box<>::get\(int\) const: \d+ -> \d+ bytes, \d+ -> \d+ '
                              r'instructions, \d+ the same\n  was box<>::get\(int\)\n'
                              r'  calls outside(@plt)?: 1 -> 2\n')
        self.assertRegex(out, r'\n  inlined twice\(int\): \d+ -> \d+ bytes in 1 -> 2 place\(s\)\n')
        self.assertNotIn('inlined box', out)
        self.assertIn('\n  @@ before +0x', out)
        self.assertRegex(out, r'\n   \+ +[0-9a-f]+  callq <outside(@plt)?>\n')
        for side in ('before', 'after'):
            whole = Path(self.dir, 'build/disasm/b.so/disasm-1-%s.s' % side).read_text()
            self.assertIn('<_ZN', whole)
            self.assertRegex(whole, r'retq')

    def test_a_function_that_only_moved_has_no_change(self):
        for suffix in ('.so', '.o'):
            # other_name is unchanged's too: objdump lists the instructions once.
            for rx, n in (('^unchanged', 1), ('^other_name', 1), ('^unchanged|^other_name', 2)):
                code, out = self.diff('--disasm', rx, suffix=suffix)
                self.assertEqual((code, out.splitlines()[-1]), (
                    0, 'disasm: %d matching function(s) with the same instructions' % n))
                self.assertNotIn('not compared', out)
        a, b = (disasm_diff.symbols(self.dir + n)['_Z9unchangedi'][0] for n in ('/a.so', '/b.so'))
        self.assertNotEqual(a, b)

    def test_an_object_file_names_its_calls(self):
        code, out = self.diff('--disasm', 'box::get', suffix='.o')
        self.assertEqual(code, 0, out)
        self.assertIn('\n  calls outside: 1 -> 2\n', out)

    def test_the_lines_and_the_functions_shown_are_bounded(self):
        out = self.diff('--disasm', 'box::get', '--lines', '3')[1]
        shown = out[out.index('  @@'):].splitlines()
        self.assertEqual(len(shown), 4)
        self.assertRegex(shown[-1], r'^  \(\d+ more lines \(--lines N\); whole listings: ')
        lines = []
        disasm_diff.show(self.dir + '/a.so', self.dir + '/b.so', '.', footprint.fold,
                         self.dir + '/k', most=1, out=lines.append)
        self.assertEqual(sum(line.startswith('\ndisasm: ') for line in lines), 1)
        self.assertTrue(any('are not compared' in line for line in lines), lines)

    def test_what_matches_nothing_and_what_it_does_not_go_with(self):
        self.assertEqual(self.diff('--disasm', 'nothing_here')[0], 2)
        self.assertEqual(self.diff()[1].count('disasm'), 0)
        for argv in (['x', 'y', '--disasm', 'f'], ['x', '--symbols', '--disasm', '(']):
            with contextlib.redirect_stderr(io.StringIO()) as err, \
                    self.assertRaises(SystemExit) as stop:
                footprint.main(['diff', *argv])
            self.assertEqual(stop.exception.code, 2)
            self.assertIn('--disasm', err.getvalue())

    def test_no_tool_is_told_of_a_debug_information_server(self):
        with patch.dict(disasm_diff.os.environ, DEBUGINFOD_URLS='http://127.0.0.1:1/'):
            self.assertNotIn('DEBUGINFOD_URLS', disasm_diff.output('env'))

    def test_a_branch_to_another_instruction_is_counted(self):
        def code(target):
            return [disasm_diff.Instruction(k, 1, '', text, to, None) for k, text, to in (
                (0, 'jmp <here>', target), (1, 'nop', None), (2, 'ret', None))]
        self.assertEqual(disasm_diff.compare(code(1), code(1)), ([], 3, 0))
        self.assertEqual(disasm_diff.compare(code(1), code(2)), ([], 3, 1))

    def test_a_target_of_two_builds_is_compared_too(self):
        seen = []
        with patch.object(footprint, 'base_files', return_value={'a.so': self.dir}), \
                patch.object(footprint.merge_base, 'base_revision', return_value=('c', None)), \
                patch.object(footprint, 'build_target', return_value=self.dir + '/a.so'), \
                contextlib.redirect_stdout(io.StringIO()):
            for found in (True, False):
                rows = footprint.base_diff(
                    None, ['a.so'], ['p'], disasm=lambda *a, f=found: seen.append(a) or f)
                self.assertEqual(rows, [] if found else None)
        self.assertEqual(seen, [(self.dir + '/a.so', self.dir + '/a.so', 'p-a.so')] * 2)


if __name__ == '__main__':
    unittest.main()
