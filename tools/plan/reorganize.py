"""Reorganizing the plan without losing anything: a section moved to another phase, a phase
closed with every link to it mended, a census of the open items against a commit, and the
one page that an item is started from."""
import collections
import os
import re
import subprocess

from . import items as P
from . import move as M

LINK = re.compile(r'(\]\()([^)\s#]+)((?:#[^)\s]*)?\))')
RECORDS = re.compile(r'plan/(done|reviews|self-reviews)/')  # their words stay as they are
DROPS = 'plan/done/dropped.md'
DROP = re.compile(r'^- (?:phase )?(\w+): "(.+?)": (\S.*)$')


# ---- section -------------------------------------------------------------------------------

def own_section(lines, heading):
    """[start, end) of the one section whose heading is, or else holds, `heading`: up to the
    next heading of any level."""
    clear = P.unfenced(lines)
    heads = [(i, M.HEADING.match(line).group(2)) for i, line in enumerate(clear)
             if M.HEADING.match(line)]
    hits = [i for i, h in heads if h == heading] or [i for i, h in heads if heading in h]
    if len(hits) != 1:
        raise ValueError('%d headings hold "%s"; the headings are: %s'
                         % (len(hits), heading, '; '.join(h for _, h in heads)))
    end = next((i for i, _ in heads if i > hits[0]), len(lines))
    return hits[0], end


def items_end(lines, rel):
    """The index after the last non-blank line of the file's `## Items`."""
    clear = P.unfenced(lines)
    at = next((i for i, line in enumerate(clear) if line.rstrip() == '## Items'), None)
    if at is None:
        raise ValueError('%s has no heading `## Items`' % rel)
    end = next((i for i in range(at + 1, len(lines)) if re.match(r'##? ', clear[i])), len(lines))
    while end > at + 1 and not lines[end - 1].strip():
        end -= 1
    return end


def section(root, source, heading, target, title=None, write=False):
    """(exit status, lines) of `plan.py section`: moves a section's own text, word for word,
    to the end of the target's "Items", as a heading of the third level."""
    src, dest = M.target_file(root, source), M.target_file(root, target)
    if src == dest:
        raise ValueError('%s is the source and the target' % src)
    texts = {rel: P.read(root, rel) for rel in (src, dest)}
    lines = texts[src].splitlines()
    start, end = own_section(lines, heading)
    old = lines[start]
    body = lines[start + 1:end]
    while body and not body[0].strip():
        body.pop(0)
    while body and not body[-1].strip():
        body.pop()
    new_head = '### %s (from phase %s)' % (title or M.HEADING.match(old).group(2),
                                          dict((r, p) for p, r in P.phase_files(root))[src])
    into = texts[dest].splitlines()
    last = items_end(into, dest)
    new = into[:last] + ['', new_head, ''] + body + into[last:]
    rest = lines[:start] + lines[end:]
    out = {src: '\n'.join(rest).rstrip('\n') + '\n', dest: '\n'.join(new).rstrip('\n') + '\n'}
    lost = M.multiset(lines) - M.multiset(rest)
    gained = M.multiset(new) - M.multiset(into)
    if lost != M.multiset(body + [old]) or gained != M.multiset(body + [new_head]):
        raise ValueError('the move of "%s" is not word for word' % heading)
    changed, moved = M.state_changes(root, out)
    report = ['plan: section "%s" of %s (%d lines) to %s' % (heading, src, len(body), dest)]
    if changed:
        return 1, report + ['  %s: %s -> %s (%s)' % c for c in changed] + [
            'plan: section: refused: it changes the state of review ids']
    if not write:
        return 0, report + ['plan: section: dry run; --write applies it']
    save(root, out)
    return 0, report


def save(root, texts):
    for rel, text in texts.items():
        os.makedirs(os.path.dirname(os.path.join(root, rel)) or root, exist_ok=True)
        with open(os.path.join(root, rel), 'w', encoding='utf-8') as f:
            f.write(text)


# ---- close ---------------------------------------------------------------------------------

