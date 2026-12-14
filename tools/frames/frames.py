#!/usr/bin/env python3
"""Coroutine frame sizes, read from a binary's DWARF, and per-coroutine budgets.

GCC describes each coroutine's frame as a structure named `<mangled>.Frame`, Clang as
`<mangled>.coro_frame_ty`; with Clang the frame of a callee whose allocation was elided
(HALO) is a member of its caller's. A coroutine instantiated several times has a frame
per instantiation; a budget holds for the largest.

usage:
  frames.py list BINARY [REGEX] [--members N]
      one line per coroutine whose demangled name matches REGEX: the largest frame's size
      and the name with template arguments shortened to <>; --members N adds the N
      largest members of that frame (bytes up to the next member).
  frames.py check SPEC BINARY KEY
      SPEC (JSON): {"pattern": REGEX, "budgets": {KEY: {SHORT_NAME: BYTES, ...}}}. Fails
      (exit 1) when a coroutine matching the pattern is over its budget, has no budget,
      or a budgeted coroutine is not in the binary (renamed or gone); one line each.
      With "exclude": REGEX, a frame is measured without the elided frames of the
      coroutines whose short name REGEX matches, at any depth (a test's handlers, which Clang places in
      the budgeted frames when they are awaited at once): what the budgeted code holds.
  frames.py check SPEC BINARY KEY --propose
      prints, in place of the verdict, a JSON object of budgets for KEY (which the spec
      need not have yet): each matching
      coroutine's measured size plus 64, rounded up to a multiple of 64; exit 0. Paste it
      into the spec after reading which sizes moved and why.
  frames.py diff BEFORE AFTER [REGEX]
      the coroutines whose largest frame differs between two binaries (two builds of one
      test), one line each with the change, then the ones only in one of them, then a
      count; growth and shrinkage both show, which a budget (a maximum) cannot.

Needs llvm-dwarfdump-20 and llvm-cxxfilt-20 (c++filt cannot demangle Clang's constrained
templates): exit 77 (a skip) when they are missing; exit 2 for a usage error, a spec with
no budgets for KEY, or no frame matching the pattern.
"""
import json
import re
import shutil
import subprocess
import sys

DWARFDUMP = 'llvm-dwarfdump-20'
CXXFILT = 'llvm-cxxfilt-20'
FRAME_SUFFIXES = ('.Frame', '.coro_frame_ty')
TAG = re.compile(r'^0x[0-9a-f]+:( *)(DW_TAG_\w+)')
ATTR = re.compile(r'^\s+(DW_AT_\w+)\s+\((.*)\)$')


def parse_structs(lines):
    """Top-level structure types of llvm-dwarfdump --debug-info output, each a dict with
    name, size and members (name, type, offset). A structure nested in another is part of
    the outer one, not a structure of its own."""
    out = []
    cur = depth = mem = None
    for line in lines:
        m = TAG.match(line)
        if m:
            indent = len(m.group(1))
            if cur is not None and indent <= depth:
                out.append(cur)
                cur = None
            mem = None
            if cur is None and m.group(2) == 'DW_TAG_structure_type':
                cur = {'name': None, 'size': None, 'members': []}
                depth = indent
            elif cur is not None and m.group(2) == 'DW_TAG_member' and indent == depth + 2:
                mem = {'name': '?', 'type': '?', 'offset': None}
                cur['members'].append(mem)
            continue
        if cur is None:
            continue
        a = ATTR.match(line)
        if not a:
            continue
        key, value = a.groups()
        if mem is not None:
            if key == 'DW_AT_name':
                mem['name'] = value.strip('"')
            elif key == 'DW_AT_type':
                mem['type'] = value.split('"', 1)[-1].rstrip('"')
            elif key == 'DW_AT_data_member_location':
                mem['offset'] = int(value, 0)
        elif not cur['members']:
            if key == 'DW_AT_name' and cur['name'] is None:
                cur['name'] = value.strip('"')
            elif key == 'DW_AT_byte_size' and cur['size'] is None:
                cur['size'] = int(value, 0)
    if cur is not None:
        out.append(cur)
    return out


