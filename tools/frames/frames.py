#!/usr/bin/env python3
"""Coroutine frame sizes, read from a binary's DWARF, and per-coroutine budgets.

GCC describes each coroutine's frame as a structure named `<mangled>.Frame`, Clang as
`<mangled>.coro_frame_ty`; with Clang the frame of a callee whose allocation was elided
(HALO) is a member of its caller's. A coroutine instantiated several times has a frame
per instantiation; a budget holds for the largest.

usage:
  frames.py list BINARY [REGEX] [--members N] [--instances] [--nested [--depth N]]
      one line per coroutine whose demangled name matches REGEX: the largest frame's size
      and the name with template arguments shortened to <>; --members N adds the N
      largest members of that frame (bytes up to the next member); --instances a line
      (`=`) per instantiation, with its template arguments, for a coroutine that has
      several;
      --nested the tree of callee frames elided into it (`+bytes name`, `xN` when one
      callee is nested N times, a frame per call site); --depth N its first N levels: 1
      says what the frame itself is made of. No frame at all is exit 1.
  frames.py list --image PRESET TARGET [REGEX] [the same options]
      the same of an image, or of another program that is built without debug information: its
      sources and its libraries' that have a coroutine are compiled again with -g in
      build/frames/, and those that the linker kept are listed (image.py). The preset's build
      stays as it is.
  frames.py elided BINARY [REGEX]
      each coroutine (REGEX matching its demangled name) whose frame was elided into a
      caller's (Clang's HALO), the number of callers and their names, then a count.
  frames.py budget SPEC BINARY KEY
      writes the `check --propose` budgets into SPEC's budgets for KEY (its other fields
      and keys kept, its indent too) and prints each budget that changed; exit 0.
  frames.py check SPEC BINARY KEY
      SPEC (JSON): {"pattern": REGEX, "budgets": {KEY: {SHORT_NAME: BYTES, ...}}}. Fails
      (exit 1) when a coroutine matching the pattern is over its budget, has no budget,
      or a budgeted coroutine is not in the binary (renamed or gone); one line each.
      With "exclude": REGEX, a frame is measured without the elided frames of the
      coroutines whose short name REGEX matches, at any depth (a test's handlers, which Clang
      places in the budgeted frames when they are awaited at once): what the budgeted code
      holds.
  frames.py check SPEC BINARY KEY --propose
      prints, in place of the verdict, a JSON object of budgets for KEY (which the spec
      need not have yet): each matching
      coroutine's measured size plus 64, rounded up to a multiple of 64; exit 0. Write it
      into the spec (`budget`) after reading which sizes moved and why.
  frames.py diff BEFORE AFTER [REGEX]
      the coroutines whose largest frame differs between two binaries (two builds of one
      test), one line each with the change, then the ones only in one of them, then a
      count; growth and shrinkage both show, which a budget (a maximum) cannot.
  frames.py try TARGET --copy FILE[=HEADER] [--copy ...] [-p PRESET] [REGEX]
      the same between the program TARGET of PRESET (linux-clang) and the one that it is with
      FILE, a changed copy, in place of the tree's header of that name (HEADER, the end of its
      path, when there are several). A header that the tree does not have, which another copy
      includes, has the name that #include has: --copy mine/new.hpp=vtr/x/new.hpp. It is linked
      in build/frames/; the tree and the preset's build stay as they are (try_copy.py).

`budget` and `check` read the budgets of KEY-async in place of KEY's for a binary built with
VTR_ASYNC_FRAMES (coro's full tier, decision 0107 item 4; cmake/vtr.cmake), whose frame header
`vtr::async_frame` has a `site`: its frames are larger, so it keeps budgets of its own. Every
hosted preset that checks frames has the option on, so budgets for KEY beside KEY-async's are
read by nobody and go stale: `check` fails on them, unless the spec's "without_async" names the
ctest test that reads them, from a program built with the option off (coro's `coro_off_frames`).
A binary without the option is then skipped (exit 77).
  frames.py drop-unread SPEC...
      takes such budgets out of each SPEC (its other fields and keys kept, its indent too).

Needs llvm-dwarfdump-20 and llvm-cxxfilt-20 (c++filt cannot demangle Clang's constrained
templates): exit 77 (a skip) when they are missing; exit 2 for a usage error, a spec with
no budgets for KEY, or no frame matching the pattern.
"""
import json
import os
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
    `exclude` matches, at any depth: such a member counts to the next member (or the frame's
    end), and any other elided frame counts its own excluded bytes."""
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


def index(structs, demangle):
    """(by_name, demangled) of the coroutine frames among `structs`: {struct name: the
    largest struct of that name}, {struct name: demangled coroutine name}."""
    cands = [s for s in structs if s['name'] and s['size'] is not None and
             s['name'].endswith(FRAME_SUFFIXES)]
    names = demangle([s['name'].rsplit('.', 1)[0] for s in cands])
    by_name, demangled = {}, {}
    for s, dem in zip(cands, names):
        if s['name'] not in by_name or s['size'] > by_name[s['name']]['size']:
            by_name[s['name']] = s
        demangled[s['name']] = dem
    return by_name, demangled


def instance_name(demangled):
    """The demangled name without its return type and parameter list, template arguments
    kept: `vtr::partition::read_table<16ul, ...>`."""
    depth, start = 0, 0
    for i, ch in enumerate(demangled):
        if ch == '(' and depth == 0 and not demangled.startswith('(anonymous', i):
            return demangled[start:i]
        if ch in '<(':
            depth += 1
        elif ch in '>)':
            depth -= 1
        elif ch == ' ' and depth == 0:
            start = i + 1
    return demangled[start:]


def instances(structs, demangle, pattern=None):
    """{short name: [(size, demangled name), ...] largest first}: every instantiation's
    frame of each coroutine whose demangled name matches `pattern`."""
    by_name, demangled = index(structs, demangle)
    rx = re.compile(pattern) if pattern else None
    out = {}
    for name, s in by_name.items():
        dem = demangled[name]
        if not rx or rx.search(dem):
            out.setdefault(short_name(dem), []).append((s['size'], dem))
    return {k: sorted(v, key=lambda x: (-x[0], x[1])) for k, v in out.items()}


def elided_members(frame, by_name):
    """(bytes to the next member, frame struct name) of each elided callee frame directly in
    `frame`, in offset order."""
    ms = sorted((m for m in frame['members'] if m['offset'] is not None),
                key=lambda m: m['offset'])
    out = []
    for i, m in enumerate(ms):
        if m['type'].endswith(FRAME_SUFFIXES) and m['type'] in by_name:
            end = ms[i + 1]['offset'] if i + 1 < len(ms) else frame['size']
            out.append((end - m['offset'], m['type']))
    return out


def nested(frame, by_name, demangled, deepest=32, depth=1):
    """Lines of the tree of elided callee frames in `frame`, `deepest` levels of it: indented by
    depth, each with its bytes (what is nested in it among them) and short name, and `xN` when
    the same callee is nested N times in one frame (a frame per call site)."""
    lines, seen = [], {}
    for span, typ in elided_members(frame, by_name):
        seen.setdefault(typ, []).append(span)
    for typ, spans in seen.items():
        times = f'  x{len(spans)}' if len(spans) > 1 else ''
        lines.append(f'{"  " * depth}{"":6s}  {"+%d" % sum(spans):<6s}  '
                     f'{short_name(demangled[typ])}{times}')
        if depth < deepest:
            lines += nested(by_name[typ], by_name, demangled, deepest, depth + 1)
    return lines


def elided(structs, demangle, pattern=None):
    """Lines naming each coroutine whose frame Clang elided into another's (HALO) and the
    callers holding it, then a count. `pattern` matches the callee's demangled name."""
    by_name, demangled = index(structs, demangle)
    rx = re.compile(pattern) if pattern else None
    callers = {}
    for name, s in by_name.items():
        for _, typ in elided_members(s, by_name):
            if not rx or rx.search(demangled[typ]):
                callers.setdefault(short_name(demangled[typ]), set()).add(
                    short_name(demangled[name]))
    lines = [f'{len(c):4d}  {callee}  <- {", ".join(sorted(c))}'
             for callee, c in sorted(callers.items())]
    shorts = {short_name(d) for n, d in demangled.items() if not rx or rx.search(d)}
    lines.append(f'frames elided: {len(callers)} of {len(shorts)} coroutines are elided '
                 'into a caller')
    return lines


