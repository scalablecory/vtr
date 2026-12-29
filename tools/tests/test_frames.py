"""tools/frames/frames.py: DWARF structure parsing, frame selection and budget checks, on
dwarfdump text written here (no compiler or binary needed)."""
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'frames'))
import frames

# Two coroutine frames (one with a nested structure that must not end it, one member an
# elided callee frame) and a plain structure.
DUMP = """\
0x00000010:   DW_TAG_structure_type
                DW_AT_name	("_Z3fooi.Frame")
                DW_AT_byte_size	(0x40)

0x00000020:     DW_TAG_member
                  DW_AT_name	("a")
                  DW_AT_type	(0x1 "int")
                  DW_AT_data_member_location	(0x00)

0x00000030:     DW_TAG_structure_type
                  DW_AT_name	("inner")
                  DW_AT_byte_size	(0x08)

0x00000038:       DW_TAG_member
                    DW_AT_name	("x")
                    DW_AT_data_member_location	(0x00)

0x00000040:     DW_TAG_member
                  DW_AT_name	("big")
                  DW_AT_type	(0x2 "char[48]")
                  DW_AT_data_member_location	(0x10)

0x00000050:   DW_TAG_structure_type
                DW_AT_name	("_Z3bari.coro_frame_ty")
                DW_AT_byte_size	(0x100)

0x00000060:     DW_TAG_member
                  DW_AT_name	("__coro_frame")
                  DW_AT_type	(0x3 "_Z3fooi.Frame")
                  DW_AT_data_member_location	(0x20)

0x00000070:   DW_TAG_structure_type
                DW_AT_name	("plain")
                DW_AT_byte_size	(0x10)
"""

NAMES = {'_Z3fooi': 'ns::conn<int, x<y>>::foo(int)', '_Z3bari': 'ns::conn<long>::bar(int)'}

# coro's frame header in its namespace, as llvm-dwarfdump writes it, with the members that
# VTR_ASYNC_FRAMES gives it or without them; and a declaration of it with no members.
def header_dump(*members):
    lines = ['0x00000100:   DW_TAG_namespace', '                DW_AT_name\t("vtr")', '',
             '0x00000110:     DW_TAG_structure_type', '                  DW_AT_declaration\t(true)',
             '                  DW_AT_name\t("async_frame")', '',
             '0x00000120:     DW_TAG_structure_type',
             '                  DW_AT_name\t("async_frame")',
             '                  DW_AT_byte_size\t(0x20)', '']
    for i, name in enumerate(members):
        lines += [f'0x0000013{i}:       DW_TAG_member',
                  f'                    DW_AT_name\t("{name}")',
                  f'                    DW_AT_data_member_location\t(0x{8 * i:02x})', '']
    return lines


def fake_demangle(names):
    return [NAMES[n] for n in names]


class AsyncKey(unittest.TestCase):
    def test_a_header_with_a_site_takes_the_async_budgets(self):
        structs = frames.parse_structs(
            header_dump('continuation', 'failure', 'outer', 'site') + DUMP.splitlines())
        self.assertEqual(frames.async_key(structs, 'GNU-Debug'), 'GNU-Debug-async')

    def test_a_header_without_one_keeps_the_key(self):
        structs = frames.parse_structs(header_dump('continuation', 'failure') + DUMP.splitlines())
        self.assertEqual(frames.async_key(structs, 'GNU-Debug'), 'GNU-Debug')

    def test_a_site_in_another_structure_keeps_the_key(self):
        dump = [line.replace('"async_frame"', '"other_frame"')
                for line in header_dump('continuation', 'failure', 'outer', 'site')]
        structs = frames.parse_structs(dump + DUMP.splitlines())
        self.assertEqual(frames.async_key(structs, 'clang'), 'clang')

    def test_no_header_keeps_the_key(self):
        self.assertEqual(frames.async_key(frames.parse_structs(DUMP.splitlines()), 'k'), 'k')


