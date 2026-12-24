"""`check.py gate` and `check.py precheck`: every new-library gate for one component or
several, in one call. What a gate may leave out is tools/gate_reach.py's; the builds, the
lint and the lookups are check.py's, called as `check.NAME` so that a test can replace them
there."""
import argparse
import glob
import json
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check  # noqa: E402  its functions, read when a gate runs (it imports this module)
import cmake_tests  # noqa: E402  the CMake files' DEPS, without a configure
import gate_reach  # noqa: E402  what a gate leaves out, and why
import merge_base  # noqa: E402  the commit a branch left main at
import registry  # noqa: E402  cmake/registry.json
from tidy_profiles import absent_here  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

GATE_STEPS = ('lint', 'deps', 'tests', 'release', 'standalone', 'probe')


def gate_steps(only):
    """The gate's steps to run: every one, or those `only` names (comma-separated). Raises
    ValueError naming a step it does not know."""
    if not only:
        return set(GATE_STEPS)
    steps = {s for s in only.split(',') if s}
    unknown = sorted(steps - set(GATE_STEPS))
    if unknown or not steps:
        raise ValueError('unknown gate step %s (the steps: %s)' % (
            ', '.join(unknown) or repr(only), ', '.join(GATE_STEPS)))
    return steps


def cmake_dep_names(cdir, root=ROOT):
    """The component names `cdir`'s CMake files name in a DEPS list or a vtr_require."""
    names = set()
    for path in glob.glob(os.path.join(root, cdir, '**', 'CMakeLists.txt'), recursive=True):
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
    namespace, QEMU, or the interop runner (the last line's own stage, decision 0221)."""
    configure = ['cmake', '-S', cdir, '-B', build_dir, '-G', 'Ninja', '-DVTR_WERROR=ON']
    if cdir.startswith('hal/windows/'):
        toolchain = os.path.join(ROOT, 'cmake', 'toolchains', 'windows-x86_64.cmake')
        return [('configure', configure + ['-DCMAKE_TOOLCHAIN_FILE=' + toolchain]),
                ('build', ['cmake', '--build', build_dir, '--target',
                           'vtr_' + name.replace('-', '_')])]
    steps = [('configure', configure + ['-DCMAKE_CXX_COMPILER=/usr/bin/g++-14'])]
    build_all = ['cmake', '--build', build_dir]
    tests = ['ctest', '--test-dir', build_dir, '--output-on-failure', '-j8', '-LE',
             '^(netns|qemu|interop-runner)$']
    if own is None or own.targets:
        steps.append(('build', build_all + (['--target'] + own.targets if own else [])))
    if own is None or own.tests:
        steps.append(('tests', tests + (['-R', '^(%s)$' % '|'.join(
            re.escape(t) for t in own.tests)] if own else [])))
    return steps


def standalone_build(name, cdir):
    """Configures, builds and tests the component on its own. True when all passed."""
    b = os.path.join('build', 'standalone', name)
    check.drop_foreign_cache(os.path.join(ROOT, b), os.path.join(ROOT, cdir))
    label = 'standalone %s ' + name
    (first, configure), *rest = standalone_steps(name, cdir, b)
    if not gate_script(label % first, configure):
        return False
    if not cdir.startswith('hal/windows/'):
        own = gate_reach.own_work(os.path.join(ROOT, b))
        if own is None:
            print('[note] standalone %s: ninja does not tell its own targets apart; '
                  'building all' % name)
        else:
            print('[note] standalone %s: %s' % (name, own.note()))
            rest = standalone_steps(name, cdir, b, own)[1:]
    return all(gate_script(label % step, cmd) for step, cmd in rest)


def gate_script(label, cmd, timeout=3600):
    log = check.log_path('gate-' + label)
    st, out, secs = check.run(cmd, log, timeout=timeout)
    lines = [l for l in out.splitlines()[1:] if l.strip()]
    check.report(st == 0, label, secs, log, [check.rel(l)[:300] for l in lines[-12:]])
    if st == 0:  # what `ci.sh deps` left out is said here too
        for line in lines:
            if line.startswith('    [skip] deps: '):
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
    for top in check.COMPONENT_TOPS + ('platforms', 'examples'):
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
    others = dependents(n for n in reach.components if not reach.tests_left_out(n))
    others -= set(reach.components)
    if others:
        # The outer tier tests the changed components, not those that require them.
        print('[note] not gated, though they require one of these: %s (before the last line '
              'only `tools/check.py affected-tests HEADER` finds their tests)'
              % gate_reach.list_some(others))
    return reach


def cmd_gate(args):
    """The gates of the new-library skill for one component, or several separated by
    commas: formatting and lint, then `ci.sh deps`, which stops the gate when it fails (both
    once, as they cover the tree); then each component's tests, release and standalone
    checks, and the freestanding link probe once. Every step after deps runs even after a
    failure, so one call shows everything that is open; the last lines give each
    component's verdict. A header set (cmake/registry.json's header_sets, platforms/web-host)
    gates as a component: its tests are those of the component that covers it.
    `--changed` takes the branch's changed components and leaves out, by name and with the
    reason, the steps gate_reach.Reach says they do not reach."""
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
        print('[FAIL] no component %s under libraries/<area>/, hal/, platforms/ or examples/, '
              'nor a header set in cmake/registry.json'
              % ', '.join(repr(n) for n in missing or [args.component]))
        return 1
    name = ','.join(names) or '--changed'
    # --only STEP[,STEP] reruns the steps that failed, not the whole gate (12g log
    # self-review); `standalone` named there runs whatever changed.
    try:
        steps = gate_steps(getattr(args, 'only', None))
    except ValueError as e:
        print('[FAIL] gate: %s' % e)
        return 1
    force_standalone = getattr(args, 'standalone', False) or bool(getattr(args, 'only', None))
    # Format first: a gate that fails only on formatting is rerun whole (review 2026-12-09).
    # On a branch, what it committed is linted too, not only what is still uncommitted (a
    # gate once linted nothing after the work was committed, 2026-12-12).
    lint_ok = True
    if 'lint' in steps:
        base = args.base
        if base is None:
            branch = subprocess.run(['git', 'rev-parse', '--abbrev-ref', 'HEAD'], cwd=ROOT,
                                    capture_output=True, text=True).stdout.strip()
            if branch not in ('main', 'HEAD', ''):
                base = main_name()
        lint = argparse.Namespace(files=[], all=False, base=base, fix=not args.no_fix)
        lint_ok = check.cmd_lint(lint) == 0
    # Then the tree-wide document, spec and dependency checks, which take seconds: a gate
    # that fails there fails whatever the builds say, so it stops before them (a stale
    # check once failed five gates at their end, after the builds and tests had run).
    if 'deps' in steps and not gate_script('deps', ['tools/ci.sh', 'deps']):
        print('gate %s: FAILED at deps; fix it and run the gate again' % name)
        return 1
    failed = {n: [] for n in names}
    verdicts = []
    for n in names:
        left_out = reach.tests_left_out(n) if reach and 'tests' in steps else None
        if left_out:
            print('[skip] tests %s: %s' % (n, left_out))
        verdicts.append((n, gate_component(
            n, dirs[n], args.presets, steps - {'tests'} if left_out else steps,
            force_standalone, failed[n], getattr(args, 'slowest', 0) or 0)))
    probe = [n for n in names if n not in check.hosted_components() and
             dirs[n].startswith(('libraries/', 'hal/'))]
    probe_ok = True
    if 'probe' not in steps:
        pass
    elif not probe:
        print('[skip] freestanding link probe: %s is not a portable or driver component' % name)
    elif reach and reach.probe_left_out(probe):
        print('[skip] freestanding link probe: %s' % reach.probe_left_out(probe))
    else:
        # Every freestanding profile (decisions 0036, 0038, 0041); the probe links every
        # library, so one build covers all the components.
        for preset in ('kvm-x86_64', 'qemu-aarch64', 'qemu-aarch64-kernel', 'qemu-cortex-m',
                       'qemu-riscv32'):
            probe_ok &= check.build(preset, ['freestanding_link_probe'])
    ok = lint_ok and probe_ok and all(v for _, v in verdicts)
    if len(names) > 1:
        # One line per component, naming the steps it failed, so a gate of several says
        # what to rerun for each (`--only STEP`).
        for n, v in verdicts:
            print('gate %s: %s' % (n, 'its steps passed' if v else 'FAILED' + (
                ' (%s)' % ', '.join(failed[n]) if failed[n] else '')))
    if not lint_ok or not probe_ok:
        print('gate %s: %s failed (shared by all)' % (name, ' and '.join(
            w for w, good in (('lint', lint_ok), ('the link probe', probe_ok)) if not good)))
    if steps != set(GATE_STEPS):
        ran = ', '.join(s for s in GATE_STEPS if s in steps)
        print('gate %s: %s' % (name, 'the steps %s passed (only these ran: the gate is the '
                               'whole run)' % ran if ok else 'FAILED'))
        return 0 if ok else 1
    if reach:
        print('gate %s: %s' % (name, 'what the change reaches passed (for an open batch: a '
                               'finished item needs `gate NAME`)' if ok else 'FAILED'))
        return 0 if ok else 1
    print('gate %s: %s' % (name, 'all steps passed (necessary, not sufficient: see '
                           'plan/rules.md "What implemented means")' if ok else 'FAILED'))
    return 0 if ok else 1


def gate_component(name, cdir, presets, steps=frozenset(GATE_STEPS), force_standalone=False,
                   failed=None, slowest=0):
    """The per-component steps of the gate named in `steps`: its tests on each preset, the
    release check, the standalone build (skipped when standalone_skip has a reason, unless
    `force_standalone`). True when every one run passed; the steps that failed
    (`tests PRESET`, `release`, `standalone`) are appended to `failed`."""
    failed = [] if failed is None else failed
    ok = True
    # A header set (registry.header_set: no target of its own) is tested by the component
    # that builds it, on the hosted presets: its images' QEMU tests belong to that
    # component's own gate.
    covered = registry.header_set(name)
    tests_of = covered[1] if covered else name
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
    for preset in [p for p in presets.split(',') if p]:
        if not gate_tests_on(preset, tests_of, slowest):
            ok = False
            failed.append('tests ' + preset)
    # The release check CI runs (benchmark, example, fuzz target for untrusted input, README
    # and CHANGELOG fields): a gate that skips it passes work `ci.sh all` then refuses.
    if 'release' in steps and cdir.startswith(('libraries/', 'hal/', 'platforms/')) and \
            check.ensure_configured('linux-gcc'):
        if not gate_script('release ' + name, [sys.executable,
                                               'tools/check-release/check_release.py',
                                               'build/linux-gcc', '--only', name]):
            ok = False
            failed.append('release')
    if 'standalone' not in steps or not cdir.startswith(('libraries/', 'hal/')):
        return ok
    # The standalone build checks the component's CMake on its own and is the only step that
    # runs its tests unoptimized (crypto's secret left on the stack showed there alone,
    # 5da495b41): it runs whenever the component's own files changed.
    skip = standalone_skip(name, cdir, force_standalone)
    if skip:
        print('[skip] standalone %s: %s' % (name, skip))
    elif not standalone_build(name, cdir):
        ok = False
        failed.append('standalone')
    return ok


def gate_tests_on(preset, name, slowest=0):
    """The gate's tests step on one preset: the component's ctest tests built and run, the
    QUIC interop runner's cases only where gate_reach.interop_left_out has no reason
    against it. True when every one passed and none was skipped. `slowest`: how many of
    the slowest tests to name."""
    if not check.ensure_configured(preset):
        return False
    # Regenerate first if a CMakeLists.txt changed: ctest lists only the tests of the
    # last generation, so a test just added would be left out of this run.
    regen = check.log_path(preset + '-regenerate')
    st, out, secs = check.run(
        ['cmake', '--build', '--preset', preset, '--target', 'build.ninja'], regen)
    if st != 0:
        check.report(False, 'regenerate ' + preset, secs, regen, check.compiler_errors(out))
        return False
    why = gate_reach.interop_left_out(preset, changed_since_main())
    left_out = []
    tests, built = check.component_tests(
        preset, name, without=gate_reach.INTEROP if why else None, left_out=left_out)
    if left_out:
        print('[skip] tests %s %s: %d %s cases: %s' % (preset, name, len(left_out),
                                                       gate_reach.INTEROP, why))
    if not tests:
        print('[FAIL] gate %s %s: no ctest tests built under vtr/%s' % (preset, name, name))
        return False
    targets = {os.path.basename(exe) for _, exe, _ in tests}
    targets.update(t for _, _, declared in tests for t in declared)
    if not check.build(preset, sorted(targets)):
        return False
    log = check.log_path('%s-gate-%s' % (preset, name))
    rx = '^(%s)$' % '|'.join(re.escape(t) for t, _, _ in tests)
    # -V so the harness's per-case SKIPPED lines reach the log of a passing test too.
    st, out, secs = check.run(['ctest', '--preset', preset, '-R', rx, '-V'], log, timeout=3600)
    m = re.search(r'(\d+)% tests passed, (\d+) tests failed out of (\d+)', out)
    skipped = re.findall(r'^\s*\d+/\d+ Test\s+#\d+: (\S+) \.+\*+Skipped', out, re.M) + \
        re.findall(r'^(?:\d+: )?SKIPPED: (.*)$', out, re.M)
    what = 'tests %s %s (%s)' % (preset, name, ('%s of %s failed' % (m.group(2), m.group(3))
                                                if m and st else '%d tests' % len(tests)))
    if skipped and st == 0:
        what += ': %d SKIPPED, not passed: %s' % (len(skipped), ', '.join(skipped[:5]))
    check.report(st == 0 and not skipped, what, secs, log, check.test_excerpt(out))
    if slowest:
        print('  slowest: ' + ', '.join('%s %.1f s' % (t, s) for s, t in
                                        gate_reach.slowest(out, slowest)))
    # A test the component's build left unbuilt fails the step, even when the rest passed.
    return built and st == 0 and not skipped


def tidy_coverage(units):
    """True when the compile database clang-tidy will read holds each .cpp of `units`: one
    that is missing (an unregistered file, a source of another architecture with no
    tidy_profiles.py entry) fails a gate's tidy after minutes, or is checked with guessed
    flags."""
    ok = True
    for preset, files in sorted(check.tidy_groups(units).items()):
        if absent_here(preset):
            print('[skip] tidy coverage %s (%d files): its headers are not on this machine' % (
                preset, len(files)))
            continue
        if not check.ensure_configured(preset) or not check.build(preset, ['build.ninja']):
            ok = False
            continue
        with open(os.path.join(ROOT, 'build', preset, 'compile_commands.json')) as f:
            known = {os.path.relpath(os.path.join(c['directory'], c['file']), ROOT)
                     for c in json.load(f)}
        missing = sorted(set(files) - known)
        ok &= not missing
        print('[%s] tidy coverage %s: %d changed .cpp files, %d without a compile command' % (
            'FAIL' if missing else 'ok', preset, len(files), len(missing)))
        for f in missing:
            print('    %s: register it in its CMakeLists.txt, or, when only another preset '
                  'compiles it, in tools/tidy_profiles.py' % f)
    return ok


# The checks of `ci.sh deps` that failed most gates, each a second or two.
DOCUMENT_CHECKS = (('docs', ['tools/check-deps/docs_check.py']),
                   ('indexes', ['tools/indexes.py', 'check']),
                   ('plan', ['tools/plan.py', 'check']),
                   ('decisions', ['tools/decisions.py', 'check']))


def cmd_precheck(args):
    """The checks a gate fails late or often on that need no test: the document checks of
    `ci.sh deps`, format, source, spec and Python checks on what the branch changed (nothing
    is rewritten), that clang-tidy will find each changed .cpp of these components, the
    release check (README fields, names, counts, test file names) and the link probe on the
    two 32-bit presets. All run, whatever fails."""
    names = [n for n in args.component.split(',') if n]
    dirs = gated_dirs(names)
    missing = [n for n in names if not dirs[n]]
    if missing or not names:
        print('[FAIL] no component %s'% ', '.join(repr(n) for n in missing or ['']))
        return check.DID_NOT_RUN
    failed = []

    def step(label, ok):
        if not ok:
            failed.append(label)
    for label, cmd in DOCUMENT_CHECKS:
        step(label, gate_script('precheck ' + label, [sys.executable] + cmd))
    main_ref = main_name()
    step('lint', check.cmd_lint(argparse.Namespace(files=[], all=False, base=main_ref,
                                                   fix=False, format_only=True)) == 0)
    inside = tuple(d + '/' for d in dirs.values())
    changed = [f for f in check.changed_files(main_ref) if f.endswith('.cpp')
               and f.startswith(check.TIDY_DIRS) and f.startswith(inside)]
    step('tidy coverage', tidy_coverage(changed))
    checked = [n for n in names if dirs[n].startswith(('libraries/', 'hal/', 'platforms/'))]
    if checked:
        step('release', check.ensure_configured('linux-gcc') and gate_script(
            'precheck release', [sys.executable, 'tools/check-release/check_release.py',
                                 'build/linux-gcc', '--only'] + checked))
    if any(n not in check.hosted_components() and dirs[n].startswith(('libraries/', 'hal/'))
           for n in names):
        for preset in ('qemu-cortex-m', 'qemu-riscv32'):
            step('link probe ' + preset, check.build(preset, ['freestanding_link_probe']))
    print('precheck %s: %s' % (args.component, 'FAILED (%s)' % ', '.join(failed) if failed else
                               'passed (no test ran: the gate is `check.py gate`)'))
    return 1 if failed else 0
