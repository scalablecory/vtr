#!/usr/bin/env python3
"""The size rule of plan/rules.md: a source file over 1,000 lines, a test file over 1,500,
or a function over 150 fails, unless exceptions.json lists it; a listed one may not grow.

  tools/size/size_check.py [FILE ...]     outliers among FILEs (default: every tracked
                                           .cpp/.hpp under the source directories; then
                                           also the entries that are stale)
  tools/size/size_check.py --prune        drop the entries no longer over the limit and
                                           lower the others to their size now (never adds)
  tools/size/size_check.py --prune --paths P...
                                           the same for the entries of files under the
                                           paths P (files or directories) only
  tools/size/size_check.py --record       fill an empty exceptions.json with today's
                                           outliers (refused once it has entries)
  tools/size/size_check.py --self-test    unit checks of the function scanner

`tools/check.py lint` runs it on the files it lints, through tools/lint/source_lint.py
(check `size`); a failure fails lint and the gate. exceptions.json is a ratchet: the
outliers of the day it became one (2026-12-13) with their size then. It only shrinks: an
entry whose file or function is gone or back under the limit fails until it is removed
(`--prune`), and a new outlier is split, never added.

Functions are measured by a brace-matching scan, not clang-tidy's readability-function-size:
it needs no compile database (so it covers headers and files of other presets, which tidy
sees only through a translation unit, once per includer) and takes well under a second for
the whole tree. Comments, strings and preprocessor lines are blanked first; a `{` at
namespace or class scope opens a function body when the text before it ends in `)` and
qualifiers (const, noexcept, override, a trailing return type, a constructor's initializer
list); a `class` or `typename` in a `template <...>` parameter list does not make the head
a class's. A function's length is its body's, from the `{` line to the `}` line; lambdas and
local classes count toward the function that holds them. A TEST_CASE body is a function.
"""
import json
import os
import re
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
EXCEPTIONS = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'exceptions.json')
SOURCE_DIRS = ('libraries/', 'hal/', 'platforms/', 'tools/', 'examples/', 'tests/', 'benchmarks/')
SOURCE_LIMIT, TEST_LIMIT, FUNCTION_LIMIT = 1000, 1500, 150
REMEDY = ('split the file along its seams (a header\'s bodies to detail/ or src/, a test file '
          'by topic) or the function into named steps; never raise an entry of '
          'tools/size/exceptions.json. Example: libraries/net/tcp/src/ (tcp_input.cpp, '
          'tcp_output.cpp, tcp_timers.cpp split from one file)')


def is_test(path):
    return '/tests/' in path or path.startswith('tests/') or path.endswith('_test.cpp')


def blank(text, comments=None):
    """text with comments, string and character literals and preprocessor lines replaced by
    spaces (newlines kept, so offsets and line numbers do not move). A string literal keeps
    its quotes and its first 120 characters are kept in `literals` by offset, for names.
    When `comments` is a list, each comment's (start, end) offsets are appended to it."""
    out, literals = [], {}
    pos, n = 0, len(text)
    while True:
        m = _SPECIAL.search(text, pos)
        if not m:
            out.append(text[pos:])
            break
        i = m.start()
        out.append(text[pos:i])
        tok = m.group(0)
        if tok.endswith('#'):  # a preprocessor line, with its continuations
            end = _PP_END.search(text, i).end()
        elif tok in ('//', '/*'):
            if tok == '//':
                end = text.find('\n', i)
                end = n if end < 0 else end
            else:
                end = text.find('*/', i + 2)
                end = n if end < 0 else end + 2
            if comments is not None:
                comments.append((i, end))
        elif m.group('delim') is not None:
            end = text.find(')%s"' % m.group('delim'), m.end())
            end = n if end < 0 else end + len(m.group('delim')) + 2
            out.append(text[i:m.end()] + _spaces(text[m.end():end - 1]) + '"')
            pos = end
            continue
        else:
            q = _QUOTED[tok].match(text, i)
            end = q.end() if q else i + 1
            if tok == "'" and i > 0 and text[i - 1].isalnum() and text[i + 1:i + 2].isalnum():
                end = i + 1  # a digit separator (1'000), not a character literal
                out.append(tok)
                pos = end
                continue
            if tok == '"':
                literals[i] = text[i:min(end, i + 122)]
            out.append(tok + _spaces(text[i + 1:end - 1]) + (tok if end - i > 1 else ''))
            pos = end
            continue
        out.append(_spaces(text[i:end]))
        pos = end
    return ''.join(out), literals


