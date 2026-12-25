"""A ratchet file in conflict, for `tools/merge.py start`: two branches that each fixed findings
took entries out of lines that stand side by side, which git cannot merge. The entries that both
sides kept are the answer. A side that wrote anything else into the same lines, or a list that
one side changed in another way than by taking items out, is a hand's."""
import json

from plan import resolve

PATHS = ('tools/lint/ratchet.json', 'tools/check-release/ratchet.json')


class Unsettled(Exception):
    pass


def kept(base, ours, theirs):
    """The merge of three values as json has them. What one side alone changed is that side's;
    where both changed something, both may only have removed from it. Unsettled otherwise."""
    if ours == theirs or theirs == base:
        return ours
    if ours == base:
        return theirs
    if all(isinstance(v, dict) for v in (base, ours, theirs)):
        out = {}
        for key in [*ours, *(k for k in theirs if k not in ours)]:
            if key in ours and key in theirs:
                if key not in base and ours[key] != theirs[key]:
                    raise Unsettled(key)
                value = kept(base.get(key), ours[key], theirs[key])
                if value != [] or [] in (ours[key], theirs[key]):  # what the two emptied goes
                    out[key] = value
            elif key not in base:
                out[key] = ours.get(key, theirs.get(key))
            elif {**ours, **theirs}[key] != base[key] and not removed_from(
                    base[key], {**ours, **theirs}[key]):
                raise Unsettled(key)  # taken out here, rewritten there
        return out
    if all(isinstance(v, list) for v in (base, ours, theirs)) and removed_from(
            base, ours) and removed_from(base, theirs):
        return in_both(ours, theirs)
    raise Unsettled(str(ours)[:60])


def removed_from(base, value):
    """Whether the list `value` is `base` without some of its items."""
    if not isinstance(base, list) or not isinstance(value, list):
        return False
    rest = iter(base)
    return all(item in rest for item in value)


def in_both(ours, theirs):
    """`ours` without the items that `theirs` lacks, a repeated one as often as in the side
    that has fewer. (Two sides that each fixed another of two equal findings leave one entry too
    many; the check of the sources then names it.)"""
    left, out = list(theirs), []
    for item in ours:
        if item in left:
            left.remove(item)
            out.append(item)
    return out


def entry(line):
    """(key, value) of a line that is one whole entry of an object, or None."""
    try:
        got = json.loads('{' + line.strip().rstrip(',') + '}')
    except ValueError:
        return None
    return next(iter(got.items())) if len(got) == 1 else None


def hunk(ours, theirs):
    """The lines of a conflict: those of `ours`, without the entries that `theirs` lacks."""
    other = dict(filter(None, map(entry, theirs)))
    out = []
    for line in ours:
        e = entry(line)
        if e is None or other.get(e[0]) == e[1]:
            out.append(line)
        elif isinstance(e[1], list) and isinstance(other.get(e[0]), list):
            both = in_both(e[1], other[e[0]])
            if both:
                indent = line[:len(line) - len(line.lstrip())]
                out.append('%s%s: %s,' % (indent, json.dumps(e[0]), json.dumps(both)))
    return out


def commas(lines):
    """`lines` with a comma after each entry but the last of its object."""
    out = list(lines)
    at = [i for i, line in enumerate(out) if line.strip()]
    for i, after in zip(at, at[1:]):
        line, following = out[i].rstrip(), out[after].lstrip()
        if following[0] in '}]':
            out[i] = line.removesuffix(',')
        elif following[0] == '"' and line[-1] in ']}"':
            out[i] = line + ','
    return out


def settled(text, base, ours, theirs):
    """`text`, a ratchet file with conflict markers, as both sides have it, or None when it needs
    a hand. The other three are the file's text at the merge base and on each side. The lines are
    git's and ours; the result is compared with the merge of the three as values."""
    try:
        want = kept(*(json.loads(t) for t in (base, ours, theirs)))
        lines = text.split('\n')
        out, k = [], 0
        for a, b in resolve.hunks(lines):
            middle = next(i for i in range(a, b) if lines[i].startswith('======='))
            out += lines[k:a] + hunk(lines[a + 1:middle], lines[middle + 1:b])
            k = b + 1
        result = '\n'.join(commas(out + lines[k:]))
        return result if json.loads(result) == want else None
    except (Unsettled, ValueError, StopIteration):
        return None
