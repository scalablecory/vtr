#!/usr/bin/env python3
"""Moves the backlog and mutation entries that name code which moved from one file to
another (a header's bodies split into detail/, a function moved to a new source).

  tools/lint/move_entries.py --from OLD --to NEW [NEW...] [--dry-run]

After the move, the files as they are now decide what moves (with several NEW, each in
turn takes what it yields, so an entry goes to the first that has its code):

  tools/lint/ratchet.json     per check, the items listed for OLD that OLD no longer
                              yields and NEW now does go to NEW (header-bodies, a count
                              of the header itself, never moves)
  tools/size/exceptions.json  a function entry `OLD:name` that OLD no longer has over the
                              limit and NEW does becomes `NEW:name` (at the lower size)
  every *mutations.json       an entry whose `file` is OLD and whose `from` is no longer
                              in OLD but once in NEW takes NEW as its file; one whose
                              `from` is in NEW only dedented (a body that left its class)
                              takes the dedented `from` and `to` too

It prints one line per entry moved, then runs `mutate.py --check-spec` on the specs it
changed. Nothing is added or raised: an entry moves, keeping its count or size. A spec
keeps its layout; only the moved entries' fields are rewritten. Exit 1 when a changed
spec fails its check.
"""
import argparse
import collections
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import cxx  # noqa: E402,F401  puts tools/size on the path
import size_check  # noqa: E402
import source_lint  # noqa: E402

MOVABLE = tuple(c for c in source_lint.CHECKS if c not in ('size', 'header-bodies'))


def found_items(path, text):
    """{check: Counter of items} source_lint finds in one file now."""
    return {c: collections.Counter(item for _, item, _ in found)
            for c, found in source_lint.scan(path, text, MOVABLE).items()}


def move_ratchet(ratchet, old, new, old_text, new_text):
    """Moves the ratchet items of `old` that `old_text` no longer yields and `new_text`
    yields beyond what `new` already lists. Returns [(check, item)] moved."""
    have_old, have_new = found_items(old, old_text), found_items(new, new_text)
    moved = []
    for check in MOVABLE:
        entries = ratchet.get(check, {})
        held_old = collections.Counter(entries.get(old, ()))
        held_new = collections.Counter(entries.get(new, ()))
        spare = held_old - have_old.get(check, collections.Counter())
        room = have_new.get(check, collections.Counter()) - held_new
        take = spare & room
        if not take:
            continue
        left = list(entries.get(old, ()))
        for item, count in sorted(take.items()):
            for _ in range(count):
                left.remove(item)
                moved.append((check, item))
        if left:
            entries[old] = left
        else:
            entries.pop(old, None)
        entries[new] = sorted(list(entries.get(new, ())) + sorted(take.elements()))
    return moved


def move_sizes(functions, old, new, old_text, new_text):
    """Renames each function entry `old:name` that `old_text` no longer has over the limit
    and `new_text` has, to `new:name` at the smaller of the two sizes. Returns the
    [(old key, new key)] renamed."""
    over_old = {k for kind, k, _, _, _ in size_check.measure(old, old_text) if kind == 'function'}
    over_new = {k: size for kind, k, size, _, _ in size_check.measure(new, new_text)
                if kind == 'function'}
    moved = []
    for key in sorted(functions):
        if size_check._owner(key) != old or key in over_old:
            continue
        target = new + key[len(old):]
        if target in over_new and target not in functions:
            functions[target] = min(functions.pop(key), over_new[target])
            moved.append((key, target))
    return moved


def dedent_by(text, width):
    """`text` with `width` spaces taken off each line (None if a non-blank line has
    fewer)."""
    out = []
    for line in text.split('\n'):
        if line.startswith(' ' * width):
            out.append(line[width:])
        elif line.strip():
            return None
        else:
            out.append(line)
    return '\n'.join(out)


def move_spec_entry(entry, old, new, old_text, new_text):
    """Retargets one mutation entry from `old` to `new`, dedenting it when the code left a
    class body. Returns a description, or None when it stays."""
    if entry.get('file') != old or not isinstance(entry.get('from'), str):
        return None
    frm = entry['from']
    if old_text.count(frm) == 1:
        return None
    if new_text.count(frm) == 1:
        entry['file'] = new
        return 'moved'
    for width in (2, 4, 6, 8):
        frm_d = dedent_by(frm, width)
        to_d = dedent_by(entry.get('to', ''), width)
        if frm_d and to_d is not None and new_text.count(frm_d) == 1:
            entry.update({'file': new, 'from': frm_d, 'to': to_d})
            return 'moved, dedented by %d' % width
    return None


