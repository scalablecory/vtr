"""Keeping the open plan files small: `settle` moves what is done to the file's record in
plan/done/, `out` a section to another file, `detail` a long item's text to a design note. All
are word for word; only links change, so that they lead where they led."""
import collections
import os
import re

from . import items as P
from . import move as M
from . import reorganize as R

KEEP = 3  # a done sub-item of an open item stays when it has no more lines than this
COUNT = re.compile(r'^\*(\d+) done: \[in full\]\([^)]*\)\.\*$')


def record(rel):
    """plan/phase-12m-x.md -> plan/done/phase-12m-x.md; plan/tools/e.md -> .../tools-e.md."""
    return 'plan/done/' + rel[len('plan/'):].replace('/', '-')


def carried(text, here, there):
    """text with its links as they must be when it stands in `there`; a link to a heading of
    its own file leads back to that file, whose headings stay."""
    back = os.path.relpath(here, os.path.dirname(there) or '.')
    text = R.relink(text, here, there, {})
    return re.sub(r'(\]\()(#[^)\s]+\))', lambda m: m.group(1) + back + m.group(2), text)


class Cut:
    """Lines [start, end) of the source that go, less the spans in `keep`; `stub` stays in
    their place. `under` is the parent's sentence for a sub-item."""

    def __init__(self, start, end, heading, keep=(), stub=None, under=None):
        self.start, self.end, self.heading = start, end, heading
        self.keep, self.stub, self.under = list(keep), stub, under
        self.count = 1  # whole items that go with it

    def lines(self):
        kept = {i for a, b in self.keep for i in range(a, b)}
        return [i for i in range(self.start, self.end) if i not in kept]


def cuts(lines, clear, rel):
    """[Cut] of what is done, in the file's order."""
    out = []

    def sentence(it):
        text = P.first_sentence(P.plain(M.paragraph(clear, it))).rstrip('.:;')
        return re.sub(r'\s+([,;)])', r'\1', P.REVIEW_ID.sub('', text)).replace('()', '').strip()

    def stub(it):
        return '%s- [x] %s (done: %s)' % (' ' * it.indent, it.text, record(rel))

    def visit(it, parent):
        start, end = it.line - 1, M.span_end(clear, it.line - 1, it.indent)
        head, under = M.heading_above(clear, start), sentence(parent) if parent else None
        marked = '(done: plan/done/' in M.paragraph(clear, it)
        if it.ticked and not it.open_below():
            if not parent:
                out.append(Cut(start, end, head))
            elif not marked and sum(1 for x in lines[start:end] if x.strip()) > KEEP:
                out.append(Cut(start, end, head, stub=stub(it), under=under))
            return
        still = [c for c in it.children if c.has_open()]
        if it.ticked and not marked:
            keep = [(c.line - 1, M.span_end(clear, c.line - 1, c.indent)) for c in still]
            cut = Cut(start, end, head, keep, stub(it), under)
            if sum(1 for i in cut.lines() if lines[i].strip()) > KEEP:
                out.append(cut)
                for c in still:
                    visit(c, it)
                return
        for c in it.children:
            visit(c, it)
    for it in P.parse('\n'.join(lines)):
        visit(it, None)
    return with_labels(lines, clear, out)


def with_labels(lines, clear, found):
    """`found`, where a bullet "- From phase N, ...:" all of whose items go, goes with them."""
    for k, line in enumerate(clear):
        if not line.startswith('- From '):
            continue
        end = M.span_end(clear, k, 0)
        inside = [c for c in found if k < c.start < end]
        gone = {i for c in inside if not c.stub for i in c.lines()}
        first = inside[0].start if inside else end
        label = ' '.join(clear[k:first]).rstrip()
        if inside and label.endswith(':') and all(
                i in gone or not clear[i].strip() for i in range(first, end)):
            at = found.index(inside[0])
            found[at:at + len(inside)] = [Cut(k, end, inside[0].heading)]
            found[at].count = len(inside)
    return found


