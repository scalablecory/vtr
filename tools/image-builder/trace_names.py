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

The layout, read by libraries/core/throw-trace/include/vtr/throw_trace/names.hpp (change
both), little-endian:
  header, 24 bytes: magic b'VTRN', u16 version (1), u16 block (names per restart point),
    u32 total bytes, u32 functions, u32 types, u32 names
  functions × (u32 start, u32 size, u32 name), by start
  types × (u32 at, u32 name), by at
  restarts: one u32 per block of names, the block's offset in the name bytes
  name bytes: the names sorted, front-coded: a block's first is (u8 length, bytes), each
    other (u8 shared with the one before, u8 suffix length, suffix bytes)

usage: trace_names.py IMAGE.elf OUT.bin [--max-bytes N]
         (writes the table; prints its counts and size; exit 1 when it is over N bytes, the
         size gate an image's footprint test holds it to)
       trace_names.py --fixture OUT.bin  (the table throw_trace_names_test reads)
"""
import re
import struct
import subprocess
import sys

MAGIC = b'VTRN'
VERSION = 1
BLOCK = 16
MAX_NAME = 255
CXXFILT = '/usr/bin/llvm-cxxfilt-20'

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


def encode(functions, types):
    """The table from functions [(offset, size, name bytes)] and types [(offset, name
    bytes)]."""
    names = sorted({n for _, _, n in functions} | {n for _, n in types})
    index = {n: i for i, n in enumerate(names)}
    restarts, blob = front_coded(names)
    body = b''.join(struct.pack('<III', o, s, index[n]) for o, s, n in sorted(functions))
    body += b''.join(struct.pack('<II', o, index[n]) for o, n in sorted(types))
    body += b''.join(struct.pack('<I', r) for r in restarts)
    total = 24 + len(body) + len(blob)
    header = MAGIC + struct.pack('<HHIIII', VERSION, BLOCK, total, len(functions), len(types),
                                 len(names))
    return header + body + blob


def table(elf):
    """The table of the ELF image `elf` (bytes), its offsets from `__image_start`."""
    functions, types, image_start, _ = symbols(elf)
    if image_start is None:
        raise Unreadable('no __image_start symbol')
    starts = sorted(a for a in functions if a >= image_start)
    names = short_names([functions[a][1] for a in starts])
    rows = [(a - image_start, functions[a][0], n) for a, n in zip(starts, names)]
    type_at = sorted(a for a in types if a >= image_start)
    tnames = type_names([types[a] for a in type_at])
    return encode(rows, [(a - image_start, n) for a, n in zip(type_at, tnames)])


def fixture():
    """The table throw_trace_names_test reads (libraries/core/throw-trace/tests/
    throw_trace_names_test.cpp checks these rows: change both): 40 functions at 0x100 * (i + 1),
    each 0x80 bytes, named `ns::f00()` to `ns::f39()` (three restart blocks, every name sharing a
    prefix with the one before); a gap at 0x2a00; a function whose name is 255 bytes (`n` repeated)
    at 0x3000; two types."""
    functions = [(0x100 * (i + 1), 0x80, b'ns::f%02d()' % i) for i in range(40)]
    functions.append((0x3000, 0x10, b'n' * MAX_NAME))
    types = [(0x5000, b'vtr::state_conflict'), (0x5010, b'oops')]
    return encode(functions, types)


def main(argv):
    if len(argv) == 3 and argv[1] == '--fixture':
        with open(argv[2], 'wb') as f:
            f.write(fixture())
        return 0
    limit = None
    if len(argv) == 5 and argv[3] == '--max-bytes':
        limit = int(argv[4])
        argv = argv[:3]
    if len(argv) != 3:
        sys.exit('usage: trace_names.py IMAGE.elf OUT.bin [--max-bytes N] | --fixture OUT.bin')
    with open(argv[1], 'rb') as f:
        elf = f.read()
    try:
        out = table(elf)
    except Unreadable as e:
        sys.exit('trace_names: %s: %s' % (argv[1], e))
    with open(argv[2], 'wb') as f:
        f.write(out)
    _, _, _, _, functions, types, names = struct.unpack_from('<4sHHIIII', out)
    print('trace_names: %d functions, %d types, %d names, %d bytes' %
          (functions, types, names, len(out)))
    if limit is not None and len(out) > limit:
        print('trace_names: the table is %d bytes, over its budget of %d' % (len(out), limit))
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
