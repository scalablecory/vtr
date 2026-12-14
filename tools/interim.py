#!/usr/bin/env python3
"""Interim sentences: text true only until a plan item lands, so that item removes them.

    tools/interim.py [ITEM]       every sentence with the marker (or only ITEM's, e.g. E6)
    tools/interim.py variants     interim wording that does not use the marker; exits 1

The marker is one fixed phrase, `until 13j's E<n>` (any case of the first letter): a
rule, README or comment that holds only while phase 13j's item E<n> is open says so in
those words, and the item's commit lists them with `tools/interim.py E<n>` and rewrites
each to the truth after it. A sentence may wrap over lines; it is reported at the line
where the marker starts, with comment prefixes (`//`, `#`, `*`) removed.

`variants` finds the spellings the marker replaced ("until phase 13j's E6", "until E6",
"once 13j's E6 lands"): each is interim text the item would not find. The phase files, the
lookup-only records (history, reviews, self-reviews, research) and decision 0096, which
holds the schedule itself, are not scanned.
"""
import os
import re
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
MARKER = re.compile(r"\b[Uu]ntil 13j's (E\d+[a-z]?)\b")
# Interim wording without the marker: "until/once/before ... E<n>" in any other spelling.
VARIANT = re.compile(r"\b(?:[Uu]ntil|[Oo]nce|[Bb]efore)\s+(?:phase\s+)?(?:13j's\s+)?(E\d+[a-z]?)\b")
SUFFIXES = ('.md', '.hpp', '.cpp', '.h', '.cmake', '.py', '.txt', '.json', '.ld', '.S')
SKIP = re.compile(r'^(plan/(phase-[^/]*\.md|history\.md|done/|reviews/|self-reviews/)|research/'
                  r'|design/decisions/0096-|tools/interim\.py$|tools/tests/test_interim\.py$)')
PREFIX = re.compile(r'^\s*(?://+|#+|\*+(?!\*)|/\*+)\s?')


def tracked():
    out = subprocess.run(['git', 'ls-files'], cwd=ROOT, capture_output=True, text=True,
                         check=True).stdout
    return [f for f in out.splitlines() if f.endswith(SUFFIXES) or f.endswith('CMakeLists.txt')]


def paragraphs(text, markdown):
    """(first line number, joined text, offsets) for each run of non-blank lines; offsets
    maps a position in the joined text to its line number."""
    paras, cur = [], None
    for n, line in enumerate(text.splitlines(), 1):
        body = line.strip() if markdown else PREFIX.sub('', line).strip()
        if not body:
            cur = None
            continue
        if cur is None:
            cur = [n, '', []]
            paras.append(cur)
        elif cur[1]:
            cur[1] += ' '
        cur[2].append((len(cur[1]), n))
        cur[1] += body
    return paras


def line_at(offsets, pos):
    line = offsets[0][1]
    for start, n in offsets:
        if start > pos:
            break
        line = n
    return line


def sentence(text, pos):
    """The sentence around pos: from after the previous '. ' (or '| ', a table cell) to the
    next one."""
    start = max(text.rfind('. ', 0, pos), text.rfind('| ', 0, pos))
    start = 0 if start < 0 else start + 2
    ends = [i for i in (text.find('. ', pos), text.find(' |', pos)) if i >= 0]
    end = min(ends) + 1 if ends else len(text)
    return text[start:end].strip()


def scan(pattern, files, root=ROOT, unless=None):
    """(path, line, item, sentence) for every match of pattern in the files, except those
    where the pattern unless also matches at the same place."""
    found = []
    for rel in files:
        if SKIP.match(rel):
            continue
        try:
            text = open(os.path.join(root, rel), encoding='utf-8').read()
        except (OSError, UnicodeDecodeError):
            continue
        for _, joined, offsets in paragraphs(text, rel.endswith('.md')):
            for m in pattern.finditer(joined):
                if unless is not None and unless.match(joined, m.start()):
                    continue
                found.append((rel, line_at(offsets, m.start()), m.group(1),
                              sentence(joined, m.start())))
    return found


def variants(files, root=ROOT):
    """The interim wordings that are not the marker."""
    return scan(VARIANT, files, root, unless=MARKER)


def main(argv):
    files = tracked()
    if argv[:1] == ['variants']:
        found = variants(files)
        for rel, line, item, text in found:
            print("%s:%d: %s: not the marker \"until 13j's %s\": %s" % (rel, line, item, item, text))
        return 1 if found else 0
    item = argv[0] if argv else None
    found = [f for f in scan(MARKER, files) if item is None or f[2] == item]
    for rel, line, it, text in found:
        print('%s:%d: %s: %s' % (rel, line, it, text))
    print('%d interim sentence%s%s' % (len(found), '' if len(found) == 1 else 's',
                                       ' for ' + item if item else ''))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