def short_name(demangled):
    """The demangled name with every template argument list shortened to <>, and the
    parameter list and a function template's return type dropped:
    `vtr::http::connection<>::one_request`."""
    demangled = demangled.replace('(anonymous namespace)', '{anon}')
    prev = None
    while prev != demangled:
        prev = demangled
        demangled = re.sub(r'<[^<>]*>', '[]', demangled)
    name = re.sub(r'\(.*', '', demangled).strip().rsplit(' ', 1)[-1]
    return name.replace('[]', '<>').replace('{anon}', '(anonymous namespace)')


def excluded_bytes(frame, by_name, demangled, exclude, depth=0):
    """The bytes of `frame` that hold elided frames of coroutines whose short name
    `exclude` matches, at any depth: such a member counts to the next member (or the frame's end), and any
    other elided frame counts its own excluded bytes."""
    ms = sorted((m for m in frame['members'] if m['offset'] is not None),
                key=lambda m: m['offset'])
    total = 0
    for i, m in enumerate(ms):
        if not m['type'].endswith(FRAME_SUFFIXES) or m['type'] not in by_name:
            continue
        if exclude.search(short_name(demangled[m['type']])):
            end = ms[i + 1]['offset'] if i + 1 < len(ms) else frame['size']
            total += end - m['offset']
        elif depth < 32:
            total += excluded_bytes(by_name[m['type']], by_name, demangled, exclude, depth + 1)
    return total


def frames(structs, demangle, pattern=None, exclude=None):
    """{short name: largest frame dict} for the coroutine frames among `structs` whose
    demangled name matches `pattern` (a regex, or None for all). With `exclude` (a
    regex), a frame's size leaves out the elided frames (Clang's HALO) of coroutines it
    matches, at any depth; the full size is then in 'full_size'."""
    cands = [s for s in structs if s['name'] and s['size'] is not None and
             s['name'].endswith(FRAME_SUFFIXES)]
    names = demangle([s['name'].rsplit('.', 1)[0] for s in cands])
    rx = re.compile(pattern) if pattern else None
    if exclude:
        exclude = re.compile(exclude)
        by_name = {s['name']: s for s in cands}
        demangled = dict(zip((s['name'] for s in cands), names))
    out = {}
    for s, dem in zip(cands, names):
        if rx and not rx.search(dem):
            continue
        if exclude:
            s = dict(s, full_size=s['size'],
                     size=s['size'] - excluded_bytes(s, by_name, demangled, exclude))
        key = short_name(dem)
        if key not in out or s['size'] > out[key]['size']:
            out[key] = s
    return out


def check(found, budgets):
    """Lines describing each failure of `found` ({name: frame}) against `budgets`
    ({name: bytes}); empty when every coroutine is within its budget."""
    errors = []
    for name in sorted(found):
        size = found[name]['size']
        if name not in budgets:
            errors.append(f'{name}: {size} B, no budget')
        elif size > budgets[name]:
            errors.append(f'{name}: {size} B, over its budget of {budgets[name]} B')
    for name in sorted(set(budgets) - set(found)):
        errors.append(f'{name}: budgeted ({budgets[name]} B) but not in the binary')
    return errors


PROPOSE_SLACK = 64


