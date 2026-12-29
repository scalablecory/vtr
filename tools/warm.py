"""`check.py warm NAME[,NAME] [--presets A,B] [--only STEPS] [-j N]`: builds what the tests and the
freestanding probe of a gate of these components need, the presets side by side; the gate itself
builds one after another (17 of the 29 minutes of one of eight components were such builds). Each
preset's line is followed by what it built for other components, how long that took and why. With
the gate's own --presets and --only it builds no more than that gate: `--only lint,tests,release`
has no probe, whose presets were four of the eight that somebody waited for. The standalone build
is not in it: it has a tree of its own, and a gate runs it only for some changes."""
from concurrent.futures import ThreadPoolExecutor, as_completed
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check  # noqa: E402  its functions, read when a build runs (it imports gate.py)
import gate  # noqa: E402
import gate_checks  # noqa: E402  the probes
import gate_progress  # noqa: E402
import gate_record  # noqa: E402  the files of build/gate
import processors  # noqa: E402  how many the builds may use
import registry  # noqa: E402  header sets

NAMED = 5  # of the others that a preset built for: those that took longest
BUILT = 'warm.json'  # in build/gate: {preset: the components that were built there once}
SIDE_BY_SIDE = 4  # presets at most: each has a link of its own that takes much memory
JOBS = 4  # at least for each: a build keeps its share to its end, and one on its own was slow


def probed(names, dirs, presets, steps):
    """The presets that a gate of the steps `steps` builds the freestanding probes on."""
    if presets or not any(n not in check.hosted_components() and
                          dirs[n].startswith(('libraries/', 'hal/')) for n in names):
        return ()
    return gate.PROBE_PRESETS if 'probe' in steps else \
        gate_checks.PROBE_32_BIT if 'precheck' in steps else ()


def plan(names, dirs, presets, steps, probes):
    """{preset: the components whose tests a gate of `steps` builds there}, with an empty list for
    one that only the freestanding probe needs (`probes`)."""
    found, given = {}, gate.presets_with_tests(names, dirs, presets)
    for n in names if 'tests' in steps else ():
        if given.get(n) == '':
            print('[skip] warm %s: it has no test on %s' % (n, presets))
            continue
        for kind, preset in gate.component_steps(n, dirs[n], given.get(n) or presets, {'tests'}):
            if kind == 'tests':
                found.setdefault(preset, []).append(n)
    for preset in probes:
        found.setdefault(preset, [])
    return found


def one(preset, names, probe):
    """Builds the tests of `names` on `preset`, and the probes with `probe`; whether all did."""
    ok, before = True, gate_record.load(check.ROOT, BUILT).get(preset, ())
    for n in names:
        covered = registry.header_set(n)  # its tests are another component's
        start = time.monotonic()
        tests, whole = gate.build_tests(preset, covered[1] if covered else n,
                                        gate_progress.Progress(keep_going=True))
        if tests is None or not whole:
            ok = False
        elif n not in before:  # else it is no build from nothing
            gate_record.warmed(check.ROOT, preset, n, time.monotonic() - start)
    return (not probe or check.build(preset, list(gate_checks.PROBES))) and ok


def built(preset):
    """{file of the preset's tree: (when its last build began and ended, in ms)}, by ninja's log."""
    try:
        with open(os.path.join(check.ROOT, 'build', preset, '.ninja_log'), encoding='utf-8',
                  errors='replace') as f:
            lines = [line.rstrip('\n').split('\t') for line in f]
    except OSError:
        return {}
    # Those with a whole path are CMake's own files, all made by one configure.
    return {f[3]: (int(f[0]), int(f[1]), f[2]) for f in lines
            if len(f) == 5 and not f[3].startswith('/')}


def for_others(before, after, names, probe):
    """What a preset's build made outside of the directories of `names`, and why: a line, or None
    when it was nothing. `before`, `after`: `built`."""
    made = {f: (times[1] - times[0]) / 1000 for f, times in after.items()
            if before.get(f) != times}
    kinds = {}
    for f, seconds in made.items():
        parts = f.split('/')
        owner = parts[1] if parts[0] == 'vtr' and len(parts) > 2 else parts[0]
        if owner not in names:
            library = f.endswith('.a') or '/vtr_%s.dir/' % owner.replace('-', '_') in f
            count, spent = kinds.setdefault(library, {}).get(owner, (0, 0))
            kinds[library][owner] = count + 1, spent + seconds
    if not kinds:
        return None

    def told(of):
        most = sorted(of.items(), key=lambda o: (-o[1][1], o[0]))
        said = ['%s %s' % (n, gate_progress.seconds(s)) for n, (_, s) in most[:NAMED]]
        rest = most[NAMED:]
        return ', '.join(said) + (' and %d more, %s' % (
            len(rest), gate_progress.seconds(sum(s for _, (_, s) in rest))) if rest else '')
    count = sum(c for of in kinds.values() for c, _ in of.values())
    spent, whole = sum(s for of in kinds.values() for _, s in of.values()), sum(made.values())
    who = 'for the tests%s' % (' and the probe' if probe else '') if names else 'for the probe'
    return '%d of %d build steps, %d %% of their time, were of others, %s: %s' % (
        count, len(made), round(100 * spent / whole) if whole else 0, who, '; '.join(
            '%s: %s' % (what, told(kinds[library])) for library, what in (
                (True, 'libraries that they link'), (False, 'programs and generated files'))
            if library in kinds))


