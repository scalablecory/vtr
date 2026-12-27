#!/usr/bin/env python3
"""Names the addresses of a trace from the program's ELF (decision 0107 item 10).

Reads an image's panic, a serial log or an error page (a file, stdin, or the output of a
command run after `--`), and writes it back with each frame line named: the function, its
file and line, and the functions inlined at that point, from the ELF's symbols and DWARF
through llvm-symbolizer-20.

A frame line is `#N 0xADDRESS ...` anywhere on a line (a page's ` #0 0x... fail()+0x1c`, or
` #0 * 0x...` for a frame of the application's, a panic's ` #3 0x...`, QEMU's timestamped serial
lines). Each address is a return address (a page's, a panic's and the throw capture's frames all
are), looked up one byte back, at the call, except on two kinds of line: `(awaited)`, a coroutine's
destroy function or, with VTR_ASYNC_FRAMES, an address inside its await (a site, already one byte
back), looked up as it is and named by the coroutine alone, the outermost frame there, at its line;
and `(interrupted)`, the instruction at which an interrupt or a fault came, looked up as it is. A
line that names another file, `(libc.so.6+0x2a1ca)`, stays as it is. An `image: build ID at
0xSTART` line before the frames (the panic's, the page's) says where the image was loaded and
which build it is: the addresses are moved from START to the ELF's `__image_start` (its first
loaded byte when it has no such symbol), and a build id that is not the ELF's is refused
(exit 2), since the names would be another build's. With no image line the addresses are the
ELF's own.

usage: symbolize.py ELF [LOG ...] [--expect REGEX ...] [-- COMMAND ...]

  LOG        files to read (none: stdin)
  --expect   a regex the named output must match (repeatable): exit 1 when one does not,
             for a test that checks a frame is named
  -- COMMAND run it, echo its output named, and fail (its exit status) when it fails

Exit 0; 1 when an --expect does not match or the command failed; 2 when the build id
differs or the ELF cannot be read.
"""
import json
import os
import re
import struct
import subprocess
import sys

SYMBOLIZER = '/usr/bin/llvm-symbolizer-20'


def offline_env():
    """The environment for llvm-symbolizer without DEBUGINFOD_URLS: with it (Ubuntu's login
    profile sets it), the symbolizer sends the binaries' build ids to an outside server
    and waits for its answers."""
    env = dict(os.environ)
    env.pop('DEBUGINFOD_URLS', None)
    return env


# Not one in another file, `#0 0x7f45288a94a0 (libstdc++.so.6+0xa94a0)`, which this ELF
# cannot name (throw_trace::print writes it, libraries/core/throw-trace/src/print.cpp). The
# error page's application frames have a mark: `#1 * 0x...`.
FRAME = re.compile(r'#(\d+)(?: \*)? 0x([0-9a-fA-F]+)(?![0-9a-fA-F]| \([^()]+\+0x[0-9a-f]+\))')
# Marks an awaited frame (a page's or an image's): a coroutine's destroy function, whose
# start is the address (libraries/net/web/src/error_page.cpp prints it).
AWAITED = '(awaited)'
# Marks the code that an interrupt or a fault came in (platforms/uefi-common/src/trace.cpp).
INTERRUPTED = '(interrupted)'
IMAGE = re.compile(r'image: build ([0-9a-f]+|-) at 0x([0-9a-fA-F]+)')
NT_GNU_BUILD_ID = 3
PT_LOAD = 1
SHT_NOTE = 7
SHT_SYMTAB = 2


class Unreadable(Exception):
    """The ELF is not one this tool reads."""


def elf_facts(data):
    """(build id hex or None, the address of `__image_start` or the first PT_LOAD) of an
    ELF32 or ELF64 little-endian file."""
    if data[:4] != b'\x7fELF' or data[5] != 1:
        raise Unreadable('not a little-endian ELF file')
    wide = data[4] == 2
    if wide:
        phoff, shoff = struct.unpack_from('<QQ', data, 0x20)
        phentsize, phnum, shentsize, shnum = struct.unpack_from('<HHHH', data, 0x36)
    else:
        phoff, shoff = struct.unpack_from('<II', data, 0x1c)
        phentsize, phnum, shentsize, shnum = struct.unpack_from('<HHHH', data, 0x2a)
    first_load = None
    for i in range(phnum):
        off = phoff + i * phentsize
        if wide:
            p_type, _, _, vaddr = struct.unpack_from('<IIQQ', data, off)
        else:
            p_type, _, vaddr = struct.unpack_from('<III', data, off)
        if p_type == PT_LOAD and (first_load is None or vaddr < first_load):
            first_load = vaddr
    sections = []
    for i in range(shnum):
        off = shoff + i * shentsize
        if wide:
            _, typ, _, _, offset, size, link, _, _, _ = struct.unpack_from('<IIQQQQIIQQ', data, off)
        else:
            _, typ, _, _, offset, size, link, _, _, _ = struct.unpack_from('<IIIIIIIIII', data, off)
        sections.append((typ, offset, size, link))
    build_id = None
    for typ, offset, size, _ in sections:
        at = offset
        while typ == SHT_NOTE and at + 12 <= offset + size:
            namesz, descsz, kind = struct.unpack_from('<III', data, at)
            name_end = at + 12 + ((namesz + 3) & ~3)
            if kind == NT_GNU_BUILD_ID and data[at + 12:at + 12 + namesz] == b'GNU\0':
                build_id = data[name_end:name_end + descsz].hex()
            at = name_end + ((descsz + 3) & ~3)
    image_start = None
    for typ, offset, size, link in sections:
        if typ != SHT_SYMTAB:
            continue
        strtab = sections[link][1]
        entry = 24 if wide else 16
        for at in range(offset, offset + size, entry):
            if wide:
                name, _, _, _, value, _ = struct.unpack_from('<IBBHQQ', data, at)
            else:
                name, value, _, _, _, _ = struct.unpack_from('<IIIBBH', data, at)
            if data[strtab + name:strtab + name + 14] == b'__image_start\0':
                image_start = value
    return build_id, image_start if image_start is not None else (first_load or 0)


