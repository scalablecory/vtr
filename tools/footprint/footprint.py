#!/usr/bin/env python3
"""Footprint tooling (design/pay-for-use.md).

  footprint.py report BINARY...                  section sizes per binary
  footprint.py check BINARY [--forbid REGEX]... [--require REGEX]... [--no-init-array]
                     [--atomics-only-in REGEX]... [--max-size REGEX=BYTES]...
                     [--alias NAME=TARGET]... [--max-text [REGEX=]BYTES]...
                     [--no-larger REGEX REFERENCE]...
                                                 symbol checks, atomic instructions only in
                                                 the named functions, the summed size of
                                                 the symbols a REGEX matches at most BYTES
                                                 or at most REFERENCE's (a copy of their
                                                 body), NAME at TARGET's address (a weak
                                                 alias nothing replaced), and the image's
                                                 .text (or the code a REGEX matches) at
                                                 most BYTES; exits 1 on violation, 2 without
                                                 a rule (BINARY may be an object file)
  footprint.py diff A B                          symbols present in one binary only
  footprint.py diff A B --symbols [--top N] [--ignore REGEX] [--same] [--all]
                                                 per-symbol size delta of two builds of one
                                                 program, names demangled and template
                                                 arguments folded; a line of section sizes
                                                 (.text, .rodata, .data, .bss, each with
                                                 its subsections: before -> after
                                                 (delta)), the totals, then the N
                                                 largest changes; a change of zero bytes
                                                 (a size-0 label renamed) is counted, not
                                                 listed, unless --all; --same exits 1 when
                                                 any name differs, those included (a
                                                 header split's check)
  footprint.py diff --symbols [--base REV] TARGET[,TARGET...] [-p PRESET[,PRESET...]]
                    [--workdir DIR] [--same] ... the same for each TARGET and PRESET built at
                                                 REV and built here, then a sections line
                                                 for each when there are several. Default
                                                 REV: the merge base with main (the later of
                                                 main's and origin/main's); a [note] says
                                                 when another REV counts main's changes. A
                                                 base is built cold, in a git worktree under
                                                 DIR (removed after): a medium-load step,
                                                 once, for it is kept in build/bases, for
                                                 the three revisions used last. Exits 2 when
                                                 a build fails
  footprint.py diff --symbols --patch FILE [--base REV] TARGET[,TARGET...] ...
                                                 what a change that is only being tried
                                                 costs: each TARGET at REV (HEAD) against the
                                                 same with FILE (`git diff > FILE`) applied,
                                                 both built in temporary worktrees; nothing
                                                 here is edited or built, and what is not
                                                 committed here is in neither
  footprint.py diff --symbols ... --match REGEX  totals and changes of the names REGEX finds
                                                 alone (demangled, with their template
                                                 arguments). Exits 2 when it finds none
  footprint.py diff --symbols ... --by-function  a coroutine's body, start and clean-up as one
                                                 line, and what bodies, starts, clean-ups,
                                                 other functions and data take in all
                                                 (by_function.py)
  footprint.py diff --symbols ... --by-component
                                                 also the difference summed for each component,
                                                 by the namespace of each symbol's own name
                                                 (by_component.py)
  footprint.py diff --symbols ... --disasm REGEX [--lines N]
                                                 also what changed in the functions REGEX
                                                 matches (`full_client::handle`: template
                                                 arguments may be left out): the calls and
                                                 what is inlined, with its bytes and places,
                                                 then the first N lines (60) of the
                                                 instructions' diff, addresses masked;
                                                 whole listings in build/disasm/. Exits 2
                                                 when it matches none (disasm_diff.py)
  footprint.py diff --symbols ... --part NAME=REGEX [--part ...]
                                                 also a line for each part: the bytes of the
                                                 symbols that REGEX finds and no part before
                                                 it did, and of the rest. With A B, two
                                                 images: what one costs over the other
  footprint.py repeats BINARY [--top N]          the names that occur more than once when
                                                 template arguments are left out: bytes in
                                                 all, how many, the largest; those that one
                                                 shared body could save most first
  footprint.py probe BINARY REGEX... [--top N]   per REGEX, the symbols it matches in an
                                                 existing image (as check's patterns
                                                 search), their bytes and the N largest;
                                                 exits 1 when one matches nothing (a
                                                 --require that would be vacuous). Builds
                                                 nothing: probe before writing a gate
  footprint.py consumer BINARY --component C --manifest M
                                                 a library's minimal consumer (its example)
                                                 links nothing from libraries outside C's
                                                 dependency closure; exits 1 on violation
"""
import argparse
import functools
import json
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_at  # noqa: E402  a past revision's binaries
import by_component  # noqa: E402  whose namespace a symbol is in
import by_function  # noqa: E402  a coroutine's pieces as one
import disasm_diff  # noqa: E402  what changed inside a function
import merge_base  # noqa: E402  what a branch is compared with
import once  # noqa: E402  an option given twice

NM = 'llvm-nm-20'
SIZE = 'llvm-size-20'
READELF = 'llvm-readelf-20'


def symbols(binary):
    out = subprocess.run([NM, '-C', '--defined-only', binary], capture_output=True, text=True,
                         check=True).stdout
    syms = []
    for line in out.splitlines():
        parts = line.split(' ', 2)
        if len(parts) == 3:
            syms.append((parts[1], parts[2]))
    return syms


