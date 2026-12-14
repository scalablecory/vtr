"""tools/footprint/propagating_saves.py: a function an exception leaves through saves every
callee-saved register it writes (GCC on Arm drops the saves of a noreturn nothrow
function). Mutations: tools/tests/propagating_saves_mutations.json."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'footprint'))
import propagating_saves as ps

# llvm-objdump-20 -d --no-show-raw-insn of a probe built by arm-none-eabi-g++ 16.1
# (-mcpu=cortex-m33 -mthumb -O2 -fexceptions): `bad` is [[noreturn]] noexcept, `good` the
# same body without noexcept.
LISTING = """
probe.o:\tfile format elf32-littlearm

Disassembly of section .text:

00000000 <bad>:
       0:      \tmov\tr4, r0
       2:      \tpush\t{r3, lr}
       4:      \tbl\t0x4 <bad+0x4>           @ imm = #-0x4
       c:      \tmov\tr0, r4
      12:      \tb\t0x12 <bad+0x12>         @ imm = #-0x4

00000014 <good>:
      14:      \tpush\t{r4, lr}
      16:      \tmov\tr4, r0
      18:      \tbl\t0x18 <good+0x4>         @ imm = #-0x4
      26:      \tb\t0x26 <good+0x12>        @ imm = #-0x4
"""


def body(*lines):
    return [tuple(line.split(None, 1)) if ' ' in line else (line, '') for line in lines]


class Saves(unittest.TestCase):
    def test_the_compiler_probe(self):
        self.assertEqual(ps.check(LISTING, ['bad', 'good']),
                         ['bad: writes r4 without saving it'])

    def test_a_missing_symbol_is_an_error(self):
        self.assertEqual(ps.check(LISTING, ['good', '__cxa_throw']),
                         ['__cxa_throw: not in the image'])

    def test_ranges_wide_pushes_and_stmdb(self):
        self.assertIsNone(ps.problem(body('push.w {r4-r8, lr}', 'mov r8, r0', 'ldr r6, [r0]')))
        self.assertIsNone(ps.problem(body('stmdb sp!, {r4, r5, lr}', 'adds r5, #1')))
        self.assertEqual(ps.problem(body('push {r4-r6, lr}', 'mov r7, r0')),
                         'writes r7 without saving it')
        # An stmdb that is not to the stack saves nothing.
        self.assertEqual(ps.problem(body('stmdb r0!, {r4, lr}', 'mov r4, r1')),
                         'writes r4 without saving it')

    def test_aliases_and_ldrd(self):
        self.assertEqual(ps.problem(body('push {lr}', 'mov fp, sp')),
                         'writes r11 without saving it')
        self.assertEqual(ps.problem(body('push {r4, lr}', 'ldrd r4, r5, [r0]')),
                         'writes r5 without saving it')

    def test_reads_stores_and_branches_write_nothing(self):
        self.assertIsNone(ps.problem(body('push {r3, lr}', 'str r4, [sp]', 'cmp r4, r5',
                                          'bl 0x10 <f>', 'beq.w 0x20 <g>', 'bx r4',
                                          'pop {r4, pc}', 'mov r0, r4', 'bfi r0, r5, #1, #2')))
        self.assertEqual(ps.problem(body('push {lr}', 'bic r4, r4, #1')),
                         'writes r4 without saving it')

    def test_low_registers_need_no_save(self):
        self.assertIsNone(ps.problem(body('movs r0, #1', 'adds r3, r2, r1', 'mov r12, r0')))


if __name__ == '__main__':
    unittest.main()
