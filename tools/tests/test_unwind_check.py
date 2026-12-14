"""tools/footprint/unwind_check.py: the post-link unwind check, on small images linked here
with clang-20 and ld.lld-20 (x86-64 and RV32 for the .eh_frame_hdr search, Thumb for
.ARM.exidx), and on hand-built search tables."""
import contextlib
import io
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'footprint'))
import unwind_check  # noqa: E402

CLANG = '/usr/bin/clang-20'
LLD = '/usr/bin/ld.lld-20'
AR = '/usr/bin/llvm-ar-20'

# C functions get their entries from the compiler; the assembly ones are written without
# CFI: a typed function, an untyped entry label, and a label inside the typed one.
DWARF_C = 'int f(int x) { return x + 1; }\nint g(int x) { return f(x) * 2; }\n'
DWARF_ASM = """
  .text
  .globl bare_fn
  .type bare_fn, @function
bare_fn:
  ret
inside_bare:
  ret
  .size bare_fn, . - bare_fn
  .globl bare_label
bare_label:
  ret
"""
THUMB_C = 'int f(int x) { return x + 1; }\nint g(int x) { return x * 3; }\n'
THUMB_ASM = """
  .syntax unified
  .thumb
  .text
  .globl no_entry
  .type no_entry, %function
  .thumb_func
no_entry:
  bx lr
  .size no_entry, . - no_entry
  .globl cant
  .type cant, %function
  .thumb_func
cant:
  .fnstart
  .cantunwind
  bx lr
  .fnend
  .size cant, . - cant
"""


def build(tmp, name, target, sources, flags=(), ldflags=()):
    objs = []
    for i, (suffix, text) in enumerate(sources):
        src = Path(tmp) / ('%s%d%s' % (name, i, suffix))
        src.write_text(text)
        obj = src.with_suffix('.o')
        subprocess.run([CLANG, '--target=' + target, '-O1', '-ffreestanding', '-c',
                        '-funwind-tables', *flags, str(src), '-o', str(obj)], check=True)
        objs.append(str(obj))
    out = Path(tmp) / (name + '.elf')
    subprocess.run([LLD, '-static', '-e', '0', *ldflags, *objs, '-o', str(out)], check=True)
    return str(out), objs


def run(binary, exempt=None, runtimes=()):
    """(exit code, printed lines) of one check."""
    lines = []
    real_print = print
    try:
        unwind_check.print = lambda *a: lines.append(' '.join(str(x) for x in a))
        code = unwind_check.check(binary, exempt, runtimes)
    finally:
        unwind_check.print = real_print
    return code, lines


