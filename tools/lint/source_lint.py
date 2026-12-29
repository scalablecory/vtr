#!/usr/bin/env python3
"""The source checks of `tools/check.py lint`: rules of `.claude/rules/code.md` and
`headers.md` that a text scan can hold (phase 13h, B3, B4, B9, B14, B15 and B16).

  source_lint.py [--checks A,B] FILE ...   check these files (fast: one file in well under a
                                           second, for an edit hook)
  source_lint.py --all [--checks A,B]      every tracked source; also fails ratchet entries
                                           whose file is gone
  source_lint.py --prune                   drop the ratchet entries no longer found (never
                                           adds one)
  source_lint.py --record --checks A       record a new check's backlog (refused for a
                                           check that has entries: those only shrink)
  source_lint.py --record [--checks A,B] FILE ...
                                           set these files' backlog to what the checks
                                           find now, printing each change: entries a move
                                           or merge left out go back without hand-written
                                           JSON (never to hold a new finding)
  source_lint.py --coverage [SUBSTR]       public API comment coverage per component (a
                                           report, not a check)

Checks (the name is the key in ratchet.json and in --checks):

  size              B3: a file or function over the size rule's limits (plan/rules.md)
                    fails unless tools/size/exceptions.json lists it; a listed one may
                    not grow. The scanner is tools/size/size_check.py.
  history           B4: a comment or TEST_CASE name cites a review finding id (`CA-4`,
                    `P13BU-11`, `C-G4`), a plan phase (`phase 13f`), a date of the
                    project's work (2026 to 2029) or "review 2026". Decision numbers,
                    RFC sections and requirement ids (`MUST-37`, `SHLD-3`) are allowed.
                    C++ comments and test names, and `#` comments in CMake files.
  header-comment    B9: a public header (`include/`, outside `detail/`) has a comment
                    before its first declaration.
  type-comment      B9: every public class, struct, union, enum and concept with a body
                    in a public header has a comment directly above it (blank lines
                    allowed between) or on its first line.
  header-bodies     B14: a public header of more than 400 non-blank lines with more than
                    half of them in function bodies; a listed one may not grow.
  stranded-comment  B16: a comment block whose first word is a function's verb (`Builds`,
                    `Returns`, ...) directly above a `using`, `struct`, `class`, `union`,
                    `enum` or `concept`: the comment belongs to a function that moved.
  short-name        B15: a one-letter parameter of a public function (operators exempt),
                    a one-letter data member, a one-letter local still in use more than
                    30 lines after its declaration (loop variables exempt), or a name `l`.
  out-name          B15: a public function's out-parameter (a non-const reference or
                    pointer to a scalar) not named `out` or `out_<what>`.
  heavy-include     F4: a header under `include/` (`detail/` too: its includers pay the
                    same) includes a standard header that drags in `<ostream>` and
                    `<format>` (HEAVY_HEADERS): tens of thousands of preprocessed lines in
                    every object that reaches it (research/build-and-test-time.md, 4).
  find-python       F5: a CMake file other than cmake/vtr.cmake calls
                    find_package(Python3); the standalone bootstrap probe is exempt.
  value-call        R8: a `.value()` call (no arguments) in library code (`libraries/` and
                    `hal/`, not their tests/, fuzz/, benchmarks/, examples/ or testing/):
                    on `std::optional` or `std::expected` it throws a standard exception
                    where a vtr kind belongs (decision 0096 item 11). The scan has no types,
                    so a project type's own `value()` accessor matches too: such a line says
                    so with `// NOLINT(value-call)` (or `NOLINTNEXTLINE(value-call)` above).
                    The item is the receiver (`value() on `i_``).
  fixed-pool        `fixed_buffer_pool` named in a composition's code (`platforms/` and
                    `examples/`, outside a `sim/` or `tests/` directory and a simulation's
                    `sim.cpp` or `sim_*.cpp`): its pools are paged_buffer_pools that take
                    pages as the load asks (decision 0113 items 7 and 13).
  await-operand     A `co_await` followed, in one full-expression, by a `&&`, `||`, `?:`
                    or comma-operator operand, or a `co_await` beside `&&` or `||` in a
                    loop condition (`while`, `for`, `do`): GCC 13 and 14 build the later
                    operand's class-type objects before the await, and await every operand
                    of a loop condition (research/gcc-coawait-operands.md). An `if` whose
                    last operand is the await passes. The item names the awaited call and
                    the operator (`co_await f() then &&`, `loop: co_await f() beside ||`).
                    Also a `co_await` after `&&`, `||` or `?:` in a `co_return`, or after `?:`
                    in an `if`, which GCC awaits always, and one that is the range of a `for`
                    (`task`'s parameters end at another time on Windows).
  any-panic         A test (`tests/`, `testing/`) that says `panics(` and not `panics_with(`,
                    but for `!panics(`: any panic passes it, so a test was green whose panic
                    came from a check before the one it is about.

ratchet.json holds the findings of the day each check landed (2026-12-13), per check and
file, as items without line numbers (a multiset: an item found twice is listed twice). A
finding not listed fails; a listed item no longer found fails until it is removed
(`--prune`), so the list only shrinks; `header-bodies` holds a line count, as the size
rule does. Every failure prints its file and line, and each failing check one remedy with
an example.
"""
import collections
import json
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import cxx  # noqa: E402
import size_check  # noqa: E402  (cxx put tools/size on the path)
sys.path.insert(0, os.path.dirname(HERE))
import processors  # noqa: E402  how many this may use

RATCHET = os.path.join(HERE, 'ratchet.json')
SOURCE_DIRS = size_check.SOURCE_DIRS
CXX_SUFFIXES = ('.cpp', '.hpp', '.h', '.c')
CHECKS = ('size', 'history', 'header-comment', 'type-comment', 'header-bodies',
          'stranded-comment', 'short-name', 'out-name', 'heavy-include', 'find-python',
          'value-call', 'noreturn-nothrow', 'fixed-pool', 'await-operand', 'any-panic')
# The checks an edit hook runs on one file (B13): fast and local to the file.
EDIT_CHECKS = ('size', 'history', 'header-bodies', 'stranded-comment', 'heavy-include',
               'find-python', 'value-call', 'noreturn-nothrow', 'fixed-pool', 'await-operand',
               'any-panic')

HEADER_LINES, HEADER_BODY_SHARE = 400, 0.5
LOCAL_REACH = 30