def shares(count, env=os.environ, asked=None):
    """(how many presets at a time, the jobs of each) for `count` presets: together no more jobs
    than `asked`, or than one build would have. With few jobs the presets come one after another,
    each with all: three on one job each ended with one that built alone, on one, for eight
    minutes."""
    given = str(asked or env.get('CMAKE_BUILD_PARALLEL_LEVEL', ''))
    jobs = int(given) if given.isdigit() and int(given) else processors.usable()
    side = min(count, SIDE_BY_SIDE, max(1, jobs // JOBS))
    return side, jobs // side


def cmd_warm(args):
    names = [n for n in args.component.split(',') if n]
    dirs = gate.gated_dirs(names)
    missing = [n for n in names if not dirs[n]]
    if missing or not names:
        print('[FAIL] no component %s' % ', '.join(repr(n) for n in missing or ['']))
        return check.DID_NOT_RUN
    if getattr(args, 'one', None):  # this program, started below for one preset
        return 0 if one(args.one, names if args.presets != 'none' else [], args.probe) else 1
    try:
        steps = gate.gate_steps(getattr(args, 'only', None))
    except ValueError as e:
        print('[FAIL] warm: %s' % e)
        return check.DID_NOT_RUN
    probes = probed(names, dirs, args.presets, steps)
    builds = plan(names, dirs, args.presets, steps, probes)
    if not builds:
        print('[FAIL] warm: that gate builds no test and no probe of %s' % args.component)
        return check.DID_NOT_RUN
    side, jobs = shares(len(builds), asked=getattr(args, 'jobs', None))
    print('warm: %d presets, %d at a time with %d job(s) each: %s' % (
        len(builds), side, jobs, ', '.join(builds)), flush=True)

    def run(preset):
        mine, start, before = builds[preset], time.monotonic(), built(preset)
        cmd = [sys.executable, os.path.join(check.ROOT, 'tools', 'check.py'), 'warm',
               ','.join(mine or names), '--one', preset]
        cmd += [] if mine else ['--presets', 'none']
        cmd += ['--probe'] if preset in probes else []
        p = subprocess.run(cmd, cwd=check.ROOT, capture_output=True, text=True, check=False,
                           env={**os.environ, 'CMAKE_BUILD_PARALLEL_LEVEL': str(jobs)})
        return p.returncode, p.stdout + p.stderr, time.monotonic() - start, for_others(
            before, built(preset), mine, preset in probes)
    failed = []
    with ThreadPoolExecutor(side) as pool:
        running = {pool.submit(run, preset): preset for preset in builds}
        for future in as_completed(running):
            preset, (status, out, seconds, others) = running[future], future.result()
            if status:
                failed.append(preset)
                print(out.rstrip())
            print('[%s] warm %s: %s (%s)' % (
                'FAIL' if status else 'ok', preset, ', '.join(builds[preset]) or 'the probe',
                gate_progress.seconds(seconds)) + ('\n    ' + others if others else ''), flush=True)
    done = gate_record.load(check.ROOT, BUILT)
    for preset in builds.keys() - failed:
        done[preset] = sorted({*done.get(preset, ()), *builds[preset]})
    gate_record.save(check.ROOT, BUILT, done)
    print('warm %s: %s' % (args.component, 'FAILED on ' + ', '.join(sorted(failed)) if failed else
                           'built; tools/check.py gate %s' % (args.component + options(args))))
    return 1 if failed else 0


def options(args):
    """The options of a gate that say what it builds, as warm takes them too."""
    return ''.join(' --%s %s' % (o, getattr(args, o)) for o in ('only', 'presets')
                   if getattr(args, o, None))


def note(times, each, more=''):
    """What a gate says beside its estimate when two presets or more test one of its components
    here for the first time, so that they may have to be built, and how much of the estimate that
    is. `each`: {component: its steps}; `more`: the gate's own `options`."""
    first, seconds, done = {}, 0, gate_record.load(check.ROOT, BUILT)
    for name, steps in each.items():
        for step in steps:
            words = step.split()
            if words[0] == 'tests' and not times.own.get(step) and \
                    name not in done.get(words[1], ()):
                first[words[1]] = True
                seconds += times.likely([step])
    if len(first) < 2:
        return None
    return '[note] %s may still have to be built, one after another, %s: side by side with ' \
           'tools/check.py warm %s%s' % (
               ', '.join(first), 'likely %s of the estimate with their first tests' %
               gate_progress.seconds(seconds) if seconds else
               'which nobody timed and the estimate does not have', ','.join(each), more)
