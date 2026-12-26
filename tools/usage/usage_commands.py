"""Whether the commands in a document's `sh` blocks can be typed as they stand: each script of this
repository exists and can be run, tools/run.py takes the application, the host and the options,
and the tests and components that tools/check.py and tools/ci.sh are given exist. Nothing is
run."""
import contextlib
import io
import os
import re
import shlex
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import run as run_tool  # noqa: E402

BLOCK = re.compile(r'^```sh\n(.*?)^```$', re.M | re.S)


def commands(text):
    """(line, [words]) of each command in the `sh` blocks of `text`, comments left out."""
    for m in BLOCK.finditer(text):
        first = text.count('\n', 0, m.start(1)) + 1
        for i, line in enumerate(m.group(1).replace('\\\n', '  \n').splitlines()):
            try:
                words = shlex.split(line, comments=True)
            except ValueError:
                words = line.split()
            if words:
                yield first + i, words


def problems(text, root, components=(), tests=()):
    """One line for each command of `text` that names something that is not there. `components`
    and `tests` are the names of those; without any, they are not looked up."""
    out = []
    for line, words in commands(text):
        script = words[0].removeprefix('./')
        if not script.startswith('tools/'):
            continue
        path = os.path.join(root, script)
        if not os.path.isfile(path):
            out.append('line %d: there is no %s' % (line, script))
            continue
        if not os.access(path, os.X_OK):
            out.append('line %d: %s cannot be run: it is not executable' % (line, script))
        out += ['line %d: %s' % (line, p) for p in arguments(script, words[1:], root, components,
                                                             tests)]
    return out


def arguments(script, words, root, components, tests):
    if script == 'tools/run.py':
        err = io.StringIO()
        try:
            with contextlib.redirect_stderr(err), contextlib.redirect_stdout(err):
                run_tool.parse_args(words, run_tool.load_apps(os.path.join(root,
                                                                           'tools/run_apps.json')))
        except SystemExit as e:
            if e.code:
                return [err.getvalue().strip().splitlines()[-1]]
        return []
    known, kind = {('tools/check.py', 'test'): (tests, 'test'),
                   ('tools/check.py', 'gate'): (components, 'component'),
                   ('tools/ci.sh', 'inner'): (components, 'component')}.get(
                       (script, words[0] if words else ''), ((), ''))
    # The names come right after the command; an option before them ends the look.
    given = words[1].split(',') if known and len(words) > 1 and words[1][0] != '-' else []
    return ['there is no %s %s' % (kind, n) for n in given if n not in known]
