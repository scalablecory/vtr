"""Which files a test program is built from, read from the sources without a build: what they
include, and, for each component a header of which is included, that component's src/ and
what it includes in turn. A component counts whole, so this is somewhat more than the linker
takes; a generated header, and a library linked but never included, are missed."""
import os
import re

INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]([^">]+)[">]', re.M)
BY_MACRO = re.compile(r'^[ \t]*#[ \t]*include[ \t]+([A-Za-z_]\w*)', re.M)
SOURCES = ('.cpp', '.cc', '.c', '.S')
HEADERS = ('.hpp', '.h', '.ipp', '.inc')


class Includes:
    """The include graph of `files` (every tracked path) in the tree at `root`."""

    def __init__(self, root, files):
        self.root, self.files = root, set(files)
        self.src, self.reads, self.called = {}, {}, {}
        # {file: what it includes that is no tracked file}, and {file: macros it includes by}
        self.unknown, self.by_macro = {}, {}
        for f in self.files:
            if f.endswith(HEADERS):
                self.called.setdefault(os.path.basename(f), []).append(f)
            if f.endswith(SOURCES) and '/src/' in f:
                self.src.setdefault(f.split('/src/', 1)[0], []).append(f)

    def named(self, name):
        """Every tracked header whose path ends in `name`: a target may add any directory to
        its include path (quic adds tls's examples/, for credentials.hpp), so a public header
        of the name does not rule the others out."""
        return [f for f in self.called.get(os.path.basename(name), ()) if f.endswith('/' + name)]

    def included(self, path):
        """The tracked files that `path` includes. A name two components offer means both."""
        if path not in self.reads:
            out, text = [], ''
            try:
                with open(os.path.join(self.root, path), encoding='utf-8',
                          errors='replace') as f:
                    text = f.read()
            except OSError:
                pass
            for name in INCLUDE.findall(text):
                beside = os.path.normpath(os.path.join(os.path.dirname(path), name))
                found = [beside] if beside in self.files else self.named(name)
                out += found
                if not found:
                    self.unknown.setdefault(path, []).append(name)
            macros = BY_MACRO.findall(text)
            if macros:
                self.by_macro[path] = macros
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