class Parse(unittest.TestCase):
    def test_top_level_structures_with_their_members(self):
        structs = frames.parse_structs(DUMP.splitlines())
        self.assertEqual([s['name'] for s in structs],
                         ['_Z3fooi.Frame', '_Z3bari.coro_frame_ty', 'plain'])
        foo = structs[0]
        self.assertEqual(foo['size'], 0x40)
        self.assertEqual([(m['name'], m['offset']) for m in foo['members']],
                         [('a', 0), ('big', 0x10)])

    def test_largest_members_are_spans_to_the_next_member(self):
        foo = frames.parse_structs(DUMP.splitlines())[0]
        self.assertEqual(frames.largest_members(foo, 1), [(0x30, 'big', 'char[48]')])


class Select(unittest.TestCase):
    def test_only_coroutine_frames_matching_the_pattern_by_short_name(self):
        found = frames.frames(frames.parse_structs(DUMP.splitlines()), fake_demangle, r'::bar')
        self.assertEqual(list(found), ['ns::conn<>::bar'])
        self.assertEqual(found['ns::conn<>::bar']['size'], 0x100)

    def test_the_largest_instantiation_is_kept(self):
        structs = frames.parse_structs(DUMP.splitlines())
        structs.append({'name': '_Z3fooi.Frame', 'size': 0x80, 'members': []})
        structs.append({'name': '_Z3fooi.Frame', 'size': 0x20, 'members': []})
        found = frames.frames(structs, fake_demangle)
        self.assertEqual(found['ns::conn<>::foo']['size'], 0x80)

    def test_an_excluded_elided_frame_is_left_out_to_the_next_member(self):
        found = frames.frames(frames.parse_structs(DUMP.splitlines()), fake_demangle, r'::bar',
                              r'::foo$')
        self.assertEqual(found['ns::conn<>::bar']['size'], 0x20)
        self.assertEqual(found['ns::conn<>::bar']['full_size'], 0x100)

    def test_an_excluded_frame_inside_a_kept_elided_frame_is_left_out(self):
        structs = frames.parse_structs(DUMP.splitlines())
        structs.append({'name': '_Z3bazi.coro_frame_ty', 'size': 0x200, 'members': [
            {'name': 'a', 'type': 'int', 'offset': 0},
            {'name': '__coro_frame', 'type': '_Z3bari.coro_frame_ty', 'offset': 0x10},
            {'name': 'b', 'type': 'int', 'offset': 0x110}]})
        NAMES['_Z3bazi'] = 'ns::conn<char>::baz(int)'
        try:
            found = frames.frames(structs, fake_demangle, r'::ba[rz]', r'::foo$')
        finally:
            del NAMES['_Z3bazi']
        self.assertEqual(found['ns::conn<>::baz']['size'], 0x200 - 0xE0)

    def test_without_exclude_an_elided_frame_counts(self):
        found = frames.frames(frames.parse_structs(DUMP.splitlines()), fake_demangle, r'::bar')
        self.assertNotIn('full_size', found['ns::conn<>::bar'])

    def test_short_name_drops_nested_arguments_and_parameters(self):
        self.assertEqual(frames.short_name('a::b<c<d>, e>::f(g<h>) const'), 'a::b<>::f')

    def test_short_name_drops_a_return_type_and_keeps_anonymous_namespaces(self):
        self.assertEqual(
            frames.short_name('vtr::task<void> (anonymous namespace)::h::s<x<y>>(int)'),
            '(anonymous namespace)::h::s<>')


class Check(unittest.TestCase):
    def found(self, **sizes):
        return {k: {'size': v} for k, v in sizes.items()}

    def test_within_budget_passes(self):
        self.assertEqual(frames.check(self.found(f=100), {'f': 100}), [])

    def test_over_budget_fails(self):
        self.assertEqual(frames.check(self.found(f=101), {'f': 100}),
                         ['f: 101 B, over its budget of 100 B'])

    def test_a_coroutine_without_a_budget_fails(self):
        self.assertEqual(frames.check(self.found(f=1, g=2), {'f': 10}), ['g: 2 B, no budget'])

    def test_a_budget_for_a_missing_coroutine_fails(self):
        self.assertEqual(frames.check(self.found(f=1), {'f': 10, 'h': 5}),
                         ['h: budgeted (5 B) but not in the binary'])


