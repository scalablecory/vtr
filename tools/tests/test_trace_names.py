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


def decode(table, application=None):
    """(functions [(start, size, name)], types [(at, name)]) of a table, read as
    names.hpp's reader does; `application`, a list given, gets the starts of the functions
    classed as the application's, and None appended when the table is unclassed."""
    magic, version, block, flags, total, nfun, ntype, nname = struct.unpack_from(
        '<4sHBBIIII', table)
    assert magic == b'VTRN' and version == 2 and total == len(table)
    at = 24
    rows = [struct.unpack_from('<III', table, at + 12 * i) for i in range(nfun)]
    funcs = [(s, z, n & ~trace_names.APPLICATION) for s, z, n in rows]
    if application is not None:
        application.extend(s for s, _, n in rows if n & trace_names.APPLICATION)
        if not flags & trace_names.CLASSED:
            application.append(None)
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
        _, _, _, _, _, _, _, names = struct.unpack_from('<4sHBBIIII', table)
        self.assertEqual(names, 42)  # 40 function names, ns::f07() once, two types

    def test_an_unclassed_table_has_no_classes(self):
        application = []
        decode(trace_names.encode([(0x100, 0x10, b'f()')], []), application)
        self.assertEqual(application, [None])

    def test_the_application_bit_marks_its_functions_only(self):
        functions = [(0x100 * (i + 1), 0x40, b'ns::f%02d()' % i) for i in range(20)]
        application = []
        funcs, _ = decode(trace_names.encode(functions, [], {0x300, 0x1400}), application)
        self.assertEqual(application, [0x300, 0x1400])
        self.assertTrue(funcs == sorted(functions))  # the bit is not part of the name index

    def test_an_empty_class_set_is_still_classed(self):
        application = []
        decode(trace_names.encode([(0x100, 0x10, b'f()')], [], set()), application)
        self.assertEqual(application, [])

    def test_front_coding_shares_prefixes(self):
        restarts, blob = trace_names.front_coded([b'abc', b'abd', b'b'])
        self.assertEqual(restarts, [0])
        self.assertEqual(blob, b'\x03abc' + b'\x02\x01d' + b'\x00\x01b')
        restarts, _ = trace_names.front_coded([b'n%02d' % i for i in range(33)])
        self.assertEqual(len(restarts), 3)

    def test_fixture_is_the_documented_one(self):
        application = []
        funcs, types = decode(trace_names.fixture(), application)
        self.assertEqual(application, [0x200, 0x2700])  # ns::f01() and ns::f38()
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


class Sources(unittest.TestCase):
    """Which declaring files are the application's sources (is_source)."""

    def test_the_same_path_is_a_source(self):
        self.assertTrue(trace_names.is_source('/t/app/a.cpp', {'/t/app/a.cpp'}, None))

    def test_another_checkouts_file_is_matched_from_the_trees_root(self):
        sources = {'/w/one/examples/app/a.cpp'}
        self.assertTrue(trace_names.is_source('/w/two/examples/app/a.cpp', sources, '/w/one'))
        self.assertFalse(trace_names.is_source('/w/two/examples/app/a.cpp', sources, None))

    def test_another_file_of_the_same_name_is_not(self):
        sources = {'/w/one/examples/app/a.cpp'}
        self.assertFalse(trace_names.is_source('/w/two/examples/lib/a.cpp', sources, '/w/one'))
        self.assertFalse(trace_names.is_source('/w/two/xexamples/app/a.cpp', sources, '/w/one'))

    def test_a_source_outside_the_root_is_matched_only_whole(self):
        sources = {'/elsewhere/a.cpp'}
        self.assertFalse(trace_names.is_source('/w/two/elsewhere/a.cpp', sources, '/w/one'))
        self.assertTrue(trace_names.is_source('/elsewhere/a.cpp', sources, '/w/one'))


