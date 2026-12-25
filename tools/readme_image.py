#!/usr/bin/env python3
"""Keep the hello-web showcase (showcases/hello-web.md) and the root README's teaser of it
true to the tree.

  readme_image.py sources
      The showcase's first `cpp` block is examples/hello-web/hello.cpp byte for byte, and
      its first `cmake` block is that directory's `vtr_app(NAME hello_web ...)` call; the
      README's first `cpp` block is an excerpt: each of its lines a line of hello.cpp, in
      hello.cpp's order. Exit 1 naming each mismatch (`ci.sh deps` runs it).
  readme_image.py measure [--build] [--elf ELF] [--efi EFI] [--minimal-efi EFI] [--map MAP]
                          [--check] [--date YYYY-MM-DD]
      Measures the kvm-x86_64 hello_web image: the size of hello_web.efi, the .text,
      .rodata, unwind tables, .data, .rela.dyn and .bss of hello_web.elf, and its code by
      part from the symbol table. tools/readme_image_parts.json has the table's groups, in
      its order, each with its parts. A part of the code has regexes for a code symbol's
      qualified name: the first part whose `match` finds one takes it, and when none does,
      the first whose `rest` does. A part with `bytes` is something else in the file
      (file_bytes). From the .efi's section table it reads what elf2efi.py appends: the
      function-name table (.vtrn) and the PE relocations (.reloc). The rows add up to the
      file's size: one of them, headers and alignment, takes what the others leave, and must
      lie between 0 and HEADERS_BOUND bytes (else exit 1, writing nothing: a section no row
      counts is hiding there; `layout` shows which). A name no regex takes (a function in an
      anonymous namespace, a static initializer) is placed by its object file's library, read
      from the link map (hello_web.map beside the ELF, or --map): an object of libvtr_NAME.a
      counts as `vtr::NAME`. A function of the standard library that this does not place
      either belongs to the first vtr type it was compiled for. It also gives the
      size of tests/hello-minimal's hello_minimal.efi, the same table with no option, for
      comparison. Rewrites the showcase's "What is in the image" block between its generated
      markers, dated today (--date to set it), and the README's one-line size block. --check
      writes nothing and exits 1 when the numbers in either drifted (the showcase block's own
      date is kept for the comparison). --build builds both
      images first (`tools/check.py build -p kvm-x86_64 hello_web,hello_minimal`); without
      it they must exist.
  readme_image.py layout [--elf ELF] [--efi EFI]
      How the image's PE sections hold the ELF's loaded sections: each PE section (address,
      size, file offset and size) with the ELF sections inside it, those no table row
      counts marked `(no row)`, the ELF sections in no PE section, and the file's headers,
      padding and uncounted bytes.

A name the demangler leaves mangled is placed by the namespace its mangling starts with.
"""
import argparse
import datetime
import glob
import json
import os
import re
import struct
import subprocess
import sys
import textwrap

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import generated_block  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = 'tools/readme_image.py'
README = 'README.md'
SHOWCASE = 'showcases/hello-web.md'
APP_DIR = 'examples/hello-web'
APP = 'hello_web'
MINIMAL = 'hello_minimal'  # tests/hello-minimal: hello.cpp's plain routes, no option
PRESET = 'kvm-x86_64'
PARTS = os.path.join(ROOT, 'tools', 'readme_image_parts.json')
NM = 'llvm-nm-20'
SIZE = 'llvm-size-20'
CXXFILT = 'llvm-cxxfilt-20'
CODE_TYPES = frozenset('tTwW')
UNWIND = ('.eh_frame_hdr', '.eh_frame', '.gcc_except_table')
SECTIONS = ('.text', '.rodata', '.data', '.bss', '.rela.dyn') + UNWIND
NAMES = '.vtrn'  # the function-name table elf2efi.py appends (image-builder/trace_names.py)
# The row of headers and alignment takes what the others leave: the PE headers (1 KB),
# each section's padding to its 512-byte file alignment and the ELF's small dynamic-link
# sections, 2.6 KB in hello_web.efi (2026-12-15). Past this, a section no row counts is
# hiding there, and `measure` fails.
HEADERS_BOUND = 6000
WIDTH = 88


