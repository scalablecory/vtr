"""What `check.py gate` says before and after its tests: the checks of `precheck`, which take
seconds and find what fails most gates, and what is left to run on Windows. What `precheck` looks at
beyond the gate's use of them is tools/early_checks.py. The gate itself, and what these share with
it, is tools/gate.py, read as `gate.NAME` when a check runs."""
import argparse
import json
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check  # noqa: E402  its functions, read when a check runs (it imports gate.py)
import cmake_tests  # noqa: E402  the CMake files' DEPS, without a configure
import early_checks  # noqa: E402  what precheck alone does, and what it leaves
import failures  # noqa: E402  what failed, for a gate's last line
import footprint_due  # noqa: E402  the images that a change is in, without a diff
import gate  # noqa: E402  (it imports this module)
import gate_reach  # noqa: E402  which files are code
import gate_record  # noqa: E402  the steps that passed on these files
import header_users  # noqa: E402  what a change does to other components
import merge_base  # noqa: E402
import preset_reach  # noqa: E402  the tests of every preset that a header reaches
import registry  # noqa: E402  cmake/registry.json
import size_tests  # noqa: E402  the tests of others that a grown program fails
import sweep  # noqa: E402  each changed public header alone
from mutate import proven  # noqa: E402  the content of the tree's files
from tidy_profiles import absent_here  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# The two targets that a README's "freestanding" may rest on (check-release/probe_checks.py),
# built in one call: the first compiles templates for an image's profile, the second links every
# compiled library.
PROBES = ('vtr_freestanding_probe', 'freestanding_link_probe')
# The presets of them that `precheck` builds: the ones that fail most, for their sizes differ.
PROBE_32_BIT = ('qemu-cortex-m', 'qemu-riscv32')
WINDOWS = 'windows-clang'
MODEL_TESTS = 6  # that only other presets have, of the testing/ headers which changed
CARELESS_SECONDS = 50  # for the examples of one component, after they are built


def windows_note(dirs):
    """What a gate that passed says of the components `dirs`, {name: directory}, that have tests
    on windows-clang which no gate here passed on these same files, or None. No gate runs them by
    itself but a Windows backend's, and a test failed there after a green gate. Nothing where
    that toolchain is not installed."""
    if absent_here(WINDOWS):
        return None
    try:
        there = set(cmake_tests.test_dirs(WINDOWS, ROOT).values())
        tree = gate_record.Tree(ROOT, gate.owners())
    except (cmake_tests.Unsupported, proven.Unreadable, OSError, ValueError, KeyError,
            IndexError):
        return None
    missing = [n for n, cdir in dirs.items() if not registry.header_set(n)
               and any(d == cdir or d.startswith(cdir + '/') for d in there)
               and not any(gate_record.passed(tree, n, [gate.step_name('tests', WINDOWS, cases)])
                           for cases in (None, '+interop'))]
    return missing and '[note] not passed on windows-clang at this code: %s; tools/check.py ' \
        'gate %s --presets windows-clang --only tests' % (
            ', '.join(missing), ','.join(missing)) or None


def careless_names(names, dirs, changed):
    """The libraries and drivers among `names` whose examples the branch changed: the ones that the
    gate runs as a careless reader does (tools/usage/careless.py). `changed`: the files, or None
    when there is no main to compare with."""
    return [n for n in names if dirs[n].startswith(('libraries/', 'hal/')) and
            any(f.startswith(dirs[n] + '/examples/') for f in changed or ())]


def new_headers(names, dirs, changed):
    """The public headers of `names` that main does not have."""
    mine = sorted(f for f in changed or () if f.endswith('.hpp') and any(
        f.startswith(dirs[n] + '/include/') for n in names) and
        os.path.exists(os.path.join(ROOT, f)))
    if not mine:
        return []
    old = subprocess.run(['git', 'ls-tree', '-z', '--name-only', merge_base.with_main(ROOT)[0],
                          '--', *mine], cwd=ROOT, capture_output=True, text=True, check=False)
    return sorted(set(mine) - set(old.stdout.split('\0')))


def consumer():
    """Compiles every library's public headers in one program, as a project that uses them all
    does: two libraries once had one name in one namespace, and no test of either saw it."""
    return check.ensure_configured('linux-gcc') and gate.gate_script('consumer', [
        sys.executable, 'tools/check.py', 'test', 'consumer_every_library', '-p', 'linux-gcc'])


