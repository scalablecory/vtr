"""tools/footprint/footprint.py: the `--max-size REGEX=BYTES` limit of `check` (the
per-core C++ runtime state gate), `--alias NAME=TARGET` (an image without an interrupt
hook keeps the HAL's route an alias), `--max-text [REGEX=]BYTES` (an image's code, or
the code a pattern matches) and `--no-larger REGEX REFERENCE` (vtr::raise against a copy
of its body: core_raise_footprint). Mutations: tools/tests/footprint_mutations.json."""
from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'footprint'))
import footprint

NM = """80418060 00000290 b vtr::cxxabi::(anonymous namespace)::states
80000010 00000010 T vtr::cxxabi::this_core_state()
80000020 t local_no_size
00000000 00000004 B vtr::exec::states_seen
"""


class MaxSize(unittest.TestCase):
    def test_nm_lines_with_a_size(self):
        self.assertEqual(footprint.parse_sized(NM), [
            ('vtr::cxxabi::(anonymous namespace)::states', 0x290),
            ('vtr::cxxabi::this_core_state()', 0x10),
            ('vtr::exec::states_seen', 4)])

    def test_within_and_over_the_limit(self):
        syms = footprint.parse_sized(NM)
        self.assertEqual(footprint.size_violations(syms, [r'vtr::cxxabi::.*::states$=656']), [])
        found = footprint.size_violations(syms, [r'vtr::cxxabi::.*::states$=655'])
        self.assertEqual(len(found), 1)
        self.assertIn('656 bytes, over the 655-byte limit', found[0])

    def test_the_matches_are_summed(self):
        syms = footprint.parse_sized(NM)
        self.assertEqual(footprint.size_violations(syms, [r'states=660']), [])
        self.assertEqual(len(footprint.size_violations(syms, [r'states=659'])), 1)

    def test_a_limit_nothing_matches_is_vacuous(self):
        found = footprint.size_violations(footprint.parse_sized(NM), [r'vtr::nothing=1'])
        self.assertEqual(len(found), 1)
        self.assertIn('vacuous', found[0])

    def test_a_regex_holding_equals(self):
        syms = [('a=b', 8)]
        self.assertEqual(footprint.size_violations(syms, ['a=b=8']), [])
        self.assertEqual(len(footprint.size_violations(syms, ['a=b=7'])), 1)


RAISE = [('void vtr::raise<vtr::state_conflict>(vtr::errc)', 86),
         ('void vtr::raise<vtr::io_failure>(vtr::errc)', 86),
         ('void bare_raise<vtr::state_conflict>(vtr::errc)', 86),
         ('void bare_raise<vtr::io_failure>(vtr::errc)', 86)]


class NoLarger(unittest.TestCase):
    def test_the_same_size_as_the_reference_passes(self):
        self.assertEqual(footprint.larger_violations(RAISE, [(r' vtr::raise<', r' bare_raise<')]),
                         [])

    def test_grown_past_the_reference_fails(self):
        grown = [(n, s + 1) if 'vtr::raise<vtr::io' in n else (n, s) for n, s in RAISE]
        found = footprint.larger_violations(grown, [(r' vtr::raise<', r' bare_raise<')])
        self.assertEqual(len(found), 1)
        self.assertIn('take 173 bytes, more than the 172', found[0])

    def test_a_name_listed_twice_counts_once(self):
        # GCC's two manglings of one constrained template function, demangled alike.
        twice = RAISE + [('void bare_raise<vtr::state_conflict>(vtr::errc)', 86)]
        grown = [(n, s + 1) if 'vtr::raise<vtr::state' in n else (n, s) for n, s in twice]
        self.assertEqual(len(footprint.larger_violations(grown,
                                                         [(r' vtr::raise<', r' bare_raise<')])),
                         1)

    def test_either_side_matching_nothing_is_vacuous(self):
        for pair in [(r'nothing', r' bare_raise<'), (r' vtr::raise<', r'nothing')]:
            found = footprint.larger_violations(RAISE, [pair])
            self.assertEqual(len(found), 1)
            self.assertIn('vacuous', found[0])


