"""`check.py list`: the names of components, ctest tests, test cases and headers, so that
nobody guesses them. What a preset or a component is stays check.py's, called as
`check.NAME` so that a test can replace it there."""
import json
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check  # noqa: E402  its functions, read when `list` runs (it imports this module)
import cmake_tests  # noqa: E402  test names without a configure
import component_users  # noqa: E402  the compositions' tests that a component is in
import gate  # noqa: E402  the presets that a gate tests beside linux-gcc


def test_cases(path):
    """(line, name) of every TEST_CASE in `path`; a name clang-format wrapped onto several
    string literals is joined, as the compiler joins it."""
    return cmake_tests.case_names(open(os.path.join(check.ROOT, path), errors='replace').read())


def list_test_names(preset):
    """(names, note) of the preset's ctest tests, without configuring: ctest's own list when
    build/<preset> was configured from this checkout and no CMake file changed since, else
    the CMake files read by tools/cmake_tests.py (a fresh worktree waited minutes for a
    configure here; review 2026-12-11-navigability, finding 3). `note` says where the names
    came from, or None."""
    here = check.configured_here(preset)
    if here and not check.manifest_is_old(preset):
        return check.test_names(preset), None
    try:
        return cmake_tests.test_names(preset, check.ROOT), (
            'test names read from the CMake files: ' + (
                'one changed since build/%s was configured' if here else
                'build/%s is not configured here') % preset)
    except (cmake_tests.Unsupported, OSError, ValueError, KeyError, IndexError) as e:
        return [], ('test names need a configure here (tools/cmake_tests.py: %s); run '
                    'cmake --preset %s' % (str(e)[:160], preset))


def test_marks(preset):
    """{test: '  (builds ...)'} of the preset's tests that build more than a program: an
    image, or, naming no target, the whole tree. Empty when it is not configured here."""
    build_dir = os.path.join(check.ROOT, 'build', preset)
    if not check.configured_here(preset):
        return {}
    p = subprocess.run(['ctest', '--preset', preset, '--show-only=json-v1'], cwd=check.ROOT,
                       capture_output=True, text=True)
    marks = {}
    for t in json.loads(p.stdout).get('tests', []) if p.returncode == 0 else []:
        props = {q['name']: q.get('value') for q in t.get('properties', [])}
        command = t.get('command', [])
        # Without a command the executable is not built yet: a program (ctest_file_command).
        if command and check.test_build_targets(command, props, build_dir) is None:
            marks[t['name']] = '  (builds the whole tree: it names no target)'
        elif any(a.startswith(build_dir) and a.endswith(('.img', '.efi', '.elf'))
                 for a in command):
            marks[t['name']] = '  (builds an image)'
    return marks


def exact_match(kind, name, text):
    """--exact: whether `text` (a component, test, header path or case name) is `name`'s
    own, not one that merely contains it (`sd` is not gpsdo's or mdns_sd's):
      comp    the component's name is `name`
      test    the test is `name` or starts with `name_` (sd_test, sd_fuzz_replay), a `-` of
              `name` being a `_` there (async_io_stream_test)
      header  a directory of its path is `name` (include/vtr/sd/...) or its stem is
      case    the case name starts with `name:` (the `sd: ...` convention)"""
    if kind == 'comp':
        return text == name
    if kind == 'test':
        name, text = name.replace('-', '_'), text.replace('-', '_')
        return text == name or text.startswith(name + '_')
    if kind == 'header':
        parts = text.split('/')
        return name in parts[:-1] or os.path.splitext(parts[-1])[0] == name
    return text.startswith(name + ':')


def dirs_of_tests(preset):
    """cmake_tests.test_dirs, or {} when it cannot read the CMake files."""
    try:
        return cmake_tests.test_dirs(preset, check.ROOT)
    except (cmake_tests.Unsupported, OSError, ValueError, KeyError, IndexError):
        return {}


def below(path, cdir):
    return path == cdir or path.startswith(cdir + '/')


def presets_with(found):
    """`; on PRESET: A, B` for each preset with a test name for which `found(name, the
    directory that adds it)` holds, as the CMake files say. One hosted preset stands for
    the others, which have the same tests or fewer (3 s in all)."""
    out = []
    for p in ('linux-gcc', *gate.OTHER_PRESETS):
        names = [n for n, d in dirs_of_tests(p).items() if found(n, d)]
        if names:
            out.append('; on %s: %s' % (p, ', '.join(names[:3]) +
                                        (', ...' if len(names) > 3 else '')))
    return ''.join(out)


