"""What changed inside a function between two builds of one program: `footprint.py diff
--symbols --disasm NAME` (plan/tools.md D3).

For each function whose name NAME matches, and whose instructions differ: its size, the
functions it calls more or less often, what is inlined in it more or less often (from the
line tables, with the number of places), and the instructions as a diff. The diff masks what
only moved: addresses, offsets from the program counter, the low bits added to the page an
`adrp` or `auipc` gave, and an address in a Cortex-M function's data words. Data without a
symbol of its own is `<unnamed>`: an instruction that now reads other such data shows no
change. An address built another way (`movw` and `movt`) shows as one when it only moved."""
import collections
import difflib
import json
import os
import re
import subprocess

NM = 'llvm-nm-20'
OBJDUMP = 'llvm-objdump-20'
CXXFILT = 'llvm-cxxfilt-20'
SYMBOLIZER = 'llvm-symbolizer-20'

Function = collections.namedtuple('Function', 'symbol name start size')
# text: with its addresses; masked: what is compared; target: the address in the function it
# goes to, or None; callee: the function outside it that it calls or jumps to, or None.
Instruction = collections.namedtuple('Instruction', 'address size text masked target callee')

TARGET = re.compile(r'(?:0x)?([0-9a-f]+) <([^<>]+?)(?:\+0x([0-9a-f]+))?>')
CALL = re.compile(r'(call|jmp|bl|b$|b\.|jal|j$|tail)')
INSTRUCTION = re.compile(r'^\s*([0-9a-f]+):\s*(?:[0-9a-f]{2} )*\s*\t(.*)$')
RELOCATION = re.compile(r'^\s+[0-9a-f]+:\s+R_\w+\s+(.*?)(?:[+-]0x[0-9a-f]+)?$')


def output(*cmd, text=None):
    # Without the variable no tool asks a server for debug information, seconds each time.
    env = {k: v for k, v in os.environ.items() if k != 'DEBUGINFOD_URLS'}
    return subprocess.run(cmd, input=text, capture_output=True, text=True, check=True,
                          env=env).stdout


KNOWN = {}  # symbols already demangled: a process each time costs more than all the rest


def demangled(names):
    """{symbol: its C++ name}."""
    names = set(names)
    new = sorted(names - set(KNOWN))
    if new:
        KNOWN.update(zip(new, output(CXXFILT, text='\n'.join(new) + '\n').splitlines()))
    return {n: KNOWN[n] for n in names}


def symbols(binary):
    """{symbol: (address, size, nm's type)} of the defined symbols that have a size."""
    found = {}
    for line in output(NM, '-S', '--defined-only', binary).splitlines():
        parts = line.split(' ', 3)
        if len(parts) == 4:
            found[parts[3]] = (int(parts[0], 16), int(parts[1], 16), parts[2])
    return found


def matching(syms, rx, fold):
    """{C++ name: Function} of the code symbols `rx` matches: anywhere in the name with its
    template arguments folded, or with the empty lists left out too (`full_client::handle`)."""
    names = demangled(s for s, (_, size, kind) in syms.items() if size and kind in 'tTwW')
    found = {}
    for symbol, name in names.items():
        short = fold(name)
        if rx.search(short) or rx.search(short.replace('<>', '')):
            found[name] = Function(symbol, name, *syms[symbol][:2])
    return found


