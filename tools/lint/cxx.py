"""A heuristic C++ declaration scanner for the source checks (tools/lint/source_lint.py).

No compiler: comments, literals and preprocessor lines are blanked by the size rule's
scanner (tools/size/size_check.py `blank`), then a brace stack classifies each `{` as a
namespace, a class, an enum, a function body or an initializer, and each statement at
namespace or class scope as a declaration. It reads every file of the tree in about a
second, headers of any preset included, which clang-tidy sees only through a translation
unit.

Known limits: a macro that expands to declarations is not seen; a declaration whose
first token is a macro may be misnamed; a comment over a group of declarations documents
only the first.
"""
import bisect
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                                'size'))
import size_check  # noqa: E402  blank(), functions() and the function-head patterns

_LABEL = re.compile(r'^\s*(public|private|protected)\s*:(?!:)')
_ATTR = re.compile(r'^\s*(?:\[\[.*?\]\]|alignas\s*\((?:[^()]|\([^()]*\))*\))\s*', re.S)
# An attribute macro (`VTR_CORO_AWAIT_ELIDABLE`) between the key and the name is skipped
# like an attribute: all capitals, followed by the name.
_CLASS = re.compile(r'\b(class|struct|union|enum(?:\s+class|\s+struct)?)\s+'
                    r'(?:\[\[.*?\]\]\s*|alignas\s*\((?:[^()]|\([^()]*\))*\)\s*|'
                    r'VTR_[A-Z0-9_]+\s+(?=[A-Za-z_]))*'
                    r'([A-Za-z_]\w*)', re.S)
_ASSIGN = re.compile(r'(?<![=!<>+\-*/%&|^])=(?!=)')
_SKIP_STMT = re.compile(r'^\s*(?:using\s+namespace\b|using\s+[\w:]+::\w+\s*$|static_assert\b|'
                        r'friend\b|typedef\b|namespace\b|extern\s+template\b|template\s+'
                        r'(?:class|struct)\s+[\w:<>, ]+$|template\s+[\w:<>]+\s*\()')


class Decl:
    """One declaration at namespace or class scope.

    kind: 'type' (class, struct, union, enum with a body), 'concept', 'alias' (`using x
    =`), 'function' or 'variable'. `body` says whether a function has a body, and whether
    a type's body holds anything (`struct tag {};` does not). `line` is its first line (the
    `template` line when it has one), `last` the line where its statement or body ends. `scope` is 'namespace' or 'class'; `public` is false inside a `detail` or
    anonymous namespace, under `private:`/`protected:`, or inside a non-public class.
    `text` is the blanked head (no comments, literals emptied). `space` is the namespace,
    `vtr::web::detail`, an anonymous one in it as an empty part: `vtr::web::`."""

    __slots__ = ('kind', 'key', 'name', 'qual', 'line', 'last', 'scope', 'public', 'body',
                 'text', 'space')

    def __init__(self, **kw):
        for k in self.__slots__:
            setattr(self, k, kw.get(k))

    def __repr__(self):
        return 'Decl(%s %s %s:%d)' % (self.kind, self.key, self.qual, self.line)


class Source:
    """A file's text, its blanked code and its comments, with line lookup."""

    def __init__(self, text):
        self.text = text
        spans = []
        self.code, self.literals = size_check.blank(text, spans)
        self.comment_spans = spans
        self.starts = [0] + [m.end() for m in re.finditer('\n', text)]
        self.lines = text.split('\n')
        self.code_lines = self.code.split('\n')
        self._functions = self._decls = None

    def functions(self):
        """size_check.functions() of the text, computed once."""
        if self._functions is None:
            self._functions = size_check.functions(self.text, (self.code, self.literals))
        return self._functions

    def declarations(self):
        """declarations() of this source, computed once."""
        if self._decls is None:
            self._decls = declarations(self)
        return self._decls

    def line_of(self, offset):
        return bisect.bisect_right(self.starts, offset)

    def comments(self):
        """[(first line, last line, text)] of every comment."""
        return [(self.line_of(a), self.line_of(max(a, b - 1)), self.text[a:b])
                for a, b in self.comment_spans]

    def is_comment_line(self, n):
        """Line n (1-based) holds a comment and no code (a preprocessor line is not one)."""
        if n < 1 or n > len(self.lines):
            return False
        orig = self.lines[n - 1].strip()
        return bool(orig) and not self.code_lines[n - 1].strip() and not orig.startswith('#')

    def comment_above(self, n, skip_blank=True):
        """The comment block ending just above line n, as a list of its lines (first
        first), or []. With skip_blank, blank lines between it and n are passed over."""
        k = n - 1
        while skip_blank and k >= 1 and not self.lines[k - 1].strip():
            k -= 1
        block = []
        while self.is_comment_line(k):
            block.append(self.lines[k - 1])
            k -= 1
        return block[::-1]

    def trailing_comment(self, n):
        """Line n has code followed by a comment."""
        if n < 1 or n > len(self.lines):
            return False
        return bool(self.code_lines[n - 1].strip()) and self.code_lines[n - 1].rstrip() != \
            self.lines[n - 1].rstrip()