class Clones(unittest.TestCase):
    def test_a_coroutines_clones_are_classed_with_it(self):
        functions = {0x10: (4, '_Z4shipR5store.resume'), 0x20: (4, '_Z4shipR5store.cleanup'),
                     0x30: (4, '_Z4shipR5store.destroy'), 0x40: (4, '_Z4shipR5store'),
                     0x50: (4, '_Z5otherv.cleanup'), 0x60: (4, '_Z4shipR5storeX.cleanup'),
                     0x70: (4, '_Z4ship.cold')}
        self.assertEqual(trace_names.with_clones({0x10}, functions), {0x10, 0x20, 0x30})
        # The ramp's spreads to its clones, never to a cold part or a namesake's clone.
        self.assertEqual(trace_names.with_clones({0x40}, functions), {0x10, 0x20, 0x30, 0x40})
        self.assertEqual(trace_names.with_clones(set(), functions), set())

    def test_the_base_name_drops_only_a_coroutines_suffix(self):
        self.assertEqual(trace_names.coroutine_base('_Z1fv.actor'), '_Z1fv')
        self.assertEqual(trace_names.coroutine_base('_Z1fv.cold'), '_Z1fv.cold')
        self.assertEqual(trace_names.coroutine_base('memcpy'), 'memcpy')


class Symbolizer(unittest.TestCase):
    """declaring_files on a symbolizer's output (a stand-in script prints it)."""

    # A path as a build's debug information holds it: through the build directory.
    OUTPUT = ('0x1000\nf()\n  Filename: /t/a.cpp\n  Function start filename: /t/b/../a.cpp\n'
              '  Function start line: 3\n  Function start address: 0x1000\n  Line: 4\n\n'
              # the debug information of a dropped function: it starts elsewhere
              '0x1060\ng()\n  Filename: /t/b.hpp\n  Function start filename: /t/b.hpp\n'
              '  Function start address: 0x0\n\n'
              # no debug information
              '0x10a0\nh\n  Filename: ??\n  Function start address: 0x10a0\n\n')

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.script = os.path.join(self.dir, 'symbolizer')
        with open(os.path.join(self.dir, 'out.txt'), 'w') as f:
            f.write(self.OUTPUT)
        with open(self.script, 'w') as f:
            f.write('#!/bin/sh\ncat > /dev/null\ncat %s\n' % os.path.join(self.dir, 'out.txt'))
        os.chmod(self.script, 0o755)
        self.saved = trace_names.SYMBOLIZER
        trace_names.SYMBOLIZER = self.script

    def tearDown(self):
        trace_names.SYMBOLIZER = self.saved
        shutil.rmtree(self.dir)

    def test_only_a_function_starting_at_the_address_gets_its_file(self):
        self.assertEqual(trace_names.declaring_files('x.elf', [0x1000, 0x1060, 0x10a0]),
                         {0x1000: '/t/a.cpp'})

    def test_a_clone_without_its_own_file_is_classed_with_its_coroutine(self):
        functions = {0x1000: (4, '_Z1fv.resume'), 0x1060: (4, '_Z1fv.cleanup'),
                     0x10a0: (4, 'h')}
        self.assertEqual(trace_names.classes('x.elf', functions, ['/t/a.cpp']),
                         {0x1000, 0x1060})


@unittest.skipUnless(os.path.exists(GXX) and os.path.exists(trace_names.SYMBOLIZER),
                     'needs g++-14 and llvm-symbolizer-20')
