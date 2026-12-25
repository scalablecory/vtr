#!/usr/bin/env python3
"""Convert a static-PIE x86-64 or AArch64 ELF into a PE32+ EFI application (decision 0006).

Each PT_LOAD segment becomes one PE section at the same RVA (the linker script places the
first segment at 0x1000 so RVA 0 is free for the PE headers). R_X86_64_RELATIVE and
R_AARCH64_RELATIVE relocations become IMAGE_REL_BASED_DIR64 base relocations; any other
dynamic relocation is an error. An image that refers to `__trace_names` gets its
embedded name table (trace_names.py) as one more read-only section at `__image_end`,
its functions classed by the application's sources when `--app-sources` names them
(`--source-root`, the tree they lie in: trace_names.is_source). With `--lines` the table of
source lines follows it there (trace_names.lines).

usage: elf2efi.py input.elf output.efi [--app-sources SOURCE...] [--source-root DIR] [--lines]
"""
import argparse
import importlib.util
import os
import struct
import sys

_SPEC = importlib.util.spec_from_file_location(
    'trace_names', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'trace_names.py'))
trace_names = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(trace_names)

IMAGE_BASE = 0x10000000
SECTION_ALIGN = 0x1000
FILE_ALIGN = 0x200

PT_LOAD = 1
SHT_RELA = 4
R_X86_64_RELATIVE = 8
R_AARCH64_RELATIVE = 1027
# ELF machine -> (PE machine, the RELATIVE relocation type)
MACHINES = {62: (0x8664, R_X86_64_RELATIVE), 183: (0xAA64, R_AARCH64_RELATIVE)}


def align(v, a):
    return (v + a - 1) & ~(a - 1)


