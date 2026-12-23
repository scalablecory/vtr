"""Which files a test program is built from, read from the sources without a build: what they
include, and, for each component a header of which is included, that component's src/ and
what it includes in turn. A component counts whole, so this is somewhat more than the linker
takes; a generated header, and a library linked but never included, are missed."""
import os
import re

INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]([^">]+)[">]', re.M)
SOURCES = ('.cpp', '.cc', '.c', '.S')
HEADERS = ('.hpp', '.h', '.ipp', '.inc')


class Includes:
    """The include graph of `files` (every tracked path) in the tree at `root`."""

    def __init__(self, root, files):
        self.root, self.files = root, set(files)
        self.public, self.src, self.reads = {}, {}, {}
        for f in self.files:
            if f.endswith(HEADERS) and '/include/' in f:
                self.public.setdefault(f.split('/include/', 1)[1], []).append(f)
            if f.endswith(SOURCES) and '/src/' in f:
                self.src.setdefault(f.split('/src/', 1)[0], []).append(f)

    def included(self, path):
        """The tracked files that `path` includes. A name two components offer means both."""
        if path not in self.reads:
            out = []
            try:
                with open(os.path.join(self.root, path), encoding='utf-8',
                          errors='replace') as f:
                    names = INCLUDE.findall(f.read())
            except OSError:
                names = []
            for name in names:
                beside = os.path.normpath(os.path.join(os.path.dirname(path), name))
                if beside in self.files:
                    out.append(beside)
                else:
                    out += self.public.get(name, ())
            self.reads[path] = out
        return self.reads[path]

    def closure(self, sources):
        """Every file a program of `sources` is built from, themselves included."""
        seen, todo = set(), list(sources)
        while todo:
            f = todo.pop()
            if f in seen:
                continue
            seen.add(f)
            todo += self.included(f)
            if '/include/' in f:
                todo += self.src.get(f.split('/include/', 1)[0], ())
        return seen
