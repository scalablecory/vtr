#!/usr/bin/env python3
"""Post-link check: every function in a no-OS image has an unwind entry (decision 0096
item 1, phase 13j's E2).

  unwind_check.py BINARY [--exempt FILE]

DWARF targets (x86-64, AArch64, RV32): the image's .eh_frame_hdr search table is read as
the in-tree unwinder reads it (libraries/core/unwind, table.hpp): for each function, the
last table entry at or below its start names an FDE, and that FDE's range must cover the
whole function. The table must be sorted, and each entry's FDE must start where the entry
says. Arm (Cortex-M, EHABI): each function must have its own .ARM.exidx entry, starting at
its first instruction and not marked EXIDX_CANTUNWIND.

A function is an STT_FUNC symbol of non-zero size in an executable section. Functions
that must not be unwound through (interrupt and entry stubs) are listed per architecture
in unwind_exempt.json beside this file, each with its reason; a listed pattern that
matches a function with an entry is not an error (not every image has every stub).

Exits 0 when every function is covered, 1 on a violation, 2 when the image cannot be read
(no table, an encoding the unwinder does not accept). Tests: tools/tests/test_unwind_check.py;
mutations: tools/tests/unwind_check_mutations.json.
"""
import argparse
import bisect
import json
import os
import re
import struct
import sys

EM_ARM, EM_X86_64, EM_AARCH64, EM_RISCV = 40, 62, 183, 243
ARCH = {EM_ARM: 'arm', EM_X86_64: 'x86_64', EM_AARCH64: 'aarch64'}
SHF_EXECINSTR = 0x4
STT_NOTYPE, STT_FUNC = 0, 2
EXIDX_CANTUNWIND = 1


class Unreadable(Exception):
    """The image lacks what the check reads, or holds an encoding it does not accept."""


class Elf:
    """The parts of a little-endian ELF file the check reads: sections and symbols."""

    def __init__(self, data):
        if data[:4] != b'\x7fELF':
            raise Unreadable('not an ELF file')
        self.data = data
        self.is64 = data[4] == 2
        if data[5] != 1:
            raise Unreadable('not little-endian')
        if self.is64:
            (self.machine,) = struct.unpack_from('<H', data, 18)
            shoff, = struct.unpack_from('<Q', data, 0x28)
            shentsize, shnum, shstrndx = struct.unpack_from('<HHH', data, 0x3a)
        else:
            (self.machine,) = struct.unpack_from('<H', data, 18)
            shoff, = struct.unpack_from('<I', data, 0x20)
            shentsize, shnum, shstrndx = struct.unpack_from('<HHH', data, 0x2e)
        self.sections = []
        for i in range(shnum):
            off = shoff + i * shentsize
            if self.is64:
                name, typ, flags, addr, offset, size, link, _, _, entsize = struct.unpack_from(
                    '<IIQQQQIIQQ', data, off)
            else:
                name, typ, flags, addr, offset, size, link, _, _, entsize = struct.unpack_from(
                    '<IIIIIIIIII', data, off)
            self.sections.append({'name': name, 'type': typ, 'flags': flags, 'addr': addr,
                                  'offset': offset, 'size': size, 'link': link,
                                  'entsize': entsize})
        strtab = self.sections[shstrndx]
        for s in self.sections:
            s['name'] = self._str(strtab, s['name'])
        if self.machine == EM_RISCV:
            self.arch = 'riscv64' if self.is64 else 'riscv32'
        else:
            self.arch = ARCH.get(self.machine, 'machine-%d' % self.machine)

    def _str(self, sec, off):
        start = sec['offset'] + off
        end = self.data.index(b'\0', start)
        return self.data[start:end].decode('utf-8', 'replace')

    def section(self, name):
        for s in self.sections:
            if s['name'] == name and s['type'] != 8:  # SHT_NOBITS holds no bytes
                return s
        return None

    def contents(self, sec):
        return self.data[sec['offset']:sec['offset'] + sec['size']]

    def _functions(self, labels=False):
        """(value, size, name) of each defined STT_FUNC symbol in an executable section;
        with `labels`, also each untyped one (an assembly entry point written without
        `.type`), but for local labels (`.L`) and Arm, AArch64 and RISC-V mapping
        symbols (`$x`, `$t`, `$d`)."""
        symtab = next((s for s in self.sections if s['type'] == 2), None)  # SHT_SYMTAB
        if symtab is None:
            raise Unreadable('no symbol table')
        strtab = self.sections[symtab['link']]
        size = 24 if self.is64 else 16
        body = self.contents(symtab)
        for off in range(0, len(body) - size + 1, size):
            if self.is64:
                name, info, _, shndx, value, sz = struct.unpack_from('<IBBHQQ', body, off)
            else:
                name, value, sz, info, _, shndx = struct.unpack_from('<IIIBBH', body, off)
            kind = info & 0xf
            if kind not in ((STT_FUNC, STT_NOTYPE) if labels else (STT_FUNC,)):
                continue
            if shndx == 0 or shndx >= 0xff00:
                continue
            if not self.sections[shndx]['flags'] & SHF_EXECINSTR:
                continue
            text = self._str(strtab, name)
            if kind == STT_NOTYPE and (not text or text.startswith(('.L', '$'))):
                continue
            sec = self.sections[shndx]
            if kind == STT_NOTYPE and value >= sec['addr'] + sec['size']:
                continue  # a linker script's marker past the code (__rodata_start)
            yield value, (sz if kind == STT_FUNC else 0), text

    def functions(self):
        """(start, end, name) of each function and code label, one per address (aliases
        folded, a function preferred to a label), Thumb bit cleared. A label's extent is
        unknown: it is checked at its first byte, and one inside a function is that
        function's."""
        sized, labels = {}, {}
        for value, sz, name in self._functions(labels=True):
            if self.machine == EM_ARM:
                value &= ~1
            if sz:
                sized.setdefault(value, (value, value + sz, name))
            else:
                labels.setdefault(value, (value, value + 1, name))
        spans = sorted(sized.values())
        starts = [s[0] for s in spans]
        for value, entry in labels.items():
            i = bisect.bisect_right(starts, value) - 1
            if i < 0 or value >= spans[i][1]:
                sized.setdefault(value, entry)
        return sorted(sized.values())

    def defined_names(self):
        return {name for _, _, name in self._functions(labels=True)}