REMEDY = {
    'size': size_check.REMEDY,
    'history': 'say the rule or the reason itself; the review id, phase or date goes in the '
               'commit message, the CHANGELOG or the plan (a decision number may stay). '
               'Example: "A load from the guard\'s first word is an overflow too." in '
               'platforms/riscv32-virt/demo/constrained_demo.cpp, without its "(review RV-6)"',
    'header-comment': 'open the header with a comment: what it is, its contract, its sources. '
                      'Example: libraries/net/http2/include/vtr/http2/connection.hpp',
    'type-comment': 'put a line above the type saying what it is for (a group comment covers '
                    'only the first type under it). Example: `struct inbound_slot` in '
                    'libraries/net/http2/include/vtr/http2/connection.hpp',
    'header-bodies': 'move the non-template bodies to src/*.cpp and the template bodies to '
                     'include/vtr/<name>/detail/, leaving declarations with their contracts '
                     '(.claude/rules/headers.md). Example: libraries/net/http/include/vtr/'
                     'http/server.hpp with detail/server_*.hpp',
    'stranded-comment': 'the comment describes a function: move it onto that function, and '
                        'give the type its own line. Example: `build()` and `struct '
                        'request_fields` in libraries/net/dhcp/include/vtr/dhcp/dhcp.hpp',
    'short-name': 'give it a word: a name is as long as its reach (.claude/rules/code.md, '
                  '"Names"); one letter is for a loop index, a cited formula\'s symbol or a '
                  'local used within a few lines, and never `l`. Example: `bool '
                  'digits(std::string_view text, std::size_t at, std::size_t count, '
                  'unsigned& out)`',
    'out-name': 'return the value (io::result, std::optional), or name the out-parameter '
                '`out` or `out_<what>` (.claude/rules/code.md, "Outputs"). Example: '
                '`unsigned& out` in libraries/net/http/include/vtr/http/parse.hpp',
    'heavy-include': 'include the narrow header that declares what the file uses: <tuple> for '
                     'std::allocator_arg_t, <utility> for std::move, __builtin_addressof for '
                     'std::addressof, <cstdint> and a count for a duration; leave the heavy one '
                     'to the .cpp that needs it. Example: libraries/core/coro/include/vtr/coro/'
                     'frame.hpp, which needs neither <memory> nor <chrono>',
    'find-python': 'delete the call and use ${Python3_EXECUTABLE} or Python3::Interpreter, '
                   'which cmake/vtr.cmake defines for every directory (each call reruns the '
                   'interpreter checks). Example: libraries/net/http/CMakeLists.txt',
    'value-call': 'use `*` after checking has_value() (decision 0096 item 11): a standard '
                  'exception must not stand in for a vtr kind. A project type\'s own '
                  '`value()` accessor (not std::optional or std::expected) is marked '
                  '`// NOLINT(value-call)` on its line. Example: `if (!r) { return ...; } '
                  'use(*r);` in place of `use(r.value());`',
    'noreturn-nothrow': 'drop the noexcept: GCC on Arm saves no callee-saved register in a '
                        'noreturn nothrow function, so an exception leaving through it '
                        'restores garbage (.claude/rules/toolchain.md). A function no '
                        'exception leaves through (it terminates) is marked '
                        '`// NOLINT(noreturn-nothrow)` on its line. Example: `[[noreturn]] '
                        'void __cxa_rethrow();` in libraries/core/cxxabi/include/vtr/cxxabi/'
                        'abi.hpp',
    'fixed-pool': 'take the pool\'s buffers from the page source: `paged_buffer_pool<> '
                  'pool{2048};` in place of `fixed_buffer_pool<2048, 64> pool;` (decision 0113 '
                  'item 7). Example: platforms/web-host/uefi/src/host.cpp',
    'await-operand': 'await into a local first, then combine it (.claude/rules/code.md); in a '
                     'loop, await in the body. Example: `const bool shaken = co_await '
                     'handshake_ended(ts); if (shaken && conn.alpn() == "h2")` in '
                     'examples/https/sim.cpp',
    'any-panic': 'ask for the message of the panic that is meant: `const auto [died, said] = '
                 'testing::panics_with([&] { ... }); CHECK(died); '
                 'CHECK(said.contains("its words"));`, and write the new test, not its entry in '
                 'ratchet.json. That something does not panic is `CHECK(!panics(...))`. '
                 'Example: hal/hyperv-board/tests/hyperv_board_test.cpp',
}

# ---- B4 ----------------------------------------------------------------------------------

# Requirement ids, algorithm and standard names that look like finding ids.
_ALLOWED_IDS = ('MUST', 'SHLD', 'MAY', 'REC', 'WAIT', 'SHA', 'UTF', 'AES', 'CVE', 'GIC', 'SSE',
                'UCS', 'EUI', 'CRC', 'TLS', 'STD', 'ISO', 'IEEE', 'ECMA', 'RFC', 'ITU', 'IEC',
                'BT', 'SMPTE', 'ARIB', 'DDR', 'LPDDR', 'PCIE', 'USB', 'X', 'NXT', 'RS', 'TCP')
_HISTORY = re.compile(
    r'\b(?!(?:%s)-)(?P<id>[A-Z][A-Z0-9]{1,6}-\d+|[A-Z]-[A-Z]\d+)\b'
    r'|(?P<phase>\b[Pp]hase\s+\d+[a-z]?\b)'
    r'|(?P<date>\b202[6-9]-[01]\d-[0-3]\d\b)'
    r'|(?P<review>\b[Rr]eview\s+20\d\d\b|\bM\d+\s+review\b)' % '|'.join(_ALLOWED_IDS))
_TEST_CASE = re.compile(r'\bTEST_CASE\s*\(\s*"')
_LITERAL = re.compile(r'"((?:[^"\\\n]|\\.)*)"\s*')


def history_items(text):
    """The matches of _HISTORY in text, as item strings."""
    return [m.group(0) for m in _HISTORY.finditer(text)]


def test_names(src):
    """[(line, name)] of the TEST_CASE names (adjacent literals joined)."""
    out = []
    for m in _TEST_CASE.finditer(src.code):
        pos, parts = m.end() - 1, []
        while True:
            lit = _LITERAL.match(src.text, pos)
            if not lit:
                break
            parts.append(lit.group(1))
            pos = lit.end()
        out.append((src.line_of(m.start()), ''.join(parts)))
    return out


def cmake_comments(text):
    """[(line, comment)] of `#` comments in CMake text (a `#` outside a quoted string)."""
    out = []
    for n, line in enumerate(text.split('\n'), 1):
        quoted = False
        for i, ch in enumerate(line):
            if ch == '"' and (i == 0 or line[i - 1] != '\\'):
                quoted = not quoted
            elif ch == '#' and not quoted:
                out.append((n, line[i:]))
                break
    return out


