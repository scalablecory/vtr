"""What a configured build tree's targets are made from, from ninja's own files: the edges
of `build.ninja` (with the rules of the files it includes) and the headers each object was
compiled with (`ninja -t deps`, ninja's record of the compiler's depfiles).

For a target, Graph.inputs gives
  paths   the checkout's files (relative to it) its build reads: sources, headers, linker
          scripts, generators' scripts; files outside the checkout (the system's headers,
          the compiler) and files the build tree itself holds are left out
  text    the commands' text: each edge's rule command and its bindings (FLAGS, DEFINES,
          INCLUDES, LINK_FLAGS...), with the checkout's and the tree's paths replaced by
          words, so the same flags give the same text in every worktree
  coarse  an object of it has no record in ninja's deps (never built): its headers are
          not known, and the files of its component's include/ stand for them

Order-only inputs are left out: they order a build and are no input of its content."""
import os
import re
import subprocess

# Bindings that name only where an edge writes: no input of what it makes.
OUTPUT_BINDINGS = frozenset({'DEP_FILE', 'OBJECT_DIR', 'OBJECT_FILE_DIR', 'TARGET_FILE',
                             'TARGET_PDB', 'TARGET_COMPILE_PDB', 'TARGET_IMPLIB', 'RSP_FILE',
                             'TARGET_SUPPORT_DIR', 'restat', 'description', 'pool',
                             'DYNDEP_MODULE_MAP_FILE', 'DYNDEP_INTERMEDIATE_FILE'})


def unescape_split(text):
    """The paths of a ninja path list: split at unescaped spaces, `$ `, `$:` and `$$`
    unescaped, `|`, `||` and `|@` kept as their own words."""
    words, cur, i = [], [], 0
    while i < len(text):
        c = text[i]
        if c == '$' and i + 1 < len(text):
            cur.append(text[i + 1])
            i += 2
            continue
        if c == ' ':
            if cur:
                words.append(''.join(cur))
                cur = []
        else:
            cur.append(c)
        i += 1
    if cur:
        words.append(''.join(cur))
    return words


def split_colon(line):
    """(outputs part, rest) of a build line after `build `, at its first unescaped `:`."""
    i = 0
    while i < len(line):
        if line[i] == '$':
            i += 2
            continue
        if line[i] == ':':
            return line[:i], line[i + 1:]
        i += 1
    raise ValueError('no ":" in build line: ' + line[:80])


class Edge:
    __slots__ = ('outputs', 'rule', 'inputs', 'bindings')

    def __init__(self, outputs, rule, inputs, bindings):
        self.outputs, self.rule, self.inputs, self.bindings = outputs, rule, inputs, bindings


def logical_lines(path):
    """The lines of a ninja file with `$` line continuations joined."""
    with open(path, encoding='utf-8', errors='surrogateescape') as f:
        text = f.read()
    return text.replace('$\n', '').replace('$\r\n', '').split('\n')


def parse(build_dir):
    """({output: Edge}, {rule: command}) of the tree's build.ninja and the files it
    includes."""
    edges, rules, todo, seen = {}, {}, [os.path.join(build_dir, 'build.ninja')], set()
    while todo:
        path = todo.pop()
        if path in seen:
            continue
        seen.add(path)
        lines = logical_lines(path)
        i = 0
        while i < len(lines):
            line = lines[i]
            i += 1
            if line.startswith(('include ', 'subninja ')):
                todo.append(os.path.join(build_dir, line.split(' ', 1)[1].strip()))
            elif line.startswith('rule '):
                name, command = line[5:].strip(), ''
                while i < len(lines) and lines[i].startswith(' '):
                    k, _, v = lines[i].strip().partition(' = ')
                    if k == 'command':
                        command = v
                    i += 1
                rules[name] = command
            elif line.startswith('build '):
                outs, rest = split_colon(line[6:])
                bindings = {}
                while i < len(lines) and lines[i].startswith(' '):
                    k, _, v = lines[i].strip().partition(' = ')
                    bindings[k.strip()] = v
                    i += 1
                outputs = [o for o in unescape_split(outs) if o != '|']
                words = unescape_split(rest)
                rule, inputs = words[0], []
                for w in words[1:]:
                    if w in ('||', '|@'):
                        break  # order-only inputs and validations
                    if w != '|':
                        inputs.append(w)
                edge = Edge(outputs, rule, inputs, bindings)
                for o in outputs:
                    edges[o] = edge
    return edges, rules


DEPS_HEAD = re.compile(r'^(.*): #deps \d+, deps mtime \d+ \((?:VALID|STALE)\)$')