class DwarfImages(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        t = cls.tmp.name
        cls.good, _ = build(t, 'good', 'x86_64-linux-gnu', [('.c', DWARF_C)],
                            ldflags=['--eh-frame-hdr'])
        cls.bad, objs = build(t, 'bad', 'x86_64-linux-gnu',
                              [('.c', DWARF_C), ('.s', DWARF_ASM)], ldflags=['--eh-frame-hdr'])
        cls.nohdr, _ = build(t, 'nohdr', 'x86_64-linux-gnu', [('.c', DWARF_C)])
        cls.rv, _ = build(t, 'rv', 'riscv32-unknown-elf', [('.c', DWARF_C), ('.s', 'nop\n')],
                          flags=['-march=rv32imac', '-mno-relax'], ldflags=['--eh-frame-hdr'])
        cls.archive = str(Path(t) / 'libhelpers.a')
        subprocess.run([AR, 'rc', cls.archive, objs[1]], check=True)
        cls.exempt = Path(t) / 'exempt.json'
        cls.exempt.write_text('{"x86_64": [{"symbol": "bare_.*", "why": "test"}]}')

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def test_functions_with_entries_pass(self):
        code, lines = run(self.good)
        self.assertEqual(code, 0, lines)
        self.assertIn('x86_64', lines[-1])

    def test_a_typed_function_and_a_label_without_cfi_fail(self):
        code, lines = run(self.bad)
        self.assertEqual(code, 1)
        text = '\n'.join(lines)
        self.assertIn('bare_fn', text)
        self.assertIn('bare_label', text)
        # A label inside a function is that function's, not a second violation.
        self.assertNotIn('inside_bare', text)
        self.assertIn('2 without an entry', lines[-1])

    def test_the_exempt_list_names_stubs_by_pattern(self):
        code, lines = run(self.bad, str(self.exempt))
        self.assertEqual(code, 0, lines)

    def test_the_exempt_list_is_per_architecture(self):
        other = Path(self.tmp.name) / 'other.json'
        other.write_text('{"aarch64": [{"symbol": "bare_.*", "why": "test"}]}')
        code, _ = run(self.bad, str(other))
        self.assertEqual(code, 1)

    def test_the_runtime_archive_exempts_its_functions(self):
        code, lines = run(self.bad, None, [self.archive])
        self.assertEqual(code, 0, lines)

    def test_an_image_without_a_search_table_cannot_be_checked(self):
        with self.assertRaises(unwind_check.Unreadable):
            run(self.nohdr)

    def test_a_32_bit_image_is_read(self):
        code, lines = run(self.rv)
        self.assertEqual(code, 0, lines)
        self.assertIn('riscv32', lines[-1])

    def test_main_reports_an_unreadable_image_as_two(self):
        sys_argv = sys.argv
        try:
            sys.argv = ['unwind_check.py', self.nohdr]
            with contextlib.redirect_stdout(io.StringIO()) as out:
                self.assertEqual(unwind_check.main(), 2)
            self.assertIn('cannot check', out.getvalue())
        finally:
            sys.argv = sys_argv


class ExidxImages(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        t = cls.tmp.name
        target = 'thumbv8m.main-none-eabi'
        cls.good, _ = build(t, 'good', target, [('.c', THUMB_C)],
                            ldflags=['--no-merge-exidx-entries'])
        cls.bad, _ = build(t, 'bad', target, [('.c', THUMB_C), ('.s', THUMB_ASM)],
                           ldflags=['--no-merge-exidx-entries'])

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def test_functions_with_their_own_entries_pass(self):
        code, lines = run(self.good)
        self.assertEqual(code, 0, lines)
        self.assertIn('arm', lines[-1])

    def test_a_function_without_an_entry_and_a_cantunwind_one_fail(self):
        code, lines = run(self.bad)
        self.assertEqual(code, 1)
        text = '\n'.join(lines)
        self.assertIn('no_entry at', text)
        self.assertIn('no .ARM.exidx entry of its own', text)
        self.assertIn('cant at', text)
        self.assertIn('EXIDX_CANTUNWIND', text)


def hdr_image(entries, frame_addr=0x2000, hdr_addr=0x1000):
    """An Elf-like object with a hand-built .eh_frame_hdr and .eh_frame: one CIE (zR,
    pcrel|sdata4) and an FDE per (pc_begin, size); the table lists `entries`, each
    (initial_location, index of the FDE)."""
    frame = bytearray()
    cie = b'\x01zR\x00\x01\x78\x10\x01\x1b'
    frame += struct.pack('<II', 4 + len(cie), 0) + cie
    fdes = []
    for begin, size in entries[1]:
        at = frame_addr + len(frame)
        body = struct.pack('<Ii', len(frame) + 4, begin - (at + 8)) + struct.pack('<I', size)
        body += b'\x00'
        fdes.append(at)
        frame += struct.pack('<I', len(body)) + body
    hdr = bytearray(b'\x01\x1b\x03\x3b')
    hdr += struct.pack('<i', frame_addr - (hdr_addr + 4))
    hdr += struct.pack('<I', len(entries[0]))
    for loc, index in entries[0]:
        hdr += struct.pack('<ii', loc - hdr_addr, fdes[index] - hdr_addr)

    class Fake:
        is64 = True

        def section(self, name):
            return {'.eh_frame_hdr': {'addr': hdr_addr, 'data': bytes(hdr)},
                    '.eh_frame': {'addr': frame_addr, 'data': bytes(frame)}}[name] | {
                        'size': 1}

        def contents(self, sec):
            return sec['data']
    return Fake()


class SearchTable(unittest.TestCase):
    def test_a_sorted_table_is_read_with_each_fde_range(self):
        rows = unwind_check.dwarf_table(hdr_image(([(0x100, 0), (0x200, 1)],
                                                   [(0x100, 0x20), (0x200, 0x10)])))
        self.assertEqual(rows, [(0x100, (0x100, 0x120)), (0x200, (0x200, 0x210))])

    def test_an_unsorted_table_is_refused(self):
        with self.assertRaises(unwind_check.Unreadable):
            unwind_check.dwarf_table(hdr_image(([(0x200, 1), (0x100, 0)],
                                                [(0x100, 0x20), (0x200, 0x10)])))

    def test_an_entry_naming_the_wrong_fde_is_refused(self):
        with self.assertRaises(unwind_check.Unreadable):
            unwind_check.dwarf_table(hdr_image(([(0x100, 1)], [(0x100, 0x20), (0x200, 0x10)])))

    def test_a_function_past_its_entry_is_reported(self):
        image = hdr_image(([(0x100, 0)], [(0x100, 0x20)]))
        bad, _ = unwind_check.dwarf_uncovered(image, [(0x100, 0x130, 'long_fn'),
                                                      (0x110, 0x118, 'inside'),
                                                      (0x80, 0x90, 'before')])
        self.assertEqual([b[0] for b in bad], ['long_fn', 'before'])
        self.assertIn('ends at', bad[0][2])

    def test_a_function_in_a_gap_between_entries_has_none(self):
        image = hdr_image(([(0x100, 0)], [(0x100, 0x20)]))
        bad, _ = unwind_check.dwarf_uncovered(image, [(0x130, 0x140, 'gap')])
        self.assertEqual(bad, [('gap', 0x130, 'no unwind entry')])


if __name__ == '__main__':
    unittest.main()
