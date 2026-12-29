#!/usr/bin/env python3
"""The ctest names a preset would register, read from the CMake files without configuring.

  tools/cmake_tests.py [-p PRESET]     print the names, one per line
  tools/cmake_tests.py --self-test     unit checks, then the names compared with ctest's for
                                       every preset configured in this checkout

`check.py list` uses this when build/<preset> is not configured here (a fresh worktree),
so a lookup does not wait minutes for a configure (review 2026-12-11-navigability,
finding 3). It is a small interpreter for the CMake this tree writes: it starts at the
root CMakeLists.txt with the preset's cache variables and toolchain file, runs cmake/vtr.cmake's
own functions (so vtr_test's, vtr_fuzz's and the image helpers' conditions apply as
written), follows vtr_require and add_subdirectory, and records every add_test. It knows
set, list, string, math, if, foreach, function, cmake_parse_arguments and the like;
commands that only describe a build (target properties, install, file(WRITE)) are skipped.
A `message(FATAL_ERROR)`, or a construct it cannot follow, raises Unsupported: the caller
then says it cannot list tests without a configure, rather than print a wrong list.
`test_sources()` also gives each test's executable's sources (add_executable and
target_sources), and `case_names()` the TEST_CASE names in a file: `mutate.py
--check-spec` checks an entry's test and filter with them.
"""
import functools
import json
import os
import platform
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import cmake_kept  # noqa: E402  what was read, until something it depends on changes


class Unsupported(Exception):
    pass


class _Return(Exception):
    pass


# ---- parsing ---------------------------------------------------------------------------

class Arg:
    __slots__ = ('text', 'kind')  # kind: 'u' unquoted, 'q' quoted, 'b' bracket

    def __init__(self, text, kind):
        self.text, self.kind = text, kind

    def __repr__(self):
        return '%s%r' % (self.kind, self.text)


_BRACKET_OPEN = re.compile(r'\[(=*)\[')


@functools.cache
def parse(text, path='<string>'):
    """[(command lower-cased, [Arg], line)] of a CMake file: one list for every preset that reads
    it, which nobody changes."""
    out, i, n, line = [], 0, len(text), 1
    while i < n:
        c = text[i]
        if c == '\n':
            line += 1
            i += 1
        elif c in ' \t\r':
            i += 1
        elif c == '#':
            m = _BRACKET_OPEN.match(text, i + 1)
            if m:
                end = text.find(']%s]' % m.group(1), m.end())
                end = n if end < 0 else end + len(m.group(1)) + 2
            else:
                end = text.find('\n', i)
                end = n if end < 0 else end
            line += text.count('\n', i, end)
            i = end
        else:
            m = re.compile(r'[A-Za-z_][A-Za-z0-9_]*').match(text, i)
            if not m:
                raise Unsupported('%s:%d: unexpected %r' % (path, line, c))
            name, start_line = m.group(0).lower(), line
            i = m.end()
            while i < n and text[i] in ' \t':
                i += 1
            if i >= n or text[i] != '(':
                raise Unsupported('%s:%d: expected ( after %s' % (path, line, name))
            args, i, line = _parse_args(text, i + 1, line, path)
            out.append((name, args, start_line))
    return out


def _parse_args(text, i, line, path):
    args, depth, n = [], 0, len(text)
    while True:
        if i >= n:
            raise Unsupported('%s:%d: unterminated command' % (path, line))
        c = text[i]
        if c == '\n':
            line += 1
            i += 1
        elif c in ' \t\r':
            i += 1
        elif c == '#':
            m = _BRACKET_OPEN.match(text, i + 1)
            end = (text.find(']%s]' % m.group(1), m.end()) + len(m.group(1)) + 2) if m else \
                text.find('\n', i)
            line += text.count('\n', i, end)
            i = end
        elif c == '(':
            depth += 1
            args.append(Arg('(', 'u'))
            i += 1
        elif c == ')':
            if depth == 0:
                return args, i + 1, line
            depth -= 1
            args.append(Arg(')', 'u'))
            i += 1
        elif c == '"':
            j, buf = i + 1, []
            while text[j] != '"':
                if text[j] == '\\':
                    nxt = text[j + 1]
                    if nxt == '\n':
                        line += 1  # a line continuation
                    else:
                        buf.append({'n': '\n', 't': '\t', 'r': '\r', ';': '\\;'}.get(nxt, nxt))
                    j += 2
                    continue
                if text[j] == '\n':
                    line += 1
                buf.append(text[j])
                j += 1
            args.append(Arg(''.join(buf), 'q'))
            i = j + 1
        elif _BRACKET_OPEN.match(text, i):
            m = _BRACKET_OPEN.match(text, i)
            end = text.find(']%s]' % m.group(1), m.end())
            body = text[m.end():end]
            line += body.count('\n')
            args.append(Arg(body[1:] if body.startswith('\n') else body, 'b'))
            i = end + len(m.group(1)) + 2
        else:
            j, buf, gen = i, [], 0
            while j < n:
                ch = text[j]
                if ch == '\\':
                    buf.append(text[j:j + 2])
                    j += 2
                    continue
                if ch == '$' and text.startswith('$<', j):
                    gen += 1
                elif ch == '>' and gen:
                    gen -= 1
                elif gen == 0 and (ch in ' \t\r\n()#' or ch == '"'):
                    break
                buf.append(ch)
                j += 1
            args.append(Arg(''.join(buf), 'u'))
            i = j


def _blocks(cmds, i=0, ends=()):
    """Nests if/foreach/while/function/macro bodies: a list of nodes, and the index after."""
    nodes = []
    while i < len(cmds):
        name, args, line = cmds[i]
        if name in ends:
            return nodes, i
        if name == 'if':
            branches, else_body = [], None
            cond = args
            while True:
                body, i = _blocks(cmds, i + 1, ('elseif', 'else', 'endif'))
                if i >= len(cmds):
                    raise Unsupported('line %d: if without endif' % line)
                kw = cmds[i][0]
                if cond is not None:
                    branches.append((cond, body))
                else:
                    else_body = body
                if kw == 'endif':
                    break
                cond = cmds[i][1] if kw == 'elseif' else None
            nodes.append(('if', (branches, else_body or []), line))
        elif name in ('foreach', 'while', 'function', 'macro'):
            end = 'end' + name
            body, i = _blocks(cmds, i + 1, (end,))
            if i >= len(cmds):
                raise Unsupported('line %d: %s without %s' % (line, name, end))
            nodes.append((name, (args, body), line))
        else:
            nodes.append((name, args, line))
        i += 1
    return nodes, i


