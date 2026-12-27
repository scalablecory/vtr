"""`footprint.py diff --symbols --by-function`: what each function takes in two builds, a
coroutine's pieces as one line, and what the pieces of one kind take in all.

A compiler makes several functions of a coroutine: the one that is called (it makes the frame:
`start`), the one that runs its body, and one or two that destroy the frame (`clean-up`). nm names
them after the coroutine: Clang `f(int) (.resume)`, `(.destroy)` and `(.cleanup)`; GCC `(.actor)`
and `(.destroy)`, with the coroutine's own name inside that of its frame. The name without such an
ending is the start when the binary has one of the others; else the function is no coroutine.

Tests: tools/tests/test_footprint_by_function.py; mutations:
tools/tests/footprint_mutations.json."""
import collections
import re

ENDINGS = re.compile(r'^(.*?)((?: \(\.[\w.]+\))+)$')
PIECE = {'resume': 'body', 'actor': 'body', 'destroy': 'clean-up', 'cleanup': 'clean-up'}
FRAME = re.compile(r'::_Z\w+\.Frame\*\)$')
KINDS = {'body': 'coroutine bodies', 'start': 'coroutine starts', 'clean-up': 'coroutine clean-ups',
         'code': 'other functions', 'data': 'data with a name'}


def coroutine_of(name):
    """The coroutine that GCC's `f(f(int)::_Z1fi.Frame*)` is a piece of, `f(int)`; another name as
    it is."""
    end = FRAME.search(name)
    if not end:
        return name
    depth, k = 0, len(name) - 1
    while k > 0:
        depth += {')': 1, '(': -1}.get(name[k], 0)
        if depth == 0:
            break
        k -= 1
    return name[k + 1:end.start()]


def piece(name):
    """(the function that the symbol belongs to, 'body', 'clean-up' or None): other endings, as of
    a part that is rarely run, leave the symbol with its function."""
    ending = ENDINGS.match(name)
    if not ending:
        return name, None
    kinds = [PIECE[w] for w in re.findall(r'\(\.(\w+)', ending.group(2)) if w in PIECE]
    return coroutine_of(ending.group(1)), kinds[0] if kinds else None


def functions(syms, code):
    """{function: {kind of KINDS: bytes}} of [(name, size)]; `code` holds the names that nm calls
    code."""
    found = collections.defaultdict(collections.Counter)
    for name, size in syms:
        if name in code:
            function, kind = piece(name)
            found[function][kind or 'code'] += size
        else:
            found[name]['data'] += size
    for kinds in found.values():
        if ('body' in kinds or 'clean-up' in kinds) and 'code' in kinds:
            kinds['start'] = kinds.pop('code')
    return found


def folded(found, fold, ignore=None, match=None):
    """The same with template arguments folded away, so that the instances of one template add up;
    names that `ignore` finds left out, and those that `match` does not."""
    out = collections.defaultdict(collections.Counter)
    for name, kinds in found.items():
        if not (ignore and re.search(ignore, name) or match and not re.search(match, name)):
            out[fold(name)].update(kinds)
    return out


def show(before, after, top=20, out=print, show_all=False):
    """Prints two results of folded(): the bytes of each kind, then the `top` functions that changed
    the most. Returns every function that changed: [(change, before, after, name)]."""
    rows = []
    for name in before.keys() | after.keys():
        b, a = before.get(name, {}), after.get(name, {})
        if b != a:
            sb, sa = sum(b.values()), sum(a.values())
            rows.append((sa - sb, sb, sa, name))
    rows.sort(key=lambda r: (-abs(r[0]), r[3]))
    for kind, called in {**KINDS, None: 'all'}.items():
        b, a = (sum(sum(k.values()) if kind is None else k[kind] for k in side.values())
                for side in (before, after))
        out('%+8d %8d -> %-8d %s' % (a - b, b, a, called))
    out('%d of %d functions and data differ:' % (len(rows), len(before.keys() | after.keys())))
    shown = rows if show_all else [r for r in rows if r[0]]
    for change, sb, sa, name in shown[:top]:
        b, a = before.get(name, {}), after.get(name, {})
        pieces = [k for k in ('body', 'start', 'clean-up') if k in b or k in a]
        out('%+8d %8d -> %-8d %s%s' % (change, sb, sa, name[:150], ' [%s]' % ', '.join(
            '%s %+d' % (k, a.get(k, 0) - b.get(k, 0)) for k in pieces) if pieces else ''))
    if len(shown) > top:
        out('(%d more; --top N)' % (len(shown) - top))
    if len(shown) < len(rows):
        out('(%d whose bytes only moved not listed; --all lists them)' % (len(rows) - len(shown)))
    return rows