def fenced_blocks(text):
    """[(language, body)] of text's fenced code blocks, in order; body keeps its newlines."""
    return [(m.group(1), m.group(2))
            for m in re.finditer(r'^```(\w*)\n(.*?)^```$', text, re.M | re.S)]


def first_block(text, language):
    """The body of text's first block in language, or None."""
    return next((body for lang, body in fenced_blocks(text) if lang == language), None)


def app_call(cmake, name):
    """The `vtr_app(NAME name ...)` call in cmake through its closing parenthesis, followed
    by a newline, or None."""
    m = re.search(r'^vtr_app\(NAME ' + re.escape(name) + r'\b[^)]*\)', cmake, re.M)
    return m.group(0) + '\n' if m else None


def source_problems(root=ROOT):
    """A line for each way the showcase's hello-web blocks differ from the example, and the
    README's excerpt from hello.cpp."""
    with open(os.path.join(root, SHOWCASE)) as f:
        showcase = f.read()
    with open(os.path.join(root, README)) as f:
        readme = f.read()
    with open(os.path.join(root, APP_DIR, 'hello.cpp')) as f:
        source = f.read()
    with open(os.path.join(root, APP_DIR, 'CMakeLists.txt')) as f:
        call = app_call(f.read(), APP)
    problems = []
    cpp = first_block(showcase, 'cpp')
    if cpp != source:
        problems.append('%s: the first cpp block is not %s/hello.cpp%s'
                        % (SHOWCASE, APP_DIR, first_difference(cpp, source)))
    if call is None:
        problems.append('%s/CMakeLists.txt: no vtr_app(NAME %s ...) call' % (APP_DIR, APP))
    elif first_block(showcase, 'cmake') != call:
        problems.append('%s: the first cmake block is not %s/CMakeLists.txt\'s %s'
                        % (SHOWCASE, APP_DIR, call.strip()))
    excerpt = excerpt_problem(first_block(readme, 'cpp'), source)
    if excerpt:
        problems.append('%s: the first cpp block is not an excerpt of %s/hello.cpp%s'
                        % (README, APP_DIR, excerpt))
    return problems


def excerpt_problem(shown, source):
    """'' when every line of shown is a line of source, in source's order (lines may be left
    out between them); else ' (line N ...)' naming the first that is not."""
    if not shown:
        return ' (it has none)'
    lines = source.splitlines()
    at = 0
    for i, line in enumerate(shown.splitlines()):
        while at < len(lines) and lines[at] != line:
            at += 1
        if at == len(lines):
            return ' (line %d is not a later line of hello.cpp)' % (i + 1)
        at += 1
    return ''


def first_difference(shown, source):
    """' (line N differs)' for the first line where shown and source differ."""
    if shown is None:
        return ' (it has none)'
    a, b = shown.splitlines(), source.splitlines()
    for i, (x, y) in enumerate(zip(a, b)):
        if x != y:
            return ' (line %d differs)' % (i + 1)
    return ' (%d lines against %d)' % (len(a), len(b))


def load_parts(path=PARTS):
    with open(path) as f:
        return json.load(f)


def all_parts(groups):
    return [p for g in groups for p in g['parts']]


def code_symbols(elf, addresses=False):
    """[(mangled name, size)] of elf's defined code symbols with a size; with
    `addresses`, [(mangled name, size, address)]."""
    out = subprocess.run([NM, '-S', '--defined-only', elf], capture_output=True, text=True,
                         check=True).stdout
    rows = []
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 4 and parts[2] in CODE_TYPES:
            row = (parts[3], int(parts[1], 16))
            rows.append(row + (int(parts[0], 16),) if addresses else row)
    return rows