# ---- values ----------------------------------------------------------------------------

_FALSE = {'0', 'OFF', 'NO', 'FALSE', 'N', 'IGNORE', 'NOTFOUND', ''}
_TRUE = {'1', 'ON', 'YES', 'TRUE', 'Y'}


@functools.cache
def _constant(s):
    """True or False for a CMake boolean constant, None for anything else."""
    u = s.upper()
    if u in _TRUE:
        return True
    if u in _FALSE or u.endswith('-NOTFOUND'):
        return False
    if re.fullmatch(r'[+-]?(\d+\.?\d*|\.\d+)', s):
        return float(s) != 0
    return None


def _truthy(value):
    c = _constant(value)
    return c if c is not None else True


def split_list(value, keep_empty=False):
    """A CMake list: ';'-separated, '\\;' kept as a literal ';'. Empty elements are dropped
    (an unquoted argument's expansion), or with `keep_empty` kept, as `list()`,
    `foreach(IN LISTS)` and `if(IN_LIST)` keep them (`list(LENGTH)` of ";a" is 2); the
    empty string is the empty list either way."""
    if value == '':
        return []
    if ';' not in value:  # nearly every one of the millions that a preset takes
        return [value]
    parts = re.split(r'(?<!\\);', value)
    return [p.replace('\\;', ';') for p in parts if keep_empty or p != '']


_VAR_REF = re.compile(r'\$(ENV|CACHE)?\{([^${}]*)\}')
# Variables that a configure sets. A condition on one that the reader does not know is read as if
# it were empty, which says nothing about the real one.
OF_CMAKE = re.compile(r'CMAKE_\w+|PROJECT_\w+|\w+_FOUND|WIN32|MSVC\w*|UNIX|LINUX|APPLE|MINGW')
# These are empty in a configure too, unless the preset or the toolchain sets them.
OFTEN_UNSET = {'CMAKE_CROSSCOMPILING', 'CMAKE_CROSSCOMPILING_EMULATOR', 'CMAKE_CXX_FLAGS',
               'CMAKE_SCRIPT_MODE_FILE', 'WIN32'}