class Cursor:
    """Reads a section's bytes at addresses, decoding DW_EH_PE pointers (the subset the
    unwinder accepts: absptr, udata2/4/8, sdata2/4/8, uleb128, sleb128; pcrel and
    datarel)."""

    def __init__(self, data, addr, is64):
        self.data, self.addr, self.is64 = data, addr, is64

    def u(self, at, fmt):
        off = at - self.addr
        if off < 0 or off + struct.calcsize(fmt) > len(self.data):
            raise Unreadable('read outside the section at 0x%x' % at)
        return struct.unpack_from('<' + fmt, self.data, off)[0]

    def uleb(self, at):
        result = shift = 0
        while True:
            b = self.u(at, 'B')
            at += 1
            result |= (b & 0x7f) << shift
            shift += 7
            if not b & 0x80:
                return result, at

    def sleb(self, at):
        value, end = self.uleb(at)
        bits = 7 * (end - at)
        if value & (1 << (bits - 1)):
            value -= 1 << bits
        return value, end

    def pointer(self, at, enc, datarel=None):
        if enc == 0xff:
            raise Unreadable('omitted pointer where one is required')
        fmt = enc & 0x0f
        if fmt == 0x00:
            value, end = self.u(at, 'Q' if self.is64 else 'I'), at + (8 if self.is64 else 4)
        elif fmt == 0x01:
            value, end = self.uleb(at)
        elif fmt in (0x02, 0x03, 0x04, 0x0a, 0x0b, 0x0c, 0x09):
            if fmt == 0x09:
                value, end = self.sleb(at)
            else:
                f = {0x02: 'H', 0x03: 'I', 0x04: 'Q', 0x0a: 'h', 0x0b: 'i', 0x0c: 'q'}[fmt]
                value, end = self.u(at, f), at + struct.calcsize(f)
        else:
            raise Unreadable('pointer format 0x%x' % fmt)
        app = enc & 0x70
        if app == 0x10:
            value += at
        elif app == 0x30:
            if datarel is None:
                raise Unreadable('datarel pointer outside .eh_frame_hdr')
            value += datarel
        elif app != 0:
            raise Unreadable('pointer application 0x%x' % app)
        if enc & 0x80:
            raise Unreadable('indirect pointer in a table')
        mask = (1 << 64) - 1 if self.is64 else (1 << 32) - 1
        return value & mask, end


