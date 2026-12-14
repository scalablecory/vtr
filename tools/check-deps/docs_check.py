#!/usr/bin/env python3
"""Checks of the documents that need no build tree (`tools/ci.sh deps`).

    docs_check.py [--root DIR] [rows] [links] [paths] [ticks]   (all when none is named)
    docs_check.py --prune    drop the entries of missing-paths.json no longer missing

rows (review AW-1, B1): every component directory has a row in its parent README.
  A directory under `libraries/<area>/` is named in the `<area>/` row of
  `libraries/README.md` (a comma or semicolon list); a directory under `hal/` has a
  `` `<name>/` `` row in `hal/README.md`, and one under a backend (`hal/linux/<name>`)
  is named in backticks in its backend's row; a directory under `platforms/` or
  `examples/` leads a table row or a list item of its README with `` `<name>` ``.
links (AW-40, B6): every relative link in a tracked Markdown file names a file or
  directory that exists, and its `#anchor`, a heading of that file (GitHub's slug) or an
  `<a id>`/`<a name>` in it. Links inside code spans and fenced code are not links.
paths (B6): a code span that names a repository path (it starts with a top-level
  directory, with no pattern characters) names something that exists, from the root, the
  file's directory or, for `tests/`, `examples/` and `benchmarks/`, some component.
  Reviews, self-reviews and `plan/history.md` are records and exempt; today's misses are
  listed in `missing-paths.json` (a ratchet).
ticks (AW-37, B7): a ticked item (`- [x]`) in `plan/phase-*.md` or `plan/upkeep.md`
  whose own text, not its sub-items', says `partial:` or `untested`. The gap belongs in
  an unticked sub-item (phase 13h A7's form). A code span that is only the word
  (`` `partial:` ``) mentions it and does not count.

Output: one line per problem with its remedy and an example, then a summary line.
"""
import fnmatch
import json
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PREFIX = 'docs-check: '


def tracked(root, pattern):
    """Tracked files matching a git pathspec, and untracked ones git does not ignore, so a new
    document is checked before `git add`; every file below root if root is no checkout
    (the unit tests' temporary trees)."""
    try:
        out = subprocess.run(['git', 'ls-files', '-z', '--cached', '--others',
                              '--exclude-standard', pattern], cwd=root, check=True,
                             capture_output=True, text=True).stdout
        return sorted({p for p in out.split('\0') if p})  # a conflicted file is listed 3x
    except (subprocess.CalledProcessError, FileNotFoundError):
        found = []
        for d, dirs, files in os.walk(root):
            dirs[:] = [x for x in dirs if not x.startswith('.') and x != 'build']
            found += [os.path.relpath(os.path.join(d, f), root) for f in files]
        return sorted(f for f in found if fnmatch.fnmatch(f, pattern))  # '*' spans '/'


def read(root, rel):
    with open(os.path.join(root, rel), encoding='utf-8', errors='replace') as f:
        return f.read()


# ---- rows (B1) ----------------------------------------------------------------------------

TICK = re.compile(r'`([^`]+)`')


def cells(line):
    return [c.strip() for c in line.strip().strip('|').split('|')]


def table_rows(text):
    """{key: rest of the row} for each table row whose first cell is a code span."""
    rows = {}
    for line in text.splitlines():
        if line.lstrip().startswith('|'):
            c = cells(line)
            m = TICK.search(c[0]) if c else None
            if m and c[0].startswith(('`', '[`')):
                rows.setdefault(m.group(1), ' | '.join(c[1:]))
    return rows


def leading_names(text):
    """The names that lead a table row or a list item: `name`, [`name`](...), `name/`."""
    names = set()
    for line in text.splitlines():
        m = re.match(r'\s*(?:\|\s*|[-*]\s+)\[?`([^`]+)`', line)
        if m:
            names.add(m.group(1).rstrip('/'))
    return names


def list_names(cell):
    """The names of a comma or semicolon list: the first word of each piece."""
    names = set()
    for piece in re.split(r'[,;]', cell):
        m = re.match(r'\s*`?([\w.-]+)', piece)
        if m:
            names.add(m.group(1))
    return names


def component_dirs(root, parent):
    base = os.path.join(root, parent)
    if not os.path.isdir(base):
        return []
    return sorted(d for d in os.listdir(base)
                  if os.path.isdir(os.path.join(base, d)) and not d.startswith('.'))