class Interp:
    def __init__(self, variables, root=ROOT):
        self.root = root
        # Every look at something outside this object goes through it (cmake_kept.py).
        self.asked = cmake_kept.Asked()
        self.scope = dict(variables)
        self.functions = {}
        self.targets = {}  # name -> type
        self.sources = {}  # executable name -> absolute source paths
        self.library_sources = {}  # library name -> the same
        self.commands = {}  # test name -> its COMMAND's first word
        self.words = {}  # test name -> its COMMAND's words
        self.wrapped = {}  # test name -> the targets whose files its later words name
        self.asks_names = set()  # Windows programs with ASKS_NAMES (cmake/vtr.cmake)
        self.links = {}  # target -> what target_link_libraries names for it
        self.disabled = set()  # tests registered and never run: the property DISABLED
        self.labels = {}  # test name -> its LABELS
        self.limits = {}  # test name -> its TIMEOUT, as set_tests_properties gives it
        self.dirs = {}  # test name -> the source directory whose CMakeLists added it
        self.test_names = set()  # every add_test so far, for if(TEST name)
        # A directory's tests, then its subdirectories' in the order they were added: the
        # order ctest lists them in.
        self.top = self.node = {'tests': [], 'subs': []}
        self.cache = {}
        # GLOBAL properties (set_property/get_property): vtr.cmake's VTR_DEFINING_<target>
        # guard, without which a dependency cycle through tests (simulation needs netstack,
        # whose tests need simulation) reads a component's CMakeLists twice.
        self.global_properties = {}
        self.unknown = {}  # variable of CMake's that no condition should have asked: that one
        self.dir = root

    @property
    def tests(self):
        out, stack = [], [self.top]
        while stack:
            n = stack.pop()
            out += n['tests']
            stack += reversed(n['subs'])
        return out

    # -- variables
    def expand(self, s):
        if '$' not in s:
            return s
        for _ in range(64):
            m = None
            for m in _VAR_REF.finditer(s):
                pass  # the last match is innermost-safe: [^${}] excludes nesting
            if m is None:
                return s
            kind, name = m.group(1), m.group(2)
            if kind == 'ENV':
                val = self.asked.ask('env', name) or ''
            elif kind == 'CACHE':
                val = self.cache.get(name, '')
            else:
                val = self.lookup(name, '')
            s = s[:m.start()] + val + s[m.end():]
        raise Unsupported('variable expansion does not end: %r' % s)

    def args(self, raw):
        """Evaluated arguments: unquoted ones expanded and split as lists."""
        out = []
        for a in raw:
            if a.kind == 'b':
                out.append(a.text)
            elif a.kind == 'q':
                out.append(self.expand(a.text))
            else:
                out.extend(split_list(self.expand(a.text)))
        return out

    def lookup(self, name, default=None):
        """A normal variable, else the cache entry of that name (as CMake reads them)."""
        if name in self.scope:
            return self.scope[name]
        return self.cache.get(name, default)

    # -- running
    def run_file(self, path, new_scope):
        nodes, _ = _blocks(parse(self.asked.ask('text', path), path))
        saved_scope, saved_dir = self.scope, self.dir
        saved_list = (self.scope.get('CMAKE_CURRENT_LIST_DIR'),
                      self.scope.get('CMAKE_CURRENT_LIST_FILE'))
        if new_scope:
            self.scope = dict(self.scope)
            self.scope['__parent__'] = saved_scope
        d = os.path.dirname(os.path.abspath(path))
        self.scope['CMAKE_CURRENT_LIST_DIR'] = d
        self.scope['CMAKE_CURRENT_LIST_FILE'] = path
        if new_scope:
            self.scope['CMAKE_CURRENT_SOURCE_DIR'] = d
            self.dir = d
        try:
            self.run(nodes)
        except _Return:
            pass
        finally:
            if new_scope:
                self.scope = saved_scope
            else:
                for k, v in zip(('CMAKE_CURRENT_LIST_DIR', 'CMAKE_CURRENT_LIST_FILE'),
                                saved_list):
                    if v is None:
                        self.scope.pop(k, None)
                    else:
                        self.scope[k] = v
            self.dir = saved_dir

    def run(self, nodes):
        for name, payload, line in nodes:
            if name == 'if':
                branches, else_body = payload
                matters = self.acts([n for _, body in branches for n in body] + else_body)
                for cond, body in branches:
                    if matters:
                        self._note_unknown(cond)
                    if self.condition(cond):
                        self.run(body)
                        break
                else:
                    self.run(else_body)
            elif name == 'foreach':
                self.foreach(*payload)
            elif name == 'while':
                raise Unsupported('line %d: while()' % line)
            elif name in ('function', 'macro'):
                args, body = payload
                a = self.args(args)
                self.functions[a[0].lower()] = (name, a[1:], body)
            else:
                self.command(name, payload, line)

    def foreach(self, raw, body):
        a = self.args(raw)
        var, rest = a[0], a[1:]
        if rest and rest[0] == 'RANGE':
            nums = [int(x) for x in rest[1:]]
            start, stop, step = (0, nums[0], 1) if len(nums) == 1 else (
                nums[0], nums[1], nums[2] if len(nums) > 2 else 1)
            items = [str(x) for x in range(start, stop + 1, step)]
        elif rest and rest[0] == 'IN':
            items, mode = [], None
            for x in rest[1:]:
                if x in ('LISTS', 'ITEMS'):
                    mode = x
                elif x == 'ZIP_LISTS':
                    raise Unsupported('foreach ZIP_LISTS')
                elif mode == 'LISTS':
                    items.extend(split_list(self.lookup(x, ''), keep_empty=True))
                else:
                    items.append(x)
        else:
            items = rest
        had, old = var in self.scope, self.scope.get(var)
        for item in items:
            self.scope[var] = item
            self.run(body)
        if had:
            self.scope[var] = old
        else:
            self.scope.pop(var, None)

    def call(self, kind, params, body, a):
        saved = self.scope
        if kind == 'function':
            self.scope = dict(saved)
            self.scope['__parent__'] = saved
        names = {'ARGC': str(len(a)), 'ARGV': ';'.join(a), 'ARGN': ';'.join(a[len(params):])}
        for i, v in enumerate(a):
            names['ARGV%d' % i] = v
        for p, v in zip(params, a):
            names[p] = v
        self.scope.update(names)
        try:
            self.run(body)
        except _Return:
            pass
        finally:
            self.scope = saved

    def acts(self, nodes):
        """Whether running `nodes` could change which tests there are: they hold a command that
        this reader follows. Link options do not, nor does an error, which leaves no test."""
        for name, payload, _ in nodes:
            if name == 'if':
                branches, else_body = payload
                if self.acts(else_body) or any(self.acts(body) for _, body in branches):
                    return True
            elif name == 'foreach':
                if self.acts(payload[1]):
                    return True
            elif name != 'message' and (name in ('function', 'macro') or name in self.functions or
                                        hasattr(self, 'c_' + name)):
                return True
        return False

    # -- conditions
    def _note_unknown(self, raw):
        for a in raw:
            if a.kind == 'u':
                self._known(a.text, raw)
            for m in _VAR_REF.finditer(a.text) if a.kind != 'b' else ():
                self._known(m.group(2), raw)

    def condition(self, raw):
        items = []
        for a in raw:
            if a.kind == 'u' and a.text in ('(', ')'):
                items.append(a.text)
            elif a.kind == 'u':
                items.extend((v, True) for v in split_list(self.expand(a.text)) or [''])
            else:
                items.append((self.expand(a.text) if a.kind == 'q' else a.text, False))
        return self._cond(items)

    def _known(self, name, raw):
        """Notes in `unknown` a variable that CMake itself sets and this reader does not."""
        if OF_CMAKE.fullmatch(name) and name not in OFTEN_UNSET and self.lookup(name) is None:
            self.unknown.setdefault(name, 'if(%s)' % ' '.join(
                '"%s"' % a.text if a.kind == 'q' else a.text for a in raw))

    UNARY = {'EXISTS', 'COMMAND', 'DEFINED', 'TARGET', 'IS_DIRECTORY', 'IS_ABSOLUTE', 'POLICY',
             'TEST', 'IS_SYMLINK', 'IS_READABLE'}
    BINARY = {'EQUAL', 'LESS', 'LESS_EQUAL', 'GREATER', 'GREATER_EQUAL', 'STREQUAL', 'STRLESS',
              'STRLESS_EQUAL', 'STRGREATER', 'STRGREATER_EQUAL', 'VERSION_EQUAL', 'VERSION_LESS',
              'VERSION_LESS_EQUAL', 'VERSION_GREATER', 'VERSION_GREATER_EQUAL', 'MATCHES',
              'IN_LIST', 'PATH_EQUAL'}

    def _operand(self, item):
        """The value of a binary operator's operand: an unquoted variable name is read."""
        v, unquoted = item
        value = self.lookup(v) if unquoted else None
        return v if value is None else value

    def _bool(self, item):
        if isinstance(item, bool):
            return item
        v, unquoted = item
        c = _constant(v)
        if c is not None:
            return c
        if not unquoted:
            return False
        value = self.lookup(v)
        return value is not None and _truthy(value)

    @staticmethod
    def _kw(item, words):
        return isinstance(item, tuple) and item[1] and item[0] in words

    def _cond(self, items):
        # Parentheses, innermost first.
        while '(' in items:
            close = items.index(')')
            open_ = max(i for i in range(close) if items[i] == '(')
            items[open_:close + 1] = [self._cond(items[open_ + 1:close])]
        out = []
        i = 0
        while i < len(items):  # unary tests
            it = items[i]
            if self._kw(it, self.UNARY) and i + 1 < len(items):
                arg = items[i + 1][0]
                op = it[0]
                if op == 'DEFINED':
                    m = re.fullmatch(r'(ENV|CACHE)\{(.*)\}', arg)
                    if m and m.group(1) == 'ENV':
                        r = self.asked.ask('env', m.group(2)) is not None
                    elif m:
                        r = m.group(2) in self.cache
                    else:
                        r = self.lookup(arg) is not None
                elif op == 'TARGET':
                    r = arg in self.targets
                elif op == 'TEST':
                    r = arg in self.test_names
                elif op == 'EXISTS':
                    r = self.asked.ask('exists', arg)
                elif op == 'IS_DIRECTORY':
                    r = self.asked.ask('isdir', arg)
                elif op == 'IS_ABSOLUTE':
                    r = os.path.isabs(arg)
                elif op == 'COMMAND':
                    r = arg.lower() in self.functions
                elif op == 'POLICY':
                    r = True
                else:
                    raise Unsupported('if(%s)' % op)
                out.append(r)
                i += 2
            else:
                out.append(it)
                i += 1
        items, out, i = out, [], 0
        while i < len(items):  # binary tests
            if i + 2 < len(items) and self._kw(items[i + 1], self.BINARY):
                out.append(self._binary(items[i], items[i + 1][0], items[i + 2]))
                i += 3
            else:
                out.append(items[i])
                i += 1
        items = out
        for i in range(len(items) - 1, -1, -1):  # NOT, right to left
            if self._kw(items[i], {'NOT'}) and i + 1 < len(items):
                items[i:i + 2] = [not self._bool(items[i + 1])]
        for op in ('AND', 'OR'):
            while True:
                idx = next((k for k in range(1, len(items) - 1) if self._kw(items[k], {op})), None)
                if idx is None:
                    break
                a, b = self._bool(items[idx - 1]), self._bool(items[idx + 1])
                items[idx - 1:idx + 2] = [(a and b) if op == 'AND' else (a or b)]
        if len(items) != 1:
            raise Unsupported('condition %r' % (items,))
        return self._bool(items[0])

    def _binary(self, left, op, right):
        if isinstance(left, bool) or isinstance(right, bool):
            raise Unsupported('binary %s on a condition' % op)
        a = self._operand(left)
        if op == 'IN_LIST':
            return a in split_list(self.lookup(right[0], ''), keep_empty=True)
        b = self._operand(right)
        if op == 'MATCHES':
            return re.search(b, a) is not None
        if op.startswith('STR') or op == 'PATH_EQUAL':
            cmp = (a > b) - (a < b)
            base = op[3:] if op.startswith('STR') else 'EQUAL'
        elif op.startswith('VERSION_'):
            def ver(s):
                return [int(x) for x in re.findall(r'\d+', s)] or [0]
            va, vb = ver(a), ver(b)
            cmp = (va > vb) - (va < vb)
            base = op[8:]
        else:
            try:
                fa, fb = float(a), float(b)
            except ValueError:
                return False
            cmp = (fa > fb) - (fa < fb)
            base = op
        return {'EQUAL': cmp == 0, 'LESS': cmp < 0, 'LESS_EQUAL': cmp <= 0, 'GREATER': cmp > 0,
                'GREATER_EQUAL': cmp >= 0}[base]

    # -- commands
    def command(self, name, raw, line):
        if name in self.functions:
            kind, params, body = self.functions[name]
            self.call(kind, params, body, self.args(raw))
            return
        handler = getattr(self, 'c_' + name, None)
        if handler is not None:
            handler(self.args(raw), raw)

    def c_set(self, a, raw):
        if not a:
            return
        var, vals = a[0], a[1:]
        parent = 'PARENT_SCOPE' in vals
        if 'CACHE' in vals:
            # Policy CMP0126 (NEW from 3.21): the normal variable, if any, is left alone.
            k = vals.index('CACHE')
            if 'FORCE' in vals[k:] or var not in self.cache:
                self.cache[var] = ';'.join(vals[:k])
            return
        vals = [v for v in vals if v != 'PARENT_SCOPE']
        target = self.scope.get('__parent__') if parent else self.scope
        if target is None:
            return
        if vals:
            target[var] = ';'.join(vals)
        else:
            target.pop(var, None)

    def c_set_property(self, a, raw):
        # Only `set_property(GLOBAL [APPEND] PROPERTY name values...)`, and a test's LABELS.
        if a[:1] == ['TEST'] and 'PROPERTY' in a and a[a.index('PROPERTY') + 1] == 'LABELS':
            at = a.index('PROPERTY')
            for test in a[1:at]:
                if test != 'APPEND':
                    kept = self.labels.get(test, []) if 'APPEND' in a[1:at] else []
                    self.labels[test] = kept + split_list(';'.join(a[at + 2:]))
            return
        if len(a) < 3 or a[0] != 'GLOBAL':
            return
        append = a[1] == 'APPEND'
        rest = a[2:] if append else a[1:]
        if len(rest) < 2 or rest[0] != 'PROPERTY':
            return
        name, vals = rest[1], rest[2:]
        cur = split_list(self.global_properties.get(name, ''), keep_empty=True) if append else []
        self.global_properties[name] = ';'.join(cur + vals)

    def c_get_property(self, a, raw):
        # Only `get_property(var GLOBAL PROPERTY name)` and `(var DIRECTORY dir PROPERTY TESTS)`.
        if len(a) >= 4 and a[1] == 'GLOBAL' and a[2] == 'PROPERTY':
            self.scope[a[0]] = self.global_properties.get(a[3], '')
        elif len(a) >= 5 and a[1] == 'DIRECTORY' and a[3:5] == ['PROPERTY', 'TESTS']:
            where = os.path.normpath(os.path.join(self.dir, a[2]))
            self.scope[a[0]] = ';'.join(
                n for n in self.tests if os.path.normpath(self.dirs[n]) == where)

    def c_unset(self, a, raw):
        if a:
            self.scope.pop(a[0], None)

    def c_option(self, a, raw):
        if a and self.lookup(a[0]) is None:
            self.cache[a[0]] = 'ON' if len(a) > 2 and _truthy(a[2]) else 'OFF'

    def c_list(self, a, raw):
        op, var, rest = a[0], a[1], a[2:]
        cur = split_list(self.lookup(var, ''), keep_empty=True)
        if op == 'APPEND':
            self.scope[var] = ';'.join(cur + rest)
        elif op == 'PREPEND':
            self.scope[var] = ';'.join(rest + cur)
        elif op == 'GET':
            self.scope[rest[-1]] = ';'.join(cur[int(i)] for i in rest[:-1])
        elif op == 'LENGTH':
            self.scope[rest[0]] = str(len(cur))
        elif op == 'FIND':
            self.scope[rest[1]] = str(cur.index(rest[0]) if rest[0] in cur else -1)
        elif op == 'REMOVE_ITEM':
            self.scope[var] = ';'.join(x for x in cur if x not in rest)
        elif op == 'TRANSFORM' and rest[:1] == ['PREPEND']:
            self.scope[var] = ';'.join(rest[1] + x for x in cur)
        elif op == 'JOIN':
            self.scope[rest[1]] = rest[0].join(cur)
        elif op == 'FILTER':
            keep = rest[0] == 'INCLUDE'
            self.scope[var] = ';'.join(x for x in cur if bool(re.search(rest[2], x)) == keep)
        else:
            raise Unsupported('list(%s)' % op)

    def c_string(self, a, raw):
        op = a[0]
        if op == 'REPLACE':
            self.scope[a[3]] = ''.join(a[4:]).replace(a[1], a[2])
        elif op in ('TOUPPER', 'TOLOWER'):
            self.scope[a[2]] = a[1].upper() if op == 'TOUPPER' else a[1].lower()
        elif op == 'APPEND':
            self.scope[a[1]] = self.lookup(a[1], '') + ''.join(a[2:])
        elif op == 'REPEAT':
            self.scope[a[3]] = a[1] * int(a[2])
        elif op == 'REGEX' and a[1] == 'MATCH':
            m = re.search(a[2], ''.join(a[4:]))
            self.scope[a[3]] = m.group(0) if m else ''
            for i, group in enumerate(m.groups() if m else (), 1):
                self.scope['CMAKE_MATCH_%d' % i] = group or ''
        elif op == 'JSON':
            error = None
            if a[2] == 'ERROR_VARIABLE':
                error, a = a[3], a[:2] + a[4:]
            out, mode, doc, keys = a[1], a[2], a[3], a[4:]
            v = json.loads(doc)
            try:
                for k in keys:
                    v = v[int(k)] if isinstance(v, list) else v[k]
            except (KeyError, IndexError):
                if error is None:
                    raise
                self.scope[error] = "member '%s' not found" % ' '.join(keys)
                self.scope[out] = '-'.join(keys + ['NOTFOUND'])
                return
            if error is not None:
                self.scope[error] = 'NOTFOUND'
            if mode == 'LENGTH':
                self.scope[out] = str(len(v))
            elif mode == 'GET':
                self.scope[out] = v if isinstance(v, str) else json.dumps(v)
            else:
                raise Unsupported('string(JSON %s)' % mode)
        else:
            raise Unsupported('string(%s)' % op)

    def c_math(self, a, raw):
        expr = a[2]
        if not re.fullmatch(r'[\d\s+\-*/%()]+', expr):
            raise Unsupported('math(EXPR %r)' % expr)
        self.scope[a[1]] = str(int(eval(expr.replace('/', '//'))))  # noqa: S307 digits only

    def c_file(self, a, raw):
        if a[0] == 'READ':
            self.scope[a[2]] = self.asked.ask('text', a[1])
        elif a[0] == 'STRINGS':
            # file(STRINGS path var [REGEX r] [LIMIT_COUNT n]): the lines, as a list
            # (crypto reads /proc/cpuinfo's flags this way).
            opts = dict(zip(a[3::2], a[4::2]))
            if set(opts) - {'REGEX', 'LIMIT_COUNT'}:
                raise Unsupported('file(STRINGS %s)' % ' '.join(opts))
            lines = self.asked.ask('lines', a[1], opts.get('REGEX'), int(opts['LIMIT_COUNT'])
                                   if 'LIMIT_COUNT' in opts else None)
            self.scope[a[2]] = ';'.join(s.replace(';', r'\;') for s in lines)

    def c_get_filename_component(self, a, raw):
        var, path, mode = a[0], a[1], a[2]
        if mode in ('ABSOLUTE', 'REALPATH'):
            self.scope[var] = os.path.normpath(os.path.join(self.dir, path))
        elif mode == 'DIRECTORY':
            self.scope[var] = os.path.dirname(path)
        elif mode == 'NAME':
            self.scope[var] = os.path.basename(path)
        else:
            raise Unsupported('get_filename_component %s' % mode)

    def c_cmake_parse_arguments(self, a, raw):
        if a[0] == 'PARSE_ARGV':
            raise Unsupported('cmake_parse_arguments(PARSE_ARGV)')
        prefix, options, one, multi = a[0], split_list(a[1]), split_list(a[2]), split_list(a[3])
        values, cur = {}, None
        for x in a[4:]:
            if x in options:
                values[x], cur = 'TRUE', None
            elif x in one or x in multi:
                cur = x
                values.setdefault(x, [])
                if x in one:
                    values[x] = []
            elif cur is not None:
                values[cur].append(x)
                if cur in one:
                    cur = None
        for o in options:
            self.scope['%s_%s' % (prefix, o)] = values.get(o, 'FALSE')
        for k in one + multi:
            if k in values and values[k]:
                self.scope['%s_%s' % (prefix, k)] = ';'.join(values[k])
            else:
                self.scope.pop('%s_%s' % (prefix, k), None)

    def c_return(self, a, raw):
        raise _Return()

    def c_message(self, a, raw):
        if a and a[0] in ('FATAL_ERROR', 'SEND_ERROR'):
            raise Unsupported('message(%s): %s' % (a[0], ' '.join(a[1:])[:200]))

    def c_include(self, a, raw):
        path = a[0]
        if not os.path.isabs(path):
            path = os.path.join(self.dir, path)
        if not path.endswith('.cmake') or not self.asked.ask('isfile', path):
            return  # a CMake module (GNUInstallDirs, CMakePackageConfigHelpers)
        self.run_file(os.path.normpath(path), new_scope=False)

    def c_include_guard(self, a, raw):
        """include_guard(GLOBAL): the file runs once. Without it a second directory's include
        runs the file again, and so gets the variables it sets."""
        if a[:1] != ['GLOBAL']:
            raise Unsupported('include_guard without GLOBAL')
        key = '__included__' + self.scope['CMAKE_CURRENT_LIST_FILE']
        if key in self.cache:
            raise _Return()
        self.cache[key] = '1'

    def c_add_subdirectory(self, a, raw):
        path = a[0] if os.path.isabs(a[0]) else os.path.join(self.dir, a[0])
        parent = self.node
        self.node = {'tests': [], 'subs': []}
        parent['subs'].append(self.node)
        try:
            self.run_file(os.path.join(path, 'CMakeLists.txt'), new_scope=True)
        finally:
            self.node = parent

    def c_find_program(self, a, raw):
        var = a[0]
        if self.cache.get(var, '') and not self.cache[var].endswith('NOTFOUND'):
            self.scope[var] = self.cache[var]
            return
        names = a[2:a.index('PATHS')] if 'PATHS' in a else a[1:]
        names = [n for n in names if n not in ('NAMES', 'REQUIRED', 'NO_DEFAULT_PATH')]
        found = next(filter(None, (self.asked.ask('which', n) for n in names)), None)
        self.cache[var] = self.scope[var] = found or var + '-NOTFOUND'

    def c_find_library(self, a, raw):
        self.scope[a[0]] = a[0] + '-NOTFOUND'  # unknown without a configure: assume absent

    def c_find_package(self, a, raw):
        pkg = a[0]
        if pkg == 'Python3':
            self.scope['Python3_FOUND'] = 'TRUE'
            self.scope['Python3_EXECUTABLE'] = sys.executable
        else:
            self.scope[pkg + '_FOUND'] = 'FALSE'

    def _target(self, name, kind):
        self.targets[name] = kind

    def c_add_executable(self, a, raw):
        self._target(a[0], 'EXECUTABLE')
        self.sources[a[0]] = []
        self._add_sources(a[0], a[1:])

    def c_target_sources(self, a, raw):
        if a and a[0] in self.sources:
            self._add_sources(a[0], a[1:])
        elif a and a[0] in self.library_sources:
            self._add_sources(a[0], a[1:], self.library_sources)

    def _add_sources(self, target, items, into=None):
        skip = {'WIN32', 'MACOSX_BUNDLE', 'EXCLUDE_FROM_ALL', 'PRIVATE', 'PUBLIC', 'STATIC',
                'SHARED', 'OBJECT', 'MODULE', 'INTERFACE', 'IMPORTED', 'ALIAS', 'GLOBAL'}
        found = (self.sources if into is None else into)[target]
        for s in items:
            if s not in skip and '$<' not in s:
                found.append(os.path.normpath(os.path.join(self.dir, s)))

    def c_add_library(self, a, raw):
        kinds = {'STATIC': 'STATIC_LIBRARY', 'SHARED': 'SHARED_LIBRARY', 'OBJECT':
                 'OBJECT_LIBRARY', 'INTERFACE': 'INTERFACE_LIBRARY', 'MODULE': 'MODULE_LIBRARY'}
        kind = next((kinds[x] for x in a[1:2] if x in kinds), 'STATIC_LIBRARY')
        if len(a) > 2 and a[1] == 'ALIAS':
            kind = self.targets.get(a[2], kind)
        else:
            self.library_sources[a[0]] = []
            self._add_sources(a[0], a[1:], self.library_sources)
        self._target(a[0], kind)

    def c_target_link_libraries(self, a, raw):
        named = [x for x in a[1:] if x not in ('PRIVATE', 'PUBLIC', 'INTERFACE')]
        self.links.setdefault(a[0], []).extend(named)

    def c_add_custom_target(self, a, raw):
        self._target(a[0], 'UTILITY')

    def c_get_target_property(self, a, raw):
        var, tgt, prop = a[0], a[1], a[2]
        self.scope[var] = self.targets.get(tgt, var + '-NOTFOUND') if prop == 'TYPE' else \
            var + '-NOTFOUND'

    def c_add_test(self, a, raw):
        name = a[a.index('NAME') + 1] if 'NAME' in a else a[0]
        rest = a[a.index('COMMAND') + 1:] if 'COMMAND' in a else a[1:]
        self.commands[name] = rest[0] if rest else ''
        self.words[name] = rest
        self.wrapped[name] = re.findall(r'\$<TARGET_FILE:([^>]+)>', ' '.join(rest[1:]))
        self.dirs[name] = self.dir
        self.node['tests'].append(name)
        self.test_names.add(name)

    def c_set_target_properties(self, a, raw):
        at = a.index('PROPERTIES')
        if _truthy(dict(zip(a[at + 1::2], a[at + 2::2])).get('VTR_GUARD_ASKS_NAMES', 'OFF')):
            self.asks_names |= set(a[:at])

    def c_set_tests_properties(self, a, raw):
        at = a.index('PROPERTIES')
        properties = dict(zip(a[at + 1::2], a[at + 2::2]))
        if _truthy(properties.get('DISABLED', 'OFF')):
            self.disabled |= set(a[:at])
        if 'TIMEOUT' in properties:
            self.limits.update(dict.fromkeys(a[:at], properties['TIMEOUT']))
        if 'LABELS' in properties:
            for test in a[:at]:
                self.labels[test] = split_list(properties['LABELS'])

    def c_enable_testing(self, a, raw):
        pass