def check_history(path, src, text):
    found = []
    if path.endswith(CXX_SUFFIXES):
        for first, _, comment in src.comments():
            for k, line in enumerate(comment.split('\n')):
                for item in history_items(line):
                    found.append((first + k, 'comment: ' + item))
        for line, name in test_names(src):
            for item in history_items(name):
                found.append((line, 'test name: ' + item))
    else:
        for line, comment in cmake_comments(text):
            for item in history_items(comment):
                found.append((line, 'comment: ' + item))
    return [(line, item, 'cites %s' % item.split(': ', 1)[1]) for line, item in found]


# ---- B9, B14, B16 ------------------------------------------------------------------------

def is_public_header(path):
    return '/include/' in path and '/detail/' not in path and path.endswith(('.hpp', '.h'))


def check_header_comment(path, src, decls):
    first_code = next((n for n, line in enumerate(src.code_lines, 1) if line.strip()),
                      len(src.lines) + 1)
    if any(src.is_comment_line(n) for n in range(1, first_code)):
        return []
    return [(first_code, 'no header comment', 'does not open with a comment')]


def documented(src, decl):
    return bool(src.comment_above(decl.line)) or src.trailing_comment(decl.line)


def _qualified(decl):
    return decl.qual + '::' + decl.name if decl.qual else decl.name


def check_type_comment(path, src, decls):
    return [(d.line, _qualified(d), '`%s` has no comment' % _qualified(d))
            for d in decls if (d.kind == 'concept' or d.kind == 'type' and d.body) and
            d.public and not documented(src, d)]


def header_bodies(src):
    """(non-blank lines, non-blank lines inside function bodies)."""
    nonblank = sum(1 for line in src.lines if line.strip())
    inside = 0
    for _, first, last in src.functions():
        inside += sum(1 for line in src.lines[first:last - 1] if line.strip())
    return nonblank, inside


# How far below a type the function a stranded comment belongs to may be declared.
STRANDED_REACH = 60


def _first_word(block):
    text = re.sub(r'^\s*(?:/{2,}!?|/\*+!?|\*+)\s*', '', block[0])
    m = re.match(r'([A-Za-z]+)', text)
    return m.group(1) if m else ''


def verb_stems(word):
    """The function names a third-person verb may stand for: `Builds` gives build,
    `Pushes` push and pushe, `Applies` apply. Empty for a word that is not one."""
    if not re.match(r'[A-Z][a-z]+s$', word) or word.endswith('ss'):
        return set()
    w = word.lower()
    stems = {w[:-1]}
    if w.endswith('es'):
        stems.add(w[:-2])
    if w.endswith('ies'):
        stems.add(w[:-3] + 'y')
    return stems


def check_stranded(path, src, decls):
    """A type, alias or concept whose comment begins with a verb that names an undocumented
    function declared at the same scope within STRANDED_REACH lines after it: the
    function's comment, left behind when a declaration was inserted between them."""
    out = []
    for k, d in enumerate(decls):
        if d.kind not in ('type', 'alias', 'concept'):
            continue
        block = src.comment_above(d.line, skip_blank=False)
        word = _first_word(block) if block else ''
        stems = verb_stems(word)
        if not stems or any(d.name.startswith(s) for s in stems):
            continue  # not a verb, or a plural naming the type itself ("Conflicts" above
            # `conflict_rule`)
        for f in decls[k + 1:]:
            if f.line > d.last + STRANDED_REACH:
                break
            name = f.name.split('::')[-1]
            if f.kind == 'function' and f.qual == d.qual and f.line > d.last and \
                    any(name == s or name.startswith(s + '_') for s in stems) and \
                    not documented(src, f):
                out.append((d.line - len(block), '"%s" above `%s`' % (word, _qualified(d)),
                            'the comment "%s ..." above `%s` belongs to `%s` (line %d), '
                            'which has none' % (word, _qualified(d), f.name, f.line)))
                break
    return out


# ---- B15 ---------------------------------------------------------------------------------

# A non-const reference or pointer to a scalar: an output (or an in-out cursor). A pointer
# to a byte-sized type is a buffer, not an output, and is not matched.
_SCALAR = re.compile(r'^(?:(?:std::)?(?:bool|unsigned(?:\s+(?:short|int|long(?:\s+long)?))?|'
                     r'short|int|long(?:\s+long)?|float|double|u?int(?:16|32|64)_t|size_t|'
                     r'ptrdiff_t)\s*[&*]|(?:std::)?(?:char|signed\s+char|unsigned\s+char|'
                     r'u?int8_t|byte)\s*&)$')
_KEYWORDS = frozenset(('return', 'co_return', 'co_yield', 'co_await', 'else', 'case', 'goto',
                       'throw', 'delete', 'new', 'typename', 'using', 'sizeof', 'struct',
                       'class', 'enum', 'union', 'namespace', 'template', 'operator'))
_LOCAL = re.compile(r'(?<![\w.>:])(?P<type>auto|[A-Za-z_][\w:]*(?:<[^;{}()]*>)?)\s*[&*]*\s+'
                    r'(?P<name>[A-Za-z])\s*(?==(?!=)|\{|;|:(?!:))')


_ONE_LETTER = re.compile(r'(?<![\w.:])(?<!->)([A-Za-z])\b')


def local_reach(code_lines, first, last):
    """[(line, name, reach)] of the one-letter locals declared in body lines first..last
    (1-based), loop variables exempt: reach is the lines from the declaration to the last
    use before the name is declared again."""
    decls = []
    for n in range(first, last + 1):
        line = code_lines[n - 1]
        for m in _LOCAL.finditer(line):
            if m.group('type') in _KEYWORDS:
                continue
            if re.search(r'\bfor\s*\(\s*(?:const\s+)?$', line[:m.start()]):
                continue
            decls.append((n, m.group('name')))
    if not decls:
        return []
    uses = collections.defaultdict(list)  # name: the lines it appears on, in order
    wanted = {name for _, name in decls}
    for n in range(first, last + 1):
        for name in set(_ONE_LETTER.findall(code_lines[n - 1])) & wanted:
            uses[name].append(n)
    out = []
    for k, (n, name) in enumerate(decls):
        stop = next((m for m, other in decls[k + 1:] if other == name), last + 1)
        lastuse = max((j for j in uses[name] if n <= j < stop), default=n)
        out.append((n, name, lastuse - n))
    return out


