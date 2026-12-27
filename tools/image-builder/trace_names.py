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
otherwise (so too the list of the function a lambda or local class lies in; a lambda's
own list is kept, telling two lambdas of a function apart), no return type (neither the
function's nor an enclosing one's), and a coroutine's clone suffix (GCC's `.actor`,
Clang's `.resume`) dropped, any other kept (` (.cold)`); cut at 255 bytes. The offline
symbolizer (tools/symbolize/symbolize.py) gives the full name and line from the ELF.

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
  header, 28 bytes: magic b'VTRN', u16 version (3), u8 block (names per restart point),
    u8 flags (bit 0: the functions are classed; bit 1: a line table follows this one), u32
    total bytes, u32 functions, u32 types, u32 names, u32 size of the functions' part
  functions, by start, 16 a block, as a part of the line table below (`part_of`: one u32
    per block, where it starts in the part, then the rows, numbers in seven-bit groups): a
    block's first is (start, size, name), each other (its start's difference from the end
    of the one before, folded as `difference`; size; name), the name's number doubled, plus
    1 (APPLICATION) for an application's function
  types × (u32 at, u32 name), by at
  restarts: one u32 per block of names, the block's offset in the name bytes
  name bytes: the names sorted, front-coded: a block's first is (u8 length, bytes), each
    other (u8 shared with the one before, u8 suffix length, suffix bytes)

