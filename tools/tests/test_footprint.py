"""tools/footprint/footprint.py: the `--max-size REGEX=BYTES` limit of `check` (the
per-core C++ runtime state gate), `--alias NAME=TARGET` (an image without an interrupt
hook keeps the HAL's route an alias), `--max-text [REGEX=]BYTES` (an image's code, or
the code a pattern matches) and `--no-larger REGEX REFERENCE` (vtr::raise against a copy
of its body: core_raise_footprint). Mutations: tools/tests/footprint_mutations.json."""
import contextlib
import io
import json
from pathlib import Path
import re
import sys
import unittest
from unittest.mock import patch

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

    def test_match_totals_and_lists_what_it_finds_alone(self):
        from unittest.mock import patch
        syms = {'a': [('f<int>()', 10), ('f<long>()', 7), ('g()', 4)],
                'b': [('f<int>()', 13), ('f<long>()', 9), ('g()', 90)]}
        for match, total in (('f<int>', "'f<int>': 10 -> 13 bytes (+3)"),
                             ('f', "'f': 17 -> 22 bytes (+5)")):
            lines = []
            with patch.object(footprint, 'sized_symbols', lambda b: syms[b]), \
                    patch.object(footprint, 'section_line', lambda a, b: 'sections'):
                rows = footprint.symbol_diff('a', 'b', out=lines.append, match=match)
            self.assertEqual([r[3] for r in rows], ['f<>()'])
            self.assertIn('symbols matching %s in 1 -> 1 names;' % total, lines[1])

    def test_match_of_a_file_pair(self):
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            a = self.build(tmp, 'a', 'int f() { return 1; }\nint g() { return 1; }\n')
            b = self.build(tmp, 'b', 'int f() { return 1; }\nint g() { return f() * 7; }\n')
            code, out = self.run_main('diff', a, b, '--symbols', '--same', '--match', r'^f\(')
            self.assertEqual(code, 0, out)
            self.assertIn('; 0 names differ', out)
            code, out = self.run_main('diff', a, b, '--symbols', '--match', 'nothing')
            self.assertEqual(code, 2, out)
            self.assertIn("--match 'nothing' finds none in either build", out)
            for wrong in (('--match', 'f'), ('--symbols', '--match', '(')):
                with self.assertRaises(SystemExit), \
                        contextlib.redirect_stderr(io.StringIO()):
                    self.run_main('diff', a, b, *wrong)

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


class Parts(unittest.TestCase):
    BEFORE = [('tcp::send<a>(int)', 100), ('tcp::send<b>(int)', 60), ('log::line()', 40)]
    AFTER = [('tcp::send<a>(int)', 90), ('udp::send(int)', 30), ('log::line()', 45)]

    def run_it(self, *args):
        """(status, output) of the command with two binaries that hold BEFORE and AFTER."""
        said = io.StringIO()
        with patch.object(footprint, 'sized_symbols', lambda binary, types=None: getattr(
                self, binary.upper())), \
                patch.object(footprint, 'sections', lambda binary: {'.text': 1}), \
                contextlib.redirect_stdout(said):
            status = footprint.main(list(args))
        return status, said.getvalue()

    def test_a_symbol_counts_for_the_first_part_that_finds_it_or_for_the_rest(self):
        status, out = self.run_it('diff', 'before', 'after', '--symbols', '--part', 'sends=send',
                                  '--part', 'udp=^udp', '--part', 'two=x=y')
        self.assertEqual(status, 0)
        self.assertEqual([' '.join(line.split()) for line in out.splitlines()[-4:]], [
            'part sends -40 160 -> 120 in 2 -> 2 symbols',
            'part udp +0 0 -> 0 matches nothing',
            'part two +0 0 -> 0 matches nothing',
            'part the rest +5 40 -> 45 in 1 -> 1 symbols'])
        self.assertIn('symbols: 200 -> 165 bytes (-35)', out)  # the diff itself comes first
        self.assertNotIn('part ', self.run_it('diff', 'before', 'after', '--symbols')[1])

    def test_a_part_without_a_name_or_a_regex_is_a_usage_error(self):
        for args in (('--symbols', '--part', 'send'), ('--symbols', '--part', 'a=('),
                     ('--part', 'a=b')):
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                self.run_it('diff', 'before', 'after', *args)

    def test_repeats_are_the_names_that_differ_in_template_arguments_alone(self):
        self.IMAGE = [('f<a>()', 50), ('f<b<c>>()', 30), ('f<d>(int)', 99), ('g<a>()', 10),
                      ('g<b>()', 10), ('g<c>()', 15), ('h()', 500), ('i<a>()', 0), ('i<b>()', 0)]
        self.assertEqual(self.run_it('repeats', 'image'), (
            0, '2 names occur more than once: 115 bytes, 50 of them beyond the largest of each\n'
            '      80  x2    largest 50      f<>()\n'
            '      35  x3    largest 15      g<>()\n'))
        self.assertIn('\n(1 more; --top N)\n', self.run_it('repeats', 'image', '--top', '1')[1])