def check_short_name(path, src, decls):
    out = []
    public_header = is_public_header(path)
    for d in decls:
        where = _qualified(d)
        if d.kind == 'variable' and d.scope == 'class' and len(d.name) == 1:
            out.append((d.line, 'member `%s` of `%s`' % (d.name, d.qual),
                        'data member `%s` of `%s` has one letter' % (d.name, d.qual)))
        if d.kind != 'function':
            continue
        is_operator = 'operator' in d.name
        for _, name in cxx.params(d.text):
            if name == 'l':
                out.append((d.line, 'name `l` in `%s`' % where, 'a parameter of `%s` is named `l`'
                            % where))
            elif public_header and d.public and len(name) == 1 and not is_operator:
                out.append((d.line, 'parameter `%s` of `%s`' % (name, where),
                            'parameter `%s` of public `%s` has one letter' % (name, where)))
    for name, first, last in src.functions():
        for n, local, reach in local_reach(src.code_lines, first + 1, last):
            if local == 'l':
                out.append((n, 'name `l` in `%s`' % name, 'a local is named `l`'))
            elif reach > LOCAL_REACH:
                out.append((n, 'local `%s` in `%s`' % (local, name),
                            'local `%s` is in use %d lines after its declaration' % (
                                local, reach)))
    return out


def check_out_name(path, src, decls):
    if not is_public_header(path):
        return []
    out = []
    for d in decls:
        if d.kind != 'function' or not d.public or 'operator' in d.name:
            continue
        for ptype, name in cxx.params(d.text):
            ptype = re.sub(r'\s+', ' ', ptype)
            if not name or re.match(r'out(?:_\w+)?$', name) or not _SCALAR.match(ptype):
                continue
            out.append((d.line, 'out `%s` of `%s`' % (name, _qualified(d)),
                        '`%s %s` of `%s` looks like an out-parameter' % (ptype, name,
                                                                         _qualified(d))))
    return out


# ---- F4 ----------------------------------------------------------------------------------

# Standard headers that pull <ostream> and <format> into libstdc++ 14 at C++23 (<memory>
# through unique_ptr.h, <chrono> and <thread> through their stream operators): about 77,000
# preprocessed lines and 2 s of CPU in each object that reaches one.
HEAVY_HEADERS = ('memory', 'ostream', 'iostream', 'istream', 'sstream', 'fstream', 'format',
                 'print', 'chrono', 'thread', 'regex')
_INCLUDE = re.compile(r'^\s*#\s*include\s*<(%s)>' % '|'.join(HEAVY_HEADERS))


def is_include_header(path):
    return '/include/' in path and path.endswith(('.hpp', '.h'))


def check_heavy_include(path, src, decls):
    out = []
    for n, line in enumerate(src.lines, 1):
        m = _INCLUDE.match(line)
        if not m:
            continue
        at = src.starts[n - 1] + len(line) - len(line.lstrip())  # the `#`
        if any(a <= at < b for a, b in src.comment_spans):
            continue  # inside a /* */ comment
        out.append((n, 'include <%s>' % m.group(1), 'includes <%s>' % m.group(1)))
    return out


# ---- F5 ----------------------------------------------------------------------------------

PYTHON_FINDER = 'cmake/vtr.cmake'
_FIND_PYTHON = re.compile(r'^\s*find_package\s*\(\s*Python3?\b', re.I)


def check_find_python(path, text):
    if path in (PYTHON_FINDER, 'tools/ci/check-python.cmake'):
        return []
    return [(n, 'find_package(Python3)', 'finds Python again (%s finds it once for every '
             'directory)' % PYTHON_FINDER)
            for n, line in enumerate(text.split('\n'), 1) if _FIND_PYTHON.match(line)]


# ---- R8 ----------------------------------------------------------------------------------

LIBRARY_DIRS = ('libraries/', 'hal/')
NOT_LIBRARY = ('/tests/', '/fuzz/', '/benchmarks/', '/examples/', '/testing/')
_VALUE_CALL = re.compile(r'\.\s*value\s*\(\s*\)')
_NOLINT_VALUE = re.compile(r'\bNOLINT(?P<next>NEXTLINE)?\([^)]*\bvalue-call\b')


def is_library_code(path):
    return path.startswith(LIBRARY_DIRS) and not any(d in path for d in NOT_LIBRARY)


def receiver(code, dot):
    """The name before the `.` at `dot`: `i_`, or `index()` for `x.index().value()` (a
    balanced call or subscript is skipped and marked), `?` when there is none."""
    k = dot - 1
    while k >= 0 and code[k].isspace():
        k -= 1
    mark = ''
    if k >= 0 and code[k] in ')]':
        close = code[k]
        mark = '()' if close == ')' else '[]'
        opener, depth = '(' if close == ')' else '[', 0
        while k >= 0:
            depth += code[k] == close
            depth -= code[k] == opener
            k -= 1
            if depth == 0:
                break
        while k >= 0 and code[k].isspace():
            k -= 1
    end = k + 1
    while k >= 0 and (code[k].isalnum() or code[k] in '_:'):
        k -= 1
    return (code[k + 1:end] or '?') + mark


def check_value_call(path, src, decls):
    if not is_library_code(path):
        return []
    out = []
    for m in _VALUE_CALL.finditer(src.code):
        n = src.line_of(m.start())
        here = _NOLINT_VALUE.search(src.lines[n - 1])
        above = _NOLINT_VALUE.search(src.lines[n - 2]) if n >= 2 else None
        if (here and not here.group('next')) or (above and above.group('next')):
            continue
        name = receiver(src.code, m.start())
        out.append((n, 'value() on `%s`' % name, '`%s.value()` may throw a standard exception'
                    % name))
    return out


# ---- noreturn-nothrow --------------------------------------------------------------------

# The exception runtime, whose noreturn functions an exception may leave through. GCC's
# Arm backend saves no callee-saved register in a function that is both noreturn and
# nothrow, so an unwind through it restores garbage (.claude/rules/toolchain.md).
RUNTIME_DIRS = ('libraries/core/unwind/', 'libraries/core/cxxabi/')
_NORETURN = re.compile(r'\[\[[^\]]*\bnoreturn\b[^\]]*\]\]|__attribute__\s*\(\(\s*noreturn\b')
_NOEXCEPT = re.compile(r'\bnoexcept\b(?!\s*\(\s*false\s*\))')
_NOLINT_NORETURN = re.compile(r'\bNOLINT(?P<next>NEXTLINE)?\([^)]*\bnoreturn-nothrow\b')


def check_noreturn_nothrow(path, src, decls):
    if not path.startswith(RUNTIME_DIRS) or any(d in path for d in NOT_LIBRARY):
        return []
    out = []
    for m in _NORETURN.finditer(src.code):
        end = len(src.code)
        for stop in ('{', ';'):
            k = src.code.find(stop, m.end())
            if k >= 0:
                end = min(end, k)
        if not _NOEXCEPT.search(src.code, m.end(), end):
            continue
        line = src.line_of(m.start())
        on_line = _NOLINT_NORETURN.search(src.lines[line - 1])
        before = _NOLINT_NORETURN.search(src.lines[line - 2]) if line >= 2 else None
        marked = (on_line and not on_line.group('next')) or (before and before.group('next'))
        if not marked:
            out.append((line, 'noreturn and noexcept', 'a noreturn function declared noexcept'))
    return out


