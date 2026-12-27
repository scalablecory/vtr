"""`check.py warm NAME[,NAME] [--presets A,B]`: builds what the tests and the freestanding probe of
a gate of these components need, the presets side by side; the gate itself builds one after
another (17 of the 29 minutes of one of eight components were such builds). The standalone build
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

BUILT = 'warm.json'  # in build/gate: {preset: the components that were built there once}
SIDE_BY_SIDE = 4  # presets at most: each has a link of its own that takes much memory
JOBS = 4  # at least for each: a build keeps its share to its end, and one on its own was slow


def plan(names, dirs, presets):
    """{preset: the components whose tests a gate builds there}, with an empty list for one that
    only the freestanding probe needs."""
    found, given = {}, gate.presets_with_tests(names, dirs, presets)
    for n in names:
        if given.get(n) == '':
            print('[skip] warm %s: it has no test on %s' % (n, presets))
            continue
        for kind, preset in gate.component_steps(n, dirs[n], given.get(n) or presets, {'tests'}):
            if kind == 'tests':
                found.setdefault(preset, []).append(n)
    if not presets and any(n not in check.hosted_components() and
                           dirs[n].startswith(('libraries/', 'hal/')) for n in names):
        for preset in gate.PROBE_PRESETS:
            found.setdefault(preset, [])
    return found


def one(preset, names, probe):
    """Builds the tests of `names` on `preset`, and the probes with `probe`; whether all did."""
    ok = True
    for n in names:
        covered = registry.header_set(n)  # its tests are another component's
        tests, built = gate.build_tests(preset, covered[1] if covered else n,
                                        gate_progress.Progress(keep_going=True))
        ok = tests is not None and built and ok
    return (not probe or check.build(preset, list(gate_checks.PROBES))) and ok


def shares(count, env=os.environ):
    """(how many presets at a time, the jobs of each) for `count` presets: together no more jobs
    than one build would have. With few jobs the presets come one after another, each with all:
    three on one job each ended with one that built alone, on one, for eight minutes."""
    given = env.get('CMAKE_BUILD_PARALLEL_LEVEL', '')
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
    builds = plan(names, dirs, args.presets)
    side, jobs = shares(len(builds))
    print('warm: %d presets, %d at a time with %d job(s) each: %s' % (
        len(builds), side, jobs, ', '.join(builds)), flush=True)

    def run(preset):
        mine, start = builds[preset], time.monotonic()
        cmd = [sys.executable, os.path.join(check.ROOT, 'tools', 'check.py'), 'warm',
               ','.join(mine or names), '--one', preset]
        cmd += [] if mine else ['--presets', 'none']
        cmd += ['--probe'] if preset in gate.PROBE_PRESETS and not args.presets else []
        p = subprocess.run(cmd, cwd=check.ROOT, capture_output=True, text=True, check=False,
                           env={**os.environ, 'CMAKE_BUILD_PARALLEL_LEVEL': str(jobs)})
        return p.returncode, p.stdout + p.stderr, time.monotonic() - start
    failed = []
    with ThreadPoolExecutor(side) as pool:
        running = {pool.submit(run, preset): preset for preset in builds}
        for future in as_completed(running):
            preset, (status, out, seconds) = running[future], future.result()
            if status:
                failed.append(preset)
                print(out.rstrip())
            print('[%s] warm %s: %s (%s)' % (
                'FAIL' if status else 'ok', preset, ', '.join(builds[preset]) or 'the probe',
                gate_progress.seconds(seconds)), flush=True)
    built = gate_record.load(check.ROOT, BUILT)
    for preset in builds.keys() - failed:
        built[preset] = sorted({*built.get(preset, ()), *builds[preset]})
    gate_record.save(check.ROOT, BUILT, built)
    print('warm %s: %s' % (args.component, 'FAILED on ' + ', '.join(sorted(failed)) if failed else
                           'built; tools/check.py gate %s' % args.component))
    return 1 if failed else 0


def note(times, each):
    """What a gate says beside its estimate when two presets or more test one of its components
    here for the first time, so that they may have to be built. `each`: {component: its steps}."""
    first, built = {}, gate_record.load(check.ROOT, BUILT)
    for name, steps in each.items():
        for step in steps:
            words = step.split()
            if words[0] == 'tests' and not times.own.get(step) and \
                    name not in built.get(words[1], ()):
                first[words[1]] = True
    if len(first) < 2:
        return None
    return '[note] %s may still have to be built, one after another: side by side with ' \
           'tools/check.py warm %s' % (', '.join(first), ','.join(each))
