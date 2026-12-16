#!/usr/bin/env python3
"""The embedded function-name table of an image (decision 0107 item 10, `TRACE_NAMES`).

An image that names its own trace frames (web's error page through
web_host::image_symbols) refers to the linker script's `__trace_names`, which uefi.ld
PROVIDEs at `__image_end`; elf2efi.py then calls `table` on the linked ELF and appends
what it returns there as a section of its own. An image that does not refer to it has no
`__trace_names` symbol and no table. The functions' addresses do not depend on the
table, which lies past every segment.

Each function (a sized STT_FUNC symbol in an executable section) and each type-name
string (`_ZTS...`, what std::type_info::name points at) is kept as its offset from
`__image_start` and a short readable name: demangled (llvm-cxxfilt-20), every template
argument list shown as `<...>`, the parameter list as `()` when empty and `(...)`
otherwise, no return type, and a coroutine's clone suffix (GCC's `.actor`, Clang's
`.resume`) dropped, any other kept (` (.cold)`); cut at 255 bytes. The offline symbolizer
(tools/symbolize/symbolize.py) gives the full name and line from the ELF.

Given the application's sources (vtr_app's SOURCES), each function is also classed as the
application's or the platform's (decision 0107 item 10): the application's when the file
that declares it in the image's debug information (llvm-symbolizer-20's "Function start
filename") is one of those sources. Which object a function came from would not do: a
library template the application instantiates (the router over its route table, raise<K>)
is compiled into the application's object. A table built without sources is unclassed. A
build that asks for the classes and cannot give them fails (`Unclassable`): no symbolizer,
an image without debug information, or no function from any of the sources. The image is
linked with dropped functions' debug addresses at -1 (vtr_uefi_image's
`dead-reloc-in-nonalloc`): at 0 they would cover the image's first functions. A function
whose debug information starts at another address is left unclassed (the platform's).
A coroutine's clones are classed together (`with_clones`).

The layout, read by libraries/core/throw-trace/include/vtr/throw_trace/names.hpp (change
both), little-endian:
  header, 24 bytes: magic b'VTRN', u16 version (2), u8 block (names per restart point),
    u8 flags (bit 0: the functions are classed), u32 total bytes, u32 functions, u32
    types, u32 names
  functions × (u32 start, u32 size, u32 name), by start; the name's bit 31 (APPLICATION)
    set for an application's function
  types × (u32 at, u32 name), by at
  restarts: one u32 per block of names, the block's offset in the name bytes
  name bytes: the names sorted, front-coded: a block's first is (u8 length, bytes), each
    other (u8 shared with the one before, u8 suffix length, suffix bytes)

usage: trace_names.py IMAGE.elf OUT.bin [--max-bytes N] [--app-sources SOURCE...]
                      [--source-root DIR]
         (writes the table; prints its counts and size; exit 1 when it is over N bytes, the
         size gate an image's footprint test holds it to)
       trace_names.py --fixture OUT.bin  (the table throw_trace_names_test reads)
"""
import argparse
import os
import re
import struct
import subprocess
import sys

MAGIC = b'VTRN'
VERSION = 2
BLOCK = 16
CLASSED = 1
APPLICATION = 0x80000000
MAX_NAME = 255
CXXFILT = '/usr/bin/llvm-cxxfilt-20'
SYMBOLIZER = '/usr/bin/llvm-symbolizer-20'

STT_OBJECT, STT_FUNC = 1, 2
SHT_SYMTAB = 2
SHF_EXECINSTR = 0x4
SHN_LORESERVE = 0xff00

# A clone's suffix as the demanglers show it (` [clone .cold]`, ` (.cold)`). A coroutine's
# (GCC's .actor and .destroy, Clang's .resume, .destroy and .cleanup) is dropped; any
# other is kept, as ` (.cold)`.
SUFFIX = re.compile(r'\s*(?:\[clone (\.[\w.]+)\]|\((\.[\w.]+)\))$')
CORO_SUFFIXES = ('.actor', '.destroy', '.resume', '.cleanup')