NM_ADDRESSES = """0000000000011fd4 T vtr_a64_exception
0000000000011fd4 W vtr_a64_route
0000000000012000 T vtr_isr_dispatch
0000000000012100 T vtr_isr_route
                 U vtr_undefined
"""


class Alias(unittest.TestCase):
    def test_nm_lines_with_an_address(self):
        found = footprint.parse_addresses(NM_ADDRESSES)
        self.assertEqual(found['vtr_a64_route'], 0x11fd4)
        self.assertEqual(found['vtr_isr_route'], 0x12100)
        self.assertNotIn('vtr_undefined', found)

    def test_an_alias_at_its_target(self):
        found = footprint.parse_addresses(NM_ADDRESSES)
        self.assertEqual(footprint.alias_violations(found, ['vtr_a64_route=vtr_a64_exception']),
                         [])

    def test_a_replaced_alias_fails(self):
        found = footprint.parse_addresses(NM_ADDRESSES)
        out = footprint.alias_violations(found, ['vtr_isr_route=vtr_isr_dispatch'])
        self.assertEqual(len(out), 1)
        self.assertIn('not an alias of vtr_isr_dispatch', out[0])

    def test_a_missing_symbol_is_vacuous(self):
        found = footprint.parse_addresses(NM_ADDRESSES)
        for alias in ('vtr_nothing=vtr_a64_exception', 'vtr_a64_route=vtr_nothing'):
            out = footprint.alias_violations(found, [alias])
            self.assertEqual(len(out), 1)
            self.assertIn('vacuous', out[0])


NM_CODE = """0000000000001000 0000000000000040 T vtr::raise_hook(int)
0000000000001040 0000000000000020 t vtr::(anonymous namespace)::capture()
0000000000001060 0000000000000010 W vtr::task<void>::resume()
0000000000002000 0000000000000100 D vtr::table
0000000000003000 0000000000000200 B vtr::buffer
"""


class MaxText(unittest.TestCase):
    def code(self):
        return footprint.parse_sized(NM_CODE, footprint.CODE_TYPES)

    def test_only_code_symbols_count(self):
        self.assertEqual(self.code(), [
            ('vtr::raise_hook(int)', 0x40),
            ('vtr::(anonymous namespace)::capture()', 0x20),
            ('vtr::task<void>::resume()', 0x10)])

    def test_text_sections_are_summed(self):
        found = {'.text': 100, '.text.startup': 20, '.textual': 7, '.rodata': 50}
        self.assertEqual(footprint.text_size(found), 120)

    def test_the_image_limit_is_inclusive(self):
        self.assertEqual(footprint.text_violations(120, [], ['120']), [])
        out = footprint.text_violations(121, [], ['120'])
        self.assertEqual(out, ['.text is 121 bytes, over the 120-byte limit (+1)'])

    def test_a_symbol_limit_sums_the_code_it_matches(self):
        self.assertEqual(footprint.text_violations(0, self.code(), [r'^vtr::=112']), [])
        out = footprint.text_violations(0, self.code(), [r'^vtr::=111'])
        self.assertEqual(len(out), 1)
        self.assertTrue(out[0].startswith("code: symbols matching '^vtr::' take 112 bytes, "
                                          'over the 111-byte limit'), out[0])

    def test_data_does_not_count_against_a_code_limit(self):
        out = footprint.text_violations(0, self.code(), ['vtr::table=0'])
        self.assertEqual(out, ["code: no symbol matching 'vtr::table' (check is vacuous)"])

    def test_without_types_every_sized_symbol_is_read(self):
        self.assertEqual(len(footprint.parse_sized(NM_CODE)), 5)

    def test_a_check_fails_on_an_objects_text(self):
        """End to end on a compiled object: llvm-size and llvm-nm read it as they read an
        image."""
        import io
        import subprocess
        import tempfile
        from contextlib import redirect_stdout
        with tempfile.TemporaryDirectory() as tmp:
            src, obj = Path(tmp, 'a.cpp'), Path(tmp, 'a.o')
            # grow_table is data a code limit on `grow` must not count.
            src.write_text('int grow_table[64] = {1};\n'
                           'int grow(int x) { return grow_table[x] * 3 + 1; }\n')
            subprocess.run(['/usr/bin/g++-14', '-O1', '-c', '-ffunction-sections', str(src),
                            '-o', str(obj)], check=True)
            size = footprint.text_size(footprint.sections(str(obj)))
            self.assertGreater(size, 0)
            for limit, want in ((str(size), 0), (str(size - 1), 1), ('grow=%d' % size, 0),
                                ('grow=0', 1)):
                with redirect_stdout(io.StringIO()) as out:
                    got = footprint.check(str(obj), [], [], False, max_text=[limit])
                self.assertEqual(got, want, (limit, out.getvalue()))