def sections(binary):
    out = subprocess.run([SIZE, '-A', binary], capture_output=True, text=True, check=True).stdout
    res = {}
    for line in out.splitlines()[2:]:
        parts = line.split()
        if len(parts) >= 2 and parts[0].startswith('.') and not parts[0].startswith('.debug'):
            res[parts[0]] = int(parts[1])
    return res


def report(binaries):
    for b in binaries:
        s = sections(b)
        text = s.get('.text', 0)
        ro = sum(v for k, v in s.items() if k.startswith('.rodata'))
        data = s.get('.data', 0) + s.get('.data.rel.ro', 0)
        bss = s.get('.bss', 0)
        print('%-60s text %8d  rodata %8d  data %8d  bss %8d' % (b, text, ro, data, bss))


OBJDUMP = 'llvm-objdump-20'
# Atomic read-modify-write instructions: x86 (a lock prefix, xchg with memory, cmpxchg),
# Arm exclusives and LSE atomics, RISC-V's A extension (amo*, lr.w, sc.w).
ATOMIC_INSN = re.compile(r'^(lock\b|xchg|cmpxchg|ldrex|strex|ldaex|stlex|ldx|stx|ldax|stlx|'
                         r'cas|ldadd|ldclr|ldeor|ldset|swp|amo|(lr|sc)\.[wd]\b)')
# What -moutline-atomics, the default for Linux on Arm, calls instead of them: a function of the
# compiler's runtime. An object names it in the call's relocation, a linked program in the call.
OUTLINED = r'__aarch64_(?:cas|swp|ldadd|ldclr|ldeor|ldset)\d+_\w+'
OUTLINED_CALL = re.compile(r'R_AARCH64_(?:CALL|JUMP)26\t%s$|\tbl?\t.*<%s>$' % (OUTLINED, OUTLINED))


def atomic_functions(binary):
    """The functions holding an atomic instruction or a call that stands for one, with how many
    each has. The runtime's functions behind those calls are left out: their callers count."""
    out = subprocess.run([OBJDUMP, '-d', '-r', '-C', '--no-show-raw-insn', binary],
                         capture_output=True, text=True, check=True).stdout
    found = {}
    fn = None
    for line in out.splitlines():
        m = re.match(r'^[0-9a-f]+ <(.*)>:$', line)
        if m:
            if not m.group(1).startswith('.L'):  # a RISC-V object keeps its branch labels
                fn = m.group(1)
            if re.fullmatch(OUTLINED, m.group(1)):
                fn = None
            continue
        if fn and OUTLINED_CALL.search(line):
            found[fn] = found.get(fn, 0) + 1
            continue
        parts = line.split('\t')
        if fn and len(parts) >= 2 and ATOMIC_INSN.match(parts[1].strip()):
            found[fn] = found.get(fn, 0) + 1
    return found


def sized_symbols(binary, types=None):
    """[(name, size)] of the defined symbols nm gives a size; `types`: as parse_sized."""
    return parse_sized(subprocess.run([NM, '-C', '-S', '--defined-only', binary],
                                      capture_output=True, text=True, check=True).stdout, types)


CODE_TYPES = frozenset('tTwW')  # nm's types of code symbols (local, global, weak)


def parse_sized(listing, types=None):
    """[(name, size)] of `nm -C -S` output: address, size, type, name (which may hold
    spaces); a line without a size is left out, and with `types`, one whose type is not
    in it (CODE_TYPES: code only)."""
    syms = []
    for line in listing.splitlines():
        parts = line.split(' ', 3)
        if len(parts) == 4 and (types is None or parts[2] in types):
            syms.append((parts[3], int(parts[1], 16)))
    return syms


def size_violations(syms, limits):
    """Messages for each `REGEX=BYTES` limit the matching symbols' summed size exceeds,
    or that no symbol matches (a vacuous limit)."""
    out = []
    for limit in limits:
        pattern, _, budget = limit.rpartition('=')
        rx = re.compile(pattern)
        hits = [(n, s) for n, s in syms if rx.search(n)]
        total = sum(s for _, s in hits)
        if not hits:
            out.append('no symbol matching %r (check is vacuous)' % pattern)
        elif total > int(budget):
            out.append('symbols matching %r take %d bytes, over the %s-byte limit: %s' %
                       (pattern, total, budget, ', '.join(n for n, _ in hits[:3])))
    return out


def larger_violations(syms, pairs):
    """Messages for each (REGEX, REFERENCE) pair whose matching symbols take more bytes in
    all than the symbols REFERENCE matches (code grown past a copy of its body kept as the
    reference), or where either matches no symbol (a vacuous check). A name listed twice
    counts once: GCC emits a constrained template's function under two manglings (with and
    without its constraints), which demangle alike."""
    out = []
    for pattern, reference in pairs:
        rx, ref = re.compile(pattern), re.compile(reference)
        hits = sorted({(n, s) for n, s in syms if rx.search(n)})
        refs = sorted({(n, s) for n, s in syms if ref.search(n)})
        if not hits or not refs:
            out.append('no symbol matching %r or %r (check is vacuous)' % (pattern, reference))
            continue
        total, budget = sum(s for _, s in hits), sum(s for _, s in refs)
        if total > budget:
            out.append('symbols matching %r take %d bytes, more than the %d of %r: %s' %
                       (pattern, total, budget, reference, ', '.join(n for n, _ in hits[:3])))
    return out


