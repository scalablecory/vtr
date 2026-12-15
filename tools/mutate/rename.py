"""`--rename-prefix OLD NEW`: after a directory moves (an area rename, `libraries/io/x` to
`libraries/net/x`), every mutation entry's `file` under OLD, and every path under OLD that
a `cmd` names, is rewritten under NEW. A dry run lists each change; `--write` writes them,
keeping each spec's layout (only the changed fields' values are replaced), then checks
the specs it changed as `--check-spec` does (so run it after the move)."""
import json
import os
import re

from . import spec as specs

FIELDS = ('file', 'cmd')


def prefix(path):
    """`path` as a prefix: no `./`, no trailing slash."""
    path = os.path.normpath(path)
    return '' if path == '.' else path


def renamed_path(path, old, new):
    """`path` with its leading directory `old` replaced by `new`, or None when `path` is
    not `old` or under it."""
    p = os.path.normpath(path)
    if p == old:
        return new
    if p.startswith(old + '/'):
        return new + p[len(old):]
    return None


def renamed_cmd(cmd, old, new):
    """`cmd` with each path word under `old` (`old` itself, `old/...`, `./old/...`) moved
    under `new`; a word that only starts with `old`'s text (`old_x/`) is left."""
    rx = re.compile(r'(?<![\w.\-/])(\./)?%s(?=/|$|[\s\'";&|)])' % re.escape(old))
    return rx.sub(lambda m: (m.group(1) or '') + new, cmd)


def renamed_entry(m, old, new):
    """The entry `m` with its `file` and `cmd` renamed, or None when neither changes."""
    if not isinstance(m, dict):
        return None
    out = dict(m)
    if isinstance(m.get('file'), str):
        f = renamed_path(m['file'], old, new)
        if f is not None:
            out['file'] = f
    if isinstance(m.get('cmd'), str):
        out['cmd'] = renamed_cmd(m['cmd'], old, new)
    return out if out != m else None


def entry_spans(text):
    """[(start, end)] of each object in a spec's top-level list, in order (as
    tools/lint/move_entries.py reads them; not imported, which would bring source_lint)."""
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
    """The text of one entry with each changed field's value replaced where it is written
    as json.dumps writes it; else the entry on one line."""
    for key in FIELDS:
        if before.get(key) == after.get(key):
            continue
        was = '"%s": %s' % (key, json.dumps(before[key], ensure_ascii=False))
        if chunk.count(was) != 1:
            return json.dumps(after, ensure_ascii=False)
        chunk = chunk.replace(was, '"%s": %s' % (key, json.dumps(after[key],
                                                                 ensure_ascii=False)))
    return chunk


def rename_spec(text, old, new):
    """(the spec's new text, [(index, before, after)]) for the entries that change."""
    entries = json.loads(text)
    if not isinstance(entries, list):
        return text, []
    changes = [(i, m, a) for i, m in enumerate(entries)
               for a in [renamed_entry(m, old, new)] if a is not None]
    spans = entry_spans(text)
    for i, before, after in reversed(changes):
        start, end = spans[i]
        text = text[:start] + rewrite_entry(text[start:end], before, after) + text[end:]
    return text, changes


def main(old, new, write, root, spec_list=None):
    """Renames OLD to NEW in every tracked spec (or `spec_list`); prints a line per field
    changed and a summary. With `write`, writes the specs and checks them."""
    old, new = prefix(old), prefix(new)
    if not old or not new or old == new:
        print('mutate: rename-prefix: OLD and NEW must be two different directories')
        return 2
    changed, fields = [], 0
    for spec in spec_list if spec_list is not None else specs.tracked_specs(root):
        try:
            text = specs.read_text(os.path.join(root, spec))
            new_text, changes = rename_spec(text, old, new)
        except (OSError, ValueError) as e:
            print('mutate: rename-prefix: %s skipped: %s' % (spec, e))
            continue
        for i, before, after in changes:
            for key in FIELDS:
                if before.get(key) != after.get(key):
                    fields += 1
                    print('%s#%d %s: %s -> %s' % (spec, i, key, before[key], after[key]))
        if changes:
            changed.append((spec, new_text, len(changes)))
    total = sum(n for _, _, n in changed)
    print('mutate: rename-prefix: %s -> %s: %d entr%s in %d spec(s), %d field(s)%s'
          % (old, new, total, 'y' if total == 1 else 'ies', len(changed), fields,
             '' if write else ' (dry run: --write writes them)'))
    if not write or not changed:
        return 0
    for spec, text, _ in changed:
        with open(os.path.join(root, spec), 'w', encoding='utf-8') as f:
            f.write(text)
    return specs.check_specs([s for s, _, _ in changed], root)
