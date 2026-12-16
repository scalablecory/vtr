#!/usr/bin/env python3
"""Rewraps a paragraph of prose to the line limit: a Python docstring or `#` comment
block, a C or C++ `//` comment block, or a Markdown paragraph or list item.

  tools/lint/rewrap.py FILE LINE [LINE...]   rewrap the paragraphs holding these lines
  tools/lint/rewrap.py --check FILE...       list the paragraphs with a line over the
                                             limit that a rewrap shortens (exit 1)
  tools/lint/rewrap.py --fix FILE...         rewrap every paragraph --check lists
  --width N                                  the limit instead of the file kind's

The limit: 100 for Python (`tools/lint/py_lint.py`'s LIMIT) and C or C++ (`.clang-format`'s
ColumnLimit), 90 for Markdown, which no check bounds but the tree wraps at (nearly every
prose line of the plan, the rules and the READMEs is at most 90 characters).

A paragraph is filled greedily, keeping its first line's indentation and list marker
(`- `, `1. `, `- [ ] `) and its continuation lines' indentation. A backticked span is
never broken, nor a word longer than the limit (its line stays long). No line is made to
start with what would read as a list marker, heading, quote or table row, so a second
run changes nothing. Paragraphs end at a blank line, a list item, a change of
indentation or comment marker, and the end of the comment, docstring or block. Never
touched: code, a comment after code, an indented block in a comment or docstring (a
usage table, an example), a doctest, `noqa`/`NOLINT`/`clang-format` lines, and in
Markdown fenced code, tables, headings, quotes, HTML and YAML front matter.
"""
import argparse
import ast
import io
import os
import re
import sys
import tokenize

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CXX = ('.c', '.cc', '.cpp', '.cxx', '.h', '.hh', '.hpp', '.hxx', '.ipp')
MARKDOWN_WIDTH = 90
MARKER = re.compile(r'(?:[-*+]|\d+[.)])(?: \[[ xX]\])? +')
DIRECTIVE = re.compile(r'(?:noqa|NOLINT|clang-format|IWYU|pragma|type:|fmt:|-\*-)')
NOT_PROSE_MD = re.compile(r'\s*(?:#|\||>|<|\[[^\]]+\]:|([-*_])(?:\s*\1){2,}\s*$)')
FENCE = re.compile(r'\s*(`{3,}|~{3,})')


def limit_of(path, root=ROOT):
    """The line limit the project's linters hold `path`'s kind of file to."""
    if path.endswith('.md'):
        return MARKDOWN_WIDTH
    if path.endswith(CXX):
        name, pattern = '.clang-format', r'^ColumnLimit:\s*(\d+)'
    else:
        name, pattern = os.path.join('tools', 'lint', 'py_lint.py'), r'^LIMIT = (\d+)'
    with open(os.path.join(root, name), encoding='utf-8') as f:
        return int(re.search(pattern, f.read(), re.M).group(1))


class Paragraph:
    """Lines `start`..`end` (0-based, inclusive): the first line's `lead` (indentation,
    comment marker, list marker), the continuation lines' `rest`, the prose `text`
    joined, and a `suffix` the last line keeps (a docstring's closing quotes)."""

    def __init__(self, start, end, lead, rest, text, suffix=''):
        self.start, self.end = start, end
        self.lead, self.rest, self.text, self.suffix = lead, rest, text, suffix


def atoms(text):
    """The words of `text`, a backticked span (which may hold spaces) as one."""
    out, run = [], 0
    for word in text.split():
        joined = run != 0
        for m in re.finditer(r'`+', word):
            if run == 0:
                run = len(m.group())
            elif len(m.group()) == run:
                run = 0
        if joined:
            out[-1] += ' ' + word
        else:
            out.append(word)
    return out


def unsafe_start(atom):
    """Whether a line starting with `atom` would read as something other than prose."""
    return bool(re.fullmatch(r'[-*+]|\d+[.)]|#{1,6}', atom)) or atom.startswith(
        ('>', '|', '```', '~~~'))


def break_before(line, a):
    """The words that go to a new line when `a` does not fit after `line` (which loses
    them), or None when every choice would start a line with a marker."""
    moved = [a]
    while unsafe_start(moved[0]) and len(line) > 1:
        moved.insert(0, line.pop())
    if unsafe_start(moved[0]):
        line.extend(moved[:-1])
        return None
    return moved