class Probe(unittest.TestCase):
    """`probe BINARY REGEX...`: what a gate's patterns match before the gate is written."""

    def test_every_defined_symbol_is_read_sized_or_not(self):
        self.assertEqual(footprint.parse_listing(NM), [
            ('vtr::cxxabi::(anonymous namespace)::states', 0x290, 'b'),
            ('vtr::cxxabi::this_core_state()', 0x10, 'T'),
            ('local_no_size', 0, 't'),
            ('vtr::exec::states_seen', 4, 'B')])

    def test_matches_with_their_bytes_largest_first(self):
        syms = footprint.parse_listing(NM)
        self.assertEqual(footprint.probe_lines(syms, ['states', 'size'], top=1), [
            "probe 'states': 2 symbols, 660 bytes (0 of code)",
            '       656 b vtr::cxxabi::(anonymous namespace)::states',
            '    (1 more)',
            "probe 'size': 1 symbol, 0 bytes (0 of code)",
            '         0 t local_no_size'])
        self.assertEqual(footprint.probe_lines(syms, ['this_core'])[0],
                         "probe 'this_core': 1 symbol, 16 bytes (16 of code)")

    def test_a_pattern_matching_nothing_is_named(self):
        self.assertEqual(footprint.probe_lines(footprint.parse_listing(NM), ['nope']),
                         ["probe 'nope': matches nothing (a --require or a limit on it is "
                          "vacuous)"])

    def test_probe_on_a_compiled_object(self):
        import io
        import subprocess
        import tempfile
        from contextlib import redirect_stdout
        with tempfile.TemporaryDirectory() as tmp:
            src, obj = Path(tmp, 'a.cpp'), Path(tmp, 'a.o')
            src.write_text('namespace vtr::q { int grow(int x) { return x * 3 + 1; } }\n')
            subprocess.run(['/usr/bin/g++-14', '-O1', '-c', str(src), '-o', str(obj)],
                           check=True)
            with redirect_stdout(io.StringIO()) as out:
                code = footprint.main(['probe', str(obj), r'vtr::q::grow\(int\)', 'absent'])
            self.assertEqual(code, 1)
            self.assertRegex(out.getvalue(), r"probe 'vtr::q::grow\\\\\(int\\\\\)': 1 symbol, "
                             r"\d+ bytes \(\d+ of code\)\n +\d+ T vtr::q::grow\(int\)\n")
            self.assertIn("probe 'absent': matches nothing", out.getvalue())
            with redirect_stdout(io.StringIO()):
                self.assertEqual(footprint.main(['probe', str(obj), 'grow']), 0)


