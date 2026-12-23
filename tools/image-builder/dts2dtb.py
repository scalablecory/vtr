#!/usr/bin/env python3
"""Compile a device-tree source (a subset of DTS v1) to a flattened device tree (FDT v17).

QEMU's raspi3b, raspi4b and xlnx-zcu102 machines make no device tree: on the boards the
firmware passes one, and under QEMU `-dtb` does. The development machine has no `dtc`
(decision 0049), so this compiles the trees in `platforms/aarch64-kernel/dts/` for the
board tests. The subset:

  /dts-v1/;  /memreserve/ <addr> <size>;
  [label:] name[@unit] { ... };            nodes, nested
  name;  name = <cells>, "strings", [hex bytes];   properties (cells: numbers and &label)
  &label references in cells become the target's phandle (a `phandle` property is added)
  /* */ and // comments; (expressions) in cells with + - * << >> | & ~

A variant of a tree sets a string property with `--set /path:prop=value` (repeatable),
such as `--set /chosen:stdout-path=serial1` for the mini UART as the console.

usage: dts2dtb.py [--set /path:prop=value]... in.dts out.dtb
"""
import re
import struct
import sys

TOKEN = re.compile(r'''
    (?P<ws>\s+|//[^\n]*|/\*.*?\*/)
  | (?P<str>"(?:[^"\\]|\\.)*")
  | (?P<dir>/dts-v1/|/memreserve/)
  | (?P<ref>&[A-Za-z_][\w]*)
  | (?P<word>[A-Za-z0-9_,.+\-#?@/]+:?)
  | (?P<punct><<|>>|[{};=<>\[\](),|&~*])
''', re.X | re.S)


class Error(Exception):
    pass


def tokens(text):
    pos = 0
    out = []
    while pos < len(text):
        m = TOKEN.match(text, pos)
        if not m:
            line = text.count('\n', 0, pos) + 1
            raise Error('line %d: unexpected %r' % (line, text[pos:pos + 20]))
        pos = m.end()
        if m.lastgroup != 'ws':
            out.append((m.lastgroup, m.group()))
    return out


class Node:
    def __init__(self, name, label=None):
        self.name, self.label = name, label
        self.props = []  # (name, list of parts) parts: ('bytes', b) or ('ref', label)
        self.children = []
        self.phandle = None


def cell_expr(toks, i):
    """Parses one cell (a number, &label, or a parenthesized expression) at toks[i]."""
    kind, val = toks[i]
    if kind == 'ref':
        return ('ref', val[1:]), i + 1
    if val == '(':
        depth, j = 1, i + 1
        while depth:
            if toks[j][1] == '(':
                depth += 1
            elif toks[j][1] == ')':
                depth -= 1
            j += 1
        expr = ' '.join(t[1] for t in toks[i:j])
        if not re.fullmatch(r'[\s0-9a-fA-FxX()+\-*<>|&~]+', expr):
            raise Error('bad expression %r' % expr)
        try:
            value = eval(expr, {'__builtins__': {}})  # noqa: S307 (checked above)
        except (SyntaxError, ValueError, TypeError) as e:
            raise Error('bad expression %r' % expr) from e
        if isinstance(value, bool) or not isinstance(value, int):
            raise Error('bad expression %r' % expr)
        return ('num', value), j
    return ('num', int(val, 0)), i + 1


def parse(text):
    toks = tokens(text)
    i = 0
    memreserve = []
    root = None

    def expect(v):
        nonlocal i
        if toks[i][1] != v:
            raise Error('expected %r, found %r' % (v, toks[i][1]))
        i += 1

    def parse_node(name, label):
        nonlocal i
        n = Node(name, label)
        expect('{')
        while toks[i][1] != '}':
            lbl = None
            if toks[i][1].endswith(':'):
                lbl = toks[i][1][:-1]
                i += 1
            nm = toks[i][1]
            i += 1
            if toks[i][1] == '{':
                n.children.append(parse_node(nm, lbl))
                continue
            parts = []
            if toks[i][1] == '=':
                i += 1
                while True:
                    k, v = toks[i]
                    if v == '<':
                        i += 1
                        while toks[i][1] != '>':
                            c, i = cell_expr(toks, i)
                            parts.append(('ref', c[1]) if c[0] == 'ref'
                                         else ('bytes', struct.pack('>I', c[1] & 0xffffffff)))
                        i += 1
                    elif k == 'str':
                        s = bytes(v[1:-1], 'utf-8').decode('unicode_escape').encode('latin-1')
                        parts.append(('bytes', s + b'\0'))
                        i += 1
                    elif v == '[':
                        i += 1
                        hexs = ''
                        while toks[i][1] != ']':
                            hexs += toks[i][1]
                            i += 1
                        i += 1
                        parts.append(('bytes', bytes.fromhex(hexs)))
                    else:
                        raise Error('bad property value at %r' % v)
                    if toks[i][1] == ',':
                        i += 1
                        continue
                    break
            expect(';')
            n.props.append((nm, parts))
        expect('}')
        expect(';')
        return n

    while i < len(toks):
        v = toks[i][1]
        if v == '/dts-v1/':
            i += 1
            expect(';')
        elif v == '/memreserve/':
            a, i = cell_expr(toks, i + 1)
            s, i = cell_expr(toks, i)
            expect(';')
            memreserve.append((a[1], s[1]))
        elif v == '/':
            i += 1
            if root is not None:
                raise Error('a second root node')
            root = parse_node('', None)
        else:
            raise Error('unexpected %r at the top level' % v)
    if root is None:
        raise Error('no root node')
    return root, memreserve