# ---- fixed-pool --------------------------------------------------------------------------

# A composition takes its pools' memory from the page source as its load asks (decision
# 0113 item 7): a fixed_buffer_pool there holds its peak in .bss from boot. Simulations
# and tests may keep one (item 13).
COMPOSITION_DIRS = ('platforms/', 'examples/')
NOT_COMPOSITION = ('sim', 'tests')
_FIXED_POOL = re.compile(r'\bfixed_buffer_pool\b')


def is_composition_code(path):
    """Whether `path` is a composition's own code: under platforms/ or examples/, in no
    `sim` or `tests` directory, and not a simulation's file (`sim.cpp`, `sim_*.cpp`)."""
    if not path.startswith(COMPOSITION_DIRS):
        return False
    parts = path.split('/')
    stem = os.path.splitext(parts[-1])[0]
    return not any(p in NOT_COMPOSITION for p in parts[:-1]) and \
        stem != 'sim' and not stem.startswith('sim_')


def check_fixed_pool(path, src, decls):
    if not is_composition_code(path):
        return []
    return [(src.line_of(m.start()), 'fixed_buffer_pool',
             'a fixed_buffer_pool in a composition: its buffers are static, not paged')
            for m in _FIXED_POOL.finditer(src.code)]


# ---- any-panic ---------------------------------------------------------------------------

_PANICS = re.compile(r'(?P<no>!\s*)?(?:\b(?:vtr::)?testing::|(?<![\w:.>]))panics\s*\(')


def check_any_panic(path, src, decls):
    if '/tests/' not in '/' + path and '/testing/' not in path or \
            path.endswith('vtr/testing/panics.hpp'):  # which defines it
        return []
    return [(src.line_of(m.start()), 'panics(',
             '`panics(` passes for any panic, also one before the check that is meant')
            for m in _PANICS.finditer(src.code) if not m['no']]


# ---- await-operand -----------------------------------------------------------------------

# GCC 13 and 14 build a class-type object of an operand sequenced after a co_await before
# the await, and await every operand of a loop condition (research/gcc-coawait-operands.md).
_AWAIT = re.compile(r'(?<![\w.>])(?<!operator )(?<!operator)\bco_await\b')
_HEAD_WORDS = ('if', 'while', 'for', 'switch', 'catch', 'constexpr')
_BLOCK_WORDS = ('else', 'do', 'try', 'const', 'noexcept', 'override', 'final', 'mutable',
                'return', 'co_return', 'co_yield')
_WORD = re.compile(r'(?:template\s+)?~?\w+')
_NAME = re.compile(r'(?:::)?\w+')
_GROUP_END = {'(': ')', '[': ']', '{': '}'}


def _skip_space(code, k):
    while k < len(code) and code[k].isspace():
        k += 1
    return k


def _group_end(code, k):
    """The offset after the bracket group that opens at code[k]."""
    depth = 0
    for i in range(k, len(code)):
        if code[i] in '([{':
            depth += 1
        elif code[i] in ')]}':
            depth -= 1
            if depth == 0:
                return i + 1
    return len(code)


def _template_end(code, k):
    """The offset after template arguments opening at code[k] (`<`), or None when the `<`
    is a comparison: the arguments must close before `;`, `{`, `}`, `&&` or `||`, and be
    followed by `(`, `{` or `::`."""
    depth = 0
    i = k
    while i < len(code):
        c = code[i]
        if c in ';{}' or code.startswith(('&&', '||'), i):
            return None
        if c in '([':
            i = _group_end(code, i)
            continue
        depth += c == '<'
        depth -= c == '>'
        i += 1
        if depth == 0:
            j = _skip_space(code, i)
            return i if code.startswith(('(', '{', '::'), j) else None
    return None


def _operand_end(code, k):
    """The offset after the operand of a `co_await` that ends at `k`: prefix `*` and `&`, a
    name or a bracket group, then calls, subscripts, braces, template arguments and
    member accesses."""
    i = _skip_space(code, k)
    while i < len(code) and code[i] in '*&' and not code.startswith('&&', i):
        i = _skip_space(code, i + 1)
    if code.startswith('co_await', i):
        return _operand_end(code, i + len('co_await'))
    if i < len(code) and code[i] in '([':
        i = _group_end(code, i)
    else:
        m = _NAME.match(code, i)
        i = m.end() if m else i
    while True:
        j = _skip_space(code, i)
        if j < len(code) and code[j] in '([{':
            i = _group_end(code, j)
        elif code.startswith(('::', '->'), j) or code.startswith('.', j):
            j = _skip_space(code, j + (1 if code[j] == '.' else 2))
            m = _WORD.match(code, j)
            i = m.end() if m else j
        elif code.startswith('<', j) and _template_end(code, j):
            i = _template_end(code, j)
        else:
            return i


def _awaited_name(text):
    """`handshake_ended()` for `https_app::handshake_ended(ts)`: the last name of the
    operand, with its groups emptied."""
    out, depth = [], 0
    for c in text:
        if c in '([{':
            if depth == 0:
                out.append(c)
            depth += 1
        elif c in ')]}':
            depth -= 1
            if depth == 0:
                out.append(c)
        elif depth == 0:
            out.append(c)
    text = ''.join(out)
    while re.search(r'<[^<>]*>', text):  # template arguments
        text = re.sub(r'<[^<>]*>', '', text)
    names = re.findall(r'\w+(?:\(\)|\[\]|\{\})*', text)
    return names[-1] if names else '?'


def _opener(code, k):
    """The offset of the innermost bracket left open before `k`, or -1."""
    depth = 0
    for i in range(k - 1, -1, -1):
        c = code[i]
        if c in ')]}':
            depth += 1
        elif c in '([{':
            if depth == 0:
                return i
            depth -= 1
    return -1


def _word_before(code, k):
    m = re.search(r'(\w+)\s*$', code[max(0, k - 40):k])
    return m.group(1) if m else ''


def _kind(code, k):
    """What the bracket at `k` opens: 'head' (an if, while, for, switch or catch
    condition), 'block' (a statement block or lambda body), 'list' (call arguments, a
    braced initializer, a subscript) or 'group' (a parenthesized expression)."""
    j = k - 1
    while j >= 0 and code[j].isspace():
        j -= 1
    last = code[j] if j >= 0 else ''
    word = _word_before(code, k)
    if code[k] == '(':
        if word in _HEAD_WORDS:
            return 'head'
        return 'list' if (last.isalnum() or last in '_)]>') and word not in _BLOCK_WORDS \
            else 'group'
    if code[k] == '[':
        return 'list'
    if word in _BLOCK_WORDS[:7] or last in '){};:]' or last == '':
        return 'block'
    return 'list'