def fill(p, width):
    """The lines of `p` filled greedily to `width`."""
    lines = [[]]
    for a in atoms(p.text):
        cur = lines[-1]
        lead = p.lead if len(lines) == 1 else p.rest
        if cur and len(lead) + len(' '.join(cur + [a])) > width:
            moved = break_before(cur, a)
            if moved is None:
                cur.append(a)  # nowhere better: the line stays long
            else:
                lines.append(moved)
        else:
            cur.append(a)
    last = lines[-1]
    lead = p.lead if len(lines) == 1 else p.rest
    if p.suffix and len(last) > 1 and len(lead + ' '.join(last) + p.suffix) > width:
        a = last.pop()
        moved = break_before(last, a)
        if moved is None:
            last.append(a)
        else:
            lines.append(moved)
    out = [(p.lead if i == 0 else p.rest) + ' '.join(w) for i, w in enumerate(lines)]
    out[-1] += p.suffix
    return out


def split_paragraphs(rows, indented_ok=lambda i: False):
    """Paragraphs of `rows`, one per line of the file: (lead, text, continuation lead),
    or None for a line that is no prose. A paragraph's lines share the continuation lead
    and the text's indentation."""
    out, i = [], 0
    while i < len(rows):
        if rows[i] is None or not rows[i][1].strip():
            i += 1
            continue
        lead, text, cont = rows[i]
        indent = len(text) - len(text.lstrip(' '))
        m = MARKER.match(text, indent)
        if not m and indent and not indented_ok(i):
            i += 1  # an indented block: a table, an example
            continue
        body = m.end() if m else indent
        rest, parts, j = cont + ' ' * body, [text[body:]], i + 1
        while j < len(rows) and rows[j] is not None:
            nlead, ntext, _ = rows[j]
            stripped = ntext.lstrip(' ')
            if (nlead != cont or not stripped or len(ntext) - len(stripped) != body
                    or MARKER.match(stripped)):
                break
            rest = nlead + ntext[:body]
            parts.append(stripped)
            j += 1
        out.append(Paragraph(i, j - 1, lead + text[:body], rest, ' '.join(parts)))
        i = j
    return out


def comment_row(line, marker):
    """(lead, text, lead) of a line that is a `marker` comment alone, or None."""
    m = re.match(r'(\s*%s ?)(.*)$' % marker, line)
    if not m or DIRECTIVE.match(m.group(2).lstrip()):
        return None
    return m.group(1), m.group(2).rstrip(), m.group(1)


def python_paragraphs(lines, source):
    rows = [None] * len(lines)
    suffix_at = {}
    tree = ast.parse(source)
    for node in ast.walk(tree):
        if (isinstance(node, (ast.Module, ast.ClassDef, ast.FunctionDef,
                              ast.AsyncFunctionDef)) and node.body
                and isinstance(node.body[0], ast.Expr)
                and isinstance(node.body[0].value, ast.Constant)
                and isinstance(node.body[0].value.value, str)):
            d = node.body[0]
            docstring_rows(lines, d.lineno - 1, d.end_lineno - 1, rows, suffix_at)
    for t in tokenize.generate_tokens(io.StringIO(source).readline):
        n = t.start[0] - 1
        # comment_row takes a comment alone on its line, not one after code.
        if t.type == tokenize.COMMENT and not (n == 0 and lines[0].startswith('#!')):
            rows[n] = comment_row(lines[n], '#')
    out = split_paragraphs(rows)
    for p in out:
        p.suffix = suffix_at.get(p.end, '')
    return out


def docstring_rows(lines, first, last, rows, suffix_at):
    m = re.match(r'(\s*)[rRuU]?("""|\'\'\')', lines[first])
    if not m:
        return
    base, quote = m.group(1), m.group(2)
    for i in range(first, last + 1):
        line = lines[i]
        if i == first:
            lead, text = line[:m.end()], line[m.end():]
        elif line[:len(base)].strip():
            continue
        else:
            lead, text = line[:len(base)], line[len(base):]
        if i == last:
            if not text.rstrip().endswith(quote):
                continue
            text = text.rstrip()[:-len(quote)]
            suffix_at[i] = quote
        if text.lstrip().startswith('>>>'):
            continue
        rows[i] = (lead, text.rstrip(), base)


def cxx_comment_lines(lines):
    """The indices of the lines that are a `//` comment alone, outside a block comment
    and a raw string."""
    out, state = [], None  # None, '*/', or a raw string's closing ')delim"'
    for n, line in enumerate(lines):
        i = 0
        if state is None and line.lstrip().startswith('//'):
            out.append(n)
            continue
        while i < len(line):
            if state is not None:
                k = line.find(state, i)
                if k < 0:
                    break
                i, state = k + len(state), None
                continue
            raw = re.compile(r'R"([^ ()\\]{0,16})\(').match(line, i)
            if raw and (i == 0 or not (line[i - 1].isalnum() or line[i - 1] == '_')):
                state, i = ')%s"' % raw.group(1), raw.end()
            elif line.startswith('/*', i):
                state, i = '*/', i + 2
            elif line.startswith('//', i):
                break
            elif line[i] == '"' or (line[i] == "'" and not (i and line[i - 1].isalnum())):
                q, i = line[i], i + 1
                while i < len(line) and line[i] != q:
                    i += 2 if line[i] == '\\' else 1
                i += 1
            else:
                i += 1
    return out


