"""What `check.py precheck` looks at beyond what a gate asks of the same function
(gate_checks.prechecks): the parts of the gate's own later steps that take seconds on a built tree,
each named in GATED with its step, which a gate leaves to that step. And what it did not look at:
the lines that name each other step of a gate that this change needs, with its command.

A program that is not current says nothing of the change, so its frames are not judged: it is built
when that takes few steps, and else the test is named as not run."""
from concurrent.futures import ThreadPoolExecutor, as_completed
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check  # noqa: E402  its functions, read when a check runs (it imports gate.py)
import commit_checks  # noqa: E402  which files each check reads
import gate  # noqa: E402  (it imports gate_checks.py, and that this module)
import gate_reach  # noqa: E402  what a gate leaves out
import processors  # noqa: E402  how many this may use

AT_ONCE = 4  # scripts, each mostly on one processor


def builds(f):
    """Whether `f` says what is built or tested."""
    return f.endswith(('CMakeLists.txt', '.cmake')) or f in (
        'CMakePresets.json', 'cmake/registry.json')


def sources(f):
    return f.endswith(('.cpp', '.hpp', '.c', '.h', '.S'))


# Those of `ci.sh deps` that are checks of the tree: (label, command, whether a changed file is one
# that it reads). The first four failed most gates and run in a gate's precheck too.
FIRST = (('docs', ['tools/check-deps/docs_check.py']),
         ('indexes', ['tools/indexes.py', 'check']),
         ('plan', ['tools/plan.py', 'check']),
         ('decisions', ['tools/decisions.py', 'check']))
DEPS = (('usage guides', ['tools/usage/usage.py', 'check'], commit_checks.shows_usage),
        ('boards', ['tools/boards.py', 'check'], commit_checks.shows_on_boards),
        ('showcase sources', ['tools/readme_image.py', 'sources'],
         lambda f: f.startswith(('showcases/', 'examples/'))),
        ('test cases that matrices quote', ['tools/compliance/compliance.py', 'cases'],
         lambda f: sources(f) or f.startswith('research/')),
        ('whole-tree source checks', ['tools/lint/source_lint.py', '--all'], sources),
        ('exception flags', ['tools/check-deps/exception_flags.py'], builds),
        ('dependencies', ['tools/check-deps/check_deps.py', 'build/linux-gcc'],
         commit_checks.is_cxx),
        ('test labels', ['tools/tests/build_target_labels.py', '--configured', '--check'], builds),
        ('test names', ['tools/cmake_tests.py', '--self-test'], builds))
# Those that judge the whole tree and say nothing of the component that was asked about.
# `precheck NAME` leaves them to a call of their own, `precheck --tree`, and names it; a gate makes
# them all.
TREE = ('indexes', 'decisions', 'boards', 'test cases that matrices quote')
GUIDES = 'usage guides'
# The checks here that a step of the gate makes again, by that step.
GATED = {'tidy': 'lint', 'deps': 'deps', 'frames': 'tests'}

TIDY_SECONDS = 20  # of clang-tidy, by the second that a source takes on one processor
FRAMES_SCRIPT = 'tools/frames/frames.py'
FRAMES_PRESETS = ('linux-gcc', 'linux-clang')
FRAMES_STEPS = 6  # to build, of all presets together: a program or two and what they link


class Looked:
    """What precheck had nothing to look at for, [(check, why)], and what it left, [line]. `tree`:
    whether it makes the checks of TREE too, which are left to another call else. `ends`: whether
    one that fails of those that take seconds and build nothing ends it, as it does a whole gate,
    those of `ci.sh deps` among them; then `ended` is set."""

    def __init__(self, tree=True, ends=False):
        self.nothing, self.left, self.tree = [], [], tree
        self.ends, self.ended = ends, False

    def without_tree(self, scripts):
        """`scripts` without those that another call makes, of which there is a line."""
        whole = [] if self.tree else [label for label, _ in scripts if label in TREE]
        if whole:
            self.left.append('what judges the whole tree (%s): tools/check.py precheck --tree' % (
                ', '.join(whole)))
        return [one for one in scripts if one[0] not in whole]


