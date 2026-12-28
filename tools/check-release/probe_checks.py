"""The `freestanding` check of check_release.py: whether a freestanding build compiles a
library or driver that has only headers.

The freestanding builds (the 32-bit ones among them) compile each component's src/, the files
of the two probe targets in the root CMakeLists.txt, and the examples of a board
(`vtr_example(... BOARD arm)`). A component without src/ is compiled there when one of these
includes a header of it, directly or through others; `stability` was not, and had never
compiled for 32 bits (tools.md C77). That a header is included does not show that its
templates are instantiated.
"""
import pathlib
import posixpath
import re

import registry

UNPROBED = 'only headers, and no freestanding probe or board example includes one'
PROBES = re.compile(r'(?:add_library\(vtr_freestanding_probe|'
                    r'vtr_image\(NAME freestanding_link_probe)\b([^)]*)\)')
BOARD_EXAMPLE = re.compile(r'\bvtr_example\(([^)]*\bBOARD\b[^)]*)\)')
SOURCE = re.compile(r'[\w/.-]+\.cpp\b')
INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]([^>"\n]+)', re.M)
COMPILED = ('.cpp', '.c', '.S')


class Probed:
    """What the freestanding builds of the checkout at `root` compile, from its tracked
    `files`; `names`: the portable libraries and the drivers, each in a directory of its
    name under libraries/ or hal/."""

    def __init__(self, root, files, names=None):
        if names is None:
            names = registry.components('portable') + registry.components('driver')
        self.root, self.files = pathlib.Path(root), files
        self.dirs, self.headers, self.reached = {}, {}, None  # reached: read when first asked
        self.compiled = [f for f in files if '/src/' in f and f.endswith(COMPILED)]
        for f in files:
            d, base = posixpath.split(f)
            if base == 'CMakeLists.txt' and f.startswith(('libraries/', 'hal/')) and \
                    posixpath.basename(d) in names:
                self.dirs[posixpath.basename(d)] = d
            if '/include/' in f:
                self.headers.setdefault(f.split('/include/', 1)[1], []).append(f)

    def sources(self, d):
        return [f for f in self.compiled if f.startswith(d + '/src/')]

    def read(self, path):
        try:
            return (self.root / path).read_text(errors='replace')
        except OSError:
            return ''

    def reach(self):
        """Every file that what these builds compile includes, itself included."""
        todo = [f for block in PROBES.findall(self.read('CMakeLists.txt'))
                for f in SOURCE.findall(block)]
        for d in self.dirs.values():
            todo += self.sources(d)
            todo += [d + '/' + f for example in BOARD_EXAMPLE.findall(
                self.read(d + '/CMakeLists.txt')) for f in SOURCE.findall(example)]
        seen = set()
        while todo:
            path = todo.pop()
            if path not in seen:
                seen.add(path)
                for name in INCLUDE.findall(self.read(path)):
                    todo += self.headers.get(name, ())
        return seen

    def findings(self, name):
        """The component's findings, as (check, item) pairs; none for one that no
        freestanding build has."""
        d = self.dirs.get(name)
        if d is None or self.sources(d):
            return []
        if self.reached is None:
            self.reached = self.reach()
        inside = d + '/include/'
        return [] if any(f.startswith(inside) for f in self.reached) else [
            ('freestanding', UNPROBED)]