def sized(**sizes):
    return {k: {'size': v} for k, v in sizes.items()}


class Propose(unittest.TestCase):
    def test_measured_plus_64_rounded_up_to_64(self):
        self.assertEqual(frames.propose(sized(a=1, b=64, c=100, d=127, e=128, z=0)),
                         {'a': 128, 'b': 128, 'c': 192, 'd': 192, 'e': 192, 'z': 64})

    def test_a_proposal_passes_its_own_check(self):
        found = sized(f=300, g=64)
        self.assertEqual(frames.check(found, frames.propose(found)), [])


class Diff(unittest.TestCase):
    def test_changes_largest_first_then_new_and_gone(self):
        got = frames.diff(sized(a=100, b=200, c=50, same=8), sized(a=132, b=150, n=40, same=8))
        self.assertEqual(got[0].split(), ['-50', '200', '->', '150', 'b'])
        self.assertEqual(got[1].split(), ['+32', '100', '->', '132', 'a'])
        self.assertEqual(got[2].split(), ['new', '40', 'n'])
        self.assertEqual(got[3].split(), ['gone', '50', 'c'])
        self.assertEqual(got[4], 'frames diff: 2 changed, 1 new, 1 gone, 1 unchanged; '
                                 'total -28 B')
        self.assertEqual(len(got), 5)

    def test_identical_binaries_print_only_the_count(self):
        self.assertEqual(frames.diff(sized(a=1), sized(a=1)),
                         ['frames diff: 0 changed, 0 new, 0 gone, 1 unchanged; total +0 B'])