class SymbolDiff(unittest.TestCase):
    def test_fold_empties_outer_template_arguments(self):
        self.assertEqual(footprint.fold('vtr::fat::checker<vtr::fat::volume<a<b>>, c>::run(int)'),
                         'vtr::fat::checker<>::run(int)')
        self.assertEqual(footprint.fold('f<int>(std::span<char const, 18446744073709551615ul>)'),
                         'f<>(std::span<>)')

    def test_section_groups_sum_subsections(self):
        found = {'.text': 10, '.text.f': 5, '.textual': 100, '.rodata.str1.1': 3,
                 '.data': 2, '.data.rel.ro': 4, '.bss.x': 8, '.comment': 50}
        self.assertEqual(footprint.section_groups(found),
                         {'.text': 15, '.rodata': 3, '.data': 6, '.bss': 8})

    def test_fold_keeps_comparison_and_shift_operators(self):
        for name in ('bool operator<(a const&, b const&)', 'x::operator<<(int)',
                     'operator<=>(p, q)', 'operator>>=(int)', 'it::operator->()'):
            self.assertEqual(footprint.fold(name), name)
        self.assertEqual(footprint.fold('bool operator< <int>(v<int>)'),
                         'bool operator< <>(v<>)')

    def test_instantiations_add_up_and_ignore_drops(self):
        syms = [('f<int>()', 10), ('f<long>()', 12), ('g()', 5), ('vtr::raise(int)', 40)]
        self.assertEqual(footprint.folded_sizes(syms, ignore='raise'),
                         {'f<>()': [22, 2], 'g()': [5, 1]})

    def test_the_delta_lists_changes_largest_first(self):
        before = {'f<>()': [22, 2], 'g()': [5, 1], 'same()': [7, 1], 'gone()': [3, 1]}
        after = {'f<>()': [22, 3], 'g()': [55, 1], 'same()': [7, 1], 'new()': [-1 + 9, 1]}
        self.assertEqual(footprint.size_delta(before, after), [
            (50, 5, 55, 'g()', 1, 1), (8, 0, 8, 'new()', 0, 1), (-3, 3, 0, 'gone()', 1, 0),
            (0, 22, 22, 'f<>()', 2, 3)])

    def test_zero_byte_changes_are_counted_not_listed_unless_all(self):
        from unittest.mock import patch
        syms = {'a': [('GCC_except_table1', 0), ('f()', 10), ('g()', 4)],
                'b': [('GCC_except_table2', 0), ('GCC_except_table3', 0), ('f()', 12)]}
        for show_all in (False, True):
            lines = []
            with patch.object(footprint, 'sized_symbols', lambda b: syms[b]), \
                    patch.object(footprint, 'section_line', lambda a, b: 'sections'):
                rows = footprint.symbol_diff('a', 'b', top=1, out=lines.append,
                                             show_all=show_all)
            self.assertEqual(len(rows), 5, 'every change is returned (--same counts them)')
            self.assertIn('; 5 names differ', lines[1])
            if show_all:
                self.assertEqual(lines[3], '(4 more; --top N)')
                self.assertEqual(len(lines), 4, lines)
            else:
                self.assertEqual(lines[2:], [
                    '      -4        4 -> 0        g() (x1 -> x0)',
                    '(1 more; --top N)',
                    '(3 zero-byte change(s) not listed: only a count differs; --all lists '
                    'them)'])

    def test_all_reaches_the_diff(self):
        from unittest.mock import patch
        seen = []
        with patch.object(footprint, 'symbol_diff',
                          lambda *a, show_all=False, **k: seen.append(show_all) or []):
            footprint.main(['diff', 'a', 'b', '--symbols'])
            footprint.main(['diff', 'a', 'b', '--symbols', '--all'])
        self.assertEqual(seen, [False, True])

    def build(self, tmp, name, source):
        import subprocess
        src, obj = Path(tmp, name + '.cpp'), Path(tmp, name + '.o')
        src.write_text(source)
        subprocess.run(['/usr/bin/g++-14', '-O0', '-c', str(src), '-o', str(obj)], check=True)
        return str(obj)

    def run_main(self, *argv):
        import io
        from contextlib import redirect_stdout
        from unittest.mock import patch
        with patch.object(sys, 'argv', ['footprint.py'] + list(argv)), \
                redirect_stdout(io.StringIO()) as out:
            code = footprint.main()
        return code, out.getvalue()

    def test_two_builds_end_to_end(self):
        import tempfile
        base = 'template <class T> T twice(T x) { return x + x; }\n'
        with tempfile.TemporaryDirectory() as tmp:
            a = self.build(tmp, 'a', base + 'int use() { return twice<int>(1); }\n')
            same = self.build(tmp, 's', base + 'int use() { return twice<int>(1); }\n')
            b = self.build(tmp, 'b', base + 'long use() { return twice<int>(1) + '
                           'twice<long>(2) + twice<long>(3) * 7; }\n')
            code, out = self.run_main('diff', a, same, '--symbols', '--same')
            self.assertEqual(code, 0, out)
            self.assertIn('; 0 names differ', out)
            code, out = self.run_main('diff', a, b, '--symbols', '--same', '--top', '1')
            self.assertEqual(code, 1, out)
            lines = out.splitlines()
            self.assertIn('; 2 names differ', lines[1])
            self.assertEqual(len(lines), 4, out)
            self.assertRegex(lines[2], r'^ +\+\d+ +\d+ -> \d+ +use\(\)$')
            self.assertEqual(lines[3], '(1 more; --top N)')
            # The section line: b's .text is larger than a's, and the sizes are llvm-size's.
            text = re.match(r'^sections: \.text (\d+) -> (\d+) \(([+-]\d+)\), \.rodata \d+ '
                            r'-> \d+ \([+-]\d+\), \.data \d+ -> \d+ \([+-]\d+\), \.bss \d+ '
                            r'-> \d+ \([+-]\d+\)$', lines[0])
            self.assertIsNotNone(text, lines[0])
            before, after, delta = (int(g) for g in text.groups())
            self.assertGreater(after, before)
            self.assertEqual(delta, after - before)
            self.assertEqual(before, footprint.section_groups(footprint.sections(a))['.text'])
            code, out = self.run_main('diff', a, b, '--symbols')
            self.assertEqual(code, 0, out)
            self.assertIn('long twice<>(long) (x0 -> x1)', out)