def fde_range(cur, fde_addr):
    """(pc_begin, pc_end) of the FDE at fde_addr, through its CIE's 'R' encoding."""
    length = cur.u(fde_addr, 'I')
    at = fde_addr + 4
    if length == 0xffffffff:
        at += 8
    if length == 0:
        raise Unreadable('FDE pointer to a terminator at 0x%x' % fde_addr)
    cie_ptr = cur.u(at, 'I')
    if cie_ptr == 0:
        raise Unreadable('table entry names a CIE at 0x%x' % fde_addr)
    cie = at - cie_ptr
    enc = cie_fde_encoding(cur, cie)
    begin, after = cur.pointer(at + 4, enc)
    span, _ = cur.pointer(after, enc & 0x0f)
    return begin, begin + span


def cie_fde_encoding(cur, cie):
    length = cur.u(cie, 'I')
    at = cie + 4 + (8 if length == 0xffffffff else 0)
    if cur.u(at, 'I') != 0:
        raise Unreadable('FDE names a CIE pointer that is not a CIE at 0x%x' % cie)
    at += 4
    version = cur.u(at, 'B')
    at += 1
    aug = b''
    while True:
        c = cur.u(at, 'B')
        at += 1
        if c == 0:
            break
        aug += bytes([c])
    if version == 4:
        at += 2
    _, at = cur.uleb(at)  # code alignment
    _, at = cur.sleb(at)  # data alignment
    if version == 1:
        at += 1
    else:
        _, at = cur.uleb(at)
    if not aug.startswith(b'z'):
        return 0x00
    _, at = cur.uleb(at)
    for c in aug[1:]:
        ch = chr(c)
        if ch == 'R':
            return cur.u(at, 'B')
        if ch == 'L':
            at += 1
        elif ch == 'P':
            penc = cur.u(at, 'B')
            _, at = cur.pointer(at + 1, penc & 0x7f)
        elif ch not in 'SBG':
            raise Unreadable('CIE augmentation %r' % aug)
    return 0x00


def dwarf_table(elf):
    """The sorted search table of .eh_frame_hdr: [(initial_location, (pc_begin, pc_end))]."""
    hdr = elf.section('.eh_frame_hdr')
    frame = elf.section('.eh_frame')
    if hdr is None or frame is None or hdr['size'] == 0:
        raise Unreadable('no .eh_frame_hdr (link with --eh-frame-hdr and keep it)')
    h = Cursor(elf.contents(hdr), hdr['addr'], elf.is64)
    f = Cursor(elf.contents(frame), frame['addr'], elf.is64)
    if h.u(hdr['addr'], 'B') != 1:
        raise Unreadable('.eh_frame_hdr version %d' % h.u(hdr['addr'], 'B'))
    ptr_enc, count_enc, table_enc = (h.u(hdr['addr'] + i, 'B') for i in (1, 2, 3))
    frame_ptr, at = h.pointer(hdr['addr'] + 4, ptr_enc, hdr['addr'])
    if frame_ptr != frame['addr']:
        raise Unreadable('.eh_frame_hdr points at 0x%x, .eh_frame is at 0x%x' %
                         (frame_ptr, frame['addr']))
    if count_enc == 0xff or table_enc == 0xff:
        raise Unreadable('.eh_frame_hdr has no search table')
    if table_enc & 0x0f not in (0x03, 0x0b, 0x04, 0x0c) or table_enc & 0x70 != 0x30:
        raise Unreadable('search table encoding 0x%x' % table_enc)
    count, at = h.pointer(at, count_enc, hdr['addr'])
    rows = []
    for _ in range(count):
        loc, at = h.pointer(at, table_enc, hdr['addr'])
        fde, at = h.pointer(at, table_enc, hdr['addr'])
        begin, end = fde_range(f, fde)
        if begin != loc:
            raise Unreadable('table entry 0x%x names an FDE starting at 0x%x' % (loc, begin))
        rows.append((loc, (begin, end)))
    for a, b in zip(rows, rows[1:]):
        if b[0] < a[0]:
            raise Unreadable('search table not sorted at 0x%x' % b[0])
    return rows