def relink(text, here, there, renamed):
    """text with its Markdown links mended: it stood at `here` and stands at `there`, and
    `renamed` maps each moved file to its new place."""
    def mend(m):
        target = m.group(2)
        if re.match(r'[a-z]+:', target) or target.startswith('/'):
            return m.group(0)
        full = os.path.normpath(os.path.join(os.path.dirname(here), target))
        if here == there and full not in renamed:
            return m.group(0)
        full = renamed.get(full, full)
        return m.group(1) + os.path.relpath(full, os.path.dirname(there) or '.') + m.group(3)
    return LINK.sub(mend, text)


def tracked(root):
    out = subprocess.run(['git', '-C', root, 'ls-files', '-z'], capture_output=True, text=True,
                         check=True).stdout
    return [f for f in out.split('\0') if f]


def close(root, pid, write=False):
    """(exit status, lines) of `plan.py close`: a phase without open items goes to plan/done/
    and every link and path to it with it. What the records say stays; their links are
    mended."""
    rel = M.target_file(root, pid)
    n = P.counts(P.parse(P.read(root, rel)))
    if n[0] + n[1]:
        return 1, ['plan: close: %s has %d open items; move them first' % (rel, n[0] + n[1])]
    new = rel.replace('plan/', 'plan/done/', 1)
    if os.path.exists(os.path.join(root, new)):
        return 1, ['plan: close: %s is there already, with what was done before: move the '
                   'rest there with `tools/plan.py out`, then `git rm %s`' % (new, rel)]
    texts = {new: relink(P.read(root, rel), rel, new, {rel: new})}
    name = os.path.basename(rel).encode()
    for f in tracked(root):
        path = os.path.join(root, f)
        if f == rel or not os.path.isfile(path) or os.path.islink(path):
            continue
        with open(path, 'rb') as fh:
            raw = fh.read()
        if name not in raw:
            continue
        try:
            old = raw.decode('utf-8')
        except UnicodeDecodeError:
            continue
        text = relink(old, f, f, {rel: new}) if f.endswith('.md') else old
        if not RECORDS.match(f):
            text = re.sub(r'(?<![\w/.-])' + re.escape(rel), new, text)
        if text != old:
            texts[f] = text
    out = ['plan: close: %s -> %s' % (rel, new)] + ['  ' + f for f in sorted(texts) if f != new]
    if not write:
        return 0, out + ['plan: close: dry run; --write applies it']
    subprocess.run(['git', '-C', root, 'mv', rel, new], check=True)
    save(root, texts)
    return 0, out


# ---- census --------------------------------------------------------------------------------

def own_text(lines, clear, it):
    """The item's lines without those of its checkbox sub-items, as one string."""
    drop = set()
    for c in it.children:
        drop.update(range(c.line - 1, M.span_end(clear, c.line - 1, c.indent)))
    return ' '.join(lines[i].strip() for i in range(it.line - 1, M.span_end(clear, it.line - 1,
                                                                             it.indent))
                    if i not in drop)


def entries(rel, text):
    """[(file, ticked, first paragraph, own text)] of every item of one plan file."""
    lines = text.splitlines()
    clear = P.unfenced(lines)
    return [(rel, it.ticked, P.plain(M.paragraph(clear, it)), own_text(lines, clear, it))
            for it in P.walk(P.parse(text))]


def plan_name(rel):
    m = P.PHASE_FILE.match(os.path.basename(rel))
    return m.group(1) if m else os.path.basename(rel)[:-len('.md')]


HELD = re.compile(r'plan/(phase-[^/]*|upkeep|tools(/[^/]*)?)\.md$')
NOW = re.compile(r'plan/(phase-[^/]*|upkeep|tools(/[^/]*)?|done/[^/]*|adhoc/[^/]*)\.md$')


def at_revision(root, rev):
    names = subprocess.run(['git', '-C', root, 'ls-tree', '-r', '--name-only', rev, 'plan/'],
                           capture_output=True, text=True)
    if names.returncode:
        raise ValueError('no commit %s: %s' % (rev, names.stderr.strip()))
    out = []
    for rel in filter(HELD.match, names.stdout.splitlines()):
        text = subprocess.run(['git', '-C', root, 'show', '%s:%s' % (rev, rel)],
                              capture_output=True, text=True, check=True).stdout
        out += entries(rel, text)
    return out


def in_tree(root):
    out = []
    for d, _, names in os.walk(os.path.join(root, 'plan')):
        for name in sorted(names):
            rel = os.path.relpath(os.path.join(d, name), root)
            if NOW.match(rel):
                out += entries(rel, P.read(root, rel))
    return out


