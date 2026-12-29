"""`check.py gate`: every new-library gate for one component or several, in one call. The checks
before its tests, `check.py precheck` too, are tools/gate_checks.py's, and what a gate may leave
out is tools/gate_reach.py's; the builds, the lint and the lookups are check.py's, called as
`check.NAME` so that a test can replace them there."""
import argparse
import contextlib
import functools
import glob
import os
import re
import shlex
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check  # noqa: E402  its functions, read when a gate runs (it imports this module)
import cmake_tests  # noqa: E402  the CMake files' DEPS, without a configure
import ctest_out  # noqa: E402  the tests that ctest lists as failed
import failures  # noqa: E402  what failed, for the last line
import gate_checks  # noqa: E402  the checks that need no test, and what Windows has not run
import gate_examples  # noqa: E402  the short gate where only examples and guides changed
import gate_price  # noqa: E402  what the gate would cost
import gate_progress  # noqa: E402  a line per step, the steps that did not run, the times
import gate_reach  # noqa: E402  what a gate leaves out, and why
import gate_record  # noqa: E402  the steps that passed on these files, and their times
import gate_watch  # noqa: E402  what takes too long, while it runs
import known_skips  # noqa: E402  the tests that this machine cannot run
import memory_use  # noqa: E402  a run's peak resident size, kills for memory
import merge_base  # noqa: E402  the commit a branch left main at
import named_files  # noqa: E402  which components name a file of another
import own_tests  # noqa: E402  which tests are a component's
import registry  # noqa: E402  cmake/registry.json
import warm  # noqa: E402  builds a gate's presets side by side (it imports this module)
from browser import browser  # noqa: E402  the headless browser of page tests
from ci import deps_passed  # noqa: E402  a pass of `ci.sh deps` at this very tree
from mutate import proven  # noqa: E402  the content of the tree's files
from mutate import unproven  # noqa: E402  the branch's mutation entries that never ran

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

GATE_STEPS = ('lint', 'deps', 'tests', 'release', 'standalone', 'consumer', 'models', 'sizes',
              'users', 'careless', 'probe')
# The presets that the two freestanding probes (gate_checks.PROBES) are built on.
PROBE_PRESETS = ('kvm-x86_64', 'qemu-aarch64', 'qemu-aarch64-kernel', 'qemu-cortex-m',
                 'qemu-riscv32')


def gate_steps(only):
    """The gate's steps to run: every one, or those `only` names (comma-separated). Raises
    ValueError naming a step it does not know. `early`, for the commits of an open batch, stands
    for `precheck`'s checks, the changed examples as a careless reader runs them, and the standalone
    step; `examples` (tools/gate_examples.py) is no step of the whole gate, whose tests hold what it
    runs."""
    if not only:
        return set(GATE_STEPS)
    steps = {s for s in only.split(',') if s}
    unknown = sorted(steps - set(GATE_STEPS) - {'early', gate_examples.STEP})
    if unknown or not steps:
        raise ValueError('unknown gate step %s (the steps: %s, early, %s)' % (
            ', '.join(unknown) or repr(only), ', '.join(GATE_STEPS), gate_examples.STEP))
    if steps >= {'tests', gate_examples.STEP}:
        raise ValueError('tests and %s: the first holds what the second runs' % gate_examples.STEP)
    return steps - {'early'} | {'precheck', 'standalone', 'careless'} if 'early' in steps else \
        steps


def cmake_lists(top):
    """The CMakeLists.txt below `top`, but in no `build` or `.git`. It follows no link, which can
    lead back to the tree that it lies in."""
    for where, below, files in os.walk(top):
        below[:] = [name for name in below if name not in ('build', '.git')]
        if 'CMakeLists.txt' in files:
            yield os.path.join(where, 'CMakeLists.txt')


def cmake_dep_names(cdir, root=ROOT):
    """The component names `cdir`'s CMake files name in a DEPS list or a vtr_require."""
    names = set()
    for path in cmake_lists(os.path.join(root, cdir)):
        try:
            with open(path, encoding='utf-8') as f:
                cmds = cmake_tests.parse(f.read(), path)
        except (OSError, UnicodeDecodeError, cmake_tests.Unsupported):
            continue
        for cmd, args, _ in cmds:
            words = [a.text for a in args]
            if cmd == 'vtr_require':
                names.update(words[:1])
            on = False
            for w in words:
                if w == 'DEPS':
                    on = True
                elif re.fullmatch(r'[A-Z][A-Z0-9_]*', w):
                    on = False
                elif on:
                    names.add(w.removeprefix('vtr::'))
    return names


def standalone_inputs(cdir, root=ROOT):
    """The directories whose CMake files a standalone build of `cdir` reads: the component's
    and those of every component it requires (its library's and its tests' DEPS,
    transitively)."""
    dirs, todo = set(), [cdir]
    while todo:
        d = todo.pop()
        if d in dirs:
            continue
        dirs.add(d)
        for name in cmake_dep_names(d, root):
            dep = check.component_dir(name, root)
            if dep and dep not in dirs:
                todo.append(dep)
    return dirs


def main_name():
    """The main to lint a branch against: `main` or `origin/main` (merge_base.with_main)."""
    return merge_base.with_main(ROOT)[1] or 'main'


def changed_since_main(root=ROOT):
    """The files changed in the working tree since the merge base of main and HEAD
    (merge_base.with_main; uncommitted and untracked ones included; a renamed file under both
    its names), or None when there is no main to compare with."""
    base, _ = merge_base.with_main(root)
    if base is None:
        return None
    diff = subprocess.run(['git', 'diff', '--name-only', '--no-renames', '-z', base, '--'],
                          cwd=root, capture_output=True, text=True)
    new = subprocess.run(['git', 'ls-files', '--others', '--exclude-standard', '-z'], cwd=root,
                         capture_output=True, text=True)
    if diff.returncode != 0 or new.returncode != 0:
        return None
    return {f for f in (diff.stdout + new.stdout).split('\0') if f}


def standalone_skip(name, cdir, force, root=ROOT):
    """Why the standalone step is skipped (nothing of the component's own changed, nor what
    its configure reads: gate_reach.standalone_why), or None when it runs, printing why.
    When a library it requires did change, the reason says that nothing covers the two
    together unoptimized."""
    if force:
        return None
    changed = changed_since_main(root)
    requires = standalone_inputs(cdir, root)
    why = gate_reach.standalone_why(cdir, requires, changed, root)
    if why:
        print('[note] standalone %s runs: %s' % (name, why))
        return None
    reason = ("none of its files, nor a CMake file or tool its build reads, changed since "
              "main's merge base (--standalone runs it)")
    libraries = gate_reach.changed_libraries(cdir, requires, changed)
    if libraries:
        reason += ('; %s changed: its tests did not run unoptimized against that '
                   '(`check.py test -p linux-coverage --component-set %s` does, for less)' % (
                       gate_reach.list_some(libraries), name))
    return reason


