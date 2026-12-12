#!/usr/bin/env python3
"""The soft size rule of plan/rules.md: warn on a source file over 1,000 lines, a test file
over 1,500, or a function over 150.

  tools/size/size_check.py [FILE ...]     report outliers among FILEs (default: every
                                           tracked .cpp/.hpp under the source directories)
  tools/size/size_check.py --update       rewrite exceptions.json with today's outliers
  tools/size/size_check.py --self-test    unit checks of the function scanner

`tools/check.py lint` runs it on the files it lints and prints `[warn]` lines; it never
fails lint or the gate. The outliers that existed when the rule came in are listed in
exceptions.json with their size then: they warn only when they grow past it, so new growth
shows and old debt stays quiet until it is split (phase 12, "Navigability").

Functions are measured by a brace-matching scan, not clang-tidy's readability-function-size:
it needs no compile database (so it covers headers and files of other presets, which tidy
sees only through a translation unit, once per includer) and takes well under a second for
the whole tree. Comments, strings and preprocessor lines are blanked first; a `{` at
namespace or class scope opens a function body when the text before it ends in `)` and
qualifiers (const, noexcept, override, a trailing return type, a constructor's initializer
list). A function's length is its body's, from the `{` line to the `}` line; lambdas and
local classes count toward the function that holds them. A TEST_CASE body is a function.
"""
import json
import os
import re
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
EXCEPTIONS = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'exceptions.json')
SOURCE_DIRS = ('libraries/', 'hal/', 'platforms/', 'tools/', 'examples/', 'tests/')
SOURCE_LIMIT, TEST_LIMIT, FUNCTION_LIMIT = 1000, 1500, 150


def is_test(path):
    return '/tests/' in path or path.startswith('tests/') or path.endswith('_test.cpp')


def blank(text):
    """text with comments, string and character literals and preprocessor lines replaced by
    spaces (newlines kept, so offsets and line numbers do not move). A string literal keeps
    its quotes and its first 120 characters are kept in `literals` by offset, for names."""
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
        elif tok == '//':
            end = text.find('\n', i)
            end = n if end < 0 else end
        elif tok == '/*':
            end = text.find('*/', i + 2)
            end = n if end < 0 else end + 2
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


def functions(text):
    """[(name, first line, last line)] of the function bodies at namespace or class scope."""
    code, literals = blank(text)
    out = []
    stack = []  # (kind, start offset, head text, head offset)
    head_start = 0
    depth_in_func = 0  # braces open inside a function body
    for m in re.finditer(r'[{};]', code):
        i, c = m.start(), m.group(0)
        if c == ';':
            head_start = i + 1
        elif c == '{':
            head = code[head_start:i]
            if depth_in_func:
                kind = 'block'
            elif stack and stack[-1][0] == 'init':
                kind = 'init'
            else:
                close = head.rfind(')')
                after = head[close + 1:] if close >= 0 else None
                # `struct alignas(8) s {` has a `)` too: a class key before the first `(`
                # makes it a class (an operator or TEST_CASE head may name one later).
                class_key = re.search(r'\b(class|struct|union|enum|namespace)\b',
                                      head[:head.find('(')])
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


def measure(path, text):
    """([(key, lines, limit)] of the file and its functions that are over the limits."""
    found = []
    lines = text.count('\n') + (0 if text.endswith('\n') or not text else 1)
    limit = TEST_LIMIT if is_test(path) else SOURCE_LIMIT
    if lines > limit:
        found.append(('file', path, lines, limit))
    longest = {}
    for name, first, last in functions(text):
        size = last - first + 1
        if size > FUNCTION_LIMIT:
            key = '%s:%s' % (path, name)
            if size > longest.get(key, (0, 0))[0]:
                longest[key] = (size, first)
    for key, (size, first) in sorted(longest.items()):
        found.append(('function', key, size, FUNCTION_LIMIT))
    return found


def check(paths, root=ROOT, exceptions=None):
    """Warning lines for `paths` (relative to root): outliers not in the exception list, and
    listed ones grown past their recorded size."""
    files_ok, funcs_ok = exceptions if exceptions is not None else load_exceptions()
    warnings = []
    for p in paths:
        full = os.path.join(root, p)
        if not os.path.isfile(full):
            continue
        with open(full, errors='replace') as f:
            text = f.read()
        for kind, key, size, limit in measure(p, text):
            allowed = (files_ok if kind == 'file' else funcs_ok).get(key)
            if allowed is None:
                warnings.append('%s %s: %d lines, over the soft limit of %d' % (
                    kind, key, size, limit))
            elif size > allowed:
                warnings.append('%s %s: %d lines, grown past its recorded %d (exception list)' % (
                    kind, key, size, allowed))
    return warnings


def tracked_sources(root=ROOT):
    out = subprocess.run(['git', 'ls-files', '*.cpp', '*.hpp'], cwd=root, capture_output=True,
                         text=True).stdout.split()
    return [f for f in out if f.startswith(SOURCE_DIRS)]


def update(root=ROOT):
    files, funcs = {}, {}
    for p in tracked_sources(root):
        with open(os.path.join(root, p), errors='replace') as f:
            text = f.read()
        for kind, key, size, _ in measure(p, text):
            (files if kind == 'file' else funcs)[key] = size
    data = {
        '_doc': ['Outliers of the soft size rule (plan/rules.md) when it came in, with their '
                 'size then, in lines.',
                 'tools/check.py lint warns when one grows past it; a split that brings one '
                 'under the limit removes its entry.',
                 'Regenerate with tools/size/size_check.py --update (only to drop entries, '
                 'not to accept growth).'],
        'limits': {'source_file': SOURCE_LIMIT, 'test_file': TEST_LIMIT,
                   'function': FUNCTION_LIMIT},
        'files': dict(sorted(files.items())),
        'functions': dict(sorted(funcs.items())),
    }
    with open(EXCEPTIONS, 'w') as f:
        json.dump(data, f, indent=1)
        f.write('\n')
    print('[ok] %s: %d files, %d functions' % (os.path.relpath(EXCEPTIONS, root), len(files),
                                                len(funcs)))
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
    # The exception list: quiet at the recorded size, a warning past it.
    root = os.path.join(ROOT, 'build', 'size-self-test')
    os.makedirs(os.path.join(root, 'libraries/x/src'), exist_ok=True)
    with open(os.path.join(root, 'libraries/x/src/b.cpp'), 'w') as f:
        f.write(big)
    expect('listed, same size', check(['libraries/x/src/b.cpp'], root,
                                      ({'libraries/x/src/b.cpp': 1200}, {})), [])
    expect('listed, grown', len(check(['libraries/x/src/b.cpp'], root,
                                      ({'libraries/x/src/b.cpp': 1100}, {}))), 1)
    expect('not listed', len(check(['libraries/x/src/b.cpp'], root, ({}, {}))), 1)
    for b in bad:
        print('[FAIL] ' + b)
    print('[%s] size_check self-test' % ('FAIL' if bad else 'ok'))
    return 1 if bad else 0


def main():
    args = sys.argv[1:]
    if args == ['--self-test']:
        return self_test()
    if args == ['--update']:
        return update()
    paths = args or tracked_sources()
    warnings = check(paths)
    for w in warnings:
        print('[warn] ' + w)
    print('[%s] size: %d files checked, %d over the soft limits' % (
        'warn' if warnings else 'ok', len(paths), len(warnings)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
