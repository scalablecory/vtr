"""The commands that a CMake file only gained and that touch nothing it had: a new test, target or
image, with the `if` or `foreach` around it, what describes it and the variables it sets.

A block counts when every command of it is of a kind listed here and names only what the old
text does not. Anything else stays a change: a condition around an old command, a flag of an
old test, `find_package`, a variable of CMake's own or one the old text reads. A name that ends
in a variable (`parse_refused_${n}`) is new when its beginning is; one that begins with a
variable may be any."""
import difflib
import re

OPENS = {'if': 'endif', 'foreach': 'endforeach'}
BRANCHES = ('elseif', 'else')
# Commands about what their first argument names, or the one after NAME, TEST or TARGET.
DESCRIBES = re.compile(r'(?:_?vtr_(?:test|fuzz|example|benchmark|app|build_target|trace_names|'
                       r'\w+_(?:test|image|effect))|add_(?:test|executable|library|custom_target|'
                       r'dependencies)|set_(?:tests|target)_properties|set_property|target_\w+)$')
# Commands that set variables, of this tree's lower-case names.
SETS = ('set', 'list', 'string', 'math', 'get_target_property')
VARIABLE = re.compile(r'[a-z_]\w*$')


def is_new(name, had):
    """Whether `name` can be nothing in the text `had`."""
    literal = name.split('$', 1)[0]
    return bool(literal) and literal not in had


def touches_nothing(command, had):
    name, words = command
    if name in OPENS or name in OPENS.values() or name in BRANCHES:
        return True
    if DESCRIBES.match(name):
        if words[:1] in (('NAME',), ('TEST',), ('TARGET',)):
            words = words[1:]
        elif name == 'set_property':
            return False
        # A new test may set up the fixture of an old one.
        return bool(words) and is_new(words[0], had) and not (
            name in ('set_tests_properties', 'set_property')
            and {'FIXTURES_SETUP', 'FIXTURES_CLEANUP'} & set(words))
    if name == 'file':
        return words[:1] == ('GENERATE',)
    if name in SETS:
        if name == 'set' and not VARIABLE.match(words[0] if words else ''):
            return False
        # Any word of a variable's form may be the one that is set.
        return all(is_new(w, had) for w in words if VARIABLE.match(w))
    return False


def blocks(commands):
    """[(begin, end)] of each command outside every `if` and `foreach`, or of the whole block;
    None when one of them is not closed there, or not opened."""
    out, stack, begin = [], [], 0
    for i, (name, _) in enumerate(commands):
        if name in OPENS:
            stack.append(OPENS[name])
        elif name in OPENS.values():
            if not stack or stack.pop() != name:
                return None
        elif name in BRANCHES and not stack:
            return None
        if not stack:
            out.append((begin, i + 1))
            begin = i + 1
    return None if stack else out


def aligned(new, j1, j2):
    """The place of an insertion [j1, j2) of `new` at which it is whole blocks, among those that
    a comparison cannot tell apart (of `endif()` and `endif()`), with the blocks."""
    places = [(j1, j2)]
    a, b = j1, j2
    while a and new[a - 1] == new[b - 1]:
        a, b = a - 1, b - 1
        places.append((a, b))
    a, b = j1, j2
    while b < len(new) and new[a] == new[b]:
        a, b = a + 1, b + 1
        places.append((a, b))
    for a, b in places:
        found = blocks(new[a:b])
        if found is not None:
            return a, found
    return j1, []


def without_added(old, new):
    """(`new`, [(command, words)], without the blocks it gained over `old` that touch nothing;
    the words of those blocks, for a test elsewhere that runs a target they define)."""
    had = '\n'.join(w for _, words in old for w in words)
    drop = set()
    for tag, _, _, j1, j2 in difflib.SequenceMatcher(None, old, new, False).get_opcodes():
        if tag == 'insert':
            at, found = aligned(new, j1, j2)
            for a, b in found:
                if all(touches_nothing(c, had) for c in new[at + a:at + b]):
                    drop.update(range(at + a, at + b))
    return ([c for i, c in enumerate(new) if i not in drop],
            {w for i in drop if DESCRIBES.match(new[i][0]) for w in new[i][1][:2]})