def standalone_steps(name, cdir, build_dir, own=None):
    """The standalone build's steps, (label, command) in order. `own`, the configured
    build's gate_reach.OwnWork, limits the build and the tests to the component's own;
    without it everything is built, the programs of the libraries it requires too. A
    Windows component builds with the Windows toolchain, and only its own library: the tests
    of the libraries it depends on, which a whole build includes, are written for Linux, and
    its own run in the windows-clang preset. Its tests leave out those needing a network
    namespace, QEMU, or the interop runner (the last line's own stage, decision 0221). Its
    tests compare outputs written on linux-gcc, so it turns VTR_ASYNC_FRAMES on as that
    preset does (CMakePresets.json's async-frames): a hosted build's default is off."""
    configure = ['cmake', '-S', cdir, '-B', build_dir, '-G', 'Ninja', '-DVTR_WERROR=ON',
                 '-DVTR_ASYNC_FRAMES=ON']
    if cdir.startswith('hal/windows/'):
        toolchain = os.path.join(ROOT, 'cmake', 'toolchains', 'windows-x86_64.cmake')
        return [('configure', configure + ['-DCMAKE_TOOLCHAIN_FILE=' + toolchain]),
                ('build', ['cmake', '--build', build_dir, '--target',
                           'vtr_' + name.replace('-', '_')])]
    steps = [('configure', configure + ['-DCMAKE_CXX_COMPILER=/usr/bin/g++-14'])]
    build_all = ['cmake', '--build', build_dir]
    tests = ['ctest', '--test-dir', build_dir, '--output-on-failure', '--no-tests=error', '-j8',
             '-LE', '^(netns|qemu|interop-runner)$']
    if own is None or own.targets:
        steps.append(('build', build_all + (['--target'] + own.targets if own else [])))
    if own is None or own.tests:
        steps.append(('tests', tests + (['-R', '^(%s)$' % '|'.join(
            re.escape(t) for t in own.tests)] if own else [])))
    return steps


def standalone_build(name, cdir, progress=None):
    """Configures, builds and tests the component on its own. True when all passed; a failed
    configure or build stops the gate (`progress`)."""
    progress = progress or gate_progress.Progress(keep_going=True)
    failed = 'its first failed build (standalone %s)' % name
    b = os.path.join('build', 'standalone', name)
    check.drop_foreign_cache(os.path.join(ROOT, b), os.path.join(ROOT, cdir))
    label = 'standalone %s ' + name
    (first, configure), *rest = standalone_steps(name, cdir, b)
    if not gate_script(label % first, configure):
        progress.stop(failed)
        return False
    targets, tests = [t for _, cmd in rest if '--target' in cmd
                      for t in cmd[cmd.index('--target') + 1:]] or ['all'], ()
    if cdir.startswith('hal/windows/'):
        print('[note] standalone %s: only its library is built; its tests are windows-clang\'s'
              % name)
    else:
        own = gate_reach.own_work(os.path.join(ROOT, b))
        if own is None:
            print('[note] standalone %s: ninja does not tell its own targets apart; '
                  'building all' % name)
        else:
            print('[note] standalone %s: %s' % (name, own.note()))
            rest = standalone_steps(name, cdir, b, own)[1:]
            targets, tests = own.targets, own.tests
    for step, cmd in rest:
        if not gate_script(label % step, cmd):
            if step == 'build':
                progress.stop(failed)
            return False
    progress.built['standalone'] = os.path.join(ROOT, b), targets, tests
    return True


def gate_script(label, cmd, timeout=3600):
    return tell_script(label, *run_script(label, cmd, timeout))


def run_script(label, cmd, timeout=3600):
    """(exit status, output, seconds, log) of a step's command; prints nothing."""
    log = check.log_path('gate-' + label)
    if cmd[0] == 'ctest':  # the standalone build's tests, with the settings of every other run
        st, out, secs, _ = check.run_test('standalone', cmd, log, timeout, keep=False)
    else:
        st, out, secs = check.run(cmd, log, timeout=timeout)
    return st, out, secs, log


def tell_script(label, st, out, secs, log):
    """Prints what run_script gave; whether the step passed."""
    lines = [l for l in out.splitlines()[1:] if l.strip()]
    check.report(st == 0, label, secs, check.keep_failed(log) if st else log,
                 [check.rel(l)[:300] for l in lines[-12:]])
    if st == 0:  # what a step left out is said here too
        for line in lines:
            if line.startswith(('    [skip] deps: ', '[skip] release ', 'careless: not tried',
                                '[note] users: ')):
                print(line)
    return st == 0


def gated_dirs(names):
    """{name: its directory} of components and header sets, None for a name of neither."""
    return {n: check.component_dir(n) or (registry.header_set(n) or (None,))[0]
            for n in names}


def component_of(path, root=ROOT):
    """(name, directory) of the component or header set `path` (from the root) belongs to,
    or None."""
    for name in registry.header_sets():
        directory = registry.header_set(name)[0]
        if path.startswith(directory + '/'):
            return name, directory
    for top in check.COMPONENT_TOPS + registry.APPLICATION_TOPS:
        name, slash, _ = path.removeprefix(top + '/').partition('/')
        if path.startswith(top + '/') and slash and \
                os.path.isfile(os.path.join(root, top, name, 'CMakeLists.txt')):
            return name, top + '/' + name
    return None


def dependents(names):
    """The components that require one of `names`, directly or not, by their CMake files."""
    needs = {n: cmake_dep_names(cdir) for n, cdir, _, _ in check.components()}
    found, todo = set(), list(names)
    while todo:
        one = todo.pop()
        more = {n for n, deps in needs.items() if one in deps} - found - set(names)
        found |= more
        todo += more
    return found


def changed_reach(args):
    """`gate --changed`: the gate_reach.Reach of this branch's changes, after printing what
    it takes and what it leaves to others; None, after saying why, when it cannot tell."""
    if args.component:
        print('[FAIL] gate --changed finds the components itself: name none')
        return None
    changed = changed_since_main()
    if changed is None:
        print('[FAIL] gate --changed: git cannot tell what changed since main; name the '
              'components: tools/check.py gate NAME')
        return None
    reach = gate_reach.Reach(changed, component_of)
    print('gate --changed: %d changed files, %d components: %s' % (
        len(changed), len(reach.components), ', '.join(reach.components) or 'none'))
    if reach.everywhere:
        print('[note] %s changed, which every component is built with: every step of those '
              'above runs, the other components are not gated (`tools/ci.sh last-line` '
              'tests them)' % gate_reach.list_some(reach.everywhere, 3))
    tested = [n for n in reach.components if not reach.tests_left_out(n)]
    others = dependents(tested) - set(reach.components)
    if others:
        # The outer tier tests the changed components, not those that require them.
        print('[note] not gated, though they require one of these: %s (before the last line '
              'only `tools/check.py test --dependents %s` runs their tests)'
              % (gate_reach.list_some(others), ','.join(tested)))
    return reach