def split_suffix(text):
    """(text without its clone suffix, the suffix to show: '' for a coroutine's)."""
    found = SUFFIX.search(text)
    if not found:
        return text, ''
    suffix = found.group(1) or found.group(2)
    return text[:found.start()], '' if suffix in CORO_SUFFIXES else ' (%s)' % suffix
OPERATOR = re.compile(r'operator(<<=|>>=|<=>|<<|>>|<=|>=|<|>|->)')


class Unreadable(Exception):
    """The file is not a little-endian ELF64 with a symbol table."""


class Unclassable(Exception):
    """The functions of an image cannot be classed (the module comment)."""


def symbols(elf):
    """(functions, types, image_start, trace_names) of an ELF64 image: functions as
    {address: (size, mangled)} (the first name at an address kept), types as
    {address: mangled} of each `_ZTS` string, and the addresses of `__image_start` and
    `__trace_names` (None when the image has no such symbol)."""
    if elf[:4] != b'\x7fELF' or elf[4] != 2 or elf[5] != 1:
        raise Unreadable('not a little-endian ELF64 file')
    shoff, = struct.unpack_from('<Q', elf, 0x28)
    shentsize, shnum, _ = struct.unpack_from('<HHH', elf, 0x3a)
    sections = [struct.unpack_from('<IIQQQQIIQQ', elf, shoff + i * shentsize)
                for i in range(shnum)]
    symtab = next((s for s in sections if s[1] == SHT_SYMTAB), None)
    if symtab is None:
        raise Unreadable('no symbol table')
    strtab = sections[symtab[6]]

    def text(off):
        start = strtab[4] + off
        return elf[start:elf.index(b'\0', start)].decode('utf-8', 'replace')

    functions, types, image_start, names_at = {}, {}, None, None
    for off in range(symtab[4], symtab[4] + symtab[5], 24):
        name, info, _, shndx, value, size = struct.unpack_from('<IBBHQQ', elf, off)
        kind = info & 0xf
        label = text(name)
        if label == '__image_start':
            image_start = value
        elif label == '__trace_names':
            names_at = value
        if shndx == 0 or shndx >= SHN_LORESERVE:
            continue
        if kind == STT_FUNC and size and sections[shndx][2] & SHF_EXECINSTR:
            functions.setdefault(value, (size, label))
        elif kind == STT_OBJECT and label.startswith('_ZTS'):
            types.setdefault(value, label)
    return functions, types, image_start, names_at


def demangle(names, flags=()):
    """Each name demangled by llvm-cxxfilt (one per line; a name it cannot read as is)."""
    if not names:
        return []
    out = subprocess.run([CXXFILT, *flags], input='\n'.join(names) + '\n', text=True,
                         capture_output=True, check=True).stdout.split('\n')
    return out[:len(names)]


def collapse(text):
    """`text` with every outermost template argument list shown as `<...>`."""
    out, depth, i = [], 0, 0
    while i < len(text):
        op = OPERATOR.match(text, i)
        if op:
            if depth == 0:
                out.append(op.group(0))
            i = op.end()
            continue
        c = text[i]
        if c == '<':
            if depth == 0:
                out.append('<...>')
            depth += 1
        elif c == '>' and depth:
            depth -= 1
        elif depth == 0:
            out.append(c)
        i += 1
    return ''.join(out)


def parameters(full):
    """'()' when the demangled `full` takes no parameters, '(...)' when it takes some
    (`const` kept after either), '' when it is not a function's name."""
    full, _ = split_suffix(full)
    tail = ''
    if full.endswith(' const'):
        full, tail = full[:-6], ' const'
    if not full.endswith(')'):
        return ''
    depth = 0
    for i in range(len(full) - 1, -1, -1):
        if full[i] == ')':
            depth += 1
        elif full[i] == '(':
            depth -= 1
            if depth == 0:
                return ('()' if i == len(full) - 2 else '(...)') + tail
    return ''