def model_tests(names, dirs, changed, presets):
    """[(preset, tests)] that a changed testing/ header of `names` reaches and neither one of
    `presets` nor a hosted one has: an image's test of a contract once broke unseen
    (kernel_gem_zcu102_qemu)."""
    models = sorted(f for f in changed or () if f.endswith('.hpp') and '/testing/' in f and any(
        f.startswith(dirs[n] + '/include/') for n in names) and
        os.path.exists(os.path.join(ROOT, f)))
    if not models:
        return []
    tracked = subprocess.run(['git', 'ls-files', '-co', '--exclude-standard', '-z'], cwd=ROOT,
                             capture_output=True, text=True, check=True).stdout.split('\0')
    every = [p for p in check.preset_names() if not (p == WINDOWS and absent_here(p))]
    found, _ = preset_reach.of(models, every, ROOT, {f for f in tracked if f})
    # Nor one that a hosted preset has: `check.py test --dependents` runs those, and they would
    # take the few places of an image's.
    seen, out = set().union(*(found.get(p, ()) for p in every
                              if p in presets or p.startswith('linux-'))), []
    for preset in every:
        new = [t for t in found.get(preset, ()) if t not in seen]
        seen.update(new)
        if new:
            out.append((preset, new))
    return out


def models(tests):
    """Runs those tests, MODEL_TESTS at most; the others are named with their command, for a
    header that many images use would make the gate one of them all."""
    ok, room = True, MODEL_TESTS
    for preset, names in tests:
        now, later = names[:room], names[room:]
        room -= len(now)
        if now:
            ok = gate.gate_script('models ' + preset, [
                sys.executable, 'tools/check.py', 'test', ','.join(now), '-p', preset]) and ok
        if later:
            print('[skip] models: %d of %d tests of %s that a changed testing/ header reaches '
                  '(the gate runs %d in all): tools/check.py test -p %s %s' % (
                      len(later), len(names), preset, MODEL_TESTS, preset, ','.join(later)))
    return ok


def size_steps(names, dirs, changed, presets):
    """size_tests.of for what the branch changed of `names`, on the presets that this gate tests:
    the tests of other components that compare a size of a program with the change in it."""
    found, unknown = size_tests.of([f for f in changed or () if any(
        f.startswith(dirs[n] + '/') for n in names)], sorted(presets), ROOT, {})
    for one in unknown.items():
        print('[note] which sizes on %s have the change in them is not known: %s' % one)
    return found


def sizes(found):
    """Runs those tests; what is over the bound is named with its command."""
    ok = True
    for preset, (some, later) in found.items():
        ok = gate.gate_script('sizes ' + preset, [
            sys.executable, 'tools/check.py', 'test', ','.join(some), '-p', preset]) and ok
        if later:
            print(size_tests.left(preset, some, later))
    return ok


def careless(names):
    """Runs the changed examples of `names` with bad names, files and a full disk, on linux-gcc.
    What the time of CARELESS_SECONDS a component does not reach is named and fails nothing; nor
    does a fault that careless_known.json lists."""
    return check.ensure_configured('linux-gcc') and gate.gate_script('careless', [
        sys.executable, 'tools/usage/careless.py', '--component', ','.join(names), '--since',
        merge_base.with_main(ROOT)[0], '--bad', '--seconds', str(CARELESS_SECONDS * len(names))])


def with_users(names, dirs, changed):
    """The libraries and drivers among `names` whose code the branch changed: what they do to
    others is header_users.py's to say."""
    return [n for n in names if dirs[n].startswith(('libraries/', 'hal/', 'platforms/')) and
            gate_reach.under(gate_reach.code(changed or ()), dirs[n] + '/include',
                             dirs[n] + '/src')]


def users(names):
    return check.ensure_configured('linux-gcc') and gate.gate_script('users', [
        sys.executable, 'tools/header_users.py', ','.join(names)])