MAP_LINE = re.compile(r'^\s*([0-9a-f]+)\s+[0-9a-f]+\s+[0-9a-f]+\s+\d+ (.*)$')


def map_objects(path):
    """{address: object} of each symbol in an lld link map (`-Map`): a symbol's line
    (indented 16 under the Out column) follows the line of the input section holding it
    (indented 8: `OBJECT:(SECTION)`, OBJECT an object file or `ARCHIVE(MEMBER)`). The
    symbol table does not say which object a function came from; the map does."""
    found, obj = {}, None
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            m = MAP_LINE.match(line.rstrip('\n'))
            if not m:
                continue
            rest = m.group(2)
            indent = len(rest) - len(rest.lstrip(' '))
            if indent == 8:
                head = rest.strip()
                obj = head[:head.rindex(':(')] if ':(' in head else None
            elif indent == 16 and obj:
                found.setdefault(int(m.group(1), 16), obj)
            elif indent < 8:
                obj = None
    return found


LIBRARY = re.compile(r'(?:^|/)libvtr_(\w+)\.a\(')


def library_name(obj):
    """`vtr::NAME` for an object from the archive `libvtr_NAME.a` (the component NAME, its
    dashes made underscores by vtr.cmake), for the parts' regexes; None for any other
    object (the application's own, the toolchain's)."""
    m = LIBRARY.search(obj or '')
    return 'vtr::' + m.group(1) if m else None


def demangle(names):
    """names demangled in one call; a name the demangler cannot read comes back as is."""
    if not names:
        return []
    out = subprocess.run([CXXFILT], input='\n'.join(names) + '\n', capture_output=True,
                         text=True, check=True).stdout.splitlines()
    return out if len(out) == len(names) else list(names)


def qualified(name):
    """A demangled function's qualified name without its return type, template arguments
    and parameters: `vtr::task<int> vtr::tcp::f<x>(int)` is `vtr::tcp::f`; an anonymous
    namespace is `{anonymous}`; `vtr::x::operator delete` keeps its two words."""
    depth = 0
    flat = []
    for ch in name.replace('(anonymous namespace)', '{anonymous}'):
        if ch in '<(':
            if depth == 0 and ch == '(':
                break
            depth += 1
        elif ch in '>)':
            depth -= 1
        elif depth == 0:
            flat.append(ch)
    s = ''.join(flat).strip()
    return re.search(r'(\S*\boperator .*|\S*)$', s).group(0)


MANGLED_NS = re.compile(r'_ZZ?(?:N[rVKRO]*)?(\d+)')


def from_mangling(raw):
    """The first two components of a mangled name (`_ZN3vtr3tcp...` is `vtr::tcp`), for a
    name the demangler left alone; '' when it does not start with a source name."""
    m = MANGLED_NS.match(raw)
    if not m:
        return ''
    names = []
    pos = m.start(1)
    while len(names) < 2:
        n = re.match(r'\d+', raw[pos:])
        if not n:
            break
        start = pos + n.end()
        names.append(raw[start:start + int(n.group(0))])
        pos = start + int(n.group(0))
    return '::'.join(names)


def part_of(names, parts):
    """The part that takes the first of names that any part takes, or None: for one name, the
    first part whose `match` finds it, then the first whose `rest` does."""
    for name in names:
        for key in ('match', 'rest'):
            for p in parts:
                if key in p and re.search(p[key], name):
                    return p['part']
    return None


def part_sizes(rows, parts, objects=None):
    """{part: bytes} of [(mangled, size)] or [(mangled, size, address)] rows, for the parts
    that are code. A symbol is placed by its name, demangled, or read from its mangling when
    the demangler could not; else (an anonymous namespace's function, a static initializer)
    by the library its object came from (`objects`, {address: object} from the link map);
    else, for a function of the standard library, by the first vtr type in its full name. A
    symbol that none of them places is in no part."""
    sums = {p['part']: 0 for p in parts if 'bytes' not in p}
    for row, shown in zip(rows, demangle([r[0] for r in rows])):
        raw, size = row[0], row[1]
        names = [from_mangling(raw) if shown == raw and raw.startswith('_Z')
                 else qualified(shown)]
        library = library_name(objects.get(row[2])) if objects and len(row) > 2 else None
        names += [library] if library else []
        names += re.findall(r'\bvtr::\w+', shown)[:1] if names[0].startswith('std::') else []
        part = part_of(names, parts)
        if part:
            sums[part] += size
    return sums