def changed_components():
    """`test --changed`: the components of which the branch changed more than documents and
    mutation specs, a header set's for it, after printing them; None, after saying why, when there
    are none or git cannot tell."""
    changed = changed_since_main()
    if changed is None:
        print('[FAIL] test --changed: git cannot tell what changed since main')
        return None
    reach = gate_reach.Reach(changed, component_of)
    if reach.everywhere:
        print('[note] %s changed, which every component is built with: only those with a changed '
              'file of their own are tested' % gate_reach.list_some(reach.everywhere, 3))
    names, documents = [], []
    for name, (_, files) in reach.components.items():
        if gate_reach.code(files):
            names.append((registry.header_set(name) or (None, name))[1])
        else:
            documents.append(name)
    print('test --changed: %d component(s): %s%s' % (
        len(set(names)), ', '.join(sorted(set(names))) or 'none',
        '; only documents changed of %s' % gate_reach.list_some(documents) if documents else ''))
    if not names:
        print('[FAIL] test --changed: no component\'s code changed since main')
        return None
    return sorted(set(names))


def cmd_gate(args):
    """The gates of the new-library skill for one component, or several separated by commas: an
    estimate (nothing runs without `--yes` when it is over the time for the end of a batch); the
    checks of `precheck`, with formatting (with `--price` nothing after the estimate); clang-tidy,
    then `ci.sh deps` (each once, as they cover the tree; deps not at all when it passed on these
    same files, tools/ci/deps_passed.py); then each component's tests, release and standalone checks
    (none when all passed on these same files, class Memory), and once every library's headers in
    one program when a public header is new (gate_checks.consumer), the changed examples as a
    careless reader runs them (gate_checks.careless) and the freestanding link probe. It stops when
    a check before the tests fails and at the first configure or build that fails, and names the
    steps that did not run; a failed test or release check stops nothing. With `--keep-going` every
    step runs, so that one call shows everything that is open. The last lines give each component's
    verdict. A header set (cmake/registry.json's header_sets, platforms/web-host) gates as a
    component: its tests are those of the component that covers it. `--changed` takes the branch's
    changed components and leaves out, by name and with the reason, the steps gate_reach.Reach says
    they do not reach. Nothing runs while git has unmerged files."""
    conflicts = merge_base.unmerged(ROOT)
    if conflicts:
        print('[FAIL] gate: nothing ran, as git has %d unmerged file(s): %s' % (
            len(conflicts), gate_reach.list_some(conflicts)))
        return check.DID_NOT_RUN
    if getattr(args, 'price', False) and getattr(args, 'yes', False):
        print('[FAIL] gate: nothing ran: --price runs nothing, which --yes cannot change')
        return check.DID_NOT_RUN
    reach = None
    if getattr(args, 'changed', False):
        reach = changed_reach(args)
        if reach is None:
            return check.DID_NOT_RUN
    names = [n for n in (args.component or '').split(',') if n] if reach is None else \
        list(reach.components)
    dirs = gated_dirs(names)
    missing = [n for n in names if not dirs[n]]
    if missing or not (names or reach):
        print('[FAIL] no component %s under libraries/<area>/, hal/, platforms/, examples/ or '
              'benchmarks/suite/, nor a header set in cmake/registry.json'
              % ', '.join(repr(n) for n in missing or [args.component]))
        for line in [line for n in missing for line in tool_tests(n)]:
            print(line)
        return 1
    name = ','.join(names) or '--changed'
    # --only STEP[,STEP] reruns the steps that failed, not the whole gate (12g log
    # self-review); `standalone` named there runs whatever changed.
    only = getattr(args, 'only', None) or ''
    try:
        steps = gate_steps(only)
    except ValueError as e:
        print('[FAIL] gate: %s' % e)
        return 1
    examples = []
    if gate_examples.STEP in steps:
        examples = example_tests(name, {n: dirs[n] for n in names})
        if examples is None:
            return check.DID_NOT_RUN
    force_standalone = getattr(args, 'standalone', False) or 'standalone' in only.split(',')
    left_out = {n: reach.tests_left_out(n) if reach and 'tests' in steps else None
                for n in names}
    given = presets_with_tests(names, dirs, args.presets) if 'tests' in steps else {}
    for n, some in given.items():
        if not some and not left_out[n]:
            left_out[n] = 'it has no test on %s' % args.presets
        elif some and some != args.presets:
            print('[skip] tests %s: it has no test on %s' % (n, ', '.join(
                p for p in args.presets.split(',') if p not in some.split(','))))
    own_steps = {n: steps - {'tests'} if left_out[n] else steps for n in names}
    probe = [n for n in names if n not in check.hosted_components() and
             dirs[n].startswith(('libraries/', 'hal/'))]
    probe_skip = '' if 'probe' not in steps else \
        '%s is not a portable or driver component' % name if not probe else \
        reach.probe_left_out(probe) if reach else None
    own = {n: component_steps(n, dirs[n], given.get(n) or args.presets, own_steps[n])
           for n in names}
    whole = steps == set(GATE_STEPS)
    early = whole or 'precheck' in steps  # the checks of precheck come first
    memory = Memory({n: own[n] for n in names if not left_out[n]}, dirs, force_standalone) \
        if 'tests' in steps else None
    again = getattr(args, 'again', False)
    same = memory.unchanged() if memory and whole and not again else {}

    def presets_of(some):
        """The presets of the tests among each component's `some`, component_steps' answers."""
        return {p for mine in some for kind, p in mine if kind == 'tests'}
    # What the checks of precheck do for all components needs no step of its own.
    done = gate_checks.PROBE_32_BIT if early else ()
    shared_steps = gate_checks.shared_steps(
        steps, names, dirs, changed_since_main(ROOT), presets_of(own.values()),
        presets_of(component_steps(n, dirs[n], given.get(n) or args.presets, {'tests'})
                   for n in names), examples,
        [p for p in PROBE_PRESETS if probe_skip is None and p not in done], probe_skip)

    def plan(n):
        return [step_name(kind, preset, n) for kind, preset in own[n]
                if not (early and kind == 'release')]
    progress = gate_progress.Progress(
        ['precheck'] * early + [s for s in ('lint', 'deps') if s in steps] +
        [label for one in shared_steps if one.first for label, _ in one.runs] +
        [s for n in names if n not in same for s in plan(n)] +
        [label for one in shared_steps if not one.first for label, _ in one.runs],
        getattr(args, 'keep_going', False))
    for n in names:
        for kind in ('release', 'standalone'):
            if kind in steps and kind not in {k for k, _ in own[n]}:
                print('[skip] %s %s: a component in %s/ has no such step' % (
                    kind, n, dirs[n].split('/')[0]))
    if reach is None and not progress.total:  # `--only release` of an application
        print('[FAIL] gate %s: no step that --only names applies to it, so nothing ran%s' % (
            name, ' (link probe: %s)' % probe_skip if probe_skip else ''))
        return check.DID_NOT_RUN
    behind = merge_base.behind(ROOT)
    if behind:
        print(behind)
    for one in shared_steps:
        if one.idle:
            print('[skip] ' + one.idle)
    enough = gate_examples.short(ROOT, {n: dirs[n] for n in names}, changed_since_main(ROOT),
                                 gate_examples.base(ROOT)) if whole and not reach else []
    if enough:
        print(gate_examples.note(enough))
    if too_long(args, progress.left, own, force_standalone, dirs, {
            n: plan(n) for n in names if n not in same},
            {label: one.takes for one in shared_steps for label, _ in one.runs if one.takes}):
        return check.DID_NOT_RUN
    if getattr(args, 'price', False):
        print('gate %s: NOT RUN: --price asks for the time alone' % name)
        return 0
    failures.start()
    progress.watch = gate_watch.Watch(progress)
    progress.watch.start()
    # What stands in a spec looks proven. Asked before the minutes, as its run comes before them.
    unjudged = unjudged_entries('[FAIL]') if whole else []
    wrong = []  # the failed steps that all components share, as the last lines name them
    for line in unjudged:
        print(line, flush=True)
    if any(line.startswith('[FAIL]') for line in unjudged):
        wrong.append('the mutation entries, named above,')
        failures.note('mutation entries', next(
            line for line in unjudged if line.startswith('[FAIL]')).removeprefix('[FAIL] '))
        progress.stop('mutation entries that did not run')
    # Format first: a gate that fails only on formatting is rerun whole (review 2026-12-09).
    # On a branch, what it committed is linted too, not only what is still uncommitted (a
    # gate once linted nothing after the work was committed, 2026-12-12).
    base = args.base
    if base is None:
        branch = subprocess.run(['git', 'rev-parse', '--abbrev-ref', 'HEAD'], cwd=ROOT,
                                capture_output=True, text=True).stdout.strip()
        if branch not in ('main', 'HEAD', ''):
            base = main_name()
    ids = file_ids() if (early or 'lint' in steps) and not args.no_fix else {}
    if early and not progress.stopped:
        # What fails most gates and needs no test comes before clang-tidy's minutes.
        progress.start('precheck')
        looked = gate_checks.early_checks.Looked(ends=whole)
        bad = gate_checks.prechecks(names, dirs, base, not args.no_fix, bool(probe) and not (
            reach and reach.probe_left_out(probe)), steps, looked)
        wrong += ['precheck'] * bool(bad)
        if bad and whole:  # with `--only early` one call shows what the standalone step says too
            progress.stop('precheck (%s)' % ', '.join(bad), always=looked.ended)
    if 'lint' in steps and not progress.stopped:
        progress.start('lint')
        lint = argparse.Namespace(files=[], all=False, base=base, fix=not args.no_fix,
                                  tidy_only=early and 'precheck' not in wrong)
        if check.cmd_lint(lint) != 0:  # a lint finding alone once came after 34 minutes of tests
            wrong.append('lint')
            progress.stop('lint')
    rewritten = sorted(f for f, i in file_ids().items() if ids.get(f, i) != i) if ids else []
    if rewritten and memory:
        # What is as it was must be so after the formatter too.
        now = {n: when for n, when in memory.unchanged().items() if n in same}
        progress.add([s for n in same if n not in now for s in plan(n)])
        same = now
    # Then the tree-wide document, spec and dependency checks, which take seconds: a gate
    # that fails there fails whatever the builds say, so it stops before them (a stale
    # check once failed five gates at their end, after the builds and tests had run).
    passed = deps_passed.passed(ROOT) if 'deps' in steps and not getattr(
        args, 'only', None) and not progress.stopped else None
    if passed:
        print('[skip] deps: `tools/ci.sh deps` passed at %s on these same files (--only deps '
              'runs it again)' % passed)
        progress.leave_out('deps')
    elif 'deps' in steps and not progress.stopped:
        progress.start('deps')
        why = None if getattr(args, 'only', None) else gate_record.deps_again(ROOT)
        if why:
            print('[note] deps runs again: ' + why, flush=True)
        if not gate_script('deps', ['tools/ci.sh', 'deps']):
            wrong.append('deps')
            progress.stop('deps')
    untimed = set()

    def make(rows):
        """Makes these of the shared steps, until one stops the gate."""
        for one in rows:
            if one.left_out and not progress.stopped:
                print('[skip] ' + one.left_out)
            for label, run in one.runs:
                if progress.stopped:
                    break
                progress.start(label)
                noted = len(failures.found)
                if run():
                    continue
                if len(failures.found) == noted:  # what failed printed it itself
                    failures.note(label)
                if one.builds:
                    progress.stop('its first failed build (%s on %s)' % (
                        one.builds, label.split()[-1]))
                    untimed.update(other for other, _ in one.runs)
                said = one.builds or label
                if said not in wrong:
                    wrong.append(said)
    make(one for one in shared_steps if one.first)
    failed = {n: [] for n in names}
    verdicts = []
    for n in names:
        if progress.stopped:
            break
        if n in same:
            print('[skip] %s: its tests passed %s on these same files, and nothing else they '
                  'are built from changed since (--again runs them)' % (n, same[n]))
            verdicts.append((n, True))
            continue
        if left_out[n]:
            print('[skip] tests %s: %s' % (n, left_out[n]))
        progress.built = {}
        verdicts.append((n, gate_component(
            n, dirs[n], given.get(n) or args.presets,
            own_steps[n] - ({'release'} if early else set()),
            force_standalone, failed[n],
            getattr(args, 'slowest', 0) or 0, progress=progress)))
        if memory:
            memory.keep(n, progress.built)
    make(one for one in shared_steps if not one.first)
    ok = not wrong and all(v for _, v in verdicts)
    # Tests that skipped, and nothing else: the gate has failed all the same.
    verdict = progress.only_skips() if progress.skips and not wrong and \
        sum(map(len, failed.values())) == len(progress.skips) else 'FAILED'
    for line in progress.summary():
        print(line)
    # A failed step may have ended early, so its time says nothing.
    untimed |= {*wrong, *('%s %s' % (step, n) for n in names for step in failed[n])}
    gate_record.took(ROOT, [(s, t) for s, t in progress.took if s not in untimed], progress.loads)
    # On the last line, whatever it is: a gate once left a file uncommitted that way.
    changed = '; its formatter rewrote %s: read and commit them' % gate_reach.list_some(
        rewritten) if rewritten else ''
    for one in () if failures.found or progress.stopped else wrong:  # it printed it itself
        failures.note(one)
    if not ok and verdict == 'FAILED' and failures.found:  # for who reads the end alone
        changed += '. Failed: ' + failures.told()
    counts = not_tested([n for n in names if not left_out[n]], dirs, own, progress,
                        args.presets is None) \
        if 'tests' in steps and not progress.stopped else {}

    def but(missing):
        """What a verdict adds: no reader may take it for more than ran."""
        return '; %d of its tests did not run, named above' % missing if missing else ''
    if len(names) > 1 and verdicts:
        # One line per component, naming the steps it failed, so a gate of several says
        # what to rerun for each (`--only STEP`).
        for n, v in verdicts:
            print('gate %s: %s%s' % (n, ('NOT TESTED, ' + left_out[n] if given.get(n) == '' else
                                         'its steps passed') if v else 'FAILED' + (
                ' (%s)' % ', '.join(failed[n]) if failed[n] else ''), but(counts.get(n))))
        for n in names[len(verdicts):]:
            print('gate %s: NOT RUN' % n)
    if wrong:
        print('gate %s: %s failed (shared by all)' % (name, ' and '.join(wrong)))
    note = gate_checks.windows_note({n: dirs[n] for n in names if not left_out[n]}) \
        if ok and 'tests' in steps else None
    if note:
        print(note)
    for line in named_elsewhere(names, dirs) if steps & {'tests', gate_examples.STEP} and \
            not progress.stopped else ():
        print(line)
    for line in () if whole or progress.stopped else unjudged_entries('[note]'):
        print(line)
    for line in older_entries() if ok and 'tests' in steps else ():
        print(line)
    if progress.not_run():
        print('gate %s: %s' % (name, progress.not_run()))
    if progress.stopped:
        print('gate %s: FAILED at %s; fix it and run the gate again%s' % (
            name, progress.stopped, changed))
        return 1
    if steps != set(GATE_STEPS):
        ran = ', '.join(s for s in ('precheck', *GATE_STEPS, gate_examples.STEP) if s in steps)
        print('gate %s: %s' % (name, 'the steps %s passed (only these ran: the gate is the '
                               'whole run)' % ran if ok else verdict) +
              but(sum(counts.values())) + changed)
        return 0 if ok else 1
    if reach:
        print('gate %s: %s' % (name, 'what the change reaches passed (for an open batch: a '
                               'finished item needs `gate NAME`)' if ok else verdict) +
              but(sum(counts.values())) + changed)
        return 0 if ok else 1
    print('gate %s: %s' % (name, 'all steps passed (necessary, not sufficient: see '
                           'plan/rules.md "What implemented means")' if ok else verdict) +
          but(sum(counts.values())) + changed)
    return 0 if ok else 1