# ---- presets ---------------------------------------------------------------------------

def preset_variables(preset, root=ROOT):
    """(cache variables, toolchain file or None) of a configure preset, inherits resolved."""
    with open(os.path.join(root, 'CMakePresets.json')) as f:
        return preset_of(f.read(), preset, root)


def preset_of(text, preset, root):
    """preset_variables, from the text of a CMakePresets.json. Every preset an `inherits`
    list names counts, as in CMake: a value of the preset's own wins, then the first parent's
    that has it, then the next's."""
    presets = {p['name']: p for p in json.loads(text)['configurePresets']}
    if preset not in presets:
        raise Unsupported('no configure preset %r' % preset)

    def resolve(name):
        p = presets[name]
        parents = p.get('inherits') or []
        parents = [parents] if isinstance(parents, str) else parents
        cache, toolchain = {}, None
        for parent in reversed([n for n in parents if n in presets]):
            above, above_toolchain = resolve(parent)
            cache.update(above)
            toolchain = above_toolchain or toolchain
        for k, v in p.get('cacheVariables', {}).items():
            cache[k] = v['value'] if isinstance(v, dict) else str(v)
        return cache, p.get('toolchainFile', toolchain)

    cache, toolchain = resolve(preset)
    if toolchain:
        toolchain = toolchain.replace('${sourceDir}', root)
    return cache, toolchain