class Shared:
    """A step that a gate makes once for all its components, after their own, or before them when
    it is `first`."""

    def __init__(self, runs, idle='', left_out='', builds='', first=False, takes=None):
        self.first = first
        self.takes = takes  # (at least, likely, at most) seconds, where the records do not say
        # [(what the gate calls it, a function that says whether it passed)], none when nothing
        # needs it.
        self.runs = runs
        # Without a run: why, said before the gate's first step, or in this one's place.
        self.idle, self.left_out = '' if runs else idle, left_out
        # What the last lines call it when each run is a build on the preset that its name ends
        # with: the first that fails ends the gate.
        self.builds = builds


def shared_steps(steps, names, dirs, changed, tested, sized, examples, probes, probe_skip):
    """The Shared ones of a gate with `steps`, in their order: the one place that knows them. A new
    one is a row here, a name in gate.GATE_STEPS and a row of early_checks.LEFT. `changed`: the
    files that the branch changed; `tested`: the presets of this gate's tests, and `sized`: those
    that they have when none is left out; `examples`: gate.example_tests' answer; `probes`: the
    presets to build the link probe on, and `probe_skip`: why on none."""
    def of(step, needs):
        return needs() if step in steps else []
    changed_examples = of('careless', lambda: careless_names(names, dirs, changed))
    new = of('consumer', lambda: new_headers(names, dirs, changed))
    reached = of('models', lambda: model_tests(names, dirs, changed, tested))
    compared = of('sizes', lambda: size_steps(names, dirs, changed, sized))
    used = of('users', lambda: with_users(names, dirs, changed))

    def one(step, needed, run, idle, **more):
        return Shared([(step, run)] if needed else [], step in steps and step + ': ' + idle,
                      **more)
    return [
        # Seconds, and what it finds is in the text of an example, so before the tests' minutes.
        one('careless', changed_examples, lambda: careless(changed_examples),
            'no example of a library or driver here changed since main', first=True),
        one('consumer', new, lambda: consumer(), 'no public header here is new since main'),
        one('models', reached, lambda: models(reached), 'no testing/ header here changed that '
            'reaches a test of another preset alone'),
        one('sizes', compared, lambda: sizes(compared), 'no test of another component compares a '
            'size of a program with a change here in it'),
        # A component's times say nothing of another's, whose header a hundred times as many use.
        one('users', used, lambda: users(used), 'no code under include/ or src/ here changed',
            takes=used and header_users.takes({n: dirs[n] for n in used}, changed)),
        Shared([('examples ' + preset, lambda preset=preset, some=some: gate.gate_script(
            'examples ' + preset, [sys.executable, 'tools/check.py', 'test', ','.join(some),
                                   '-p', preset])) for preset, some in examples]),
        # Every freestanding profile (decisions 0036, 0038, 0041); the probe links every library, so
        # one build covers all the components.
        Shared([('link probe ' + preset, lambda preset=preset: check.build(preset, list(PROBES)))
                for preset in probes], builds='the link probe',
               left_out=probe_skip and 'freestanding link probe: ' + probe_skip)]


def contract_sources(preset):
    """The sources that a test on `preset` compiles itself, by its `compiler-contract:` label
    (tools/ci/tidy_contracts.py)."""
    label = 'compiler-contract:'
    try:
        tests = json.loads(proven.run(['ctest', '--show-only=json-v1'],
                                      os.path.join(ROOT, 'build', preset)))['tests']
    except (proven.Unreadable, ValueError, KeyError):
        return set()
    return {os.path.relpath(lb[len(label):], ROOT) for t in tests
            for lb in check.test_labels({p['name']: p.get('value')
                                         for p in t.get('properties', [])})
            if lb.startswith(label)}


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
        if missing:  # a source that must not compile has no command, but a test that says so
            missing = sorted(set(missing) - contract_sources(preset))
        ok &= not missing
        print('[%s] tidy coverage %s: %d changed .cpp files, %d without a compile command' % (
            'FAIL' if missing else 'ok', preset, len(files), len(missing)))
        for f in missing:
            print('    %s: register it in its CMakeLists.txt, or, when only another preset '
                  'compiles it, in tools/tidy_profiles.py' % f)
    return ok


# The changed public headers, each compiled alone: 0.3 s for one, 3 s for forty.
HEADER_JOBS, HEADER_SECONDS = 4, 60