def compile_tree(root, memreserve):
    labels = {}

    def collect(n):
        if n.label:
            if n.label in labels:
                raise Error('label %s defined twice' % n.label)
            labels[n.label] = n
        for c in n.children:
            collect(c)
    collect(root)
    next_ph = [1]

    def phandle_of(label):
        if label not in labels:
            raise Error('reference to undefined label &%s' % label)
        n = labels[label]
        if n.phandle is None:
            n.phandle = next_ph[0]
            next_ph[0] += 1
        return n.phandle

    # Resolve references first, so every referenced node has its phandle.
    def resolve(n):
        n.props = [(nm, b''.join(struct.pack('>I', phandle_of(p[1])) if p[0] == 'ref' else p[1]
                                 for p in parts)) for nm, parts in n.props]
        for c in n.children:
            resolve(c)
    resolve(root)

    strings = bytearray()
    offsets = {}

    def string_off(s):
        if s not in offsets:
            offsets[s] = len(strings)
            strings.extend(s.encode() + b'\0')
        return offsets[s]

    st = bytearray()

    def pad():
        while len(st) % 4:
            st.append(0)

    def emit(n):
        st.extend(struct.pack('>I', 1))
        st.extend(n.name.encode() + b'\0')
        pad()
        props = list(n.props)
        if n.phandle is not None and not any(nm == 'phandle' for nm, _ in props):
            props.append(('phandle', struct.pack('>I', n.phandle)))
        for nm, val in props:
            st.extend(struct.pack('>III', 3, len(val), string_off(nm)))
            st.extend(val)
            pad()
        for c in n.children:
            emit(c)
        st.extend(struct.pack('>I', 2))
    emit(root)
    st.extend(struct.pack('>I', 9))

    rsv = b''.join(struct.pack('>QQ', a, s) for a, s in memreserve) + struct.pack('>QQ', 0, 0)
    off_rsv = 40
    off_struct = off_rsv + len(rsv)
    off_strings = off_struct + len(st)
    total = off_strings + len(strings)
    header = struct.pack('>10I', 0xd00dfeed, total, off_struct, off_strings, off_rsv, 17, 16, 0,
                         len(strings), len(st))
    return header + rsv + bytes(st) + bytes(strings)


def set_string(root, spec):
    """--set /path:prop=value: sets (or adds) a string property of an existing node."""
    path, _, rest = spec.partition(':')
    prop, eq, value = rest.partition('=')
    if not path.startswith('/') or not prop or not eq:
        raise Error('--set wants /path:prop=value, not %r' % spec)
    node = root
    for part in [p for p in path.split('/') if p]:
        node = next((c for c in node.children if c.name == part), None)
        if node is None:
            raise Error('--set: no node %s' % path)
    parts = [('bytes', value.encode() + b'\0')]
    node.props = [(n, v) for n, v in node.props if n != prop] + [(prop, parts)]


def main():
    args = sys.argv[1:]
    sets = []
    while len(args) >= 2 and args[0] == '--set':
        sets.append(args[1])
        args = args[2:]
    if len(args) != 2:
        print(__doc__.strip().splitlines()[-1])
        return 2
    try:
        with open(args[0]) as f:
            root, memreserve = parse(f.read())
        for s in sets:
            set_string(root, s)
        blob = compile_tree(root, memreserve)
    except (Error, IndexError) as e:
        print('dts2dtb: %s: %s' % (args[0], e or 'unexpected end of input'), file=sys.stderr)
        return 1
    with open(args[1], 'wb') as f:
        f.write(blob)
    return 0


if __name__ == '__main__':
    sys.exit(main())
