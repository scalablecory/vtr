"""The checkout's Python files that a script imports, read from its source (`ast`), the
closure over what they import in turn:

  - `import a.b` and `from a.b import c` resolve to `D/a/b.py`, `D/a/b/__init__.py` and
    `D/a/b/c.py` for D the script's directory, each directory above it in the checkout,
    tools/ (where the tools put themselves on the path) and what the script itself puts on
    `sys.path`: of `os.path.join(ROOT, 'benchmarks/suite')` or `ROOT / 'tools' / 'netns'`,
    whatever ROOT is, each directory of that name in one of the others;
  - a string constant that names a .py file of the checkout, relative to the checkout or to
    one of those directories, counts as imported (`spec_from_file_location`, a script a
    test runs).

Not seen: a module whose name is computed, one that is found by what another script put on
`sys.path`, a file read at run time by a computed name, and anything outside the checkout (the
standard library, an installed package)."""
import ast
import os


def last_parts(node):
    """The parts of a path that the expression `node` ends with, without those that go up:
    ['tools', 'netns'] for os.path.join(ROOT, '..', 'tools/netns')."""
    if isinstance(node, ast.Constant):
        return [p for p in str(node.value).split('/') if p not in ('', '.', '..')]
    if isinstance(node, ast.BinOp):
        return last_parts(node.left) + last_parts(node.right)
    if isinstance(node, ast.Call):  # a join, or str() and its like of one
        return [p for a in node.args for p in last_parts(a)]
    return []


def on_the_path(tree):
    """last_parts() of each directory that a script puts on sys.path."""
    def is_path(node):
        return ast.unparse(node).startswith('sys.path')
    for node in ast.walk(tree):
        if isinstance(node, ast.Call) and is_path(node.func) and node.args:
            added = [node.args[-1]]
        elif isinstance(node, ast.AugAssign) and is_path(node.target) or \
                isinstance(node, ast.Assign) and is_path(node.targets[0]):
            added = getattr(node.value, 'elts', [])
        else:
            continue
        yield from filter(None, map(last_parts, added))


class Imports:
    """Over the set of the checkout's files `files` (relative paths) at `root`."""

    def __init__(self, root, files):
        self.root, self.files = root, files
        self.direct, self.closures = {}, {}

    def bases(self, path):
        out, d = [], os.path.dirname(path)
        while True:
            out.append(d)
            if not d:
                break
            d = os.path.dirname(d)
        return out + ['tools']

    def module_files(self, base, dotted):
        parts = dotted.split('.')
        stem = os.path.join(base, *parts)
        return [p for p in (stem + '.py', os.path.join(stem, '__init__.py')) if p in self.files]

    def of(self, path):
        """The checkout's .py files `path` names directly."""
        if path in self.direct:
            return self.direct[path]
        found = set()
        try:
            with open(os.path.join(self.root, path), encoding='utf-8',
                      errors='replace') as f:
                tree = ast.parse(f.read(), path)
        except (OSError, SyntaxError, ValueError):
            self.direct[path] = found
            return found
        bases = self.bases(path)
        bases += [os.path.join(b, *parts) for parts in on_the_path(tree) for b in bases]
        for node in ast.walk(tree):
            names = []
            if isinstance(node, ast.Import):
                names = [a.name for a in node.names]
            elif isinstance(node, ast.ImportFrom):
                if node.level:  # relative: from the package's directory
                    d = os.path.dirname(path)
                    for _ in range(node.level - 1):
                        d = os.path.dirname(d)
                    mod = node.module or ''
                    for target in [mod] + ['%s.%s' % (mod, a.name) if mod else a.name
                                           for a in node.names]:
                        if target:
                            found.update(self.module_files(d, target))
                    found.update(p for p in [os.path.join(d, '__init__.py')]
                                 if p in self.files)
                    continue
                names = [node.module] + ['%s.%s' % (node.module, a.name) for a in node.names]
            elif isinstance(node, ast.Constant) and isinstance(node.value, str) and \
                    node.value.endswith('.py') and len(node.value) < 300:
                v = node.value.lstrip('./')
                for base in [''] + bases:
                    p = os.path.normpath(os.path.join(base, v))
                    if p in self.files:
                        found.add(p)
                continue
            for name in names:
                for base in bases:
                    found.update(self.module_files(base, name))
                    # `from a import b`: a's package directory, also for the parents
                    head = name.split('.')
                    for k in range(1, len(head)):
                        init = os.path.join(base, *head[:k], '__init__.py')
                        if init in self.files:
                            found.add(init)
        found.discard(path)
        self.direct[path] = found
        return found

    def closure(self, paths):
        """`paths` and every .py file they import, directly or not."""
        key = frozenset(paths)
        if key not in self.closures:
            self.closures[key] = frozenset(self.walk(key))
        return set(self.closures[key])

    def walk(self, paths):
        out, todo = set(), [p for p in paths if p in self.files]
        while todo:
            p = todo.pop()
            if p in out:
                continue
            out.add(p)
            if p.endswith('.py') or self.is_python(p):
                todo.extend(self.of(p) - out)
        return out

    def is_python(self, path):
        """A script without the extension whose first line names Python."""
        try:
            with open(os.path.join(self.root, path), 'rb') as f:
                return b'python' in f.readline(80)
        except OSError:
            return False
