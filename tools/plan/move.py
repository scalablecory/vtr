"""Finding a plan item by its first line, and moving it word for word to another phase's
section under a "From phase N, <old parent>:" bullet (.claude/rules/plan.md, "Moving
items between phases"), refused when the move would change a review id's state."""
import collections
import os
import re
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.abspath(os.path.join(os.path.dirname(__file__), '..')))
import indexes  # noqa: E402

from . import items as P  # noqa: E402

HEADING = re.compile(r'^(#+)\s+(.*?)\s*$')
OPEN_FILES = ('plan/upkeep.md', 'plan/tools.md')  # searched beside the open phase files


class Found:
    """One item a search found: its file, phase, 0-based span [start, end) without
    trailing blank lines, the chain of its parent items (outermost first), and the
    heading of its section."""

    def __init__(self, rel, phase, item, start, end, parents, heading):
        self.rel, self.phase, self.item = rel, phase, item
        self.start, self.end, self.parents, self.heading = start, end, parents, heading
        self.parent_sentence = None


def search_files(root, done=False):
    """[(phase id or None, file)] searched: the open phase files, then plan/upkeep.md and
    plan/tools.md with its parts in plan/tools/; with done, plan/done/ and plan/adhoc/ too."""
    out = list(P.phase_files(root))
    out += [(None, rel) for rel in OPEN_FILES if os.path.exists(os.path.join(root, rel))]
    for sub in ('plan/tools',) + (('plan/done', 'plan/adhoc') if done else ()):
        d = os.path.join(root, sub)
        if os.path.isdir(d):
            for name in sorted(os.listdir(d)):
                if name.endswith('.md') and name != 'README.md':
                    m = P.PHASE_FILE.match(name)
                    out.append((m.group(1) if m else None, sub + '/' + name))
    return out


def span_end(lines, start, indent):
    """The end of the item at `start`: the next non-blank line no deeper than it, less the
    blank lines before that."""
    end = start + 1
    while end < len(lines) and not (lines[end].strip()
                                    and len(lines[end]) - len(lines[end].lstrip()) <= indent):
        end += 1
    while end > start + 1 and not lines[end - 1].strip():
        end -= 1
    return end


def heading_above(lines, i):
    for k in range(i, -1, -1):
        m = HEADING.match(lines[k])
        if m:
            return m.group(2)
    return ''


def first_line(lines, it):
    m = P.ITEM.match(lines[it.line - 1])
    return m.group(3) if m else ''


def find(root, needle, done=False):
    """[Found] of every item whose first line (or first paragraph as plain text) holds
    `needle`."""
    out = []
    flat = P.plain(needle)
    for phase, rel in search_files(root, done):
        text = P.read(root, rel)
        lines = text.splitlines()
        clear = P.unfenced(lines)

        def visit(its, chain):
            for it in its:
                full = P.plain(paragraph(clear, it))
                if needle in first_line(lines, it) or (flat and flat in full):
                    start = it.line - 1
                    f = Found(rel, phase, it, start, span_end(clear, start, it.indent),
                              chain, heading_above(clear, start))
                    # The parent's whole first sentence, which a label quotes uncut.
                    f.parent_sentence = (P.first_sentence(P.plain(paragraph(clear, chain[-1])))
                                         if chain else None)
                    out.append(f)
                visit(it.children, chain + [it])
        visit(P.parse(text), [])
    return out


def paragraph(lines, it):
    """An item's first paragraph: its line and the deeper lines wrapped under it."""
    words = [P.ITEM.match(lines[it.line - 1]).group(3)]
    for nxt in lines[it.line:]:
        if (not nxt.strip() or P.LIST_ITEM.match(nxt)
                or len(nxt) - len(nxt.lstrip()) <= it.indent):
            break
        words.append(nxt.strip())
    return ' '.join(words)


def mark(it):
    return '[x]' if it.ticked else '[ ]'