def instructions(listing, function, syms, fold):
    """The Instructions of `function` in objdump's `listing` of it (`-d -r`, symbols as the
    linker has them)."""
    end = function.start + function.size
    raw = []  # [address, text, the symbol of its relocation]
    for line in listing.splitlines():
        m = INSTRUCTION.match(line)
        if m and function.start <= int(m.group(1), 16) < end:
            raw.append([int(m.group(1), 16), ' '.join(m.group(2).split()), None])
        elif raw and RELOCATION.match(line):
            raw[-1][2] = RELOCATION.match(line).group(1)
    names = {m.group(2) for _, text, _ in raw for m in TARGET.finditer(text)}
    names = demangled(names | {r for _, _, r in raw if r})
    found = []
    pages = set()  # registers that hold a page of the address being built
    # Where the program's symbols are: a word of a Cortex-M function's data in there is an
    # address.
    low = min(start for start, _, _ in syms.values())
    high = max(start + size for start, size, _ in syms.values())
    for k, (address, text, relocation) in enumerate(raw):
        inside, callee = [], []

        def mask(m):
            to, symbol, offset = int(m.group(1), 16), m.group(2), int(m.group(3) or '0', 16)
            if relocation:
                symbol, offset = relocation, 0
            elif function.start <= to < end:
                inside.append(to)
                return '<here>'
            elif offset >= max(syms.get(symbol, (0, 1, ''))[1], 1):
                return '<unnamed>'  # past the symbol's end: the nearest one says nothing
            if not offset:
                callee.append(fold(names[symbol]))
            return '<%s%s>' % (fold(names[symbol]), '+0x%x' % offset if offset else '')
        masked = TARGET.sub(mask, text)
        if relocation and not callee:
            masked += ' <%s>' % fold(names[relocation])
        masked = re.sub(r'-?0x[0-9a-f]+\(%rip\)', '(%rip)', masked)
        masked = re.sub(r'\[pc, #-?0x[0-9a-f]+\]', '[pc]', masked)
        masked = re.sub(r'(>.*) @ imm = #-?0x[0-9a-f]+$', r'\1', masked)
        masked = re.sub(r'^(adr \w+, )#?-?0x[0-9a-f]+$', r'\1<unnamed>', masked)
        word = re.match(r'\.word 0x([0-9a-f]+)$', masked)
        if word and low <= int(word.group(1), 16) < high:
            masked = '.word <address>'
        masked = mask_page(masked, pages)
        following = raw[k + 1][0] if k + 1 < len(raw) else end
        found.append(Instruction(
            address, following - address, text, masked, inside[0] if inside else None,
            callee[0] if callee and CALL.match(text.split(' ')[0]) else None))
    return found


def mask_page(text, pages):
    """`text` without the low bits it adds to a page of `pages`, the registers an `adrp`
    (AArch64) or `auipc` (RISC-V) last set, which this instruction brings up to date."""
    word, _, operands = text.partition(' ')
    into = operands.split(',')[0].strip()
    if word in ('adrp', 'auipc'):
        pages.add(into)
        return '%s %s, <page>' % (word, into)
    for page in pages:
        text = re.sub(r'^mv (\w+), %s$' % page, r'addi \1, %s, <low>' % page, text)  # 0 of them
        text = re.sub(r'(\b%s, )#?-?0x[0-9a-f]+' % page, r'\1<low>', text)
        text = re.sub(r'-?0x[0-9a-f]+(\(%s\))' % page, r'<low>\1', text)
    if not word.startswith(('st', 'cmp', 'cb', 'tb', 'sw', 'sd', 'sh', 'sb', 'b')):
        pages.discard(into)
    return text


def inlined(binary, code, fold):
    """{folded name: [bytes, places]} of what is inlined among the instructions `code`: a
    function's bytes hold those of what is inlined in it, and a place is a call in the source,
    apart for each copy of its caller. Empty without line tables."""
    if not code:
        return {}
    text = output(SYMBOLIZER, '--obj=' + binary, '--output-style=JSON', '--inlines',
                  text=''.join('0x%x\n' % i.address for i in code))
    found = {}
    for instruction, line in zip(code, filter(None, text.splitlines())):
        frames = json.loads(line).get('Symbol', [])
        seen = set()
        for k, frame in enumerate(frames[:-1]):  # the last is the function itself
            name = fold(frame['FunctionName'])
            entry = found.setdefault(name, [0, set()])
            if name not in seen:  # a recursive one counts once
                entry[0] += instruction.size
                seen.add(name)
            entry[1].add(tuple((f['FunctionName'], f['Line'], f['Column'])
                               for f in frames[k + 1:]))
    return {name: [size, len(places)] for name, (size, places) in found.items()}