def read_deps(build_dir):
    """{output: [what its depfile named]} of ninja's deps log (`ninja -t deps`); {} when
    ninja cannot read it."""
    try:
        p = subprocess.run(['ninja', '-C', build_dir, '-t', 'deps'], capture_output=True,
                           text=True, errors='surrogateescape')
    except OSError:
        return {}
    if p.returncode:
        return {}
    out, cur = {}, None
    for line in p.stdout.split('\n'):
        if line.startswith('    '):
            if cur is not None:
                cur.append(line[4:])
        else:
            m = DEPS_HEAD.match(line)
            cur = out.setdefault(m.group(1), []) if m else None
    return out


class Graph:
    """The build tree at `build_dir` of the checkout at `root`. `edges`, `rules` and `deps`
    stand for parse() and read_deps() (a test's)."""

    def __init__(self, root, build_dir, edges=None, rules=None, deps=None):
        self.root = os.path.realpath(root)
        self.build_dir = os.path.realpath(build_dir)
        if edges is None:
            edges, rules = parse(build_dir)
        self.edges, self.rules = edges, rules or {}
        self.deps = read_deps(build_dir) if deps is None else deps
        self.build_prefix = os.path.join(self.root, 'build') + os.sep
        self._rel = {}
        self._text = {}
        self._targets = {}

    def relative(self, path):
        """The checkout's path of a path of the tree (relative to it, or absolute); None
        outside the checkout or inside a build tree."""
        if path not in self._rel:
            full = os.path.normpath(os.path.join(self.build_dir, path))
            rel = None
            if full.startswith(self.root + os.sep) and not full.startswith(self.build_prefix):
                rel = full[len(self.root) + 1:]
            self._rel[path] = rel
        return self._rel[path]

    def normal(self, text):
        return text.replace(self.build_dir, '@BUILD').replace(self.root, '@ROOT')

    def edge_text(self, edge):
        key = id(edge)
        if key not in self._text:
            self._text[key] = self.normal('%s\n%s\n%s' % (
                self.rules.get(edge.rule, edge.rule), '\n'.join(
                    '%s=%s' % (k, v) for k, v in sorted(edge.bindings.items())
                    if k not in OUTPUT_BINDINGS),
                ' '.join(self.relative(i) or os.path.basename(i) for i in edge.inputs)))
        return self._text[key]

    def has(self, target):
        return target in self.edges

    def inputs(self, target):
        """(paths, edge texts, coarse, edges) of a target, None when the tree has no such
        target."""
        if target in self._targets:
            return self._targets[target]
        if target not in self.edges:
            return None
        paths, texts, edges, coarse = set(), [], [], False
        seen, todo = set(), [target]
        while todo:
            node = todo.pop()
            if node in seen:
                continue
            seen.add(node)
            edge = self.edges.get(node)
            if edge is None:
                rel = self.relative(node)
                if rel is not None:
                    paths.add(rel)
                continue
            if node != edge.outputs[0] and edge.outputs[0] in seen:
                continue
            seen.update(edge.outputs)
            edges.append(edge)
            if edge.rule != 'phony':
                texts.append(self.edge_text(edge))
            todo.extend(edge.inputs)
            if edge.bindings.get('DEP_FILE') or self.rules_deps(edge):
                recorded = None
                for o in edge.outputs:
                    if o in self.deps:
                        recorded = self.deps[o]
                        break
                if recorded is None:
                    coarse = True
                    paths.update(self.component_headers(edge))
                else:
                    for d in recorded:
                        rel = self.relative(d)
                        if rel is not None:
                            paths.add(rel)
        out = (paths, sorted(texts), coarse, edges)
        self._targets[target] = out
        return out

    def rules_deps(self, edge):
        command = self.rules.get(edge.rule, '')
        return ' -MD ' in command or ' -MMD ' in command

    def component_headers(self, edge):
        """The files under include/ of the component of an object's sources: the nearest
        directory above a source that has a CMakeLists.txt and an include/."""
        out = set()
        for i in edge.inputs:
            rel = self.relative(i)
            if rel is None:
                continue
            d = os.path.dirname(rel)
            while d:
                inc = os.path.join(self.root, d, 'include')
                if os.path.isfile(os.path.join(self.root, d, 'CMakeLists.txt')) and \
                        os.path.isdir(inc):
                    for base, _, files in os.walk(inc):
                        out.update(os.path.relpath(os.path.join(base, f), self.root)
                                   for f in files)
                    break
                d = os.path.dirname(d)
        return out
