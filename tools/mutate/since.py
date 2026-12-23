"""What `--since REV` reads: the files changed since REV, and the files an entry's oracle is
made of (reasons.py decides from them which old entries run). An old entry can turn
survivor when its code or its test changes (one was caught only by a hand-written
`--match`; plan find/move self-review). Changes are read against the merge base of REV and
HEAD, in the working tree (uncommitted and untracked files count), so the commits REV
gained after this branch left it are not taken for this branch's changes."""
import fnmatch
import glob
import io
import os
import shlex
import subprocess
import tokenize

from .units import C_FAMILY, strip_comments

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


def without_comments(path, text):
    """`text` (the file `path`'s) without its comments and blank lines, with trailing space
    dropped, for a C, C++ or Python file; None for any other kind, or a Python file that
    does not tokenize (every change to it counts)."""
    if path.endswith(C_FAMILY):
        code = strip_comments(text)
    elif path.endswith('.py'):
        try:
            toks = [t for t in tokenize.generate_tokens(io.StringIO(text).readline)
                    if t.type not in (tokenize.COMMENT, tokenize.NL)]
            code = tokenize.untokenize((t.type, t.string) for t in toks)
        except (tokenize.TokenError, IndentationError, SyntaxError):
            return None
    else:
        return None
    return '\n'.join(l.rstrip() for l in code.splitlines() if l.strip())


def text_at(rev, root):
    """old_text(path) of reasons.Change: the file's text at the merge base of `rev` and HEAD,
    None when it did not exist there."""
    base = git_lines(['merge-base', rev, 'HEAD'], root)
    return text_at_commit(base[0] if base else rev, root)


def text_at_commit(base, root):
    def old_text(path):
        p = subprocess.run(['git', 'show', '%s:%s' % (base, path)], cwd=root,
                           capture_output=True, text=True, errors='replace')
        return p.stdout if p.returncode == 0 else None
    return old_text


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


CHECK_PY = ('tools/check.py', './tools/check.py')


def check_py_tests(words):
    """([(test names, preset or None)] of each `tools/check.py test NAME[,NAME]` among
    `words` (a command's words, `&&` and `;` kept as words), the indices of the words they
    used). Its other options' values (`-p` aside) and filters are not inputs."""
    calls, used = [], set()
    i = 0
    while i < len(words):
        if words[i] in CHECK_PY and i + 1 < len(words) and words[i + 1] == 'test':
            names, preset, j = None, None, i + 2
            used |= {i, i + 1}
            while j < len(words) and words[j] not in ('&&', '||', ';', '|'):
                w = words[j]
                used.add(j)
                if w in ('-p', '--preset') and j + 1 < len(words):
                    preset = words[j + 1]
                    used.add(j + 1)
                    j += 2
                    continue
                if w.startswith('--preset='):
                    preset = w.split('=', 1)[1]
                elif names is None and not w.startswith('-'):
                    names = [n for n in w.split(',') if n]
                j += 1
            calls.append((names or [], preset))
            i = j
            continue
        i += 1
    return calls, used


def cmd_words(cmd):
    """A command's words, `&&`, `;` and `|` kept as words."""
    try:
        lexer = shlex.shlex(cmd, posix=True, punctuation_chars=';&|')
        lexer.whitespace_split = True
        return list(lexer)
    except ValueError:
        return cmd.split()


def runs_test(m, names):
    """Whether the entry's oracle is one of `names`: a test of its "test" list, one that a
    `tools/check.py test NAME[,NAME]` in its "cmd" runs, or a word of its "cmd" (a unittest
    file; a glob there, `tools/tests/test_x_*.py`, matches the files it names)."""
    if not m.get('cmd'):
        return any(n in names for n in (m.get('test') or '').split(','))
    words = cmd_words(m['cmd'])
    calls, used = check_py_tests(words)
    if any(n in names for tests, _ in calls for n in tests):
        return True
    return any(fnmatch.fnmatchcase(n, w) for k, w in enumerate(words) if k not in used
               for n in names)


def oracle_inputs(m, root, tests, dirs_of=None):
    """(files, directories, whole directories) whose change changes the entry's oracle. A
    "cmd" oracle: the files its words name (globs expanded), except that a `tools/check.py
    test NAME[,NAME]` in it stands for the named tests, as a "test" entry's would (the 133
    QEMU entries of one batch were selected because tools/check.py changed). A "test": each
    test's executable's sources, as tools/cmake_tests.py reads them (`tests(preset)`), and
    the directories holding them; for a test it cannot map (a script, a QEMU runner), the
    directory whose CMake files add it (`dirs_of(preset)`), every file in it counting, else
    the tests/ directory of the entry's component."""
    files, dirs, trees = set(), set(), set()

    def add_tests(names, preset):
        known = tests(preset) if tests else None
        where = dirs_of(preset) if dirs_of else None
        for name in names:
            sources = known.get(name) if known else None
            if sources:
                for s in sources:
                    files.add(relative(s, root))
                    dirs.add(os.path.dirname(relative(s, root)))
                continue
            if where and where.get(name):
                trees.add(relative(where[name], root))
                continue
            fallback = component_tests_dir(relative(m['file'], root), root)
            if fallback:
                dirs.add(fallback)
    if m.get('cmd'):
        words = cmd_words(m['cmd'])
        calls, used = check_py_tests(words)
        for names, preset in calls:
            add_tests(names, preset or m.get('preset') or 'linux-gcc')
        for k, w in enumerate(words):
            if '/' in w and k not in used:
                files |= {relative(p, root) for p in glob.glob(os.path.join(root, w))}
        return files, dirs, trees
    add_tests([n for n in m.get('test', '').split(',') if n], m.get('preset') or 'linux-gcc')
    return files, dirs, trees


def tracked(root):
    return git_lines(['ls-files'], root) or []