def drops(root):
    """[(phase or file, first words, reason)] of plan/done/dropped.md."""
    if not os.path.exists(os.path.join(root, DROPS)):
        return []
    out = []
    for line in P.read(root, DROPS).splitlines():
        m = DROP.match(line)
        if m:
            out.append(m.groups())
        elif line.startswith('- '):
            raise ValueError('%s: want `- 12h: "first words": reason`, not: %s' % (DROPS, line))
    return out


def census(root, rev):
    """(exit status, lines) of `plan.py census`: every item open at `rev` is open now, or was
    done since, or is a drop with its reason; and the open text that became shorter."""
    before = [e for e in at_revision(root, rev) if not e[1]]
    pool = collections.defaultdict(list)
    for e in in_tree(root):
        pool[e[2]].append(e)
    left = list(drops(root))
    flow, lost, shorter, done, dropped = collections.Counter(), [], [], 0, 0
    for rel, _, para, own in before:
        # The one that stayed first, then an open one, then a ticked one.
        same = sorted(pool[para], key=lambda e: (e[1], e[0] != rel, -len(e[3])))
        if same:
            e = same[0]
            pool[para].remove(e)
            if e[1]:
                done += 1
                continue
            flow[plan_name(rel), plan_name(e[0])] += 1
            if len(e[3]) < len(own):
                shorter.append((len(own) - len(e[3]), rel, e[0], P.one_line(para, 70)))
            continue
        hit = next((d for d in left if d[0] == plan_name(rel) and para.startswith(d[1])), None)
        if hit:
            left.remove(hit)
            dropped += 1
        else:
            lost.append('%s: %s' % (rel, P.one_line(para)))
    out = []
    for a in dict.fromkeys(a for a, _ in flow):
        to = [(n, b) for (x, b), n in flow.items() if x == a]
        if [b for _, b in to] != [a]:
            out.append('%s: %s' % (a, ', '.join('%s %d' % (b, n)
                                                for n, b in sorted(to, reverse=True))))
    out += ['shorter by %d: %s -> %s: %s' % s for s in sorted(shorter, reverse=True)]
    out += ['LOST %s' % x for x in lost]
    out += ['a drop that names no open item of %s: %s: %s' % (rev, d[0], d[1]) for d in left]
    out.append('plan: census: %d open at %s: %d open now, %d done since, %d dropped with a '
               'reason, %d lost' % (len(before), rev, sum(flow.values()), done, dropped,
                                    len(lost)))
    return (1 if lost or left else 0), out


# ---- start ---------------------------------------------------------------------------------

def start(root, needle):
    """(exit status, lines) of `plan.py start`: what an agent reads before one item."""
    found = [f for f in M.find(root, needle) if f.phase]
    if len(found) != 1:
        return 1, [line for f in found for line in M.describe(f)] + [
            'plan: start: %d items match "%s"; give a longer first line' % (len(found), needle)]
    f = found[0]
    out = []
    stones = [m for m, pids in P.milestones(root).items() if f.phase in pids]
    for line in P.read(root, 'PLAN.md').splitlines():
        m = P.MILESTONE_ROW.match(line)
        if m and m.group(1) in stones:
            out += [' '.join(c.strip() for c in line.strip('|').split('|')[:2]), '']
    lines = P.read(root, f.rel).splitlines()
    clear = P.unfenced(lines)
    for i, line in enumerate(clear):
        m = M.HEADING.match(line)
        if m and i and m.group(2) in ('Items', f.heading):
            break
        out.append(lines[i])
    out += ['## The item (%s:%d, "%s")' % (f.rel, f.item.line, f.heading), '']
    out += ['Under: ' + p.text for p in f.parents] + lines[f.start:f.end]
    claims = os.path.join(root, 'plan/claims.md')
    if os.path.exists(claims):
        text = P.read(root, 'plan/claims.md')
        word = re.compile(r'\b(phase )?%s\b' % re.escape(f.phase))
        named = [c for c in re.split(r'\n(?=- )', text)
                 if c.startswith('- **') and word.search(c)]
        out += ['', '## Claims that name phase %s' % f.phase, '']
        out += [P.plain(c.split('\n  -')[0])[:300] for c in named] or ['none']
    return 0, out
