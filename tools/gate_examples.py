"""`check.py gate NAME --only lint,release,careless,examples`: the short gate of a component of
which the branch changed only examples and guides. A whole gate tests such a component on three
compilers; once six of eight were in one that was stopped after 29 minutes, and lint, release and
those examples on linux-asan took 4.

The step `examples` runs the tests of the changed examples on linux-asan, those that it does not
have (a cost that a program prints, by compiler) on linux-gcc and linux-clang, and what only Windows
builds on windows-clang. It refuses a component of which more than that changed."""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cmake_tests  # noqa: E402
import gate_reach  # noqa: E402
import merge_base  # noqa: E402
import preset_reach  # noqa: E402

STEP = 'examples'
SHORT = 'lint,release,careless,' + STEP
FIRST, OWN, LAST = 'linux-asan', ('linux-gcc', 'linux-clang'), 'windows-clang'
EXAMPLE = re.compile(r'^[ \t]*vtr_example\([^()]*(?:\([^()]*\)[^()]*)*\)[ \t]*\n?', re.M)


def read(root, path):
    try:
        with open(os.path.join(root, path), encoding='utf-8') as f:
            return f.read()
    except OSError:
        return ''


def was(root, base, path):
    p = subprocess.run(['git', 'show', '%s:%s' % (base, path)], cwd=root, capture_output=True,
                       text=True, check=False)
    return p.stdout if p.returncode == 0 else ''


def only_examples(old, new):
    """Whether two texts of a CMakeLists.txt differ in nothing but their vtr_example calls, blank
    lines and comments."""
    def rest(text):
        text = EXAMPLE.sub('', re.sub(r'^[ \t]*#.*\n?', '', text, flags=re.M))
        return [line for line in text.splitlines() if line.strip()]
    return rest(old) == rest(new)


def mine(cdir, changed):
    """The changed files of the component in `cdir` that are no document and no mutation spec."""
    return [f for f in gate_reach.under(gate_reach.code(changed), cdir)
            if not f.endswith('.md')]


def beyond(root, cdir, changed, base):
    """Those of `mine` that are no example either: with one, the short gate is not enough."""
    lists = cdir + '/CMakeLists.txt'
    return [f for f in mine(cdir, changed) if not f.startswith(cdir + '/examples/') and not (
        f == lists and only_examples(was(root, base, f), read(root, f)))]


def short(root, dirs, changed, base):
    """The components of `dirs`, {name: directory}, that the short gate is for: some of its
    examples changed or its guide, and nothing beyond them."""
    if changed is None:
        return []
    return [n for n, d in dirs.items() if (mine(d, changed) or d + '/USAGE.md' in changed) and
            not beyond(root, d, changed, base)]


def tests(root, dirs, changed):
    """[(preset, the tests to run there)] for the changed examples of the components in `dirs`,
    their directories, and {preset: why its tests are not known}. An example that no test is known
    to use (a module that a driver imports) brings those of all the component's examples."""
    files = {f for d in dirs for f in mine(d, changed) if f.startswith(d + '/examples/')}
    found, unknown = {}, {}
    for preset in (FIRST, *OWN, LAST) if files else ():
        try:
            found[preset] = cmake_tests.interpret(preset, root)
        except (cmake_tests.Unsupported, OSError, ValueError, KeyError, IndexError) as e:
            unknown[preset] = str(e)[:160]
    tracked = subprocess.run(['git', 'ls-files', '-co', '--exclude-standard', '-z', '--',
                              *(d + '/examples' for d in dirs)], cwd=root, capture_output=True,
                             text=True, check=True).stdout.split('\0') if files else []
    ask = set(files)
    for f in files:
        if not any(preset_reach.reached(it, preset_reach.users(root, tracked, {f}))
                   for it in found.values()):
            ask.update(g for g in tracked if g.startswith(f[:f.index('/examples/') + 10]))
    ask = preset_reach.users(root, tracked, ask)
    names = {preset: preset_reach.reached(it, ask) for preset, it in found.items()}
    first = set(names.get(FIRST, ()))
    hosted = first.union(*(names.get(p, ()) for p in OWN))
    out = [(FIRST, names.get(FIRST, []))]
    out += [(p, [t for t in names.get(p, ()) if t not in first]) for p in OWN]
    out += [(LAST, [t for t in names.get(LAST, ()) if t not in hosted])]
    return [(p, some) for p, some in out if some], unknown


def note(names):
    return '[note] only examples and guides of %s changed: what they need is tools/check.py gate ' \
           '%s --only %s' % (gate_reach.list_some(names), ','.join(names), SHORT)


def base(root):
    return merge_base.with_main(root)[0]