def rewrite(path, change):
    """Writes the spec as `change(it)` leaves it, with the file's indent."""
    with open(path) as fh:
        text = fh.read()
    spec = json.loads(text)
    indent = re.match(r'\{\n( +)', text)
    change(spec)
    with open(path, 'w') as fh:
        fh.write(json.dumps(spec, indent=len(indent.group(1)) if indent else 1,
                            ensure_ascii=False) + '\n')


def unread(spec):
    """The keys of the budgets that no test reads."""
    budgets = spec.get('budgets', {})
    return [] if spec.get('without_async') else [k for k in budgets if k + '-async' in budgets]


def cmd_drop_unread(paths):
    for path in paths:
        with open(path) as fh:
            keys = unread(json.load(fh))
        if keys:
            rewrite(path, lambda spec, keys=keys: [spec['budgets'].pop(k) for k in keys])
        print(f'{path}: {", ".join(keys) or "nothing"} dropped')
    return 0


def write_budgets(path, key, budgets):
    """Sets the spec's budgets for `key`, keeping the file's other fields and its indent;
    returns lines naming each budget that changed, was added or was dropped."""
    old = {}

    def change(spec):
        old.update(spec.setdefault('budgets', {}).get(key, {}))
        spec['budgets'][key] = budgets
    rewrite(path, change)
    lines = [f'{old[n]:6d} -> {b:6d}  {n}' for n, b in budgets.items()
             if n in old and old[n] != b]
    lines += [f'   new -> {b:6d}  {n}' for n, b in budgets.items() if n not in old]
    lines += [f'{old[n]:6d} -> gone    {n}' for n in old if n not in budgets]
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


