#!/usr/bin/env python3
"""Writes the seed corpus of cxxabi_lsda_fuzz (fuzz/corpus/): compiler-emitted exception
tables and hand-written ones, in the target's input format (fuzz/lsda_fuzz.cpp).

For each architecture a small C++ file (typed catch clauses, catch (...), a cleanup, a
noexcept function, a dynamic exception specification) is compiled by clang-20, with and
without -fPIC (absolute, or pc-relative and indirect type entries), and linked by
ld.lld-20 with .gcc_except_table at 0x50000, where the fuzz target places it. The pcs of
each seed are the first call sites' starts and last bytes, and one between them. The
hand-written seeds hold the forms the compilers here rarely emit: an LPStart, udata4
call sites, a chain that loops, a specification list.

Usage: seeds.py [OUT_DIR]   (default: corpus/ beside this file)
"""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

CLANG = '/usr/bin/clang++-20'
LLD = '/usr/bin/ld.lld-20'
OBJCOPY = '/usr/bin/llvm-objcopy-20'

SOURCE = r'''
struct base { virtual ~base(); int code; };
struct derived : base {};
struct guard { ~guard(); };
void call(int);
int typed(int n) {
  try { call(n); }
  catch (const derived&) { return 1; }
  catch (const base&) { return 2; }
  catch (...) { return 3; }
  return 0;
}
int cleanup(int n) {
  guard g;
  try { call(n); } catch (int) { return 4; }
  call(n + 1);
  return 0;
}
void quiet(int n) noexcept { call(n); }
void specified(int n) throw(base) { guard g; call(n); }
'''

SCRIPT = '''
SECTIONS {
  . = 0x1000; .text : { *(.text*) }
  . = 0x50000; .gcc_except_table : { *(.gcc_except_table*) }
  . = 0x60000; .data : { *(.data*) *(.rodata*) *(.got*) *(.data.rel.ro*) }
}
'''

ARCHES = [
    (0, 'x86_64', 'x86_64-unknown-elf', []),
    (0, 'aarch64', 'aarch64-unknown-elf', []),
    (1, 'riscv32', 'riscv32-unknown-elf', ['-march=rv32imac', '-mno-relax']),
]


def uleb(v):
    out = bytearray()
    while True:
        b = v & 0x7f
        v >>= 7
        out.append(b | (0x80 if v else 0))
        if not v:
            return bytes(out)


def sleb(v):
    out = bytearray()
    while True:
        b = v & 0x7f
        v >>= 7
        done = (v == 0 and not b & 0x40) or (v == -1 and b & 0x40)
        out.append(b | (0 if done else 0x80))
        if done:
            return bytes(out)


def read_uleb(data, at):
    value = shift = 0
    while True:
        b = data[at]
        at += 1
        value |= (b & 0x7f) << shift
        shift += 7
        if not b & 0x80:
            return value, at


def call_site_pcs(table):
    """Up to eight pc offsets from the first LSDA's call sites (ULEB128 or udata4)."""
    at = 0
    if table[at] != 0xff:
        return [0] * 8
    at += 1
    encoding = table[at]
    at += 1
    if encoding != 0xff:
        _, at = read_uleb(table, at)
    site_encoding = table[at]
    at += 1
    length, at = read_uleb(table, at)
    end = at + length
    pcs = []
    while at < end and len(pcs) < 8:
        fields = []
        for _ in range(3):
            if site_encoding == 0x01:
                fields.append(read_uleb(table, at)[0])
                at = read_uleb(table, at)[1]
            else:
                fields.append(struct.unpack_from('<I', table, at)[0])
                at += 4
        _, at = read_uleb(table, at)
        start, span = fields[0], fields[1]
        pcs += [start, start + max(span, 1) - 1]
    if pcs:
        pcs.append(pcs[-1] + 1)  # just past a site
    return (pcs + [0] * 8)[:8]


def seed(flags, lsda_offset, pcs, table):
    return struct.pack('<BH', flags, lsda_offset) + struct.pack('<8H', *pcs) + table


