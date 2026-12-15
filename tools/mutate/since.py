"""`--since REV`: the entries of a spec whose verdict may differ from the one they had at
REV. That is an entry added since REV, and an old entry whose mutated file, or whose
oracle's sources, changed since REV: an old entry can turn survivor when its code or its
test changes (an old entry turned survivor was caught only by a hand-written `--match`;
plan find/move self-review). Changes are read against the merge base of REV and HEAD, in
the working tree (uncommitted and untracked files count), so the commits REV gained after
this branch left it are not taken for this branch's changes."""
import glob
import os
import shlex
import subprocess

from . import spec as specs

# A change to one of these beside a test's sources is a change to that test only when the
# file is one of its sources; any other file there (a model header, a fixture) may be
# included by it.
SOURCE_EXTENSIONS = ('.cpp', '.cc', '.c')


def git_lines(args, root):
    p = subprocess.run(['git'] + args, cwd=root, capture_output=True, text=True)
    return p.stdout.splitlines() if p.returncode == 0 else None


def changed_files(rev, root):
    """The paths (relative to `root`) changed in the working tree since the merge base of
    `rev` and HEAD, untracked files included."""
    base = git_lines(['merge-base', rev, 'HEAD'], root)
    base = base[0] if base else rev
    changed = set(git_lines(['diff', '--name-only', base, '--'], root) or [])
    changed |= set(git_lines(['ls-files', '--others', '--exclude-standard'], root) or [])
    return changed


def relative(path, root):
    return os.path.relpath(os.path.abspath(os.path.join(root, path)), root)


def component_tests_dir(rel, root):
    """The tests/ directory of the nearest directory above `rel` that has a CMakeLists.txt
    and a tests/ directory (the component the file belongs to), or None."""
    d = os.path.dirname(rel)
    while d:
        if (os.path.isfile(os.path.join(root, d, 'CMakeLists.txt'))
                and os.path.isdir(os.path.join(root, d, 'tests'))):
            return os.path.join(d, 'tests')
        d = os.path.dirname(d)
    return None


def oracle_inputs(m, root, tests):
    """(files, directories) whose change changes the entry's oracle. A "cmd" oracle: the
    files its words name (globs expanded). A "test": each test's executable's sources, as
    tools/cmake_tests.py reads them (`tests(preset)`), and the directories holding them;
    for a test it cannot map (a script, a QEMU runner, a preset it cannot read), the tests/
    directory of the entry's component."""
    files, dirs = set(), set()
    if m.get('cmd'):
        try:
            words = shlex.split(m['cmd'])
        except ValueError:
            words = m['cmd'].split()
        for w in words:
            if '/' in w:
                files |= {relative(p, root) for p in glob.glob(os.path.join(root, w))}
        return files, dirs
    known = tests(m.get('preset') or 'linux-gcc') if tests else None
    for name in [n for n in m.get('test', '').split(',') if n]:
        sources = known.get(name) if known else None
        if sources:
            for s in sources:
                files.add(relative(s, root))
                dirs.add(os.path.dirname(relative(s, root)))
            continue
        fallback = component_tests_dir(relative(m['file'], root), root)
        if fallback:
            dirs.add(fallback)
    return files, dirs


def touched(m, changed, root, tests):
    """Whether the entry's mutated file, or an input of its oracle, is in `changed`."""
    if relative(m['file'], root) in changed:
        return True
    files, dirs = oracle_inputs(m, root, tests)
    for c in changed:
        if c in files:
            return True
        if not c.endswith(SOURCE_EXTENSIONS) and any(
                c.startswith(d + '/') for d in dirs):
            return True
    return False


def select_since(spec, entries, rev, root, tests, changed):
    """(the entries added since `rev`, the old entries `touched` by `changed`)."""
    added = specs.entries_since(spec, entries, rev, root)
    old = [m for m in entries if m not in added and touched(m, changed, root, tests)]
    return added, old