def main(src, dst, subsystem=10, app_sources=(), source_root=None, lines=False):
    with open(src, 'rb') as f:
        elf = f.read()
    if elf[:4] != b'\x7fELF' or elf[4] != 2 or elf[5] != 1:
        sys.exit('elf2efi: not a little-endian ELF64 file')
    (e_type, e_machine, _, e_entry, e_phoff, e_shoff, _, _, e_phentsize, e_phnum,
     e_shentsize, e_shnum, e_shstrndx) = struct.unpack_from('<HHIQQQIHHHHHH', elf, 16)
    if e_machine not in MACHINES:
        sys.exit('elf2efi: not x86-64 or AArch64')
    pe_machine, relative = MACHINES[e_machine]
    if e_type != 3:
        sys.exit('elf2efi: expected a position-independent (ET_DYN) executable')

    segs = []
    for i in range(e_phnum):
        p_type, p_flags, p_offset, p_vaddr, _, p_filesz, p_memsz, _ = struct.unpack_from(
            '<IIQQQQQQ', elf, e_phoff + i * e_phentsize)
        if p_type == PT_LOAD and p_memsz:
            segs.append((p_vaddr, p_flags, elf[p_offset:p_offset + p_filesz], p_memsz))
    segs.sort()
    if not segs or segs[0][0] < SECTION_ALIGN:
        sys.exit('elf2efi: first PT_LOAD must start at or above 0x1000 (check the linker script)')

    # Flat image of all segments, indexed by RVA, to patch relocations.
    image_end = align(max(v + m for v, _, _, m in segs), SECTION_ALIGN)
    image = bytearray(image_end)
    for v, _, data, _ in segs:
        image[v:v + len(data)] = data

    relocs = []
    for i in range(e_shnum):
        (sh_name, sh_type, _, sh_addr, sh_offset, sh_size, _, _, _,
         sh_entsize) = struct.unpack_from('<IIQQQQIIQQ', elf, e_shoff + i * e_shentsize)
        if sh_type != SHT_RELA:
            continue
        for off in range(sh_offset, sh_offset + sh_size, 24):
            r_offset, r_info, r_addend = struct.unpack_from('<QQq', elf, off)
            if (r_info & 0xffffffff) != relative:
                sys.exit('elf2efi: unsupported relocation type %d at %#x'
                         % (r_info & 0xffffffff, r_offset))
            struct.pack_into('<Q', image, r_offset, IMAGE_BASE + r_addend)
            relocs.append(r_offset)

    # Base relocation blocks, one per 4 KiB page.
    reloc = bytearray()
    pages = {}
    for r in sorted(relocs):
        pages.setdefault(r & ~0xfff, []).append(r & 0xfff)
    for page, offs in sorted(pages.items()):
        entries = [(10 << 12) | o for o in offs]
        if len(entries) % 2:
            entries.append(0)  # IMAGE_REL_BASED_ABSOLUTE padding
        reloc += struct.pack('<II', page, 8 + 2 * len(entries))
        reloc += struct.pack('<%dH' % len(entries), *entries)

    sections = []  # (name, rva, vsize, data, characteristics)
    for v, flags, data, memsz in segs:
        ch = 0x40000000  # readable
        if flags & 1:
            ch |= 0x20000000 | 0x00000020  # execute, code
            name = b'.text'
        elif flags & 2:
            ch |= 0x80000000 | 0x00000040  # write, initialized data
            name = b'.data'
        else:
            ch |= 0x00000040
            name = b'.rdata'
        raw = bytes(image[v:v + len(data)])
        sections.append((name, v, memsz, raw, ch))
    # The embedded name table (trace_names.py), for an image that refers to
    # __trace_names: a read-only section of its own at __image_end, past every segment.
    _, _, image_start, names_rva = trace_names.symbols(elf)
    if names_rva is not None:
        try:
            names = trace_names.table(elf, src, app_sources, source_root)
            if lines:
                names = trace_names.followed(names, trace_names.lines(src, image_start))
        except trace_names.Unclassable as e:
            sys.exit('elf2efi: %s: the name table cannot class its functions: %s' % (src, e))
        if names_rva != image_end:
            sys.exit('elf2efi: __trace_names is at %#x, not at the image end %#x '
                     '(check the linker script)' % (names_rva, image_end))
        sections.append((b'.vtrn', names_rva, len(names), names, 0x40000040))
        image_end = align(names_rva + len(names), SECTION_ALIGN)
    reloc_rva = image_end
    if reloc:
        sections.append((b'.reloc', reloc_rva, len(reloc), bytes(reloc), 0x42000040))
        image_end = align(reloc_rva + len(reloc), SECTION_ALIGN)

    nsec = len(sections)
    headers_size = align(0x40 + 4 + 20 + 240 + 40 * nsec, FILE_ALIGN)
    if headers_size > segs[0][0]:
        sys.exit('elf2efi: headers do not fit below the first section')

    out = bytearray(headers_size)
    file_off = headers_size
    sec_headers = bytearray()
    code_size = init_size = uninit_size = 0
    base_of_code = 0
    for name, rva, vsize, raw, ch in sections:
        raw_size = align(len(raw), FILE_ALIGN)
        sec_headers += struct.pack('<8sIIIIIIHHI', name, vsize, rva, raw_size,
                                   file_off if raw_size else 0, 0, 0, 0, 0, ch)
        out += raw + bytes(raw_size - len(raw))
        file_off += raw_size
        if ch & 0x20:
            code_size += raw_size
            base_of_code = base_of_code or rva
        else:
            init_size += raw_size
        if vsize > len(raw):
            uninit_size += vsize - len(raw)

    struct.pack_into('<2s58xI', out, 0, b'MZ', 0x40)
    off = 0x40
    out[off:off + 4] = b'PE\0\0'
    off += 4
    struct.pack_into('<HHIIIHH', out, off, pe_machine, nsec, 0, 0, 0, 240, 0x0022)
    off += 20
    data_dirs = [(0, 0)] * 16
    if reloc:
        data_dirs[5] = (reloc_rva, len(reloc))
    opt = struct.pack('<HBBIIIIIQIIHHHHHHIIIIHHQQQQII',
                      0x20b, 0, 0, code_size, init_size, uninit_size, e_entry, base_of_code,
                      IMAGE_BASE, SECTION_ALIGN, FILE_ALIGN, 0, 0, 0, 0, 0, 0, 0,
                      image_end, headers_size, 0, subsystem, 0x0140,
                      0x10000, 0x10000, 0x10000, 0x10000, 0, 16)
    opt += b''.join(struct.pack('<II', a, s) for a, s in data_dirs)
    assert len(opt) == 240
    out[off:off + 240] = opt
    off += 240
    out[off:off + len(sec_headers)] = sec_headers
    with open(dst, 'wb') as f:
        f.write(out)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(prog='elf2efi.py')
    parser.add_argument('input')
    parser.add_argument('output')
    parser.add_argument('--app-sources', nargs='+', default=[])
    parser.add_argument('--source-root')
    parser.add_argument('--lines', action='store_true')
    args = parser.parse_args()
    main(args.input, args.output, app_sources=args.app_sources, source_root=args.source_root,
         lines=args.lines)