def cxx_paragraphs(lines):
    rows = [None] * len(lines)
    for n in cxx_comment_lines(lines):
        rows[n] = comment_row(lines[n], r'//[/!]?')
    return split_paragraphs(rows)


def markdown_paragraphs(lines):
    rows, fence, in_list = [None] * len(lines), None, set()
    front = lines[:1] == ['---']
    listed = False
    for n, line in enumerate(lines):
        if front:
            front = not (n and line == '---')
            continue
        f = FENCE.match(line)
        if fence:
            if f and f.group(1)[0] == fence[0] and len(f.group(1)) >= len(fence):
                fence = None
            continue
        if f:
            fence = f.group(1)
            continue
        if not line.strip():
            continue
        if NOT_PROSE_MD.match(line) or line.endswith('  '):
            listed = False
            continue
        stripped = line.lstrip(' ')
        if MARKER.match(stripped):
            listed = True
        elif len(line) == len(stripped):
            listed = False
        elif listed:
            in_list.add(n)
        rows[n] = ('', line.rstrip(), '')
    return split_paragraphs(rows, lambda i: i in in_list)


def paragraphs(path, text):
    """The paragraphs of `path`'s prose, its content `text`."""
    lines = text.split('\n')
    if path.endswith('.md'):
        return markdown_paragraphs(lines)
    if path.endswith(CXX):
        return cxx_paragraphs(lines)
    return python_paragraphs(lines, text)


def rewrap(path, text, targets, width):
    """(new text, [(paragraph, its new lines)] changed) with the paragraphs holding the
    0-based lines `targets` rewrapped; raises ValueError naming a line in none."""
    lines = text.split('\n')
    found, holding = {}, {}
    for p in paragraphs(path, text):
        holding.update((n, p) for n in range(p.start, p.end + 1))
    for t in targets:
        if t not in holding:
            raise ValueError('%s:%d: not in a paragraph of prose (a comment, docstring or '
                             'Markdown paragraph)' % (path, t + 1))
        found[holding[t].start] = holding[t]
    changed = []
    for start in sorted(found, reverse=True):
        p = found[start]
        new = fill(p, width)
        if new != lines[p.start:p.end + 1]:
            lines[p.start:p.end + 1] = new
            changed.append((p, new))
    return '\n'.join(lines), changed[::-1]


def overlong(path, text, width):
    """The paragraphs with a line over `width` that a rewrap shortens."""
    lines = text.split('\n')
    out = []
    for p in paragraphs(path, text):
        old = lines[p.start:p.end + 1]
        new = fill(p, width)
        if max(map(len, old)) > width and max(map(len, new)) < max(map(len, old)):
            out.append(p)
    return out


def main(argv=None, root=ROOT):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('args', nargs='+', metavar='FILE [LINE...] | FILE...')
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--fix', action='store_true')
    ap.add_argument('--width', type=int)
    a = ap.parse_args(argv)
    if a.check and a.fix:
        ap.error('--check or --fix, not both')
    if a.check or a.fix:
        files = a.args
    else:
        if len(a.args) < 2 or not all(w.isdigit() and int(w) > 0 for w in a.args[1:]):
            ap.error('give FILE LINE [LINE...] (lines from 1), or --check or --fix FILE...')
        files, a.lines = a.args[:1], [int(w) for w in a.args[1:]]
    status = 0
    for path in files:
        width = a.width or limit_of(path, root)
        with open(path, encoding='utf-8') as f:
            text = f.read()
        try:
            if a.check or a.fix:
                found = overlong(path, text, width)
                targets = [p.start for p in found]
            else:
                targets = [n - 1 for n in a.lines]
            if a.check:
                for p in found:
                    print('%s:%d-%d: a line over %d characters' % (path, p.start + 1,
                                                                    p.end + 1, width))
                status |= bool(found)
                continue
            new, changed = rewrap(path, text, targets, width)
        except (ValueError, SyntaxError) as e:
            print('rewrap: %s' % e, file=sys.stderr)
            status = 1
            continue
        if changed:
            with open(path, 'w', encoding='utf-8') as f:
                f.write(new)
        for p, lines in changed:
            print('%s:%d-%d: rewrapped to %d line(s)' % (path, p.start + 1, p.end + 1,
                                                         len(lines)))
        if not changed and not a.fix:
            print('%s: already wrapped' % path)
    return status


if __name__ == '__main__':
    sys.exit(main())