class CommandLine(unittest.TestCase):
    """main() with the binary reader replaced by sizes given here."""

    def run_main(self, argv, binaries, spec=None, asynced=()):
        """`asynced`: the binaries that async_key says are built with VTR_ASYNC_FRAMES."""
        import io
        import json
        import tempfile
        from contextlib import redirect_stdout
        old_read, old_frames, old_key = frames.read_binary, frames.frames, frames.async_key
        frames.read_binary = lambda path: path
        frames.frames = lambda structs, demangle, pattern=None, exclude=None: binaries[structs]
        frames.async_key = lambda structs, key: key + '-async' if structs in asynced else key
        out = io.StringIO()
        try:
            with tempfile.TemporaryDirectory() as d:
                if spec is not None:
                    path = d + '/spec.json'
                    with open(path, 'w') as f:
                        json.dump(spec, f)
                    argv = [path if a == 'SPEC' else a for a in argv]
                with redirect_stdout(out):
                    rc = frames.main(argv)
        finally:
            frames.read_binary, frames.frames, frames.async_key = old_read, old_frames, old_key
        return rc, out.getvalue()

    def test_an_async_binary_is_checked_against_the_async_budgets(self):
        spec = {'pattern': '.', 'without_async': 'a_test',
                'budgets': {'gcc': {'f': 100}, 'gcc-async': {'f': 600}}}
        rc, out = self.run_main(['check', 'SPEC', 'BIN', 'gcc'], {'BIN': sized(f=500)}, spec,
                                asynced={'BIN'})
        self.assertEqual(rc, 0)
        self.assertIn('frames gcc-async:', out)
        rc, _ = self.run_main(['check', 'SPEC', 'BIN', 'gcc'], {'BIN': sized(f=500)}, spec)
        self.assertEqual(rc, 1)

    def test_budgets_that_no_test_reads_fail_the_check_until_they_are_dropped(self):
        both = {'gcc': {'f': 9999}, 'gcc-async': {'f': 600}, 'clang-async': {'f': 1}}
        spec = {'why': 'é', 'pattern': '.', 'budgets': both}
        for asynced in ({'BIN'}, ()):
            rc, out = self.run_main(['check', 'SPEC', 'BIN', 'gcc'], {'BIN': sized(f=500)}, spec,
                                    asynced=asynced)
            self.assertEqual(rc, 1)
            self.assertRegex(out, r'^\[FAIL\] \S+: no test reads its budgets for gcc: .* '
                                  r'tools/frames/frames.py drop-unread \S+\n$')
        with tempfile.TemporaryDirectory() as d:
            path, kept = Path(d, 'a.json'), Path(d, 'b.json')
            path.write_text(json.dumps(spec, indent=1, ensure_ascii=False) + '\n')
            kept.write_text(json.dumps({**spec, 'without_async': 'a_test'}))
            before = kept.read_text()
            rc, out = self.run_main(['drop-unread', str(path), str(kept)], {})
            self.assertEqual((rc, out), (0, '%s: gcc dropped\n%s: nothing dropped\n' % (
                path, kept)))
            del both['gcc']
            self.assertEqual(path.read_text(),
                             json.dumps(spec, indent=1, ensure_ascii=False) + '\n')
            self.assertEqual(kept.read_text(), before)
        self.assertEqual(self.run_main(['check', 'SPEC', 'BIN', 'gcc'], {'BIN': sized(f=500)},
                                       spec, asynced={'BIN'})[0], 0)

    def test_a_build_without_the_option_is_skipped_where_only_the_others_have_budgets(self):
        spec = {'pattern': '.', 'budgets': {'gcc-async': {'f': 600}}}
        rc, out = self.run_main(['check', 'SPEC', 'BIN', 'gcc'], {'BIN': sized(f=500)}, spec)
        self.assertEqual(rc, 77)
        self.assertRegex(out, '^SKIPPED: this build has VTR_ASYNC_FRAMES off, and ')
        self.assertEqual(self.run_main(['check', 'SPEC', 'BIN', 'clang'], {'BIN': sized(f=500)},
                                       spec)[0], 2)

    def test_an_async_binary_without_async_budgets_is_a_usage_error(self):
        rc, _ = self.run_main(['check', 'SPEC', 'BIN', 'gcc'], {'BIN': sized(f=50)},
                              {'pattern': '.', 'budgets': {'gcc': {'f': 100}}}, asynced={'BIN'})
        self.assertEqual(rc, 2)

    def test_diff(self):
        rc, out = self.run_main(['diff', 'A', 'B'], {'A': sized(f=10), 'B': sized(f=20)})
        self.assertEqual(rc, 0)
        self.assertIn('+10', out)

    def test_propose_prints_budgets_for_a_new_key_and_passes(self):
        import json
        rc, out = self.run_main(['check', 'SPEC', 'BIN', 'clang', '--propose'],
                                {'BIN': sized(f=500)},
                                {'pattern': '.', 'budgets': {'gcc': {'f': 1}}})
        self.assertEqual(rc, 0)
        self.assertEqual(json.loads(out), {'f': 576})

    def test_check_without_propose_still_fails_over_budget(self):
        rc, _ = self.run_main(['check', 'SPEC', 'BIN', 'gcc'], {'BIN': sized(f=500)},
                              {'pattern': '.', 'budgets': {'gcc': {'f': 1}}})
        self.assertEqual(rc, 1)


def struct(name, size, *members):
    """A frame struct whose members are (name, type, offset)."""
    return {'name': name, 'size': size,
            'members': [{'name': n, 'type': t, 'offset': o} for n, t, o in members]}


# caller (0x200) holds callee twice and leaf once; callee (0x40) holds leaf; other is a
# second instantiation of callee; plain is no frame.
TREE_NAMES = {'_Zc': 'ns::caller()', '_Zm': 'ns::callee<int>(int)',
              '_Zm2': 'ns::callee<long>(int)', '_Zl': 'ns::leaf()'}