def check_rows(root):
    errors = []

    def missing(path, readme, how, example):
        errors.append('%s: no row in %s; add %s (as `%s` has)' % (path, readme, how, example))

    readme = 'libraries/README.md'
    rows = table_rows(read(root, readme)) if os.path.exists(os.path.join(root, readme)) else {}
    for area in component_dirs(root, 'libraries'):
        listed = list_names(rows.get(area + '/', ''))
        for name in component_dirs(root, 'libraries/' + area):
            if name not in listed:
                missing('libraries/%s/%s' % (area, name), readme,
                        'it to the `%s/` row of the Areas table' % area, 'libraries/net/tcp')
    readme = 'hal/README.md'
    rows = table_rows(read(root, readme)) if os.path.exists(os.path.join(root, readme)) else {}
    for name in component_dirs(root, 'hal'):
        if name + '/' not in rows:
            missing('hal/' + name, readme, 'a `| `%s/` | ... |` row' % name, 'hal/virtio')
        elif not os.path.exists(os.path.join(root, 'hal', name, 'CMakeLists.txt')):
            # A backend: its components are named in backticks in its row.
            listed = set(TICK.findall(rows[name + '/']))
            for sub in component_dirs(root, 'hal/' + name):
                if sub not in listed:
                    missing('hal/%s/%s' % (name, sub), readme,
                            '`%s` to the `%s/` row' % (sub, name), 'hal/linux/uring')
    for parent, example in (('platforms', 'platforms/x86_64-uefi'),
                            ('examples', 'examples/web-app')):
        readme = parent + '/README.md'
        path = os.path.join(root, readme)
        names = leading_names(read(root, readme)) if os.path.exists(path) else set()
        for name in component_dirs(root, parent):
            if name not in names:
                missing('%s/%s' % (parent, name), readme,
                        'a row or list item that starts with `%s`' % name, example)
    return errors


# ---- links and anchors (B6) ---------------------------------------------------------------

FENCE = re.compile(r'^\s*(```|~~~)')
CODE_SPAN = re.compile(r'(`+)(?:(?!\1).)+?\1')
LINK = re.compile(r'!?\[(?:[^\[\]]|\[[^\]]*\])*\]\(\s*<?([^)\s>]+)>?(?:\s+"[^"]*")?\s*\)')
HTML_ANCHOR = re.compile(r'<a\s+(?:id|name)\s*=\s*"?([^"\s>]+)', re.I)
HEADING = re.compile(r'^\s{0,3}(#{1,6})\s+(.*?)\s*#*\s*$')


def prose_lines(text):
    """(line number, line) outside fenced code, with code spans blanked."""
    fence = None
    for i, line in enumerate(text.splitlines(), 1):
        m = FENCE.match(line)
        if m:
            if fence is None:
                fence = m.group(1)
            elif m.group(1) == fence:
                fence = None
            continue
        if fence is None:
            yield i, CODE_SPAN.sub(lambda s: ' ' * len(s.group(0)), line)


def slug(heading):
    """GitHub's anchor for a heading's text."""
    text = re.sub(r'!?\[([^\]]*)\]\([^)]*\)', r'\1', heading)  # a link counts as its text
    text = re.sub(r'<[^>]+>', '', text).lower()
    text = re.sub(r'[^\w\- ]', '', text)
    return text.replace(' ', '-')


def anchors(text):
    """Every anchor a file defines: heading slugs (a repeat gains -1, -2, ...) and HTML ids."""
    seen = {}
    out = set()
    fence = None
    for line in text.splitlines():
        m = FENCE.match(line)
        if m:
            fence = m.group(1) if fence is None else (None if m.group(1) == fence else fence)
            continue
        if fence:
            continue
        out.update(HTML_ANCHOR.findall(line))
        h = HEADING.match(line)
        if h:
            s = slug(h.group(2))
            n = seen.get(s, 0)
            seen[s] = n + 1
            out.add(s if n == 0 else '%s-%d' % (s, n))
    return out


def check_links(root, files=None):
    errors = []
    files = tracked(root, '*.md') if files is None else files
    cache = {}

    def defined(rel):
        if rel not in cache:
            cache[rel] = anchors(read(root, rel))
        return cache[rel]

    for rel in files:
        for i, line in prose_lines(read(root, rel)):
            for m in LINK.finditer(line):
                target = m.group(1)
                if re.match(r'[a-zA-Z][\w+.-]*:', target):  # http:, mailto:, ...
                    continue
                path, _, anchor = target.partition('#')
                if path:
                    dest = os.path.normpath(os.path.join(os.path.dirname(rel), path))
                    if path.startswith('/'):
                        dest = os.path.normpath(path.lstrip('/'))
                    if not os.path.exists(os.path.join(root, dest)):
                        errors.append('%s:%d: link to %s, which does not exist; point it at '
                                      'the file as it is now (`git log --follow -- %s` finds '
                                      'a move), e.g. [rules](plan/rules.md)'
                                      % (rel, i, path, dest))
                        continue
                else:
                    dest = rel
                if anchor and dest.endswith('.md') and os.path.isfile(os.path.join(root, dest)):
                    if anchor not in defined(dest) and anchor.lower() not in defined(dest):
                        errors.append('%s:%d: link to %s#%s, a heading %s does not have; use '
                                      'the slug of a heading in it (lower case, spaces as '
                                      '-), e.g. plan/rules.md#what-implemented-means'
                                      % (rel, i, path or rel, anchor, dest))
    return errors