def short_names(mangled):
    """The table's readable name for each mangled function name (the module comment)."""
    bare = demangle(mangled, ['-p'])
    full = demangle(mangled)
    out = []
    for b, f in zip(bare, full):
        _, suffix = split_suffix(f)
        name = collapse(split_suffix(b)[0])
        out.append((name + parameters(f) + suffix).encode('utf-8')[:MAX_NAME])
    return out


def type_names(mangled):
    """The readable name of each `_ZTS` string symbol: the type, `<...>` for its template
    arguments."""
    out = []
    for text in demangle(mangled):
        text = re.sub(r'^typeinfo name for ', '', text)
        out.append(collapse(text).encode('utf-8')[:MAX_NAME])
    return out


def front_coded(names):
    """(restarts, bytes) of the sorted distinct `names` (the module comment's layout)."""
    restarts, blob, prev = [], bytearray(), b''
    for i, name in enumerate(names):
        if i % BLOCK == 0:
            restarts.append(len(blob))
            blob += bytes([len(name)]) + name
        else:
            shared = 0
            while shared < min(len(name), len(prev)) and name[shared] == prev[shared]:
                shared += 1
            blob += bytes([shared, len(name) - shared]) + name[shared:]
        prev = name
    return restarts, bytes(blob)


def encode(functions, types, application=None):
    """The table from functions [(offset, size, name bytes)] and types [(offset, name
    bytes)]; `application`, the offsets of the functions that are the application's, or
    None for an unclassed table."""
    names = sorted({n for _, _, n in functions} | {n for _, n in types})
    index = {n: i for i, n in enumerate(names)}
    restarts, blob = front_coded(names)
    mine = application or set()
    body = b''.join(struct.pack('<III', o, s, index[n] | (APPLICATION if o in mine else 0))
                    for o, s, n in sorted(functions))
    body += b''.join(struct.pack('<II', o, index[n]) for o, n in sorted(types))
    body += b''.join(struct.pack('<I', r) for r in restarts)
    total = 24 + len(body) + len(blob)
    flags = 0 if application is None else CLASSED
    header = MAGIC + struct.pack('<HBBIIII', VERSION, BLOCK, flags, total, len(functions),
                                 len(types), len(names))
    return header + body + blob


def declaring_files(path, addresses):
    """{address: the file declaring the function that starts there} of the ELF at `path`,
    from its debug information (llvm-symbolizer's "Function start filename"), each path
    made real; an address it has no file for, or whose function the debug information
    starts elsewhere, is left out."""
    if not os.path.exists(SYMBOLIZER):
        raise Unclassable('%s is missing' % SYMBOLIZER)
    text = subprocess.run([SYMBOLIZER, '--obj=' + path, '--verbose', '--no-inlines',
                           '--addresses'], input=''.join('%#x\n' % a for a in addresses),
                          text=True, capture_output=True, check=True).stdout
    out = {}
    for block in text.split('\n\n'):
        lines = block.strip().split('\n')
        if not lines or not lines[0].startswith('0x'):
            continue
        at = int(lines[0], 16)
        fields = dict(line.strip().partition(': ')[::2] for line in lines[1:])
        start = fields.get('Function start address')
        if 'Function start filename' in fields and start and int(start, 16) == at:
            out[at] = os.path.realpath(fields['Function start filename'])
    return out


def is_source(file, sources, root):
    """Whether `file` (a real path from the debug information) is one of `sources` (real
    paths): the same path, or, when the sources lie under `root`, the same path from a
    tree's root (an object a compiler cache made in another checkout of the tree names
    that checkout's file, with the same contents)."""
    if file in sources:
        return True
    return root is not None and any(file.endswith(os.sep + os.path.relpath(s, root))
                                    for s in sources)


def classes(path, functions, sources, root=None):
    """The addresses among `functions` ({address: (size, mangled)} in the ELF at `path`) of
    the application's: those declared in one of `sources` (the module comment), which may
    also be matched from the tree `root` (is_source), with their coroutines' clones
    (with_clones)."""
    files = declaring_files(path, sorted(functions))
    if not files:
        raise Unclassable('no debug information (build it with -g)')
    mine = {os.path.realpath(s) for s in sources}
    root = os.path.realpath(root) if root else None
    out = {a for a, f in files.items() if is_source(f, mine, root)}
    if not out:
        raise Unclassable('no function is declared in the application\'s sources (%s)' %
                          ', '.join(sorted(mine)))
    return with_clones(out, functions)


