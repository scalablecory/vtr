"""The register restore the unwinder installs a landing pad with (vtr_unwind_restore in
hal/{x86_64,aarch64,riscv,cortex_m}/src/unwind_registers.cpp): after the instruction that switches
the stack pointer to the target, the only instruction is the jump to the pc. An interrupt
taken on the target stack between the switch and a later read of the register record
could overwrite the record, which lies on the stack being abandoned; no QEMU run delivers
an interrupt in that window, so the order is checked in the source. The x86-64 restore is
also checked by behaviour (hal/x86_64's x86_64_unwind_frames_test: nothing below the
target's rsp is written)."""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[2]

# Per architecture: the file, any instruction that writes the stack pointer, the jump
# through a register, and the record pointer the loads go through.
ARCHES = {
    'x86_64': ('hal/x86_64/src/unwind_registers.cpp', r'(,\s*%rsp$)|^(push|pop|ret|call)',
               r'^jmp\s+\*%r11$', '(%rdi)'),
    'aarch64': ('hal/aarch64/src/unwind_registers.cpp', r'^\w+\s+sp,', r'^br\s+x16$', '[x0'),
    'riscv': ('hal/riscv/src/unwind_registers.cpp', r'^\w+\s+(sp|x2),', r'^jr\s+x31$', '(a0)'),
    'cortex_m': ('hal/cortex_m/src/unwind_registers.cpp', r'^\w+\s+sp,|^(push|pop)\b',
                 r'^bx\s+r12$', '[r0'),
}


def restore_body(text):
    """The instructions of vtr_unwind_restore, from its label to the end of its unwind
    directives (.cfi_endproc, or the Arm EHABI's .fnend)."""
    lines = [line.strip() for line in text.splitlines()]
    start = lines.index('vtr_unwind_restore:') + 1
    body = []
    for line in lines[start:]:
        if line in ('.cfi_endproc', '.fnend'):
            break
        if line and not line.startswith('.'):
            body.append(line)
    return body


def check_order(body, switch, jump, record):
    """None when the order is right, else what is wrong."""
    switches = [i for i, ins in enumerate(body) if re.search(switch, ins)]
    if len(switches) != 1:
        return 'expected one stack pointer switch, found %d' % len(switches)
    if switches[0] != len(body) - 2 or not re.match(jump, body[-1]):
        return 'the switch is not followed by the jump alone: %r' % body[switches[0]:]
    if any(record in ins for ins in body[switches[0] + 1:]):
        return 'the record is read after the switch'
    return None


class RestoreOrder(unittest.TestCase):
    def test_every_restore_switches_the_stack_last_then_jumps(self):
        for arch, (path, switch, jump, record) in ARCHES.items():
            with self.subTest(arch=arch):
                body = restore_body((ROOT / path).read_text())
                self.assertIsNone(check_order(body, switch, jump, record))

    def test_a_read_after_the_switch_is_refused(self):
        body = ['movq 0(%rdi), %rax', 'movq 56(%rdi), %rsp', 'pushq 136(%rdi)', 'ret']
        self.assertIsNotNone(check_order(body, *ARCHES['x86_64'][1:]))
        body = ['ldp x30, x1, [x0, #240]', 'mov sp, x17', 'ldr x16, [x0, #320]', 'br x16']
        self.assertIsNotNone(check_order(body, *ARCHES['aarch64'][1:]))

    def test_a_stack_switched_early_is_refused(self):
        body = ['lw x2, 8(a0)', 'lw x31, 128(a0)', 'lw x10, 40(a0)', 'jr x31']
        self.assertIsNotNone(check_order(body, *ARCHES['riscv'][1:]))
        body = ['lw x31, 128(a0)', 'mv sp, x30', 'lw x10, 40(a0)', 'jr x31']
        self.assertIsNotNone(check_order(body, *ARCHES['riscv'][1:]))
        body = ['ldr r12, [r0, #60]', 'ldr lr, [r0, #52]', 'mov sp, lr', 'ldr r0, [r0]',
                'bx r12']
        self.assertIsNotNone(check_order(body, *ARCHES['cortex_m'][1:]))


if __name__ == '__main__':
    unittest.main()