class BaseDiff(unittest.TestCase):
    """`diff --symbols [--base REV] TARGET`: the merge base, check.py and ninja are mocked;
    the two "builds" copy two real objects into place."""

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
        self.built, self.fail, self.rev, self.note = [], set(), 'unasked', None

    def tearDown(self):
        self.tmp.cleanup()

    def fake_run(self, cmd, **kw):
        import shutil
        import subprocess
        rc, out = 0, ''
        if cmd[1].endswith('check.py'):
            self.assertEqual(Path(kw['cwd']), self.root)
            self.built.append(('head', cmd[4], cmd[5]))
            rc = 1 if cmd[5] in self.fail else 0
            if not rc:
                dest = self.root / 'build' / cmd[4] / 'vtr' / (cmd[5] + '.elf')
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(self.objs['head'], dest)
        elif cmd[0] == 'ninja':
            out = '%s:\n  input: phony\n    vtr/%s.elf\n  outputs:\n' % (cmd[-1], cmd[-1])
        else:
            return REAL_RUN(cmd, **kw)  # llvm-nm on the copies
        return subprocess.CompletedProcess(cmd, rc, out, 'refused' if rc else '')

    def build_each(self, check_py, rev, preset, targets, out, root, base):
        """build_at.build_each: the base builds."""
        import shutil
        self.assertEqual((root, base), (str(self.root), str(self.work)))
        self.assertTrue(self.work.is_dir())
        self.assertTrue(callable(check_py.compiler_errors))
        self.built.append(('base', preset, *targets))
        if 'base' in self.fail:
            log = Path(out, preset + '-build.log')
            log.write_text('the log')
            raise footprint.build_at.Failed('build failed', str(log), ['x.cpp:1: error'])
        for t in targets:
            shutil.copyfile(self.objs['base'], Path(out, t + self.suffix))
        return {t: [str(Path(out, t + self.suffix))] for t in targets}

    suffix = '.elf'

    def diff(self, *args):
        """(exit code, output) of `diff --symbols ARGS`, with the builds it made in
        self.built and the revision it asked for in self.rev."""
        import io
        from contextlib import redirect_stdout
        from unittest.mock import patch
        self.built = []

        def revision(root, rev=None):
            self.assertEqual(root, str(self.root))
            self.rev = rev
            if rev == 'nosuch':
                raise LookupError('no commit nosuch')
            return 'c' * 40, self.note
        with patch.object(footprint, 'ROOT', str(self.root)), \
                patch.object(footprint.merge_base, 'base_revision', revision), \
                patch.object(footprint.build_at, 'build_each', self.build_each), \
                patch.object(footprint.subprocess, 'run', self.fake_run), \
                redirect_stdout(io.StringIO()) as out:
            code = footprint.main(['diff', '--symbols', '--workdir', str(self.work), *args])
        return code, out.getvalue()

    def test_match_reaches_the_base_diff_and_one_target_is_enough(self):
        code, out = self.diff('one', '--match', r'^use\(')
        self.assertEqual(code, 0, out)
        self.assertIn("symbols matching '^use\\\\(':", out)
        code, out = self.diff('one', '--match', 'nothing')
        self.assertEqual(code, 2, out)
        seen = iter([[], None])  # found in the first target alone
        with patch.object(footprint, 'symbol_diff', lambda *a, **k: next(seen)):
            self.assertEqual(self.diff('one,two', '--match', 'x')[0], 0)

    def test_what_was_compared_is_recorded_for_precheck(self):
        import footprint_due
        path = self.root / footprint_due.RECORD
        with patch.object(footprint_due, 'digests', return_value={'a.hpp': 'd1'}):
            self.fail = {'two'}  # does not build here
            self.assertEqual(self.diff('one,two', '-p', 'kvm-x86_64')[0], 2)
            self.assertEqual(json.loads(path.read_text()), [
                {'files': {'a.hpp': 'd1'}, 'targets': ['one'], 'preset': 'kvm-x86_64'}])
            path.unlink()
            self.diff('two', '-p', 'kvm-x86_64')
            self.assertFalse(path.exists())

    def test_all_reaches_the_base_diff(self):
        from unittest.mock import patch
        seen = []
        with patch.object(footprint, 'symbol_diff',
                          lambda *a, show_all=False, **k: seen.append(show_all) or []):
            self.diff('img')
            self.diff('img', '--all')
        self.assertEqual(seen, [False, True])

    def test_compares_with_the_merge_base_and_builds_it_once(self):
        code, out = self.diff('img', '--same')
        self.assertEqual((code, self.rev), (1, None), out)
        self.assertIn('use()', out)
        self.assertIn('\nsections: .text ', out)
        self.assertIn('base cccccccccccc, linux-clang: built img', out)
        self.assertEqual(self.built, [('head', 'linux-clang', 'img'),
                                      ('base', 'linux-clang', 'img')])
        code, again = self.diff('img', '--same')
        self.assertEqual(code, 1)
        self.assertEqual(self.built, [('head', 'linux-clang', 'img')])
        self.assertIn('base cccccccccccc, linux-clang: kept img', again)
        self.assertEqual(out[out.index('sections:'):], again[again.index('sections:'):])

    def test_a_named_base_is_used_and_what_else_it_counts_is_said(self):
        self.note = 'main has 3 commit(s) that this branch lacks'
        code, out = self.diff('--base', 'main', 'img')
        self.assertEqual((code, self.rev), (0, 'main'))
        self.assertIn('[note] ' + self.note, out)
        code, out = self.diff('--base', 'nosuch', 'img')
        self.assertEqual((code, self.built), (2, []))
        self.assertIn('no commit nosuch', out)

    def test_several_targets_and_presets_share_a_base_build_a_preset(self):
        self.diff('b')
        code, out = self.diff('a,b', '-p', 'linux-clang,linux-gcc')
        self.assertEqual(code, 0, out)
        self.assertEqual([b for b in self.built if b[0] == 'base'],
                         [('base', 'linux-clang', 'a'), ('base', 'linux-gcc', 'a', 'b')])
        self.assertEqual([b[1:] for b in self.built if b[0] == 'head'],
                         [(p, t) for p in ('linux-clang', 'linux-gcc') for t in 'ab'])
        for p in ('linux-clang', 'linux-gcc'):
            for t in 'ab':
                self.assertIn('\n== %s %s\nsections: ' % (t, p), out)
                self.assertIn('\n%s %s: sections: .text ' % (t, p), out)

    def test_a_failed_build_exits_2_and_the_others_are_shown(self):
        self.fail = {'a'}
        code, out = self.diff('a,b')
        self.assertEqual(code, 2)
        self.assertIn('a did not build here', out)
        self.assertIn('\n== b linux-clang\nsections: ', out)
        self.assertEqual(self.built[-1], ('base', 'linux-clang', 'b'))
        code, out = self.diff('a')  # an unknown one: no base is built for it
        self.assertEqual((code, self.built), (2, [('head', 'linux-clang', 'a')]))
        self.assertNotIn('footprint: base ', out)
        self.fail = {'base'}
        code, out = self.diff('c')
        self.assertEqual((code, self.built), (2, [('head', 'linux-clang', 'c'),
                                                  ('base', 'linux-clang', 'c')]))
        self.assertIn('x.cpp:1: error', out)
        log = out.split('log: ')[1].strip()
        self.assertEqual(Path(log).read_text(), 'the log')
        self.assertTrue(log.startswith(str(self.root)), log)
        self.fail = set()  # what failed was not kept
        self.assertEqual(self.diff('c')[0], 0)

    def test_a_base_without_the_file_that_is_built_here_exits_2(self):
        self.suffix = '.img'
        code, out = self.diff('img')
        self.assertEqual(code, 2)
        self.assertIn('img.elf is not among the files of img at cccccccccccc', out)

    def patch_diff(self, *args, head='head', dirty=''):
        """`diff` with --patch: build_at's worktrees are mocked, and what is asked of them is in
        self.asked."""
        import contextlib
        import shutil
        import subprocess
        self.asked = []
        change = Path(self.tmp.name, 'a.patch')
        change.write_text('a patch')

        @contextlib.contextmanager
        def patched(rev, path, root, base):
            self.asked.append((rev, path, root, base))
            if 'patch' in self.fail:
                raise footprint.build_at.Failed('it does not apply', None, ['a.cpp: 3'])
            yield 'c' * 40, '/scratch'

        def in_worktree(check_py, sha, preset, targets, out, tree):
            self.asked.append((sha, preset, tuple(targets), tree))
            if preset in self.fail:
                log = Path(out, preset + '-build.log')
                log.write_text('the log')
                raise footprint.build_at.Failed('build failed', str(log), ['y.cpp:2: error'])
            for t in targets:
                shutil.copyfile(self.objs[head], Path(out, t + '.elf'))
        with patch.object(footprint.build_at, 'patched', patched), \
                patch.object(footprint.build_at, 'in_worktree', in_worktree), \
                patch.object(footprint.build_at, 'git', lambda *a: (
                    subprocess.CompletedProcess(a, 0, dirty, ''))):
            code, out = self.diff('--patch', str(change), *args)
        self.assertEqual(self.asked[0][1:], (str(change), str(self.root), str(self.work)))
        return code, out

    def test_a_patch_is_compared_with_the_same_revision_without_it(self):
        code, out = self.patch_diff('a,b', '-p', 'linux-clang,linux-gcc')
        self.assertEqual(code, 0, out)
        self.assertEqual([self.asked[0][0], *self.asked[1:]], ['HEAD'] + [
            ('c' * 40, p, ('a', 'b'), '/scratch') for p in ('linux-clang', 'linux-gcc')])
        # The base is built, and nothing in the tree is.
        self.assertEqual(self.built, [('base', p, 'a', 'b') for p in ('linux-clang', 'linux-gcc')])
        self.assertEqual(out.count('1 -> 1 names; 1 names differ'), 4, out)
        self.assertNotIn('[note]', out)
        self.patch_diff('a', '--base', 'v1')
        self.assertEqual(self.asked[0][0], 'v1')

    def test_a_patch_is_not_recorded_as_this_tree_s_comparison(self):
        import footprint_due
        with patch.object(footprint_due, 'digests', return_value={'a.hpp': 'd1'}):
            self.assertEqual(self.patch_diff('a', '-p', 'kvm-x86_64')[0], 0)
            self.assertFalse((self.root / footprint_due.RECORD).exists())
            self.diff('a', '-p', 'kvm-x86_64')
            self.assertTrue((self.root / footprint_due.RECORD).exists())

    def test_what_a_patch_does_not_show_is_said(self):
        self.assertIn('[note] what is not committed here is in neither',
                      self.patch_diff('a', dirty=' M x.cpp\n')[1])
        code, out = self.patch_diff('a', head='base')
        self.assertEqual(code, 0)
        self.assertIn('[note] the patch changes the size of nothing in a:', out)

    def test_a_patch_that_does_not_apply_or_build_exits_2(self):
        self.fail = {'patch'}
        code, out = self.patch_diff('a')
        self.assertEqual((code, self.built, len(self.asked)), (2, [], 1))
        self.assertIn('it does not apply\n  a.cpp: 3', out)
        self.fail = {'linux-gcc'}
        code, out = self.patch_diff('a', '-p', 'linux-gcc,linux-clang')
        self.assertEqual(code, 2)
        self.assertIn('y.cpp:2: error', out)
        self.assertEqual(Path(out.split('log: ')[1].split('\n')[0]).read_text(), 'the log')
        self.assertIn('1 names differ', out)  # the other preset is shown

    def test_an_option_that_this_form_does_not_read_is_refused(self):
        import io
        from contextlib import redirect_stderr
        a, b = self.objs['base'], self.objs['head']
        for argv, why in (([a, b, '--same'], '--same goes with --symbols'),
                          ([a, b, '--top', '3', '--all'],
                           '--top goes with --symbols; --all goes with --symbols'),
                          ([a, b, '--ignore', 'x'], '--ignore goes with --symbols'),
                          ([a, b, '--symbols', '--lines', '3'], '--lines goes with --disasm'),
                          ([a, b, '--symbols', '-p', 'linux-gcc'], '--preset goes with a target'),
                          ([a, b, '--symbols', '--workdir', '/x'], '--workdir goes with a target')):
            with redirect_stderr(io.StringIO()) as err, self.assertRaises(SystemExit) as end:
                footprint.main(['diff', *argv])
            self.assertEqual(end.exception.code, 2)
            self.assertIn(why, err.getvalue())

    def test_a_base_wants_symbols_and_a_target(self):
        import io
        from contextlib import redirect_stderr, redirect_stdout
        from unittest.mock import patch

        def refuse(cmd, **kw):  # a usage error must not reach git or a build
            raise AssertionError('ran %s' % cmd[:2])
        for argv in (['diff', '--base', 'main', 'img'],
                     ['diff', '--symbols', '--base', 'main', 'a', 'b'],
                     ['diff', 'img'],
                     ['diff', '--symbols', '--patch', 'nosuch.patch', 'img'],
                     ['diff', '--symbols', '--patch', self.objs['base'], 'a', 'b'],
                     ['diff', '--symbols', self.objs['base']]):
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

    def test_a_call_of_the_compilers_outlined_atomics_is_one_and_they_are_not(self):
        import subprocess
        from unittest.mock import patch
        # An object, whose calls have a relocation; then a linked program's.
        listing = ('0000 <object>:\n      14:\tbl\t0x14 <object+0x14>\n'
                   '\t\t0014:  R_AARCH64_CALL26\t__aarch64_ldadd8_acq_rel\n'
                   '      18:\tb\t0x18 <object+0x18>\n'
                   '\t\t0018:  R_AARCH64_JUMP26\t__aarch64_cas1_relax\n'
                   '0020 <plain>:\n      24:\tbl\t0x24 <plain+0x4>\n'
                   '\t\t0024:  R_AARCH64_CALL26\t__aarch64_sync_cache_range\n'
                   '      28:\tadrp\tx1, 0x0 <plain>\n'
                   '\t\t0028:  R_AARCH64_ADR_PREL_PG_HI21\t__aarch64_have_lse_atomics\n'
                   '0030 <linked>:\n     69c:\tbl\t0x8c0 <__aarch64_ldeor8_rel>\n'
                   '     6a0:\tb\t0x880 <__aarch64_swp4_acq>\n'
                   '0880 <__aarch64_swp4_acq>:\n'
                   '     88c:\tcbz\tw16, 0x898 <__aarch64_swp4_acq+0x18>\n'
                   '     890:\tswpa\tw0, w0, [x1]\n'
                   '0900 <after>:\n     900:\tldeoral\tw0, w0, [x1]\n')
        with patch.object(footprint.subprocess, 'run',
                          return_value=subprocess.CompletedProcess([], 0, listing, '')) as run:
            self.assertEqual(footprint.atomic_functions('x.o'),
                             {'object': 2, 'linked': 2, 'after': 1})
        self.assertIn('-r', run.call_args.args[0])  # the relocations are asked for