def text_size(sections_found):
    """The bytes of code: every `.text` section (`.text`, `.text.*`)."""
    return sum(v for k, v in sections_found.items() if k == '.text' or k.startswith('.text.'))


def text_violations(text_bytes, code_syms, limits):
    """Messages for each `--max-text` limit exceeded: `BYTES` bounds the image's code
    (`text_bytes`), `REGEX=BYTES` the summed size of the code symbols (`code_syms`) REGEX
    matches, as `--max-size` does for every symbol. A program that grows by a shared
    header's change fails here, not only one that links a forbidden name."""
    out = []
    for limit in limits:
        if not re.fullmatch(r'\d+', limit):
            out += ['code: ' + m for m in size_violations(code_syms, [limit])]
        elif text_bytes > int(limit):
            out.append('.text is %d bytes, over the %s-byte limit (%+d)' % (
                text_bytes, limit, text_bytes - int(limit)))
    return out


def parse_addresses(listing):
    """{name: address} of `nm` output (address, type, name); an undefined symbol (no
    address) is left out."""
    found = {}
    for line in listing.splitlines():
        parts = line.split(' ', 2)
        if len(parts) == 3 and parts[0]:
            found[parts[2]] = int(parts[0], 16)
    return found


def alias_violations(addresses, aliases):
    """Messages for each `NAME=TARGET` whose NAME is not defined at TARGET's address (a
    weak alias some code may replace: an image that does not replace it has no code of its
    own for it), or where either is missing (a vacuous check)."""
    out = []
    for alias in aliases:
        name, _, target = alias.partition('=')
        if name not in addresses or target not in addresses:
            out.append('no symbol %r or %r (check is vacuous)' % (name, target))
        elif addresses[name] != addresses[target]:
            out.append('%s is not an alias of %s: code of its own at %#x' %
                       (name, target, addresses[name]))
    return out


def check(binary, forbid, require, no_init_array, atomics_only_in=(), max_size=(), alias=(),
          max_text=(), no_larger=()):
    syms = symbols(binary)
    bad = 0
    if no_larger:
        for message in larger_violations(sized_symbols(binary), no_larger):
            bad += 1
            print('footprint: %s: %s' % (binary, message))
    if max_text:
        listing = subprocess.run([NM, '-C', '-S', '--defined-only', binary],
                                 capture_output=True, text=True, check=True).stdout
        for message in text_violations(text_size(sections(binary)),
                                       parse_sized(listing, CODE_TYPES), max_text):
            bad += 1
            print('footprint: %s: %s' % (binary, message))
    if alias:
        listing = subprocess.run([NM, '--defined-only', binary], capture_output=True, text=True,
                                 check=True).stdout
        for message in alias_violations(parse_addresses(listing), alias):
            bad += 1
            print('footprint: %s: %s' % (binary, message))
    if max_size:
        for message in size_violations(sized_symbols(binary), max_size):
            bad += 1
            print('footprint: %s: %s' % (binary, message))
    if atomics_only_in:
        allowed = [re.compile(p) for p in atomics_only_in]
        found = atomic_functions(binary)
        if not found:
            bad += 1
            print('footprint: %s has no atomic instruction at all (check is vacuous)' % binary)
        stray = sorted(f for f in found if not any(rx.search(f) for rx in allowed))
        if stray:
            bad += 1
            print('footprint: %s has atomic instructions outside %r, in:' %
                  (binary, list(atomics_only_in)))
            for f in stray[:8]:
                print('    %d in %s' % (found[f], f[:160]))
    for pat in forbid:
        rx = re.compile(pat)
        hits = [n for _, n in syms if rx.search(n)]
        if hits:
            bad += 1
            print('footprint: %s links forbidden symbols matching %r, e.g.:' % (binary, pat))
            for h in hits[:5]:
                print('    ' + h)
    for pat in require:
        rx = re.compile(pat)
        if not any(rx.search(n) for _, n in syms):
            bad += 1
            print('footprint: %s has no symbol matching %r (check is vacuous)' % (binary, pat))
    if no_init_array:
        s = sections(binary)
        if s.get('.init_array', 0):
            bad += 1
            print('footprint: %s has a non-empty .init_array (%d bytes)' %
                  (binary, s['.init_array']))
    print('footprint: %s: %s' % (binary, 'ok' if not bad else '%d violation(s)' % bad))
    return 1 if bad else 0


def parse_listing(listing):
    """[(name, size, nm type)] of `nm -C -S --defined-only` output; a symbol nm gives no
    size has size 0."""
    out = []
    for line in listing.splitlines():
        words = line.split(' ', 3)
        if len(words) == 4 and re.fullmatch(r'[0-9a-fA-F]+', words[1]) and len(words[2]) == 1:
            out.append((words[3], int(words[1], 16), words[2]))
            continue
        words = line.split(' ', 2)
        if len(words) == 3 and len(words[1]) == 1:
            out.append((words[2], 0, words[1]))
    return out