def example_tests(name, dirs):
    """gate_examples.tests' answer for the step `examples` of the components `dirs`; None after
    saying why it cannot take the place of a gate's tests."""
    changed, base = changed_since_main(ROOT), gate_examples.base(ROOT)
    more = [f for d in dirs.values() for f in gate_examples.beyond(ROOT, d, changed, base)] \
        if changed is not None else ['no main to compare with']
    if more:
        print('[FAIL] gate %s: examples are not all that changed, so it needs its tests: %s' % (
            name, gate_reach.list_some(more, 4)))
        return None
    some, unknown = gate_examples.tests(ROOT, list(dirs.values()), changed)
    for preset, why in unknown.items():
        print('[note] which tests %s has of the changed examples is not known: %s' % (preset, why))
    if not some and any(f.startswith(d + '/examples/') for d in dirs.values()
                        for f in gate_examples.mine(d, changed)):
        print('[FAIL] gate %s: no test is known to run the changed examples' % name)
        return None
    if not some:
        print('[skip] examples: none changed here')
    return some


def named_elsewhere(names, dirs):
    """The lines that name the components whose scripts or pages name a changed file of those
    gated, with the command of their tests: hello-web's new pictures failed a test of the
    website."""
    own = tuple(dirs[n] + '/' for n in names)
    files = [f for f in changed_since_main(ROOT) or () if f.startswith(own)]
    known = own_tests.components(ROOT)
    return ['[note] %s, changed: tools/check.py gate %s --only tests' % (
        named_files.said(n, named), n) for n, named in sorted(named_files.readers(
            ROOT, files, known).items()) if n not in names] if files else []