REAL_RUN = footprint.subprocess.run


class BaseDiff(unittest.TestCase):
    """`diff --symbols --base REV TARGET`: git, check.py and ninja are mocked; the two
    "builds" copy two real objects into place."""

    def setUp(self):
        import tempfile
        self.tmp = tempfile.TemporaryDirectory()
        self.objs = {}
        for name, body in (('base', 'int use() { return 1; }\n'),
                           ('head', 'long use() { long v = 2; return v * v + 1; }\n')):
            self.objs[name] = SymbolDiff.build(None, self.tmp.name, name, body)
        self.root = Path(self.tmp.name, 'root')
        self.root.mkdir()
        self.work = Path(self.tmp.name, 'work')
        self.work.mkdir()
        self.calls, self.fail = [], set()

    def tearDown(self):
        self.tmp.cleanup()

    def fake_run(self, cmd, **kw):
        import shutil
        import subprocess
        self.calls.append(cmd)
        rc, out = 0, ''
        if cmd[:2] == ['git', '-C'] and cmd[3:5] == ['worktree', 'add']:
            rc = 1 if 'add' in self.fail else 0
            if not rc:
                Path(cmd[6]).mkdir(parents=True)
        elif cmd[:2] == ['git', '-C'] and cmd[3:5] == ['worktree', 'remove']:
            shutil.rmtree(cmd[6])
        elif cmd[1].endswith('check.py'):
            tree = Path(kw['cwd'])
            which = 'head' if tree == self.root else 'base'
            rc = 1 if which in self.fail else 0
            if not rc:
                dest = tree / 'build' / cmd[4] / 'vtr' / 'img'
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(self.objs[which], dest)
        elif cmd[0] == 'ninja':
            out = '%s:\n  input: phony\n    vtr/img\n  outputs:\n' % cmd[-1]
        else:
            return REAL_RUN(cmd, **kw)  # llvm-nm on the copies
        return subprocess.CompletedProcess(cmd, rc, out, 'refused' if rc else '')

    def diff(self, *extra):
        import io
        from contextlib import redirect_stdout
        from unittest.mock import patch
        with patch.object(footprint, 'ROOT', str(self.root)), \
                patch.object(footprint.subprocess, 'run', self.fake_run), \
                redirect_stdout(io.StringIO()) as out:
            code = footprint.main(['diff', '--symbols', '--base', 'main', 'img', '-p',
                                   'linux-clang', '--workdir', str(self.work)] + list(extra))
        return code, out.getvalue()

    def test_all_reaches_the_base_diff(self):
        from unittest.mock import patch
        seen = []
        with patch.object(footprint, 'symbol_diff',
                          lambda *a, show_all=False, **k: seen.append(show_all) or []):
            self.diff()
            self.diff('--all')
        self.assertEqual(seen, [False, True])

    def test_builds_the_base_in_its_own_worktree_and_compares(self):
        code, out = self.diff('--same')
        self.assertEqual(code, 1, out)
        self.assertIn('use()', out)
        adds = [c for c in self.calls if c[3:5] == ['worktree', 'add']]
        self.assertEqual(adds[0][-1], 'main')
        self.assertTrue(adds[0][6].startswith(str(self.work)))
        builds = [c for c in self.calls if c[1].endswith('check.py')]
        self.assertEqual([b[2:] for b in builds], [['build', '-p', 'linux-clang', 'img']] * 2)
        self.assertTrue(builds[0][1].startswith(str(self.work)))  # the base's own check.py
        self.assertEqual(list(self.work.iterdir()), [])  # the worktree and copy are gone
        self.assertTrue(any(c[3:5] == ['worktree', 'remove'] for c in self.calls))

    def test_a_missing_workdir_is_made(self):
        self.work = Path(self.tmp.name, 'new', 'work')
        code, out = self.diff()
        self.assertEqual(code, 0, out)
        self.assertIn('\nsections: .text ', out)
        self.assertEqual(list(self.work.iterdir()), [])

    def test_a_failed_build_exits_2_and_cleans_up(self):
        for what in ('add', 'base', 'head'):
            self.fail, self.calls = {what}, []
            code, out = self.diff()
            self.assertEqual(code, 2, (what, out))
            self.assertEqual(list(self.work.iterdir()), [], what)
            self.assertEqual(any(c[3:5] == ['worktree', 'remove'] for c in self.calls),
                             what != 'add', what)

    def test_the_built_file_is_the_phony_targets_input(self):
        from unittest.mock import patch
        import subprocess
        out = 'web_app:\n  input: phony\n    platforms/x/web_app\n  outputs:\n'
        with patch.object(footprint.subprocess, 'run',
                          return_value=subprocess.CompletedProcess([], 0, out, '')):
            self.assertEqual(footprint.built_file('/b', 'web_app'), '/b/platforms/x/web_app')
        with patch.object(footprint.subprocess, 'run',
                          return_value=subprocess.CompletedProcess([], 0, 'f.o:\n  input: CXX\n',
                                                                   '')):
            self.assertEqual(footprint.built_file('/b', 'f.o'), '/b/f.o')

    def test_base_wants_symbols_and_no_second_binary(self):
        import io
        from contextlib import redirect_stderr, redirect_stdout
        from unittest.mock import patch

        def refuse(cmd, **kw):  # a usage error must not reach git or a build
            raise AssertionError('ran %s' % cmd[:2])
        for argv in (['diff', '--base', 'main', 'img'],
                     ['diff', '--symbols', '--base', 'main', 'a', 'b'],
                     ['diff', '--symbols', 'a']):
            with redirect_stderr(io.StringIO()), redirect_stdout(io.StringIO()), \
                    patch.object(footprint.subprocess, 'run', refuse), \
                    self.assertRaises(SystemExit):
                footprint.main(argv)


class AtomicInstructions(unittest.TestCase):
    def test_each_architectures_atomics_are_found_in_their_functions(self):
        import subprocess
        from unittest.mock import patch
        listing = ('00000000 <push>:\n       0:\tnop\n'
                   '00000002 <.L3>:\n       2:\tlr.w\ta5, (a0)\n       6:\tsc.w.rl\ta4, a1, (a0)\n'
                   '00000010 <take>:\n      10:\tamoswap.w.aq\ta0, zero, (a0)\n'
                   '00000020 <plain>:\n      20:\tlrw\ta0\n'
                   '      24:\tsc\tr1\n      28:\tlw\ta0, 0(a0)\n'
                   '00000030 <x86>:\n      30:\tlock\n      34:\tldaddal\tw0, w1, [x2]\n')
        with patch.object(footprint.subprocess, 'run',
                          return_value=subprocess.CompletedProcess([], 0, listing, '')):
            self.assertEqual(footprint.atomic_functions('x.o'), {'push': 2, 'take': 1, 'x86': 2})


if __name__ == '__main__':
    unittest.main()