def probe_lines(syms, patterns, top=5):
    """Lines saying, per pattern, how many of `syms` ((name, size, type)) it matches (as
    --forbid, --require, --max-size and --max-text search: anywhere in the demangled name),
    their bytes in all, and the `top` largest; 'matches nothing' where a --require or a
    limit would be vacuous."""
    out = []
    for pattern in patterns:
        rx = re.compile(pattern)
        found = sorted({s for s in syms if rx.search(s[0])}, key=lambda s: (-s[1], s[0]))
        if not found:
            out.append('probe %r: matches nothing (a --require or a limit on it is vacuous)'
                       % pattern)
            continue
        code = sum(s for _, s, t in found if t in CODE_TYPES)
        out.append('probe %r: %d symbol%s, %d bytes (%d of code)' % (
            pattern, len(found), '' if len(found) == 1 else 's', sum(s for _, s, _ in found),
            code))
        out += ['    %6d %s %s' % (s, t, n[:160]) for n, s, t in found[:top]]
        if len(found) > top:
            out.append('    (%d more)' % (len(found) - top))
    return out


def probe(binary, patterns, top=5):
    """`probe BINARY REGEX...`: which symbols a gate's patterns would match in an existing
    image or object, before the gate is written (12g (f) self-review: two required patterns
    matched nothing). Builds nothing. 1 when a pattern matches nothing."""
    listing = subprocess.run([NM, '-C', '-S', '--defined-only', binary], capture_output=True,
                             text=True, check=True).stdout
    lines = probe_lines(parse_listing(listing), patterns, top)
    for line in lines:
        print(line)
    return 1 if any(': matches nothing' in line for line in lines) else 0


# Each component's symbol namespace is derived from its headers (tools/registry.py); only
# the exceptions are listed, in cmake/registry.json: implementations that share their
# contract's namespace (SHARED) and components a gate cannot tell apart by symbol, in the
# root namespace or the build's own tools (UNTRACKED).
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import registry  # noqa: E402

SHARED = registry.SHARED
UNTRACKED = registry.UNTRACKED


def unclassified(entries, namespaces):
    """Manifest components with no namespace of their own and in neither exception list.
    One left out is never forbidden, so a consumer gate silently passes when it links it
    (ntp, core-cache, machine and topology were, until the 2026-12-09 review)."""
    return sorted(c['name'] for c in entries if c['name'] not in namespaces and
                  c['name'] not in SHARED and c['name'] not in UNTRACKED)


def consumer(binary, component, manifest, extra):
    entries = json.load(open(manifest))
    comps = {c['name']: c for c in entries}
    NAMESPACES = registry.namespaces(entries)
    missing = unclassified(entries, NAMESPACES)
    if missing:
        print('footprint: components that open no vtr:: namespace and are not listed as '
              'shared or untracked in cmake/registry.json: ' + ', '.join(missing))
        return 1
    closure, todo = set(), [component] + list(extra)
    while todo:
        c = todo.pop()
        if c in closure:
            continue
        if c not in comps:
            print('footprint: %s is not in the build manifest %s' % (c, manifest))
            return 1
        closure.add(c)
        todo.extend(comps[c]['deps'])
    closure |= {SHARED[c] for c in closure if c in SHARED}
    forbid = [rx for name, rx in NAMESPACES.items() if name not in closure]
    print('footprint: %s is a consumer of %s (closure: %s)' % (binary, component,
                                                              ', '.join(sorted(closure))))
    return check(binary, forbid, [], False)


def diff(a, b):
    sa = {n for _, n in symbols(a)}
    sb = {n for _, n in symbols(b)}
    for n in sorted(sa - sb):
        print('- ' + n)
    for n in sorted(sb - sa):
        print('+ ' + n)


def fold(name):
    """`name` with each outermost template argument list emptied (`f<a<b>, c>(int)` is
    `f<>(int)`): a type's 200-character instantiation reads as its template, and the
    instantiations of one template add up. `operator<`, `operator<<` and `operator<=>`
    keep their `<`."""
    out, depth, k = [], 0, 0
    while k < len(name):
        ch = name[k]
        op = re.match(r'operator(<=>|<<=|<<|<=|<|>>=|>>|>=|>|->)', name[k:])
        if op and depth == 0:
            out.append(op.group(0))
            k += op.end()
            continue
        if ch == '<':
            if depth == 0:
                out.append('<')
            depth += 1
        elif ch == '>' and depth:
            depth -= 1
            if depth == 0:
                out.append('>')
        elif depth == 0:
            out.append(ch)
        k += 1
    return ''.join(out)


def folded_sizes(syms, ignore=None, match=None):
    """{folded name: [bytes, count]} of [(name, size)]; names matching `ignore` left out,
    and those that `match` does not find."""
    rx = re.compile(ignore) if ignore else None
    only = re.compile(match) if match else None
    found = {}
    for name, size in syms:
        if rx and rx.search(name) or only and not only.search(name):
            continue
        entry = found.setdefault(fold(name), [0, 0])
        entry[0] += size
        entry[1] += 1
    return found