def _after_await(code, q):
    """The operator (`&&`, `||`, `?:`, `comma`) of an operand that follows, in the same
    full-expression, the await whose operand ends at `q`; None when there is none."""
    group = _opener(code, q)
    kind = _kind(code, group) if group >= 0 else 'block'
    in_args = False  # past an argument comma: the rest of this list is unsequenced
    i = q
    while i < len(code):
        c = code[i]
        if c in '([' or (c == '{' and kind != 'block' and _kind(code, i) == 'list'):
            i = _group_end(code, i)
            continue
        if c in ';{}' and kind in ('block', 'head') or c == '{':
            return None
        if c in ')]}':
            if kind == 'head':
                return None
            group = _opener(code, group)  # the group around the one this closes
            kind = _kind(code, group) if group >= 0 else 'block'
            in_args = False
        elif c == ';':
            return None
        elif not in_args:
            for op in ('&&', '||', '?'):
                if code.startswith(op, i):
                    return '?:' if op == '?' else op
            if c == ',':
                if kind == 'list':
                    in_args = True
                else:
                    return 'comma'
        i += 1
    return None


def _loop_condition(code, p):
    """(start, end) of the loop condition holding the await at `p` (a `while` or `do`
    condition, or a `for` loop's second clause), or None."""
    k = p
    while True:
        k = _opener(code, k)
        if k < 0 or code[k] == '{' and _kind(code, k) == 'block':
            return None
        if code[k] == '(' and _kind(code, k) == 'head':
            break
    word = _word_before(code, k)
    end = _group_end(code, k) - 1
    if word == 'while':
        return k + 1, end
    if word != 'for':
        return None
    cuts, i = [], k + 1
    while i < end:
        if code[i] in '([{':
            i = _group_end(code, i)
            continue
        if code[i] == ';':
            cuts.append(i)
        i += 1
    if len(cuts) == 2 and cuts[0] < p < cuts[1]:
        return cuts[0] + 1, cuts[1]
    return None


def _before_await(code, p):
    """What stands before the await at `p` in its statement and makes it wrong: the `&&`,
    `||` or `?:` of a `co_return`, or the `?:` of an `if` condition, which GCC awaits
    whatever they say; 'range' for the range of a `for`; or None."""
    head = code[max(code.rfind(c, 0, p) for c in ';{}') + 1:p]
    while re.search(r'\([^()]*\)', head):  # closed groups hold no operand before the await
        head = re.sub(r'\([^()]*\)', '', head)
    if re.search(r'\bfor\s*\([^:]*(?:::[^:]*)*:(?!:)', head):
        return 'range'
    if re.search(r'\bco_return\b', head):
        ops = re.findall(r'&&|\|\||\?', head[head.rfind('co_return'):])
    else:
        m = re.search(r'\bif\s*\((.*)', head, re.S)
        ops = re.findall(r'\?', m.group(1)) if m and not re.search(
            r'[^=!<>]=[^=]', m.group(1)) else []
    return ops[-1].replace('?', '?:') if ops else None


def check_await_operand(path, src, decls):
    code = src.code
    out, loops = [], set()
    for m in _AWAIT.finditer(code):
        q = _operand_end(code, m.end())
        name = _awaited_name(code[m.end():q])
        line = src.line_of(m.start())
        cond = _loop_condition(code, m.start())
        if cond is not None:
            rest = code[cond[0]:cond[1]]
            for a in reversed(list(_AWAIT.finditer(rest))):
                rest = rest[:a.start()] + ' ' * (_operand_end(rest, a.end()) - a.start()) + \
                    rest[_operand_end(rest, a.end()):]
            op = '&&' if '&&' in rest else '||' if '||' in rest else None
            if op and cond not in loops:
                loops.add(cond)
                out.append((line, 'loop: co_await %s beside %s' % (name, op),
                            'a loop condition awaits `%s` beside `%s`: GCC awaits every '
                            'operand' % (name, op)))
            continue
        op = _after_await(code, q)
        if op:
            out.append((line, 'co_await %s then %s' % (name, op),
                        'an operand after `co_await %s` joined by %s: GCC builds its objects '
                        'before the await' % (name, op)))
        op = _before_await(code, m.start())
        if op == 'range':
            out.append((line, 'for: co_await %s' % name,
                        '`co_await %s` is the range of a `for`: on Linux what the task holds '
                        'lives as long as the loop, on Windows it does not' % name))
        elif op:
            out.append((line, '%s then co_await %s' % (op, name),
                        '`co_await %s` after %s: GCC awaits it whatever comes before' %
                        (name, op)))
    return out


# ---- running -----------------------------------------------------------------------------

DECL_CHECKS = {'header-comment': check_header_comment, 'type-comment': check_type_comment,
               'stranded-comment': check_stranded, 'short-name': check_short_name,
               'out-name': check_out_name, 'heavy-include': check_heavy_include,
               'value-call': check_value_call,
               'noreturn-nothrow': check_noreturn_nothrow,
               'fixed-pool': check_fixed_pool, 'any-panic': check_any_panic,
               'await-operand': check_await_operand}
PUBLIC_HEADER_ONLY = ('header-comment', 'type-comment')
INCLUDE_HEADER_ONLY = ('heavy-include',)


def is_source(path):
    return path.startswith(SOURCE_DIRS) and path.endswith(CXX_SUFFIXES)


def is_cmake(path):
    return os.path.basename(path) == 'CMakeLists.txt' or path.endswith('.cmake')


def scan(path, text, checks=CHECKS, src=None):
    """{check: [(line, item, message)]} for one file (relative path, its text; `src` its
    cxx.Source when the caller has it). `size` and `header-bodies` are measured by hold(),
    against their numbers."""
    found = {}
    if path.endswith(CXX_SUFFIXES) and src is None:
        src = cxx.Source(text)
    if 'history' in checks:
        found['history'] = check_history(path, src, text)
    if 'find-python' in checks and is_cmake(path):
        found['find-python'] = check_find_python(path, text)
    if src is None:
        return found
    for c in checks:
        if c in DECL_CHECKS and (c not in PUBLIC_HEADER_ONLY or is_public_header(path)) and \
                (c not in INCLUDE_HEADER_ONLY or is_include_header(path)):
            found[c] = DECL_CHECKS[c](path, src, src.declarations())
    return found


def load_ratchet(path=RATCHET):
    try:
        with open(path) as f:
            return json.load(f)
    except FileNotFoundError:
        return {}