def test_names(preset='linux-gcc', root=ROOT):
    """The ctest names `cmake --preset PRESET` would register, in registration order."""
    return interpret(preset, root).tests


def test_labels(preset='linux-gcc', root=ROOT):
    """{ctest name: its LABELS} for every test the preset would register."""
    it = interpret(preset, root)
    return {name: it.labels.get(name, []) for name in it.tests}


def test_sources(preset='linux-gcc', root=ROOT):
    """{ctest name: its executable's source paths, or None when its command is not an
    executable target here (a script, a QEMU runner)}, for every test the preset would
    register."""
    return sources_of(interpret(preset, root))


def sources_of(it):
    """test_sources' table, from an interpreter that ran (`interpret`)."""
    out = {}
    for name in it.tests:
        cmd = it.commands.get(name, '')
        m = re.fullmatch(r'\$<TARGET_FILE:([^>]+)>', cmd)
        out[name] = it.sources.get(m.group(1) if m else cmd)
    return out


def test_dirs(preset='linux-gcc', root=ROOT):
    """{ctest name: the source directory, relative to `root`, whose CMake files added it}
    for every test the preset would register (a component's tests are added in its
    directory or one below it)."""
    return dirs_of(interpret(preset, root), root)


def dirs_of(it, root=ROOT):
    """test_dirs' table, from an interpreter that ran (`interpret`)."""
    return {name: os.path.relpath(it.dirs[name], root) for name in it.tests}