_SPECIAL = re.compile(r'(?m:^[ \t]*#)|//|/\*|(?<![\w])(?:u8|[uUL])?R"(?P<delim>[^(\s"]{0,16})\(|'
                      r'"|\'')
_PP_END = re.compile(r'(?:[^\n\\]|\\.|\\\n)*', re.S)
_QUOTED = {'"': re.compile(r'"(?:[^"\\\n]|\\.)*"?'), "'": re.compile(r"'(?:[^'\\\n]|\\.)*'?")}


def _spaces(s):
    return re.sub(r'[^\n]', ' ', s)


# What may follow a function's parameter list before its body: qualifiers, a trailing return
# type, attributes, and a constructor's initializer list (with brace initializers).
_TAIL = r'(?:\s|\bconst\b|\bvolatile\b|\bnoexcept\b|\boverride\b|\bfinal\b|\bmutable\b|' \
        r'\bconstexpr\b|&&?|->[^;{}()]*|\[\[[^\]]*\]\]|[:,]\s*[\w:.<>]+\s*\{[^{}]*\})*'
_FUNC_TAIL = re.compile(_TAIL + r'$')
_INIT_TAIL = re.compile(_TAIL + r'[:,]\s*[\w:.<>]+\s*$')
_NAME = re.compile(r'(~?[A-Za-z_][\w]*(?:\s*::\s*~?[A-Za-z_]\w*)*|operator\s*[^\s(]+(?:\(\))?)\s*'
                   r'(?:<[^()]*>)?\s*\(')


def _function_name(head, head_start, literals):
    """The function's name from the text before its body: the qualified identifier before
    the first parameter list (TEST_CASE("...") keeps its literal)."""
    for m in _NAME.finditer(head):
        name = re.sub(r'\s+', '', m.group(1))
        if name in ('if', 'for', 'while', 'switch', 'return', 'alignas', 'decltype',
                    'requires', 'noexcept', 'sizeof', 'static_assert'):
            continue
        if name in ('TEST_CASE', 'SECTION'):
            lit = literals.get(head_start + m.end() + len(head[m.end():]) -
                               len(head[m.end():].lstrip()))
            return '%s(%s)' % (name, lit if lit else '')
        return name
    return '?'


_TEMPLATE = re.compile(r'\btemplate\s*<')


def _strip_template_heads(head):
    """head with each `template <...>` parameter list removed (nested `<>` matched), so a
    `class` or `typename` in one is not read as a class key."""
    out, pos = [], 0
    for m in _TEMPLATE.finditer(head):
        if m.start() < pos:
            continue  # inside a list already removed (a template template parameter)
        depth, j = 1, m.end()
        while j < len(head) and depth:
            depth += {'<': 1, '>': -1}.get(head[j], 0)
            j += 1
        out.append(head[pos:m.start()])
        pos = j
    out.append(head[pos:])
    return ''.join(out)


_REQUIRES = re.compile(r'\brequires\b')


def _paren_end(text, i):
    """The offset past the `(` group that begins at text[i], or None when it does not end."""
    depth = 0
    for j in range(i, len(text)):
        depth += {'(': 1, ')': -1}.get(text[j], 0)
        if not depth:
            return j + 1
    return None


def opens_requires_body(head):
    """Whether the `{` after `head` opens the body of a requires-expression: `requires {`,
    or `requires (T t) {` where an expression stands. `void f() requires (N > 1) {` is a
    clause, and its `{` the function's."""
    if 'requires' not in head:
        return False
    last = None
    for last in _REQUIRES.finditer(head):
        pass
    if last is None:
        return False
    rest = head[last.end():]
    if not rest.strip():
        return True
    lead = len(rest) - len(rest.lstrip())
    if rest[lead] != '(' or _paren_end(rest.rstrip(), lead) != len(rest.rstrip()):
        return False
    before = head[:last.start()].rstrip()
    if before.endswith('&&'):  # of `void f() &&`, or of the expression begun before
        return bool(re.search(r'\brequires\b|(?<![=!<>])=(?!=)', before))
    return bool(re.search(r'(?:[=(!,]|\|\||\brequires)$', before))