def strip_template(head):
    """head without leading `template <...>` clauses (balanced angle brackets) and
    `requires` is left in place."""
    while True:
        m = re.match(r'\s*template\s*<', head)
        if not m:
            return head
        depth, i = 1, m.end()
        while i < len(head) and depth:
            depth += {'<': 1, '>': -1}.get(head[i], 0)
            i += 1
        head = head[i:]


def _strip_attrs(head):
    while True:
        m = _ATTR.match(head)
        if not m or not m.group(0).strip():
            return head
        head = head[m.end():]


_INNER_GROUP = re.compile(r'\([^()\[\]]*\)|\[[^()\[\]]*\]')


def _outside_parens(text):
    """text with every () and [] group, brackets included, replaced by spaces."""
    if '(' not in text and '[' not in text:
        return text
    while True:
        out = _INNER_GROUP.sub(lambda m: ' ' * len(m.group(0)), text)
        if out == text:
            return out
        text = out


def _var_name(stmt):
    s = _outside_parens(stmt)
    s = re.split(r'[={]', s, 1)[0]
    s = re.sub(r':\s*\d+\s*$', '', s)  # a bit-field width
    m = re.search(r'([A-Za-z_]\w*)\s*(?:\[\s*\]\s*)*\s*$', s)
    return m.group(1) if m else '?'


def declarations(src):
    """[Decl] of a Source, in order."""
    code = src.code
    pairs = brace_pairs(code)
    out = []
    # Stack entries: [kind, name, access, public]. kind: 'namespace', 'class', 'enum',
    # 'func', 'skip' (a concept's requires-body), 'init' (an initializer), 'block'.
    stack = []
    head_start = 0
    opaque = 0  # entries on the stack whose contents are not declarations

    def scope():
        return stack[-1] if stack else ['namespace', '', 'public', True]

    def labels(head):
        """Strips leading access labels, updating the enclosing class's access."""
        while True:
            m = _LABEL.match(head)
            if not m:
                return head
            if stack and stack[-1][0] == 'class':
                stack[-1][2] = m.group(1)
            head = head[m.end():]

    def first_line(offset, head):
        lead = len(head) - len(head.lstrip())
        return src.line_of(offset + lead)

    def record(kind, name, head, hstart, end_offset, body=False, key=None):
        top = scope()
        public = top[3] and (top[0] != 'class' or top[2] == 'public')
        qual = '::'.join(e[1] for e in stack if e[0] == 'class' and e[1])
        out.append(Decl(kind=kind, name=name, key=key or name, qual=qual,
                        line=first_line(hstart, head), last=src.line_of(end_offset),
                        scope='class' if top[0] == 'class' else 'namespace', public=public,
                        body=body, text=head.strip(),
                        space='::'.join(e[1] or '' for e in stack if e[0] == 'namespace')))

    for m in re.finditer(r'[{};]', code):
        i, c = m.start(), m.group(0)
        if opaque:
            if c == '{':
                stack.append(['block', '', '', False])
                opaque += 1
            elif c == '}' and stack:
                kind = stack.pop()[0]
                opaque -= 1
                if not opaque and kind != 'init':
                    head_start = i + 1
            continue
        raw = code[head_start:i]
        head = labels(raw)
        hstart = head_start + (len(raw) - len(head))
        if c == ';':
            stmt = strip_template(head)
            stmt = _strip_attrs(stmt)
            if stmt.strip() and not _SKIP_STMT.match(stmt):
                _statement(stmt, head, hstart, i, record)
            head_start = i + 1
        elif c == '}':
            if stack:
                stack.pop()
            head_start = i + 1
        else:
            kind, name = _classify(head)
            top = scope()
            if kind == 'namespace':
                public = top[3] and bool(name) and 'detail' not in name and name != 'impl'
                stack.append(['namespace', name, 'public', public])
                head_start = i + 1
            elif kind in ('class', 'enum'):
                end = pairs[i]
                record('type', name, head, hstart, end, body=bool(code[i + 1:end].strip()))
                cls_public = top[3] and (top[0] != 'class' or top[2] == 'public')
                if kind == 'class':
                    key = _CLASS.search(strip_template(head))
                    access = 'private' if key and key.group(1) == 'class' else 'public'
                    stack.append(['class', name, access, cls_public])
                    head_start = i + 1
                else:
                    stack.append(['enum', name, '', False])
                    opaque += 1
                    head_start = i + 1
            elif kind == 'concept':
                record('concept', name, head, hstart, i)
                stack.append(['skip', name, '', False])
                opaque += 1
            elif kind == 'func':
                record('function', name, head, hstart, pairs[i], body=True)
                stack.append(['func', name, '', False])
                opaque += 1
            else:  # an initializer: the statement ends at its `;`
                stack.append(['init', '', '', False])
                opaque += 1
    return out