def wraps_of(it):
    """{ctest name: whether it is a script run on a binary the preset builds} for every test
    (a TAP or namespace wrapper of a test binary), from an interpreter that ran."""
    return {name: any(t in it.sources for t in it.wrapped[name]) for name in it.tests}


def manifest_of(it):
    """What the configure would write to vtr-manifest.json: [{name, kind, dir, deps}] of the
    components it defines, from an interpreter that ran."""
    entries = split_list(it.global_properties.get('VTR_MANIFEST_ENTRIES', ''))
    return [json.loads(e) for e in entries]


CASE_RX = re.compile(r'^\s*TEST_CASE\(\s*((?:"(?:[^"\\\n]|\\.)*"\s*)+)\)', re.M)
LITERAL_RX = re.compile(r'"((?:[^"\\\n]|\\.)*)"')


def case_names(text):
    """(line, name) of every TEST_CASE in a source's text; a name clang-format wrapped onto
    several string literals is joined, as the compiler joins it."""
    for m in CASE_RX.finditer(text):
        yield text.count('\n', 0, m.start()) + 1, ''.join(LITERAL_RX.findall(m.group(1)))


# Where cmake/toolchains/windows-x86_64.cmake finds Microsoft's files and puts the compiler
# plugin it builds. No test's name depends on them, so a machine without them reads that
# preset too.
MACHINE_PATHS = {'VTR_WINDOWS_VC_ROOT': '/unused/14.0', 'VTR_WINDOWS_SDK_ROOT': '/unused',
                 'VTR_WINDOWS_SDK_VERSION': '10.0.0.0', 'VTR_WINDOWS_PLUGIN': '/unused.so'}