The line table (decision 0257 item 7), which a program can have right behind that one, says
for each call the file, the line and the functions inlined there, as llvm-symbolizer-20 reads
them from the debug information. Its reader is
libraries/core/throw-trace/include/vtr/throw_trace/lines.hpp (change both); little-endian:
  header, 36 bytes: magic b'VTL4', u32 total bytes, u32 calls, u32 inlined calls, u32 size of
    each of the five parts, which follow
  each part: one u32 per block of rows, where the block starts in the part, then the rows,
    whose numbers are in seven-bit groups (`number`), signed ones folded (`difference`)
  calls, 32 a block, by the offset each returns to: a block's first is (offset, inlined call
    or 0, file, line); each other (twice the difference in offset, plus 1 when the inlined
    call or the file changes; then the inlined call's difference and the file; the line's
    difference)
  inlined calls, 32 a block, numbered from 1: (the inlined call it stands in or 0, file,
    line, twice the function plus 1 when it is one of the application's); the first number is
    always smaller than the call's own
  functions, then files, 16 a block: (length shared with the one before, length of the rest,
    the rest)
  source lines, one block: (file, line, length, the line's text); only of the application's
    calls, so none in a table of every call

A hosted program (a Linux executable, a twin's test binary) has no linker script to put
the table in memory: `--append` writes it after the last byte of the program's file, its
offsets from the ELF's first loaded byte (`__ehdr_start`, load_base), then a footer: u32
the table's size, b'VTRN'. The program reads it back from its own file
(hal/linux/throw-trace-linux's vtr/throw_trace/appended.hpp, through names.hpp's
`appended_at`). No address moves, and a rerun replaces the table it appended before.
`strip` and `objcopy` drop it.

usage: trace_names.py IMAGE.elf OUT.bin [--max-bytes-per-function B]
                      [--app-sources SOURCE...] [--source-root DIR]
         (writes the table; prints its counts, size and bytes a function; exit 1 when it is
         over B bytes a function, the size gate an image's footprint test holds it to: a
         budget per function lets an image gain functions, and still fails a blow-up of
         the encoding or the names)
       trace_names.py IMAGE.elf --check-size --max-bytes-per-function B
                      [--app-sources SOURCE...] [--source-root DIR]
         (same generation and cap, entirely in memory; OUT is forbidden and B required)
       trace_names.py --append PROGRAM [--app-sources SOURCE...] [--source-root DIR] [--lines]
         (appends the table to PROGRAM, replacing one appended before; with --lines, the
         line table too)
       trace_names.py --fixture OUT.bin  (the table throw_trace_names_test reads)
       trace_names.py --fixture-bench OUT.bin  (the table throw_trace_bench reads)
       trace_names.py --fixture-appended OUT  (the fuzz target's seed of an appended table)
"""
import argparse
import bisect
import functools
import json
import os
import re
import struct
import subprocess
import sys

MAGIC = b'VTRN'
VERSION = 3
HEADER = 28  # bytes
BLOCK = 16
ROWS_PER_BLOCK = 16  # function rows
CLASSED = 1
LINES_FOLLOW = 2
APPLICATION = 1  # in a function row's name number
MAX_NAME = 255
# After a table appended to a hosted program's file: the table's size, then MAGIC.
FOOTER = struct.Struct('<I4s')
PT_LOAD = 1
LINES_MAGIC = b'VTL4'
MAX_SOURCE = 100  # bytes of a source line's text
CALLS_PER_BLOCK = 32
CXXFILT = '/usr/bin/llvm-cxxfilt-20'
SYMBOLIZER = '/usr/bin/llvm-symbolizer-20'
OBJDUMP = '/usr/bin/llvm-objdump-20'
# A line of llvm-objdump's with a call: the address, the instruction's bytes, its name.
CALL = re.compile(r'^\s*([0-9a-f]+):\s((?:[0-9a-f]{2,8} )+)\s*(?:callq?|blr?)\s', re.M)


def offline_env():
    """The environment for llvm-symbolizer and llvm-objdump without DEBUGINFOD_URLS, so they
    send no build id to an outside server, nor wait for its answer
    (tools/symbolize/symbolize.py's offline_env)."""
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


# What the demangler writes before a function's name that is not its return type.
THUNKS = ('non-virtual thunk to ', 'virtual thunk to ', 'covariant return thunk to ')
# A lambda's own name, whose parameter list stays: it tells two lambdas of a function apart.
LAMBDA = re.compile(r"'lambda\d*'$")
ANONYMOUS = '(anonymous namespace)'


def top_level(text):
    """(index, character) of each character of `text` outside every bracket pair ((), <>
    after collapse, [], {}) and `(anonymous namespace)`; a bracket that opens or closes
    the outermost pair is given too, and an operator's name (`operator<`) as characters."""
    depth, i = 0, 0
    while i < len(text):
        if depth == 0 and text.startswith(ANONYMOUS, i):
            i += len(ANONYMOUS)
            continue
        op = OPERATOR.match(text, i)  # `operator<` and the like: no bracket
        if op:
            if depth == 0:
                yield from ((j, text[j]) for j in range(i, op.end()))
            i = op.end()
            continue
        c = text[i]
        if c in '([{<':
            if depth == 0:
                yield i, c
            depth += 1
        elif c in ')]}>' and depth:
            depth -= 1
            if depth == 0:
                yield i, c
        elif depth == 0:
            yield i, c
        i += 1


def scoped(name, enclosing=True):
    """`name` (collapsed, its clone suffix gone, its own parameters dropped by `-p`) without
    a return type, and, when `enclosing`, with each enclosing function's parameter list
    (that of a lambda's or local class's function) shown as `()` or `(...)`, as the module
    comment says; a lambda's own parameter list is kept."""
    prefix = next((t for t in THUNKS if name.startswith(t)), '')
    name = name[len(prefix):]
    groups, opened, first_paren = [], None, None
    for i, c in top_level(name):
        if c == '(':
            opened = i
            if first_paren is None:
                first_paren = i
        elif c == ')' and opened is not None:
            groups.append((opened, i))
            opened = None
    head = name if first_paren is None else name[:first_paren]
    found = list(re.finditer(r'(?:^|(?<=[\s:]))operator\b', head))
    before = head[:found[-1].start()] if found else head
    spaces = [i for i, c in top_level(before) if c == ' ']
    cut = spaces[-1] + 1 if spaces else 0  # the return type ends at the last space
    out, at = [], cut
    for start, end in groups:
        if start < cut or LAMBDA.search(name[:start]) or name[:start].endswith('requires '):
            continue  # a lambda's own list, or a constraint, is kept
        rest = name[end + 1:]
        own = prefix and rest in ('', ' const')  # `-p` keeps a thunk's own list
        after = rest[len(' const'):] if rest.startswith(' const') else rest
        # An enclosing function's constraint (`f(int) requires c::'lambda'()`) stays.
        constrained = after.startswith(' requires ') and '::' in after
        if not (own or enclosing and (after.startswith('::') or constrained)):
            continue  # not an enclosing function's list
        out.append(name[at:start])
        out.append('()' if end == start + 1 else '(...)')
        at = end + 1
    out.append(name[at:])
    return prefix + ''.join(out)


def short_names(mangled):
    """The table's readable name for each mangled function name (the module comment)."""
    mangled = [without_frame(m) for m in mangled]
    bare = demangle(mangled, ['-p'])
    full = demangle(mangled)
    def name(b, f, enclosing):
        _, suffix = split_suffix(f)
        text = scoped(collapse(split_suffix(b)[0]), enclosing)
        params = parameters(f)
        if text.startswith(THUNKS) and text.endswith(')'):
            params = ''  # `-p` keeps a thunk's parameters
        return (text + params + suffix).encode('utf-8')[:MAX_NAME]

    shortest = [name(b, f, True) for b, f in zip(bare, full)]
    kept = [name(b, f, False) for b, f in zip(bare, full)]
    # Where an enclosing function's `(...)` would give two functions one name (three
    # instances of a template's lambda, told apart by their function's parameters), each
    # keeps that function's parameter list.
    stands_for = {}
    for short, long in zip(shortest, kept):
        stands_for.setdefault(short, set()).add(long)
    return [long if len(stands_for[short]) > 1 else short
            for short, long in zip(shortest, kept)]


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

    def function(previous_end, start, size, name):
        named = number(2 * index[name] + (APPLICATION if start in mine else 0))
        return lambda first: ((number(start) if first else difference(start - previous_end))
                              + number(size) + named)

    rows, end = [], 0
    for start, size, name in sorted(functions):
        rows.append(function(end, start, size, name))
        end = start + size
    body = part_of(rows, ROWS_PER_BLOCK)
    rows_bytes = len(body)
    body += b''.join(struct.pack('<II', o, index[n]) for o, n in sorted(types))
    body += b''.join(struct.pack('<I', r) for r in restarts)
    total = HEADER + len(body) + len(blob)
    flags = 0 if application is None else CLASSED
    header = MAGIC + struct.pack('<HBBIIIII', VERSION, BLOCK, flags, total, len(functions),
                                 len(types), len(names), rows_bytes)
    return header + body + blob


def number(value):
    """`value` in seven-bit groups, the lowest first, each but the last with bit 7 set."""
    out = bytearray()
    while value > 127:
        out.append(value & 127 | 128)
        value >>= 7
    out.append(value)
    return bytes(out)


def difference(value):
    """A signed `value` as `number`: 0, -1, 1, -2 become 0, 1, 2, 3."""
    return number(2 * value if value >= 0 else -2 * value - 1)


def part_of(rows, per_block):
    """A part of the line table from `rows`, a list of functions that give the row's bytes when
    told whether it is the first of its block: a word for each block, then the rows."""
    blocks = [b''.join(row(i == 0) for i, row in enumerate(rows[at:at + per_block]))
              for at in range(0, len(rows), per_block)]
    starts, at = [], 4 * len(blocks)
    for block in blocks:
        starts.append(at)
        at += len(block)
    return struct.pack('<%dI' % len(starts), *starts) + b''.join(blocks)


def encode_lines(calls, inlined, functions, files, sources=()):
    """The line table from calls [(offset it returns to, inlined call or 0, file, line)], inlined
    calls [(the inlined call it stands in or 0, file, line, function, whether that is one of the
    application's)], numbered from 1, the names (bytes) that the function and file numbers
    mean, and the text of source lines [(file, line, bytes)]."""
    calls = sorted(calls)
    inlined = [(i, file, line, 2 * function + mine) for i, file, line, function, mine in inlined]

    def call(i):
        at, inner, file, line = calls[i]

        def row(first):
            if first:
                return number(at) + number(inner) + number(file) + number(line)
            before = calls[i - 1]
            moved = before[1:3] != (inner, file)
            out = number((at - before[0]) * 2 + moved)
            if moved:
                out += difference(inner - before[1]) + number(file)
            return out + difference(line - before[3])
        return row

    def text(names, i):
        def row(first):
            shared = 0 if first else len(os.path.commonprefix([names[i - 1], names[i]]))
            return number(shared) + number(len(names[i]) - shared) + names[i][shared:]
        return row

    parts = [part_of([call(i) for i in range(len(calls))], CALLS_PER_BLOCK),
             part_of([lambda _, c=c: b''.join(number(n) for n in c) for c in inlined],
                     CALLS_PER_BLOCK),
             part_of([text(functions, i) for i in range(len(functions))], BLOCK),
             part_of([text(files, i) for i in range(len(files))], BLOCK),
             part_of([lambda _, r=r: number(r[0]) + number(r[1]) + number(len(r[2])) + r[2]
                      for r in sorted(sources)], max(1, len(sources)))]
    total = 36 + sum(len(p) for p in parts)
    return LINES_MAGIC + struct.pack('<8I', total, len(calls), len(inlined),
                                     *(len(p) for p in parts)) + b''.join(parts)


def return_addresses(path):
    """The address after each call instruction of the ELF at `path` (x86-64 or AArch64), from
    llvm-objdump-20's text."""
    needs(OBJDUMP)
    text = subprocess.run([OBJDUMP, '-d', path], capture_output=True, text=True,
                          check=True, env=offline_env()).stdout
    return [int(m.group(1), 16) + len(m.group(2).replace(' ', '')) // 2
            for m in CALL.finditer(text)]


# What Clang names the function it makes of an await's await_suspend, `f.__await_suspend_wrapper__
# await`: inlined into the coroutine, it holds the call of a task's await (VTR_ASYNC_FRAMES'
# site, coro's vtr_async_await), and is no function of the program's own.
AWAIT_WRAPPER = '.__await_suspend_wrapper__'


def unwrapped(chain):
    """`chain` (symbolized's) without the await wrappers inlined in it: the function they are
    inlined into then holds the call, at the line of the await."""
    return [s for s in chain[:-1] if AWAIT_WRAPPER not in s.get('FunctionName', '')] + chain[-1:]


def symbolized(path, addresses):
    """What the debug information of the ELF at `path` says of each address: a list of the
    functions inlined there, innermost first, and the function that holds it last; an await's
    wrapper left out (unwrapped)."""
    needs(SYMBOLIZER)
    found = subprocess.run([SYMBOLIZER, '--obj=' + path, '--output-style=JSON', '--no-demangle'],
                           input=''.join('%#x\n' % a for a in addresses), text=True,
                           capture_output=True, check=True, env=offline_env()).stdout
    return [unwrapped(json.loads(line).get('Symbol') or []) for line in found.splitlines()]


def application_places(path, application, functions, mine):
    """[(return address, functions as `symbolized` gives them)] of the calls of the ELF at
    `path` that have something of the application's: those in the functions at the addresses
    `application`, and those where a function of the application's is inlined (`mine` tells
    which are) into one of the platform's, such as a short handler into the router. Of the
    functions inlined at a call only the application's are kept, so that each line is one of
    the application's own, but for that of a function of the platform's that holds the call.

    An awaited coroutine has no call that it returns to, only its destroy function (or the
    cleanup function that stands in for it), which `symbols` looks up at the byte after its
    start: that byte gets a row with the line where the coroutine begins. No call returns
    there, since none is one byte long."""
    spans = sorted((a, a + functions[a][0]) for a in application)
    starts = [s for s, _ in spans]

    def held(at):
        i = bisect.bisect_left(starts, at) - 1
        return i >= 0 and at <= spans[i][1]
    out = []
    returns = return_addresses(path)
    for a, chain in zip(returns, symbolized(path, [a - 1 for a in returns]), strict=True):
        inlined = [s for s in chain[:-1] if mine(s)]
        if inlined or held(a):
            out.append((a, inlined + chain[-1:]))
    # Clang's cleanup function has no beginning of its own: another clone's is the same.
    # Of GCC's coroutines the symbolizer knows no file (declaring_files), so where it knows
    # none of any clone, the function's first line is taken.
    begins = {}
    held_by = [(a, chain[-1]) for a, chain in
               zip(starts, symbolized(path, starts), strict=True) if chain]
    for a, s in sorted(held_by, key=lambda row: not row[1]['StartFileName']):
        begins.setdefault(coroutine_base(functions[a][1]),
                          {'FileName': s['StartFileName'] or s['FileName'],
                           'Line': s['StartLine'] or s['Line']})
    for a in starts:
        name = functions[a][1]
        if name.endswith(('.destroy', '.cleanup')) and coroutine_base(name) in begins:
            out.append((a + 1, [begins[coroutine_base(name)]]))
    return out


def lines(path, base, places=None, mine=lambda _: False, text=None):
    """The line table of the ELF at `path`, its offsets from the address `base`: every call's
    place, or only those of `places` (application_places). `mine` tells which of the inlined
    functions are the application's (application_test). `text` gives the source line of a call
    (source_text), which the table then holds, unless two files of one name differ there."""
    if places is None:
        returns = return_addresses(path)
        places = zip(returns, symbolized(path, [a - 1 for a in returns]), strict=True)
    calls, inlined, functions, files, texts = [], {}, {}, {}, {}
    for at, chain in places:
        if not chain or any(not s['FileName'] or not s['Line'] for s in chain):
            continue

        def file_of(s):
            name = os.path.basename(s['FileName']).encode('utf-8')[:MAX_NAME]
            return files.setdefault(name, len(files))
        outer = 0
        for inner, s in zip(chain[-2::-1], chain[:0:-1]):
            name = functions.setdefault(inner['FunctionName'], len(functions))
            outer = inlined.setdefault((outer, file_of(s), s['Line'], name, mine(inner)),
                                       len(inlined) + 1)
        calls.append((at - base, outer, file_of(chain[0]), chain[0]['Line']))
        for s in chain:
            if text and 'FunctionName' in s:
                texts.setdefault((file_of(s), s['Line']), set()).add(text(s))
    if not calls:
        raise Unclassable('no debug information (build it with -g)')
    functions, function_at = sorted_names(short_names(list(functions)))
    files, file_at = sorted_names(list(files))
    return encode_lines([(a, i, file_at[f], n) for a, i, f, n in calls],
                        [(i, file_at[f], n, function_at[g], m) for i, f, n, g, m in inlined],
                        functions, files,
                        [(file_at[f], n, t.pop()) for (f, n), t in texts.items()
                         if len(t) == 1 and t != {b''}])


def sorted_names(names):
    """`names` sorted, each once, and for each number of a name before its number now: sorted
    names share more of their beginnings."""
    ordered = sorted(set(names))
    index = {n: i for i, n in enumerate(ordered)}
    return ordered, [index[n] for n in names]


def needs(tool):
    """Fails with the package's name when `tool` is not installed."""
    if not os.path.exists(tool):
        raise Unclassable('%s is missing (package llvm-20)' % tool)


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


def application_test(sources, root=None):
    """A function that tells whether one of `symbolized`'s functions is the application's:
    declared in one of `sources`, as `classes` asks of a whole function."""
    mine = {os.path.realpath(s) for s in sources}
    root = os.path.realpath(root) if root else None

    @functools.lru_cache(maxsize=None)
    def ours(file):
        return is_source(os.path.realpath(file), mine, root)
    return lambda s: ours(s['StartFileName'] or s['FileName'])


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


def appended(data, path=None, sources=(), root=None, with_lines=False):
    """The hosted program's file `data` (bytes, an ELF executable, perhaps with a table
    appended already, which is replaced) with its table appended, offsets from its first
    loaded byte (load_base), and the footer throw_trace::name_table::appended_at reads:
    the table's size (u32) and MAGIC. `with_lines`: the line table of the same ELF at
    `path` behind the names, within that size."""
    elf = without_appended(data)
    names = tables(elf, path, sources, root, load_base(elf), with_lines)
    return elf + names + FOOTER.pack(len(names), MAGIC)


def tables(elf, path, sources, root, base, with_lines):
    """The name table (`table`) and the line table behind it: every call's place
    `with_lines`, else, when `sources` class the functions, the places in the application's
    functions alone, also where they are inlined (application_places; hello-web's: about a
    kilobyte), which web's error page shows; with the text of those lines when the program
    shows it (shows_source). No line table when it would be empty."""
    names = table(elf, path, sources, root, base)
    mine = application_test(sources, root)
    if with_lines:
        return followed(names, lines(path, base, mine=mine))
    if not sources:
        return names
    functions, _, _, _ = symbols(elf)
    places = application_places(path, classes(path, functions, sources, root), functions, mine)
    if not places:
        return names
    text = source_text(sources, root) if shows_source(functions) else None
    return followed(names, lines(path, base, places, mine, text))


def shows_source(functions):
    """Whether the program of `functions` ({address: (size, mangled)}) shows source lines:
    whether the linker kept the `source_at` of a web host's symbols (web_host::image_symbols
    in platforms/web-host/uefi, hosted_symbols in platforms/web-host/common: change both),
    which web::error_page names and web::error_page_without_source does not. So the
    application says it once, and the text cannot be in a program that never shows it."""
    return any(re.match(r'_ZN3vtr8web_host\d+(?:image|hosted)_symbols9source_atE', name)
               for _, name in functions.values())


def excerpt(row):
    """The source line `row` as the error page shows it: its words with one space between
    them, "..." at an end where the statement goes on in another line, or where the text is
    cut at MAX_SOURCE bytes. Where it goes on is told by the brackets and the last character,
    with strings and a closing comment left out."""
    row = ' '.join(row.split())
    code = re.sub(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'', '0', row)
    code = re.sub(r'\s*(?://.*|/\*[^*]*\*/)$', '', code)
    depth = lowest = 0
    for c in code:
        depth += (c in '([') - (c in ')]')
        lowest = min(lowest, depth)
    before = '... ' if lowest < 0 else ''
    goes_on = depth > lowest or code[-1:] not in ('', *';{}):')
    out = (before + row).encode('utf-8')
    if len(out) + 4 * goes_on > MAX_SOURCE:
        cut = out[:MAX_SOURCE - 4].decode('utf-8', 'ignore').rstrip()
        return cut.encode('utf-8') + b' ...'
    return out + b' ...' * goes_on


def source_text(sources, root=None):
    """A function that gives the text (bytes) of the source line where a call stands (one of
    `symbolized`'s functions), as `excerpt` cuts it: of a file of `sources` alone
    (is_source), empty for another. A row of application_places for a coroutine's start,
    which is no call, has none either."""
    root = os.path.realpath(root) if root else None

    @functools.lru_cache(maxsize=None)
    def read(file):
        for source in map(os.path.realpath, sources):
            if is_source(os.path.realpath(file), {source}, root):
                with open(source, encoding='utf-8', errors='replace') as f:
                    return f.read().split('\n')
        return []

    def text(s):
        rows = read(s['FileName']) if 'FunctionName' in s else []
        return excerpt(rows[s['Line'] - 1]) if s['Line'] <= len(rows) else b''
    return text


def followed(names, line_table):
    """The name table `names` with `line_table` behind it, and the flag that says so."""
    return names[:7] + bytes([names[7] | LINES_FOLLOW]) + names[8:] + line_table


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
    prefix with the one before); `ns::alias()`, 0x40 bytes at `ns::f39()`'s start, whose row
    comes first (so `ns::f39()`'s starts before the end of the one before); a gap at 0x2a00; a
    function whose name is 255 bytes (`n` repeated) at 0x3000; two types. Classed: `ns::f01()`
    and `ns::f38()` are the application's."""
    functions = [(0x100 * (i + 1), 0x80, b'ns::f%02d()' % i) for i in range(40)]
    functions.append((0x2800, 0x40, b'ns::alias()'))
    functions.append((0x3000, 0x10, b'n' * MAX_NAME))
    types = [(0x5000, b'vtr::state_conflict'), (0x5010, b'oops')]
    return encode(functions, types, {0x200, 0x2700})


def bench_fixture(count=2618):
    """The table throw_trace_bench looks names up in: `count` functions (hello_web's on
    kvm-x86_64), each 16 to 2,063 bytes long after a gap of 0 to 15 (a fixed generator),
    named in 40 namespaces as `vtr::nsNN::function_NNNN(...)`, unclassed."""
    functions, at, state = [], 0x1000, 1
    for i in range(count):
        state = (state * 1103515245 + 12345) % 2**31
        size = 16 + (state >> 8) % 2048
        functions.append((at, size, b'vtr::ns%02d::function_%04d(...)' % (i % 40, i)))
        at += size + (state >> 4) % 16
    return encode(functions, [])


def appended_fixture():
    """`fixture()` appended to a file, as `--append` leaves a program: a 64-byte stand-in
    for an ELF's header (its magic, then zeros), the table, its footer. The fuzz target's seed
    (libraries/core/throw-trace/fuzz/corpus/appended; `fixture()` is corpus/fixture)."""
    table = fixture()
    return b'\x7fELF' + bytes(60) + table + FOOTER.pack(len(table), MAGIC)


def lines_fixture():
    """The line table throw_trace_lines_test reads (libraries/core/throw-trace/tests/
    throw_trace_lines_test.cpp checks these rows: change both): 100 calls that return to
    0x10 * (i + 1), 41 inlined calls, every fifth inside the one before, those whose number is
    1 or 2 past a multiple of 3 of the application's, 21 functions, the last with a name of 255
    bytes, three files, and the text of four lines: of the calls that return to 0x10
    (a.cpp:100) and 0x50 (ab.hpp:128), an earlier one of the first's file and one of the
    second's number in another file."""
    calls = [(0x10 * (i + 1), 0 if i % 4 == 0 else 1 + i % 41, i % 3, 100 + i * 7 % 50)
             for i in range(100)]
    inlined = [(n - 1 if n % 5 == 0 else 0, n % 3, 1000 + n, n % 21, n % 3 != 0)
               for n in range(1, 42)]
    functions = [b'ns::f%02d(...)' % i for i in range(20)] + [b'n' * MAX_NAME]
    return encode_lines(calls, inlined, functions, [b'a.cpp', b'ab.hpp', b'b.cpp'],
                        [(0, 7, b'no call();'), (0, 100, b'throw oops{};'),
                         (0, 128, b'other(file);'), (1, 128, b'take(db, 9);')])


def append_to(argv):
    """`--append PROGRAM [--app-sources ...] [--source-root DIR]`: the table appended to
    PROGRAM in place (through a temporary file beside it, so an interrupted run leaves the
    program as it was), its mode kept."""
    parser = argparse.ArgumentParser(prog='trace_names.py --append')
    parser.add_argument('program')
    parser.add_argument('--app-sources', nargs='+', default=[])
    parser.add_argument('--source-root')
    parser.add_argument('--lines', action='store_true')
    args = parser.parse_args(argv)
    with open(args.program, 'rb') as f:
        data = f.read()
    try:
        out = appended(data, args.program, args.app_sources, args.source_root, args.lines)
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
    fixtures = {'--fixture': fixture, '--fixture-lines': lines_fixture,
                '--fixture-bench': bench_fixture, '--fixture-appended': appended_fixture}
    if len(argv) == 3 and argv[1] in fixtures:
        with open(argv[2], 'wb') as f:
            f.write(fixtures[argv[1]]())
        return 0
    if len(argv) >= 3 and argv[1] == '--append':
        return append_to(argv[2:])
    # No abbreviations: the total cap's old `--max-bytes N` would be read as N a function.
    parser = argparse.ArgumentParser(prog='trace_names.py', allow_abbrev=False)
    parser.add_argument('image')
    parser.add_argument('out', nargs='?')
    parser.add_argument('--check-size', action='store_true',
                        help='generate in memory only; requires --max-bytes-per-function and '
                             'forbids OUT')
    parser.add_argument('--max-bytes-per-function', type=float)
    parser.add_argument('--app-sources', nargs='+', default=[])
    parser.add_argument('--source-root')
    args = parser.parse_args(argv[1:])
    if args.max_bytes_per_function is not None and not args.max_bytes_per_function > 0:
        parser.error('--max-bytes-per-function must be positive')
    if args.check_size:
        if args.out is not None or args.max_bytes_per_function is None:
            parser.error('--check-size requires --max-bytes-per-function and forbids OUT')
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
    each = len(out) / max(functions, 1)
    print('trace_names: %d functions, %d types, %d names, %d bytes, %.2f bytes a function' %
          (functions, types, names, len(out), each))
    budget = args.max_bytes_per_function
    if budget is not None and each > budget:
        print('trace_names: the table is %.2f bytes a function, over its budget of %.2f' %
              (each, budget))
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
