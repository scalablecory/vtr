#!/usr/bin/env python3
"""Moves a public header's function bodies to `detail/<file>_impl.hpp`, the split of
.claude/rules/headers.md ("What goes where").

  tools/lint/split_header.py HEADER [--dry-run] [--keep-short N] [--members]

What moves, and how:

  a member of a class template, or a member template, defined in its class
      the body goes out of line (`template <...> R C<T>::f(...) {...}`), without
      `inline`; its declaration and comment stay in the class. Default arguments,
      `static`, `virtual`, `explicit`, `override`, `final` and attributes stay on the
      declaration only. A return type naming a member type of the class becomes a
      trailing one (`auto C<T>::f() -> iterator`).
  a function defined at namespace scope
      the definition moves as written (its `inline`, `constexpr`, `static` kept), without
      its default arguments; the declaration and its comment stay.
  an out-of-line member definition (`R C<T>::f(...) {...}`)
      moves whole, with the comment above it.

What stays: a body of at most N lines (`--keep-short`, default 1: a one-line accessor), a
member of a class that is not a template (it keeps its body in its class, unless
`--members` moves it, marked `inline`), a hidden friend. What is refused, with the line and
the reason: a function inside `extern "C"` or an `#if` (the definition would leave the
condition), a preprocessor line in its head, a member of a specialization or an unnamed
class, a member with a leading requires-clause, a deduced return type or an `auto`
parameter, and a `constexpr`, `consteval` or deduced function that what stays in the header
uses (it would be used before its definition).

The header includes the detail file at its end (before an include guard's `#endif`); the
detail file includes the header first, so either order of inclusion works. Then it runs
tools/lint/move_entries.py from the header to the detail file, for the ratchet, size and
mutation entries that name the moved code (with --dry-run: what it would move). Formatting
is left to `tools/check.py lint --fix --format-only HEADER DETAIL`; the footprint check
(`footprint.py diff --symbols`) and `source_lint.py --prune` follow, as headers.md says.
Exit 0 when something moved (or would), 1 when nothing could, 2 on a bad argument.
"""
import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import cxx  # noqa: E402  puts tools/size on the path
import move_entries  # noqa: E402
import size_check  # noqa: E402
import source_lint  # noqa: E402

_DROP_MEMBER = re.compile(r'\b(?:static|virtual|inline|friend)\b\s*|\bexplicit\b\s*'
                          r'(?:\((?:[^()]|\([^()]*\))*\)\s*)?|\[\[.*?\]\]\s*', re.S)
_DEDUCED = re.compile(r'\b(?:auto|decltype\s*\(\s*auto\s*\))\b')
_KEYWORDS = ('alignas', 'decltype', 'noexcept', 'requires', 'sizeof')
_IF = re.compile(r'\s*#\s*if')
_ENDIF = re.compile(r'\s*#\s*endif\b')


class Scope:
    """A namespace, `extern "C"` block or class enclosing a function."""

    def __init__(self, kind, name, head):
        self.kind, self.name, self.head = kind, name, head
        self.tparams = self.requires = None  # a class template's parameter list
        self.templated = self.specialized = False


class Unit:
    """One function body found at namespace or class scope."""

    def __init__(self, scopes, start, open_, close):
        self.scopes, self.start, self.open, self.close = scopes, start, open_, close
        self.kind = self.name = self.refusal = None
        self.decl = self.definition = None
        self.line, self.used_early = 0, False
        self.span = None  # (start, end) of the header text this unit replaces


def balanced(code, i, pairs='<>'):
    """The offset just past the bracket that closes the one at code[i]."""
    depth, k = 0, i
    while k < len(code):
        depth += {pairs[0]: 1, pairs[1]: -1}.get(code[k], 0)
        k += 1
        if not depth:
            return k
    return k


def split_top(text):
    """[(start, end)] of the comma-separated parts of text at bracket depth 0."""
    parts, depth, start = [], 0, 0
    for k, ch in enumerate(text):
        if ch in '([{<':
            depth += 1
        elif ch in ')]}>' and depth:
            depth -= 1
        elif ch == ',' and not depth:
            parts.append((start, k))
            start = k + 1
    parts.append((start, len(text)))
    return [p for p in parts if text[p[0]:p[1]].strip()]