def place(into, heading, block):
    """`into` (lines) with `block` at the end of the section named exactly `heading`, which is
    made when there is none."""
    clear = P.unfenced(into)
    at = next((i for i, x in enumerate(clear)
               if M.HEADING.match(x) and M.HEADING.match(x).group(2) == heading), None)
    if at is None:
        return into + ['', '## ' + heading, ''] + block
    end = next((i for i in range(at + 1, len(into)) if M.HEADING.match(clear[i])), len(into))
    last = end
    while last > at + 1 and not into[last - 1].strip():
        last -= 1
    return into[:last] + ([''] if last == at + 1 else []) + block + into[last:]


def settle(root, source, write=False):
    """(exit status, lines) of `plan.py settle`."""
    src = M.target_file(root, source)
    dest = record(src)
    lines = P.read(root, src).splitlines()
    clear = P.unfenced(lines)
    found = cuts(lines, clear, src)
    if not found:
        return 0, ['plan: settle: %s holds nothing that is done and long' % src]
    title = lines[0].lstrip('# ')
    into = (P.read(root, dest).splitlines() if os.path.exists(os.path.join(root, dest)) else
            ['# %s: what is done' % title, '', 'Moved word for word from [the open file](%s).'
             % os.path.relpath(src, 'plan/done')])
    stubs, counts, moved, added = {}, collections.Counter(), [], []
    label = None
    for c in found:
        block = [lines[i] for i in c.lines()]
        moved += block
        if c.under:
            block = M.shift(block, 2 - (len(block[0]) - len(block[0].lstrip())))
            if (c.heading, c.under) != label:
                block.insert(0, '- Under "%s":' % c.under)
                added.append(block[0])
            label = (c.heading, c.under)
        else:
            label = None
            if not c.stub:
                counts[c.heading] += c.count
        text = carried('\n'.join(block), src, dest).splitlines()
        into = place(into, c.heading, text)
        stubs[c.start] = c.stub
    gone = {i for c in found for i in c.lines()}
    rest = []
    for i, line in enumerate(lines):
        if stubs.get(i):
            rest.append(stubs[i])
        elif i in gone or (not line.strip() and rest and not rest[-1].strip()):
            continue
        else:
            rest.append(line)
    if M.multiset(rest) + M.multiset(moved) != M.multiset(lines) + M.multiset(
            [s for s in stubs.values() if s]):
        raise ValueError('settling %s is not word for word' % src)
    rest = counted(rest, counts, os.path.relpath(dest, os.path.dirname(src)))
    out = {src: '\n'.join(rest).rstrip('\n') + '\n', dest: '\n'.join(into).rstrip('\n') + '\n'}
    changed, _ = M.state_changes(root, out)
    report = ['plan: settle: %s: %d done item(s), %d lines to %s; %d KB left'
              % (src, len(found), len(gone), dest, len(out[src].encode('utf-8')) // 1024)]
    if changed:
        return 1, report + ['  %s: %s -> %s (%s)' % c for c in changed] + [
            'plan: settle: refused: it changes the state of review ids']
    if not write:
        return 0, report + ['plan: settle: dry run; --write applies it']
    R.save(root, out)
    return 0, report


def counted(lines, counts, link):
    """lines with "*N done: [in full](link).*" below each heading that lost whole items; one
    that is there already grows."""
    clear, out, i = P.unfenced(lines), [], 0
    left = dict(counts)
    while i < len(lines):
        out.append(lines[i])
        m = M.HEADING.match(clear[i])
        i += 1
        if not m or not left.get(m.group(2)):
            continue
        n = left.pop(m.group(2))
        while i < len(lines) and not lines[i].strip():
            i += 1
        old = COUNT.match(lines[i]) if i < len(lines) else None
        if old:
            n += int(old.group(1))
            i += 1
            while i < len(lines) and not lines[i].strip():
                i += 1
        out += ['', '*%d done: [in full](%s).*' % (n, link), '']
    return out


def detail(root, needle, target, title=None, write=False):
    """(exit status, lines) of `plan.py detail`: an open item's own text goes whole to the end
    of the design note `target`; its first paragraph stays, with a link, above its checkbox
    items."""
    found = [f for f in M.find(root, needle) if not f.item.ticked]
    if len(found) != 1:
        raise ValueError('%d open items match "%s"; give more of its first line'
                         % (len(found), needle))
    f = found[0]
    it, src = f.item, f.rel
    lines = P.read(root, src).splitlines()
    clear = P.unfenced(lines)
    spans = [(c.line - 1, M.span_end(clear, c.line - 1, c.indent)) for c in it.children]
    below = {i for a, b in spans for i in range(a, b)}
    first = f.start + 1
    while first < f.end and first not in below and clear[first].strip() and not (
            P.LIST_ITEM.match(clear[first])):
        first += 1
    own = [lines[i] for i in range(f.start, f.end) if i not in below]
    if not any(lines[i].strip() for i in range(first, f.end) if i not in below):
        return 1, ['plan: detail: %s:%d has no more than its first paragraph' % (src, it.line)]
    new = not os.path.exists(os.path.join(root, target))
    if new and not title:
        raise ValueError('%s is not there: give its --title' % target)
    into = (['# ' + title, '', 'Moved word for word from [the plan](%s).'
             % os.path.relpath(src, os.path.dirname(target))] if new else
            P.read(root, target).splitlines())
    deep = min(len(x) - len(x.lstrip()) for x in own[1:] if x.strip())
    text = [P.ITEM.match(own[0]).group(3)] + M.shift(own[1:], -deep)
    into += ['', '## ' + P.first_sentence(P.plain(M.paragraph(clear, it))).rstrip('.:;'), '']
    into += carried('\n'.join(text), src, target).splitlines()
    pad = ' ' * (it.indent + 2)
    rest = lines[:first] + ['', '%sIts whole text: [%s](%s).'
                            % (pad, target, os.path.relpath(target, os.path.dirname(src)))]
    for a, b in spans:
        rest += M.shift(lines[a:b], it.indent + 2 - (len(lines[a]) - len(lines[a].lstrip())))
    rest += lines[f.end:]
    texts = {src: '\n'.join(rest).rstrip('\n') + '\n', target: '\n'.join(into) + '\n'}
    changed, _ = M.state_changes(root, texts)
    report = ['plan: detail: %s:%d (%d lines) to %s' % (src, it.line, len(own), target)]
    if changed:
        return 1, report + ['  %s: %s -> %s (%s)' % c for c in changed] + [
            'plan: detail: refused: it changes the state of review ids']
    if not write:
        return 0, report + ['plan: detail: dry run; --write applies it']
    R.save(root, texts)
    return 0, report


def out(root, source, heading, target, title=None, bare=False, write=False):
    """(exit status, lines) of `plan.py out`: a section with all below it goes to the end of
    the file `target`, made with `title` when it is not there; its heading stays with a link,
    or goes too when bare."""
    src = source if source.endswith('.md') else M.target_file(root, source)
    text = P.read(root, src)
    lines = text.splitlines()
    clear = P.unfenced(lines)
    heads = [(i, M.HEADING.match(x)) for i, x in enumerate(clear) if M.HEADING.match(x)]
    hits = [(i, m) for i, m in heads if m.group(2) == heading]
    if len(hits) != 1:
        raise ValueError('%d headings of %s are "%s"; they are: %s'
                         % (len(hits), src, heading, '; '.join(m.group(2) for _, m in heads)))
    at, m = hits[0]
    end = next((i for i, x in heads if i > at and len(x.group(1)) <= len(m.group(1))),
               len(lines))
    block = lines[at:end]
    while not block[-1].strip():
        block.pop()
    new = not os.path.exists(os.path.join(root, target))
    if new and not title:
        raise ValueError('%s is not there: give its --title' % target)
    into = ['# ' + title] if new else P.read(root, target).splitlines()
    into += [''] + carried('\n'.join(block), src, target).splitlines()
    link = os.path.relpath(target, os.path.dirname(src) or '.')
    stay = [] if bare else [lines[at], '', 'In [%s](%s).' % (target, link), '']
    rest = lines[:at] + stay + lines[end:]
    texts = {src: '\n'.join(rest).rstrip('\n') + '\n', target: '\n'.join(into) + '\n'}
    changed, _ = M.state_changes(root, texts)
    report = ['plan: out: "%s" of %s (%d lines) to %s' % (heading, src, len(block), target)]
    if changed:
        return 1, report + ['  %s: %s -> %s (%s)' % c for c in changed] + [
            'plan: out: refused: it changes the state of review ids']
    if not write:
        return 0, report + ['plan: out: dry run; --write applies it']
    R.save(root, texts)
    return 0, report
