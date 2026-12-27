"""Which components name a file of another one in their scripts, pages and CMake files: the website
shows hello-web's pictures and quotes its program, so a change of these can fail its tests, though
no build file says so (`merge.py tests` and `check.py gate` ask).

A file is named by its shortest path that no other tracked file ends with, `event-log.png` or
`hello-web/docs/README.md`: `README.md` alone says nothing. What a script puts together from parts
is not found, nor what a C++ source includes: that is `check.py affected-tests`."""
import collections
import os
import re
import subprocess

READERS = re.compile(r'\.(?:py|toml|js|html|cmake|sh)$|(?:^|/)CMakeLists\.txt$')
# What is named beside the components: the showcases, which the website quotes.
SHOWN = ('showcases/',)


def readers(root, changed, components):
    """{name of a component: {changed file of another: its own file that names it}}. `components`:
    {name: directory}."""
    listed = subprocess.run(['git', 'ls-files', '-z'], cwd=root, capture_output=True, text=True)
    tracked = [f for f in listed.stdout.split('\0') if f]
    owners = {d: n for n, d in components.items()}

    def owner(path):
        while path:
            path = os.path.dirname(path)
            if path in owners:
                return owners[path]
        return None
    ends = collections.Counter(f[at:] for f in tracked for at in starts(f))
    named = {}  # {the name to look for: the file}
    for f in changed:
        if '.' in os.path.basename(f) and (owner(f) or f.startswith(SHOWN)):
            named[next((f[at:] for at in reversed(starts(f)) if ends[f[at:]] <= 1), f)] = f
    if not named:
        return {}
    any_name = re.compile(r'(?<![\w.-])(?:%s)(?![\w-])' % '|'.join(map(re.escape, named)))
    found = {}
    for reader in filter(READERS.search, tracked):
        name = owner(reader)
        if not name:
            continue
        try:
            with open(os.path.join(root, reader), encoding='utf-8', errors='replace') as f:
                hits = set(any_name.findall(f.read()))
        except OSError:
            continue  # deleted and not committed yet
        for f in sorted(named[h] for h in hits):
            if owner(f) != name:
                found.setdefault(name, {}).setdefault(f, reader)
    return found


def starts(path):
    """Where each part of `path` begins."""
    return [0, *(i + 1 for i, c in enumerate(path) if c == '/')]


def said(name, files):
    """'website names event-log.png (make_site.py)', for a line of its own."""
    some = sorted(files.items())
    return '%s names %s%s' % (name, ', '.join('%s (%s)' % (
        os.path.basename(f), os.path.basename(reader)) for f, reader in some[:3]),
        ' and %d more' % (len(some) - 3) if len(some) > 3 else '')