def size_delta(before, after):
    """[(delta, before bytes, after bytes, name, before count, after count)] of the folded
    names whose size or count differs, the largest change first."""
    rows = []
    for name in set(before) | set(after):
        b, a = before.get(name, [0, 0]), after.get(name, [0, 0])
        if b != a:
            rows.append((a[0] - b[0], b[0], a[0], name, b[1], a[1]))
    return sorted(rows, key=lambda r: (-abs(r[0]), r[3]))


SECTION_GROUPS = ('.text', '.rodata', '.data', '.bss')


def section_groups(found):
    """{group: bytes} of `sections()`' result for each of SECTION_GROUPS: the section and
    its `.NAME.*` subsections (an object built with -ffunction-sections has a `.text.f`
    per function; `.data` holds `.data.rel.ro`)."""
    return {g: sum(v for k, v in found.items() if k == g or k.startswith(g + '.'))
            for g in SECTION_GROUPS}


def section_line(a, b):
    """One line of section sizes of two builds of one program: each group's bytes before
    and after and its change (a symbol diff alone missed a .text change in padding and
    unnamed code; 12g (e) self-review)."""
    before, after = section_groups(sections(a)), section_groups(sections(b))
    return 'sections: ' + ', '.join('%s %d -> %d (%+d)' % (g, before[g], after[g],
                                                            after[g] - before[g])
                                    for g in SECTION_GROUPS)


def function_diff(a, b, top=20, ignore=None, out=print, show_all=False, match=None):
    """symbol_diff with a coroutine's pieces as one line, and the bytes of each kind of piece
    (by_function.py)."""
    out(section_line(a, b))
    before, after = (by_function.folded(
        by_function.functions(sized_symbols(x), {n for n, _ in sized_symbols(x, CODE_TYPES)}),
        fold, ignore, match) for x in (a, b))
    if match and not before and not after:
        out('functions: --match %r finds none in either build' % match)
        return None
    return by_function.show(before, after, top, out, show_all)


def symbol_diff(a, b, top=20, ignore=None, out=print, show_all=False, match=None):
    """Prints the per-symbol size delta of two builds of one program (names demangled and
    folded): the section sizes, the totals, then the `top` largest changes. A change of
    zero bytes (only a name's count differs: `GCC_except_tableN` labels of size 0 renamed,
    86 of them in one diff; 12g host review fixes self-review) is counted, not listed,
    unless `show_all`. With `match`, totals and changes are those of the names it finds.
    Returns every changed row, the hidden ones too (`--same`); None when `match` finds no
    name in either build."""
    out(section_line(a, b))
    before = folded_sizes(sized_symbols(a), ignore, match)
    after = folded_sizes(sized_symbols(b), ignore, match)
    if match and not before and not after:
        out('symbols: --match %r finds none in either build' % match)
        return None
    rows = size_delta(before, after)
    total_b = sum(v[0] for v in before.values())
    total_a = sum(v[0] for v in after.values())
    out('symbols%s: %d -> %d bytes (%+d) in %d -> %d names; %d names differ' % (
        ' matching %r' % match if match else '', total_b, total_a, total_a - total_b,
        len(before), len(after), len(rows)))
    shown = rows if show_all else [r for r in rows if r[0] != 0]
    for delta, sb, sa, name, cb, ca in shown[:top]:
        count = '' if cb == ca else ' (x%d -> x%d)' % (cb, ca)
        out('%+8d %8d -> %-8d %s%s' % (delta, sb, sa, name[:150], count))
    if len(shown) > top:
        out('(%d more; --top N)' % (len(shown) - top))
    if len(shown) < len(rows):
        out('(%d zero-byte change(s) not listed: only a count differs; --all lists them)'
            % (len(rows) - len(shown)))
    return rows


def part(text):
    """(name, compiled REGEX) of --part's NAME=REGEX."""
    name, eq, regex = text.partition('=')
    if not eq or not name:
        raise argparse.ArgumentTypeError('%r is not NAME=REGEX' % text)
    try:
        return name, re.compile(regex)
    except re.error as e:
        raise argparse.ArgumentTypeError('%r is no regular expression: %s' % (regex, e))


def part_lines(before, after, parts):
    """What each of `parts`, [(name, regex)], takes in two binaries' [(symbol, bytes)], and the
    rest; a symbol belongs to the first that finds it."""
    names = [name for name, _ in parts] + ['the rest']
    sums = {name: [0, 0, 0, 0] for name in names}  # bytes and symbols, before and after
    for side, syms in enumerate((before, after)):
        for symbol, size in syms:
            found = sums[next((n for n, rx in parts if rx.search(symbol)), 'the rest')]
            found[side] += size
            found[2 + side] += 1
    return ['part %-20s %+8d %8d -> %-8d %s' % (n, a - b, b, a, 'in %d -> %d symbols' % (cb, ca)
                                                if cb or ca else 'matches nothing')
            for n, (b, a, cb, ca) in sums.items()]


def with_parts(compare, parts, a, b, *more, **options):
    """`compare`, symbol_diff or function_diff, and then a line for each of `parts`."""
    rows = compare(a, b, *more, **options)
    if rows is not None:
        print('\n'.join(part_lines(sized_symbols(a), sized_symbols(b), parts)))
    return rows