def section_sizes(elf):
    """{section: bytes} of SECTIONS in elf, each with its `.NAME.*` subsections."""
    out = subprocess.run([SIZE, '-A', elf], capture_output=True, text=True, check=True).stdout
    found = {}
    for line in out.splitlines()[2:]:
        parts = line.split()
        if len(parts) >= 2 and parts[0].startswith('.') and parts[1].isdigit():
            found[parts[0]] = int(parts[1])
    return {s: sum(v for k, v in found.items() if k == s or k.startswith(s + '.'))
            for s in SECTIONS}


def pe_table(path):
    """[(name, virtual size, RVA, file size, file offset)] of the PE image's section table,
    in its order, or None when path is not a PE image."""
    with open(path, 'rb') as f:
        data = f.read(4096)
    if len(data) < 0x40 or data[:2] != b'MZ':
        return None
    pe = struct.unpack_from('<I', data, 0x3c)[0]
    if pe + 24 > len(data) or data[pe:pe + 4] != b'PE\0\0':
        return None
    count, opt_size = struct.unpack_from('<H12xH', data, pe + 6)  # COFF header
    table = pe + 24 + opt_size
    if table + 40 * count > len(data):
        return None
    rows = []
    for i in range(count):
        raw_name, vsize, rva, raw_size, raw_ptr = struct.unpack_from('<8sIIII', data,
                                                                     table + 40 * i)
        rows.append((raw_name.rstrip(b'\0').decode('ascii', 'replace'), vsize, rva, raw_size,
                     raw_ptr))
    return rows


def pe_sections(path):
    """{name: virtual size} of the PE image's section table (the bytes each section holds,
    before its file alignment), or None when path is not a PE image."""
    table = pe_table(path)
    if table is None:
        return None
    found = {}
    for name, vsize, _, _, _ in table:
        found[name] = found.get(name, 0) + vsize
    return found


SHF_ALLOC, SHT_NOBITS = 2, 8


def elf_sections(path):
    """[(name, address, size, file bytes)] of an ELF64 file's loaded (SHF_ALLOC) sections,
    in address order (file bytes 0 for .bss), or None when path is not an ELF64 file."""
    with open(path, 'rb') as f:
        head = f.read(64)
        if len(head) < 64 or head[:5] != b'\x7fELF\x02':
            return None
        shoff = struct.unpack_from('<Q', head, 0x28)[0]
        entsize, count, strndx = struct.unpack_from('<HHH', head, 0x3a)
        f.seek(shoff)
        table = f.read(entsize * count)
        if entsize < 64 or len(table) < entsize * count or strndx >= count:
            return None
        headers = [struct.unpack_from('<IIQQQQ', table, i * entsize) for i in range(count)]
        f.seek(headers[strndx][4])
        names = f.read(headers[strndx][5])
    out = []
    for name_at, kind, flags, addr, _, size in headers:
        if flags & SHF_ALLOC:
            name = names[name_at:names.index(b'\0', name_at)].decode('ascii', 'replace')
            out.append((name, addr, size, 0 if kind == SHT_NOBITS else size))
    return sorted(out, key=lambda s: s[1])


def counted(name):
    """Whether a table row counts ELF section `name` (SECTIONS and their subsections)."""
    return any(name == s or name.startswith(s + '.') for s in SECTIONS)