class Classes(unittest.TestCase):
    """A program linked here with debug information: the application's source app.cpp,
    which instantiates a template its library header lib.hpp declares, and the library's
    lib.cpp."""

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        files = {
            'lib.hpp': 'template <class T> __attribute__((noinline)) T twice(T v) '
                       '{ return v + v; }\nint helper(int);\n',
            'lib.cpp': '#include "lib.hpp"\n__attribute__((noinline)) int helper(int x) '
                       '{ return x * 3; }\n',
            'app.cpp': '#include "lib.hpp"\n'
                       'extern "C" const char __trace_names[];\n'
                       '__attribute__((noinline)) int mine(int x) { return twice(x) + 1; }\n'
                       'extern "C" int _start() { return helper(mine(1)) + __trace_names[0]; }\n',
        }
        for name, text in files.items():
            with open(os.path.join(self.dir, name), 'w') as f:
                f.write(text)
        self.app = os.path.join(self.dir, 'app.cpp')
        self.elf = self.link(['-g'])

    def link(self, flags):
        out = os.path.join(self.dir, 'x%d.elf' % len(flags))
        # exceptions-off: a fixture ELF linked with no runtime, read only for its DWARF.
        subprocess.run([GXX, '-O1', *flags, '-nostdlib', '-static', '-fno-exceptions',
                        self.app, os.path.join(self.dir, 'lib.cpp'), '-o', out,
                        '-Wl,--defsym=__image_start=0x400000',
                        '-Wl,--defsym=__trace_names=0x500000',
                        '-Wl,--unresolved-symbols=ignore-all'], check=True)
        return out

    def tearDown(self):
        shutil.rmtree(self.dir)

    def classed(self, elf, sources):
        """{name: whether it is the application's} of the table of `elf`."""
        with open(elf, 'rb') as f:
            application = []
            funcs, _ = decode(trace_names.table(f.read(), elf, sources), application)
        return {n: s in application for s, _, n in funcs}

    def test_the_applications_own_functions_are_its_and_a_library_template_is_not(self):
        got = self.classed(self.elf, [self.app])
        self.assertEqual((got[b'mine(...)'], got[b'_start'], got[b'twice<...>(...)'],
                          got[b'helper(...)']), (True, True, False, False))

    def test_a_relative_or_indirect_source_path_names_the_same_file(self):
        indirect = os.path.join(self.dir, '..', os.path.basename(self.dir), 'app.cpp')
        self.assertTrue(self.classed(self.elf, [indirect])[b'mine(...)'])

    def test_another_checkouts_sources_are_matched_from_its_root(self):
        # As when a compiler cache built the object in another checkout of the tree.
        other = os.path.join(self.dir, 'other-checkout')
        out = os.path.join(self.dir, 'table.bin')
        args = ['trace_names.py', self.elf, out, '--app-sources',
                os.path.join(other, 'app.cpp')]
        with self.assertRaises(SystemExit):
            trace_names.main(args)
        trace_names.main(args + ['--source-root', other])
        with open(out, 'rb') as f:
            application = []
            decode(f.read(), application)
        self.assertEqual(len(application), 2)  # mine and _start

    def test_without_sources_the_table_is_unclassed(self):
        with open(self.elf, 'rb') as f:
            application = []
            decode(trace_names.table(f.read()), application)
        self.assertEqual(application, [None])

    def test_an_image_without_debug_information_cannot_be_classed(self):
        with self.assertRaisesRegex(trace_names.Unclassable, 'no debug information'):
            self.classed(self.link([]), [self.app])

    def test_sources_that_hold_no_function_cannot_class(self):
        with self.assertRaisesRegex(trace_names.Unclassable, 'no function is declared'):
            self.classed(self.elf, [os.path.join(self.dir, 'other.cpp')])

    def test_a_missing_symbolizer_cannot_class(self):
        saved = trace_names.SYMBOLIZER
        trace_names.SYMBOLIZER = os.path.join(self.dir, 'no-such-symbolizer')
        try:
            with self.assertRaisesRegex(trace_names.Unclassable, 'is missing'):
                self.classed(self.elf, [self.app])
        finally:
            trace_names.SYMBOLIZER = saved

    def test_the_command_line_writes_a_classed_table_or_fails(self):
        out = os.path.join(self.dir, 'table.bin')
        trace_names.main(['trace_names.py', self.elf, out, '--app-sources', self.app])
        with open(out, 'rb') as f:
            application = []
            decode(f.read(), application)
        self.assertEqual(len(application), 2)  # mine and _start
        with self.assertRaises(SystemExit):
            trace_names.main(['trace_names.py', self.link([]), out, '--app-sources', self.app])


if __name__ == '__main__':
    unittest.main()