def lookup(elf, addresses):
    """{address: [(function, file, line), ...] innermost first} from llvm-symbolizer."""
    if not addresses:
        return {}
    proc = subprocess.run([SYMBOLIZER, '--obj=' + elf, '--output-style=JSON', '--demangle'],
                          input=''.join('0x%x\n' % a for a in addresses), text=True,
                          capture_output=True, check=True, env=offline_env())
    out = {}
    for line in proc.stdout.splitlines():
        if not line.strip():
            continue
        parsed = json.loads(line)  # an object per address read from stdin
        for entry in parsed if isinstance(parsed, list) else [parsed]:
            address = int(entry['Address'], 16)
            frames = []
            for s in entry.get('Symbol', []):
                if s.get('FunctionName') and s['FunctionName'] != '??':
                    frames.append((s['FunctionName'], s.get('FileName', ''), s.get('Line', 0)))
            out[address] = frames
    return out


def shorten(path, root=os.path.dirname(os.path.dirname(os.path.dirname(
        os.path.abspath(__file__))))):
    """`path` from the checkout's root when that has the file. Checkouts share compiled files
    (ccache without the directory in its key), so the path can name another checkout: the
    longest end of it that is a file of this one counts, but for a worktree inside it."""
    real = os.path.normpath(path)
    parts = real.split(os.sep)
    for i in range(1, len(parts) - 1):
        if parts[i] != '.claude' and os.path.isfile(os.path.join(root, *parts[i:])):
            return os.sep.join(parts[i:])
    return real


def describe(frames):
    """`function at file:line`, then each frame the call was inlined into."""
    if not frames:
        return '??'
    parts = []
    for i, (function, path, line) in enumerate(frames):
        where = '%s at %s:%d' % (function, shorten(path), line) if path else function
        parts.append(where if i == 0 else 'inlined into ' + where)
    return '; '.join(parts)


def symbolize(text, elf_path):
    """(the text with each frame line named, problem or None)."""
    with open(elf_path, 'rb') as f:
        build_id, image_start = elf_facts(f.read())
    lines = text.splitlines()
    base = None
    wanted = []  # (line index, ELF address, or None for one outside the image)
    for i, line in enumerate(lines):
        image = IMAGE.search(line)
        if image:
            if build_id is not None and image.group(1) != build_id:
                return text, 'build id %s in the log, %s in %s' % (image.group(1), build_id,
                                                                    elf_path)
            base = int(image.group(2), 16)
            continue
        frame = FRAME.search(line)
        if not frame:
            continue
        address = int(frame.group(2), 16)
        if AWAITED not in line and INTERRUPTED not in line:
            address = address - 1 if address else address
        # Before the image, or no 64-bit address (a damaged log): nothing to look up, and
        # llvm-symbolizer answers a negative number without the address.
        if address < (base or 0) or address >= 1 << 64:
            address = None
        elif base is not None:
            address = address - base + image_start
        wanted.append((i, address, AWAITED in line))
    names = lookup(elf_path, sorted({a for _, a, _ in wanted if a is not None}))
    for i, address, awaited in wanted:
        frames = names.get(address, [])
        # An awaited frame is a coroutine: at a site, the address lies in the awaiter its await
        # inlined there, and the coroutine, the outermost frame, names it at its co_await.
        lines[i] = '%s    %s' % (lines[i], describe(frames[-1:] if awaited else frames))
    return '\n'.join(lines) + ('\n' if text.endswith('\n') else ''), None


def main(argv):
    command = []
    if '--' in argv:
        at = argv.index('--')
        argv, command = argv[:at], argv[at + 1:]
    expects, paths = [], []
    i = 1
    while i < len(argv):
        if argv[i] == '--expect' and i + 1 < len(argv):
            expects.append(argv[i + 1])
            i += 2
            continue
        paths.append(argv[i])
        i += 1
    if not paths:
        print(__doc__.strip().split('\n\n')[2], file=sys.stderr)
        return 2
    elf, logs = paths[0], paths[1:]
    status = 0
    if command:
        proc = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              text=True, errors='replace')
        text, status = proc.stdout, proc.returncode
    elif logs:
        text = ''
        for log in logs:
            with open(log, encoding='utf-8', errors='replace') as f:
                text += f.read()
    else:
        text = sys.stdin.read()
    try:
        named, problem = symbolize(text, elf)
    except (Unreadable, OSError, subprocess.CalledProcessError) as e:
        print('symbolize: %s: %s' % (elf, e), file=sys.stderr)
        return 2
    sys.stdout.write(named)
    if problem:
        print('symbolize: %s' % problem, file=sys.stderr)
        return 2
    if status != 0:
        print('symbolize: the command exited %d' % status, file=sys.stderr)
        return 1
    missing = [e for e in expects if not re.search(e, named, re.M)]
    for e in missing:
        print('symbolize: no line matches %r' % e, file=sys.stderr)
    return 1 if missing else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