def cmd_list_tests(what, preset):
    """`list --tests`: on one line, separated by commas, the preset's tests of the component
    `what`, or added in the directory `what` or below it, or whose name the regular
    expression `what` finds. What else there is to say goes to stderr."""
    path = os.path.relpath(os.path.abspath(what), check.ROOT)
    cdir = check.component_dir(what) or (
        path if os.path.isdir(os.path.join(check.ROOT, path)) else None)
    if cdir:
        def found(name, directory):
            return below(directory, cdir)
    else:
        try:
            rx = re.compile(what)
        except re.error as e:
            print('list: --tests %r is no component, directory or regular expression: %s'
                  % (what, e), file=sys.stderr)
            return 2

        def found(name, directory):
            return rx.search(name)
    names, note = list_test_names(preset)
    if note:
        print('(%s)' % note, file=sys.stderr)
    dirs = dirs_of_tests(preset) if cdir else {}
    names = [n for n in names if found(n, dirs.get(n, ''))]
    if not names:
        print('no test of %s matches %r%s' % (preset, what, presets_with(found)),
              file=sys.stderr)
        return 1
    print(','.join(names))
    return 0


def cmd_list(args):
    """Names, so nobody guesses them: components (directory, include path, namespace),
    ctest tests, test cases and headers containing SUBSTR (with --exact, SUBSTR's own:
    exact_match, and the tests the component SUBSTR adds). Never configures."""
    if args.preset not in check.preset_names():
        print('list: no preset %r; there are: %s' % (args.preset, ', '.join(
            check.preset_names())), file=sys.stderr)
        return check.DID_NOT_RUN
    kinds = [o for o in ('tests', 'users') if getattr(args, o, None)]
    if len(kinds) + bool(args.substr) > 1:
        print('list: one at a time, and nothing beside it: %s' % ', '.join(
            ([args.substr] if args.substr else []) + [
                '--%s %s' % (o, getattr(args, o)) for o in kinds]), file=sys.stderr)
        return check.DID_NOT_RUN
    if getattr(args, 'tests', None):
        return cmd_list_tests(args.tests, args.preset)
    if getattr(args, 'users', None):
        directory = check.component_dir(args.users)
        if not directory:
            print('list: --users: no component %r' % args.users, file=sys.stderr)
            return 2
        return component_users.show(args.users, directory, check.ROOT)
    sub = (args.substr or '').lower()
    exact = getattr(args, 'exact', False) and sub
    shown = 0
    hidden = {}
    its_dir = check.component_dir(sub) if exact else None
    dirs = dirs_of_tests(args.preset) if its_dir else {}

    def hit(kind, *texts):
        if exact:
            return exact_match(kind, sub, texts[0].lower()) or \
                kind == 'test' and texts[0] in dirs and below(dirs[texts[0]], its_dir)
        return any(sub in t.lower() for t in texts)

    def out(kind, text):
        nonlocal shown
        if shown < args.limit:
            print('%-6s %s' % (kind, text))
        else:
            hidden[kind] = hidden.get(kind, 0) + 1
        shown += 1

    for name, cdir, incs, ns in check.components():
        if hit('comp', name, cdir):
            out('comp', '%s  %s  target vtr::%s  include %s  namespace %s' % (
                name, cdir, name, ', '.join('vtr/%s/' % i for i in incs) or '-', ns))
    names, note = list_test_names(args.preset)
    marks = test_marks(args.preset)
    for n in names:
        if hit('test', n):
            out('test', n + marks.get(n, ''))
    files = subprocess.run(['git', 'ls-files', '*.cpp', '*.hpp'], cwd=check.ROOT,
                           capture_output=True, text=True).stdout.split()
    for f in files:
        if f.endswith('.hpp') and '/include/' in f and hit('header', f):
            out('header', f)
    if sub:
        for f in files:
            if '/tests/' not in f and '/web-app/sim' not in f:
                continue
            for i, name in test_cases(f):
                if hit('case', name):
                    out('case', '%s:%d "%s"' % (f, i, name))
    if shown > args.limit:
        print('(%d more: %s; narrow SUBSTR or raise --limit)' % (
            shown - args.limit, ', '.join('%d %s' % (n, kind) for kind, n in hidden.items())))
    if note:
        print('(%s)' % note)
    if shown == 0:
        print('nothing matches %r%s' % (
            args.substr, presets_with(lambda name, _: hit('test', name))))
    return 0 if shown else 1
