"""What `--check-spec` warns of, from the text alone; the exit status does not change.

An entry whose mutant leaves a parameter or a local declared and unused: -Werror refuses such
a mutant, so the entry proves nothing. (The compile pass of a run says it for certain.)

An entry of main whose "from" lies in another function than where the branch left main, while
the old function still has such a line, reworded: the new function's equal line took the
entry over, and its test may never run that one."""
import functools
import json
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import merge_base  # noqa: E402

from . import since  # noqa: E402
from . import units  # noqa: E402

# A name that is not a member's or a namespace's (`x.name`, `p->name`, `ns::name`).
NAME = re.compile(r'(?<![\w.:])(?<!->)[A-Za-z_]\w*')
# What stands before a name that is declared there: its type's last word, with what closes
# the type against it (clang-format's style: `a & b` and `a > b` with spaces are operators).
TYPE_END = re.compile(r'(\w+)[>*&\]]*\s+$')
# Words before a name that is used there; and `auto`: its type may have a destructor, and
# then no compiler calls the name unused.
NO_TYPE = {'return', 'case', 'goto', 'else', 'new', 'delete', 'throw', 'co_return', 'co_await',
           'co_yield', 'not', 'and', 'or', 'operator', 'do', 'sizeof', 'typename', 'class',
           'struct', 'enum', 'union', 'using', 'namespace', 'auto'}
# After the name of a parameter, or of a local with a value.
AFTER = re.compile(r'\s*(?:[,)]|=(?!=))')


def code(text):
    """`text` with each comment and literal a space, the line ends kept."""
    return units.C_TOKEN.sub(lambda m: ' ' + '\n' * m.group(0).count('\n'), text)


def declared(text, at, end):
    """Whether the name at `text[at:end]`, its only place in the function `text`, is declared there
    in a way that a compiler reports when nothing uses it: not as the condition of an `if`, a
    `while` or a `switch` or what a `catch` caught, nor as `T name;` or `T name{...}` (a guard)."""
    before = text[max(0, at - 200):at]
    m = TYPE_END.search(before)
    if not m or m.group(1) in NO_TYPE or not AFTER.match(text, end):
        return False
    # The declaration so far: back to what ends the one before it.
    head = re.split(r'[;{}]', before)[-1]
    return 'maybe_unused' not in head and not re.search(
        r'\b(?:if|while|switch|catch)(?:\s+constexpr)?\s*\([^()]*$', head)


def lines_of(text, old):
    """The first and last line of `old` in `text`, which holds it once."""
    first = text.count('\n', 0, text.index(old)) + 1
    return first, first + old.count('\n')


def unused_names(path, text, old, new, split=units.split):
    """The names that `new` in place of `old` (found once in `text`, the file `path`'s)
    leaves unused in their function."""
    if not path.endswith(units.C_FAMILY):
        return []
    gone = set(NAME.findall(code(old))) - set(NAME.findall(code(new)))
    parts = split(path, text) if gone else None
    if parts is None:
        return []
    first, last = lines_of(text, old)
    inside = [(a, b) for a, b, _ in parts.where if a <= first and last <= b]
    if not inside:
        return []
    lines, (a, b) = text.splitlines(keepends=True), inside[0]
    start, end = sum(map(len, lines[:a - 1])), sum(map(len, lines[:b]))
    at = text.index(old)
    body = code(text[start:at] + new + text[at + len(old):end])
    out = []
    for name in sorted(gone):
        found = list(re.finditer(r'\b%s\b' % name, body))
        if len(found) == 1 and declared(body, found[0].start(), found[0].end()):
            out.append(name)
    return out


def alike(body, old):
    """Whether as many lines of a function `body` in a row as `old` has hold its words, in
    their order, perhaps among others."""
    words = re.findall(r'\w+', old)
    lines, count = body.split('\n'), units.squeeze(old).count('\n') + 1
    for i in range(len(lines) - count + 1):
        rest = iter(re.findall(r'\w+', '\n'.join(lines[i:i + count])))
        if words and all(w in rest for w in words):
            return True
    return False


def taken_over(path, before, now, old, split=units.split):
    """(the function that held `old` in the text `before`, the one that holds it `now`) when
    they differ and the first still has a line like it; else None."""
    if before is None or before.count(old) != 1 or now.count(old) != 1:
        return None
    was, parts = split(path, before), split(path, now)
    if was is None or parts is None:
        return None

    def holder(u, text):
        first, last = lines_of(text, old)
        return [k for a, b, k in u.where if a <= first and last <= b]
    there, here = holder(was, before), holder(parts, now)
    if not there or there == here or not alike(parts.functions.get(there[0], ''), old):
        return None
    return there[0][0], here[0][0] if here else 'file scope'


class Warnings:
    """The warnings for the specs of the checkout at `root`, whose branch left main at the
    commit `base` (by default as merge_base finds it; none outside a repository)."""

    def __init__(self, root, base=None):
        self.root = root
        self.base = base or merge_base.with_main(root)[0]
        self.changed = set()
        if self.base:
            p = subprocess.run(['git', 'diff', '--name-only', self.base, '--'], cwd=root,
                               capture_output=True, text=True)
            self.changed = set(p.stdout.splitlines())
        self.before = functools.cache(since.text_at_commit(self.base, root))
        self.split = functools.cache(units.split)

    def of(self, spec, entries, read):
        """[(index, text)] for the `entries` of `spec`; `read(file)` gives a file's text, or
        None. Entries with a problem (spec.spec_problems) are passed over."""
        out, old = [], None
        for i, m in enumerate(entries):
            text = read(m['file']) if isinstance(m, dict) and all(
                isinstance(m.get(k), str) for k in ('file', 'from', 'to')) else None
            if text is None or text.count(m['from']) != 1:
                continue
            names = unused_names(m['file'], text, m['from'], m['to'], self.split)
            if names:
                out.append((i, 'its mutant does not build: nothing uses %s any more, so "to" '
                               'keeps a use, as (void)%s' % (' and '.join(names), names[0])))
            if m['file'] not in self.changed:
                continue
            if old is None:
                old = self.entries_before(spec)
            moved = m in old and taken_over(m['file'], self.before(m['file']), text, m['from'],
                                            self.split)
            if moved:
                out.append((i, 'its "from" was in %s and is now in %s, and %s has a line like it: '
                               'does its test still reach it?' % (*moved, moved[0])))
        return out

    def entries_before(self, spec):
        try:
            return json.loads(self.before(spec) or '[]')
        except ValueError:
            return []
