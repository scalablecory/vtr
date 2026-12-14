#!/usr/bin/env python3
"""Writes the seed corpus of unwind_cfi_fuzz (fuzz/corpus/): real compiler tables and
hand-written ones, in the target's input format (fuzz/cfi_fuzz.cpp).

For each architecture a small C file is compiled by clang-20 with unwind tables and
linked by ld.lld-20 with --eh-frame-hdr, the code at 0x1000, .eh_frame_hdr at 0x8000 and
.eh_frame at 0x10000: where the fuzz target places them, so the search table and the
pc-relative pointers agree and a walk finds real FDEs. The hand-written seeds hold the
forms compilers rarely emit (expression rules, remembered state, a signal frame).

Usage: seeds.py [OUT_DIR]   (default: corpus/ beside this file)
"""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

CLANG = '/usr/bin/clang-20'
LLD = '/usr/bin/ld.lld-20'
OBJCOPY = '/usr/bin/llvm-objcopy-20'

SOURCE = r'''
int leaf(int x) { return x * 3; }
__attribute__((noinline)) int middle(int *p, int n) {
  int s = 0;
  for (int i = 0; i < n; ++i) s += leaf(p[i]);
  return s;
}
__attribute__((noinline)) int outer(int n) {
  int a[16];
  for (int i = 0; i < 16; ++i) a[i] = i * n;
  return middle(a, n) + middle(a + 1, n - 1);
}
'''

SCRIPT = '''
SECTIONS {
  . = 0x1000; .text : { *(.text*) }
  . = 0x8000; .eh_frame_hdr : { *(.eh_frame_hdr) }
  . = 0x10000; .eh_frame : { *(.eh_frame) }
}
'''

ARCHES = [
    (0, 'x86_64', 'x86_64-unknown-elf', []),
    (1, 'aarch64', 'aarch64-unknown-elf', []),
    (2, 'riscv32', 'riscv32-unknown-elf', ['-march=rv32imac', '-mno-relax']),
]


def seed(arch, frame, hdr, stack):
    return struct.pack('<BHH', arch, len(frame), len(hdr)) + frame + hdr + stack


def compiled(tmp, arch, name, target, flags, opt):
    src = Path(tmp) / 'f.c'
    src.write_text(SOURCE)
    obj = Path(tmp) / ('%s%s.o' % (name, opt))
    subprocess.run([CLANG, '--target=' + target, opt, '-ffreestanding', '-funwind-tables',
                    '-fno-omit-frame-pointer' if opt == '-O0' else '-fomit-frame-pointer',
                    *flags, '-c', str(src), '-o', str(obj)], check=True)
    script = Path(tmp) / 'link.ld'
    script.write_text(SCRIPT)
    elf = Path(tmp) / ('%s%s.elf' % (name, opt))
    subprocess.run([LLD, '--eh-frame-hdr', '-e', '0', '-T', str(script), str(obj), '-o',
                    str(elf)], check=True)
    parts = []
    for section in ('.eh_frame', '.eh_frame_hdr'):
        out = Path(tmp) / ('%s%s%s.bin' % (name, opt, section))
        subprocess.run([OBJCOPY, '--dump-section', '%s=%s' % (section, out), str(elf)],
                       check=True)
        parts.append(out.read_bytes())
    word = 4 if arch == 2 else 8
    # A stack whose words point into the code and into itself.
    stack = b''.join(struct.pack('<Q' if word == 8 else '<I',
                                 (0x1000 + 0x10 * i) if i % 2 else (0x20000 + word * (i + 2)))
                     for i in range(32))
    return seed(arch, parts[0], parts[1], stack)


def uleb(v):
    out = bytearray()
    while True:
        b = v & 0x7f
        v >>= 7
        out.append(b | (0x80 if v else 0))
        if not v:
            return bytes(out)


def record(body):
    return struct.pack('<I', len(body)) + body


def hand_written():
    """x86-64: a CIE without augmentation (absolute pointers) and FDEs using expression
    rules, remember/restore and args_size; a signal-frame CIE; a terminator."""
    cie = record(struct.pack('<I', 0) + b'\x01\x00' + uleb(1) + b'\x78' + b'\x10' +
                 b'\x0c\x07\x08\x90\x01')
    cie2_at = len(cie)
    cie2 = record(struct.pack('<I', 0) + b'\x01zS\x00' + uleb(1) + b'\x78\x10' + uleb(0) +
                  b'\x0c\x07\x08\x90\x01')
    fdes = b''
    programs = [
        b'\x0f\x02\x77\x10' + b'\x10\x10\x03\x08\x08\x1c' + b'\x16\x03\x02\x23\x05',
        b'\x41\x0e\x10\x86\x02\x0a\x41\x0e\x08\xc6\x41\x0b\x2e\x10',
        b'\x41\x0f\x05\x77\x00\x2f\xfd\xff',  # an expression that loops
    ]
    at = len(cie) + len(cie2)
    for i, program in enumerate(programs):
        body = struct.pack('<IQQ', at + 4, 0x1000 + 0x100 * i, 0x100) + program
        fdes += record(body)
        at += 4 + len(body)
    signal = struct.pack('<I', at + 4 - cie2_at) + struct.pack('<QQ', 0x1400, 0x10) + uleb(0)
    fdes += record(signal)
    frame = cie + cie2 + fdes + struct.pack('<I', 0)
    stack = b''.join(struct.pack('<Q', 0x1000 + 0x80 * i) for i in range(16))
    return seed(0, frame, b'', stack)


def main():
    out_dir = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).parent / 'corpus'
    out_dir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        for arch, name, target, flags in ARCHES:
            for opt in ('-O0', '-O2'):
                (out_dir / ('%s%s' % (name, opt))).write_bytes(
                    compiled(tmp, arch, name, target, flags, opt))
    (out_dir / 'x86_64-hand-written').write_bytes(hand_written())
    print('seeds: %d files in %s' % (len(os.listdir(out_dir)), out_dir))
    return 0


if __name__ == '__main__':
    sys.exit(main())