TREE = [struct('_Zc.coro_frame_ty', 0x200, ('a', '_Zm.coro_frame_ty', 0x10),
               ('b', '_Zm.coro_frame_ty', 0x50), ('c', '_Zl.coro_frame_ty', 0x90),
               ('d', 'int', 0xa0)),
        struct('_Zm.coro_frame_ty', 0x40, ('x', 'int', 0), ('l', '_Zl.coro_frame_ty', 0x20)),
        struct('_Zm2.coro_frame_ty', 0x30),
        struct('_Zl.coro_frame_ty', 0x10),
        struct('plain', 0x8)]


def tree_demangle(names):
    return [TREE_NAMES[n] for n in names]


class Nesting(unittest.TestCase):
    def test_instances_lists_every_instantiation_largest_first(self):
        got = frames.instances(TREE, tree_demangle)
        self.assertEqual(got['ns::callee<>'], [(0x40, 'ns::callee<int>(int)'),
                                               (0x30, 'ns::callee<long>(int)')])
        self.assertEqual(frames.instances(TREE, tree_demangle, 'leaf'),
                         {'ns::leaf': [(0x10, 'ns::leaf()')]})
        # One frame described in two units: the larger counts once.
        dup = TREE + [struct('_Zl.coro_frame_ty', 0x8)]
        self.assertEqual(frames.instances(dup, tree_demangle, 'leaf'),
                         {'ns::leaf': [(0x10, 'ns::leaf()')]})

    def test_instance_name_keeps_arguments_and_drops_return_type_and_parameters(self):
        self.assertEqual(frames.instance_name(
            'vtr::task<std::expected<x, e>> ns::read<16ul, m<a (b)>>(int, ns::t<1>&)'),
            'ns::read<16ul, m<a (b)>>')
        self.assertEqual(frames.instance_name('(anonymous namespace)::h<int>(int)'),
                         '(anonymous namespace)::h<int>')

    def test_nested_shows_the_tree_with_repeats(self):
        by_name, dem = frames.index(TREE, tree_demangle)
        lines = frames.nested(by_name['_Zc.coro_frame_ty'], by_name, dem)
        self.assertEqual([l.split() for l in lines],
                         [['+128', 'ns::callee<>', 'x2'], ['+32', 'ns::leaf'],
                          ['+16', 'ns::leaf']])
        indent = [len(l) - len(l.lstrip()) for l in lines]
        self.assertEqual(indent[1], indent[0] + 2)  # leaf inside callee: one level deeper
        self.assertEqual(indent[2], indent[0])

    def test_elided_names_each_callee_and_its_callers(self):
        lines = frames.elided(TREE, tree_demangle)
        self.assertEqual([l.split() for l in lines[:-1]],
                         [['1', 'ns::callee<>', '<-', 'ns::caller'],
                          ['2', 'ns::leaf', '<-', 'ns::callee<>,', 'ns::caller']])
        self.assertEqual(lines[-1], 'frames elided: 2 of 3 coroutines are elided into a caller')
        self.assertEqual(frames.elided(TREE, tree_demangle, 'callee')[-1],
                         'frames elided: 1 of 1 coroutines are elided into a caller')


class Budget(unittest.TestCase):
    def test_writes_the_key_and_keeps_the_rest(self):
        import json
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            path = d + '/spec.json'
            Path(path).write_text(json.dumps(
                {'why': 'w', 'pattern': '.', 'budgets': {'gcc': {'a': 64},
                                                         'clang': {'a': 64, 'b': 128,
                                                                   'gone': 64}}},
                indent=1) + '\n')
            lines = frames.write_budgets(path, 'clang', {'a': 64, 'b': 192, 'c': 64})
            text = Path(path).read_text()
            spec = json.loads(text)
            self.assertEqual(spec['budgets'], {'gcc': {'a': 64},
                                               'clang': {'a': 64, 'b': 192, 'c': 64}})
            self.assertEqual(spec['why'], 'w')
            self.assertTrue(text.startswith('{\n "why"'))
            self.assertEqual([l.split() for l in lines],
                             [['128', '->', '192', 'b'], ['new', '->', '64', 'c'],
                              ['64', '->', 'gone', 'gone']])