def unjudged_entries(mark):
    """The lines that name the branch's mutation entries without a verdict, with `mark` before
    those that could have one here: a README once called 16 proven that had not run, a commit 41,
    of which ten survived."""
    base = merge_base.with_main(ROOT)[0]
    try:
        return unproven.lines(ROOT, base, mark=mark) if base else []
    except (OSError, ValueError, KeyError, TypeError) as e:
        return ['[note] whether the branch\'s mutation entries ran is not known: %s' % str(e)[:160]]


def older_entries():
    """The lines that say how many of the branch's mutation entries passed at older code alone."""
    base = merge_base.with_main(ROOT)[0]
    try:
        return unproven.older(ROOT, base) if base else []
    except (OSError, ValueError, KeyError, TypeError) as e:
        return ['[note] how many of the branch\'s mutation entries passed at older code is not '
                'known: %s' % str(e)[:160]]


def tool_tests(name):
    """The lines that say what tests tools/NAME, which is no component and has no gate: [] when
    there is no such directory."""
    import listing
    where = 'tools/' + name
    if not name or not os.path.isdir(os.path.join(ROOT, where)):
        return []
    out = []
    for presets in ('linux-gcc,linux-clang', gate_checks.WINDOWS) if os.path.isfile(
            os.path.join(ROOT, where, 'CMakeLists.txt')) else ():  # reading them takes 17 s
        own = [n for n, d in listing.dirs_of_tests(presets.split(',')[0]).items()
               if listing.below(d, where)]
        if own:
            out.append('    tools/check.py test -p %s %s%s' % (
                presets, ','.join(own), ' (its toolchain is not installed here)'
                if check.absent_here(presets) else ''))
    scripts = sorted(os.path.relpath(f, ROOT) for f in glob.glob(
        os.path.join(ROOT, 'tools/tests/test_%s*.py' % glob.escape(name))))
    out += ['    python3 -m unittest ' + ' '.join(scripts)] * bool(scripts)
    every = proven.run(['git', 'ls-files', '-co', '--exclude-standard', '--', where + '/include'],
                       ROOT).split()
    headers = [h for h in every if h.endswith('.hpp') and os.path.isfile(os.path.join(ROOT, h))]
    changed = set(changed_since_main(ROOT) or ())
    headers = [h for h in headers if h in changed] or headers
    if headers:
        out.append('    tools/check.py affected-tests --names ' + ','.join(
            h.split('/include/', 1)[1] for h in headers))
    return ['  %s is a tool, without a gate. What tests it%s:' % (
        where, ', and what its headers reach' if headers else '')] + out if out else [
            '  %s is a tool, without a gate, and no test has its name' % where]