def without_requires(head):
    """`head` with the bodies of its requires-expressions, and the requires-clause after a
    function's parameters, as spaces: what is left is what the patterns above know."""
    if 'requires' not in head:
        return head
    pos = 0
    while (m := _REQUIRES.search(head, pos)) is not None:
        pos = brace = m.end()
        while brace < len(head) and head[brace].isspace():
            brace += 1
        if brace < len(head) and head[brace] == '(':
            brace = _paren_end(head, brace) or len(head)
            while brace < len(head) and head[brace].isspace():
                brace += 1
        if brace < len(head) and head[brace] == '{':
            end, depth = brace, 0
            while end < len(head):
                depth += {'{': 1, '}': -1}.get(head[end], 0)
                end += 1
                if not depth:
                    break
            head = head[:pos] + _spaces(head[pos:end]) + head[end:]
    for m in _REQUIRES.finditer(head):
        close = head.rfind(')', 0, m.start())
        if close < 0 or not _FUNC_TAIL.match(head[close + 1:m.start()]):
            continue
        depth, end = 0, m.end()  # to the constructor's `:`, or to the end
        while end < len(head) and (depth or head[end] != ':' or
                                   ':' in (head[end - 1], head[end + 1:end + 2])):
            depth += {'(': 1, ')': -1}.get(head[end], 0)
            end += 1
        return head[:m.start()] + _spaces(head[m.start():end]) + head[end:]
    return head


def functions(text, blanked=None):
    """[(name, first line, last line)] of the function bodies at namespace or class scope.
    `blanked` is blank(text) when the caller has it already."""
    code, literals = blanked if blanked is not None else blank(text)
    out = []
    stack = []  # (kind, start offset, head text, head offset)
    head_start = 0
    depth_in_func = 0  # braces open inside a function body
    for m in re.finditer(r'[{};]', code):
        i, c = m.start(), m.group(0)
        if c == ';':
            if not stack or stack[-1][0] != 'init':  # one in a requires-expression ends no head
                head_start = i + 1
        elif c == '{':
            head = code[head_start:i]
            if depth_in_func:
                kind = 'block'
            elif stack and stack[-1][0] == 'init' or opens_requires_body(head):
                kind = 'init'
            else:
                head = without_requires(head)
                close = head.rfind(')')
                after = head[close + 1:] if close >= 0 else None
                # `struct alignas(8) s {` has a `)` too: a class key before the first `(`
                # makes it a class (an operator or TEST_CASE head may name one later).
                # A template's parameter list (`template <class V>`) names no class scope.
                bare = _strip_template_heads(head)
                class_key = re.search(r'\b(class|struct|union|enum|namespace)\b',
                                      bare[:bare.find('(')])
                if after is not None and _FUNC_TAIL.match(after) and not class_key:
                    kind = 'func'
                elif after is not None and _INIT_TAIL.match(after):
                    kind = 'init'
                else:
                    kind = 'scope'
            stack.append((kind, i, head, head_start))
            if kind in ('func', 'block'):
                depth_in_func += 1
            if kind != 'init':  # an initializer stays part of the constructor's head
                head_start = i + 1
        elif stack:
            kind, start, head, hstart = stack.pop()
            if kind in ('func', 'block'):
                depth_in_func -= 1
            if kind == 'func':
                first = code.count('\n', 0, start) + 1
                last = first + code.count('\n', start, i)
                out.append((_function_name(head, hstart, literals), first, last))
            if kind != 'init':
                head_start = i + 1
    return out


def load_exceptions(path=EXCEPTIONS):
    try:
        with open(path) as f:
            data = json.load(f)
    except FileNotFoundError:
        return {}, {}
    return data.get('files', {}), data.get('functions', {})


def measure(path, text, funcs=None):
    """[(kind, key, lines, limit, first line)] of the file and its functions that are over
    the limits. `funcs` is functions(text) when the caller has it already."""
    found = []
    lines = text.count('\n') + (0 if text.endswith('\n') or not text else 1)
    limit = TEST_LIMIT if is_test(path) else SOURCE_LIMIT
    if lines > limit:
        found.append(('file', path, lines, limit, 1))
    longest = {}
    for name, first, last in functions(text) if funcs is None else funcs:
        size = last - first + 1
        if size > FUNCTION_LIMIT:
            key = '%s:%s' % (path, name)
            if size > longest.get(key, (0, 0))[0]:
                longest[key] = (size, first)
    for key, (size, first) in sorted(longest.items()):
        found.append(('function', key, size, FUNCTION_LIMIT, first))
    return found


def _owner(key):
    """The file an exceptions.json key belongs to (a function key is `path:name`)."""
    return key.split(':', 1)[0]


def check(paths, root=ROOT, exceptions=None):
    """[(path, line, message)] for `paths` (relative to root): outliers not in the exception
    list, listed ones grown past their recorded size, and entries of these files that are no
    longer outliers (stale: the list only shrinks)."""
    exceptions = exceptions if exceptions is not None else load_exceptions()
    failures = []
    for p in paths:
        full = os.path.join(root, p)
        if not os.path.isfile(full):
            continue
        with open(full, errors='replace') as f:
            failures += check_text(p, f.read(), exceptions)
    return failures