def with_components(compare, a, b, top=20, ignore=None, match=None, **options):
    """`compare`, and then a line for each component whose symbols changed (by_component.py), of
    the names that `ignore` and `match` leave."""
    rows = compare(a, b, top, ignore, match=match, **options)
    if rows is not None:
        before, after = ([(name, size) for name, size in sized_symbols(x) if not (
            ignore and re.search(ignore, name) or match and not re.search(match, name))]
            for x in (a, b))
        print('\n'.join(by_component.lines(before, after, by_component.owners(registry), fold)))
    return rows


def repeat_lines(syms, top=20):
    """The names that `syms`, [(name, bytes)], hold more than once when template arguments are
    left out, the most bytes beyond the largest first: that much one shared body could save."""
    groups = {}
    for name, size in syms:
        groups.setdefault(fold(name), []).append(size)
    rows = sorted(((sum(s) - max(s), sum(s), len(s), max(s), n) for n, s in groups.items()
                   if len(s) > 1 and sum(s)), key=lambda r: (-r[0], r[4]))
    lines = ['%d names occur more than once: %d bytes, %d of them beyond the largest of each' % (
        len(rows), sum(r[1] for r in rows), sum(r[0] for r in rows))]
    lines += ['%8d  x%-4d largest %-7d %s' % (total, count, largest, name[:150])
              for _, total, count, largest, name in rows[:top]]
    return lines + (['(%d more; --top N)' % (len(rows) - top)] if len(rows) > top else [])


ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def build_target(tree, target, preset):
    """Builds `target` of `preset` in the checkout `tree` with its own tools/check.py, which
    says whether anything was built. Returns the built file, or None when the build fails."""
    p = subprocess.run([sys.executable, os.path.join(tree, 'tools', 'check.py'), 'build', '-p',
                        preset, target], cwd=tree, capture_output=True, text=True)
    print((p.stdout + p.stderr).rstrip(), flush=True)
    if p.returncode != 0:
        return None
    path = build_at.built_file(os.path.join(tree, 'build', preset), target)
    return path if os.path.exists(path) else None


def base_files(sha, targets, preset, workdir, root):
    """{target: the directory with its files at the commit `sha`} (build_at.cached), or None
    when they do not build, saying which were built now and which were kept."""
    import check as check_py  # here: most of this tool's callers are tests of one binary
    print('footprint: base %s, %s: %s, built now unless kept' % (
        sha[:12], preset, ', '.join(targets)), flush=True)
    try:
        dirs, built = build_at.cached(check_py, sha, preset, targets, root, workdir)
    except build_at.Failed as e:
        log = ['log: %s' % e.log] if e.log else []
        print('footprint: ' + '\n  '.join([e.why, *e.excerpt, *log]))
        return None
    for name, some in (('built', built), ('kept', [t for t in targets if t not in built])):
        if some:
            print('footprint: base %s, %s: %s %s' % (sha[:12], preset, name, ', '.join(some)))
    return dirs


def patched_files(tree, sha, targets, preset, out, root):
    """{target: its file} built in `tree`, a worktree of the commit `sha` with a patch, and
    copied into `out`; {} when it does not build, which is said."""
    import check as check_py  # here, as in base_files
    out = os.path.join(out, preset)
    os.makedirs(out)
    print('footprint: with the patch, %s: building %s' % (preset, ', '.join(targets)), flush=True)
    try:
        build_at.in_worktree(check_py, sha, preset, targets, out, tree)
    except build_at.Failed as e:
        build_at.keep_log(e, root, 'patch-')
        print('footprint: ' + '\n  '.join(['with the patch it does not build', *e.excerpt] + (
            ['log: ' + e.log] if e.log else [])))
        return {}
    return {t: os.path.join(out, os.path.basename(build_at.built_file(
        os.path.join(tree, 'build', preset), t))) for t in targets}


def patch_diff(patch, rev, targets, presets, workdir=None, root=ROOT, **more):
    """base_diff of what the file `patch` costs: each target built at `rev` (None: HEAD) against
    the same with the patch, in a temporary worktree, so nothing here is edited or built."""
    if build_at.git(root, 'status', '--porcelain', '-uno').stdout.strip():
        print('footprint: [note] what is not committed here is in neither program')
    try:
        with build_at.patched(rev or 'HEAD', patch, root, workdir) as (sha, tree), \
                tempfile.TemporaryDirectory(prefix='vtr-patched-') as out:
            return base_diff(sha, targets, presets, workdir, root=root, **more, heads=lambda p:
                             patched_files(tree, sha, targets, p, out, root))
    except build_at.Failed as e:
        print('footprint: ' + '\n  '.join([e.why, *e.excerpt]))
        return None