def structs_of_image(args):
    """(the structures of the program that `list --image PRESET TARGET` asks for, the other words of
    `args`), or (None, the exit status) after saying why there are none."""
    i = args.index('--image')
    preset, rest = args[i + 1:i + 2], args[:i] + args[i + 2:]
    if not preset or preset[0].startswith('-') or '--image' in rest:
        print('frames list: --image takes one preset: list --image PRESET TARGET [REGEX]',
              file=sys.stderr)
        return None, 2
    target = next((a for a in rest if not a.startswith('-')), None)
    if target is None:
        print('frames list: --image %s: name the image\'s target' % preset[0], file=sys.stderr)
        return None, 2
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import image  # here, as `try` below
    try:
        structs = image.structs_of(preset[0], target, read_binary)
    except (image.try_copy.Bad, image.linked.Unknown) as why:
        print(f'[FAIL] frames list: {why}', file=sys.stderr)
        return None, 1
    return (None, 1) if structs is None else (structs, rest)


def cmd_list(args):
    structs, of_image = None, '--image' in args
    counts = {'--members': 0, '--depth': 0}
    for option in counts:
        if option in args:
            i = args.index(option)
            if not args[i + 1:] or not args[i + 1].isdigit():
                print(f'frames list: {option} takes a number', file=sys.stderr)
                return 2
            counts[option] = int(args[i + 1])
            del args[i:i + 2]
    if of_image:
        structs, args = structs_of_image(args)
        if structs is None:
            return args
    count, deepest = counts.values()
    flags = {a for a in args if a in ('--instances', '--nested')} | (
        {'--nested'} if deepest else set())
    args = [a for a in args if a not in flags]
    if len(args) not in (1, 2):
        print(__doc__, file=sys.stderr)
        return 2
    pattern = args[1] if len(args) > 1 else None
    if not of_image:
        structs = read_binary(args[0])
    found = frames(structs, demangle, pattern)
    if not found:
        print(f'[FAIL] frames list: no coroutine frame{" matches " + pattern if pattern else ""} '
              f'in {args[0]}' + ('' if structs or of_image else ', which has no debug '
                                 'information (then: list --image PRESET TARGET) or no coroutine'),
              file=sys.stderr)
        return 1
    if flags:
        by_name, demangled = index(structs, demangle)
        every = instances(structs, demangle, pattern)
    for name, f in sorted(found.items(), key=lambda kv: -kv[1]['size']):
        print(f"{f['size']:6d}  {name}")
        for span, member, typ in largest_members(f, count):
            print(f'          {span:6d}  {member}  {typ[:70]}')
        if '--instances' in flags and len(every[name]) > 1:
            for size, dem in every[name]:
                print(f'        = {size:6d}  {instance_name(dem)[:110]}')
        if '--nested' in flags:
            for line in nested(f, by_name, demangled, deepest or 32):
                print(line)
    return 0