def built_here(header):
    """Whether a preset of this machine builds the component of a public header: one that is
    configured compiles a source of it, or one whose toolchain is here registers its tests."""
    inside = header.split('/include/')[0] + '/'
    for preset in sweep.PRESETS:
        if any(source.startswith(inside) for source, _ in sweep.units_of(ROOT, preset)):
            return True
        try:
            if not absent_here(preset) and any(
                    (d + '/').startswith(inside)
                    for d in cmake_tests.test_dirs(preset, ROOT).values()):
                return True
        except (cmake_tests.Unsupported, OSError, ValueError, KeyError, IndexError):
            continue
    return False


def headers_alone(headers):
    """Whether each of the public `headers` compiles alone. One that could not be checked fails
    where this machine builds its component; elsewhere the tests of another machine compile it,
    and a line says so."""
    unchecked = []
    ok = sweep.alone(headers, HEADER_JOBS, time.monotonic() + HEADER_SECONDS,
                     unchecked=unchecked) != 1
    here = sorted(h for h in unchecked if built_here(h))
    if here:
        print('[FAIL] headers alone: not checked, though this machine builds their component; '
              'configure and build it (`tools/check.py test --component-set NAME`): '
              + ', '.join(here))
    return ok and not here


def cmd_precheck(args):
    """What a gate would tell late and takes seconds on a built tree: format, source, spec and
    Python checks on what the branch changed (nothing is rewritten); the checks of `ci.sh deps`
    that read a changed file, but for the tool tests; the release check (README fields, names,
    counts, test file names, the usage guide); clang-tidy on the changed .cpp files of these
    components; that each changed public header compiles as the first of a source
    (tools/sweep.py --alone) and that no two components have a name of one detail namespace
    (tools/lint/detail_names.py); the budgets of the coroutine frames; and the link probe on the
    two 32-bit presets. All run, whatever fails. Its last lines say what there was nothing to look
    at for, and name each other step of the gate that the change needs, with its command. A note
    says when images have a change of the branch that no footprint diff showed. What judges the
    whole tree (early_checks.TREE) is made with --tree, which needs no component."""
    if args.component is None:
        return tree_checks() if args.tree else precheck_what()
    names = list(dict.fromkeys(n for n in args.component.split(',') if n))
    dirs = gate.gated_dirs(names)
    missing = [n for n in names if not dirs[n]]
    if missing or not names:
        print('\n'.join(['[FAIL] no component %s' % ', '.join(repr(n) for n in missing or [''])] + [
            line for n in missing for line in gate.tool_tests(n)]))
        return check.DID_NOT_RUN
    looked = early_checks.Looked(tree=args.tree)
    failed = prechecks(names, dirs, gate.main_name(), False, any(
        n not in check.hosted_components() and dirs[n].startswith(('libraries/', 'hal/'))
        for n in names), looked=looked)
    others = other_components(names)
    if others:
        print('[note] the branch changed other components too, which these checks did not all look '
              'at: tools/check.py precheck %s' % ','.join([*names, *others]))
    base = merge_base.with_main(ROOT)[0]
    note = base and footprint_due.due(ROOT, base, gate.changed_since_main() or ())
    if note:
        print(note)
    for line in gate.unjudged_entries('[note]'):  # a gate fails with them
        print(line)
    if looked.nothing:
        print('[skip] nothing to look at: ' + '; '.join('%s (%s)' % one for one in looked.nothing))
    print('not looked at here, and a gate does:')
    for line in early_checks.left_lines(names, dirs, gate.changed_since_main(), looked):
        print('    ' + line)
    print('precheck %s: %s' % (','.join(names), 'FAILED (%s)' % ', '.join(failed) if failed else
                               'passed what it looked at, which is no gate: see the lines above'))
    return 1 if failed else 0


def precheck_what():
    print('[FAIL] precheck of what? tools/check.py precheck COMPONENT[,COMPONENT...], or '
          'tools/check.py precheck --tree for what judges the whole tree')
    return check.DID_NOT_RUN


def tree_checks():
    """`precheck --tree`: the checks of early_checks.TREE that read a changed file, and nothing
    of a component."""
    looked = early_checks.Looked()
    every = [*early_checks.FIRST, *early_checks.of_deps(gate.changed_since_main(), looked)]
    failed = early_checks.side_by_side([one for one in every if one[0] in early_checks.TREE])()
    nothing = [one for one in looked.nothing if one[0] in early_checks.TREE]
    if nothing:
        print('[skip] nothing to look at: ' + '; '.join('%s (%s)' % one for one in nothing))
    print('precheck --tree: ' + ('FAILED (%s)' % ', '.join(failed) if failed else
                                 'passed; of a component it says nothing: tools/check.py '
                                 'precheck COMPONENT'))
    return int(bool(failed))