def interpret(preset='linux-gcc', root=ROOT):
    """The interpreter after running the preset's configure: its tests, executables'
    sources and test commands. `root` is absolute: with another the CMake files' own
    comparisons of directories fail, and no component's test would be there. It is the
    caller's own, read anew or from what cmake_kept.py keeps."""
    if not os.path.isabs(root):
        raise ValueError('the root of a checkout is given absolute, not as %r' % str(root))
    return cmake_kept.kept(root, preset, lambda asked: interpret_with(asked, preset, root))


def interpret_with(asked, preset, root):
    """interpret, by reading the files; `asked` gets every question."""
    cache, toolchain = preset_of(asked.ask('text', os.path.join(root, 'CMakePresets.json')),
                                 preset, root)
    variables = {
        'CMAKE_SOURCE_DIR': root, 'CMAKE_CURRENT_SOURCE_DIR': root, 'PROJECT_SOURCE_DIR': root,
        'CMAKE_BINARY_DIR': os.path.join(root, 'build', preset),
        'CMAKE_HOST_SYSTEM_NAME': 'Linux', 'CMAKE_SYSTEM_PROCESSOR': platform.machine(),
        'CMAKE_COMMAND': 'cmake',
    }
    it = Interp(variables, root)
    it.asked = asked
    it.cache.update(MACHINE_PATHS)
    it.cache.update(cache)
    if toolchain:
        it.run_file(toolchain, new_scope=False)
    # project() does the rest: a toolchain file that names the system cross-compiles, also
    # for this machine's own system (linux-aarch64).
    if it.lookup('CMAKE_SYSTEM_NAME'):
        it.scope['CMAKE_CROSSCOMPILING'] = 'TRUE'
    else:
        it.scope['CMAKE_SYSTEM_NAME'] = 'Linux'
    if it.lookup('CMAKE_SYSTEM_NAME') == 'Windows':
        it.scope['WIN32'] = '1'  # project() sets it
    compiler = os.path.basename(it.lookup('CMAKE_CXX_COMPILER', ''))
    if compiler:
        it.scope['CMAKE_CXX_COMPILER_ID'] = 'Clang' if 'clang' in compiler else 'GNU'
    it.run_file(os.path.join(root, 'CMakeLists.txt'), new_scope=True)
    return it


def ctest_names(preset, root=ROOT):
    """ctest's own list for a tree configured in this checkout, or None."""
    import subprocess
    if not os.path.exists(os.path.join(root, 'build', preset, 'CTestTestfile.cmake')):
        return None
    p = subprocess.run(['ctest', '--preset', preset, '--show-only=json-v1'], cwd=root,
                       capture_output=True, text=True)
    if p.returncode != 0:
        return None
    return [t['name'] for t in json.loads(p.stdout).get('tests', [])]


def ctest_stale(preset, root=ROOT):
    """True when a CMake input changed after the preset's tree was last generated: its
    ctest list then describes older CMake files (a merge, or a tree not built since), and
    comparing with it would fail on names this script reads correctly."""
    import subprocess
    stamp = os.path.join(root, 'build', preset, 'CTestTestfile.cmake')
    p = subprocess.run(['git', 'ls-files', '*CMakeLists.txt', '*.cmake', 'cmake/registry.json',
                        'CMakePresets.json'], cwd=root, capture_output=True, text=True)
    generated = os.path.getmtime(stamp)
    for f in p.stdout.split():
        try:
            if os.path.getmtime(os.path.join(root, f)) > generated:
                return True
        except OSError:
            pass
    return False