def with_guides(scripts, release):
    """`scripts` with the release check `release`, a script of theirs too. It checks the usage
    guides as well when they are among them: both begin with the CMake files of ten presets, which
    is most of the time of either."""
    guides = [one for one in scripts if one[0] == GUIDES]
    label, cmd = release
    return [one for one in scripts if one not in guides] + [
        ('%s and %s' % (label, GUIDES), [*cmd, '--guides']) if guides else release]


def side_by_side(scripts):
    """Starts `scripts`, [(label, arguments of python)], AT_ONCE at a time, and returns at once: a
    function that waits for them, tells each, and returns the labels of those that failed."""
    pool = ThreadPoolExecutor(AT_ONCE)
    running = {pool.submit(gate.run_script, 'precheck ' + label, [sys.executable, *cmd]): label
               for label, cmd in scripts}
    pool.shutdown(wait=False)  # it takes no more, and ends with the last

    def told():
        failed = {running[one] for one in as_completed(running)
                  if not gate.tell_script('precheck ' + running[one], *one.result())}
        return [label for label, _ in scripts if label in failed]
    return told


def of_deps(changed, looked):
    """[(label, command)] of DEPS that read one of the files `changed`, None for all of them."""
    out = []
    for label, cmd, reads in DEPS:
        if changed is None or any(map(reads, changed)):
            out.append((label, cmd))
        else:
            looked.nothing.append((label, 'no file that it reads changed'))
    return out


def written(path):
    try:
        return os.path.getmtime(os.path.join(check.ROOT, path))
    except OSError:
        return 0


def tidy(units, others, looked):
    """clang-tidy on the changed sources `units`, those written last first and no more than take
    TIDY_SECONDS. `others`: how many more a gate's lint reads, for a header that they include."""
    most = TIDY_SECONDS * processors.tidy_jobs()
    now = sorted(units, key=written, reverse=True)[:most]
    more = len(units) - len(now) + others
    if more:
        why = 'of components with a changed header' if len(now) == len(units) else \
            '%d of them changed' % (len(units) - len(now))
        looked.left.append('clang-tidy of %d more .cpp files (%s): tools/check.py lint '
                           '--changed' % (more, why))
    if not units:
        looked.nothing.append(('clang-tidy', 'no changed .cpp of a library or driver'))
        return True
    return check.lint_tidy(sorted(now))


def frame_tests(preset, dirs):
    """{test: the targets to build} of the tests on `preset` that hold coroutine frames to budgets
    kept in one of the directories `dirs`, or None when they cannot be told."""
    known = check.test_names(preset)
    if not known:
        return None
    build_dir = os.path.join(check.ROOT, 'build', preset)
    inside = tuple(os.path.join(check.ROOT, d, '') for d in dirs)
    return {t: check.test_build_targets(command, props, build_dir)
            for t, (command, props) in check.ctest_infos(preset, known).items()
            if any(str(word).endswith(FRAMES_SCRIPT) for word in command) and
            any(str(word).startswith(inside) for word in command)}


def in_reach(preset, found, room):
    """(those of the tests `found`, {test: its targets}, that `room` build steps are enough for
    together; the others; the steps that they take)."""
    build_dir = os.path.join(check.ROOT, 'build', preset)

    def steps(tests):
        """What stops ninja is the build's to report."""
        n = check.planned_steps(build_dir, set().union(*(found[t] for t in tests)))
        return 0 if isinstance(n, str) else n
    known = sorted(t for t, targets in found.items() if targets is not None)
    taken = steps(known) if known else 0
    if taken > room:
        every, known, taken = known, [], 0
        for test in every:
            n = steps([*known, test])
            if n <= room:
                known, taken = [*known, test], n
    return known, sorted(set(found) - set(known)), taken