def check_text(path, text, exceptions, funcs=None):
    """check() for one file's text (`funcs` as for measure)."""
    files_ok, funcs_ok = exceptions
    failures, seen = [], set()
    for kind, key, size, limit, line in measure(path, text, funcs):
        seen.add(key)
        allowed = (files_ok if kind == 'file' else funcs_ok).get(key)
        if allowed is None:
            failures.append((path, line, '%s %s: %d lines, over the limit of %d' % (
                kind, key, size, limit)))
        elif size > allowed:
            failures.append((path, line, '%s %s: %d lines, grown past its recorded %d' % (
                kind, key, size, allowed)))
    for listed in (files_ok, funcs_ok):
        for key in listed:
            if _owner(key) == path and key not in seen:
                failures.append((path, 1, '%s is no longer over the limit: remove its entry '
                                 '(tools/size/size_check.py --prune)' % key))
    return failures


def missing(tracked, exceptions=None):
    """[(path, 1, message)] for entries whose file is not among `tracked` (moved or gone)."""
    files_ok, funcs_ok = exceptions if exceptions is not None else load_exceptions()
    have = set(tracked)
    return [(_owner(k), 1, '%s: the file is gone; remove its entry (tools/size/size_check.py '
             '--prune)' % k) for listed in (files_ok, funcs_ok) for k in sorted(listed)
            if _owner(k) not in have]


def tracked_sources(root=ROOT, *options):
    """The sources that git has; with `ls-files` options, those these choose."""
    out = subprocess.run(['git', 'ls-files', *options, '*.cpp', '*.hpp'], cwd=root,
                         capture_output=True, text=True).stdout.split()
    return [f for f in out if f.startswith(SOURCE_DIRS)]


def record(root=ROOT, path=EXCEPTIONS):
    """Writes today's outliers into an exception list that has none (the ratchet's first
    day); refused once it holds entries, which only shrink."""
    with open(path) as f:
        data = json.load(f)
    if data.get('files') or data.get('functions'):
        print('[FAIL] %s holds entries: split, never add' % os.path.relpath(path, root))
        return 1
    files, funcs = {}, {}
    for p in tracked_sources(root):
        with open(os.path.join(root, p), errors='replace') as f:
            text = f.read()
        for kind, key, size, _, _ in measure(p, text):
            (files if kind == 'file' else funcs)[key] = size
    data['files'], data['functions'] = dict(sorted(files.items())), dict(sorted(funcs.items()))
    with open(path, 'w') as f:
        json.dump(data, f, indent=1)
        f.write('\n')
    print('[ok] %s: %d files, %d functions' % (os.path.relpath(path, root), len(files),
                                                len(funcs)))
    return 0


def under(path, prefixes):
    """Whether `path` is one of `prefixes` or inside one (a directory, with or without its
    trailing `/`)."""
    return any(path == p or path.startswith(p.rstrip('/') + '/') for p in prefixes)


def prune(root=ROOT, path=EXCEPTIONS, tracked=None, only=None):
    """Drops the entries that are no longer outliers and lowers each other to its size now.
    Never adds an entry or raises one. `tracked`: the files to measure (default: git's).
    `only`: paths (files or directories); the entries of files outside them are left as
    they are, so a prune touches only the components a change is about. Refused while such
    files are untracked: the entries that a move gave them would go."""
    if tracked is None:
        new = [p for p in tracked_sources(root, '--others', '--exclude-standard')
               if only is None or under(p, only)]
        if new:
            print('[FAIL] --prune: git does not have %d source(s), so their entries would be '
                  'dropped; `git add` them first: %s' % (len(new), ', '.join(new[:5])))
            return 1
        tracked = tracked_sources(root)
    with open(path) as f:
        data = json.load(f)
    now = {}
    for p in tracked:
        if only is not None and not under(p, only):
            continue
        with open(os.path.join(root, p), errors='replace') as f:
            text = f.read()
        for kind, key, size, _, _ in measure(p, text):
            now[(kind, key)] = size
    dropped = 0
    for kind, section in (('file', 'files'), ('function', 'functions')):
        kept = {}
        for key, size in data.get(section, {}).items():
            if only is not None and not under(_owner(key), only):
                kept[key] = size
            elif (kind, key) in now:
                kept[key] = min(size, now[(kind, key)])
            else:
                dropped += 1
        data[section] = kept
    with open(path, 'w') as f:
        json.dump(data, f, indent=1)
        f.write('\n')
    print('[ok] %s: %d entries dropped, %d files and %d functions held' % (
        os.path.relpath(path, root), dropped, len(data['files']), len(data['functions'])))
    return 0