def default_spans(code, start, end):
    """[(a, b)] of each parameter's default (` = x`) in code[start:end], a parameter list
    without its brackets: what a definition repeated outside its declaration leaves out."""
    out = []
    for a, b in split_top(code[start:end]):
        part = code[start + a:start + b]
        m = re.search(r'(?<![=!<>+\-*/%&|^])\s*=(?!=)', part)
        if m:
            out.append((start + a + m.start(), start + a + len(part.rstrip())))
    return out


def cut(text, base, spans):
    """text (which starts at offset base) without the spans that lie inside it."""
    for a, b in sorted(spans, reverse=True):
        if base <= a and b <= base + len(text):
            text = text[:a - base] + text[b - base:]
    return text


def template_heads(code, at, end):
    """[(start, end)] of the `template <...>` clauses that open code[at:end], in order."""
    heads = []
    while True:
        m = re.compile(r'\s*template\s*<').match(code, at, end)
        if not m:
            return heads
        close = balanced(code, m.end() - 1)
        heads.append((at + len(code[at:m.end()]) - len(code[at:m.end()].lstrip()), close))
        at = close


def template_params(code, head):
    """(parameter list without defaults, argument list) of a `template <...>` clause, or
    None when a parameter has no name."""
    a, b = head
    inner_start = code.index('<', a) + 1
    params, args = [], []
    for pa, pb in split_top(code[inner_start:b - 1]):
        param = code[inner_start + pa:inner_start + pb]
        param = re.split(r'(?<![=!<>])=(?!=)', param, 1)[0].strip()
        m = re.search(r'([A-Za-z_]\w*)\s*$', param)
        if not m or m.group(1) in ('class', 'typename') or param.endswith('>'):
            return None
        params.append(' '.join(param.split()))
        args.append(m.group(1) + ('...' if '...' in param else ''))
    return 'template <%s>' % ', '.join(params), ', '.join(args)


def scan(src):
    """[Unit] of every function body at namespace or class scope of a cxx.Source."""
    code, pairs = src.code, cxx.brace_pairs(src.code)
    stack, units, head_start, opaque = [], [], 0, 0
    for m in re.finditer(r'[{};]', code):
        i, c = m.start(), m.group(0)
        if opaque:
            if c == '{':
                stack.append(None)
                opaque += 1
            elif c == '}' and stack:
                was_init = stack.pop() == 'init'
                opaque -= 1
                if not opaque and not was_init:
                    head_start = i + 1
            continue
        if c != '{':
            if c == '}' and stack:
                stack.pop()
            head_start = i + 1
            continue
        raw = code[head_start:i]
        head = raw
        while cxx._LABEL.match(head):
            head = head[cxx._LABEL.match(head).end():]
        hstart = head_start + len(raw) - len(head)
        kind, name = cxx._classify(head)
        bare = cxx.strip_template(head)
        key = cxx._CLASS.search(bare)
        if re.match(r'\s*requires\b', bare) and key and key.group(1) != 'enum':
            kind, name = 'class', key.group(2)  # `template <...> requires C<T> class x {`
        if kind == 'namespace':
            extern = re.match(r'\s*extern\b', head)
            stack.append(Scope('extern' if extern else 'namespace', name,
                               ' '.join(head.split())))
            head_start = i + 1
        elif kind == 'class':
            scope = Scope('class', name, head)
            scope.body = (i, pairs[i])
            heads = template_heads(code, hstart, i)
            scope.specialized = bool(key and re.match(r'\s*<', bare[key.end():]))
            if heads:
                scope.templated = True
                scope.tparams = template_params(code, heads[-1])
                req = re.match(r'\s*(requires\b.*?)\s*\b(?:class|struct|union)\b',
                               code[heads[-1][1]:i], re.S)
                scope.requires = ' '.join(req.group(1).split()) if req else None
                scope.specialized |= scope.tparams is not None and not scope.tparams[1]
            stack.append(scope)
            head_start = i + 1
        elif kind == 'func':
            units.append(Unit([s for s in stack if isinstance(s, Scope)], hstart, i, pairs[i]))
            stack.append('func')
            opaque += 1
        else:
            stack.append('init' if kind == 'init' else 'skip')
            opaque += 1
    return units


def pp_depth(src, line):
    """The `#if` nesting at the start of line (1-based), an include guard not counted."""
    depth, guard = 0, False
    for n, text in enumerate(src.lines[:line - 1], 1):
        if _IF.match(text):
            if not guard and depth == 0 and re.match(r'\s*#\s*ifndef\s+\w+_H', text):
                guard = True
            depth += 1
        elif _ENDIF.match(text):
            depth -= 1
    return depth - (1 if guard else 0)