def layout(elf, efi):
    """The lines of `layout`: each PE section with the ELF sections it holds, marking
    those no table row counts, then the file's bytes in no section and the totals."""
    pe, sections = pe_table(efi), elf_sections(elf)
    if pe is None or sections is None:
        return None
    lines = ['%-20s %10s %10s %10s %10s' % ('section', 'address', 'size', 'file at',
                                            'file size')]
    placed, uncounted = set(), 0
    for name, vsize, rva, raw_size, raw_ptr in pe:
        lines.append('%-20s %#10x %10s %#10x %10s' % (name, rva, format(vsize, ','), raw_ptr,
                                                      format(raw_size, ',')))
        for s in sections:
            if rva <= s[1] < rva + max(vsize, raw_size):
                placed.add(s[0])
                mark = ''
                if not counted(s[0]):
                    mark = '  (no row)'
                    uncounted += s[3]
                lines.append('  %-18s %#10x %10s%s' % (s[0], s[1], format(s[2], ','), mark))
    outside = [s for s in sections if s[0] not in placed]
    for s in outside:
        lines.append('%-20s %#10x %10s  (in no PE section%s)' % (
            s[0], s[1], format(s[2], ','), ', no file bytes' if not s[3] else ''))
    size = os.path.getsize(efi)
    in_sections = sum(min(vsize, raw_size) for _, vsize, _, raw_size, _ in pe)
    first = min((p[4] for p in pe if p[3]), default=size)
    lines += ['', 'headers: %s bytes before the first section' % format(first, ','),
              'padding: %s bytes (the file less its headers and its sections\' contents)'
              % format(size - first - in_sections, ','),
              'ELF bytes no row counts: %s' % format(uncounted, ',')]
    return lines


def compiler(build_dir):
    """'Clang 20' from the build tree's CMake compiler record, or '' when it has none."""
    for path in glob.glob(os.path.join(build_dir, 'CMakeFiles', '*', 'CMakeCXXCompiler.cmake')):
        with open(path) as f:
            text = f.read()
        cid = re.search(r'CMAKE_CXX_COMPILER_ID "(\w+)"', text)
        ver = re.search(r'CMAKE_CXX_COMPILER_VERSION "(\d+)', text)
        if cid and ver:
            return '%s %s' % (cid.group(1), ver.group(1))
    return ''


def measure(elf, efi, groups, minimal_efi, link_map=None):
    """The numbers the showcase shows: file size, sections and code by part (with
    `link_map`, the names no regex takes placed by their library), and the minimal image's
    file size."""
    objects = map_objects(link_map) if link_map else None
    return {'file': os.path.getsize(efi), 'sections': section_sizes(elf),
            'pe': pe_sections(efi),
            'parts': part_sizes(code_symbols(elf, addresses=True), all_parts(groups), objects),
            'minimal': os.path.getsize(minimal_efi)}


def file_bytes(m):
    """{kind: bytes} of the file past the code by part, for the parts that name a kind in
    `bytes`. `headers` is what everything else leaves, so that all add up to the file."""
    s, pe = m['sections'], m['pe']
    code = sum(m['parts'].values())
    found = {'other': s['.text'] - code, 'rodata': s['.rodata'], 'data': s['.data'],
             'unwind': sum(s[k] for k in UNWIND), 'names': pe.get(NAMES, 0),
             'relocations': s['.rela.dyn'] + pe.get('.reloc', 0)}
    return found | {'headers': m['file'] - code - sum(found.values())}


def table(m, groups):
    """[(group, bytes, [(part, contents, bytes)])] of the whole file. ValueError when the
    parts leave a kind of file_bytes out, or name it twice: the table would not add up."""
    past = file_bytes(m)
    kinds = [p['bytes'] for p in all_parts(groups) if 'bytes' in p]
    if sorted(kinds) != sorted(past):
        raise ValueError('`bytes` of the parts must be %s, each once; they are %s'
                         % (', '.join(sorted(past)), ', '.join(sorted(kinds))))
    out = []
    for g in groups:
        rows = [(p['part'], p['contents'], past[p['bytes']] if 'bytes' in p
                 else m['parts'][p['part']]) for p in g['parts']]
        out.append((g['group'], sum(size for _, _, size in rows), rows))
    return out