def self_test():
    bad = []

    def expect(what, got, want):
        if got != want:
            bad.append('%s: got %r, want %r' % (what, got, want))

    body = '\n'.join('  x += %d;' % k for k in range(160))
    src = '''// a { comment
#define OPEN {
namespace vtr::net {
struct parser : base<int> {
  int x{0};
  parser(int a) : x_{a}, y_(a) {
    run();
  }
  auto size() const noexcept -> std::size_t { return n_; }
  char c = '{';
  const char* s = "}{";
  int big = 1'000'000;
};
enum class colour { red, green };
inline constexpr int table[] = {
  1, 2, 3,
};
int stack::long_one(int y) {
%s
  auto f = [](int z) { if (z) { return 1; } return 0; };
}
TEST_CASE("tcp: a " "long case") {
%s
}
}  // namespace vtr::net
''' % (body, body)
    got = functions(src)
    names = [g[0] for g in got]
    expect('names', names, ['parser', 'size', 'stack::long_one', 'TEST_CASE("tcp: a ")'])
    lengths = {g[0]: g[2] - g[1] + 1 for g in got}
    expect('long_one length', lengths.get('stack::long_one'), 163)
    expect('constructor length', lengths.get('parser'), 3)
    found = measure('libraries/x/src/a.cpp', src)
    expect('function outliers', [f[1] for f in found if f[0] == 'function'],
           ['libraries/x/src/a.cpp:TEST_CASE("tcp: a ")', 'libraries/x/src/a.cpp:stack::long_one'])
    big = 'int a;\n' * 1200
    expect('source file over 1000', [f[0] for f in measure('libraries/x/src/b.cpp', big)],
           ['file'])
    expect('test file under 1500', measure('libraries/x/tests/b_test.cpp', big), [])
    # The exception list: quiet at the recorded size, a failure past it, and stale once the
    # file is back under the limit. (tools/tests/test_size_check.py tests the rest.)
    root = os.path.join(ROOT, 'build', 'size-self-test')
    os.makedirs(os.path.join(root, 'libraries/x/src'), exist_ok=True)
    with open(os.path.join(root, 'libraries/x/src/b.cpp'), 'w') as f:
        f.write(big)
    with open(os.path.join(root, 'libraries/x/src/c.cpp'), 'w') as f:
        f.write('int a;\n')
    expect('listed, same size', check(['libraries/x/src/b.cpp'], root,
                                      ({'libraries/x/src/b.cpp': 1200}, {})), [])
    expect('listed, grown', len(check(['libraries/x/src/b.cpp'], root,
                                      ({'libraries/x/src/b.cpp': 1100}, {}))), 1)
    expect('not listed', len(check(['libraries/x/src/b.cpp'], root, ({}, {}))), 1)
    expect('listed, under', len(check(['libraries/x/src/c.cpp'], root,
                                      ({'libraries/x/src/c.cpp': 1100}, {}))), 1)
    for b in bad:
        print('[FAIL] ' + b)
    print('[%s] size_check self-test' % ('FAIL' if bad else 'ok'))
    return 1 if bad else 0


def main():
    args = sys.argv[1:]
    if '--help' in args or '-h' in args:
        print(__doc__)
        return 0
    if args == ['--self-test']:
        return self_test()
    if args == ['--prune']:
        return prune()
    if args == ['--record']:
        return record()
    pruning = args[:2] == ['--prune', '--paths']
    wrong = [a for a in args[2 if pruning else 0:] if a.startswith('-')]
    if wrong:  # they would be taken for files
        print('[FAIL] unexpected argument %s (size_check.py --help)' % ' '.join(wrong))
        return 2
    if pruning:
        if len(args) == 2:
            print('[FAIL] --prune --paths needs at least one path')
            return 2
        return prune(only=args[2:])
    tracked = tracked_sources()
    paths = args or tracked
    failures = check(paths) + ([] if args else missing(tracked))
    for path, line, message in failures:
        print('[FAIL] %s:%d: %s' % (path, line, message))
    if failures:
        print('    remedy: ' + REMEDY)
    print('[%s] size: %d files checked, %d failures' % (
        'FAIL' if failures else 'ok', len(paths), len(failures)))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