# ---- paths in code spans (B6) -------------------------------------------------------------

PATH_TOPS = ('libraries/', 'hal/', 'platforms/', 'examples/', 'tools/', 'plan/', 'design/',
             'research/', 'cmake/', 'tests/', 'benchmarks/', 'hardware/', '.claude/',
             '.github/')
# Records of a point in time: the paths they name may have moved since.
PATH_EXEMPT = re.compile(r'plan/(reviews|self-reviews)/|plan/history\.md$')
PATH_RATCHET = 'tools/check-deps/missing-paths.json'
PATH_SPAN = re.compile(r'`([^`\s]+)`')
NOT_A_PATH = re.compile(r'[*<>{}$\[\]|?]|\.\.\.')


def cited_paths(root, rel):
    """(line, path) of each code span in a Markdown file that names a repository path (it
    starts with a top-level directory and has no pattern characters), outside fences."""
    fence = None
    for i, line in enumerate(read(root, rel).splitlines(), 1):
        m = FENCE.match(line)
        if m:
            fence = m.group(1) if fence is None else (None if m.group(1) == fence else fence)
            continue
        if fence:
            continue
        for span in PATH_SPAN.findall(line):
            span = span.rstrip('.,:;')
            if span.startswith(PATH_TOPS) and not NOT_A_PATH.search(span):
                yield i, span.split('#')[0].split(':')[0]


# A component's own directories: `tests/mutations.json` in a rule means any component's.
COMPONENT_RELATIVE = ('tests/', 'examples/', 'benchmarks/')


def component_roots(root):
    """Every component and composition directory (relative), for component-relative paths."""
    out = []
    for parent, depth in (('libraries', 2), ('hal', 1), ('hal', 2), ('platforms', 1),
                          ('examples', 1)):
        level = [parent]
        for _ in range(depth):
            level = [os.path.join(p, d) for p in level if os.path.isdir(os.path.join(root, p))
                     for d in sorted(os.listdir(os.path.join(root, p)))]
        out += [p for p in level if os.path.isdir(os.path.join(root, p))]
    return out


def missing_paths(root, files=None):
    """{'file: path'} for each cited path that exists neither from the root nor from the
    citing file's directory, nor, for `tests/`, `examples/` and `benchmarks/` paths, in
    some component."""
    files = tracked(root, '*.md') if files is None else files
    out = {}
    components = None
    for rel in sorted(set(files)):
        if PATH_EXEMPT.search(rel):
            continue
        for i, path in cited_paths(root, rel):
            if (os.path.exists(os.path.join(root, path)) or
                    os.path.exists(os.path.join(root, os.path.dirname(rel), path))):
                continue
            if path.startswith(COMPONENT_RELATIVE):
                if components is None:
                    components = component_roots(root)
                if any(os.path.exists(os.path.join(root, c, path)) for c in components):
                    continue
            out.setdefault('%s: %s' % (rel, path), i)
    return out


def prune_paths(root):
    """Drops the ratchet's entries that are no longer missing (never adds one); returns how
    many went."""
    path = os.path.join(root, PATH_RATCHET)
    with open(path) as f:
        data = json.load(f)
    found = missing_paths(root)
    kept = [e for e in data['allowed'] if e in found]
    gone = len(data['allowed']) - len(kept)
    data['allowed'] = kept
    with open(path, 'w') as f:
        f.write(json.dumps(data, indent=2) + '\n')
    return gone


def check_paths(root):
    try:
        with open(os.path.join(root, PATH_RATCHET)) as f:
            allowed = set(json.load(f)['allowed'])
    except FileNotFoundError:
        allowed = set()
    found = missing_paths(root)
    errors = []
    for key in sorted(set(found) - allowed):
        rel, path = key.split(': ', 1)
        errors.append('%s:%d: `%s` names no file or directory; write the path as it is now '
                      '(from the root, or from the file\'s directory, e.g. '
                      '`libraries/net/tcp/README.md`), or drop the backticks if it is not '
                      'a path' % (rel, found[key], path))
    for key in sorted(allowed - set(found)):
        errors.append('%s: listed in %s but no longer missing; remove the entry (the ratchet '
                      'only tightens; `tools/check-deps/docs_check.py --prune` does it)'
                      % (key, PATH_RATCHET))
    return errors