def compiled(tmp, flags, name, target, extra, pic):
    src = Path(tmp) / 'f.cpp'
    src.write_text(SOURCE)
    tag = '%s%s' % (name, '-pic' if pic else '')
    obj = Path(tmp) / (tag + '.o')
    subprocess.run([CLANG, '--target=' + target, '-O1', '-std=c++14', '-ffreestanding',
                    '-fexceptions', '-frtti', '-Wno-deprecated-dynamic-exception-spec',
                    '-fPIC' if pic else '-fno-pic', *extra, '-c', str(src), '-o', str(obj)],
                   check=True)
    script = Path(tmp) / 'link.ld'
    script.write_text(SCRIPT)
    elf = Path(tmp) / (tag + '.elf')
    subprocess.run([LLD, '-e', '0', '-T', str(script), '--unresolved-symbols=ignore-all',
                    str(obj), '-o', str(elf)], check=True)
    out = Path(tmp) / (tag + '.bin')
    subprocess.run([OBJCOPY, '--dump-section', '.gcc_except_table=%s' % out, str(elf)],
                   check=True)
    table = out.read_bytes()
    return tag, seed(flags | 2, 0, call_site_pcs(table), table)


def hand_written():
    """Each a 64-bit table: (name, flags, pcs, bytes)."""
    seeds = []
    # LPStart (udata4), udata4 call sites, absolute udata4 types; a chain of a typed
    # clause, a specification and a cleanup; a specification list of two types.
    sites = b''
    sites += struct.pack('<III', 0x10, 0x10, 0x100) + uleb(1)
    sites += struct.pack('<III', 0x20, 0x08, 0) + uleb(0)
    sites += struct.pack('<III', 0x30, 0x10, 0x140) + uleb(0)
    actions = sleb(2) + sleb(1) + sleb(-1) + sleb(1) + sleb(0) + sleb(0)
    tail = b'\x03' + uleb(len(sites)) + sites + actions
    types = struct.pack('<II', 0x60018, 0x60008)  # index 2, then index 1
    specs = uleb(1) + uleb(2) + uleb(0)
    table = (b'\x03' + struct.pack('<I', 0x2000) + b'\x03' + uleb(len(tail) + len(types)) +
             tail + types + specs)
    seeds.append(('hand-written-lpstart-udata4', 2, [0x10, 0x1f, 0x20, 0x30, 0x3f, 0x40, 0, 0x27],
                  table))
    # A chain whose record points back at itself; no type table.
    sites = uleb(0) + uleb(4) + uleb(8) + uleb(1)
    table = b'\xff\xff\x01' + uleb(len(sites)) + sites + sleb(0) + sleb(-1)
    seeds.append(('hand-written-loop', 2, [0, 1, 3, 4, 0, 0, 0, 0], table))
    # A chain whose displacement is INT64_MAX: adding it to the offset overflows a signed
    # 64-bit sum. No type table.
    table = b'\xff\xff\x01' + uleb(len(sites)) + sites + sleb(0) + sleb((1 << 63) - 1)
    seeds.append(('hand-written-overflow', 2, [0, 1, 3, 4, 0, 0, 0, 0], table))
    # pc-relative, indirect sdata4 types: entries that load through the table itself.
    sites = uleb(0) + uleb(0x10) + uleb(0x20) + uleb(1)
    actions = sleb(1) + sleb(0)
    tail = b'\x01' + uleb(len(sites)) + sites + actions
    types = struct.pack('<i', -4)
    table = b'\xff\x9b' + uleb(len(tail) + len(types)) + tail + types
    seeds.append(('hand-written-indirect', 2, [0, 8, 0xf, 0x10, 0, 0, 0, 0], table))
    return seeds


def main():
    out_dir = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).parent / 'corpus'
    out_dir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        for flags, name, target, extra in ARCHES:
            for pic in (False, True):
                tag, data = compiled(tmp, flags, name, target, extra, pic)
                (out_dir / tag).write_bytes(data)
    for name, flags, pcs, table in hand_written():
        (out_dir / name).write_bytes(seed(flags, 0, pcs, table))
        # The same table seen by a foreign exception.
        (out_dir / (name + '-foreign')).write_bytes(seed(flags & ~2, 0, pcs, table))
    print('seeds: %d files in %s' % (len(os.listdir(out_dir)), out_dir))
    return 0


if __name__ == '__main__':
    sys.exit(main())