def kb(n):
    return '%s KB' % format(n / 1000, ',.1f')


def fill(text):
    return textwrap.fill(text, WIDTH, break_on_hyphens=False)


def render(m, groups, date, compiled_by):
    """The generated block's Markdown."""
    s = m['sections']
    lines = [fill(
        '`%s.efi` for x86-64 is **%s bytes**, %s bytes of them code. Its zero-initialized '
        'storage (`.bss`), which takes no space in the file, is %.1f MB. '
        'Each byte of the file is in one row, and the rows stand in groups with their sums:'
        % (APP, format(m['file'], ','), format(s['.text'], ','), s['.bss'] / 1e6)),
        '', '| Part | Contents | Size |', '|---|---|---|']
    for group, total, rows in table(m, groups):
        lines.append('| **%s** | | **%s** |' % (group, kb(total)))
        lines += ['| %s | %s | %s |' % (part, what, kb(size)) for part, what, size in rows]
    lines.append('| **Total** | | **%s** |' % kb(m['file']))
    by = ' (%s)' % compiled_by if compiled_by else ''
    lines += ['', fill(
        'The same greeting and items with no option, `%s.efi` (tests/hello-minimal), is '
        '**%s bytes**.' % (MINIMAL, format(m['minimal'], ','))), '', fill(
        'These figures were measured on %s by `%s`, from the symbol table of the %s build%s, '
        'with every option above selected.' % (date, TOOL, PRESET, by))]
    return '\n'.join(lines)


def render_line(m):
    """The README's size block: the image's size, then the link to the showcase's table on a
    line of its own, so that no wrap splits it."""
    return ('The x86-64 image, `%s.efi`, is **%s bytes**:\n[what is in it](%s#what-is-in-the-'
            'image).' % (APP, format(m['file'], ','), SHOWCASE))


def current_block(readme):
    """The generated block's body in readme, or None."""
    start = generated_block.begin(TOOL).search(readme)
    end = readme.find(generated_block.END, start.end()) if start else -1
    return readme[start.end():end].strip('\n') if start and end >= 0 else None


def drift(old, new):
    """The lines of new that old lacks, for --check's report."""
    have = set(old.splitlines())
    return [line for line in new.splitlines() if line not in have]