class Asked(unittest.TestCase):
    """What there is nothing to look at for does not pass."""

    def main(self, *argv):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            try:
                status = footprint.main(list(argv))
            except SystemExit as e:
                status = e.code
        return status, out.getvalue()

    def test_a_check_without_a_rule_is_refused(self):
        status, out = self.main('check', sys.executable)
        self.assertEqual(status, 2)
        self.assertIn('no rule is given, so nothing of %s would be looked at' % sys.executable, out)
        self.assertNotIn(': ok', out)
        self.assertEqual(self.main('check', sys.executable, '--forbid', 'no_such_symbol_x')[0], 0)

    def test_a_binary_that_is_not_there_is_named(self):
        for argv in (['check', 'gone.elf', '--forbid', 'x'], ['report', 'gone.elf'],
                     ['probe', 'gone.elf', 'x'], ['repeats', 'gone.elf'],
                     ['check', 'gone.elf', '--atomics-only-in', 'x'],
                     ['consumer', 'x', '--component', 'x', '--manifest', 'gone.elf'],
                     ['diff', sys.executable, 'gone.elf'],
                     ['diff', 'gone.elf', sys.executable, '--symbols']):
            status, out = self.main(*argv)
            self.assertEqual((status, len(out.splitlines())), (2, 1), out)
            self.assertTrue(out.startswith('footprint: not looked at: '), out)
            self.assertIn('gone.elf', out)

    def test_a_file_that_is_no_binary_is_named(self):
        status, out = self.main('check', __file__, '--forbid', 'x')
        self.assertEqual((status, len(out.splitlines())), (2, 1), out)
        self.assertIn(__file__, out)

    def test_a_tool_that_is_not_installed_is_named(self):
        with patch.object(footprint, 'NM', 'no-such-nm'):
            self.assertEqual(self.main('check', sys.executable, '--forbid', 'x'), (
                2, 'footprint: not looked at: no-such-nm: No such file or directory\n'))


if __name__ == '__main__':
    unittest.main()