def describe(f):
    """The lines `find` prints for one item."""
    where = 'phase %s' % f.phase if f.phase else f.rel[len('plan/'):-len('.md')]
    out = ['%s:%d: %s %s (%s, "%s"; %d open sub-items)'
           % (f.rel, f.item.line, mark(f.item), f.item.text, where, f.heading,
              f.item.open_below())]
    for depth, p in enumerate(f.parents):
        out.append('  %sunder %s:%d %s %s' % ('  ' * depth, f.rel, p.line, mark(p), p.text))
    return out


def find_lines(root, needle, done=False):
    found = find(root, needle, done)
    out = [line for f in found for line in describe(f)]
    out.append('plan: find: %d item(s) match' % len(found))
    return len(found), out


# ---- move ----------------------------------------------------------------------------------

def target_file(root, target):
    """The plan file a target names: a phase id (12g), a path, or upkeep and tools."""
    if target.endswith('.md'):
        rel = target[target.find('plan/'):] if 'plan/' in target else 'plan/' + target
        if os.path.exists(os.path.join(root, rel)):
            return rel
    for pid, rel in P.phase_files(root):
        if pid == target:
            return rel
    if target in ('upkeep', 'tools'):
        return 'plan/%s.md' % target
    raise ValueError('no open phase or plan file %s' % target)


def section_end(lines, heading):
    """(heading index, index after the section's last non-blank line, index the section
    ends at) of the one section whose heading holds `heading`."""
    hits = [i for i, line in enumerate(lines)
            if HEADING.match(line) and heading in HEADING.match(line).group(2)]
    if len(hits) != 1:
        names = [HEADING.match(line).group(2) for line in lines if HEADING.match(line)]
        raise ValueError('%d headings hold "%s"; the headings are: %s'
                         % (len(hits), heading, '; '.join(names)))
    level = len(HEADING.match(lines[hits[0]]).group(1))
    stop = hits[0] + 1
    while stop < len(lines):
        m = HEADING.match(lines[stop])
        if m and len(m.group(1)) <= level:
            break
        stop += 1
    last = stop
    while last > hits[0] + 1 and not lines[last - 1].strip():
        last -= 1
    return hits[0], last, stop


def default_label(f):
    """"From phase N, <old parent>:" from the parent item's first sentence, or the
    section's heading for a top-level item."""
    source = 'phase %s' % f.phase if f.phase else f.rel
    parent = f.parent_sentence if f.parents else f.heading
    return 'From %s, %s:' % (source, parent.rstrip('.:;'))


def shift(lines, by):
    """lines indented by `by` columns more (fewer when negative); blank lines stay blank."""
    if by >= 0:
        return [(' ' * by + line) if line.strip() else '' for line in lines]
    return [line[-by:] if line.strip() else '' for line in lines]


def multiset(lines):
    return collections.Counter(line.strip() for line in lines if line.strip())


def plan_move(root, found, dest_rel, heading, label=None):
    """{file: new text} for moving `found` to `dest_rel`'s section `heading`, under the
    bullet `- LABEL` (default_label when None; an existing bullet of that text in the
    section takes the item at its end)."""
    label = label or default_label(found)
    texts = {rel: P.read(root, rel) for rel in {found.rel, dest_rel}}
    src = texts[found.rel].splitlines()
    block = shift(src[found.start:found.end], 2 - found.item.indent)
    rest = src[:found.start] + src[found.end:]
    if found.start < len(rest) and found.start > 0 and not rest[found.start - 1].strip() \
            and not rest[found.start].strip():
        del rest[found.start]  # the item stood between two blank lines: keep one
    dest = rest if dest_rel == found.rel else texts[dest_rel].splitlines()
    head, last, stop = section_end(dest, heading)
    bullet = '- ' + label
    k = next((i for i in range(head + 1, stop) if dest[i] == bullet), None)
    if k is not None:
        at = span_end(dest, k, 0)
        new = dest[:at] + block + dest[at:]
    else:
        pre = [] if not dest[last - 1].strip() or P.LIST_ITEM.match(dest[last - 1]) \
            or dest[last - 1].startswith(' ') else ['']
        tail = [''] if last < len(dest) and dest[last].strip() else []
        new = dest[:last] + pre + [bullet] + block + tail + dest[last:]
    out = {found.rel: '\n'.join(rest) + '\n', dest_rel: '\n'.join(new) + '\n'}
    moved = texts[found.rel].splitlines()[found.start:found.end]
    verify(texts, out, found.rel, dest_rel, moved, [] if k is not None else [bullet])
    return out, label