def file_ids():
    """{file: its content's id} of the checkout; {} when git cannot tell."""
    try:
        return proven.Files(ROOT).ids
    except proven.Unreadable:
        return {}


def too_long(args, steps, own, force_standalone, dirs, each, counted=None):
    """Prints the time of `steps`, without those that a check just before them will leave out.
    Whether it is over the time for the end of a batch, without `--yes`: then nothing runs, and
    the commands that go on are printed. Never under CI, which has its own limits, nor with
    `--price`, which asks what the gate would say and is told so. `own`:
    component_steps' answer for each component; `each`: {component: its steps by name};
    `counted`: as gate_price.Times takes it."""
    skipped = {'deps'} if 'deps' in steps and not getattr(args, 'only', None) and \
        deps_passed.passed(ROOT) else set()
    changed = changed_since_main(ROOT)
    skipped |= {step_name('standalone', None, n) for n in each
                if ('standalone', None) in own[n] and not force_standalone and
                not gate_reach.standalone_why(dirs[n], standalone_inputs(dirs[n], ROOT), changed,
                                              ROOT)}
    steps = [s for s in steps if s not in skipped]
    each = {n: [s for s in mine if s not in skipped] for n, mine in each.items()}
    times = gate_price.Times(ROOT, counted=counted)
    print(gate_price.line(times, steps), flush=True)
    cold = warm.note(times, each, warm.options(args))
    if cold:
        print(cold, flush=True)
    if getattr(args, 'yes', False) or gate_record.in_ci(os.environ):
        return False
    over = gate_price.over(times, steps, each)
    if over is None:
        first = None if getattr(args, 'only', None) else gate_price.heaviest(times, steps, each)
        if first:
            print('[note] it may take over %d minutes. %s weighs most (%s): when nothing changes '
                  'it any more, gate it before the end of the batch, beside your work on the rest: '
                  'tools/check.py gate %s --only lint,tests,release' % (
                      gate_price.NEAR // 60, first, gate_progress.seconds(
                          times.likely(each[first])), first), flush=True)
        return False
    why, parts, alone = over
    price = getattr(args, 'price', False)
    if price:
        print('[note] without --yes this gate would refuse to run: ' + why)
    else:
        check.refuse('gate: ' + why, '--yes')

    def command(some, *more):
        return shlex.join(['tools/check.py'] + [
            ','.join(some) if a == args.component else a for a in sys.argv[1:]
            if a != '--price'] + [*more])
    if not args.component:  # `--changed` names its components itself, so there is none to replace
        parts = alone = ()
    for i, some in enumerate(parts):
        print('  %s:\n    %s' % ('and then' if i else 'or a part that fits', command(some)))
    for n in alone:
        if parts:
            print('  and %s, which alone may take over %d minutes:\n    %s' % (
                n, gate_price.LIMIT // 60, command([n], '--yes')))
        if any(s.startswith('tests ') for s in times.new(each[n])):
            print('  %s is priced with builds from nothing; build it first, side by side:\n'
                  '    tools/check.py warm %s%s' % (n, n, warm.options(args)))
    return not price


def owners():
    """{name: directory} of every component and header set, for gate_record.Tree. What asks for a
    record uses the same as what wrote it: with another set the two never agree."""
    return {name: cdir for name, cdir, _, _ in check.components()} | {
        n: registry.header_set(n)[0] for n in registry.header_sets()}


class Memory:
    """The steps of this gate that passed before on the files as they are, and those that pass
    now (tools/gate_record.py). `own`: component_steps' answer for each component."""

    def __init__(self, own, dirs, force_standalone):
        self.own, self.dirs, self.force = own, dirs, force_standalone
        self.components = owners()
        self.start = self.tree()

    def tree(self):
        try:
            return gate_record.Tree(ROOT, self.components)
        except proven.Unreadable:
            return None

    def label(self, kind, preset, changed):
        """What a step is noted as: whether the interop runner's cases were in it too."""
        return step_name(kind, preset, '+interop' if kind == 'tests' and
                         not gate_reach.interop_left_out(preset, changed) else None)

    def unchanged(self):
        """{component: when its tests, and its standalone build if that would run, passed on
        these same files}. A header set, whose tests are another component's, always runs."""
        tree, changed, found = self.tree(), changed_since_main(ROOT), {}
        self.start = tree
        for n, steps in self.own.items():
            if tree is None or registry.header_set(n):
                continue
            cdir = self.dirs[n]
            needed = [self.label(kind, preset, changed) for kind, preset in steps
                      if kind == 'tests' or kind == 'standalone' and (
                          self.force or gate_reach.standalone_why(
                              cdir, standalone_inputs(cdir, ROOT), changed, ROOT))]
            when = gate_record.passed(tree, n, needed)
            if when:
                found[n] = when
        return found

    def keep(self, name, built):
        """Notes the steps of `name` that just passed: gate_progress.Progress.built."""
        tree, steps = self.tree(), {}
        if tree is None or self.start is None or registry.header_set(name):
            return
        for step, (build, targets, tests) in built.items():
            try:
                # A standalone build's targets are all of the component's, its examples too.
                steps[step] = tree.of_build(build, targets, tests, None if step ==
                                            'standalone' else 'vtr/%s/all' % name)
            except (proven.Unreadable, ValueError, KeyError):
                pass  # what it was built from cannot be told, so it runs again
        gate_record.record(tree, name, self.dirs[name], steps, self.start,
                           tests={step: ran for step, (_, _, ran) in built.items()})


# The presets a gate falls back on, for a component with no test on its usual ones.
OTHER_PRESETS = ('qemu-aarch64-kernel', 'kvm-x86_64', 'qemu-aarch64', 'qemu-cortex-m',
                 'qemu-riscv32', 'windows-clang', 'wasm')


# Those a gate adds when only they have some of a component's tests: a page is tested in a
# browser, an image's script on the host, in seconds.
ADDED_PRESETS = ('linux-gcc', 'wasm')


@functools.lru_cache
def registered(preset):
    """cmake_tests.test_dirs of the preset, read once a gate."""
    return cmake_tests.test_dirs(preset, ROOT)


@functools.lru_cache
def testing_presets(cdir, usual):
    """The presets, separated by commas, that a gate tests the component in `cdir` on:
    `usual`, with those of ADDED_PRESETS that alone have some of its tests; or, when none of
    `usual` registers a test of it (platforms/rpi-3b on kvm-x86_64, a Windows backend on Linux),
    those of OTHER_PRESETS that do, which a line says. `usual` also when none does, or the CMake
    files cannot be read: the gate then fails there."""
    def own(preset):
        return {t for t, d in registered(preset).items() if own_tests.below(d, cdir)}
    try:
        presets = usual.split(',')
        have = set().union(*map(own, presets))
        if not have:
            presets = [p for p in OTHER_PRESETS if own(p)]
            have = set().union(*map(own, presets))
            if presets:
                print('gate: %s has no test on %s: its presets are %s' % (cdir, usual,
                                                                          ','.join(presets)))
        for preset in ADDED_PRESETS if have else ():
            if own(preset) - have:
                presets.append(preset)
                have |= own(preset)
    except own_tests.UNREADABLE:
        return usual
    return ','.join(presets) or usual


def presets_with_tests(names, dirs, presets):
    """For a gate whose presets were given by hand: {component: those of them, by commas, on which
    it has a test}, '' when none has one. {} when no component has a test on any, or the CMake
    files cannot be read: the gate then runs them all, and fails where there is none."""
    if not presets:
        return {}
    known, found = own_tests.components(ROOT), {}
    try:
        for n in names:
            covered = registry.header_set(n)
            tested = covered[1] if covered else n
            cdir = check.component_dir(tested) or dirs[n]
            found[n] = ','.join(p for p in presets.split(',')
                                if own_tests.of(registered(p), tested, cdir, known))
    except own_tests.UNREADABLE:
        return {}
    return found if any(found.values()) else {}


def elsewhere(name, cdir, presets):
    """What Progress.missing takes: the tests of a component that only presets have which this
    gate does not run."""
    others = [*OTHER_PRESETS, *(p for p in check.preset_names() if p not in OTHER_PRESETS)]
    return own_tests.elsewhere(name, cdir, presets, [p for p in others if p not in presets],
                               own_tests.components(ROOT), registered)


def not_tested(names, dirs, own, progress, look):
    """{component: how many of its tests ran on no preset of this gate}, after naming each with
    the reason. `own`: component_steps' answer for each. `look`: on the other presets too, which
    a gate whose presets were given by hand does not."""
    counts = {}
    for n in names:
        presets = [p for kind, p in own[n] if kind == 'tests']
        covered = registry.header_set(n)
        tested = covered[1] if covered else n
        try:
            others = elsewhere(tested, check.component_dir(tested) or dirs[n], presets) \
                if presets and look else []
        except own_tests.UNREADABLE as e:
            print('[note] %s: which tests other presets have is not known: %s' % (n, str(e)[:160]))
            others = []
        count, lines = progress.missing(tested, others)
        if count:
            counts[n] = count
            print('gate %s: %d of its tests did not run:' % (n, count))
            for line in lines:
                print(line)
    return counts


def component_steps(name, cdir, presets, steps):
    """The steps of the component's gate among `steps`, in their order: [(kind, preset or
    None)], with a `tests` one for each preset."""
    covered = registry.header_set(name)
    if 'tests' not in steps:
        presets = ''
    elif presets is None and covered:
        presets = 'linux-gcc,linux-clang'
    elif presets is None:
        # A platform's tests boot images; its parts' host tests are in hal/ (decision 0025).
        # A board's firmware (rp2350-*) is tested on its host twin and built for its chip.
        if cdir.startswith('platforms/rp2350'):
            presets = 'linux-gcc,linux-clang,linux-asan,qemu-cortex-m'
        elif cdir.startswith('platforms/'):
            presets = ('qemu-aarch64-kernel' if 'aarch64-kernel' in cdir else
                       'qemu-aarch64' if 'aarch64' in cdir else
                       'qemu-cortex-m' if 'mps2' in cdir else
                       'qemu-riscv32' if 'riscv32' in cdir else 'kvm-x86_64')
        else:
            presets = 'linux-gcc,linux-clang,linux-asan'
        presets = testing_presets(cdir, presets)
    out = [('tests', p) for p in presets.split(',') if p]
    # The release check CI runs (benchmark, example, fuzz target for untrusted input, README
    # and CHANGELOG fields): a gate that skips it passes work `ci.sh all` then refuses.
    if 'release' in steps and cdir.startswith(('libraries/', 'hal/', 'platforms/')):
        out.append(('release', None))
    # The standalone build checks the component's CMake on its own and is the only step that
    # runs its tests unoptimized (crypto's secret left on the stack showed there alone,
    # 5da495b41): it runs whenever the component's own files changed.
    if 'standalone' in steps and cdir.startswith(('libraries/', 'hal/')):
        out.append(('standalone', None))
    return out


def step_name(kind, preset, name):
    """How a component's step is called in what the gate prints."""
    return ' '.join(w for w in (kind, preset, name) if w)


def release_check(name, progress):
    """check_release.py on one component. It finds one that linux-gcc does not have (a Windows
    backend) in the preset that does, and fails a name that none has."""
    if not check.ensure_configured('linux-gcc'):
        progress.stop('its first failed build (linux-gcc %s)' % name)
        return False
    return gate_script('release ' + name, [sys.executable,
                                           'tools/check-release/check_release.py',
                                           'build/linux-gcc', '--only', name])


def gate_component(name, cdir, presets, steps=frozenset(GATE_STEPS), force_standalone=False,
                   failed=None, slowest=0, progress=None):
    """The per-component steps of the gate named in `steps`: its tests on each preset, the
    release check, the standalone build (skipped when standalone_skip has a reason, unless
    `force_standalone`), until `progress` says the gate stopped. True when every one passed;
    the steps that failed (`tests PRESET`, `release`, `standalone`) are appended to
    `failed`."""
    failed = [] if failed is None else failed
    progress = progress or gate_progress.Progress(keep_going=True)
    ok = True
    # A header set (registry.header_set: no target of its own) is tested by the component
    # that builds it, on the hosted presets: its images' QEMU tests belong to that
    # component's own gate.
    covered = registry.header_set(name)
    tests_of = covered[1] if covered else name
    for kind, preset in component_steps(name, cdir, presets, steps):
        if progress.stopped:
            return False
        step = step_name(kind, preset, name)
        skip = standalone_skip(name, cdir, force_standalone) if kind == 'standalone' else None
        if skip:
            print('[skip] standalone %s: %s' % (name, skip))
            progress.leave_out(step)
            continue
        progress.start(step)
        noted = len(failures.found)
        if kind == 'tests':
            passed = gate_tests_on(preset, tests_of, slowest, progress=progress)
        elif kind == 'release':
            passed = release_check(name, progress)
        else:
            passed = standalone_build(name, cdir, progress)
        if not passed:
            if len(failures.found) == noted:  # what failed printed it itself
                failures.note(step)
            ok = False
            failed.append(step_name(kind, preset, None))
    return ok


def build_tests(preset, name, progress):
    """Builds the component's tests on `preset`: check.component_tests' answer (the tests;
    whether every one is built), its tests None when a failed build leaves none to run. A
    failed configure or build stops the gate (`progress`)."""
    failed = 'its first failed build (%s %s)' % (preset, name)
    if not check.ensure_configured(preset):
        progress.stop(failed)
        return None, False
    # Regenerate first if a CMakeLists.txt changed: ctest lists only the tests of the
    # last generation, so a test just added would be left out of this run.
    regen = check.log_path(preset + '-regenerate')
    st, out, secs = check.run(
        ['cmake', '--build', '--preset', preset, '--target', 'build.ninja'], regen)
    if st != 0:
        check.report(False, 'regenerate ' + preset, secs, check.keep_failed(regen),
                     check.compiler_errors(out))
        progress.stop(failed)
        return None, False
    interop = gate_reach.interop_left_out(preset, changed_since_main())
    pages = None if browser.find() else 'page tests: no headless browser is on this machine'

    def leave(_test, command, props):
        if interop and gate_reach.INTEROP in check.test_labels(props):
            return '%s cases: %s' % (gate_reach.INTEROP, interop)
        return pages if own_tests.opens_a_page(command) else None
    left_out = {}
    tests, built = check.component_tests(preset, name, leave=leave, left_out=left_out)
    for why in dict.fromkeys(left_out.values()):
        print('[skip] tests %s %s: %d %s' % (
            preset, name, list(left_out.values()).count(why), why))
    if not built:
        progress.stop(failed)
        if progress.stopped:
            return None, False
    progress.tested(name, preset, (), left_out)
    if not tests and not left_out:
        print('[FAIL] gate %s %s: it has no test there' % (preset, name))
        return None, False
    targets = targets_of(tests)
    if targets and not check.build(preset, targets):
        progress.stop(failed)
        return None, False
    return tests, built


def targets_of(tests):
    """What to build for check.component_tests' answer."""
    return sorted({t for _, exe, declared in tests
                   for t in declared or ([os.path.basename(exe)] if exe else [])})


def note_failed(preset, name, out):
    """Notes each failed test in the output of `ctest -V`, with its own first failure, for the
    gate's last line."""
    said = failures.of_each(out)
    failed = ctest_out.failed_tests(out)
    for test, why in failed:
        first = failures.first(check.test_excerpt(said[test])) if test in said else ''
        failures.note('%s %s' % (preset, test), first if why == 'Failed' else
                      ', '.join(filter(None, [why, first])))
    if not failed:
        failures.note('tests %s %s' % (preset, name), failures.first(check.test_excerpt(out)))


def gate_tests_on(preset, name, slowest=0, progress=None):
    """The gate's tests step on one preset: the component's ctest tests built and run, the
    QUIC interop runner's cases only where gate_reach.interop_left_out has no reason
    against it. True when every one passed and none was skipped. `slowest`: how many of
    the slowest tests to name."""
    progress = progress or gate_progress.Progress(keep_going=True)
    start = time.monotonic()
    tests, built = build_tests(preset, name, progress)
    building = time.monotonic() - start
    if tests is None:
        progress.spent(preset, building, 0.0)
        return False
    if not tests:  # each was left out, which build_tests said and the gate's last lines repeat
        progress.spent(preset, building, 0.0)
        return built
    log = check.log_path('%s-gate-%s' % (preset, name))
    rx = '^(%s)$' % '|'.join(re.escape(t) for t, _, _ in tests)
    # -V so the harness's per-case SKIPPED lines reach the log of a passing test too.
    with progress.watch.tests(log, os.path.join(ROOT, 'build', preset), 'tests %s %s' % (
            preset, name)) if progress.watch else contextlib.nullcontext():
        st, out, secs, left = check.run_test(
            preset, ['ctest', '--preset', preset, '-R', rx, '-V'], log, 3600)
    progress.spent(preset, building, secs)
    progress.tested(name, preset, [t for t, _, _ in tests], {})
    m = re.search(r'(\d+)% tests passed, (\d+) tests failed out of (\d+)', out)
    skipped = re.findall(r'^\s*\d+/\d+ Test\s+#\d+: (\S+) \.+\*+Skipped', out, re.M) + \
        re.findall(r'^(?:\d+: )?SKIPPED: (.*)$', out, re.M)
    what = 'tests %s %s (%s)' % (preset, name, ('%s of %s failed' % (m.group(2), m.group(3))
                                                if m and st else '%d tests' % len(tests)))
    if skipped and st == 0:
        what += ': %d SKIPPED, not passed: %s' % (len(skipped), ', '.join(skipped[:5]))
        expected, others = known_skips.split(preset, out, known_skips.here())
        progress.skips.append((expected, others if expected or others else
                               {s: [] for s in skipped}) if built else ({}, {}))
        what += '' if others or not expected else ' (each known on this machine)'
    # The names first: the excerpt's failed checks come from any of the tests, and end at 30.
    names = ctest_out.failed_line(out)
    check.report(st == 0 and not skipped, what, secs, log,
                 ([names] if names else []) + memory_use.notes(out, False) +
                 check.test_excerpt(out), noted=False)
    if st:
        note_failed(preset, name, out)
    elif skipped:
        failures.note('%s %s' % (preset, name), 'skipped, not passed: ' + ', '.join(skipped[:5]))
    if left:
        print('    [note] left in the tests\' temporary directory: ' + left)
    if slowest:
        print('  slowest: ' + ', '.join('%s %.1f s' % (t, s) for s, t in
                                        gate_reach.slowest(out, slowest)))
    others = {t for t, exe, _ in tests if not exe}
    if others:
        print('    %d of them run no program of %s (scripts, checks that something does not '
              'compile): %s, one after another' % (len(others), name, gate_progress.seconds(sum(
                  s for s, t in gate_reach.slowest(out, len(tests)) if t in others))))
    long = [t for t in gate_reach.slowest(out, len(tests)) if t[0] >= check.SLOW]
    if long:
        print('    %s' % check.slow_note(long))
    near = gate_reach.near_limit(out, lambda names: {
        t: props.get('TIMEOUT') for t, (_, props) in check.ctest_infos(preset, names).items()})
    if near:
        print('    [note] over three quarters of its time limit, so it fails on a busier machine: '
              + ', '.join('%s %.1f of %.0f s' % one for one in near))
    if preset == 'linux-gcc' and st == 0:
        check.tell_late(preset, {t: s for s, t in gate_reach.slowest(out, len(tests))}, name)
    # A test the component's build left unbuilt fails the step, even when the rest passed.
    if built and st == 0 and not skipped and progress.complete(name, preset):
        # All that its result comes from: noted for the next gate (class Memory).
        why = gate_reach.interop_left_out(preset, changed_since_main())
        progress.built[step_name('tests', preset, None if why else '+interop')] = (
            os.path.join(ROOT, 'build', preset), targets_of(tests), [t for t, _, _ in tests])
    return built and st == 0 and not skipped