def hold(path, text, ratchet, checks=CHECKS, size_exceptions=None):
    """[(path, line, check, message)]: the failures of one file against the ratchet."""
    fails = []
    src = cxx.Source(text) if path.endswith(CXX_SUFFIXES) else None
    if 'size' in checks and path.endswith(('.cpp', '.hpp')) and path.startswith(SOURCE_DIRS):
        exceptions = size_check.load_exceptions() if size_exceptions is None \
            else size_exceptions
        for p, line, message in size_check.check_text(path, text, exceptions,
                                                      src.functions()):
            fails.append((p, line, 'size', message))
    if 'header-bodies' in checks and is_public_header(path):
        nonblank, inside = header_bodies(src)
        held = ratchet.get('header-bodies', {}).get(path)
        over = nonblank > HEADER_LINES and inside * 2 > nonblank
        if over and held is None:
            fails.append((path, 1, 'header-bodies', '%d non-blank lines, %d%% in function '
                          'bodies (over %d and half)' % (nonblank, 100 * inside // nonblank,
                                                        HEADER_LINES)))
        elif over and nonblank > held:
            fails.append((path, 1, 'header-bodies', '%d non-blank lines, grown past its '
                          'recorded %d' % (nonblank, held)))
        elif held is not None and not over:
            fails.append((path, 1, 'header-bodies', 'no longer over the limit: remove its '
                          'entry (tools/lint/source_lint.py --prune)'))
    for check, found in scan(path, text, checks, src).items():
        held = collections.Counter(ratchet.get(check, {}).get(path, ()))
        have = collections.Counter(item for _, item, _ in found)
        extra = have - held
        new = []
        for line, item, message in reversed(found):  # the last occurrences are the new ones
            if extra[item] > 0:
                extra[item] -= 1
                new.append((path, line, check, message))
        fails += new[::-1]
        for item, n in (held - have).items():
            fails.append((path, 1, check, '"%s" is fixed (%d listed); remove it from '
                          'tools/lint/ratchet.json (source_lint.py --prune)' % (item, n)))
    return sorted(fails, key=lambda f: (f[0], f[1]))


def gone(tracked, ratchet, checks=CHECKS):
    """[(path, 1, check, message)] for ratchet entries whose file is not tracked."""
    have = set(tracked)
    out = []
    for check in checks:
        if check == 'size':
            out += [(p, line, 'size', m) for p, line, m in size_check.missing(tracked)]
            continue
        for path in sorted(ratchet.get(check, {})):
            if path not in have:
                out.append((path, 1, check, 'the file is gone; remove its entries from '
                            'tools/lint/ratchet.json (source_lint.py --prune)'))
    return out


def tracked_files(root=ROOT, *options):
    """The files that git has and the lint reads; with `ls-files` options, those these choose."""
    out = subprocess.run(['git', 'ls-files', *options, '*.cpp', '*.hpp', '*.h', '*.c',
                          '*CMakeLists.txt', '*.cmake'], cwd=root, capture_output=True,
                         text=True).stdout.split()
    return [f for f in out if lintable(f)]


def lintable(path):
    return is_source(path) or (is_cmake(path) and not path.startswith('build/'))


def read(path, root=ROOT):
    with open(os.path.join(root, path), encoding='utf-8', errors='replace') as f:
        return f.read()


def _hold_files(job):
    paths, ratchet, checks = job
    return [f for p in paths for f in hold(p, read(p), ratchet, checks)]