def propose(found):
    """{name: budget} for `found` ({name: frame}): the size plus 64, rounded up to 64."""
    step = PROPOSE_SLACK
    return {name: -(-(f['size'] + step) // step) * step for name, f in sorted(found.items())}


def diff(before, after):
    """Lines comparing two {name: frame} maps: each changed size (largest change first),
    then each name in one map only, then a summary line."""
    changed = [(after[n]['size'] - before[n]['size'], n) for n in set(before) & set(after)
               if after[n]['size'] != before[n]['size']]
    lines = []
    for delta, n in sorted(changed, key=lambda c: (-abs(c[0]), c[1])):
        lines.append(f'{delta:+6d}  {before[n]["size"]:6d} -> {after[n]["size"]:6d}  {n}')
    for n in sorted(set(after) - set(before)):
        lines.append(f'   new  {"":6s}    {after[n]["size"]:6d}  {n}')
    for n in sorted(set(before) - set(after)):
        lines.append(f'  gone  {before[n]["size"]:6d}              {n}')
    total = sum(f['size'] for f in after.values()) - sum(f['size'] for f in before.values())
    lines.append(f'frames diff: {len(changed)} changed, {len(set(after) - set(before))} new, '
                 f'{len(set(before) - set(after))} gone, '
                 f'{len(set(before) & set(after)) - len(changed)} unchanged; '
                 f'total {total:+d} B')
    return lines


def largest_members(frame, count):
    """The `count` largest members of `frame`, as (bytes to the next member, name, type)."""
    ms = sorted((m for m in frame['members'] if m['offset'] is not None),
                key=lambda m: m['offset'])
    spans = []
    for i, m in enumerate(ms):
        end = ms[i + 1]['offset'] if i + 1 < len(ms) else frame['size']
        spans.append((end - m['offset'], m['name'], m['type']))
    return sorted(spans, key=lambda s: -s[0])[:count]


def read_binary(path):
    if not shutil.which(DWARFDUMP) or not shutil.which(CXXFILT):
        print(f'frames: skipped: needs {DWARFDUMP} and {CXXFILT}', file=sys.stderr)
        sys.exit(77)
    text = subprocess.run([DWARFDUMP, '--debug-info', path], capture_output=True, text=True,
                          check=True).stdout
    return parse_structs(text.splitlines())


def demangle(names):
    if not names:
        return []
    return subprocess.run([CXXFILT], input='\n'.join(names), capture_output=True, text=True,
                          check=True).stdout.splitlines()


def main(argv):
    if len(argv) < 2 or argv[0] not in ('list', 'check', 'diff'):
        print(__doc__, file=sys.stderr)
        return 2
    if argv[0] == 'diff':
        if len(argv) not in (3, 4):
            print(__doc__, file=sys.stderr)
            return 2
        pattern = argv[3] if len(argv) > 3 else None
        before = frames(read_binary(argv[1]), demangle, pattern)
        after = frames(read_binary(argv[2]), demangle, pattern)
        for line in diff(before, after):
            print(line)
        return 0
    if argv[0] == 'list':
        args = argv[1:]
        count = 0
        if '--members' in args:
            i = args.index('--members')
            count = int(args[i + 1])
            del args[i:i + 2]
        found = frames(read_binary(args[0]), demangle, args[1] if len(args) > 1 else None)
        for name, f in sorted(found.items(), key=lambda kv: -kv[1]['size']):
            print(f"{f['size']:6d}  {name}")
            for span, member, typ in largest_members(f, count):
                print(f'          {span:6d}  {member}  {typ[:70]}')
        return 0
    proposing = '--propose' in argv
    argv = [a for a in argv if a != '--propose']
    if len(argv) != 4:
        print(__doc__, file=sys.stderr)
        return 2
    with open(argv[1]) as fh:
        spec = json.load(fh)
    key = argv[3]
    if key not in spec['budgets'] and not proposing:
        print(f'frames: {argv[1]} has no budgets for {key}', file=sys.stderr)
        return 2
    found = frames(read_binary(argv[2]), demangle, spec['pattern'], spec.get('exclude'))
    if not found:
        print(f'frames: no coroutine frames match {spec["pattern"]}', file=sys.stderr)
        return 2
    if proposing:
        print(json.dumps(propose(found), indent=2))
        return 0
    errors = check(found, spec['budgets'][key])
    for e in errors:
        print(e)
    largest = max(found.items(), key=lambda kv: kv[1]['size'])
    print(f'[{"FAIL" if errors else "ok"}] frames {key}: {len(found)} coroutines, '
          f'largest {largest[1]["size"]} B ({largest[0]})')
    return 1 if errors else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
