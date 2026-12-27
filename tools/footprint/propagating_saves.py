#!/usr/bin/env python3
"""Post-link check of a 32-bit Arm image: each function an exception propagates through
saves every callee-saved register it writes.

    propagating_saves.py BINARY [SYMBOL ...]

GCC's Arm backend saves no callee-saved register in a function that is `[[noreturn]]`
and nothrow (declared `noexcept`, or in a translation unit built without -fexceptions):
it assumes the function's caller is never resumed. An exception leaves through exactly
such functions (`__cxa_throw`, `_Unwind_Resume`, ...), and the EHABI unwinder restores the
caller's registers from what each frame saved, so a frame that saved nothing hands the
landing pad whatever the callee left in r4 to r11 (.claude/rules/toolchain.md,
Cortex-M). `check.py lint`'s `noreturn-nothrow` refuses the declaration; this reads the
code the compiler emitted, whatever the cause.

The functions checked are the SYMBOLs given, by default the runtime's propagating entry
points (DEFAULT below). Each register of r4 to r11 that an instruction of the function
writes (its first operand, both of `ldrd`'s) must be in one of its pushes (`push`,
`stmdb sp!`). A symbol the image does not define is an error: the list names what the
runtime must link. Exits 0 when every function saves, 1 on a violation, 2 when the image
cannot be disassembled.
Tests: tools/tests/test_propagating_saves.py; mutations:
tools/tests/propagating_saves_mutations.json.
"""
import re
import subprocess
import sys

OBJDUMP = 'llvm-objdump-20'
DEFAULT = ('__cxa_throw', '__cxa_rethrow', '__cxa_end_cleanup', '_Unwind_Resume',
           '_Unwind_RaiseException',
           '_ZSt17rethrow_exceptionNSt15__exception_ptr13exception_ptrE')
_FUNCTION = re.compile(r'^[0-9a-f]+ <(?P<name>[^>]+)>:$')
_INSTRUCTION = re.compile(r'^\s*[0-9a-f]+:\s+(?P<op>[a-z][\w.]*)\s*(?P<args>.*)$')
_SAVE = re.compile(r'^(push|stmdb|stmfd)(\.w)?$')
# Instructions whose first operand is not a register they write.
_NO_DESTINATION = re.compile(
    r'^((str(?!ex)|stm|push|pop|ldm|cmp|cmn|tst|teq|cbn?z|it|nop|dmb|dsb|isb|svc|bkpt|udf|msr|'
    r'cps|wf|sev|pld|vstr|vpush|vpop|vldr)'
    r'|b(l|lx|x)?(eq|ne|cs|cc|hs|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le|al)?(\.[wn])?$)')
# The callee-saved core registers (AAPCS 5.1.1), as objdump names them.
CALLEE_SAVED = ('r4', 'r5', 'r6', 'r7', 'r8', 'r9', 'r10', 'r11')
_ALIASES = {'sb': 'r9', 'sl': 'r10', 'fp': 'r11'}


def _registers(text):
    """The core registers a list or operand text names, ranges (r4-r7) expanded."""
    out = set()
    for first, last in re.findall(r'\b(r\d+|sb|sl|fp)\b(?:\s*-\s*(r\d+))?', text):
        first = _ALIASES.get(first, first)
        if last:
            out.update('r%d' % n for n in range(int(first[1:]), int(last[1:]) + 1))
        else:
            out.add(first)
    return out


def functions(listing):
    """{name: [(op, args)]} of an objdump disassembly."""
    out, cur = {}, None
    for line in listing.splitlines():
        m = _FUNCTION.match(line.strip())
        if m:
            cur = out.setdefault(m.group('name'), [])
            continue
        m = _INSTRUCTION.match(line)
        if m and cur is not None:
            cur.append((m.group('op'), m.group('args')))
    return out


def problem(body):
    """None when every callee-saved register the function writes is one it saves (pushes);
    else the registers it writes without saving."""
    saved, written = set(), set()
    for op, args in body:
        if _SAVE.match(op) and (op.startswith('push') or 'sp!' in args):
            saved |= _registers(args.split('{', 1)[-1].split('}', 1)[0])
        elif not _NO_DESTINATION.match(op):
            first = args.split(',', 1)[0]
            written |= _registers(first) & set(CALLEE_SAVED)
            if op.startswith('ldrd'):  # ldrd writes its first two operands
                written |= _registers(args.split(',')[1]) & set(CALLEE_SAVED)
    lost = sorted(written - saved, key=lambda r: int(r[1:]))
    if lost:
        return 'writes %s without saving it' % ', '.join(lost)
    return None


def check(listing, names):
    found = functions(listing)
    failures = []
    for name in names:
        if name not in found:
            failures.append('%s: not in the image' % name)
        else:
            why = problem(found[name])
            if why:
                failures.append('%s: %s' % (name, why))
    return failures


def main(argv):
    if not argv:
        print(__doc__)
        return 2
    binary, names = argv[0], tuple(argv[1:]) or DEFAULT
    run = subprocess.run([OBJDUMP, '-d', '--no-show-raw-insn',
                          '--disassemble-symbols=' + ','.join(names), binary],
                         capture_output=True, text=True)
    if run.returncode != 0:
        print('propagating-saves: %s: %s' % (binary, run.stderr.strip()))
        return 2
    failures = check(run.stdout, names)
    for f in failures:
        print('propagating-saves: %s' % f)
    if failures:
        print('propagating-saves: a function an exception leaves through must not be both '
              'noreturn and nothrow, and its file builds with -fexceptions')
        return 1
    print('propagating-saves: %s: %d functions save every callee-saved register they write' % (
        binary, len(names)))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