def async_key(structs, key):
    """KEY, or KEY-async when the binary's frame header (`async_frame`, a structure of that
    name with members) has a `site`: one built with VTR_ASYNC_FRAMES."""
    for s in structs:
        if s['name'] == 'async_frame' and any(m['name'] == 'site' for m in s['members']):
            return key + '-async'
    return key


def cmd_budget(args):
    if len(args) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    path, binary, key = args
    if key.endswith('-async'):
        print(f'frames: the key is {key[:-6]}: a binary built with VTR_ASYNC_FRAMES gets its '
              '-async by itself', file=sys.stderr)
        return 2
    with open(path) as fh:
        spec = json.load(fh)
    pattern, exclude = spec['pattern'], spec.get('exclude')
    structs = read_binary(binary)
    key = async_key(structs, key)
    if key in unread({**spec, 'budgets': {**spec.get('budgets', {}), key: {}}}):
        print(f'frames: not written: this binary is built with VTR_ASYNC_FRAMES off, and no test '
              f'would read its budgets beside those of {key}-async', file=sys.stderr)
        return 2
    found = frames(structs, demangle, pattern, exclude)
    if not found:
        print(f'frames: no coroutine frames match {pattern}', file=sys.stderr)
        return 2
    lines = write_budgets(path, key, propose(found))
    for line in lines:
        print(line)
    print(f'frames budget {key}: {len(found)} budgets written to {path}, {len(lines)} changed')
    with open(path) as fh:
        left = unread(json.load(fh))
    return cmd_drop_unread([path]) if left else 0


def main(argv):
    if argv[:1] == ['try']:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import try_copy  # here: a test that lists a binary's frames needs none of it
        return try_copy.main(argv[1:], lambda binary, pattern: frames(
            read_binary(binary), demangle, pattern), diff)
    if len(argv) < 2 or argv[0] not in ('list', 'check', 'diff', 'elided', 'budget',
                                        'drop-unread'):
        print(__doc__, file=sys.stderr)
        return 2
    if argv[0] == 'drop-unread':
        return cmd_drop_unread(argv[1:])
    if argv[0] == 'elided':
        if len(argv) not in (2, 3):
            print(__doc__, file=sys.stderr)
            return 2
        for line in elided(read_binary(argv[1]), demangle, argv[2] if len(argv) > 2 else None):
            print(line)
        return 0
    if argv[0] == 'budget':
        return cmd_budget(argv[1:])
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
        return cmd_list(argv[1:])
    proposing = '--propose' in argv
    argv = [a for a in argv if a != '--propose']
    if len(argv) != 4:
        print(__doc__, file=sys.stderr)
        return 2
    with open(argv[1]) as fh:
        spec = json.load(fh)
    structs = read_binary(argv[2])
    key = async_key(structs, argv[3])
    stale = unread(spec)
    if stale and not proposing:
        print(f'[FAIL] {argv[1]}: no test reads its budgets for {", ".join(stale)}: every preset '
              'that checks frames has VTR_ASYNC_FRAMES on; take them out: tools/frames/frames.py '
              f'drop-unread {argv[1]}')
        return 1
    if key not in spec['budgets'] and key + '-async' in spec['budgets'] and not proposing:
        print(f'SKIPPED: this build has VTR_ASYNC_FRAMES off, and {argv[1]} has budgets for '
              'builds with it alone')
        return 77
    if key not in spec['budgets'] and not proposing:
        print(f'frames: {argv[1]} has no budgets for {key}', file=sys.stderr)
        return 2
    found = frames(structs, demangle, spec['pattern'], spec.get('exclude'))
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