_MEMBER_TYPE = re.compile(r'\busing\s+(\w+)\s*=|\btypedef\b[^;]*?\b(\w+)\s*;|'
                          r'\b(?:class|struct|union|enum(?:\s+class|\s+struct)?)\s+(\w+)')


def member_types(code, classes):
    """The names of the types and aliases declared in the classes enclosing a member, at any
    depth (a name too many only makes a return type trail)."""
    return {name for s in classes for m in _MEMBER_TYPE.finditer(code, s.body[0], s.body[1])
            for name in m.groups() if name}


def name_of(code, start, end):
    """(name match, paren open, paren close) of the function head code[start:end]."""
    m = size_check._NAME.search(code, start, end)
    while m and re.sub(r'\s+', '', m.group(1)) in _KEYWORDS:
        m = size_check._NAME.search(code, m.end(), end)
    if not m:
        return None
    return m, m.end() - 1, balanced(code, m.end() - 1, '()')


def init_colon(code, start, end):
    """The offset of a constructor's initializer-list colon in code[start:end], or end."""
    depth = 0
    for k in range(start, end):
        ch = code[k]
        if ch in '([{<':
            depth += 1
        elif ch in ')]}>' and depth:
            depth -= 1
        elif ch == ':' and not depth and code[k - 1] != ':' and code[k + 1:k + 2] != ':':
            return k
    return end


def end_of_unit(text, close):
    """The offset after a body's `}`, its stray `;` and the rest of its line."""
    k = close + 1
    m = re.compile(r'[ \t]*;?[ \t]*(?:\n|$)').match(text, k)
    return m.end() if m else k


def dedent(text, width):
    lines = text.split('\n')
    return '\n'.join(line[width:] if line[:width].strip() == '' else line.lstrip()
                     for line in lines)