def brace_pairs(code):
    """{offset of each `{`: offset of its `}`} (the end of the text when unbalanced)."""
    pairs, open_ = {}, []
    for m in re.finditer(r'[{}]', code):
        if m.group(0) == '{':
            open_.append(m.start())
        elif open_:
            pairs[open_.pop()] = m.start()
    for i in open_:
        pairs[i] = len(code) - 1
    return pairs


def _classify(head):
    """(kind, name) of the `{` that ends head: 'namespace', 'class', 'enum', 'concept',
    'func' or 'init'."""
    h = _strip_attrs(strip_template(head))
    if re.match(r'\s*(?:inline\s+)?namespace\b', h) or re.match(r'\s*extern\s*"', h):
        m = re.search(r'namespace\s+([\w:]+)', h)
        return 'namespace', m.group(1) if m else ''
    if re.search(r'\bconcept\b', h):
        m = re.search(r'\bconcept\s+(\w+)', h)
        return 'concept', m.group(1) if m else '?'
    if size_check.opens_requires_body(h):
        return 'init', ''  # the statement goes on after it
    h = size_check.without_requires(h)
    paren = h.find('(')
    before = h if paren < 0 else h[:paren]
    if _ASSIGN.search(_outside_parens(h)) and 'operator' not in before:
        return 'init', ''
    close = h.rfind(')')
    after = h[close + 1:] if close >= 0 else None
    cls = _CLASS.search(before)
    if after is not None and size_check._FUNC_TAIL.match(after) and not cls:
        return 'func', size_check._function_name(h, 0, {})
    if after is not None and size_check._INIT_TAIL.match(after) and not cls:
        return 'init', ''
    if cls:
        return ('enum' if cls.group(1).startswith('enum') else 'class'), cls.group(2)
    return 'init', ''


def _statement(stmt, head, hstart, end, record):
    s = stmt.strip()
    m = re.match(r'using\s+(\w+)\s*(?:\[\[.*?\]\]\s*)?=', s)
    if m:
        record('alias', m.group(1), head, hstart, end)
        return
    m = re.search(r'\bconcept\s+(\w+)', s)
    if m:
        record('concept', m.group(1), head, hstart, end)
        return
    if re.match(r'(?:class|struct|union|enum)\b[^(=]*$', s):
        return  # a forward declaration
    paren = s.find('(')
    before = s[:paren]
    # `std::function<void(int)> f;` opens a parenthesis inside a template argument list.
    is_function = paren >= 0 and (re.search(r'\boperator\b', before) or (
        not _ASSIGN.search(_outside_parens(before)) and before.count('<') <= before.count('>')
        and before.rstrip()[-1:] not in ('', ',', '(', '<', ':')))
    if is_function:
        record('function', size_check._function_name(s, 0, {}), head, hstart, end)
        return
    record('variable', _var_name(s), head, hstart, end)


def params(head):
    """[(type, name)] of the parameter list of a function head (blanked text): the first
    top-level parenthesis after the function's name. A parameter with no name gives ''."""
    h = strip_template(head)
    m = size_check._NAME.search(h)
    while m and re.sub(r'\s+', '', m.group(1)) in ('alignas', 'decltype', 'noexcept',
                                                     'requires', 'sizeof'):
        m = size_check._NAME.search(h, m.end())
    if not m:
        return []
    i, depth, start = m.end(), 1, m.end()
    parts, angle = [], 0
    while i < len(h) and depth:
        ch = h[i]
        if ch in '([{':
            depth += 1
        elif ch in ')]}':
            depth -= 1
        elif ch == '<':
            angle += 1
        elif ch == '>' and angle:
            angle -= 1
        elif ch == ',' and depth == 1 and not angle:
            parts.append(h[start:i])
            start = i + 1
        i += 1
    parts.append(h[start:i - 1])
    out = []
    for p in parts:
        p = re.split(r'(?<![=!<>])=(?!=)', p, 1)[0].strip()
        if not p or p in ('void', '...'):
            continue
        pm = re.match(r'(.*?)([A-Za-z_]\w*)\s*(?:\[[^\]]*\])?$', p, re.S)
        if pm and pm.group(1).strip() and not pm.group(1).rstrip().endswith('::'):
            out.append((pm.group(1).strip(), pm.group(2)))
        else:
            out.append((p, ''))
    return out
