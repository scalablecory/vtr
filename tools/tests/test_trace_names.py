"""Tests of tools/image-builder/trace_names.py: the readable names it keeps, the
front-coded layout (decoded here as names.hpp reads it), and the table of a small ELF the
test links (its functions' offsets from __image_start, its type names)."""
import importlib.util
import json
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from types import SimpleNamespace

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
    magic, version, block, flags, total, nfun, ntype, nname, rows_bytes = struct.unpack_from(
        '<4sHBBIIIII', table)
    assert magic == b'VTRN' and version == 3 and total == len(table)
    at = 28
    part = table[at:at + rows_bytes]
    pos, rows, end = 0, [], 0

    def number():
        nonlocal pos
        value = shift = 0
        while True:
            byte = part[pos]
            pos += 1
            value |= (byte & 127) << shift
            shift += 7
            if byte < 128:
                return value

    for i in range(nfun):
        if i % 16 == 0:
            pos = struct.unpack_from('<I', part, 4 * (i // 16))[0]
            start = number()
        else:
            folded = number()
            start = end + (folded // 2 if folded % 2 == 0 else -(folded + 1) // 2)
        size = number()
        rows.append((start, size, number()))
        end = start + size
    assert pos == len(part)
    funcs = [(s, z, n >> 1) for s, z, n in rows]
    if application is not None:
        application.extend(s for s, _, n in rows if n & trace_names.APPLICATION)
        if not flags & trace_names.CLASSED:
            application.append(None)
    at += rows_bytes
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


def decode_lines(table, sources=None, application=None):
    """[(the offset a call returns to, then for it and each function it is inlined into (the
    function inlined there or None for the outermost, file, line))] of a line table, read as
    lines.hpp's reader does; `sources`, a list given, gets its (file, line, text), and
    `application`, a set, the names of the inlined functions that are the application's."""
    magic, total, calls, inlined, *sizes = struct.unpack_from('<4s8I', table)
    assert magic == b'VTL4' and total == len(table) == 36 + sum(sizes)
    parts, at = [], 36
    for size in sizes:
        parts.append(table[at:at + size])
        at += size

    def rows(part, count, per_block, read):
        out = []
        for i in range(count):
            if i % per_block == 0:
                pos = [struct.unpack_from('<I', part, 4 * (i // per_block))[0]]

            def number():
                value = shift = 0
                while True:
                    byte = part[pos[0]]
                    pos[0] += 1
                    value |= (byte & 127) << shift
                    shift += 7
                    if byte < 128:
                        return value

            def difference():
                value = number()
                return value // 2 if value % 2 == 0 else -(value + 1) // 2

            def text(size):
                pos[0] += size
                return part[pos[0] - size:pos[0]]
            out.append(read(i % per_block == 0 or None, out, number, difference, text))
        return out

    def call(first, before, number, difference, _text):
        if first:
            return number(), number(), number(), number()
        step, (at, inner, file, line) = number(), before[-1]
        if step % 2:
            inner, file = inner + difference(), number()
        return at + step // 2, inner, file, line + difference()

    def name(_first, before, number, _difference, text):
        shared = number()
        return (before[-1][:shared] if shared else b'') + text(number())

    def names(part, highest):
        return [n.decode() for n in rows(part, highest + 1, 16, name)]
    found = rows(parts[0], calls, 32, call)
    inner = rows(parts[1], inlined, 32, lambda _f, _b, number, _d, _t: tuple(
        number() for _ in range(4)))
    functions = names(parts[2], max([g // 2 for *_, g in inner], default=-1))
    if application is not None:
        application.update(functions[g // 2] for *_, g in inner if g % 2)
    files = names(parts[3], max([f for _, _, f, _ in found] + [f for _, f, _, _ in inner]))
    out = []
    for at, into, file, line in found:
        places = []
        while into:
            outer, outer_file, outer_line, function = inner[into - 1]
            places.append((functions[function // 2], files[file], line))
            into, file, line = outer, outer_file, outer_line
        out.append((at, *places, (None, files[file], line)))
    if sources is not None and parts[4]:
        end, = struct.unpack_from('<I', parts[4])  # its one block is the part to its end

        def source(_first, _before, number, _difference, text):
            return number(), number(), text(number())
        while end < len(parts[4]):
            (file, line, text), = rows(struct.pack('<I', end) + parts[4][4:], 1, 1, source)
            sources.append((files[file], line, text))
            end += len(trace_names.number(file) + trace_names.number(line) +
                       trace_names.number(len(text)) + text)
    return out


class Offline(unittest.TestCase):
    def test_no_llvm_tool_gets_a_debuginfod_server(self):
        seen = []

        def run(command, **kwargs):
            seen.append((os.path.basename(command[0]), kwargs.get('env')))
            return subprocess.CompletedProcess(command, 0, '', '')

        saved = (trace_names.subprocess.run, os.environ.get('DEBUGINFOD_URLS'),
                 trace_names.os.path.exists)
        os.environ['DEBUGINFOD_URLS'] = 'https://debuginfod.example.invalid'
        trace_names.subprocess.run = run
        trace_names.os.path.exists = lambda path: True
        try:
            trace_names.declaring_files('x.elf', [0x1000])
            trace_names.symbolized('x.elf', [0x1000])
            trace_names.return_addresses('x.elf')
        finally:
            trace_names.subprocess.run, env, trace_names.os.path.exists = saved
            if env is None:
                del os.environ['DEBUGINFOD_URLS']
            else:
                os.environ['DEBUGINFOD_URLS'] = env
        self.assertEqual([tool for tool, _ in seen],
                         ['llvm-symbolizer-20', 'llvm-symbolizer-20', 'llvm-objdump-20'])
        for tool, env in seen:
            self.assertIsNotNone(env, tool)
            self.assertNotIn('DEBUGINFOD_URLS', env)


class AwaitWrapper(unittest.TestCase):
    def test_an_inlined_await_wrapper_leaves_its_line_to_the_coroutine(self):
        wrapper = {'FunctionName': '_Z4failR5store.__await_suspend_wrapper__await',
                   'FileName': '/src/coroutine', 'Line': 0}
        task = {'FunctionName': '_ZN3vtr4taskIvE7awaiter13await_suspendEv',
                'FileName': '/src/task.hpp', 'Line': 90}
        fail = {'FunctionName': '_Z4failR5store', 'FileName': '/src/hello.cpp', 'Line': 111}
        self.assertTrue(trace_names.unwrapped([task, wrapper, fail]) == [task, fail])
        self.assertTrue(trace_names.unwrapped([wrapper, fail]) == [fail])
        # One that is not inlined is the function that holds the call: kept.
        self.assertTrue(trace_names.unwrapped([wrapper]) == [wrapper])
        self.assertTrue(trace_names.unwrapped([task, fail]) == [task, fail])

    def test_symbolized_leaves_the_wrapper_out(self):
        line = json.dumps({'Symbol': [
            {'FunctionName': '_Z1fv.__await_suspend_wrapper__await', 'FileName': 'c', 'Line': 3},
            {'FunctionName': '_Z1fv', 'FileName': 'a.cpp', 'Line': 7}]})

        def run(command, **kwargs):
            return subprocess.CompletedProcess(command, 0, line + '\n', '')
        saved = trace_names.subprocess.run, trace_names.os.path.exists
        trace_names.subprocess.run = run
        trace_names.os.path.exists = lambda path: True
        try:
            found = trace_names.symbolized('x.elf', [0x1000])
        finally:
            trace_names.subprocess.run, trace_names.os.path.exists = saved
        self.assertEqual([[s['FunctionName'] for s in chain] for chain in found], [['_Z1fv']])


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

    def test_gccs_coroutine_clones_are_named_as_the_coroutine(self):
        # GCC's clone takes the frame's pointer; the coroutine takes nothing, or a store.
        self.assertEqual(trace_names.short_names([
            '_Z4billPZ4billvE14_Z4billv.Frame.actor',
            '_Z4billPZ4billvE14_Z4billv.Frame.destroy',
            '_Z4billPZ4billvE14_Z4billv.Frame.actor.cold', '_Z4billv.cold',
            '_Z4shipPZ4shipR5storeE20_Z4shipR5store.Frame.actor',
            '_ZN3bar4till4lookEPZNKS0_4lookEvE26_ZNK3bar4till4lookEv.Frame.actor']),
            [b'bill()', b'bill()', b'bill() (.actor.cold)', b'bill() (.cold)', b'ship(...)',
             b'bar::till::look() const'])
        # A frame type that names no coroutine leaves the clone's name as it is.
        self.assertEqual(trace_names.without_frame('_Z1gE9_Z1fv.Frame.actor'),
                         '_Z1gE9_Z1fv.Frame.actor')

    def test_no_return_type_and_an_enclosing_functions_list_says_none_or_some(self):
        self.assertEqual(trace_names.scoped('void g<...>()'), 'g<...>()')
        self.assertEqual(trace_names.scoped('auto bool v<...>(T&)::s'), 'v<...>(...)::s')
        self.assertEqual(trace_names.scoped('f(int, char) const::s::m'), 'f(...) const::s::m')
        self.assertEqual(trace_names.scoped('f()::s::m'), 'f()::s::m')
        self.assertEqual(trace_names.scoped("(anonymous namespace)::f(int)::'lambda'(int)::m"),
                         "(anonymous namespace)::f(...)::'lambda'(int)::m")
        # A constraint, an operator's name and a conversion's type are not return types.
        self.assertEqual(trace_names.scoped('f(int) requires (c<...>)::n'),
                         'f(...) requires (c<...>)::n')
        self.assertEqual(trace_names.scoped('a::operator<'), 'a::operator<')
        self.assertEqual(trace_names.scoped('a::operator unsigned long'),
                         'a::operator unsigned long')
        self.assertEqual(trace_names.scoped('f(int)::s', enclosing=False), 'f(int)::s')

    def test_a_lambdas_function_is_shortened_unless_two_lambdas_would_share_a_name(self):
        got = trace_names.short_names([
            '_ZZ1fiENKUlvE_clEv', '_ZZ1fcENKUlvE_clEv', '_ZZ1gidENKUlcE_clEc', '_Z1gIiEvT_',
            '_ZThn8_NSt17_Nested_exceptionI12order_failedED1Ev', '_ZdlPvm',
            '_ZZSt9terminatevEN3$_08__invokeEc'])
        self.assertEqual(got, [
            b"f(int)::'lambda'()::operator()() const",
            b"f(char)::'lambda'()::operator()() const",
            b"g(...)::'lambda'(char)::operator()(...) const", b'g<...>(...)',
            b'non-virtual thunk to std::_Nested_exception<...>::~_Nested_exception()',
            b'operator delete(...)', b'std::terminate()::$_0::__invoke(...)'])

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
        _, _, _, _, _, _, _, names, _ = struct.unpack_from('<4sHBBIIIII', table)
        self.assertEqual(names, 42)  # 40 function names, ns::f07() once, two types

    def test_random_rows_round_trip_with_shared_starts_overlaps_and_wide_numbers(self):
        for seed in range(20):
            rng = random.Random(seed)
            functions, mine = [], set()
            for _ in range(rng.randrange(1, 90)):
                # Starts on a coarse grid, so that some are equal; sizes up to 2**31.
                start = rng.choice([rng.randrange(0, 64) * 16, rng.randrange(0, 2**32)])
                size = rng.choice([0, 1, rng.randrange(1, 300), rng.randrange(1, 2**31)])
                functions.append((start, size, b'f%d' % rng.randrange(0, 30)))
                if rng.random() < 0.3:
                    mine.add(start)
            application = []
            funcs, _ = decode(trace_names.encode(functions, [], mine), application)
            self.assertTrue(funcs == sorted(functions), seed)
            self.assertEqual(sorted(application), sorted(s for s, _, _ in functions if s in mine))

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
        self.assertEqual(len(funcs), 42)
        self.assertEqual(funcs[0], (0x100, 0x80, b'ns::f00()'))
        self.assertEqual(funcs[39:41], [(0x2800, 0x40, b'ns::alias()'),
                                        (0x2800, 0x80, b'ns::f39()')])
        self.assertEqual(funcs[-1], (0x3000, 0x10, b'n' * 255))
        self.assertEqual(types, [(0x5000, b'vtr::state_conflict'), (0x5010, b'oops')])

    def test_the_appended_seed_is_the_fixture_behind_a_header_and_before_its_footer(self):
        seed, table = trace_names.appended_fixture(), trace_names.fixture()
        self.assertEqual(seed[:4], b'\x7fELF')
        self.assertTrue(seed[64:-8] == table)
        self.assertEqual(trace_names.FOOTER.unpack(seed[-8:]), (len(table), b'VTRN'))
        self.assertTrue(trace_names.without_appended(seed) == seed[:64])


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

    def test_size_check_cli_and_ci_currentness(self):
        # Extract the production caller, so restoring its output argument reproduces
        # the original self-invalidating fingerprint at the actual test_units boundary.
        import re
        cmake = os.path.join(ROOT, 'examples', 'hello-web', 'CMakeLists.txt')
        with open(cmake) as f:
            caller = re.search(r'add_test\(NAME hello_web_trace_names_size COMMAND (.*?)\)',
                               f.read(), re.S).group(1)
        generator = os.path.join(self.dir, 'tools', 'trace_names.py')
        os.makedirs(os.path.dirname(generator))
        shutil.copyfile(trace_names.__file__, generator)
        out = os.path.join(self.dir, 'names.bin')
        command = caller.replace('${Python3_EXECUTABLE}', sys.executable).replace(
            '${VTR_ROOT}/tools/image-builder/trace_names.py', generator).replace(
                '$<TARGET_FILE:hello_web>', self.elf).replace(
                    '${CMAKE_CURRENT_BINARY_DIR}/hello_web_trace_names.bin', out).split()
        bdir = os.path.join(self.dir, 'build', 'fixture')
        os.makedirs(bdir)
        with open(os.path.join(self.dir, 'CMakeLists.txt'), 'w') as f:
            f.write('cmake_minimum_required(VERSION 3.20)\nproject(size NONE)\n'
                    'enable_testing()\nadd_test(NAME size COMMAND ' +
                    ' '.join('"%s"' % a for a in command) + ')\n')
        subprocess.run(['cmake', '-S', self.dir, '-B', bdir], check=True,
                       capture_output=True)
        spec = importlib.util.spec_from_file_location('trace_size_ci',
                                                     os.path.join(ROOT, 'tools/ci/run.py'))
        ci = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(ci)
        original_path = sys.path[:]
        self.addCleanup(lambda: sys.path.__setitem__(slice(None), original_path))
        sys.path.insert(0, os.path.join(ROOT, 'tools'))
        ci.ROOT = self.dir
        ci.STATE = os.path.join(self.dir, 'state')
        ci.RUN = 'fixture-run'  # the pool runs inside one tier run
        ledger = ci.Ledger('size')

        def fingerprint():
            ci._stat_cache.clear()
            ci._dir_fp_cache.clear()
            ci._py_fp = None
            return ci.test_units('fixture', [])

        def passing_check():
            before = fingerprint()
            key, fp = before[0]
            result = ci.pool_run([(key, fp, command)], execute,
                                 SimpleNamespace(left=lambda: 60), ledger,
                                 os.path.join(self.dir, 'run.log'))
            self.assertEqual(result, (1, [], 0))
            self.assertEqual(fingerprint(), before)
            self.assertTrue(ledger.done(*fingerprint()[0]))
            self.assertFalse(os.path.exists(out))
            return before

        def execute(argv, _deadline):
            result = subprocess.run(argv, capture_output=True, text=True)
            return result.returncode == 0, result.stdout + result.stderr

        baseline = passing_check()
        self.assertEqual(passing_check(), baseline)
        with open(self.elf, 'wb') as f:
            f.write(self.data.replace(b'_Z4failv', b'_Z4nextv'))
        self.assertNotEqual(fingerprint(), baseline)
        changed = passing_check()
        with open(generator, 'a') as f:
            f.write('\n# changed generator input\n')
        self.assertNotEqual(fingerprint(), changed)
        passing_check()
        with open(self.elf, 'rb') as f:
            written = trace_names.table(f.read())
        functions = struct.unpack_from('<I', written, 12)[0]
        self.assertGreater(functions, 1)  # so that a total and a share differ
        each = len(written) / functions
        cli = [sys.executable, generator, self.elf]
        # At the share, and a byte of the whole table under it: the cap is per function.
        for cap, expected in [(each, 0), ((len(written) - 1) / functions, 1),
                              (each + 1, 0), (len(written) / (functions + 1), 1)]:
            result = subprocess.run(
                cli + ['--check-size', '--max-bytes-per-function', repr(cap)],
                capture_output=True, text=True)
            self.assertEqual(result.returncode, expected, result.stdout + result.stderr)
            self.assertIn('%d functions' % functions, result.stdout)
            self.assertIn('%.2f bytes a function' % each, result.stdout)
        for extra in [['--check-size'],
                      ['--check-size', out, '--max-bytes-per-function', '64'],
                      ['--check-size', '--max-bytes-per-function', '0'],
                      ['--check-size', '--max-bytes-per-function', '-1'],
                      ['--check-size', '--max-bytes', '65536'], []]:
            self.assertEqual(subprocess.run(cli + extra, capture_output=True).returncode, 2)
        with open(out, 'wb') as f:
            f.write(b'stale')
        self.assertEqual(subprocess.run(cli + [out], capture_output=True).returncode, 0)
        with open(self.elf, 'rb') as f:
            expected = trace_names.table(f.read())
        with open(out, 'rb') as f:
            self.assertEqual(f.read(), expected)
        with open(self.elf, 'wb') as f:
            f.write(b'not ELF')
        unreadable = subprocess.run(cli + ['--check-size', '--max-bytes-per-function', '64'],
                                    capture_output=True, text=True)
        self.assertNotIn(unreadable.returncode, (0, 2))  # refused, not a usage error
        self.assertIn('not a little-endian ELF64', unreadable.stderr)
        bad = os.path.join(self.dir, 'bad.elf')
        shutil.copyfile(self.elf, bad)
        with open(self.elf, 'wb') as f:
            f.write(self.data)
        bad_commands = [
            [sys.executable, generator, bad, '--check-size', '--max-bytes-per-function', '64'],
            cli + ['--check-size', '--max-bytes-per-function', '0.01']]
        for index, bad_command in enumerate(bad_commands):
            failed = ci.Ledger('failed-%d' % index)
            self.assertEqual(ci.pool_run([('size', 'failed-input', bad_command)], execute,
                                         SimpleNamespace(left=lambda: 60), failed,
                                         os.path.join(self.dir, 'failed.log')), (0, ['size'], 0))
            self.assertFalse(failed.done('size', 'failed-input'))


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

    def test_gccs_clone_names_its_coroutine_through_the_frame_type(self):
        self.assertEqual(trace_names.coroutine_base(
            '_Z4shipPZ4shipR5storeE20_Z4shipR5store.Frame.actor'), '_Z4shipR5store')
        self.assertEqual(trace_names.coroutine_base(
            '_Z4failPZ4failR5storeRN3vtr5alloc12arena_handleEE47_Z4failR5storeRN3vtr5alloc'
            '12arena_handleE.Frame.destroy'), '_Z4failR5storeRN3vtr5alloc12arena_handleE')
        # A length that does not reach the end is not the frame type's.
        self.assertEqual(trace_names.coroutine_base('_Z1gE9_Z1fv.Frame.actor'),
                         '_Z1gE9_Z1fv.Frame')

    def test_a_gcc_coroutines_clones_are_classed_with_its_ramp(self):
        functions = {0x10: (4, '_Z4shipPZ4shipR5storeE20_Z4shipR5store.Frame.actor'),
                     0x20: (4, '_Z4shipPZ4shipR5storeE20_Z4shipR5store.Frame.destroy'),
                     0x40: (4, '_Z4shipR5store'), 0x50: (4, '_Z4takeR5storej')}
        self.assertEqual(trace_names.with_clones({0x40}, functions), {0x10, 0x20, 0x40})


class Symbolizer(unittest.TestCase):
    """declaring_files on a symbolizer's output (a stand-in script prints it)."""

    @staticmethod
    def frame(name, file, declared, start):
        return {'Column': 0, 'Discriminator': 0, 'FileName': file, 'FunctionName': name,
                'Line': 4, 'StartAddress': start, 'StartFileName': declared, 'StartLine': 3}

    # A path as a build's debug information holds it: through the build directory.
    ANSWERS = [
        ('0x1000', [('f()', '/t/a.cpp', '/t/b/../a.cpp', '0x1000')]),
        # the debug information of a dropped function: it starts elsewhere
        ('0x1060', [('g()', '/t/b.hpp', '/t/b.hpp', '0x0')]),
        # no debug information
        ('0x10a0', [('h', '', '', '0x10a0')]),
        # GCC's coroutine ramp: its declaring file not known, as either style shows it
        ('0x10e0', [('ship(store&)', '/t/b/../c.cpp', '', '0x10e0')]),
        ('0x10f0', [('load(store&)', '/t/c.cpp', '<invalid>', '0x10f0')]),
        # the same, of a function the debug information starts elsewhere
        ('0x1120', [('k()', '/t/d.cpp', '', '0x1100')]),
        # a function that begins with an inlined call
        ('0x1140', [('take()', '/t/pool.hpp', '/t/pool.hpp', '0x1140'),
                    ('main', '/t/a.cpp', '/t/a.cpp', '0x1140')]),
        # a program part that the symbolizer cannot read
        ('0x1160', None)]

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.script = os.path.join(self.dir, 'symbolizer')
        with open(os.path.join(self.dir, 'out.txt'), 'w') as f:
            for address, frames in self.ANSWERS:
                entry = {'Address': address, 'ModuleName': 'x.elf'}
                if frames is not None:
                    entry['Symbol'] = [self.frame(*one) for one in frames]
                f.write(json.dumps(entry) + '\n')
        with open(self.script, 'w') as f:
            f.write('#!/bin/sh\nexec grep -F -f - %s\n' % os.path.join(self.dir, 'out.txt'))
        os.chmod(self.script, 0o755)
        self.saved = trace_names.SYMBOLIZER
        trace_names.SYMBOLIZER = self.script

    def tearDown(self):
        trace_names.SYMBOLIZER = self.saved
        shutil.rmtree(self.dir)

    def test_only_a_function_starting_at_the_address_gets_its_file(self):
        self.assertEqual(
            trace_names.declaring_files('x.elf', [0x1000, 0x1060, 0x10a0, 0x1160]),
            {0x1000: '/t/a.cpp'})

    def test_an_unknown_declaring_file_is_the_first_lines_file(self):
        files = trace_names.declaring_files('x.elf', [0x10e0, 0x10f0, 0x1120])
        self.assertEqual((files.get(0x10e0), files.get(0x10f0), files.get(0x1120)),
                         ('/t/c.cpp', '/t/c.cpp', None))

    def test_a_function_that_begins_with_an_inlined_call_has_its_own_file(self):
        self.assertEqual(trace_names.declaring_files('x.elf', [0x1140]).get(0x1140),
                         '/t/a.cpp')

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


class Appended(unittest.TestCase):
    """A hosted program's table, appended to its file (--append): a program linked here
    with debug information, at the default address (not position-independent) and as a
    PIE, its own source app.cpp."""

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.app = os.path.join(self.dir, 'app.cpp')
        with open(self.app, 'w') as f:
            f.write('__attribute__((noinline)) int mine(int x) { return x + 1; }\n'
                    'extern "C" int _start() { return mine(1); }\n')

    def tearDown(self):
        shutil.rmtree(self.dir)

    def link(self, flags, name='x'):
        out = os.path.join(self.dir, name)
        # exceptions-off: a fixture program linked with no runtime, never run.
        subprocess.run([GXX, '-O1', *flags, '-nostdlib', '-fno-exceptions', self.app, '-o', out,
                        '-Wl,--unresolved-symbols=ignore-all'], check=True)
        return out

    def read(self, path):
        with open(path, 'rb') as f:
            return f.read()

    def test_the_base_is_the_first_segments_address_less_its_offset(self):
        fixed = self.read(self.link(['-g', '-static', '-no-pie'], 'fixed'))
        self.assertEqual(trace_names.load_base(fixed), 0x400000)
        pie = self.read(self.link(['-g', '-fPIE', '-pie'], 'pie'))
        self.assertEqual(trace_names.load_base(pie), 0)
        with self.assertRaises(trace_names.Unreadable):
            trace_names.load_base(b'MZ' + bytes(100))

    def test_the_base_skips_other_segments_and_takes_the_loads_offset_away(self):
        # An ELF64 header with two program headers at 64: a PT_PHDR, then a PT_LOAD whose
        # file offset 0x1000 is loaded at 0x401000, so its first byte would be at 0x400000.
        header = bytearray(64)
        header[:6] = b'\x7fELF\x02\x01'
        struct.pack_into('<Q', header, 0x20, 64)
        struct.pack_into('<HH', header, 0x36, 56, 2)
        phdr = struct.pack('<IIQQ', 6, 4, 64, 0x400040).ljust(56, b'\0')
        load = struct.pack('<IIQQ', 1, 5, 0x1000, 0x401000).ljust(56, b'\0')
        self.assertEqual(trace_names.load_base(bytes(header) + phdr + load), 0x400000)
        with self.assertRaisesRegex(trace_names.Unreadable, 'no loaded segment'):
            trace_names.load_base(bytes(header) + phdr + phdr)

    def test_the_table_follows_the_program_with_its_footer_and_offsets_from_the_base(self):
        program = self.link(['-g', '-static', '-no-pie'])
        before = self.read(program)
        self.assertEqual(trace_names.main(['trace_names.py', '--append', program,
                                           '--app-sources', self.app]), 0)
        after = self.read(program)
        self.assertTrue(after.startswith(before))
        size, magic = struct.unpack_from('<I4s', after, len(after) - 8)
        self.assertEqual((magic, len(before) + size + 8), (b'VTRN', len(after)))
        application = []
        names, = struct.unpack_from('<I', after, len(before) + 8)  # the lines follow them
        funcs, _ = decode(after[len(before):len(before) + names], application)
        functions, _, _, _ = trace_names.symbols(before)
        address = next(a for a, (z, m) in functions.items() if m == '_Z4minei')
        by_name = {n: s for s, _, n in funcs}
        self.assertEqual(by_name[b'mine(...)'], address - 0x400000)
        self.assertIn(address - 0x400000, application)
        self.assertTrue(os.access(program, os.X_OK))

    def test_a_rerun_replaces_the_table_it_appended(self):
        program = self.link(['-g', '-fPIE', '-pie'])
        trace_names.main(['trace_names.py', '--append', program])
        once = self.read(program)
        trace_names.main(['trace_names.py', '--append', program])
        self.assertTrue(self.read(program) == once)

    def test_a_file_without_a_footer_or_whose_size_runs_past_it_is_kept_whole(self):
        data = self.read(self.link(['-g', '-fPIE', '-pie']))
        self.assertTrue(trace_names.without_appended(data) == data)
        past = data + struct.pack('<I4s', len(data) + 1, b'VTRN')
        self.assertTrue(trace_names.without_appended(past) == past)
        whole = data + struct.pack('<I4s', len(data) - 8, b'VTRN')
        self.assertEqual(len(trace_names.without_appended(whole)), 8)

    def test_a_failed_append_leaves_the_program_as_it_was(self):
        program = self.link(['-fPIE', '-pie'])  # no debug information: cannot class
        before = self.read(program)
        with self.assertRaises(SystemExit):
            trace_names.main(['trace_names.py', '--append', program, '--app-sources', self.app])
        self.assertTrue(self.read(program) == before)
        self.assertFalse(os.path.exists(program + '.names'))

    def test_the_line_table_follows_the_names_within_the_footers_size(self):
        with open(self.app, 'w') as f:
            f.write('__attribute__((noinline)) int leaf(int x) { asm(""); return x; }\n'
                    'inline __attribute__((always_inline)) int twice(int x) {\n'
                    '  return leaf(x) + 1;\n'
                    '}\n'
                    'extern "C" int _start() {\n'
                    '  int a = twice(1);\n'
                    '  a += leaf(2);\n'
                    '  asm("nop");\n'  # what follows the call is of another line
                    '  return a;\n'
                    '}\n')
        for flags in (['-g', '-static', '-no-pie'], ['-g', '-fPIE', '-pie']):
            program = self.link(flags)
            before = self.read(program)
            trace_names.main(['trace_names.py', '--append', program, '--lines'])
            after = self.read(program)
            size, _ = struct.unpack_from('<I4s', after, len(after) - 8)
            both = after[len(before):-8]
            self.assertEqual((len(both), both[7]), (size, 2))
            names = struct.unpack_from('<I', both, 8)[0]
            base = trace_names.load_base(before)
            start = next(a for a, (_, m) in trace_names.symbols(before)[0].items()
                         if m == '_start') - base
            rows = decode_lines(both[names:])
            self.assertEqual([r[1:] for r in rows if r[0] > start],
                             [(('twice(...)', 'app.cpp', 3), (None, 'app.cpp', 6)),
                              ((None, 'app.cpp', 7),)])
            trace_names.main(['trace_names.py', '--append', program, '--lines'])
            self.assertTrue(self.read(program) == after)

    def placed(self, app, flags=('-g', '-fPIE', '-pie'), header='', options=None,
               application=None):
        """The rows and the source lines behind the names of a program of `app` and, as a file
        that is not the application's, `header`; and the program's bytes. `options` are the
        tool's, `application` what decode_lines takes."""
        with open(os.path.join(self.dir, 'lib.hpp'), 'w') as f:
            f.write(header)
        with open(self.app, 'w') as f:
            f.write(app)
        program = self.link(flags)
        elf = self.read(program)
        trace_names.main(['trace_names.py', '--append', program,
                          *(options or ['--app-sources', self.app])])
        both = self.read(program)[len(elf):-8]
        sources = []
        rows = decode_lines(both[struct.unpack_from('<I', both, 8)[0]:], sources, application)
        return rows, sources, self.read(program)

    LIBRARY = ('__attribute__((noinline)) inline int leaf(int x) { asm(""); return x; }\n'
               'inline __attribute__((always_inline)) int twice(int x) {\n'
               '  return leaf(x) + 1;\n'
               '}\n'
               '__attribute__((noinline)) inline int library(int x) { return leaf(x) + 2; }\n'
               'namespace vtr::web_host { struct image_symbols {\n'
               '  __attribute__((noinline)) static int source_at(unsigned long pc) {\n'
               '    asm(""); return int(pc); }\n'
               '  __attribute__((noinline)) static int place_at(unsigned long pc) {\n'
               '    asm(""); return int(pc); } }; }\n')
    APPLICATION = ('#include "lib.hpp"\n'
                   'extern "C" int _start() {\n'
                   '  int a = twice(1);\n'
                   '    a  +=\tlibrary(2) +\n'
                   '         1;\n'
                   '  a += vtr::web_host::image_symbols::%s(1);\n'
                   '  asm("nop");\n'
                   '  return a;\n'
                   '}\n')

    def test_the_applications_calls_alone_have_their_places_and_lines(self):
        rows, sources, _ = self.placed(self.APPLICATION % 'source_at', header=self.LIBRARY)
        # Not library()'s own call; twice() is where the application calls it.
        self.assertEqual([r[1:] for r in rows],
                         [((None, 'app.cpp', n),) for n in (3, 4, 6)])
        self.assertEqual(sources, [
            ('app.cpp', 3, b'int a = twice(1);'), ('app.cpp', 4, b'a += library(2) + ...'),
            ('app.cpp', 6, b'a += vtr::web_host::image_symbols::source_at(1);')])

    ROUTER = ('template <int (*Handler)()> __attribute__((noinline)) int route() {\n'
              '  return twice(Handler()) + 4;\n'
              '}\n')
    HANDLER = ('#include "lib.hpp"\n'
               'inline __attribute__((always_inline)) int check(int x) {\n'
               '  return twice(x) + 3;\n'
               '}\n'
               'inline __attribute__((always_inline)) int handler() {\n'
               '  return check(1) + 1;\n'
               '}\n'
               'extern "C" int _start() {\n'
               '  int a = route<handler>();\n'
               '  a += vtr::web_host::image_symbols::source_at(1);\n'
               '  asm("nop");\n'
               '  return a;\n'
               '}\n')

    def test_the_applications_functions_inlined_into_a_librarys_are_named_there(self):
        rows, sources, _ = self.placed(self.HANDLER, header=self.LIBRARY + self.ROUTER)
        # Each function of the application's from the innermost, not the library's twice(), then
        # the library's own; not the call in route() that has nothing of the application's.
        self.assertCountEqual([r[1:] for r in rows], [
            (('check(...)', 'app.cpp', 3), ('handler()', 'app.cpp', 6), (None, 'lib.hpp', 12)),
            ((None, 'app.cpp', 9),), ((None, 'app.cpp', 10),)])
        self.assertEqual(sources, [
            ('app.cpp', 3, b'return twice(x) + 3;'), ('app.cpp', 6, b'return check(1) + 1;'),
            ('app.cpp', 9, b'int a = route<handler>();'),
            ('app.cpp', 10, b'a += vtr::web_host::image_symbols::source_at(1);')])

    def test_a_table_of_every_call_tells_the_applications_inlined_functions(self):
        for asked, expected in ((['--app-sources', self.app], {'check(...)', 'handler()'}),
                                ([], set())):
            application = set()
            rows, _, _ = self.placed(self.HANDLER, header=self.LIBRARY + self.ROUTER,
                                     options=['--lines', *asked], application=application)
            self.assertIn('twice(...)', {p[0] for r in rows for p in r[1:]})
            self.assertEqual(application, expected)

    def test_a_program_that_does_not_show_its_source_does_not_hold_it(self):
        rows, sources, program = self.placed(self.APPLICATION % 'place_at', header=self.LIBRARY)
        self.assertEqual(len(rows), 3)
        self.assertEqual(sources, [])
        self.assertNotIn(b'int a = twice(1);', program)

    def test_the_symbols_that_show_source_are_the_web_hosts(self):
        for name in ('image_symbols.hpp', 'hosted_symbols.hpp'):
            path = {'image_symbols.hpp': 'uefi', 'hosted_symbols.hpp': 'common'}[name]
            with open(os.path.join(ROOT, 'platforms', 'web-host', path, 'include', 'vtr',
                                   'web_host', name), encoding='utf-8') as f:
                self.assertRegex(f.read(), r'static std::string_view source_at\(std::uintptr_t')
        for mangled, shows in (('_ZN3vtr8web_host13image_symbols9source_atEm', True),
                               ('_ZN3vtr8web_host14hosted_symbols9source_atEm', True),
                               ('_ZN3vtr8web_host14hosted_symbols8place_atEm', False),
                               ('_ZNK3vtr11throw_trace10line_table9source_atEj', False)):
            self.assertIs(trace_names.shows_source({1: (2, mangled)}), shows, mangled)

    def test_an_awaited_coroutines_row_is_where_it_begins(self):
        rows, sources, program = self.placed(
            '#include <coroutine>\n'
            'struct task { struct promise_type {\n'
            '  task get_return_object() { return {}; }\n'
            '  std::suspend_never initial_suspend() noexcept { return {}; }\n'
            '  std::suspend_never final_suspend() noexcept { return {}; }\n'
            '  void return_void() {}\n'
            '  void unhandled_exception() {} }; };\n'
            'std::suspend_always wait();\n'
            'task\n'
            'waits() {\n'
            '  co_await wait();\n'
            '}\n'
            'extern "C" int _start() { waits(); return 0; }\n',
            ['-std=c++20', '-g', '-fPIE', '-pie'])
        elf = trace_names.without_appended(program)
        at, = (a for a, (_, m) in trace_names.symbols(elf)[0].items() if m.endswith('.destroy'))
        self.assertIn((at + 1, (None, 'app.cpp', 10)), rows)
        self.assertNotIn(10, [n for _, n, _ in sources])  # not a call, so no text

    def test_lines_need_debug_information(self):
        program = self.link(['-fPIE', '-pie'])
        with self.assertRaisesRegex(SystemExit, 'no debug information'):
            trace_names.main(['trace_names.py', '--append', program, '--lines'])


class Lines(unittest.TestCase):
    """The line table (lines.hpp's layout), read back here."""

    def test_the_fixture_is_the_documented_one(self):
        sources = []
        rows = decode_lines(trace_names.lines_fixture(), sources)
        self.assertEqual(sources, [('a.cpp', 7, b'no call();'), ('a.cpp', 100, b'throw oops{};'),
                                   ('a.cpp', 128, b'other(file);'),
                                   ('ab.hpp', 128, b'take(db, 9);')])
        self.assertEqual(len(rows), 100)
        self.assertEqual(rows[0], (0x10, (None, 'a.cpp', 100)))
        self.assertEqual(rows[1], (0x20, ('ns::f02(...)', 'ab.hpp', 107), (None, 'b.cpp', 1002)))
        five = rows[86]  # inlined call 5, which stands in call 4
        self.assertEqual([p[0] for p in five[1:]], ['ns::f05(...)', 'ns::f04(...)', None])
        with open(os.path.join(ROOT, 'libraries', 'core', 'throw-trace', 'fuzz', 'lines_corpus',
                               'fixture'), 'rb') as f:
            self.assertTrue(f.read() == trace_names.lines_fixture())

    def test_numbers(self):
        self.assertEqual([trace_names.number(n) for n in (0, 127, 128, 0xffffffff)],
                         [b'\0', b'\x7f', b'\x80\x01', b'\xff\xff\xff\xff\x0f'])
        self.assertEqual([trace_names.difference(n) for n in (0, -1, 1, -64, 64)],
                         [b'\0', b'\1', b'\2', b'\x7f', b'\x80\x01'])

    def test_a_call_in_another_file_than_the_one_before(self):
        table = trace_names.encode_lines([(9, 0, 1, 7), (4, 0, 0, 8), (12, 0, 1, 7)], [], [],
                                         [b'a.cpp', b'b.cpp'])
        self.assertEqual(decode_lines(table), [
            (4, (None, 'a.cpp', 8)), (9, (None, 'b.cpp', 7)), (12, (None, 'b.cpp', 7))])

    def test_a_source_line_says_where_its_statement_goes_on(self):
        for row, shown in (
                ('  take(db,\t 9);  ', 'take(db, 9);'),
                ('  return web::run<api>(', 'return web::run<api>( ...'),
                ('    store{}, web::h2{});', '... store{}, web::h2{});'),
                ('  }) + f(', '... }) + f( ...'),
                ('  int a = f(1) +', 'int a = f(1) + ...'),
                ('  if (take(db, 9)) {', 'if (take(db, 9)) {'),
                ('  for (auto x : all())', 'for (auto x : all())'),
                ('  case 3:', 'case 3:'),
                ('  log("(");  // one (', 'log("("); // one ('),  # a string's, a comment's
                ("  put('\\'', '(');", "put('\\'', '(');"),
                ('  f(); /* why', 'f(); /* why ...'),
                ('  // f(', '// f('),
                ('', '')):
            self.assertEqual(trace_names.excerpt(row), shown.encode(), row)

    def test_a_long_source_line_is_cut_to_whole_characters(self):
        most = trace_names.MAX_SOURCE
        whole = 'f("' + 'x' * (most - 6) + '");'
        self.assertEqual(trace_names.excerpt(whole), whole.encode())
        cut = trace_names.excerpt('f("' + 'x' * (most - 5) + '");')
        self.assertEqual((len(cut), cut[-5:]), (most, b'x ...'))
        for before in range(4):
            cut = trace_names.excerpt('/' * before + 'f("' + '\u20ac' * most + '");')
            self.assertLessEqual(len(cut), most)
            self.assertTrue(cut.decode('utf-8').endswith('\u20ac ...'))
        comment = trace_names.excerpt('// ' + '\u20ac' * most)
        self.assertLessEqual(len(comment), most)
        comment.decode('utf-8')

    def test_the_text_is_of_the_given_sources_and_calls_alone(self):
        with tempfile.TemporaryDirectory() as directory:
            app, other = (os.path.join(directory, n) for n in ('app.cpp', 'other.cpp'))
            for path in (app, other):
                with open(path, 'w') as f:
                    f.write('one();\ntwo();\n')
            text = trace_names.source_text([app])
            self.assertEqual(text({'FileName': app, 'Line': 2, 'FunctionName': 'f'}), b'two();')
            self.assertEqual(text({'FileName': app, 'Line': 9, 'FunctionName': 'f'}), b'')
            self.assertEqual(text({'FileName': app, 'Line': 2}), b'')
            self.assertEqual(text({'FileName': other, 'Line': 2, 'FunctionName': 'f'}), b'')

    def test_a_line_whose_text_two_files_of_one_name_dispute_has_none(self):
        def call(file, line):
            return [{'FileName': file, 'Line': line, 'FunctionName': 'f'}]
        texts = {('a/x.cpp', 3): b'one();', ('b/x.cpp', 3): b'two();',
                 ('a/x.cpp', 4): b'same();', ('b/x.cpp', 4): b'same();'}
        places = [(0x10 * i, call(*at)) for i, at in enumerate(texts, 1)]
        sources = []
        decode_lines(trace_names.lines('', 0, places,
                                       text=lambda s: texts[s['FileName'], s['Line']]), sources)
        self.assertEqual(sources, [('x.cpp', 4, b'same();')])

    def test_calls_of_both_architectures_are_found_by_their_name(self):
        text = ('  401000: e8 0b 00 00 00               \tcallq\t0x401010 <f>\n'
                '  401005: ff d0                        \tcall\t*%rax\n'
                '  401007: e9 00 00 00 00               \tjmp\t0x40100c <callback>\n'
                '  401010: 94000004     \tbl\t0x401020 <f>\n'
                '  401014: d63f0100     \tblr\tx8\n'
                '  401018: 54000040     \tb.eq\t0x401020 <blr>\n')
        self.assertEqual([int(m.group(1), 16) for m in trace_names.CALL.finditer(text)],
                         [0x401000, 0x401005, 0x401010, 0x401014])


class Image(unittest.TestCase):
    """elf2efi.py writes the tables of an image that refers to them into a section of its own."""

    def test_lines_follow_the_names_only_when_asked(self):
        path = os.path.join(ROOT, 'tools', 'image-builder', 'elf2efi.py')
        spec = importlib.util.spec_from_file_location('elf2efi', path)
        elf2efi = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(elf2efi)
        with tempfile.TemporaryDirectory() as directory:
            source, elf, efi = (os.path.join(directory, n) for n in ('a.cpp', 'a.elf', 'a.efi'))
            with open(source, 'w') as f:
                f.write('extern "C" const char __trace_names[];\n'
                        '__attribute__((noinline)) int leaf(int x) { asm(""); return x; }\n'
                        'extern "C" int efi_main() {\n'
                        '  return leaf(1) + __trace_names[0];\n'
                        '}\n')
            # exceptions-off: a fixture image, never run.
            subprocess.run([GXX, '-g', '-O1', '-fpic', '-shared', '-nostdlib', '-fno-exceptions',
                            '-fvisibility=hidden', '-fno-asynchronous-unwind-tables', source,
                            '-o', elf, '-Wl,-Bsymbolic,-z,separate-code,--build-id=none', '-Wl,-T',
                            os.path.join(ROOT, 'tools', 'image-builder', 'uefi.ld'),
                            '-Wl,-e,efi_main'], check=True)
            found = {}
            for lines in (False, True):
                elf2efi.main(elf, efi, lines=lines)
                with open(efi, 'rb') as f:
                    data = f.read()
                at = data.index(b'VTRN' + struct.pack('<H', trace_names.VERSION))
                total = struct.unpack_from('<I', data, at + 8)[0]
                found[lines] = data[at:at + total], data[at + 7], data[at + total:]
        self.assertEqual((found[False][1], found[True][1]), (0, 2))
        self.assertNotIn(b'VTL4', found[False][2])
        table = found[True][2]
        self.assertTrue(table.startswith(b'VTL4'))
        rows = decode_lines(table[:struct.unpack_from('<I', table, 4)[0]])
        self.assertEqual([r[1:] for r in rows], [((None, 'a.cpp', 4),)])


if __name__ == '__main__':
    unittest.main()