def plan_unit(src, unit, keep_short, members):
    """Sets unit.kind ('member', 'free', 'qualified', 'kept') and its texts, or its
    refusal."""
    code, text = src.code, src.text
    decl_start = unit.start + len(code[unit.start:unit.open]) - \
        len(code[unit.start:unit.open].lstrip())
    first, last = src.line_of(decl_start), src.line_of(unit.close)
    heads = template_heads(code, decl_start, unit.open)
    # The name is after the template heads, where `= void (*)(T)` cannot look like one.
    found = name_of(code, heads[-1][1] if heads else decl_start, unit.open)
    unit.name = re.sub(r'\s+', ' ', found[0].group(1)) if found else '?'
    unit.line = first
    classes = [s for s in unit.scopes if s.kind == 'class']
    head_text = code[heads[-1][1] if heads else decl_start:unit.open]
    if last - src.line_of(unit.open) + 1 <= keep_short:
        unit.kind = 'kept'
        return
    if classes and re.search(r'\bfriend\b', head_text):
        unit.kind = 'kept'
        return
    plain = bool(classes) and not heads and not any(s.templated for s in classes)
    if plain and not members:
        unit.kind = 'kept'
        return

    def refuse(reason):
        unit.refusal = reason

    if any(s.kind == 'extern' for s in unit.scopes):
        return refuse('inside an extern "C" block')
    if pp_depth(src, first) > 0:
        return refuse('inside an #if: the definition would leave the condition')
    if any(src.lines[n - 1].lstrip().startswith('#')
           for n in range(first, src.line_of(unit.open) + 1)):
        return refuse('a preprocessor line in its head')
    if found is None:
        return refuse('no function name found in its head')
    name_m, popen, pclose = found
    # `C<T>::f(` matches as `f(`: the `::` before the name qualifies it too.
    qualified = '::' in name_m.group(1) or code[:name_m.start(1)].rstrip().endswith('::')
    end = end_of_unit(text, unit.close)
    body = text[unit.open:unit.close + 1]
    if not classes and qualified:
        above = src.comment_above(first, skip_blank=False)
        start = src.starts[first - 1 - len(above)]
        unit.kind, unit.span = 'qualified', (start, end)
        unit.definition = text[start:unit.close + 1]
        return
    if re.match(r'\s*<', code[name_m.end(1):popen]):
        return refuse('an explicit specialization')
    defaults = default_spans(code, popen + 1, pclose - 1)
    for head in heads:
        defaults += default_spans(code, code.index('<', head[0]) + 1, head[1] - 1)
    deduced = _DEDUCED.search(code[decl_start:name_m.start()]) and '->' not in \
        code[pclose:unit.open]
    if not classes:
        unit.kind, unit.span = 'free', (decl_start, end)
        unit.decl = text[decl_start:unit.open].rstrip() + ';\n'
        unit.definition = cut(text[decl_start:unit.close + 1], decl_start, defaults)
        unit.used_early = bool(deduced or re.search(r'\bconst(?:expr|eval)\b',
                                                    code[decl_start:name_m.start()]))
        return
    if any(s.specialized or not s.name for s in classes):
        return refuse('a member of a specialization or an unnamed class')
    if any(s.templated and s.tparams is None for s in classes):
        return refuse('a class template parameter without a name')
    if re.match(r'\s*requires\b', head_text):
        return refuse('a leading requires-clause')
    if deduced:
        return refuse('a deduced return type')
    if re.search(r'\bauto\b', code[popen:pclose]):
        return refuse('an `auto` parameter')
    prefix = ''.join('%s%s\n' % (s.tparams[0], ' ' + s.requires if s.requires else '')
                     for s in classes if s.tparams)
    if plain:
        prefix = 'inline '  # or each file that includes the header defines it
    for head in heads:
        prefix += cut(text[head[0]:head[1]], head[0], defaults) + '\n'
    qual = '::'.join(s.name + ('<%s>' % s.tparams[1] if s.tparams else '') for s in classes)
    spec_start = heads[-1][1] if heads else decl_start
    ret = ' '.join(_DROP_MEMBER.sub('', code[spec_start:name_m.start()]).split())
    colon = init_colon(code, pclose, unit.open)
    tail = re.sub(r'\s*\b(?:override|final)\b', '', text[pclose:colon]).rstrip()
    inits = text[colon:unit.open].rstrip()
    params = cut(text[popen:pclose], popen, defaults)
    # A member type, or the class's own name without its arguments, is not in scope before
    # the qualified name: such a return type trails it.
    own = set(re.findall(r'[A-Za-z_]\w*', ret)) & (member_types(code, classes) |
                                                    {s.name for s in classes if s.tparams})
    word = name_m.group(1).strip()
    if own:
        if 'requires' in tail:
            return refuse('a trailing return type and a requires-clause')
        # `constexpr` and `consteval` lead the declaration; only the type trails.
        lead = re.match(r'(?:(?:constexpr|consteval)\s+)*', ret).group(0)
        head = '%sauto %s::%s%s%s -> %s' % (lead, qual, word, params, tail, ret[len(lead):])
    else:
        head = '%s%s::%s%s%s' % (ret + ' ' if ret else '', qual, word, params, tail)
    indent = len(src.lines[first - 1]) - len(src.lines[first - 1].lstrip())
    raw_string = re.search(r'R"[^(\s"]{0,16}\(', code[unit.open:unit.close])
    body = body if raw_string else dedent(body, indent)  # a raw string keeps its lines
    unit.kind, unit.span = 'member', (decl_start, end)
    unit.decl = text[decl_start:colon].rstrip() + ';\n'
    unit.definition = prefix + head + (' ' + inits.strip() if inits else '') + ' ' + body


def plan(text, keep_short=1, members=False):
    """(units, header text after the split, detail file's namespaced bodies)."""
    src = cxx.Source(text)
    units = scan(src)
    for unit in units:
        plan_unit(src, unit, keep_short, members)
    moving = [u for u in units if u.span and not u.refusal]
    while True:  # a constexpr or deduced function the header still uses stays
        rest = cut(src.code, 0, [u.span for u in moving])
        late = [u for u in moving if u.kind == 'free' and u.used_early and
                len(re.findall(r'\b%s\b' % re.escape(u.name), rest)) > 0]
        if not late:
            break
        for u in late:
            u.refusal = 'used in the header before its definition (constexpr or deduced)'
        moving = [u for u in moving if not u.refusal]
    out = text
    for u in sorted(moving, key=lambda u: u.span[0], reverse=True):
        out = out[:u.span[0]] + (u.decl or '') + out[u.span[1]:]
    out = re.sub(r'\n{3,}', '\n\n', out)
    return units, moving, out


def namespaces(unit):
    return tuple(s.head for s in unit.scopes if s.kind == 'namespace')