def compare(before, after):
    """(the diff's groups of opcodes, instructions that are the same, branches among those that
    go to another instruction than before)."""
    matcher = difflib.SequenceMatcher(None, [i.masked for i in before],
                                      [i.masked for i in after], autojunk=False)
    pair = {}
    for a, b, n in matcher.get_matching_blocks():
        pair.update({before[a + k].address: after[b + k].address for k in range(n)})
    at = {i.address: i for i in after}
    moved = sum(1 for i in before if i.address in pair and i.target in pair and
                pair[i.target] != at[pair[i.address]].target)
    return list(matcher.get_grouped_opcodes(2)), len(pair), moved


def diff_lines(before, after, groups):
    """The diff's lines: the offset in its function, then the instruction, masked."""
    start = [code[0].address if code else 0 for code in (before, after)]
    for group in groups:
        yield '@@ before +0x%x, after +0x%x' % tuple(
            code[min(group[0][k], len(code) - 1)].address - first if code else 0
            for code, first, k in ((before, start[0], 1), (after, start[1], 3)))
        for tag, a, a_end, b, b_end in group:
            if tag == 'equal':
                yield from ('   %5x  %s' % (i.address - start[1], i.masked)
                            for i in after[b:b_end])
                continue
            yield from (' - %5x  %s' % (i.address - start[0], i.masked)
                        for i in before[a:a_end])
            yield from (' + %5x  %s' % (i.address - start[1], i.masked) for i in after[b:b_end])


def changed_counts(before, after):
    """[(name, before, after)] of two {name: value} that differ, by name."""
    return [(n, before.get(n), after.get(n)) for n in sorted(set(before) | set(after))
            if before.get(n) != after.get(n)]


def is_object(binary):
    """Whether `binary` is an object file: its functions share addresses (each section's
    begin at 0), so the line tables cannot be asked by address."""
    with open(binary, 'rb') as f:
        head = f.read(18)
    return head[:4] == b'\x7fELF' and head[16:18] in (b'\x01\0', b'\0\x01')


def listings(binary, functions, room=60000):
    """{symbol: objdump's listing of it} of `functions`, in as few runs as arguments of
    `room` bytes allow. One it does not find by its name is listed by its address, except in
    an object file, whose sections all begin at 0."""
    symbols_left = sorted(f.symbol for f in functions)
    found = {}
    while symbols_left:
        some = [symbols_left.pop()]
        while symbols_left and sum(map(len, some)) + len(some) < room:
            some.append(symbols_left.pop())
        text = output(OBJDUMP, '-d', '-r', '--no-show-raw-insn',
                      '--disassemble-symbols=' + ','.join(some), binary)
        body = ''
        for part in reversed(re.split(r'\n(?=[0-9a-f]+ <)', text)[1:]):
            # Two names of one address asked together are two headers, then the body.
            body = part if '\t' in part else part + '\n' + body
            found[re.match(r'[0-9a-f]+ <(.*)>:', part).group(1)] = body
    for f in functions:
        if f.symbol not in found:
            found[f.symbol] = '' if is_object(binary) else output(
                OBJDUMP, '-d', '-r', '--no-show-raw-insn', '--start-address=%d' % f.start,
                '--stop-address=%d' % (f.start + f.size), binary)
    return found