# ---- ticks (B7) ---------------------------------------------------------------------------

ITEM = re.compile(r'^(\s*)[-*] \[([ xX])\] ')
LIST_ITEM = re.compile(r'^(\s*)(?:[-*+]|\d+\.) ')
GAP = re.compile(r'partial:|\buntested\b')
MENTION = re.compile(r'`(?:partial:?|untested)`(?:\s*/\s*`(?:partial:?|untested)`)?')


def item_spans(lines):
    """(first line index, end index, indent, ticked) of each checkbox item: it runs to the
    next non-blank line no deeper than it, sub-items included."""
    spans = []
    for i, line in enumerate(lines):
        m = ITEM.match(line)
        if not m:
            continue
        indent = len(m.group(1))
        end = i + 1
        while end < len(lines):
            nxt = lines[end]
            if nxt.strip() and len(nxt) - len(nxt.lstrip()) <= indent:
                break
            end += 1
        spans.append((i, end, indent, m.group(2) != ' '))
    return spans


def extent(lines, i):
    """The end index of the list item at line i: the next non-blank line no deeper."""
    indent = len(lines[i]) - len(lines[i].lstrip())
    end = i + 1
    while end < len(lines) and not (lines[end].strip() and
                                    len(lines[end]) - len(lines[end].lstrip()) <= indent):
        end += 1
    return end


def groups(lines, spans):
    """[(text, every checkbox under it ticked)] for each plain bullet that groups checkbox
    sub-items, its text without theirs: `- P10T-5: ...` over `- [ ] the gap`."""
    out = []
    for i, line in enumerate(lines):
        if not LIST_ITEM.match(line) or ITEM.match(line):
            continue
        e = extent(lines, i)
        inner = [s for s in spans if i < s[0] < e]
        if not inner:
            continue
        skip = set()
        for s, se, _, _ in inner:
            skip.update(range(s, se))
        out.append((' '.join(lines[j] for j in range(i, e) if j not in skip),
                    all(s[3] for s in inner)))
    return out


def own_text(lines, spans, k):
    """The text of item k without its checkbox sub-items (items of their own) and without a
    plain bullet that groups checkbox sub-items (`- P12S-30 to 36:` over its ticks).
    Paragraphs and other plain bullets under it are its text."""
    start, end, _, _ = spans[k]
    skip = set()
    for s, e, _, _ in spans[k + 1:]:
        if s >= end:
            break
        skip.update(range(s, e))
    for i in range(start + 1, end):
        if i not in skip and LIST_ITEM.match(lines[i]) and not ITEM.match(lines[i]):
            e = extent(lines, i)
            if any(ITEM.match(lines[j]) for j in range(i + 1, e)):
                skip.update(range(i, e))
    return ' '.join(lines[i] for i in range(start, end) if i not in skip)


def check_ticks(root, files=None):
    if files is None:
        files = sorted(f for f in tracked(root, 'plan/*.md')
                       if re.fullmatch(r'plan/(phase-[^/]*|upkeep)\.md', f))
    errors = []
    for rel in files:
        lines = read(root, rel).splitlines()
        spans = item_spans(lines)
        for k, (start, _, _, ticked) in enumerate(spans):
            if not ticked:
                continue
            text = MENTION.sub('', own_text(lines, spans, k))
            m = GAP.search(text)
            if m:
                errors.append('%s:%d: a ticked item says `%s`; tick only what landed and move '
                              'the gap into an unticked sub-item under it (plan/rules.md, '
                              'phase 13h A7; e.g. plan/phase-10-tls-m4.md)'
                              % (rel, start + 1, m.group(0)))
    return errors


CHECKS = {'rows': check_rows, 'links': check_links, 'paths': check_paths,
          'ticks': check_ticks}


def main(argv):
    root = ROOT
    if argv[:1] == ['--root']:
        root, argv = os.path.abspath(argv[1]), argv[2:]
    if argv == ['--prune']:
        print(PREFIX + 'removed %d entries no longer missing from %s'
              % (prune_paths(root), PATH_RATCHET))
        return 0
    names = argv or list(CHECKS)
    unknown = [n for n in names if n not in CHECKS]
    if unknown:
        print(PREFIX + 'unknown check %s; the checks are %s' % (unknown[0], ', '.join(CHECKS)))
        return 2
    errors = []
    for n in names:
        errors += CHECKS[n](root)
    for e in errors:
        print(PREFIX + e)
    print(PREFIX + '%s: %d problems' % (', '.join(names), len(errors)))
    return 1 if errors else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