def base_diff(rev, targets, presets, workdir=None, top=20, ignore=None, root=ROOT,
              show_all=False, disasm=None, match=None, compare=None, heads=None):
    """symbol_diff, or `compare`, of each target and preset built at `rev` (None: the merge base
    with main; a base is built once and kept, in a temporary git worktree in `workdir`, made when
    it does not exist) against the target built in `root`. Returns the changed rows of all, or
    None when a build failed; the other diffs are still shown. `disasm(BASE, HEAD, NAME)`,
    when given, prints more of each and says whether it found anything: None too when it
    found nothing in any, or `match` no name in any. What was compared is recorded, for
    `check.py precheck` (tools/footprint_due.py). `heads(PRESET)`, when given ({target: file}),
    makes the programs that are compared with the base, in place of a build in `root`, and
    `rev` is then a commit id; nothing is recorded, for they are not of this tree."""
    import footprint_due  # here, as check in base_files
    try:
        sha, note = (rev, None) if heads else merge_base.base_revision(root, rev)
    except LookupError as e:
        print('footprint: %s' % e)
        return None
    if note:
        print('footprint: [note] ' + note)
    if workdir:
        os.makedirs(workdir, exist_ok=True)
    changed, ok, summary, matched, named = [], True, [], disasm is None, not match
    for preset in presets:
        shown, made, files = [], {}, {}
        if not heads:  # these first: an unknown target is said before a base takes its minutes
            files = footprint_due.digests(root, sha, footprint_due.since.changed_files(sha, root))
            made = {t: build_target(root, t, preset) for t in targets}
            for target in (t for t in targets if not made[t]):
                print('footprint: %s did not build here' % target)
                ok = False
        here = [t for t in targets if heads or made[t]]
        dirs = base_files(sha, here, preset, workdir, root) if here else {}
        if heads:
            made = heads(preset) if dirs else None
            if not made:  # it is said
                ok = False
                continue
        for target in here if dirs else ():
            head = made[target]
            base = os.path.join(dirs[target], os.path.basename(head))
            if not os.path.exists(base):
                print('footprint: %s is not among the files of %s at %s' % (
                    os.path.basename(head), target, sha[:12]))
                ok = False
                continue
            if len(targets) * len(presets) > 1:
                print('\n== %s %s' % (target, preset))
                summary.append('%s %s: %s' % (target, preset, section_line(base, head)))
            rows = (compare or symbol_diff)(base, head, top, ignore, show_all=show_all,
                                            match=match)
            shown.append(target)
            changed += rows or []
            named = named or rows is not None
            if disasm:
                matched = disasm(base, head, '%s-%s' % (preset, target)) or matched
            if heads and rows == [] and not (match or ignore):
                print('[note] the patch changes the size of nothing in %s: does it link what is '
                      'changed?' % target)
        ok = ok and dirs is not None
        if shown:
            footprint_due.record(root, files, shown, preset)
    if summary:
        print('\n' + '\n'.join(summary))
    return changed if ok and matched and named else None


def without_effect(ap, args):
    """The options of `diff` that were given and that this form of it does not read, with what
    they go with: `--same` without --symbols passed every move, whatever it had changed."""
    needs = {'--symbols': (args.symbols, ('same', 'top', 'ignore', 'all')),
             '--disasm': (args.disasm is not None, ('lines',)),
             'a target to build, not two binaries': (args.b is None, ('preset', 'workdir'))}
    return ['--%s goes with %s' % (name, what) for what, (there, names) in needs.items()
            if not there for name in names if getattr(args, name) != ap.get_default(name)]


def main(argv=None):
    """What was asked; 2, after a line that names it, for a file that is not there or that nm and
    its like cannot read, and for one of these when it is not installed."""
    try:
        return asked(argv)
    except FileNotFoundError as e:
        print('footprint: not looked at: %s: %s' % (e.filename, e.strerror))
    except subprocess.CalledProcessError as e:
        if e.cmd[0] not in (NM, SIZE, OBJDUMP):
            raise
        print('footprint: not looked at: %s' % (e.stderr or str(e)).strip()[:300])
    return 2


