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
that declares it in the image's debug information (llvm-symbolizer-20's StartFileName,
`declaring_files`) is one of those sources. Which object a function came from would not do: a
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

A hosted program (a Linux executable, a twin's test binary) has no linker script to put
the table in memory: `--append` writes it after the last byte of the program's file, its
offsets from the ELF's first loaded byte (`__ehdr_start`, load_base), then a footer: u32
the table's size, b'VTRN'. The program reads it back from its own file
(hal/linux/throw-trace-linux's vtr/throw_trace/appended.hpp, through names.hpp's
`appended_at`). No address moves, and a rerun replaces the table it appended before.
`strip` and `objcopy` drop it.

usage: trace_names.py IMAGE.elf OUT.bin [--max-bytes N] [--app-sources SOURCE...]
                      [--source-root DIR]
         (writes the table; prints its counts and size; exit 1 when it is over N bytes, the
         size gate an image's footprint test holds it to)
       trace_names.py IMAGE.elf --check-size --max-bytes N [--app-sources SOURCE...]
                      [--source-root DIR]
         (same generation and cap, entirely in memory; OUT is forbidden and N required)
       trace_names.py --append PROGRAM [--app-sources SOURCE...] [--source-root DIR]
         (appends the table to PROGRAM, replacing one appended before)
       trace_names.py --fixture OUT.bin  (the table throw_trace_names_test reads)
"""
import argparse
import json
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
# After a table appended to a hosted program's file: the table's size, then MAGIC.
FOOTER = struct.Struct('<I4s')
PT_LOAD = 1
CXXFILT = '/usr/bin/llvm-cxxfilt-20'
SYMBOLIZER = '/usr/bin/llvm-symbolizer-20'


def offline_env():
    """The environment for llvm-symbolizer without DEBUGINFOD_URLS, so it sends no build id
    to an outside server (tools/symbolize/symbolize.py's offline_env)."""
    env = dict(os.environ)
    env.pop('DEBUGINFOD_URLS', None)
    return env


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
    mangled = [without_frame(m) for m in mangled]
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
    from its debug information (llvm-symbolizer's StartFileName), each path made real; an
    address it has no file for, or whose function the debug information starts elsewhere, is
    left out. The symbolizer lists the functions inlined at the address first and the one
    that holds them all last: that one's file is the answer (with `--no-inlines` it would
    be the file of an inlined call the function begins with). A function whose declaring
    file the symbolizer does not know (GCC 14's coroutine ramp, though llvm-dwarfdump-20
    reads its decl_file) has the file of its own first line instead."""
    if not os.path.exists(SYMBOLIZER):
        raise Unclassable('%s is missing' % SYMBOLIZER)
    text = subprocess.run([SYMBOLIZER, '--obj=' + path, '--output-style=JSON'],
                          input=''.join('%#x\n' % a for a in addresses),
                          text=True, capture_output=True, check=True,
                          env=offline_env()).stdout
    out = {}
    for line in text.splitlines():
        entry = json.loads(line)  # an object per address
        at, frames = int(entry['Address'], 16), entry.get('Symbol')
        if not frames:
            continue
        holder = frames[-1]
        declared, start = holder['StartFileName'], holder['StartAddress']
        if declared in ('', '<invalid>'):
            declared = holder['FileName']
        if declared and start and int(start, 16) == at:
            out[at] = os.path.realpath(declared)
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
    cleanup function), or `mangled` itself. Clang's clone is the coroutine's name and the
    suffix; GCC's names the coroutine's frame type, whose name ends in the coroutine's
    own and `.Frame` (`_Z4shipPZ4shipR5storeE20_Z4shipR5store.Frame.actor`: 20 bytes of
    `_Z4shipR5store.Frame` after their length)."""
    base, dot, suffix = mangled.rpartition('.')
    if not dot or '.' + suffix not in CORO_SUFFIXES:
        return mangled
    if base.endswith('.Frame'):
        at = base.find('_Z', 1)
        while at > 0:
            length = str(len(base) - at)
            if base[:at].endswith(length):
                return base[at:-len('.Frame')]
            at = base.find('_Z', at + 1)
    return base


def without_frame(mangled):
    """The mangled name of a GCC coroutine's clone as Clang writes it: the coroutine's own
    and the suffix. GCC's clone takes the frame's pointer, so its name says that a
    coroutine without parameters has one. Any other name is answered as it is."""
    stem, cold = (mangled[:-5], '.cold') if mangled.endswith('.cold') else (mangled, '')
    base = coroutine_base(stem)
    if base == stem:
        return mangled
    return base + stem[stem.rindex('.'):] + cold


def with_clones(application, functions):
    """`application` (function addresses) with every clone of a coroutine one of them is a
    clone of: the clones are one function of the source, but a clone's debug information
    may name another file (Clang's cleanup function, which starts with an inlined
    destructor, has no subprogram of its own)."""
    mine = {coroutine_base(functions[a][1]) for a in application}
    return set(application) | {a for a, (_, m) in functions.items()
                               if m != coroutine_base(m) and coroutine_base(m) in mine}


def load_base(elf):
    """The address of the ELF's first loaded byte, its header (what `__ehdr_start` names in
    the running program): the first PT_LOAD segment's address less its file offset."""
    if elf[:4] != b'\x7fELF' or elf[4] != 2 or elf[5] != 1:
        raise Unreadable('not a little-endian ELF64 file')
    phoff, = struct.unpack_from('<Q', elf, 0x20)
    phentsize, phnum = struct.unpack_from('<HH', elf, 0x36)
    for i in range(phnum):
        kind, _, offset, address = struct.unpack_from('<IIQQ', elf, phoff + i * phentsize)
        if kind == PT_LOAD:
            return address - offset
    raise Unreadable('no loaded segment')


def without_appended(data):
    """`data` (a file's bytes) without a table `appended` added to it: the ELF alone."""
    if len(data) >= FOOTER.size:
        size, magic = FOOTER.unpack_from(data, len(data) - FOOTER.size)
        if magic == MAGIC and size + FOOTER.size <= len(data):
            return data[:len(data) - FOOTER.size - size]
    return data


def appended(data, path=None, sources=(), root=None):
    """The hosted program's file `data` (bytes, an ELF executable, perhaps with a table
    appended already, which is replaced) with its table appended, offsets from its first
    loaded byte (load_base), and the footer throw_trace::name_table::appended_at reads:
    the table's size (u32) and MAGIC."""
    elf = without_appended(data)
    names = table(elf, path, sources, root, base=load_base(elf))
    return elf + names + FOOTER.pack(len(names), MAGIC)


def table(elf, path=None, sources=(), root=None, base=None):
    """The table of the ELF image `elf` (bytes), its offsets from `base`, or from
    `__image_start` when that is None; classed when `sources` (the application's, under the
    tree `root`) are given, from the debug information of the same ELF at `path`."""
    functions, types, image_start, _ = symbols(elf)
    if base is not None:
        image_start = base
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


def append_to(argv):
    """`--append PROGRAM [--app-sources ...] [--source-root DIR]`: the table appended to
    PROGRAM in place (through a temporary file beside it, so an interrupted run leaves the
    program as it was), its mode kept."""
    parser = argparse.ArgumentParser(prog='trace_names.py --append')
    parser.add_argument('program')
    parser.add_argument('--app-sources', nargs='+', default=[])
    parser.add_argument('--source-root')
    args = parser.parse_args(argv)
    with open(args.program, 'rb') as f:
        data = f.read()
    try:
        out = appended(data, args.program, args.app_sources, args.source_root)
    except (Unreadable, Unclassable) as e:
        sys.exit('trace_names: %s: %s' % (args.program, e))
    temporary = args.program + '.names'
    with open(temporary, 'wb') as f:
        f.write(out)
    os.chmod(temporary, os.stat(args.program).st_mode)
    os.replace(temporary, args.program)
    size = len(out) - len(without_appended(out)) - FOOTER.size
    print('trace_names: %s: %d bytes appended' % (args.program, size))
    return 0


def main(argv):
    if len(argv) == 3 and argv[1] == '--fixture':
        with open(argv[2], 'wb') as f:
            f.write(fixture())
        return 0
    if len(argv) >= 3 and argv[1] == '--append':
        return append_to(argv[2:])
    parser = argparse.ArgumentParser(prog='trace_names.py')
    parser.add_argument('image')
    parser.add_argument('out', nargs='?')
    parser.add_argument('--check-size', action='store_true',
                        help='generate in memory only; requires --max-bytes and forbids OUT')
    parser.add_argument('--max-bytes', type=int)
    parser.add_argument('--app-sources', nargs='+', default=[])
    parser.add_argument('--source-root')
    args = parser.parse_args(argv[1:])
    if args.check_size:
        if args.out is not None or args.max_bytes is None:
            parser.error('--check-size requires --max-bytes and forbids OUT')
    elif args.out is None:
        parser.error('OUT is required unless --check-size is used')
    with open(args.image, 'rb') as f:
        elf = f.read()
    try:
        out = table(elf, args.image, args.app_sources, args.source_root)
    except (Unreadable, Unclassable) as e:
        sys.exit('trace_names: %s: %s' % (args.image, e))
    if not args.check_size:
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