def cmd_measure(a, root=ROOT, out=print):
    build_dir = os.path.join(root, 'build', PRESET)
    elf = a.elf or os.path.join(build_dir, 'vtr', 'hello-web', APP + '.elf')
    efi = a.efi or os.path.splitext(elf)[0] + '.efi'
    minimal_efi = a.minimal_efi or os.path.join(build_dir, 'vtr', 'hello-minimal',
                                                MINIMAL + '.efi')
    if a.build:
        subprocess.run([sys.executable, os.path.join(root, 'tools', 'check.py'), 'build', '-p',
                        PRESET, APP + ',' + MINIMAL], check=True)
    for path in (elf, efi, minimal_efi):
        if not os.path.exists(path):
            out('readme_image: %s does not exist; pass --build to build it' % path)
            return 2
    groups = load_parts(a.parts)
    texts, olds = {}, {}
    for rel in (SHOWCASE, README):
        with open(os.path.join(root, rel)) as f:
            texts[rel] = f.read()
        olds[rel] = current_block(texts[rel])
        if olds[rel] is None:
            out('readme_image: %s has no `<!-- generated by %s -->` block' % (rel, TOOL))
            return 2
    kept = re.search(r'measured on (\d{4}-\d{2}-\d{2})', olds[SHOWCASE])
    date = a.date or (kept.group(1) if a.check and kept else datetime.date.today().isoformat())
    link_map = a.map or os.path.splitext(elf)[0] + '.map'
    if not os.path.exists(link_map):
        if a.map:
            out('readme_image: %s does not exist' % link_map)
            return 2
        link_map = None  # names no regex takes stay in `other`
    numbers = measure(elf, efi, groups, minimal_efi, link_map)
    if numbers['pe'] is None:
        out('readme_image: %s is not a PE image' % efi)
        return 2
    rest = file_bytes(numbers)['headers']
    if not 0 <= rest <= HEADERS_BOUND:
        out('readme_image: the headers and alignment row is %s bytes, outside 0 to %s: '
            'a section no row counts? See `%s layout`; %s and %s are unchanged'
            % (format(rest, ','), format(HEADERS_BOUND, ','), TOOL, SHOWCASE, README))
        return 1
    news = {SHOWCASE: render(numbers, groups, date, compiler(build_dir)),
            README: render_line(numbers)}
    if a.check:
        drifted = [rel for rel in news if olds[rel] != news[rel]]
        if not drifted:
            out('readme_image: %s and %s match %s' % (SHOWCASE, README,
                                                      os.path.relpath(elf, root)))
            return 0
        for rel in drifted:
            out('readme_image: %s\'s image numbers drifted; run %s measure to rewrite them. '
                'Now:' % (rel, TOOL))
            for line in drift(olds[rel], news[rel]):
                out('  ' + line)
        return 1
    for rel, new in news.items():
        text = generated_block.splice(texts[rel], new, rel, TOOL, rel)
        if text != texts[rel]:
            with open(os.path.join(root, rel), 'w') as f:
                f.write(text)
        out('readme_image: %s %s' % (rel, 'rewritten' if text != texts[rel] else 'unchanged'))
    return 0


def main(argv=None, root=ROOT, out=print):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    sub = ap.add_subparsers(dest='cmd', required=True)
    sub.add_parser('sources', help='the showcase shows hello.cpp and its vtr_app call, the '
                   'README an excerpt')
    m = sub.add_parser('measure', help='measure the image and rewrite the showcase\'s and the '
                       'README\'s blocks')
    m.add_argument('--build', action='store_true', help='build the kvm-x86_64 image first')
    m.add_argument('--elf', help='the image ELF (default: the kvm-x86_64 build tree\'s)')
    m.add_argument('--efi', help='the PE image (default: the ELF\'s name with .efi)')
    m.add_argument('--minimal-efi',
                   help='the minimal PE image (default: the kvm-x86_64 build tree\'s)')
    m.add_argument('--map', help='the link map (default: the ELF\'s name with .map, if it '
                   'exists)')
    m.add_argument('--parts', default=PARTS, help='the table\'s groups and parts')
    m.add_argument('--check', action='store_true', help='report drift and write nothing')
    m.add_argument('--date', help='the date the block names (default: today)')
    lay = sub.add_parser('layout', help='how the PE sections hold the ELF\'s')
    lay.add_argument('--elf', help='the image ELF (default: the kvm-x86_64 build tree\'s)')
    lay.add_argument('--efi', help='the PE image (default: the ELF\'s name with .efi)')
    a = ap.parse_args(argv)
    if a.cmd == 'sources':
        problems = source_problems(root)
        for p in problems:
            out('readme_image: ' + p)
        return 1 if problems else 0
    if a.cmd == 'layout':
        elf = a.elf or os.path.join(root, 'build', PRESET, 'vtr', 'hello-web', APP + '.elf')
        efi = a.efi if a.efi else os.path.splitext(elf)[0] + '.efi'
        for path in (elf, efi):
            if not os.path.isfile(path):
                out('readme_image: %s does not exist; build it with tools/check.py build -p '
                    '%s %s' % (path, PRESET, APP))
                return 2
        lines = layout(elf, efi)
        if lines is None:
            out('readme_image: %s is not an ELF64 file or %s not a PE image' % (elf, efi))
            return 2
        for line in lines:
            out(line)
        return 0
    return cmd_measure(a, root, out)


if __name__ == '__main__':
    sys.exit(main())