def verify(before, after, src, dest, moved, extra):
    """Raises ValueError unless, as multisets of lines without their indentation, `src`
    lost exactly the `moved` lines and `dest` gained exactly them and the `extra` lines
    (the label bullet when one was added): the move is word for word."""
    def delta(rel):
        return (multiset(before[rel].splitlines()), multiset(after[rel].splitlines()))
    want_lost, want_gained = multiset(moved), multiset(moved) + multiset(extra)
    if src == dest:
        old, new = delta(src)
        want_lost, want_gained = collections.Counter(), multiset(extra)
        lost, gained = old - new, new - old
    else:
        old, new = delta(src)
        lost = (old - new) + (new - old)  # a source line gained is as wrong as one lost
        old, new = delta(dest)
        gained = (new - old) + (old - new)
    if lost != want_lost or gained != want_gained:
        raise ValueError('the move is not word for word: %s lost %d line(s) for %d moved, '
                         '%s gained %d for %d' % (src, sum(lost.values()),
                                                  sum(want_lost.values()), dest,
                                                  sum(gained.values()),
                                                  sum(want_gained.values())))


def state_changes(root, new_texts):
    """[(id, before, after, report)] of the review ids a set of new plan texts changes
    between fixed, placed and not cited; and the ids whose place alone changes."""
    before = indexes.id_states(root)
    with tempfile.TemporaryDirectory() as d:
        shutil.copytree(os.path.join(root, 'plan'), os.path.join(d, 'plan'),
                        ignore=shutil.ignore_patterns('self-reviews'))
        for rel, text in new_texts.items():
            os.makedirs(os.path.dirname(os.path.join(d, rel)), exist_ok=True)
            with open(os.path.join(d, rel), 'w', encoding='utf-8') as f:
                f.write(text)
        after = indexes.id_states(d)
    changed, moved = [], []
    for key in sorted(before):
        a, b = before[key], after.get(key)
        if indexes.kind(a) != indexes.kind(b):
            changed.append((key[1], a, b, key[0]))
        elif a != b:
            moved.append((key[1], a, b, key[0]))
    return changed, moved


def move(root, needle, target, heading, label=None, under=None, write=False):
    """(exit status, lines to print) of `plan.py move`."""
    found = [f for f in find(root, needle)
             if under is None or any(under in first_line(P.read(root, f.rel).splitlines(), p)
                                     or under in p.text for p in f.parents)]
    if len(found) != 1:
        out = [line for f in found for line in describe(f)]
        return 1, out + ['plan: move: %d items match "%s"; give a longer first line or '
                         '--under PARENT' % (len(found), needle)]
    f = found[0]
    dest = target_file(root, target)
    texts, label = plan_move(root, f, dest, heading, label)
    changed, moved = state_changes(root, texts)
    n = f.end - f.start
    out = ['plan: move %s:%d (%d lines) to %s, "%s", under "- %s"'
           % (f.rel, f.item.line, n, dest, heading, label)]
    out += ['  %s: %s -> %s (%s)' % c for c in moved]
    if changed:
        out += ['  %s: %s -> %s (%s)' % c for c in changed]
        return 1, out + ['plan: move: refused: it changes the state of %d review id(s); '
                         'cite only ids open before the move (--label without them)'
                         % len(changed)]
    if not write:
        return 0, out + ['plan: move: dry run; --write applies it']
    for rel, text in texts.items():
        with open(os.path.join(root, rel), 'w', encoding='utf-8') as fh:
            fh.write(text)
    return 0, out + ['plan: move: written; run `tools/plan.py write` and, when a place '
                     'changed, `tools/indexes.py write reviews`']