def other_components(names):
    """The components and header sets with a file that the branch changed, without `names`."""
    found = {gate.component_of(f) for f in gate.changed_since_main() or ()}
    return sorted({n for n, _ in found - {None}} - set(names))


def prechecks(names, dirs, base, fix, probe, gated=(), looked=None):
    """The checks of `precheck` on the components `names` (in `dirs`), of what changed since
    `base`; all run, and the failed ones are returned. `fix`: format instead of only checking.
    `probe`: with the 32-bit link probes. `gated`: the steps that the gate which asks makes itself,
    so that what is a part of one is not done here (early_checks.GATED). `looked`, an
    early_checks.Looked, gets what there was nothing to look at for, and what is left. When it
    `ends`, those that take seconds and build nothing come first, with the same ones of `ci.sh
    deps` unless that passed on these files, and nothing follows one that fails: two gates of
    minutes ended on such a check (C69)."""
    failed, looked = [], looked or early_checks.Looked()
    here = {check for check, step in early_checks.GATED.items() if step not in gated}

    def step(label, ok):
        if not ok:
            failed.append(label)
            if len(failures.found) == step.noted:  # what failed printed it itself
                failures.note(label)
        step.noted = len(failures.found)
    step.noted = len(failures.found)
    # First, as it may rewrite what the others read.
    step('lint', check.cmd_lint(argparse.Namespace(files=[], all=False, base=base,
                                                   fix=fix, format_only=True)) == 0)
    inside = tuple(d + '/' for d in dirs.values())
    mine = [f for f in check.changed_files(base) if f.startswith(inside)]
    headers = [f for f in mine if sweep.PUBLIC.match(f) and os.path.isfile(os.path.join(ROOT, f))]
    scripts = list(early_checks.FIRST)
    if 'deps' in here or looked.ends and not gate.deps_passed.passed(ROOT):
        scripts += early_checks.of_deps(gate.changed_since_main(), looked)
    scripts = looked.without_tree(scripts)
    if headers:  # of the whole tree: the other name is in another component
        scripts.append(('detail names', ['tools/lint/detail_names.py']))
    checked = [n for n in names if dirs[n].startswith(('libraries/', 'hal/', 'platforms/'))]
    for n in names:
        if n not in checked:
            print('[skip] release %s: a component in %s/ has no such step' % (
                n, dirs[n].split('/')[0]))
    if checked:
        scripts = early_checks.with_guides(scripts, ('release', [
            'tools/check-release/check_release.py', 'build/linux-gcc', '--only', *checked]))

    def configure(preset):
        step('the configure of ' + preset,
             check.ensure_configured(preset) and check.refreshed(preset))
    configure('linux-gcc')
    if 'the configure of linux-gcc' in failed:
        scripts = []
    if looked.ends:
        failed += early_checks.side_by_side(scripts)()
        if failed:
            looked.ended = True
            return failed
        scripts = []
    # Those that read a build tree run beside the builds below, so no configure is left for these.
    trees = [*(PROBE_32_BIT if probe else ())]
    trees += [p for p in early_checks.FRAMES_PRESETS if p != 'linux-gcc' and
              check.configured_here(p)]
    for preset in trees:
        configure(preset)
    told = early_checks.side_by_side(scripts)
    changed = [f for f in mine if f.endswith('.cpp') and
               f.startswith(check.TIDY_DIRS)]
    step('tidy coverage', tidy_coverage(changed))
    if 'tidy' in here:
        step('tidy', early_checks.tidy(changed, len(set(check.tidy_units(mine)) - set(changed)),
                                       looked))
    if headers:
        step('headers alone', headers_alone(headers))
    else:
        looked.nothing.append(('headers alone', 'no changed public header'))
    if 'frames' in here:
        step('frames', early_checks.frames(names, dirs, looked))
    for preset in PROBE_32_BIT if probe else ():
        step('link probe ' + preset, check.build(preset, list(PROBES)))
    return failed + told()