def difference(got, want, shown=8):
    """'' when the names read from the CMake files (`got`) are ctest's (`want`) in its
    order; else what differs: the names ctest has and the reading lacks (missing), the
    reverse (extra), a name registered more times on one side (duplicated, with both
    counts), or, with none of those, the order."""
    import collections
    if got == want:
        return ''
    g, w = collections.Counter(got), collections.Counter(want)
    parts = []
    missing, extra = sorted(set(w) - set(g)), sorted(set(g) - set(w))
    dup = sorted(n for n in set(g) & set(w) if g[n] != w[n])
    for label, names in (('missing', missing), ('extra', extra)):
        if names:
            parts.append('%s %s%s' % (label, ', '.join(names[:shown]),
                                      ' (%d more)' % (len(names) - shown)
                                      if len(names) > shown else ''))
    if dup:
        parts.append('duplicated %s' % ', '.join(
            '%s (%d read, %d in ctest)' % (n, g[n], w[n]) for n in dup[:shown]) +
            (' (%d more)' % (len(dup) - shown) if len(dup) > shown else ''))
    return '; '.join(parts) or 'same names, another order'


def self_test():
    bad = []

    def check(what, got, want):
        if got != want:
            bad.append('%s: got %r, want %r' % (what, got, want))

    it = Interp({'A': 'x;y', 'ON_VAR': 'ON', 'NUM': '3', 'E': '', 'NF': 'X-NOTFOUND',
                 'P': 'aarch64'})
    cases = [
        ('A', True), ('NOT A', False), ('UNDEFINED', False), ('E', False), ('NF', False),
        ('ON_VAR AND NUM', True), ('ON_VAR AND NOT NUM', False), ('E OR ON_VAR', True),
        ('"ON_VAR"', False), ('NUM EQUAL 3', True), ('NUM GREATER 4', False), ('N', False),
        ('P STREQUAL "aarch64"', True), ('P MATCHES "^aarch"', True),
        ('NOT P MATCHES "^(arm|riscv32)$"', True), ('x IN_LIST A', True), ('z IN_LIST A', False),
        ('DEFINED E', True), ('DEFINED ZZ', False), ('NOT (ON_VAR AND E)', True),
        ('TARGET t', False), ('1', True), ('0', False), ('"ON"', True),
    ]
    for text, want in cases:
        cmd = parse('if(%s)' % text)[0]
        check('if(%s)' % text, it.condition(cmd[1]), want)
    it.targets['t'] = 'EXECUTABLE'
    check('if(TARGET t)', it.condition(parse('if(TARGET t)')[0][1]), True)
    src = '''
set(L a b)  # a comment
foreach(v IN ITEMS "p:1" "q:2")
  string(REPLACE ":" ";" parts "${v}")
  list(GET parts 0 s)
  add_test(NAME t_${s} COMMAND x)
endforeach()
function(f name)
  cmake_parse_arguments(A "RUN" "NAME" "DEPS" ${ARGN})
  if(A_RUN)
    add_test(NAME ${A_NAME}_runs COMMAND ${A_NAME})
  endif()
  set(out ${A_NAME} PARENT_SCOPE)
endfunction()
f(ignored NAME ex RUN DEPS a b)
f(ignored NAME quiet)
add_test(NAME last_${out} COMMAND #[[ bracket ]] y)
if(NOT L)
  add_test(NAME never COMMAND z)
elseif(L)
  add_test(NAME elseif_${L} COMMAND z)  # a list argument splits: NAME elseif_a elseif_b
else()
  add_test(NAME never2 COMMAND z)
endif()
math(EXPR m "3 * 20")
add_test(NAME m${m} COMMAND z)
if(TEST m60)
  add_test(NAME has_m60 COMMAND z)
endif()
if(TEST never)
  add_test(NAME never3 COMMAND z)
endif()
get_property(d GLOBAL PROPERTY P)
if(NOT d)
  add_test(NAME unset_p COMMAND z)
endif()
set_property(GLOBAL PROPERTY P TRUE)
set_property(GLOBAL APPEND PROPERTY Q a)
set_property(GLOBAL APPEND PROPERTY Q b)
get_property(d GLOBAL PROPERTY P)
get_property(q GLOBAL PROPERTY Q)
list(LENGTH q n)
if(d)
  add_test(NAME set_p_${n} COMMAND z)
endif()
'''
    it = Interp({})
    it.run(_blocks(parse(src))[0])
    check('script tests', it.tests,
          ['t_p', 't_q', 'ex_runs', 'last_quiet', 'elseif_a', 'm60', 'has_m60', 'unset_p',
           'set_p_2'])
    try:
        Interp({}).run(_blocks(parse('message(FATAL_ERROR "no")'))[0])
        bad.append('message(FATAL_ERROR) did not raise')
    except Unsupported:
        pass
    for b in bad:
        print('[FAIL] ' + b)
    print('[%s] cmake_tests unit checks (%d conditions, 1 script)' % (
        'FAIL' if bad else 'ok', len(cases) + 1))
    # Against ctest, in every preset configured here.
    with open(os.path.join(ROOT, 'CMakePresets.json')) as f:
        presets = [p['name'] for p in json.load(f)['configurePresets']
                   if not p.get('hidden') and p['name'] != 'base']
    compared = 0
    for preset in presets:
        want = ctest_names(preset)
        if want is None:
            continue
        if ctest_stale(preset):
            print('[skip] %s: its tree predates a CMake change (configure it to compare)'
                  % preset)
            continue
        compared += 1
        got = test_names(preset)
        why = difference(got, want)
        ok = not why
        print('[%s] %s: %d tests from the CMake files, %d from ctest%s' % (
            'ok' if ok else 'FAIL', preset, len(got), len(want), '; ' + why if why else ''))
        bad += [] if ok else [preset]
    if not compared:
        print('[skip] no preset configured in this checkout: the names were not compared '
              'with ctest')
    return 1 if bad else 0


def main():
    import argparse
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('-p', '--preset', default='linux-gcc')
    ap.add_argument('--self-test', action='store_true')
    args = ap.parse_args()
    if args.self_test:
        return self_test()
    for n in test_names(args.preset):
        print(n)
    return 0


if __name__ == '__main__':
    sys.exit(main())
