"""The plan as data: each open phase file's checkbox items as a tree, and the order and
milestones PLAN.md's tables give the phases."""
import os
import re

ITEM = re.compile(r'^(\s*)[-*+] \[([ xX])\] ?(.*)$')
LIST_ITEM = re.compile(r'^\s*(?:[-*+]|\d+\.) ')
FENCE = re.compile(r'^\s*(```|~~~)')
PHASE_FILE = re.compile(r'^phase-0*(\d+[a-z]?)-.*\.md$')
STATUS_ROW = re.compile(r'^\| \[([^\]]+)\]\((plan/(?:done/)?phase-[^)]+\.md)\) \|(.*)\|\s*$')
MILESTONE_ROW = re.compile(r'^\| (?:\*\*)?(M\d+[a-z]?)\b.*\|([^|]*)\|\s*$')
REVIEW_ID = re.compile(r'(?<![\w-])([A-Z][A-Z0-9]*-[A-Z]*\d+)\b')
WIDTH = 100


class Item:
    """One checkbox item: its line (1-based), indentation, tick, one-line text and
    checkbox sub-items."""

    def __init__(self, line, indent, ticked, text, ids=()):
        self.line, self.indent, self.ticked, self.text = line, indent, ticked, text
        self.ids = list(ids)  # the review ids its first paragraph cites (P10T-5, GAP-11)
        self.children = []

    def open_below(self):
        """The unticked checkbox items under this one, at any depth."""
        return sum((not c.ticked) + c.open_below() for c in self.children)

    def has_open(self):
        return not self.ticked or self.open_below() > 0


def unfenced(lines):
    """lines with every line of fenced code (its fences included) blanked."""
    out, fence = [], None
    for line in lines:
        m = FENCE.match(line)
        if m and (fence is None or m.group(1) == fence):
            fence = m.group(1) if fence is None else None
            out.append('')
        else:
            out.append('' if fence else line)
    return out


def plain(text):
    """Markdown reduced to plain text: a link becomes its text, code spans and emphasis
    lose their marks, so a cut never leaves a span open and no path is cited twice."""
    text = re.sub(r'!?\[((?:[^\[\]]|\[[^\]]*\])*)\]\([^)]*\)', r'\1', text)
    return ' '.join(text.replace('`', '').replace('**', '').split())


LABEL = 12  # a stop this close to the start ends a label (`E3.`, `json:`), not a sentence


def first_sentence(text):
    """text up to its first `.` or `:` outside parentheses that ends a word, past a
    leading label."""
    depth = 0
    for k, ch in enumerate(text):
        if ch == '(':
            depth += 1
        elif ch == ')':
            depth = max(0, depth - 1)
        elif ch in '.:' and depth == 0 and (k + 1 == len(text) or text[k + 1] == ' '):
            if k >= LABEL and not text[:k + 1].endswith(('e.g.', 'i.e.')):
                return text[:k + 1]
    return text


def one_line(text, width=WIDTH):
    """An item's first sentence, cut at a word to width characters."""
    text = first_sentence(text)
    if len(text) > width:
        text = text[:width - 3].rsplit(' ', 1)[0].rstrip(',;:(') + '...'
    return text


def parse(text, width=WIDTH):
    """[Item] of the top-level checkbox items in a Markdown text (those under no other
    checkbox item), each with its sub-items; checkboxes in fenced code are not items."""
    lines = unfenced(text.splitlines())
    top, stack = [], []
    for i, line in enumerate(lines):
        if not line.strip():
            continue
        indent = len(line) - len(line.lstrip())
        m = ITEM.match(line)
        if not m:
            while stack and indent <= stack[-1][0]:
                stack.pop()
            continue
        while stack and stack[-1][0] >= indent:
            stack.pop()
        words = [m.group(3)]
        for nxt in lines[i + 1:]:  # the wrapped lines of its first paragraph
            if (not nxt.strip() or LIST_ITEM.match(nxt)
                    or len(nxt) - len(nxt.lstrip()) <= indent):
                break
            words.append(nxt)
        full = plain(' '.join(words))
        ids = dict.fromkeys(REVIEW_ID.findall(full))
        item = Item(i + 1, indent, m.group(2) != ' ', one_line(full, width), ids)
        (stack[-1][1].children if stack else top).append(item)
        stack.append((indent, item))
    return top


def walk(items):
    for it in items:
        yield it
        yield from walk(it.children)


def counts(items):
    """(open top-level items, open sub-items, ticked items)."""
    open_top = sum(not it.ticked for it in items)
    all_items = list(walk(items))
    open_all = sum(not it.ticked for it in all_items)
    return open_top, open_all - open_top, len(all_items) - open_all


def read(root, rel):
    with open(os.path.join(root, rel), encoding='utf-8') as f:
        return f.read()


def status_rows(root):
    """[(phase id, file, status cell)] of PLAN.md's status table, in its order."""
    out = []
    for line in read(root, 'PLAN.md').splitlines():
        m = STATUS_ROW.match(line)
        if m:
            out.append((m.group(1), m.group(2), m.group(3).split('|')[-1].strip()))
    return out


def phase_files(root):
    """[(phase id, file)] of the open phase files (plan/phase-*.md), in the status table's
    order; a file the table does not link comes last, by name."""
    rows = {path: pid for pid, path, _ in status_rows(root)}
    order = {path: k for k, (_, path, _) in enumerate(status_rows(root))}
    out = []
    for name in sorted(os.listdir(os.path.join(root, 'plan'))):
        m = PHASE_FILE.match(name)
        if m:
            rel = 'plan/' + name
            out.append((order.get(rel, len(order)), rows.get(rel, m.group(1)), rel))
    return [(pid, rel) for _, pid, rel in sorted(out)]


def milestone_phases(cell, order):
    """The phase ids a milestone table's Phase cell names: `6`, `10–13k` (a range in the
    status table's order), `10–13k (all but 14, 15)` (from the first one on, but those)."""
    cell = cell.replace('–', '-')
    head = cell.split('(')[0]
    named = []
    for tok in head.split(','):
        r = re.match(r'\s*(\w+)\s*-\s*(\w+)\s*$', tok)
        if r and r.group(1) in order and r.group(2) in order:
            named += order[order.index(r.group(1)):order.index(r.group(2)) + 1]
        elif tok.strip() in order:
            named.append(tok.strip())
    but = re.search(r'all but ([^)]*)', cell)
    if but:
        skip = set(re.findall(r'\w+', but.group(1)))
        start = order.index(named[0]) if named else 0
        named = [p for p in order[start:] if p not in skip]
    return named


def milestones(root):
    """{milestone: [phase id]} from PLAN.md's milestone table."""
    order = [pid for pid, _, _ in status_rows(root)]
    out = {}
    for line in read(root, 'PLAN.md').splitlines():
        m = MILESTONE_ROW.match(line)
        if m and not STATUS_ROW.match(line):
            out[m.group(1)] = milestone_phases(m.group(2), order)
    return out
