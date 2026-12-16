"""Tests of tools/image-builder/trace_names.py: the readable names it keeps, the
front-coded layout (decoded here as names.hpp reads it), and the table of a small ELF the
test links (its functions' offsets from __image_start, its type names)."""
import importlib.util
import os
import shutil
import struct
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SPEC = importlib.util.spec_from_file_location(
    'trace_names', os.path.join(ROOT, 'tools', 'image-builder', 'trace_names.py'))
trace_names = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(trace_names)
GXX = '/usr/bin/g++-14'


def decode(table):
    """(functions [(start, size, name)], types [(at, name)]) of a table, read as
    names.hpp's reader does."""
    magic, version, block, total, nfun, ntype, nname = struct.unpack_from('<4sHHIIII', table)
    assert magic == b'VTRN' and version == 1 and total == len(table)
    at = 24
    funcs = [struct.unpack_from('<III', table, at + 12 * i) for i in range(nfun)]
    at += 12 * nfun
    types = [struct.unpack_from('<II', table, at + 8 * i) for i in range(ntype)]
    at += 8 * ntype
    blocks = (nname + block - 1) // block
    restarts = [struct.unpack_from('<I', table, at + 4 * i)[0] for i in range(blocks)]
    names_at = at + 4 * blocks

    def name(index):
        pos = names_at + restarts[index // block]
        text = b''
        for i in range(index - index % block, index + 1):
            shared = 0
            if i % block:
                shared = table[pos]
                pos += 1
            length = table[pos]
            pos += 1
            text = text[:shared] + table[pos:pos + length]
            pos += length
        return text

    return ([(s, z, name(n)) for s, z, n in funcs], [(a, name(n)) for a, n in types])


class Names(unittest.TestCase):
    def test_template_arguments_collapse(self):
        self.assertEqual(trace_names.collapse('a<b<c>, d>::f<int>'), 'a<...>::f<...>')
        self.assertEqual(trace_names.collapse('x::operator<'), 'x::operator<')
        self.assertEqual(trace_names.collapse('x<int>::operator<<'), 'x<...>::operator<<')
        self.assertEqual(trace_names.collapse('x::operator->'), 'x::operator->')

    def test_parameters_say_none_or_some(self):
        self.assertEqual(trace_names.parameters('f()'), '()')
        self.assertEqual(trace_names.parameters('int f(int, char)'), '(...)')
        self.assertEqual(trace_names.parameters('a::f() const'), '() const')
        self.assertEqual(trace_names.parameters('f(g(int)) [clone .actor]'), '(...)')
        self.assertEqual(trace_names.parameters('f() (.resume)'), '()')
        self.assertEqual(trace_names.parameters('memcpy'), '')

    def test_short_names_demangle_and_drop_coroutine_suffixes(self):
        got = trace_names.short_names([
            '_Z4failv', '_ZN3vtr4task4stepEi', '_Z4failv.resume', '_Z4failv.actor',
            '_ZN1aIiE1fIcEEvT_', 'memcpy', '_Z4failv.cold'])
        self.assertEqual(got[:6], [b'fail()', b'vtr::task::step(...)', b'fail()', b'fail()',
                                   b'a<...>::f<...>(...)', b'memcpy'])
        self.assertTrue(got[6].startswith(b'fail') and got[6] != b'fail()', got[6])

    def test_a_long_name_is_cut(self):
        long = '_Z' + str(300) + 'x' * 300 + 'v'
        self.assertEqual(len(trace_names.short_names([long])[0]), trace_names.MAX_NAME)

    def test_type_names(self):
        self.assertEqual(trace_names.type_names(['_ZTSN3vtr14state_conflictE', '_ZTS4oops',
                                                 '_ZTSN1aIiEE']),
                         [b'vtr::state_conflict', b'oops', b'a<...>'])


class Layout(unittest.TestCase):
    def test_round_trip_across_restart_blocks(self):
        functions = [(0x100 * (i + 1), 0x40, b'ns::f%02d()' % i) for i in range(40)]
        functions.append((0x80, 0x10, b'ns::f07()'))  # a name two functions share
        types = [(0x9000, b'oops'), (0x8000, b'vtr::state_conflict')]
        table = trace_names.encode(functions, types)
        funcs, got_types = decode(table)
        self.assertTrue(funcs == sorted(functions))
        self.assertEqual(got_types, sorted(types))
        _, _, _, _, _, _, names = struct.unpack_from('<4sHHIIII', table)
        self.assertEqual(names, 42)  # 40 function names, ns::f07() once, two types

    def test_front_coding_shares_prefixes(self):
        restarts, blob = trace_names.front_coded([b'abc', b'abd', b'b'])
        self.assertEqual(restarts, [0])
        self.assertEqual(blob, b'\x03abc' + b'\x02\x01d' + b'\x00\x01b')
        restarts, _ = trace_names.front_coded([b'n%02d' % i for i in range(33)])
        self.assertEqual(len(restarts), 3)

    def test_fixture_is_the_documented_one(self):
        funcs, types = decode(trace_names.fixture())
        self.assertEqual(len(funcs), 41)
        self.assertEqual(funcs[0], (0x100, 0x80, b'ns::f00()'))
        self.assertEqual(funcs[-1], (0x3000, 0x10, b'n' * 255))
        self.assertEqual(types, [(0x5000, b'vtr::state_conflict'), (0x5010, b'oops')])


@unittest.skipUnless(os.path.exists(GXX), 'needs g++-14')
class Elf(unittest.TestCase):
    """A program linked here: two functions and a type name, __image_start defined."""

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        source = os.path.join(self.dir, 'x.cpp')
        with open(source, 'w') as f:
            f.write('struct oops { virtual ~oops(); };\n'
                    'oops::~oops() {}\n'
                    'extern "C" const char __trace_names[];\n'
                    '__attribute__((noinline)) int fail() { return 7; }\n'
                    'int fail(int x) { return x + fail(); }\n'
                    'extern "C" int _start() { return fail(1) + __trace_names[0]; }\n')
        self.elf = os.path.join(self.dir, 'x.elf')
        # exceptions-off: a -nostdlib fixture ELF that links no runtime to throw with
        subprocess.run([GXX, '-O1', '-nostdlib', '-static', '-fno-exceptions', source,
                        '-o', self.elf, '-Wl,--defsym=__image_start=0x400000',
                        '-Wl,--defsym=__trace_names=0x500000',
                        '-Wl,--unresolved-symbols=ignore-all'], check=True)
        with open(self.elf, 'rb') as f:
            self.data = f.read()

    def tearDown(self):
        shutil.rmtree(self.dir)

    def test_functions_are_named_at_their_offsets(self):
        functions, _, image_start, names_at = trace_names.symbols(self.data)
        self.assertEqual(image_start, 0x400000)
        self.assertEqual(names_at, 0x500000)
        funcs, types = decode(trace_names.table(self.data))
        by_name = {n: (s, z) for s, z, n in funcs}
        self.assertIn(b'fail()', by_name)
        self.assertIn(b'fail(...)', by_name)
        address = next(a for a, (z, m) in functions.items() if m == '_Z4failv')
        self.assertEqual(by_name[b'fail()'], (address - 0x400000, functions[address][0]))
        self.assertIn(b'oops', [n for _, n in types])

    def test_an_elf_without_the_symbol_has_no_table_address(self):
        no_table = self.data.replace(b'__trace_names', b'__trace_nameZ')
        self.assertIsNone(trace_names.symbols(no_table)[3])

    def test_not_an_elf_is_refused(self):
        with self.assertRaises(trace_names.Unreadable):
            trace_names.symbols(b'MZ' + bytes(100))


if __name__ == '__main__':
    unittest.main()