def run(paths, checks=CHECKS, whole_tree=False, ratchet=None):
    """[(path, line, check, message)] for the files `paths` (relative to the root). Many
    files are checked in a process pool (the whole tree in seconds, not tens of them)."""
    ratchet = load_ratchet() if ratchet is None else ratchet
    paths = [p for p in paths if lintable(p) and os.path.isfile(os.path.join(ROOT, p))]
    jobs = max(1, min(8, processors.usable() // 2, processors.build_jobs()))
    if len(paths) < 50 or jobs == 1:
        fails = _hold_files((paths, ratchet, checks))
    else:
        import concurrent.futures
        chunks = [(paths[k::jobs * 4], ratchet, checks) for k in range(jobs * 4)]
        with concurrent.futures.ProcessPoolExecutor(jobs) as pool:
            fails = [f for part in pool.map(_hold_files, chunks) for f in part]
    if whole_tree:
        fails += gone(tracked_files(), ratchet, checks)
    return sorted(fails, key=lambda f: (f[0], f[1]))


def report(fails, limit=None, out=print):
    """Prints the failures (at most `limit`), then one remedy per failing check."""
    shown = fails if limit is None else fails[:limit]
    for path, line, check, message in shown:
        out('    %s:%d: [%s] %s' % (path, line, check, message))
    if limit is not None and len(fails) > limit:
        out('    (%d more: tools/lint/source_lint.py FILE ...)' % (len(fails) - limit))
    for check in CHECKS:
        if any(f[2] == check for f in fails):
            out('    remedy [%s]: %s' % (check, REMEDY[check]))


def record(checks, root=ROOT, path=RATCHET):
    """Writes today's findings of `checks` as their backlog: only for a check that has no
    entry yet (a check that lands records its backlog once; after that the list only
    shrinks)."""
    ratchet = load_ratchet(path)
    taken = [c for c in checks if ratchet.get(c) or c == 'size']
    if taken:
        print('[FAIL] %s already recorded (or held elsewhere): fix findings, never add them'
              % ', '.join(taken))
        return 1
    for check in checks:
        entries = {}
        for p in tracked_files(root):
            text = read(p, root)
            if check == 'header-bodies':
                if is_public_header(p):
                    nonblank, inside = header_bodies(cxx.Source(text))
                    if nonblank > HEADER_LINES and inside * 2 > nonblank:
                        entries[p] = nonblank
                continue
            items = [item for _, item, _ in scan(p, text, (check,)).get(check, ())]
            if items:
                entries[p] = sorted(items)
        ratchet[check] = entries
    write_ratchet(ratchet, path)
    print('[ok] %s: recorded %s' % (os.path.relpath(path, root), ', '.join(checks)))
    return 0


def record_files(files, checks, root=ROOT, path=RATCHET, out=print):
    """Sets the backlog of each of `files` for `checks` to what the checks find in it now:
    the entries a move or merge left out go back without hand-written JSON. A file with no
    finding loses its entry; header-bodies holds its line count when over the limit. Prints
    each change (tools/lint/ratchet_diff.py's lines). Moves and merges only: a new finding
    is fixed, never recorded. The one exception is a check that begins to see code it could
    not read before: what it finds in code already on main, and only that, is recorded in
    the commit that widens the check."""
    import ratchet_diff
    ratchet = load_ratchet(path)
    before = json.loads(json.dumps(ratchet))
    for p in files:
        text = read(p, root)
        found = scan(p, text, checks)
        for check in checks:
            if check == 'size':
                continue
            entries = ratchet.setdefault(check, {})
            if check == 'header-bodies':
                nonblank, inside = header_bodies(cxx.Source(text))
                over = is_public_header(p) and nonblank > HEADER_LINES and inside * 2 > nonblank
                value = nonblank if over else None
            else:
                value = sorted(item for _, item, _ in found.get(check, ())) or None
            if value is None:
                entries.pop(p, None)
            else:
                entries[p] = value
    rows = ratchet_diff.changes(before, ratchet)
    write_ratchet(ratchet, path)
    ratchet_diff.show(rows, out)
    return 0


def prune(root=ROOT, path=RATCHET, tracked=None):
    """Drops ratchet items no longer found, and lowers header-bodies counts that shrank. Refused
    while sources are untracked: the entries that a split or a move gave them would go."""
    ratchet = load_ratchet(path)
    if tracked is None:
        new = tracked_files(root, '--others', '--exclude-standard')
        if new:
            print('[FAIL] --prune: git does not have %d source(s), so their entries would be '
                  'dropped; `git add` them first: %s' % (len(new), ', '.join(new[:5])))
            return 1
        tracked = tracked_files(root)
    tracked = set(tracked)
    dropped = 0
    for check in CHECKS:
        entries = ratchet.get(check)
        if not isinstance(entries, dict) or check == 'size':
            continue
        kept = {}
        for p, held in sorted(entries.items()):
            if p not in tracked:
                dropped += len(held) if isinstance(held, list) else 1
                continue
            text = read(p, root)
            if check == 'header-bodies':
                nonblank, inside = header_bodies(cxx.Source(text))
                if nonblank > HEADER_LINES and inside * 2 > nonblank:
                    kept[p] = min(held, nonblank)
                else:
                    dropped += 1
                continue
            have = collections.Counter(item for _, item, _ in scan(p, text, (check,)).get(
                check, ()))
            items = []
            for item in held:
                if have[item] > 0:
                    have[item] -= 1
                    items.append(item)
                else:
                    dropped += 1
            if items:
                kept[p] = items
        ratchet[check] = kept
    write_ratchet(ratchet, path)
    print('[ok] %s: %d entries dropped' % (os.path.relpath(path, root), dropped))
    return 0


def write_ratchet(ratchet, path=RATCHET):
    with open(path, 'w') as f:
        f.write('{\n')
        keys = list(ratchet)
        for k, key in enumerate(keys):
            value = ratchet[key]
            f.write(' %s: ' % json.dumps(key))
            if isinstance(value, dict) and value:
                f.write('{\n')
                files = sorted(value)
                for j, p in enumerate(files):
                    f.write('  %s: %s%s\n' % (json.dumps(p), json.dumps(value[p]),
                                              ',' if j + 1 < len(files) else ''))
                f.write(' }')
            else:
                f.write(json.dumps(value))
            f.write(',\n' if k + 1 < len(keys) else '\n')
        f.write('}\n')


# ---- coverage (B9, E1) -------------------------------------------------------------------

def component_of(path):
    i = path.find('/include/')
    return path[:i] if i >= 0 else os.path.dirname(path)


def coverage(paths):
    """{component: Counter} of public header declarations: types and multi-line and
    one-line functions, each total and documented."""
    table = collections.defaultdict(collections.Counter)
    for p in paths:
        if not is_public_header(p):
            continue
        src = cxx.Source(read(p))
        row = table[component_of(p)]
        for d in src.declarations():
            if not d.public:
                continue
            if d.kind in ('type', 'concept'):
                kind = 'types'
            elif d.kind == 'function' and not re.search(r'=\s*(?:default|delete)\s*$', d.text):
                kind = 'functions' if d.last > d.line else 'one-line'
            else:
                continue
            row[kind] += 1
            row[kind + ' documented'] += documented(src, d)
    return table


def print_coverage(table, needle=''):
    def share(row, kind):
        return row[kind + ' documented'] / row[kind] if row[kind] else 1.0

    print('%-44s %16s %16s %16s' % ('component', 'types', 'functions', 'one-line'))
    total = collections.Counter()
    for comp, row in sorted(table.items(), key=lambda kv: (share(kv[1], 'functions'), kv[0])):
        total.update(row)
        if needle in comp:
            print('%-44s %s' % (comp, ' '.join(
                '%7d/%-5d%3d%%' % (row[k + ' documented'], row[k], 100 * share(row, k))
                for k in ('types', 'functions', 'one-line'))))
    print('%-44s %s' % ('all', ' '.join('%7d/%-5d%3d%%' % (
        total[k + ' documented'], total[k], 100 * share(total, k))
        for k in ('types', 'functions', 'one-line'))))


def main(argv):
    if '--help' in argv or '-h' in argv:
        print(__doc__)
        return 0
    checks = CHECKS
    if '--checks' in argv:
        i = argv.index('--checks')
        if i + 1 == len(argv):
            print('[FAIL] --checks needs names; the checks: ' + ', '.join(CHECKS))
            return 2
        checks = tuple(argv[i + 1].split(','))
        unknown = [c for c in checks if c not in CHECKS]
        if unknown:
            print('[FAIL] unknown check %s; the checks: %s' % (', '.join(unknown),
                                                              ', '.join(CHECKS)))
            return 2
        argv = argv[:i] + argv[i + 2:]
    # The mode leads; an option anywhere else would be taken for a file, or ignored.
    modes = ('--prune', '--record', '--coverage', '--all')
    mode, rest = (argv[0], argv[1:]) if argv[:1] and argv[0] in modes else ('', argv)
    wrong = [a for a in rest if a.startswith('-')]
    if mode in ('--prune', '--all'):
        wrong = rest  # neither takes a file
    if wrong:
        print('[FAIL] unexpected argument %s%s (source_lint.py --help)' % (
            ' '.join(wrong), ' after ' + mode if mode else ''))
        return 2
    if argv[:1] == ['--prune']:
        return prune()
    if argv[:1] == ['--record'] and len(argv) > 1:
        return record_files(argv[1:], checks)
    if argv[:1] == ['--record']:
        return record(checks if checks != CHECKS else ())
    if argv[:1] == ['--coverage']:
        print_coverage(coverage(tracked_files()), argv[1] if len(argv) > 1 else '')
        return 0
    whole = argv[:1] == ['--all']
    paths = tracked_files() if whole else argv
    fails = run(paths, checks, whole)
    if fails:
        print('[FAIL] source checks: %d failures in %d files' % (
            len(fails), len({f[0] for f in fails})))
        report(fails, None if whole else 40)
        return 1
    print('[ok] source checks (%d files)' % len(paths))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