def show(a, b, pattern, fold, keep, lines=60, most=4, out=print):
    """Prints what changed in the functions of the builds `a` and `b` that `pattern` matches:
    at most `most` functions and `lines` lines of each one's diff; objdump's listings, whole,
    go to files in `keep`. False when it matches none."""
    rx = re.compile(pattern)
    syms = [symbols(a), symbols(b)]
    demangled(set(syms[0]) | set(syms[1]))
    pairs = paired(*(matching(s, rx, fold) for s in syms), fold)
    if not pairs:
        out('disasm: %r matches no function' % pattern)
        return False
    listing = [listings(binary, [p[k] for p in pairs if p[k]])
               for k, binary in enumerate((a, b))]
    same = shown = 0
    unread = []
    for functions in pairs:
        if shown == most:
            out('disasm: %r matches %d functions: those after the first %d that differ are '
                'not compared' % (pattern, len(pairs), most))
            break
        texts = [side[f.symbol] if f else '' for side, f in zip(listing, functions)]
        codes = [instructions(text, f, s, fold) if f else []
                 for text, f, s in zip(texts, functions, syms)]
        if any(f and not code for f, code in zip(functions, codes)):
            unread.append((functions[1] or functions[0]).symbol)
            continue
        groups, kept, moved = compare(*codes)
        if not groups and not moved:
            same += 1
            continue
        shown += 1
        names = [fold(f.name)[:200] for f in functions if f]
        out('\ndisasm: %s: %d -> %d bytes, %d -> %d instructions, %d the same%s' % (
            names[-1], *map(size, functions), *map(len, codes), kept,
            ' (%d of them branch elsewhere)' % moved if moved else ''))
        if names[0] != names[-1]:
            out('  was %s' % names[0])
        calls = [collections.Counter(i.callee for i in code if i.callee) for code in codes]
        for callee, was, now in changed_counts(*calls):
            out('  calls %s: %d -> %d' % (callee[:150], was or 0, now or 0))
        if None not in functions and not is_object(a) and not is_object(b):
            show_inlined([inlined(binary, code, fold)
                          for binary, code in zip((a, b), codes)], out)
        text = list(diff_lines(*codes, groups))
        for line in text[:lines]:
            out('  ' + line[:160])
        os.makedirs(keep, exist_ok=True)
        paths = [os.path.join(keep, 'disasm-%d-%s.s' % (shown, side))
                 for side in ('before', 'after')]
        for path, whole in zip(paths, texts):
            with open(path, 'w', encoding='utf-8') as f:
                f.write(whole)
        more = '%d more lines (--lines N); ' % (len(text) - lines) if len(text) > lines else ''
        out('  (%swhole listings: %s)' % (more, ' '.join(map(os.path.relpath, paths))))
    if unread:
        out('disasm: %d function(s) not compared, objdump lists no instructions for them: %s'
            % (len(unread), ' '.join(unread)[:300]))
    if same:
        out('disasm: %d matching function(s) with the same instructions' % same)
    return True


def size(function):
    return function.size if function else 0


def paired(before, after, fold):
    """[(before's Function, after's)] of two {C++ name: Function}, the largest change of size
    first; None for a side without it. A function whose parameters or template arguments
    changed has another name: it goes with the only other one that has its name without them."""
    pairs = [(before[n], after[n]) for n in set(before) & set(after)]
    sides = []
    for one, other in ((before, after), (after, before)):
        by_short = collections.defaultdict(list)
        for name in sorted(set(one) - set(other)):
            by_short[without_parameters(fold(name))].append(one[name])
        sides.append(by_short)
    for short in set(sides[0]) | set(sides[1]):
        was, now = (side.get(short, []) for side in sides)
        if len(was) == len(now) == 1:
            pairs.append((was[0], now[0]))
        else:
            pairs += [(f, None) for f in was] + [(None, f) for f in now]
    return sorted(pairs, key=lambda p: (-abs(size(p[1]) - size(p[0])), (p[1] or p[0]).name))


def without_parameters(name):
    """`name` up to its parameters; a `[clone .cold]` after them stays."""
    head, bracket, clone = name.partition(' [clone ')
    head = re.sub(r'\((?!anonymous|\)\()(?<!operator\().*', '', head)
    return head + bracket + clone


def show_inlined(found, out, most=12):
    """Prints what is inlined with other bytes or in other places, the largest change first."""
    def grown(row):
        return (row[2] or [0, 0])[0] - (row[1] or [0, 0])[0]
    rows = sorted(changed_counts(*found), key=lambda r: (-abs(grown(r)), r[0]))
    for name, was, now in rows[:most]:
        out('  inlined %s: %d -> %d bytes in %d -> %d place(s)' % (
            name[:150], *[x for pair in zip(was or (0, 0), now or (0, 0)) for x in pair]))
    if len(rows) > most:
        out('  (%d more inlined functions changed)' % (len(rows) - most))
