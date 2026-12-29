"""The size and the shape of the plan's files, with a ratchet for those that are not there yet:
tools/plan/over.json, which may only shrink.

A phase file has at most PHASE_KB; it says when it is reached; its items are under `## Items`,
after which only OWNER and NOTES come; and an open item has at most ITEM_LINES lines of its
own (its sub-items not counted), the rest in a design note that it links. What stands before
`## Items` is free: the goal, what holds for every item, a design."""
import json
import os
import re

from . import items as P
from . import move as M

RATCHET = 'tools/plan/over.json'
PHASE_KB = 40
HOT_KB = {'PLAN.md': 12, 'plan/milestones.md': 12, 'plan/rules.md': 26, 'plan/claims.md': 10,
          'plan/tools.md': 10, 'plan/upkeep.md': 30, 'plan/briefs/windows-pc-notes.md': 10}
ITEM_LINES = 25
ITEMS, OWNER, NOTES = 'Items', "The owner's part", 'Notes'
WORDS = {'reached': 'it has no "**Reached when**"',
         'items': 'it has no heading `## Items`',
         'after': 'after `## Items` only "## %s" and "## %s" come, in this order' % (OWNER, NOTES),
         'outside': 'an open item stands outside `## Items` and "## %s"' % OWNER}


def limits(root):
    """{file: KB at most} of every plan file that has a limit."""
    out = {rel: PHASE_KB for _, rel in P.phase_files(root)}
    out.update({rel: kb for rel, kb in HOT_KB.items() if os.path.exists(os.path.join(root, rel))})
    parts = os.path.join(root, 'plan/tools')
    if os.path.isdir(parts):
        out.update({'plan/tools/' + n: PHASE_KB for n in sorted(os.listdir(parts))
                    if n.endswith('.md')})
    return out


def own_lines(clear, it):
    """How many lines with text an item has, those of its checkbox sub-items not counted."""
    drop = set()
    for c in it.children:
        drop.update(range(c.line - 1, M.span_end(clear, c.line - 1, c.indent)))
    return sum(1 for i in range(it.line - 1, M.span_end(clear, it.line - 1, it.indent))
               if i not in drop and clear[i].strip())


def long_items(text):
    """The lines at which open items of more than ITEM_LINES begin."""
    clear = P.unfenced(text.splitlines())
    return [it.line for it in P.walk(P.parse(text))
            if not it.ticked and own_lines(clear, it) > ITEM_LINES]


def faults(text):
    """The names in WORDS of what a phase file's shape lacks."""
    clear = P.unfenced(text.splitlines())
    heads = [(i + 1, line[3:].strip()) for i, line in enumerate(clear) if line.startswith('## ')]
    names = [h for _, h in heads]
    out = set()
    if '**Reached when**' not in text:
        out.add('reached')
    if ITEMS not in names:
        out.add('items')
    else:
        after = names[names.index(ITEMS) + 1:]
        if after not in ([], [OWNER], [NOTES], [OWNER, NOTES]):
            out.add('after')
    for it in P.walk(P.parse(text)):
        section = next((h for line, h in reversed(heads) if line < it.line), '')
        if not it.ticked and section not in (ITEMS, OWNER):
            out.add('outside')
    return sorted(out)


def measure(root):
    """{file: {"kb": n, "long": n, "shape": [..]}} of each file that is over a limit; a key
    is there only where the file is over."""
    out = {}
    for rel, most in limits(root).items():
        text = P.read(root, rel)
        kb = -(-len(text.encode('utf-8')) // 1024)
        over = {'kb': kb} if kb > most else {}
        long = len(long_items(text))
        if long:
            over['long'] = long
        if re.match(r'plan/phase-', rel) and faults(text):
            over['shape'] = faults(text)
        if over:
            out[rel] = over
    return out


def listed(root):
    path = os.path.join(root, RATCHET)
    if not os.path.exists(path):
        return {}
    with open(path, encoding='utf-8') as f:
        return json.load(f)


def worse(now, was):
    """What of `now` is over what the ratchet allows a file, as {key: value}."""
    out = {k: now[k] for k in ('kb', 'long') if now.get(k, 0) > was.get(k, 0)}
    new = sorted(set(now.get('shape', [])) - set(was.get('shape', [])))
    if new:
        out['shape'] = new
    return out


def check(root):
    """The problems: a file over a limit and over its entry, or an entry that is not needed at
    its height any more."""
    now, was, most, out = measure(root), listed(root), limits(root), []
    for rel, m in sorted(now.items()):
        bad = worse(m, was.get(rel, {}))
        if 'kb' in bad:
            out.append('%s has %d KB, over its %d: move what is done with `tools/plan.py settle`, '
                       'and a section with `tools/plan.py out`'
                       % (rel, m['kb'], max(most[rel], was.get(rel, {}).get('kb', 0))))
        if 'long' in bad:
            out.append('%s has %d open item(s) of more than %d lines, at line %s: move the text '
                       'to a design note with `tools/plan.py detail`'
                       % (rel, m['long'], ITEM_LINES,
                          ', '.join('%d' % n for n in long_items(P.read(root, rel)))))
        out += ['%s: %s' % (rel, WORDS[k]) for k in bad.get('shape', [])]
    if not out and tightened(now, was) != was:
        out.append('%s allows more than the plan needs: run `tools/plan.py write`' % RATCHET)
    return out


def tightened(now, was):
    """The ratchet with each entry at what its file has now, never above what it was."""
    out = {}
    for rel, old in was.items():
        m = now.get(rel, {})
        entry = {k: min(m[k], old[k]) for k in ('kb', 'long') if k in m and k in old}
        shape = sorted(set(m.get('shape', [])) & set(old.get('shape', [])))
        if shape:
            entry['shape'] = shape
        if entry:
            out[rel] = entry
    return out


def write(root):
    """Shrinks the ratchet to what the files need; true when it changed."""
    was = listed(root)
    new = tightened(measure(root), was)
    if new == was:
        return False
    lines = ['  %s: %s' % (json.dumps(rel), json.dumps(new[rel])) for rel in sorted(new)]
    with open(os.path.join(root, RATCHET), 'w', encoding='utf-8') as f:
        f.write('{\n' + ',\n'.join(lines) + '\n}\n' if lines else '{}\n')
    return True
