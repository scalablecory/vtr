"""S-expressions as KiCad writes them: parse to nested lists, print back.

Atoms are kept as `Sym` (bare words and numbers, printed as written) or `str` (quoted
strings). Lists are Python lists whose first element is usually a `Sym` head.
"""

from __future__ import annotations


class Sym(str):
    """A bare atom (a keyword or a number), printed without quotes."""

    __slots__ = ()


def parse(text: str):
    """Parse one S-expression (a whole KiCad file) into nested lists."""
    pos = 0
    n = len(text)
    stack: list[list] = []
    result = None
    while pos < n:
        c = text[pos]
        if c in " \t\r\n":
            pos += 1
        elif c == "(":
            stack.append([])
            pos += 1
        elif c == ")":
            done = stack.pop()
            pos += 1
            if stack:
                stack[-1].append(done)
            else:
                result = done
        elif c == '"':
            pos += 1
            out = []
            while True:
                d = text[pos]
                if d == "\\":
                    nxt = text[pos + 1]
                    out.append({"n": "\n", "t": "\t", '"': '"', "\\": "\\"}.get(nxt, nxt))
                    pos += 2
                elif d == '"':
                    pos += 1
                    break
                else:
                    out.append(d)
                    pos += 1
            stack[-1].append("".join(out))
        else:
            start = pos
            while pos < n and text[pos] not in ' \t\r\n()"':
                pos += 1
            stack[-1].append(Sym(text[start:pos]))
    if result is None:
        raise ValueError("no S-expression found")
    return result


def _atom(a) -> str:
    if isinstance(a, Sym):
        return str(a)
    if isinstance(a, bool):
        return "yes" if a else "no"
    if isinstance(a, int):
        return str(a)
    if isinstance(a, float):
        s = f"{a:.4f}".rstrip("0").rstrip(".")
        return "0" if s in ("-0", "") else s
    s = str(a).replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")
    return f'"{s}"'


def dumps(e, indent: int = 0) -> str:
    """Print in KiCad's style: one list per line, tabs, short lists of atoms inline."""
    if not isinstance(e, list):
        return _atom(e)
    pad = "\t" * indent
    if all(not isinstance(x, list) for x in e):
        return pad + "(" + " ".join(_atom(x) for x in e) + ")"
    head = []
    i = 0
    while i < len(e) and not isinstance(e[i], list):
        head.append(_atom(e[i]))
        i += 1
    lines = [pad + "(" + " ".join(head)]
    for x in e[i:]:
        if isinstance(x, list):
            lines.append(dumps(x, indent + 1))
        else:
            lines.append("\t" * (indent + 1) + _atom(x))
    lines.append(pad + ")")
    return "\n".join(lines)


def head(e) -> str | None:
    return str(e[0]) if isinstance(e, list) and e and isinstance(e[0], Sym) else None


def find(e, name: str):
    """The first child list whose head is `name`, or None."""
    for x in e:
        if head(x) == name:
            return x
    return None


def find_all(e, name: str):
    return [x for x in e if head(x) == name]


def S(*items):
    """Build a list, turning leading str keywords into Sym."""
    out = []
    for k, it in enumerate(items):
        if k == 0 and isinstance(it, str) and not isinstance(it, Sym):
            out.append(Sym(it))
        else:
            out.append(it)
    return out
