#!/usr/bin/env python3
"""Writes the seed corpus of unwind_ehabi_fuzz (fuzz/ehabi_corpus/): real compiler tables
and hand-written ones, in the target's input format (fuzz/ehabi_fuzz.cpp).

A small C++ file is compiled for Cortex-M (Thumb) by arm-none-eabi-g++ with exceptions,
at -O0 and -O2, and linked by GNU ld with the code at 0x1000, .ARM.exidx at 0x8000 and
.ARM.extab at 0x9000: where the fuzz target places them, so the PREL31 offsets agree and
a walk finds real entries. The hand-written seed holds the forms GCC rarely emits: pr1
and pr2 entries with descriptors, every class of unwinding instruction, and an
EXIDX_CANTUNWIND entry.

Usage: ehabi_seeds.py [OUT_DIR]   (default: ehabi_corpus/ beside this file)
"""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

BIN = '/opt/devkitpro/devkitARM/bin/'
GXX = BIN + 'arm-none-eabi-g++'
OBJCOPY = BIN + 'arm-none-eabi-objcopy'

SOURCE = r'''
struct guard { int* p; ~guard() { ++*p; } };
__attribute__((noinline)) int leaf(int x) { if (x > 3) throw x; return x * 3; }
__attribute__((noinline)) int middle(int* p, int n) {
  guard g{p};
  int s = 0;
  for (int i = 0; i < n; ++i) s += leaf(p[i]);
  return s;
}
__attribute__((noinline)) int outer(int n) {
  int a[16];
  for (int i = 0; i < 16; ++i) a[i] = i * n;
  try { return middle(a, n); } catch (int e) { return e; } catch (...) { return -1; }
}
extern "C" void _start() { outer(5); for (;;) {} }
'''

# The runtime the code calls, as stubs (only the tables matter); C, so the names are
# not checked against the compiler's own declarations.
STUBS = r'''
void __cxa_allocate_exception(void) {}
void __cxa_throw(void) {}
void __cxa_end_cleanup(void) {}
void __cxa_begin_catch(void) {}
void __cxa_end_catch(void) {}
void __gxx_personality_v0(void) {}
void __aeabi_unwind_cpp_pr0(void) {}
void __aeabi_unwind_cpp_pr1(void) {}
void _Unwind_Resume(void) {}
const int _ZTIi = 0;
'''

SCRIPT = '''
SECTIONS {
  . = 0x1000; .text : { *(.text*) *(.rodata*) }
  . = 0x8000; .ARM.exidx : { *(.ARM.exidx*) }
  . = 0x9000; .ARM.extab : { *(.ARM.extab*) }
  /DISCARD/ : { *(.data*) *(.bss*) }
}
'''

EXIDX_AT = 0x8000
EXTAB_AT = 0x9000
STACK_AT = 0x20000000


def seed(exidx, extab, stack):
    return struct.pack('<HH', len(exidx), len(extab)) + exidx + extab + stack


def stack_words():
    """A stack whose words point into the code (Thumb) and into itself."""
    return b''.join(struct.pack('<I', (0x1000 + 0x20 * i + 1) if i % 2 else
                                (STACK_AT + 4 * (i + 2))) for i in range(48))


def compiled(tmp, opt):
    src = Path(tmp) / 'f.cpp'
    src.write_text(SOURCE)
    stubs = Path(tmp) / 'stubs.c'
    stubs.write_text(STUBS)
    script = Path(tmp) / 'link.ld'
    script.write_text(SCRIPT)
    elf = Path(tmp) / ('f%s.elf' % opt)
    subprocess.run([GXX, '-mcpu=cortex-m33', '-mthumb', opt, '-ffreestanding', '-nostdlib',
                    '-fexceptions', '-T', str(script), str(src), '-x', 'c',
                    str(stubs), '-o', str(elf)], check=True)
    parts = []
    for section in ('.ARM.exidx', '.ARM.extab'):
        out = Path(tmp) / ('f%s%s.bin' % (opt, section))
        subprocess.run([OBJCOPY, '--dump-section', '%s=%s' % (section, out), str(elf)],
                       check=True)
        parts.append(out.read_bytes())
    return seed(parts[0], parts[1], stack_words())


def prel31(target, place):
    return (target - place) & 0x7fffffff


def hand_written():
    """Five functions: an inline pr0 entry using vsp and register pops; a pr1 entry of
    two more words (VFP pops, vsp += ULEB128) with an empty descriptor list; a pr2 entry
    with a cleanup descriptor; a generic entry; EXIDX_CANTUNWIND."""
    extab = []
    index = []

    def entry(fn, second):
        at = EXIDX_AT + 8 * len(index)
        index.append(struct.pack('<II', prel31(fn, at), second(at + 4)))

    def table(words):
        at = EXTAB_AT + 4 * len(extab)
        extab.extend(words)
        return lambda place: prel31(at, place)

    # pr0 inline: vsp += 8; pop {r4-r6, lr}; finish.
    entry(0x1000, lambda place: 0x80000000 | 0x01aab0)
    # pr1: count 2; vsp = r7, pop {r4, r11, r14}; vpop d8-d9; vpop d0-d1 (VPUSH);
    # vsp += 0x204 + (129 << 2); pop {r0, r3}; finish; an empty descriptor list.
    entry(0x1100, table([0x81020000 | 0x97 << 8 | 0x84, 0x81d1c901,
                         0xb28101b1, 0x09b0b0b0, 0]))
    # pr2: count 0; pop {r4-r7, lr}; a cleanup descriptor (length, offset, landing pad).
    entry(0x1200, table([0x8200abb0, 0x00000010, 0x00000004, 0x00001240, 0]))
    # generic: a routine at 0x6000, one more word of instructions whose ULEB128 runs off
    # their end (truncated), then the routine's data.
    gen_at = EXTAB_AT + 4 * len(extab)
    entry(0x1300, table([prel31(0x6001, gen_at), 0x01a80001, 0xb2ffffff, 0xffff0fb0,
                         0xff00ff00]))
    entry(0x1400, lambda place: 1)
    exidx = b''.join(index)
    extab_bytes = b''.join(struct.pack('<I', w) for w in extab)
    return seed(exidx, extab_bytes, stack_words())


def main():
    out_dir = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).parent / 'ehabi_corpus'
    out_dir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        for opt in ('-O0', '-O2'):
            (out_dir / ('cortex-m%s' % opt)).write_bytes(compiled(tmp, opt))
    (out_dir / 'hand-written').write_bytes(hand_written())
    print('seeds: %d files in %s' % (len(os.listdir(out_dir)), out_dir))
    return 0


if __name__ == '__main__':
    sys.exit(main())