class Subcommands(unittest.TestCase):
    """main()'s list flags, elided and budget, the binary reader returning TREE."""

    def run_main(self, argv, structs=TREE):
        import io
        from contextlib import redirect_stdout
        old = frames.read_binary, frames.demangle
        frames.read_binary, frames.demangle = (lambda path: structs), tree_demangle
        out = io.StringIO()
        try:
            with redirect_stdout(out):
                rc = frames.main(argv)
        finally:
            frames.read_binary, frames.demangle = old
        return rc, out.getvalue()

    def test_list_instances_and_nested(self):
        rc, out = self.run_main(['list', 'BIN', '--instances', '--nested'])
        self.assertEqual(rc, 0)
        self.assertIn('=     48  ns::callee<long>\n', out)
        self.assertIn('ns::callee<>  x2', out)
        rc, out = self.run_main(['list', 'BIN'])
        self.assertNotIn('=', out)
        self.assertNotIn('x2', out)
        rc, out = self.run_main(['list', 'BIN', '--nested'])
        self.assertNotIn('=', out)
        self.assertIn('x2', out)

    def test_list_nested_to_a_depth(self):
        def names(*args):
            return [l.split()[1] for l in self.run_main(['list', 'BIN', 'caller', *args])[1]
                    .splitlines()]
        whole = ['ns::caller', 'ns::callee<>', 'ns::leaf', 'ns::leaf']
        self.assertEqual(names('--nested'), whole)
        self.assertEqual(names('--nested', '--depth', '2'), whole)
        self.assertEqual(names('--nested', '--depth', '1'), [*whole[:2], 'ns::leaf'])
        self.assertEqual(names('--depth', '1'), [*whole[:2], 'ns::leaf'])
        for args in (['--depth'], ['--depth', 'x']):
            with mock.patch('sys.stderr'):
                self.assertEqual(self.run_main(['list', 'BIN', *args])[0], 2)

    def test_elided(self):
        rc, out = self.run_main(['elided', 'BIN'])
        self.assertEqual(rc, 0)
        self.assertIn('2 of 3 coroutines', out)

    def test_budget_writes_the_spec(self):
        import json
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            path = d + '/spec.json'
            Path(path).write_text(json.dumps({'pattern': 'caller', 'budgets': {}}))
            rc, out = self.run_main(['budget', path, 'BIN', 'k'])
            self.assertEqual(rc, 0)
            self.assertEqual(json.loads(Path(path).read_text())['budgets'],
                             {'k': {'ns::caller': 0x240}})
            self.assertIn('1 budgets written', out)
            Path(path).write_text(json.dumps({'pattern': 'nothing', 'budgets': {}}))
            self.assertEqual(self.run_main(['budget', path, 'BIN', 'k'])[0], 2)

    def test_budget_of_an_async_binary_writes_the_async_key(self):
        import json
        import tempfile
        header = struct('async_frame', 0x20, ('continuation', 'h', 0), ('site', 'u', 0x18))
        with tempfile.TemporaryDirectory() as d:
            path = d + '/spec.json'
            Path(path).write_text(json.dumps({'pattern': 'caller', 'budgets': {'k': {}}}))
            rc, _ = self.run_main(['budget', path, 'BIN', 'k'], TREE + [header])
            self.assertEqual(rc, 0)
            said = Path(path).read_text()
            self.assertEqual(json.loads(said)['budgets'],
                             {'k-async': {'ns::caller': 0x240}})  # nobody reads k's now
            # Nor are they written from a binary without the option.
            self.assertEqual(self.run_main(['budget', path, 'BIN', 'k'], TREE)[0], 2)
            self.assertEqual(Path(path).read_text(), said)
            for key in ('k-async', 'new-async'):  # the ending comes from the binary alone
                rc, _ = self.run_main(['budget', path, 'BIN', key], TREE + [header])
                self.assertEqual((rc, Path(path).read_text()), (2, said))


if __name__ == '__main__':
    unittest.main()