def dwarf_uncovered(elf, functions):
    rows = dwarf_table(elf)
    starts = [r[0] for r in rows]
    bad = []
    for start, end, name in functions:
        i = bisect.bisect_right(starts, start) - 1
        if i < 0:
            bad.append((name, start, 'no unwind entry'))
            continue
        begin, fend = rows[i][1]
        if not begin <= start < fend:
            bad.append((name, start, 'no unwind entry'))
        elif end > fend:
            bad.append((name, start, 'its entry ends at 0x%x, before the function' % fend))
    return bad, len(rows)


def exidx_uncovered(elf, functions):
    sec = elf.section('.ARM.exidx')
    if sec is None:
        raise Unreadable('no .ARM.exidx (keep it in the linker script)')
    body = elf.contents(sec)
    entries = {}
    for off in range(0, len(body) - 7, 8):
        word0, word1 = struct.unpack_from('<II', body, off)
        rel = word0 & 0x7fffffff
        if rel & 0x40000000:
            rel -= 0x80000000
        entries[(sec['addr'] + off + rel) & 0xffffffff] = word1
    bad = []
    for start, _, name in functions:
        if start not in entries:
            bad.append((name, start, 'no .ARM.exidx entry of its own'))
        elif entries[start] == EXIDX_CANTUNWIND:
            bad.append((name, start, 'marked EXIDX_CANTUNWIND'))
    return bad, len(entries)


def load_exempt(path, arch):
    with open(path) as f:
        table = json.load(f)
    return [(re.compile(e['symbol']), e['why']) for e in table.get(arch, [])]


def runtime_functions(archive):
    """The functions an archive defines (the toolchain's libgcc: 64-bit division, soft
    floating point). They are leaf routines that call nothing an exception passes
    through, and the toolchain builds them without unwind entries."""
    with open(archive, 'rb') as f:
        data = f.read()
    if not data.startswith(b'!<arch>\n'):
        raise Unreadable('%s is not an archive' % archive)
    names = set()
    at = 8
    while at + 60 <= len(data):
        header = data[at:at + 60]
        size = int(header[48:58].decode().strip())
        name = header[:16].decode('latin-1').strip()
        body = data[at + 60:at + 60 + size]
        if name.startswith('#1/'):  # BSD long name: the name precedes the body
            n = int(name[3:])
            body = body[n:]
        if body[:4] == b'\x7fELF':
            names |= Elf(body).defined_names()
        at += 60 + size + (size & 1)
    return names


def check(binary, exempt_path, runtimes=()):
    with open(binary, 'rb') as f:
        elf = Elf(f.read())
    functions = elf.functions()
    if elf.machine == EM_ARM:
        bad, entries = exidx_uncovered(elf, functions)
    else:
        bad, entries = dwarf_uncovered(elf, functions)
    exempt = load_exempt(exempt_path, elf.arch) if exempt_path else []
    runtime = set()
    for archive in runtimes:
        runtime |= runtime_functions(archive)
    bad = [b for b in bad if b[0] not in runtime and
           not any(rx.fullmatch(b[0]) for rx, _ in exempt)]
    for name, start, why in bad[:20]:
        print('unwind: %s at 0x%x: %s' % (name, start, why))
    if len(bad) > 20:
        print('unwind: ... and %d more' % (len(bad) - 20))
    print('unwind: %s (%s): %d functions, %d entries: %s' % (
        binary, elf.arch, len(functions), entries,
        'ok' if not bad else '%d without an entry' % len(bad)))
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('binary')
    ap.add_argument('--exempt', default=os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                                     'unwind_exempt.json'),
                    help='per-architecture stubs with no entry (default: beside this file)')
    ap.add_argument('--runtime', action='append', default=[], metavar='ARCHIVE',
                    help="the toolchain's helper archive (libgcc.a): its functions are "
                         'leaf routines built without entries')
    args = ap.parse_args()
    try:
        return check(args.binary, args.exempt, args.runtime)
    except (Unreadable, struct.error, ValueError) as e:
        print('unwind: %s: cannot check: %s' % (args.binary, e))
        return 2


if __name__ == '__main__':
    sys.exit(main())