def frames(names, dirs, looked):
    """Runs those tests of `names`, in `dirs`, on FRAMES_PRESETS, where the presets are configured
    and the programs current or a few steps from it; whether none failed."""
    ok, any_test, room = True, False, FRAMES_STEPS
    for preset in FRAMES_PRESETS:
        if not check.configured_here(preset):
            looked.left.append('coroutine frames as %s builds them, which is not configured: '
                               'tools/check.py gate %s --presets %s --only tests' % (
                                   preset, ','.join(names), preset))
            any_test = True  # there may be some, which this cannot say
            continue
        found = frame_tests(preset, [dirs[n] for n in names]) if check.refreshed(preset) else None
        if found is None:
            print('[FAIL] coroutine frames: which tests %s has cannot be told' % preset)
            ok, any_test = False, True
            continue
        now, later, steps = in_reach(preset, found, room)
        room -= steps
        any_test |= bool(found)
        if now:
            ok = gate.gate_script('precheck frames %s (%s)' % (preset, ', '.join(now)), [
                sys.executable, 'tools/check.py', 'test', ','.join(now), '-p', preset]) and ok
        if later:
            looked.left.append('coroutine frames whose program is not built: tools/check.py test '
                               '-p %s %s' % (preset, ','.join(later)))
    if not any_test:
        looked.nothing.append(('coroutine frames', 'no test of %s holds them to a budget' % (
            ' or '.join(names))))
    return ok


def under(names, dirs, changed, *parts):
    """The changed code of `names` in these directories of theirs."""
    return gate_reach.under(gate_reach.code(changed), *(
        '%s/%s' % (dirs[n], p) for n in names for p in parts))


def linked(names, dirs, changed):
    return under(names, dirs, changed, 'include', 'src')


def in_images(names, dirs, changed):
    """The changed code of those of `names` that an image may link."""
    return linked([n for n in names if n not in check.hosted_components() and
                   dirs[n].startswith(('libraries/', 'hal/'))], dirs, changed)


def alone(names, dirs, changed):
    return [n for n in names if dirs[n].startswith(('libraries/', 'hal/')) and
            gate_reach.standalone_why(dirs[n], gate.standalone_inputs(dirs[n]), changed,
                                      check.ROOT)]


# Each step of a gate that precheck does not make, or makes a part of: (what it is, whether the
# change needs it). `release` is made whole. tools/tests/test_early_checks.py fails for a step of
# gate.GATE_STEPS that is not here.
WHOLE = ('release',)
LEFT = {
    'lint': None,  # tidy() says it
    'deps': ('the tool tests and every mutation spec', lambda *_: True),
    'tests': ('the tests', lambda *_: True),
    'standalone': ('the build of the component alone', alone),
    'consumer': ('a new public header in one program with all others',
                 lambda n, d, c: gate.gate_checks.new_headers(n, d, c)),
    'models': ('tests of other presets that a changed testing/ header reaches',
               lambda n, d, c: [f for f in linked(n, d, c) if '/testing/' in f]),
    'sizes': ('sizes that tests of other components hold', linked),
    'users': ('the sources of others that a changed header reaches, compiled',
              lambda n, d, c: gate.gate_checks.with_users(n, d, c)),
    'careless': ('the changed examples as a careless reader runs them',
                 lambda n, d, c: gate.gate_checks.careless_names(n, d, c)),
    'probe': ('the link probe on the presets of 64 bits', in_images),
}
COMMANDS = {'deps': 'tools/ci.sh deps'}


def left_lines(names, dirs, changed, looked):
    """What a gate of `names` would look at and precheck did not, a line each with its command."""
    lines = list(looked.left)
    for step in gate.GATE_STEPS:
        what, needs = LEFT.get(step) or (None, None)
        if what and (changed is None or needs(names, dirs, changed)):
            lines.append('%s: %s' % (what, COMMANDS.get(
                step, 'tools/check.py gate %s --only %s' % (','.join(names), step))))
    return lines