def asked(argv):
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest='cmd', required=True)
    r = sub.add_parser('report')
    r.add_argument('binaries', nargs='+')
    c = sub.add_parser('check')
    c.add_argument('binary')
    c.add_argument('--forbid', action='append', default=[])
    c.add_argument('--require', action='append', default=[])
    c.add_argument('--no-init-array', action='store_true')
    c.add_argument('--atomics-only-in', action='append', default=[], metavar='REGEX',
                   help='every function with an atomic instruction matches one of these')
    c.add_argument('--max-size', action='append', default=[], metavar='REGEX=BYTES',
                   help='the symbols matching REGEX take at most BYTES in all')
    c.add_argument('--alias', action='append', default=[], metavar='NAME=TARGET',
                   help='NAME is defined at the address of TARGET (an unreplaced weak alias)')
    c.add_argument('--max-text', action='append', default=[], metavar='[REGEX=]BYTES',
                   help='the image\'s .text is at most BYTES; with REGEX, the code symbols '
                        'it matches in all')
    c.add_argument('--no-larger', action='append', default=[], nargs=2,
                   metavar=('REGEX', 'REFERENCE'),
                   help='the symbols matching REGEX take no more bytes than those matching '
                        'REFERENCE')
    d = sub.add_parser('diff')
    d.add_argument('a', help='a binary; without B, the target to build, or several with '
                             'commas between them')
    d.add_argument('b', nargs='?', help='the other binary')
    d.add_argument('--base', metavar='REV',
                   help='with --symbols and without B: compare with A built at REV (default: '
                        'the merge base with main; HEAD with --patch)')
    d.add_argument('--patch', metavar='FILE',
                   help='with --symbols and without B: compare A at the base with the same and '
                        'FILE applied, in a scratch copy')
    d.add_argument('-p', '--preset', default='linux-clang', metavar='PRESET[,PRESET]',
                   help='without B: the preset, or several with commas between them')
    d.add_argument('--workdir', help='without B: where the temporary worktree goes '
                                     '(default: the system temporary directory)')
    d.add_argument('--symbols', action='store_true',
                   help='per-symbol size delta, names demangled and template arguments folded')
    d.add_argument('--top', type=int, default=20, help='with --symbols: the changes shown')
    d.add_argument('--ignore', metavar='REGEX', help='with --symbols: names left out')
    d.add_argument('--match', metavar='REGEX',
                   help='with --symbols: only the names it finds, template arguments included')
    d.add_argument('--by-function', action='store_true',
                   help='with --symbols: a coroutine\'s body, start and clean-up as one line, and '
                        'the bytes of each kind in all')
    d.add_argument('--by-component', action='store_true',
                   help='with --symbols: also the difference summed for each component')
    d.add_argument('--all', action='store_true',
                   help='with --symbols: list the zero-byte changes too (only a count differs)')
    d.add_argument('--same', action='store_true',
                   help='with --symbols: exit 1 when any name differs (a pure move\'s check)')
    d.add_argument('--disasm', metavar='REGEX',
                   help='with --symbols: what changed inside the functions it matches')
    d.add_argument('--lines', type=int, default=60,
                   help='with --disasm: the lines shown of each function\'s diff')
    d.add_argument('--part', metavar='NAME=REGEX', type=part, action='append', default=[],
                   help='with --symbols: what the names that REGEX finds take, as one line')
    rp = sub.add_parser('repeats')
    rp.add_argument('binary')
    rp.add_argument('--top', type=int, default=20)
    pr = sub.add_parser('probe')
    pr.add_argument('binary')
    pr.add_argument('patterns', nargs='+', metavar='REGEX')
    pr.add_argument('--top', type=int, default=5, help='the largest matches listed per REGEX')
    u = sub.add_parser('consumer')
    u.add_argument('binary')
    u.add_argument('--component', required=True)
    u.add_argument('--manifest', required=True)
    u.add_argument('--also', action='append', default=[],
                   help='other components the example uses on purpose (e.g. an executor)')
    args = once.refuse_two(ap).parse_args(argv)
    if args.cmd == 'check' and not any(
            v for k, v in vars(args).items() if k not in ('cmd', 'binary')):
        c.error('no rule is given, so nothing of %s would be looked at' % args.binary)
    if args.cmd == 'consumer':
        return consumer(args.binary, args.component, args.manifest, args.also)
    if args.cmd == 'report':
        report(args.binaries)
        return 0
    if args.cmd == 'probe':
        return probe(args.binary, args.patterns, args.top)
    if args.cmd == 'repeats':
        print('\n'.join(repeat_lines(sized_symbols(args.binary), args.top)))
        return 0
    if args.cmd == 'check':
        return check(args.binary, args.forbid, args.require, args.no_init_array,
                     args.atomics_only_in, args.max_size, args.alias, args.max_text,
                     args.no_larger)
    if (args.base and args.b) or (args.b is None and not args.symbols):
        ap.error('diff takes A B, or --symbols [--base REV] TARGET[,TARGET...]')
    idle = without_effect(d, args)
    if idle:
        ap.error('; '.join(idle))
    if args.patch is not None and (args.b or not os.path.isfile(args.patch)):
        ap.error('--patch takes a file and a target to build, not two binaries' if args.b else
                 '--patch: no file %s' % args.patch)
    if args.b is None and os.path.isfile(args.a):
        ap.error('%s is a file: name the binary to compare it with, or a target' % args.a)
    if args.match is not None:
        if not args.symbols:
            ap.error('--match goes with --symbols')
        try:
            re.compile(args.match)
        except re.error as e:
            ap.error('--match %r is no regular expression: %s' % (args.match, e))
    disasm = None
    if args.disasm is not None:
        if not args.symbols:
            ap.error('--disasm goes with --symbols')
        try:
            re.compile(args.disasm)
        except re.error as e:
            ap.error('--disasm %r is no regular expression: %s' % (args.disasm, e))

        def disasm(a, b, name):
            return disasm_diff.show(a, b, args.disasm, fold,
                                    os.path.join(ROOT, 'build', 'disasm', name), args.lines)
    if (args.by_function or args.by_component or args.part) and not args.symbols:
        ap.error('--by-function, --by-component and --part go with --symbols')
    if args.symbols:
        compare = function_diff if args.by_function else symbol_diff
        if args.by_component:
            compare = functools.partial(with_components, compare)
        if args.part:
            compare = functools.partial(with_parts, compare, args.part)
        if args.b is None:
            made = functools.partial(patch_diff, args.patch) if args.patch else base_diff
            rows = made(args.base, args.a.split(','), args.preset.split(','), args.workdir,
                        top=args.top, ignore=args.ignore, disasm=disasm, compare=compare,
                        root=ROOT, match=args.match, show_all=args.all)
        else:
            rows = compare(args.a, args.b, args.top, args.ignore, match=args.match,
                           show_all=args.all)
        if rows is None:
            return 2
        if args.b and disasm and not disasm(args.a, args.b, os.path.basename(args.b)):
            return 2
        return 1 if args.same and rows else 0
    diff(args.a, args.b)
    return 0


if __name__ == '__main__':
    sys.exit(main())
