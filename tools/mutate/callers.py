"""Who calls the function that a surviving mutant changed: a survivor is a missing input until every
caller was looked at, and the question is which of them no test came through (B93).

By name alone: of two functions with one name it gives the callers of both, and it does not see a
call through a pointer, a macro, an operator or an initializer outside of any function. Calls in
tests are left out."""
import os
import re
import subprocess

from . import units

MOST = 12  # calls that are listed; a name with more is an ordinary word
OF_TESTS = re.compile(r'(?:^|/)(?:tests|testing|fuzz)/')
# The directory of a file's component, or of its tools.
COMPONENT = re.compile(r'(?:libraries/[^/]+/|hal/(?:linux|windows)/|[^/]+/)?(?:[^/]+/)?')


def last_part(name):
    return re.split(r'::|\.', name)[-1]


def function_at(found, line):
    """The name of the function in the units.Units `found` that has `line`, or None."""
    return next((key[0] for first, last, key in found.where if first <= line <= last), None) \
        if found else None


def changed_line(text, old, new):
    """The line of `text` in which the mutant that makes `old` to `new` differs first."""
    same = len(os.path.commonprefix([old, new]))
    return text.count('\n', 0, text.index(old) + min(same, len(old.rstrip()) - 1)) + 1


def callers(root, name, python):
    """[(file, line, the function that calls)] of the functions called `name`, in Python files or
    in those of C++; None when git cannot search."""
    word = last_part(name)
    p = subprocess.run(
        ['git', 'grep', '-nI', '-E', r'\b%s *(<[^;]*>)? *\(' % re.escape(word), '--',
         *(['*.py'] if python else ['*' + ext for ext in units.C_FAMILY])],
        cwd=root, capture_output=True, text=True, errors='replace')
    if p.returncode > 1:
        return None
    out, files = [], {}
    for hit in p.stdout.splitlines():
        path, line, _ = hit.split(':', 2)
        if OF_TESTS.search(path):
            continue
        if path not in files:
            with open(os.path.join(root, path), encoding='utf-8', errors='replace') as f:
                files[path] = units.split(path, f.read())
        inside = function_at(files[path], int(line))
        # Not its definition or a call of itself; outside of a function C++ declares it.
        if last_part(inside or '') != word and (inside or python):
            out.append((path, int(line), inside or 'the file itself'))
    return out


def told(m, root, rel, text):
    """The lines for the survivor `m` of the file `rel`, whose text without the mutant is `text`;
    none for a mutant outside of any function."""
    name = function_at(units.split(rel, text), changed_line(text, m['from'], m['to']))
    found = callers(root, name, rel.endswith('.py')) if name else None
    if found is None:
        return []
    if not found:
        return ['callers of %s: none by its name outside of the tests' % name]
    more = ''
    if len(found) > MOST:
        near = [hit for hit in found if hit[0].startswith(COMPONENT.match(rel)[0])]
        if not 0 < len(near) <= MOST:
            return ['callers of %s: %d calls of that name in %d files, too many to list' % (
                name, len(found), len({path for path, _, _ in found}))]
        more = ' (and %d calls of that name in other components)' % (len(found) - len(near))
        found = near
    return ['callers of %s, by its name; through which did no test come?%s' % (name, more)] + [
        '  %s:%d in %s' % hit for hit in found]