def detail_text(header_include, moving, header_name):
    lines = ['// The bodies of %s\'s functions. Their declarations and contracts are in'
             % header_name,
             '// `../%s`, which includes this file at its end; included first, it includes'
             % header_name,
             '// %s, which then finishes this file\'s definitions.' % header_name,
             '#pragma once', '', '#include <%s> // IWYU pragma: keep' % header_include, '']
    current = ()
    for u in sorted(moving, key=lambda u: u.span[0]):
        want = namespaces(u)
        if want != current:
            for head in reversed(current):
                lines += ['} // %s' % head, '']
            for head in want:
                lines += ['%s {' % head, '']
            current = want
        lines += [u.definition.rstrip('\n'), '']
    for head in reversed(current):
        lines += ['} // %s' % head, '']
    return '\n'.join(lines).rstrip('\n') + '\n'


def add_include(text, include):
    line = '#include <%s> // IWYU pragma: export\n' % include
    guard = list(re.finditer(r'(?m)^\s*#\s*endif\b.*\n?', text))
    if guard and not text[guard[-1].end():].strip() and re.search(r'(?m)^\s*#\s*ifndef\s+\w+',
                                                                  text[:200]):
        at = guard[-1].start()
        return text[:at].rstrip('\n') + '\n\n' + line + '\n' + text[at:]
    return text.rstrip('\n') + '\n\n' + line


def paths(header):
    """(detail path, the header's include name, the detail's include name)."""
    if '/include/' not in header or '/detail/' in header or not header.endswith('.hpp'):
        return None
    base, rel = header.split('/include/', 1)
    d, name = os.path.split(rel)
    detail_rel = '%s/detail/%s_impl.hpp' % (d, name[:-4])
    return '%s/include/%s' % (base, detail_rel), rel, detail_rel


def main(argv=None, root=ROOT, specs=None):
    """`root` and `specs` (passed to move_entries) are for the tests."""
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('header', help='the public header, relative to the root')
    ap.add_argument('--dry-run', action='store_true', help='print the plan, write nothing')
    ap.add_argument('--keep-short', type=int, default=1, metavar='N',
                    help='leave bodies of at most N lines in place (default 1)')
    ap.add_argument('--members', action='store_true',
                    help='move the members of classes that are no templates too')
    args = ap.parse_args(argv)
    names = paths(args.header)
    if not names:
        print('split_header: %s is not a public header (include/, outside detail/, .hpp)'
              % args.header)
        return 2
    detail, include, detail_include = names
    if os.path.exists(os.path.join(root, detail)):
        print('split_header: %s exists; split by hand or remove it first' % detail)
        return 2
    with open(os.path.join(root, args.header), encoding='utf-8') as f:
        text = f.read()
    units, moving, header = plan(text, args.keep_short, args.members)
    for u in units:
        if u.refusal:
            print('refused %s:%d `%s`: %s' % (args.header, u.line, u.name, u.refusal))
        elif u.span:
            print('move %s:%d `%s` (%s)' % (args.header, u.line, u.name, u.kind))
    kept = sum(1 for u in units if u.kind == 'kept')
    if not moving:
        print('split_header: nothing to move (%d kept in place)' % kept)
        return 1
    header = add_include(header, detail_include)
    detail_body = detail_text(include, moving, os.path.basename(args.header))
    before, after = (source_lint.header_bodies(cxx.Source(t)) for t in (text, header))
    print('%s: %d bodies to %s, %d kept in place; %d to %d non-blank lines (%d to %d in '
          'bodies)' % (args.header, len(moving), detail, kept, before[0], after[0], before[1],
                       after[1]))
    texts = {args.header: header, detail: detail_body}
    if not args.dry_run:
        os.makedirs(os.path.dirname(os.path.join(root, detail)), exist_ok=True)
        for path, body in texts.items():
            with open(os.path.join(root, path), 'w', encoding='utf-8') as f:
                f.write(body)
        texts = None
    rc = move_entries.main(['--from', args.header, '--to', detail] +
                           (['--dry-run'] if args.dry_run else []), root=root, specs=specs,
                           texts=texts)
    print('next: tools/check.py lint --fix --format-only %s %s; the footprint diff and '
          'source_lint.py --prune of .claude/rules/headers.md' % (args.header, detail))
    return rc


if __name__ == '__main__':
    sys.exit(main())