def coroutine_base(mangled):
    """The mangled name of the coroutine whose clone `mangled` is (its resume, destroy or
    cleanup function), or `mangled` itself."""
    base, dot, suffix = mangled.rpartition('.')
    return base if dot and '.' + suffix in CORO_SUFFIXES else mangled


def with_clones(application, functions):
    """`application` (function addresses) with every clone of a coroutine one of them is a
    clone of: the clones are one function of the source, but a clone's debug information
    may name another file (Clang's cleanup function, which starts with an inlined
    destructor, has no subprogram of its own)."""
    mine = {coroutine_base(functions[a][1]) for a in application}
    return set(application) | {a for a, (_, m) in functions.items()
                               if m != coroutine_base(m) and coroutine_base(m) in mine}


def table(elf, path=None, sources=(), root=None):
    """The table of the ELF image `elf` (bytes), its offsets from `__image_start`; classed
    when `sources` (the application's, under the tree `root`) are given, from the debug
    information of the same ELF at `path`."""
    functions, types, image_start, _ = symbols(elf)
    if image_start is None:
        raise Unreadable('no __image_start symbol')
    starts = sorted(a for a in functions if a >= image_start)
    names = short_names([functions[a][1] for a in starts])
    rows = [(a - image_start, functions[a][0], n) for a, n in zip(starts, names)]
    type_at = sorted(a for a in types if a >= image_start)
    tnames = type_names([types[a] for a in type_at])
    application = None
    if sources:
        kept = {a: functions[a] for a in starts}
        application = {a - image_start for a in classes(path, kept, sources, root)}
    return encode(rows, [(a - image_start, n) for a, n in zip(type_at, tnames)], application)


def fixture():
    """The table throw_trace_names_test reads (libraries/core/throw-trace/tests/
    throw_trace_names_test.cpp checks these rows: change both): 40 functions at 0x100 * (i + 1),
    each 0x80 bytes, named `ns::f00()` to `ns::f39()` (three restart blocks, every name sharing a
    prefix with the one before); a gap at 0x2a00; a function whose name is 255 bytes (`n` repeated)
    at 0x3000; two types. Classed: `ns::f01()` and `ns::f38()` are the application's."""
    functions = [(0x100 * (i + 1), 0x80, b'ns::f%02d()' % i) for i in range(40)]
    functions.append((0x3000, 0x10, b'n' * MAX_NAME))
    types = [(0x5000, b'vtr::state_conflict'), (0x5010, b'oops')]
    return encode(functions, types, {0x200, 0x2700})


def main(argv):
    if len(argv) == 3 and argv[1] == '--fixture':
        with open(argv[2], 'wb') as f:
            f.write(fixture())
        return 0
    parser = argparse.ArgumentParser(prog='trace_names.py')
    parser.add_argument('image')
    parser.add_argument('out')
    parser.add_argument('--max-bytes', type=int)
    parser.add_argument('--app-sources', nargs='+', default=[])
    parser.add_argument('--source-root')
    args = parser.parse_args(argv[1:])
    with open(args.image, 'rb') as f:
        elf = f.read()
    try:
        out = table(elf, args.image, args.app_sources, args.source_root)
    except (Unreadable, Unclassable) as e:
        sys.exit('trace_names: %s: %s' % (args.image, e))
    with open(args.out, 'wb') as f:
        f.write(out)
    _, _, _, _, _, functions, types, names = struct.unpack_from('<4sHBBIIII', out)
    print('trace_names: %d functions, %d types, %d names, %d bytes' %
          (functions, types, names, len(out)))
    if args.max_bytes is not None and len(out) > args.max_bytes:
        print('trace_names: the table is %d bytes, over its budget of %d' %
              (len(out), args.max_bytes))
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