def entry_spans(text):
    """[(start, end)] of each object in a spec's top-level list, in order."""
    dec, spans = json.JSONDecoder(), []
    k = text.index('[') + 1
    while True:
        while k < len(text) and text[k] in ' \t\r\n,':
            k += 1
        if k >= len(text) or text[k] == ']':
            return spans
        _, end = dec.raw_decode(text, k)
        spans.append((k, end))
        k = end


def rewrite_entry(chunk, before, after):
    """The text of one entry, `chunk`, with each changed field's value replaced where it
    is written as json.dumps writes it; else the entry on one line."""
    out = chunk
    for key in ('file', 'from', 'to'):
        if before.get(key) == after.get(key):
            continue
        old = '"%s": %s' % (key, json.dumps(before.get(key)))
        if out.count(old) != 1:
            return json.dumps(after)
        out = out.replace(old, '"%s": %s' % (key, json.dumps(after.get(key))))
    return out


def rewrite_spec(text, entries, changed):
    """`text` with the entries whose index is in `changed` ({index: entry before})
    rewritten in place; the rest of the file, its layout included, is kept."""
    spans = entry_spans(text)
    for i in sorted(changed, reverse=True):
        start, end = spans[i]
        text = text[:start] + rewrite_entry(text[start:end], changed[i], entries[i]) + text[end:]
    return text


def tracked_specs(root):
    out = subprocess.run(['git', 'ls-files', '*mutations.json'], cwd=root, capture_output=True,
                         text=True, check=True).stdout.split()
    return [f for f in out if not f.startswith('plan/')]


def read(root, path):
    with open(os.path.join(root, path), encoding='utf-8', errors='replace') as f:
        return f.read()


def main(argv=None, root=ROOT, specs=None, texts=None):
    """`root` and `specs` (the specs' paths; default: git's) are for the tests. `texts`
    ({path: text}) stands for files not written yet (split_header.py's dry run)."""
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--from', dest='old', required=True, help='the file the code left')
    ap.add_argument('--to', dest='new', required=True, nargs='+', metavar='NEW',
                    help='the file it went to, or several (the first that yields an entry '
                         'takes it)')
    ap.add_argument('--dry-run', action='store_true', help='print, write nothing')
    args = ap.parse_args(argv)
    texts = texts or {}
    old_text = texts.get(args.old) if args.old in texts else (
        read(root, args.old) if os.path.exists(os.path.join(root, args.old)) else '')
    new_texts = [(new, texts[new] if new in texts else read(root, new)) for new in args.new]

    # Each destination in turn: what one takes is no longer OLD's when the next looks.
    ratchet_path = os.path.join(root, 'tools/lint/ratchet.json')
    ratchet = source_lint.load_ratchet(ratchet_path)
    moved = []
    for new, new_text in new_texts:
        for check, item in move_ratchet(ratchet, args.old, new, old_text, new_text):
            moved.append((check, item))
            print('ratchet %s: "%s" to %s' % (check, item, new))

    sizes_path = os.path.join(root, 'tools/size/exceptions.json')
    sizes = json.loads(read(root, sizes_path)) if os.path.exists(sizes_path) else {}
    renamed = [pair for new, new_text in new_texts
               for pair in move_sizes(sizes.setdefault('functions', {}), args.old, new,
                                      old_text, new_text)]
    for key, target in renamed:
        print('size: %s -> %s' % (key, target))

    changed_specs = []
    for spec in tracked_specs(root) if specs is None else specs:
        text = read(root, spec)
        entries = json.loads(text)
        changed = {}
        for i, entry in enumerate(entries):
            if not isinstance(entry, dict):
                continue
            before = dict(entry)
            for new, new_text in new_texts:
                note = move_spec_entry(entry, args.old, new, old_text, new_text)
                if note:
                    changed[i] = before
                    print('spec %s: "%s" %s%s' % (spec, entry.get('why', '?'), note,
                                                  ' to ' + new if len(new_texts) > 1 else ''))
                    break
        if changed:
            changed_specs.append((spec, rewrite_spec(text, entries, changed)))

    if not (moved or renamed or changed_specs):
        print('move_entries: nothing names code that moved from %s to %s'
              % (args.old, ', '.join(args.new)))
        return 0
    if args.dry_run:
        return 0
    if moved:
        source_lint.write_ratchet(ratchet, ratchet_path)
    if renamed:
        sizes['functions'] = dict(sorted(sizes['functions'].items()))
        with open(sizes_path, 'w') as f:
            json.dump(sizes, f, indent=1)
            f.write('\n')
    for spec, text in changed_specs:
        with open(os.path.join(root, spec), 'w') as f:
            f.write(text)
    if not changed_specs:
        return 0
    return subprocess.run([sys.executable, os.path.join(ROOT, 'tools/mutate.py'),
                           '--check-spec'] + [s for s, _ in changed_specs], cwd=root).returncode


if __name__ == '__main__':
    sys.exit(main())
